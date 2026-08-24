#include <game/server/stealtee/services/discord_logger.h>

#include <base/log.h>
#include <base/str.h>

#include <engine/http.h>
#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/shared/http.h>
#include <engine/shared/jsonwriter.h>

#include <game/server/gamecontext.h>

#include <algorithm>

namespace
{
constexpr int REQUEST_RETRY_LIMIT = 3;

bool IsAllowedDiscordWebhook(const char *pUrl)
{
	static constexpr const char *pPrefix = "https://discord.com/api/webhooks/";
	const char *pCurrent = str_startswith(pUrl, pPrefix);
	if(!pCurrent)
		return false;
	const char *pIdStart = pCurrent;
	while(*pCurrent >= '0' && *pCurrent <= '9')
		pCurrent++;
	if(pCurrent == pIdStart || *pCurrent != '/')
		return false;
	pCurrent++;
	const char *pTokenStart = pCurrent;
	while((*pCurrent >= 'a' && *pCurrent <= 'z') || (*pCurrent >= 'A' && *pCurrent <= 'Z') ||
		(*pCurrent >= '0' && *pCurrent <= '9') || *pCurrent == '-' || *pCurrent == '_')
		pCurrent++;
	return pCurrent - pTokenStart >= 20 && *pCurrent == '\0';
}
}

const char *CStealTeeDiscordLogger::Webhook(EChannel Channel) const
{
	switch(Channel)
	{
	case EChannel::CHAT: return g_Config.m_SvStealTeeDiscordChatWebhook;
	case EChannel::PURCHASE: return g_Config.m_SvStealTeeDiscordPurchaseWebhook;
	case EChannel::DUPE: return g_Config.m_SvStealTeeDiscordDupeWebhook;
	case EChannel::CASINO: return g_Config.m_SvStealTeeDiscordCasinoWebhook;
	case EChannel::BOT: return g_Config.m_SvStealTeeDiscordBotWebhook;
	case EChannel::NUM: break;
	}
	return "";
}

const char *CStealTeeDiscordLogger::Username(EChannel Channel) const
{
	switch(Channel)
	{
	case EChannel::CHAT: return "StealTee Chat";
	case EChannel::PURCHASE: return "StealTee Purchases";
	case EChannel::DUPE: return "StealTee Dupe Watch";
	case EChannel::CASINO: return "StealTee Casino";
	case EChannel::BOT: return "StealTee AntiBot";
	case EChannel::NUM: break;
	}
	return "StealTee";
}

std::string CStealTeeDiscordLogger::Sanitize(const char *pText, size_t MaxBytes)
{
	if(!pText || MaxBytes == 0)
		return {};

	std::string Result;
	Result.reserve(std::min(MaxBytes, (size_t)str_length(pText)));
	bool PreviousSpace = false;
	for(const unsigned char *pCurrent = reinterpret_cast<const unsigned char *>(pText); *pCurrent && Result.size() < MaxBytes; pCurrent++)
	{
		unsigned char Character = *pCurrent;
		if(Character < 0x20 || Character == 0x7f)
			Character = ' ';
		if(Character == ' ' && PreviousSpace)
			continue;
		Result.push_back(static_cast<char>(Character));
		PreviousSpace = Character == ' ';
	}

	if(Result.size() == MaxBytes && pText[Result.size()] != '\0')
	{
		str_utf8_fix_truncation(Result.data());
		Result.resize(str_length(Result.c_str()));
		if(Result.size() + 3 <= MaxBytes)
			Result.append("...");
	}
	return Result;
}

std::string CStealTeeDiscordLogger::ServerPrefix() const
{
	const char *pServer = g_Config.m_SvStealTeeDiscordServer[0] ? g_Config.m_SvStealTeeDiscordServer : g_Config.m_SvName;
	return "[SERVER " + Sanitize(pServer, 80) + "]";
}

void CStealTeeDiscordLogger::Enqueue(EChannel Channel, const char *pMessage)
{
	if(!g_Config.m_SvStealTeeDiscordLogs || !Webhook(Channel)[0] || !pMessage || !pMessage[0])
		return;

	SChannel &State = m_aChannels[ChannelIndex(Channel)];
	if(State.m_Queue.size() >= MAX_QUEUE_SIZE)
	{
		State.m_DroppedEvents++;
		return;
	}

	std::string Line = ServerPrefix();
	Line.push_back(' ');
	Line.append(Sanitize(pMessage, 1500));
	State.m_Queue.push_back(std::move(Line));
}

void CStealTeeDiscordLogger::BuildBatch(EChannel Channel)
{
	SChannel &State = m_aChannels[ChannelIndex(Channel)];
	if(!State.m_InFlightMessage.empty())
		return;

	std::string Message;
	if(State.m_DroppedEvents > 0)
	{
		char aDropped[128];
		str_format(aDropped, sizeof(aDropped), "%s logger queue dropped %d events", ServerPrefix().c_str(), State.m_DroppedEvents);
		Message = aDropped;
		State.m_DroppedEvents = 0;
	}

	int Lines = Message.empty() ? 0 : 1;
	while(!State.m_Queue.empty() && Lines < MAX_BATCH_LINES)
	{
		const std::string &Line = State.m_Queue.front();
		const size_t SeparatorLength = Message.empty() ? 0 : 1;
		if(!Message.empty() && Message.size() + SeparatorLength + Line.size() > MAX_DISCORD_CONTENT_BYTES)
			break;
		if(!Message.empty())
			Message.push_back('\n');
		if(Line.size() <= MAX_DISCORD_CONTENT_BYTES - Message.size())
			Message.append(Line);
		else
			Message.append(Line, 0, MAX_DISCORD_CONTENT_BYTES - Message.size());
		State.m_Queue.pop_front();
		Lines++;
	}
	str_utf8_fix_truncation(Message.data());
	Message.resize(str_length(Message.c_str()));
	State.m_InFlightMessage = std::move(Message);
}

void CStealTeeDiscordLogger::StartRequest(EChannel Channel)
{
	SChannel &State = m_aChannels[ChannelIndex(Channel)];
	const char *pWebhook = Webhook(Channel);
	if(!m_pHttp || !pWebhook[0] || State.m_InFlightMessage.empty())
		return;
	if(!IsAllowedDiscordWebhook(pWebhook))
	{
		log_warn("braintee-discord", "refusing invalid webhook URL for channel=%s", Username(Channel));
		State.m_InFlightMessage.clear();
		State.m_RetryCount = 0;
		State.m_NextAttemptTick = m_pGameContext->Server()->Tick() + 60LL * std::max(1, m_pGameContext->Server()->TickSpeed());
		return;
	}

	CJsonStringWriter Writer;
	Writer.BeginObject();
	Writer.WriteAttribute("username");
	Writer.WriteStrValue(Username(Channel));
	Writer.WriteAttribute("content");
	Writer.WriteStrValue(State.m_InFlightMessage.c_str());
	Writer.WriteAttribute("allowed_mentions");
	Writer.BeginObject();
	Writer.WriteAttribute("parse");
	Writer.BeginArray();
	Writer.EndArray();
	Writer.EndObject();
	Writer.EndObject();
	const std::string Json = Writer.GetOutputString();

	std::unique_ptr<CHttpRequest> pUniqueRequest = HttpPostJson(pWebhook, Json.c_str());
	pUniqueRequest->Timeout(CTimeout{3000, 10000, 500, 5});
	pUniqueRequest->MaxResponseSize(64 * 1024);
	pUniqueRequest->LogProgress(HTTPLOG::NONE);
	pUniqueRequest->LogUrl(false);
	pUniqueRequest->FailOnErrorStatus(false);
	std::shared_ptr<CHttpRequest> pRequest = std::move(pUniqueRequest);
	State.m_pRequest = pRequest;
	m_pHttp->Run(pRequest);
}

void CStealTeeDiscordLogger::ProcessChannel(EChannel Channel)
{
	SChannel &State = m_aChannels[ChannelIndex(Channel)];
	const int64_t CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = std::max(1, m_pGameContext->Server()->TickSpeed());

	if(State.m_pRequest)
	{
		if(!State.m_pRequest->Done())
			return;

		const bool TransportSucceeded = State.m_pRequest->State() == EHttpState::DONE;
		const int StatusCode = TransportSucceeded ? State.m_pRequest->StatusCode() : 0;
		const bool Succeeded = TransportSucceeded && StatusCode >= 200 && StatusCode < 300;
		const bool Retryable = !TransportSucceeded || StatusCode == 429 || StatusCode >= 500;
		State.m_pRequest.reset();

		if(Succeeded)
		{
			State.m_InFlightMessage.clear();
			State.m_RetryCount = 0;
			State.m_NextAttemptTick = CurrentTick + TickSpeed;
		}
		else if(Retryable && State.m_RetryCount < REQUEST_RETRY_LIMIT)
		{
			State.m_RetryCount++;
			const int BackoffSeconds = State.m_RetryCount == 1 ? 2 : State.m_RetryCount == 2 ? 5 : 15;
			State.m_NextAttemptTick = CurrentTick + (int64_t)BackoffSeconds * TickSpeed;
			log_warn("braintee-discord", "webhook request failed (channel=%s status=%d), retry %d/%d",
				Username(Channel), StatusCode, State.m_RetryCount, REQUEST_RETRY_LIMIT);
		}
		else
		{
			log_warn("braintee-discord", "dropping webhook batch (channel=%s status=%d)", Username(Channel), StatusCode);
			State.m_InFlightMessage.clear();
			State.m_RetryCount = 0;
			State.m_NextAttemptTick = CurrentTick + 30LL * TickSpeed;
		}
	}

	if(!g_Config.m_SvStealTeeDiscordLogs || !Webhook(Channel)[0] || CurrentTick < State.m_NextAttemptTick)
		return;
	BuildBatch(Channel);
	StartRequest(Channel);
}

void CStealTeeDiscordLogger::Init(CGameContext *pGameContext, IHttp *pHttp)
{
	m_pGameContext = pGameContext;
	m_pHttp = pHttp;
	for(SChannel &Channel : m_aChannels)
		Channel = SChannel{};
	if(g_Config.m_SvStealTeeDiscordLogs)
		log_info("braintee-discord", "asynchronous Discord logging enabled for %s", ServerPrefix().c_str());
}

void CStealTeeDiscordLogger::OnTick()
{
	if(!m_pGameContext || !m_pHttp)
		return;
	for(size_t Index = 0; Index < ChannelIndex(EChannel::NUM); Index++)
		ProcessChannel(static_cast<EChannel>(Index));
}

void CStealTeeDiscordLogger::LogChat(int ClientId, const char *pMessage, bool TeamChat)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	char aMessage[1800];
	str_format(aMessage, sizeof(aMessage), "[%s] %s (cid=%d): %s",
		TeamChat ? "TEAM" : "ALL",
		m_pGameContext->Server()->ClientName(ClientId),
		ClientId,
		pMessage ? pMessage : "");
	Enqueue(EChannel::CHAT, aMessage);
}

void CStealTeeDiscordLogger::LogPurchase(int ClientId, const char *pLogin, const char *pDefinitionId, const char *pName, int64_t Cost, int64_t Balance)
{
	if(!m_pGameContext)
		return;
	char aMessage[1800];
	str_format(aMessage, sizeof(aMessage), "PURCHASE nick='%s' cid=%d login='%s' braintee='%s' id='%s' cost=%lld balance=%lld",
		m_pGameContext->Server()->ClientName(ClientId), ClientId, pLogin ? pLogin : "", pName ? pName : "", pDefinitionId ? pDefinitionId : "",
		(long long)Cost, (long long)Balance);
	Enqueue(EChannel::PURCHASE, aMessage);
}

void CStealTeeDiscordLogger::LogPossibleDupe(int ClientId, const char *pLogin, const char *pReason, const char *pDetails)
{
	if(!m_pGameContext)
		return;
	const char *pName = ClientId >= 0 && ClientId < MAX_CLIENTS ? m_pGameContext->Server()->ClientName(ClientId) : "<offline>";
	char aMessage[1800];
	str_format(aMessage, sizeof(aMessage), "POSSIBLE DUPE nick='%s' cid=%d login='%s' reason='%s' details='%s'",
		pName, ClientId, pLogin ? pLogin : "", pReason ? pReason : "", pDetails ? pDetails : "");
	Enqueue(EChannel::DUPE, aMessage);
}

void CStealTeeDiscordLogger::LogCasinoBet(int ClientId, const char *pLogin, const char *pDefinitionId, const char *pName, int RoundId, const char *pBet)
{
	if(!m_pGameContext)
		return;
	char aMessage[1800];
	str_format(aMessage, sizeof(aMessage), "BET nick='%s' cid=%d login='%s' round=%d braintee='%s' id='%s' choice='%s'",
		m_pGameContext->Server()->ClientName(ClientId), ClientId, pLogin ? pLogin : "", RoundId,
		pName ? pName : "", pDefinitionId ? pDefinitionId : "", pBet ? pBet : "");
	Enqueue(EChannel::CASINO, aMessage);
}

void CStealTeeDiscordLogger::LogCasinoResult(int RoundId, int Result, const char *pColor, const char *pParity, int Wagers, int Winners)
{
	char aMessage[1024];
	str_format(aMessage, sizeof(aMessage), "RESULT round=%d number=%d color=%s parity=%s bets=%d winners=%d",
		RoundId, Result, pColor, pParity, Wagers, Winners);
	Enqueue(EChannel::CASINO, aMessage);
}

void CStealTeeDiscordLogger::LogBotAttack(const char *pReason)
{
	char aMessage[1024];
	str_format(aMessage, sizeof(aMessage), "ATTACK MODE reason='%s' duration=%d sec",
		pReason ? pReason : "", g_Config.m_SvStealTeeAntibotAttackSeconds);
	Enqueue(EChannel::BOT, aMessage);
}

void CStealTeeDiscordLogger::LogBotBans(const char *pReason, const std::vector<std::string> &vAddresses)
{
	std::string Addresses;
	const size_t Limit = std::min<size_t>(vAddresses.size(), 12);
	for(size_t Index = 0; Index < Limit; Index++)
	{
		if(!Addresses.empty())
			Addresses.append(", ");
		Addresses.append(vAddresses[Index]);
	}
	if(vAddresses.size() > Limit)
	{
		char aMore[64];
		str_format(aMore, sizeof(aMore), ", +%d more", (int)(vAddresses.size() - Limit));
		Addresses.append(aMore);
	}

	char aMessage[1800];
	str_format(aMessage, sizeof(aMessage), "BOT BAN reason='%s' duration=%d min addresses=%d [%s]",
		pReason ? pReason : "", g_Config.m_SvStealTeeAntibotBanMinutes, (int)vAddresses.size(), Addresses.c_str());
	Enqueue(EChannel::BOT, aMessage);
}
