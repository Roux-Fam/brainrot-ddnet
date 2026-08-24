#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DISCORD_LOGGER_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DISCORD_LOGGER_H

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class CGameContext;
class CHttpRequest;
class IHttp;

class CBrainTeeDiscordLogger
{
	enum class EChannel
	{
		CHAT,
		PURCHASE,
		DUPE,
		CASINO,
		BOT,
		NUM,
	};

	struct SChannel
	{
		std::deque<std::string> m_Queue;
		std::shared_ptr<CHttpRequest> m_pRequest;
		std::string m_InFlightMessage;
		int m_RetryCount = 0;
		int m_DroppedEvents = 0;
		int64_t m_NextAttemptTick = 0;
	};

	static constexpr size_t MAX_QUEUE_SIZE = 500;
	static constexpr size_t MAX_DISCORD_CONTENT_BYTES = 1800;
	static constexpr int MAX_BATCH_LINES = 15;
	static constexpr size_t ChannelIndex(EChannel Channel) { return static_cast<size_t>(Channel); }

	CGameContext *m_pGameContext = nullptr;
	IHttp *m_pHttp = nullptr;
	std::array<SChannel, static_cast<size_t>(EChannel::NUM)> m_aChannels;

	const char *Webhook(EChannel Channel) const;
	const char *Username(EChannel Channel) const;
	std::string ServerPrefix() const;
	static std::string Sanitize(const char *pText, size_t MaxBytes);
	void Enqueue(EChannel Channel, const char *pMessage);
	void BuildBatch(EChannel Channel);
	void StartRequest(EChannel Channel);
	void ProcessChannel(EChannel Channel);

public:
	void Init(CGameContext *pGameContext, IHttp *pHttp);
	void OnTick();

	void LogChat(int ClientId, const char *pMessage, bool TeamChat);
	void LogPurchase(int ClientId, const char *pLogin, const char *pDefinitionId, const char *pName, int64_t Cost, int64_t Balance);
	void LogPossibleDupe(int ClientId, const char *pLogin, const char *pReason, const char *pDetails);
	void LogCasinoBet(int ClientId, const char *pLogin, const char *pDefinitionId, const char *pName, int RoundId, const char *pBet);
	void LogCasinoResult(int RoundId, int Result, const char *pColor, const char *pParity, int Wagers, int Winners);
	void LogBotAttack(const char *pReason);
	void LogBotBans(const char *pReason, const std::vector<std::string> &vAddresses);
};

#endif
