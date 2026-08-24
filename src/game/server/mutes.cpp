/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#include "gamecontext.h"

#include <base/log.h>
#include <base/net.h>
#include <base/time.h>

#include <engine/shared/config.h>
#include <engine/storage.h>

#include <sqlite3.h>

namespace
{
static constexpr const char *SHARED_PUNISHMENTS_DATABASE = "braintee_punishments.sqlite3";

class CSqliteStatement
{
	sqlite3_stmt *m_pStatement = nullptr;

public:
	~CSqliteStatement()
	{
		if(m_pStatement)
			sqlite3_finalize(m_pStatement);
	}

	sqlite3_stmt **Out() { return &m_pStatement; }
	sqlite3_stmt *Get() const { return m_pStatement; }
};

bool SqlExec(sqlite3 *pDatabase, const char *pSql, const char *pAction)
{
	char *pError = nullptr;
	const int Result = sqlite3_exec(pDatabase, pSql, nullptr, nullptr, &pError);
	if(Result == SQLITE_OK)
		return true;
	log_error("shared_punishments", "failed to %s: %s", pAction, pError ? pError : sqlite3_errmsg(pDatabase));
	sqlite3_free(pError);
	return false;
}

bool Prepare(sqlite3 *pDatabase, const char *pSql, CSqliteStatement &Statement)
{
	if(sqlite3_prepare_v2(pDatabase, pSql, -1, Statement.Out(), nullptr) == SQLITE_OK)
		return true;
	log_error("shared_punishments", "failed to prepare mute query: %s", sqlite3_errmsg(pDatabase));
	return false;
}

void AddressString(const NETADDR &Addr, char *pBuffer, int BufferSize)
{
	NETADDR KeyAddr = Addr;
	KeyAddr.port = 0;
	net_addr_str(&KeyAddr, pBuffer, BufferSize, false);
}
}

class CSharedMuteDatabase
{
	sqlite3 *m_pDatabase = nullptr;

public:
	explicit CSharedMuteDatabase(const char *pPath)
	{
		if(sqlite3_open_v2(pPath, &m_pDatabase, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
		{
			log_error("shared_punishments", "failed to open '%s': %s", pPath, m_pDatabase ? sqlite3_errmsg(m_pDatabase) : "unknown error");
			if(m_pDatabase)
				sqlite3_close(m_pDatabase);
			m_pDatabase = nullptr;
			return;
		}
		sqlite3_busy_timeout(m_pDatabase, 1000);
		SqlExec(m_pDatabase, "PRAGMA journal_mode=WAL;", "enable WAL");
		SqlExec(m_pDatabase, "PRAGMA synchronous=NORMAL;", "set synchronous mode");
		if(!SqlExec(m_pDatabase,
			   "CREATE TABLE IF NOT EXISTS shared_mutes ("
			   " kind TEXT NOT NULL, address TEXT NOT NULL, expires INTEGER NOT NULL,"
			   " reason TEXT NOT NULL, client_name TEXT NOT NULL,"
			   " name_known INTEGER NOT NULL, initial_delay INTEGER NOT NULL,"
			   " login TEXT NOT NULL DEFAULT '', timeout_hash TEXT NOT NULL DEFAULT '',"
			   " PRIMARY KEY(kind,address)"
			   ");"
			   "CREATE INDEX IF NOT EXISTS idx_shared_mutes_expiry ON shared_mutes(expires);",
			   "create mute schema"))
		{
			sqlite3_close(m_pDatabase);
			m_pDatabase = nullptr;
			return;
		}
		// Compatible migration for databases created before identity-aware mutes.
		sqlite3_exec(m_pDatabase, "ALTER TABLE shared_mutes ADD COLUMN login TEXT NOT NULL DEFAULT '';", nullptr, nullptr, nullptr);
		sqlite3_exec(m_pDatabase, "ALTER TABLE shared_mutes ADD COLUMN timeout_hash TEXT NOT NULL DEFAULT '';", nullptr, nullptr, nullptr);
		sqlite3_busy_timeout(m_pDatabase, 250);
	}

	~CSharedMuteDatabase()
	{
		if(m_pDatabase)
			sqlite3_close(m_pDatabase);
	}

	sqlite3 *Handle() const { return m_pDatabase; }
};

static NETADDR KeyAddress(NETADDR Addr)
{
	if(Addr.type == NETTYPE_WEBSOCKET_IPV4)
	{
		Addr.type = NETTYPE_IPV4;
	}
	else if(Addr.type == NETTYPE_WEBSOCKET_IPV6)
	{
		Addr.type = NETTYPE_IPV6;
	}
	Addr.port = 0;
	return Addr;
}

int CMute::SecondsLeft() const
{
	return m_Expire - time_timestamp();
}

CMutes::CMutes(const char *pSystemName) :
	m_pSystemName(pSystemName)
{
}

void CMutes::InitShared(IStorage *pStorage)
{
	if(!pStorage)
		return;
	char aPath[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, SHARED_PUNISHMENTS_DATABASE, aPath, sizeof(aPath));
	m_pSharedDatabase = std::make_shared<CSharedMuteDatabase>(aPath);
	for(const auto &[Addr, Mute] : m_Mutes)
		PersistMute(Addr, Mute);
	m_LastSharedSync = 0;
	SyncShared(true);
}

void CMutes::PersistMute(const NETADDR &Addr, const CMute &Mute)
{
	if(!m_pSharedDatabase || !m_pSharedDatabase->Handle())
		return;
	CSqliteStatement Statement;
	if(!Prepare(m_pSharedDatabase->Handle(),
		   "INSERT INTO shared_mutes(kind,address,expires,reason,client_name,name_known,initial_delay,login,timeout_hash)"
		   " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)"
		   " ON CONFLICT(kind,address) DO UPDATE SET"
		   " reason=CASE WHEN excluded.expires>=shared_mutes.expires THEN excluded.reason ELSE shared_mutes.reason END,"
		   " client_name=CASE WHEN excluded.expires>=shared_mutes.expires THEN excluded.client_name ELSE shared_mutes.client_name END,"
		   " name_known=CASE WHEN excluded.expires>=shared_mutes.expires THEN excluded.name_known ELSE shared_mutes.name_known END,"
		   " initial_delay=CASE WHEN excluded.expires>=shared_mutes.expires THEN excluded.initial_delay ELSE shared_mutes.initial_delay END,"
		   " login=excluded.login,timeout_hash=excluded.timeout_hash,"
		   " expires=MAX(shared_mutes.expires,excluded.expires)",
		   Statement))
		return;
	char aAddress[NETADDR_MAXSTRSIZE];
	AddressString(Addr, aAddress, sizeof(aAddress));
	sqlite3_bind_text(Statement.Get(), 1, m_pSystemName, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 2, aAddress, -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(Statement.Get(), 3, Mute.m_Expire);
	sqlite3_bind_text(Statement.Get(), 4, Mute.m_aReason, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 5, Mute.m_aClientName, -1, SQLITE_TRANSIENT);
	sqlite3_bind_int(Statement.Get(), 6, Mute.m_NameKnown ? 1 : 0);
	sqlite3_bind_int(Statement.Get(), 7, Mute.m_InitialDelay ? 1 : 0);
	sqlite3_bind_text(Statement.Get(), 8, Mute.m_aLogin, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 9, Mute.m_aTimeoutHash, -1, SQLITE_TRANSIENT);
	if(sqlite3_step(Statement.Get()) != SQLITE_DONE)
		log_warn("shared_punishments", "failed to persist %s mute: %s", m_pSystemName, sqlite3_errmsg(m_pSharedDatabase->Handle()));
}

void CMutes::DeleteSharedMute(const NETADDR &Addr)
{
	if(!m_pSharedDatabase || !m_pSharedDatabase->Handle())
		return;
	CSqliteStatement Statement;
	if(!Prepare(m_pSharedDatabase->Handle(), "DELETE FROM shared_mutes WHERE kind=?1 AND address=?2", Statement))
		return;
	char aAddress[NETADDR_MAXSTRSIZE];
	AddressString(Addr, aAddress, sizeof(aAddress));
	sqlite3_bind_text(Statement.Get(), 1, m_pSystemName, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 2, aAddress, -1, SQLITE_TRANSIENT);
	if(sqlite3_step(Statement.Get()) != SQLITE_DONE)
		log_warn("shared_punishments", "failed to delete %s mute: %s", m_pSystemName, sqlite3_errmsg(m_pSharedDatabase->Handle()));
}

void CMutes::SyncShared(bool Force)
{
	if(!m_pSharedDatabase || !m_pSharedDatabase->Handle())
		return;
	const int64_t Now = time_timestamp();
	if(!Force && m_LastSharedSync == Now)
		return;
	m_LastSharedSync = Now;

	CSqliteStatement Statement;
	if(!Prepare(m_pSharedDatabase->Handle(),
		   "SELECT address,expires,reason,client_name,name_known,initial_delay,login,timeout_hash"
		   " FROM shared_mutes WHERE kind=?1 AND expires>?2",
		   Statement))
		return;
	sqlite3_bind_text(Statement.Get(), 1, m_pSystemName, -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(Statement.Get(), 2, Now);

	std::map<NETADDR, CMute> SharedMutes;
	int StepResult;
	while((StepResult = sqlite3_step(Statement.Get())) == SQLITE_ROW)
	{
		const unsigned char *pAddress = sqlite3_column_text(Statement.Get(), 0);
		if(!pAddress)
			continue;
		NETADDR Addr;
		if(net_addr_from_str(&Addr, (const char *)pAddress) != 0)
			continue;
		CMute Mute{};
		Mute.m_Initialized = true;
		Mute.m_Expire = sqlite3_column_int64(Statement.Get(), 1);
		const unsigned char *pReason = sqlite3_column_text(Statement.Get(), 2);
		const unsigned char *pClientName = sqlite3_column_text(Statement.Get(), 3);
		str_copy(Mute.m_aReason, pReason ? (const char *)pReason : "");
		str_copy(Mute.m_aClientName, pClientName ? (const char *)pClientName : "");
		Mute.m_NameKnown = sqlite3_column_int(Statement.Get(), 4) != 0;
		Mute.m_InitialDelay = sqlite3_column_int(Statement.Get(), 5) != 0;
		const unsigned char *pLogin = sqlite3_column_text(Statement.Get(), 6);
		const unsigned char *pTimeoutHash = sqlite3_column_text(Statement.Get(), 7);
		str_copy(Mute.m_aLogin, pLogin ? (const char *)pLogin : "");
		str_copy(Mute.m_aTimeoutHash, pTimeoutHash ? (const char *)pTimeoutHash : "");
		SharedMutes[KeyAddress(Addr)] = Mute;
	}
	if(StepResult != SQLITE_DONE)
	{
		log_warn("shared_punishments", "failed to load %s mutes: %s", m_pSystemName, sqlite3_errmsg(m_pSharedDatabase->Handle()));
		return;
	}
	m_Mutes = std::move(SharedMutes);

	CSqliteStatement Cleanup;
	if(Prepare(m_pSharedDatabase->Handle(), "DELETE FROM shared_mutes WHERE kind=?1 AND expires<=?2", Cleanup))
	{
		sqlite3_bind_text(Cleanup.Get(), 1, m_pSystemName, -1, SQLITE_TRANSIENT);
		sqlite3_bind_int64(Cleanup.Get(), 2, Now);
		sqlite3_step(Cleanup.Get());
	}
}

bool CMutes::Mute(const NETADDR *pAddr, int Seconds, const char *pReason, const char *pClientName, bool InitialDelay, const char *pLogin, const char *pTimeoutHash)
{
	if(!in_range(Seconds, 1, 365 * 24 * 60 * 60))
	{
		log_info(m_pSystemName, "Invalid mute duration: %d", Seconds);
		return false;
	}

	// Find a matching mute for this IP, update expiration time if found
	const int64_t Expire = time_timestamp() + Seconds;
	CMute &Mute = m_Mutes[KeyAddress(*pAddr)];
	if(pLogin)
		str_copy(Mute.m_aLogin, pLogin);
	if(pTimeoutHash)
		str_copy(Mute.m_aTimeoutHash, pTimeoutHash);
	if(!Mute.m_Initialized)
	{
		Mute.m_Initialized = true;
		Mute.m_Expire = Expire;
		str_copy(Mute.m_aReason, pReason);
		Mute.m_InitialDelay = InitialDelay;
		if(pClientName)
		{
			str_copy(Mute.m_aClientName, pClientName);
			Mute.m_NameKnown = true;
		}
		else
		{
			Mute.m_aClientName[0] = '\0';
			Mute.m_NameKnown = false;
		}

		PersistMute(KeyAddress(*pAddr), Mute);
		return true;
	}
	if(Expire > Mute.m_Expire)
	{
		Mute.m_Expire = Expire;
		str_copy(Mute.m_aReason, pReason);
		Mute.m_InitialDelay = InitialDelay;
	}
	PersistMute(KeyAddress(*pAddr), Mute);
	return true;
}

void CMutes::UnmuteIndex(int Index)
{
	if(Index < 0 || Index >= (int)m_Mutes.size())
	{
		log_info(m_pSystemName, "Invalid index to unmute: %d", Index);
		return;
	}
	auto It = std::next(m_Mutes.begin(), Index);
	char aAddrString[NETADDR_MAXSTRSIZE];
	net_addr_str(&It->first, aAddrString, sizeof(aAddrString), false);
	if(It->second.m_NameKnown)
		log_info(m_pSystemName, "Unmuted: '%s' (<{%s}>)", It->second.m_aClientName, aAddrString);
	else
		log_info(m_pSystemName, "Unmuted: (unknown) (<{%s}>)", aAddrString);
	DeleteSharedMute(It->first);
	m_Mutes.erase(It);
}

void CMutes::UnmuteAddr(const NETADDR *pAddr)
{
	NETADDR KeyAddr = KeyAddress(*pAddr);
	char aAddrString[NETADDR_MAXSTRSIZE];
	net_addr_str(&KeyAddr, aAddrString, sizeof(aAddrString), false);
	auto It = m_Mutes.find(KeyAddr);
	if(It == m_Mutes.end())
	{
		log_info(m_pSystemName, "No mutes for this IP address found: %s", aAddrString);
		return;
	}
	if(It->second.m_NameKnown)
		log_info(m_pSystemName, "Unmuted: '%s' (<{%s}>)", It->second.m_aClientName, aAddrString);
	else
		log_info(m_pSystemName, "Unmuted: (unknown) (<{%s}>)", aAddrString);
	DeleteSharedMute(KeyAddr);
	m_Mutes.erase(It);
}

std::optional<CMute> CMutes::IsMuted(const NETADDR *pAddr, bool RespectInitialDelay, const char *pLogin, const char *pTimeoutHash, const char *pNickname)
{
	SyncShared();
	const NETADDR CurrentAddr = KeyAddress(*pAddr);
	auto It = m_Mutes.find(CurrentAddr);
	if(It == m_Mutes.end())
	{
		auto Candidate = m_Mutes.end();
		if(pTimeoutHash && pTimeoutHash[0])
		{
			Candidate = std::find_if(m_Mutes.begin(), m_Mutes.end(), [&](const auto &Entry) { return Entry.second.m_aTimeoutHash[0] && str_comp(pTimeoutHash, Entry.second.m_aTimeoutHash) == 0; });
		}
		if(Candidate == m_Mutes.end() && pLogin && pLogin[0])
		{
			Candidate = std::find_if(m_Mutes.begin(), m_Mutes.end(), [&](const auto &Entry) { return Entry.second.m_aLogin[0] && str_comp_nocase(pLogin, Entry.second.m_aLogin) == 0; });
		}
		if(Candidate != m_Mutes.end())
		{
			CMute Rebound = Candidate->second;
			DeleteSharedMute(Candidate->first);
			m_Mutes.erase(Candidate);
			It = m_Mutes.emplace(CurrentAddr, Rebound).first;
			PersistMute(It->first, It->second);
		}
	}
	if(It == m_Mutes.end())
	{
		return std::nullopt;
	}
	bool Changed = false;
	if(pLogin && pLogin[0] && str_comp_nocase(It->second.m_aLogin, pLogin) != 0)
	{
		str_copy(It->second.m_aLogin, pLogin);
		Changed = true;
	}
	if(pTimeoutHash && pTimeoutHash[0] && str_comp(It->second.m_aTimeoutHash, pTimeoutHash) != 0)
	{
		str_copy(It->second.m_aTimeoutHash, pTimeoutHash);
		Changed = true;
	}
	if(pNickname && pNickname[0] && str_comp(It->second.m_aClientName, pNickname) != 0)
	{
		str_copy(It->second.m_aClientName, pNickname);
		It->second.m_NameKnown = true;
		Changed = true;
	}
	if(Changed)
		PersistMute(It->first, It->second);
	if(!RespectInitialDelay && !It->second.m_InitialDelay)
	{
		return std::nullopt;
	}
	return It->second;
}

void CMutes::UnmuteExpired()
{
	SyncShared();
	const int64_t Now = time_timestamp();
	for(auto It = m_Mutes.begin(); It != m_Mutes.end();)
	{
		if(It->second.m_Expire <= Now)
		{
			It = m_Mutes.erase(It);
		}
		else
		{
			++It;
		}
	}
}

void CMutes::Print(int Page) const
{
	if(m_Mutes.empty())
	{
		log_info(m_pSystemName, "The mute list is empty.");
		return;
	}

	static constexpr int ENTRIES_PER_PAGE = 20;
	const int NumPages = std::ceil(m_Mutes.size() / (float)ENTRIES_PER_PAGE);
	if(!in_range(Page, 1, NumPages))
	{
		log_info(m_pSystemName, "Invalid page number. There %s %d %s available.",
			NumPages == 1 ? "is" : "are", NumPages, NumPages == 1 ? "page" : "pages");
		return;
	}

	const int Start = (Page - 1) * ENTRIES_PER_PAGE;
	const int End = Page * ENTRIES_PER_PAGE;

	int Count = 0;
	for(const auto &[Addr, MuteEntry] : m_Mutes)
	{
		if(Count < Start)
		{
			Count++;
			continue;
		}
		else if(Count >= End)
		{
			break;
		}

		char aAddrString[NETADDR_MAXSTRSIZE];
		net_addr_str(&Addr, aAddrString, sizeof(aAddrString), false);

		if(MuteEntry.m_NameKnown)
		{
			log_info(
				m_pSystemName,
				"#%d '%s' (<{%s}>) muted for %d seconds (%s)",
				Count,
				MuteEntry.m_aClientName,
				aAddrString,
				MuteEntry.SecondsLeft(),
				MuteEntry.m_aReason[0] == '\0' ? "No reason given" : MuteEntry.m_aReason);
		}
		else
		{
			log_info(
				m_pSystemName,
				"#%d (unknown) (<{%s}>) muted for %d seconds (%s)",
				Count,
				aAddrString,
				MuteEntry.SecondsLeft(),
				MuteEntry.m_aReason[0] == '\0' ? "No reason given" : MuteEntry.m_aReason);
		}

		Count++;
	}
	log_info(m_pSystemName, "%d %s, showing entries %d - %d (page %d/%d)",
		(int)m_Mutes.size(), m_Mutes.size() == 1 ? "mute" : "mutes", Start, Count - 1, Page, NumPages);
}

void CGameContext::MuteWithMessage(const NETADDR *pAddr, int Seconds, const char *pReason, const char *pDisplayName, int ClientId)
{
	char aLogin[64] = "";
	char aTimeoutHash[SHA256_MAXSTRSIZE] = "";
	if(ClientId >= 0)
		m_StealTeeManager.FillPunishmentIdentity(ClientId, aLogin, sizeof(aLogin), aTimeoutHash, sizeof(aTimeoutHash));
	if(!m_Mutes.Mute(pAddr, Seconds, pReason, pDisplayName, false, aLogin, aTimeoutHash))
	{
		return;
	}

	char aChatMessage[256];
	if(pReason[0] != '\0')
	{
		str_format(aChatMessage, sizeof(aChatMessage), "'%s' has been muted for %d seconds (%s)", pDisplayName, Seconds, pReason);
	}
	else
	{
		str_format(aChatMessage, sizeof(aChatMessage), "'%s' has been muted for %d seconds", pDisplayName, Seconds);
	}
	SendChat(-1, TEAM_ALL, aChatMessage);
}

void CGameContext::VoteMuteWithMessage(const NETADDR *pAddr, int Seconds, const char *pReason, const char *pDisplayName, int ClientId)
{
	char aLogin[64] = "", aTimeoutHash[SHA256_MAXSTRSIZE] = "";
	if(ClientId >= 0)
		m_StealTeeManager.FillPunishmentIdentity(ClientId, aLogin, sizeof(aLogin), aTimeoutHash, sizeof(aTimeoutHash));
	if(!m_VoteMutes.Mute(pAddr, Seconds, pReason, pDisplayName, false, aLogin, aTimeoutHash))
	{
		return;
	}

	char aChatMessage[256];
	if(pReason[0] != '\0')
	{
		str_format(aChatMessage, sizeof(aChatMessage), "'%s' has been banned from voting for %d seconds (%s)", pDisplayName, Seconds, pReason);
	}
	else
	{
		str_format(aChatMessage, sizeof(aChatMessage), "'%s' has been banned from voting for %d seconds", pDisplayName, Seconds);
	}
	SendChat(-1, TEAM_ALL, aChatMessage);
}

void CGameContext::ConMute(IConsole::IResult *pResult, void *pUserData)
{
	log_info("mutes", "This command is deprecated. Use either 'muteid <client_id> <seconds> <reason>' or 'muteip <ip> <seconds> <reason>'");
}

void CGameContext::ConMuteId(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	const int Victim = pResult->GetVictim();
	if(!CheckClientId(Victim) || !pSelf->m_apPlayers[Victim])
	{
		log_info("mutes", "Client ID not found: %d", Victim);
		return;
	}

	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "";
	pSelf->MuteWithMessage(pSelf->Server()->ClientAddr(Victim), pResult->GetInteger(1), pReason, pSelf->Server()->ClientName(Victim), Victim);
}

void CGameContext::ConMuteIp(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	NETADDR Addr;
	if(net_addr_from_str(&Addr, pResult->GetString(0)) != 0)
	{
		log_info("mutes", "Invalid IP address to mute: %s", pResult->GetString(0));
		return;
	}

	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "";

	pSelf->m_Mutes.Mute(&Addr, pResult->GetInteger(1), pReason, nullptr, false);
}

void CGameContext::ConUnmute(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	pSelf->m_Mutes.UnmuteIndex(pResult->GetInteger(0));
}

void CGameContext::ConUnmuteId(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	const int Victim = pResult->GetVictim();
	if(!CheckClientId(Victim) || !pSelf->m_apPlayers[Victim])
	{
		log_info("mutes", "Client ID not found: %d", Victim);
		return;
	}

	pSelf->m_Mutes.UnmuteAddr(pSelf->Server()->ClientAddr(Victim));
}

void CGameContext::ConUnmuteIp(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	NETADDR Addr;
	if(net_addr_from_str(&Addr, pResult->GetString(0)) != 0)
	{
		log_info("mutes", "Invalid IP address to unmute: %s", pResult->GetString(0));
		return;
	}

	pSelf->m_Mutes.UnmuteAddr(&Addr);
}

void CGameContext::ConMutes(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	pSelf->m_Mutes.Print(pResult->NumArguments() > 0 ? pResult->GetInteger(0) : 1);
}

void CGameContext::ConVoteMute(IConsole::IResult *pResult, void *pUserData)
{
	log_info("votemutes", "Use either 'vote_muteid <client_id> <seconds> <reason>' or 'vote_muteip <ip> <seconds> <reason>'");
}

void CGameContext::ConVoteMuteId(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	const int Victim = pResult->GetVictim();
	if(!CheckClientId(Victim) || !pSelf->m_apPlayers[Victim])
	{
		log_info("votemutes", "Client ID not found: %d", Victim);
		return;
	}

	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "";
	pSelf->VoteMuteWithMessage(pSelf->Server()->ClientAddr(Victim), pResult->GetInteger(1), pReason, pSelf->Server()->ClientName(Victim), Victim);
}

void CGameContext::ConVoteMuteIp(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	NETADDR Addr;
	if(net_addr_from_str(&Addr, pResult->GetString(0)) != 0)
	{
		log_info("votemutes", "Invalid IP address to mute: %s", pResult->GetString(0));
		return;
	}

	const char *pReason = pResult->NumArguments() > 2 ? pResult->GetString(2) : "";

	pSelf->m_VoteMutes.Mute(&Addr, pResult->GetInteger(1), pReason, nullptr, false);
}

void CGameContext::ConVoteUnmute(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	pSelf->m_VoteMutes.UnmuteIndex(pResult->GetInteger(0));
}

void CGameContext::ConVoteUnmuteId(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	const int Victim = pResult->GetVictim();
	if(!CheckClientId(Victim) || !pSelf->m_apPlayers[Victim])
	{
		log_info("votemutes", "Client ID not found: %d", Victim);
		return;
	}

	pSelf->m_VoteMutes.UnmuteAddr(pSelf->Server()->ClientAddr(Victim));
}

void CGameContext::ConVoteUnmuteIp(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	NETADDR Addr;
	if(net_addr_from_str(&Addr, pResult->GetString(0)) != 0)
	{
		log_info("votemutes", "Invalid IP address to unmute: %s", pResult->GetString(0));
		return;
	}

	pSelf->m_VoteMutes.UnmuteAddr(&Addr);
}

void CGameContext::ConVoteMutes(IConsole::IResult *pResult, void *pUserData)
{
	CGameContext *pSelf = (CGameContext *)pUserData;

	pSelf->m_VoteMutes.Print(pResult->NumArguments() > 0 ? pResult->GetInteger(0) : 1);
}
