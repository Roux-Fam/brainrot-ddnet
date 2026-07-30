#include "braintee_antibot.h"

#include "braintee_account.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/server.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace
{
constexpr int64_t JOIN_WINDOW_MS = 2000;
constexpr int64_t CHAT_WINDOW_MS = 3000;
constexpr int64_t SHARED_HISTORY_MS = 60000;
constexpr int64_t TRUST_DURATION_MS = 30LL * 24 * 60 * 60 * 1000;
constexpr int64_t MAINTENANCE_INTERVAL_MS = 1000;
constexpr int64_t CLEANUP_INTERVAL_MS = 30000;
constexpr size_t MAX_JOIN_SAMPLES = 512;
constexpr size_t MAX_CHAT_SAMPLES = 1024;
constexpr const char *SHARED_DATABASE_FILE = "braintee_antibot.sqlite3";

class CSqliteStatement
{
	sqlite3_stmt *m_pStatement = nullptr;

public:
	~CSqliteStatement()
	{
		if(m_pStatement)
			sqlite3_finalize(m_pStatement);
	}

	sqlite3_stmt **Address() { return &m_pStatement; }
	sqlite3_stmt *Get() const { return m_pStatement; }
};

int64_t NowMilliseconds()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::system_clock::now().time_since_epoch())
		.count();
}

bool SqlExec(sqlite3 *pDatabase, const char *pSql, const char *pContext)
{
	char *pError = nullptr;
	const int Result = sqlite3_exec(pDatabase, pSql, nullptr, nullptr, &pError);
	if(Result == SQLITE_OK)
		return true;
	if(Result == SQLITE_BUSY || Result == SQLITE_LOCKED)
	{
		if(pError)
			sqlite3_free(pError);
		return false;
	}
	log_error("braintee_antibot", "%s: %s", pContext, pError ? pError : sqlite3_errmsg(pDatabase));
	if(pError)
		sqlite3_free(pError);
	return false;
}

bool Prepare(sqlite3 *pDatabase, const char *pSql, CSqliteStatement &Statement)
{
	return pDatabase &&
		sqlite3_prepare_v2(pDatabase, pSql, -1, Statement.Address(), nullptr) == SQLITE_OK;
}

bool IsJoinColumn(const char *pColumn)
{
	return pColumn &&
		(str_comp(pColumn, "ip") == 0 ||
			str_comp(pColumn, "subnet") == 0 ||
			str_comp(pColumn, "fingerprint") == 0 ||
			str_comp(pColumn, "name_shape") == 0 ||
			str_comp(pColumn, "numbered_key") == 0);
}

bool IsAsciiVowel(char Character)
{
	return Character == 'a' || Character == 'e' || Character == 'i' || Character == 'o' || Character == 'u' || Character == 'y';
}

bool ContainsKeyboardFragment(const std::string &Name)
{
	static const char *const s_apFragments[] = {
		"qwe", "wer", "ert", "asd", "sdf", "dfg", "fgh", "jkl", "zxc", "xcv", "cvb"};
	for(const char *pFragment : s_apFragments)
	{
		if(Name.find(pFragment) != std::string::npos)
			return true;
	}
	return false;
}

int CountCommonBigrams(const std::string &Name)
{
	static const char *const s_apBigrams[] = {
		"th", "he", "in", "er", "an", "re", "on", "at", "en", "nd", "ti", "es",
		"or", "te", "of", "ed", "is", "it", "al", "ar", "st", "to", "nt", "ng",
		"se", "ha", "as", "ou", "io", "le", "ve", "co", "me", "de", "hi", "ri",
		"ro", "ic", "ne", "ea", "ra", "ce", "li", "ch", "ll", "be", "ma", "si",
		"om", "ur", "la", "el", "ke", "ge"};
	int Count = 0;
	for(size_t i = 1; i < Name.size(); i++)
	{
		const std::string Bigram = Name.substr(i - 1, 2);
		for(const char *pCommon : s_apBigrams)
		{
			if(Bigram == pCommon)
			{
				Count++;
				break;
			}
		}
	}
	return Count;
}

bool IsIgnoredChatCodepoint(int Codepoint)
{
	if(Codepoint <= 0x20)
		return true;
	if(Codepoint < 0x80)
		return !((Codepoint >= 'a' && Codepoint <= 'z') ||
			(Codepoint >= '0' && Codepoint <= '9'));
	return (Codepoint >= 0x2000 && Codepoint <= 0x206f) ||
		(Codepoint >= 0x2e00 && Codepoint <= 0x2e7f) ||
		(Codepoint >= 0x3000 && Codepoint <= 0x303f) ||
		(Codepoint >= 0xfe10 && Codepoint <= 0xfe1f) ||
		(Codepoint >= 0xfe30 && Codepoint <= 0xfe4f) ||
		(Codepoint >= 0xff01 && Codepoint <= 0xff0f) ||
		(Codepoint >= 0xff1a && Codepoint <= 0xff20) ||
		(Codepoint >= 0xff3b && Codepoint <= 0xff40) ||
		(Codepoint >= 0xff5b && Codepoint <= 0xff65);
}

char NameCodepointClass(int Codepoint)
{
	if((Codepoint >= 'a' && Codepoint <= 'z') || (Codepoint >= 'A' && Codepoint <= 'Z'))
		return 'A';
	if(Codepoint >= '0' && Codepoint <= '9')
		return 'D';
	if((Codepoint >= 0x0400 && Codepoint <= 0x052f) ||
		(Codepoint >= 0x2de0 && Codepoint <= 0x2dff) ||
		(Codepoint >= 0xa640 && Codepoint <= 0xa69f))
		return 'R';
	if((Codepoint >= 0x3400 && Codepoint <= 0x4dbf) ||
		(Codepoint >= 0x4e00 && Codepoint <= 0x9fff) ||
		(Codepoint >= 0xf900 && Codepoint <= 0xfaff))
		return 'C';
	if((Codepoint >= 0x00c0 && Codepoint <= 0x024f) ||
		(Codepoint >= 0x1e00 && Codepoint <= 0x1eff))
		return 'L';
	if(Codepoint <= 0x20)
		return 'S';
	if(Codepoint < 0x80)
		return 'P';
	return 'U';
}

void AddUnique(std::vector<std::string> &vValues, const std::string &Value)
{
	if(Value.empty() || std::find(vValues.begin(), vValues.end(), Value) != vValues.end())
		return;
	vValues.push_back(Value);
}
}

CBrainTeeAntiBot::~CBrainTeeAntiBot()
{
	CloseSharedDatabase();
}

void CBrainTeeAntiBot::Init(CGameContext *pGameContext)
{
	CloseSharedDatabase();
	m_pGameContext = pGameContext;
	m_vJoinSamples.clear();
	m_vChatSamples.clear();
	m_aClientStates = {};
	m_NextMaintenanceTime = 0;
	m_NextCleanupTime = 0;
	m_AttackUntil = 0;
	m_LastGlobalJoinCount = 0;
	m_LastGlobalDistinctAddresses = 0;
	OpenSharedDatabase();
}

bool CBrainTeeAntiBot::IsExempt(int ClientId) const
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS || m_pGameContext->Server()->ClientSlotEmpty(ClientId))
		return true;
	if(m_pGameContext->Server()->GetAuthedState(ClientId) != AUTHED_NO)
		return true;
	const CBrainTeeAccountManager *pAccounts = m_pGameContext->BrainTeeManager()->Accounts();
	return pAccounts && pAccounts->IsLoggedIn(ClientId);
}

bool CBrainTeeAntiBot::IsActiveSampleClient(int ClientId, const NETADDR &Addr) const
{
	return m_pGameContext &&
		ClientId >= 0 &&
		ClientId < MAX_CLIENTS &&
		!m_pGameContext->Server()->ClientSlotEmpty(ClientId) &&
		net_addr_comp_noport(m_pGameContext->Server()->ClientAddr(ClientId), &Addr) == 0;
}

std::string CBrainTeeAntiBot::AddressString(const NETADDR &Addr)
{
	char aAddress[NETADDR_MAXSTRSIZE];
	net_addr_str(&Addr, aAddress, sizeof(aAddress), false);
	return aAddress;
}

std::string CBrainTeeAntiBot::AddressSubnet(const NETADDR &Addr)
{
	char aSubnet[96];
	if(Addr.type == NETTYPE_IPV4)
	{
		str_format(aSubnet, sizeof(aSubnet), "4:%u.%u.%u",
			(unsigned)Addr.ip[0], (unsigned)Addr.ip[1], (unsigned)Addr.ip[2]);
	}
	else if(Addr.type == NETTYPE_IPV6)
	{
		str_format(aSubnet, sizeof(aSubnet), "6:%02x%02x:%02x%02x:%02x%02x:%02x%02x",
			(unsigned)Addr.ip[0], (unsigned)Addr.ip[1], (unsigned)Addr.ip[2], (unsigned)Addr.ip[3],
			(unsigned)Addr.ip[4], (unsigned)Addr.ip[5], (unsigned)Addr.ip[6], (unsigned)Addr.ip[7]);
	}
	else
	{
		str_format(aSubnet, sizeof(aSubnet), "x:%s", AddressString(Addr).c_str());
	}
	return aSubnet;
}

int CBrainTeeAntiBot::NameSuspicion(const char *pName, std::string *pNumberedNameKey) const
{
	if(pNumberedNameKey)
		pNumberedNameKey->clear();
	if(!pName || !pName[0])
		return 0;

	char aLowerName[MAX_NAME_LENGTH * 4];
	str_utf8_tolower(pName, aLowerName, sizeof(aLowerName));
	const std::string Name = aLowerName;

	int Suspicion = 0;
	if(Name.size() >= 4 && Name.compare(0, 3, "bot") == 0)
	{
		bool HasDigit = false;
		bool ValidBotSuffix = true;
		for(size_t i = 3; i < Name.size(); i++)
		{
			const unsigned char Character = Name[i];
			if(Character >= '0' && Character <= '9')
				HasDigit = true;
			else if(Character != ' ' && Character != '_' && Character != '-' && Character != '.' &&
				Character != '#' && Character != '(' && Character != ')' && Character != '[' && Character != ']')
				ValidBotSuffix = false;
		}
		if(HasDigit && ValidBotSuffix)
			Suspicion = 4;
	}

	if(Name[0] == '(')
	{
		size_t Position = 1;
		int Digits = 0;
		while(Position < Name.size() && Name[Position] >= '0' && Name[Position] <= '9' && Digits < 4)
		{
			Position++;
			Digits++;
		}
		if(Digits > 0 && Position < Name.size() && Name[Position] == ')' && Position + 1 < Name.size())
		{
			if(pNumberedNameKey)
				*pNumberedNameKey = Name.substr(Position + 1);
			Suspicion = std::max(Suspicion, 2);
		}
	}

	if(Name.size() < 5 || Name.size() > 15)
		return Suspicion;

	bool LettersOnly = true;
	int Vowels = 0;
	int CurrentConsonants = 0;
	int MaxConsonants = 0;
	bool aSeen[26] = {};
	int UniqueLetters = 0;
	for(unsigned char Character : Name)
	{
		if(Character < 'a' || Character > 'z')
		{
			LettersOnly = false;
			break;
		}
		if(!aSeen[Character - 'a'])
		{
			aSeen[Character - 'a'] = true;
			UniqueLetters++;
		}
		if(IsAsciiVowel((char)Character))
		{
			Vowels++;
			CurrentConsonants = 0;
		}
		else
		{
			CurrentConsonants++;
			MaxConsonants = std::max(MaxConsonants, CurrentConsonants);
		}
	}
	if(!LettersOnly)
		return Suspicion;

	const int CommonBigrams = CountCommonBigrams(Name);
	const bool ExtremeVowelRatio = Vowels == 0 || Vowels * 5 <= (int)Name.size() || Vowels * 5 >= (int)Name.size() * 4;
	const bool LowLanguageShape =
		CommonBigrams == 0 ||
		(CommonBigrams == 1 && UniqueLetters >= std::max(4, (int)Name.size() - 2));
	if(ContainsKeyboardFragment(Name) || MaxConsonants >= 5 || ExtremeVowelRatio || LowLanguageShape)
		Suspicion = std::max(Suspicion, 1);
	return Suspicion;
}

std::string CBrainTeeAntiBot::BuildNameShape(const char *pName)
{
	if(!pName)
		return {};

	std::string Result;
	const char *pCursor = pName;
	char PreviousClass = 0;
	int RunLength = 0;
	int TotalLength = 0;
	auto FlushRun = [&]() {
		if(!PreviousClass)
			return;
		char aRun[16];
		str_format(aRun, sizeof(aRun), "%c%d", PreviousClass, RunLength);
		Result.append(aRun);
	};

	while(*pCursor && TotalLength < MAX_NAME_LENGTH)
	{
		const int Codepoint = str_utf8_decode(&pCursor);
		if(Codepoint <= 0)
			break;
		const char CurrentClass = NameCodepointClass(Codepoint);
		TotalLength++;
		if(CurrentClass == PreviousClass)
		{
			RunLength++;
		}
		else
		{
			FlushRun();
			PreviousClass = CurrentClass;
			RunLength = 1;
		}
	}
	FlushRun();
	return Result;
}

std::string CBrainTeeAntiBot::BuildFingerprint(int ClientId, bool *pStrong) const
{
	if(pStrong)
		*pStrong = false;
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return {};

	const CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
	char aClan[MAX_CLAN_LENGTH * 4];
	char aSkin[MAX_SKIN_LENGTH * 4];
	str_utf8_tolower(m_pGameContext->Server()->ClientClan(ClientId), aClan, sizeof(aClan));
	str_utf8_tolower(pPlayer->m_TeeInfos.m_aSkinName, aSkin, sizeof(aSkin));

	IServer::CClientInfo Info = {};
	m_pGameContext->Server()->GetClientInfo(ClientId, &Info);
	const int Version = Info.m_GotDDNetVersion ? Info.m_DDNetVersion : VERSION_NONE;
	const char *pVersionString = Info.m_GotDDNetVersion && Info.m_pDDNetVersionStr ? Info.m_pDDNetVersionStr : "";
	const bool Strong =
		aClan[0] != '\0' ||
		pPlayer->m_TeeInfos.m_UseCustomColor ||
		(aSkin[0] != '\0' && str_comp(aSkin, "default") != 0);
	if(pStrong)
		*pStrong = Strong;

	char aFingerprint[512];
	str_format(aFingerprint, sizeof(aFingerprint), "%d|%d|%d|%s|%s|%d|%d|%d|%s",
		m_pGameContext->Server()->IsSixup(ClientId) ? 7 : 6,
		Version,
		m_pGameContext->Server()->ClientCountry(ClientId),
		aClan,
		aSkin,
		pPlayer->m_TeeInfos.m_UseCustomColor ? 1 : 0,
		pPlayer->m_TeeInfos.m_ColorBody,
		pPlayer->m_TeeInfos.m_ColorFeet,
		pVersionString);
	return HashText(aFingerprint);
}

std::string CBrainTeeAntiBot::NormalizeChatMessage(const char *pMessage)
{
	if(!pMessage)
		return {};

	char aLower[1024];
	str_utf8_tolower(pMessage, aLower, sizeof(aLower));

	int aSkeleton[512];
	const int SkeletonLength = str_utf8_to_skeleton(aLower, aSkeleton, std::size(aSkeleton));
	std::string Result;
	Result.reserve((size_t)SkeletonLength * 2);
	int PreviousCodepoint = -1;
	int Repetitions = 0;
	for(int i = 0; i < SkeletonLength; i++)
	{
		const int Codepoint = str_utf8_tolower_codepoint(aSkeleton[i]);
		if(IsIgnoredChatCodepoint(Codepoint))
			continue;
		if(Codepoint == PreviousCodepoint)
			Repetitions++;
		else
		{
			PreviousCodepoint = Codepoint;
			Repetitions = 1;
		}
		if(Repetitions > 2)
			continue;

		char aEncoded[4];
		const int EncodedSize = str_utf8_encode(aEncoded, Codepoint);
		if(EncodedSize > 0)
			Result.append(aEncoded, (size_t)EncodedSize);
	}
	return Result;
}

std::string CBrainTeeAntiBot::HashText(const std::string &Text)
{
	char aHash[SHA256_MAXSTRSIZE];
	sha256_str(sha256(Text.data(), Text.size()), aHash, sizeof(aHash));
	return aHash;
}

void CBrainTeeAntiBot::PruneJoinSamples(int64_t Now)
{
	const int64_t Cutoff = Now - JOIN_WINDOW_MS;
	while(!m_vJoinSamples.empty() && (m_vJoinSamples.front().m_Time < Cutoff || m_vJoinSamples.size() > MAX_JOIN_SAMPLES))
		m_vJoinSamples.pop_front();
}

void CBrainTeeAntiBot::PruneChatSamples(int64_t Now)
{
	const int64_t Cutoff = Now - CHAT_WINDOW_MS;
	while(!m_vChatSamples.empty() && (m_vChatSamples.front().m_Time < Cutoff || m_vChatSamples.size() > MAX_CHAT_SAMPLES))
		m_vChatSamples.pop_front();
}

bool CBrainTeeAntiBot::OpenSharedDatabase()
{
	if(!m_pGameContext || !m_pGameContext->Storage())
		return false;

	char aPath[IO_MAX_PATH_LENGTH];
	m_pGameContext->Storage()->GetCompletePath(IStorage::TYPE_SAVE, SHARED_DATABASE_FILE, aPath, sizeof(aPath));
	if(sqlite3_open_v2(aPath, &m_pDatabase, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
	{
		log_error("braintee_antibot", "failed to open shared state '%s': %s", aPath, m_pDatabase ? sqlite3_errmsg(m_pDatabase) : "unknown error");
		CloseSharedDatabase();
		return false;
	}

	sqlite3_busy_timeout(m_pDatabase, 1000);
	SqlExec(m_pDatabase, "PRAGMA journal_mode=WAL;", "enable WAL");
	SqlExec(m_pDatabase, "PRAGMA synchronous=NORMAL;", "set synchronous mode");
	static const char *pSchema =
		"CREATE TABLE IF NOT EXISTS joins ("
		" id INTEGER PRIMARY KEY AUTOINCREMENT, at_ms INTEGER NOT NULL,"
		" ip TEXT NOT NULL, subnet TEXT NOT NULL, fingerprint TEXT NOT NULL,"
		" name_shape TEXT NOT NULL, numbered_key TEXT NOT NULL,"
		" name_suspicion INTEGER NOT NULL, strong_fingerprint INTEGER NOT NULL,"
		" trusted INTEGER NOT NULL, server_port INTEGER NOT NULL"
		");"
		"CREATE INDEX IF NOT EXISTS idx_antibot_joins_time ON joins(at_ms);"
		"CREATE INDEX IF NOT EXISTS idx_antibot_joins_ip_time ON joins(ip,at_ms);"
		"CREATE INDEX IF NOT EXISTS idx_antibot_joins_fingerprint_time ON joins(fingerprint,at_ms);"
		"CREATE INDEX IF NOT EXISTS idx_antibot_joins_numbered_time ON joins(numbered_key,at_ms);"
		"CREATE TABLE IF NOT EXISTS chats ("
		" id INTEGER PRIMARY KEY AUTOINCREMENT, at_ms INTEGER NOT NULL,"
		" ip TEXT NOT NULL, client_key TEXT NOT NULL, message_hash TEXT NOT NULL,"
		" trusted INTEGER NOT NULL, server_port INTEGER NOT NULL"
		");"
		"CREATE INDEX IF NOT EXISTS idx_antibot_chats_time ON chats(at_ms);"
		"CREATE INDEX IF NOT EXISTS idx_antibot_chats_hash_time ON chats(message_hash,at_ms);"
		"CREATE TABLE IF NOT EXISTS bans ("
		" ip TEXT PRIMARY KEY, expires_ms INTEGER NOT NULL, reason TEXT NOT NULL"
		");"
		"CREATE INDEX IF NOT EXISTS idx_antibot_bans_expiry ON bans(expires_ms);"
		"CREATE TABLE IF NOT EXISTS trusted_ips ("
		" ip TEXT PRIMARY KEY, trusted_until_ms INTEGER NOT NULL, reason TEXT NOT NULL"
		");"
		"CREATE TABLE IF NOT EXISTS state (key TEXT PRIMARY KEY, value INTEGER NOT NULL);";
	if(!SqlExec(m_pDatabase, pSchema, "create shared schema"))
	{
		CloseSharedDatabase();
		return false;
	}
	sqlite3_busy_timeout(m_pDatabase, 25);
	log_info("braintee_antibot", "shared coordinator ready at '%s'", aPath);
	return true;
}

void CBrainTeeAntiBot::CloseSharedDatabase()
{
	if(m_pDatabase)
	{
		sqlite3_close(m_pDatabase);
		m_pDatabase = nullptr;
	}
}

bool CBrainTeeAntiBot::IsTrustedAddress(const std::string &Address, int64_t Now) const
{
	if(!m_pDatabase || Address.empty())
		return false;
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase, "SELECT 1 FROM trusted_ips WHERE ip=?1 AND trusted_until_ms>?2", Statement))
		return false;
	sqlite3_bind_text(Statement.Get(), 1, Address.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(Statement.Get(), 2, Now);
	return sqlite3_step(Statement.Get()) == SQLITE_ROW;
}

void CBrainTeeAntiBot::MarkTrustedAddress(const std::string &Address, int64_t Now, const char *pReason)
{
	if(!m_pDatabase || Address.empty())
		return;
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase,
		   "INSERT INTO trusted_ips(ip,trusted_until_ms,reason) VALUES(?1,?2,?3)"
		   " ON CONFLICT(ip) DO UPDATE SET"
		   " trusted_until_ms=MAX(trusted_until_ms,excluded.trusted_until_ms),"
		   " reason=excluded.reason",
		   Statement))
		return;
	sqlite3_bind_text(Statement.Get(), 1, Address.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(Statement.Get(), 2, Now + TRUST_DURATION_MS);
	sqlite3_bind_text(Statement.Get(), 3, pReason, -1, SQLITE_TRANSIENT);
	sqlite3_step(Statement.Get());
}

void CBrainTeeAntiBot::RecordSharedJoin(const SJoinSample &Sample)
{
	if(!m_pDatabase)
		return;
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase,
		   "INSERT INTO joins(at_ms,ip,subnet,fingerprint,name_shape,numbered_key,"
		   "name_suspicion,strong_fingerprint,trusted,server_port)"
		   " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)",
		   Statement))
		return;
	sqlite3_bind_int64(Statement.Get(), 1, Sample.m_Time);
	sqlite3_bind_text(Statement.Get(), 2, Sample.m_Address.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 3, Sample.m_Subnet.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 4, Sample.m_Fingerprint.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 5, Sample.m_NameShape.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 6, Sample.m_NumberedNameKey.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_int(Statement.Get(), 7, Sample.m_NameSuspicion);
	sqlite3_bind_int(Statement.Get(), 8, Sample.m_StrongFingerprint ? 1 : 0);
	sqlite3_bind_int(Statement.Get(), 9, Sample.m_Trusted ? 1 : 0);
	sqlite3_bind_int(Statement.Get(), 10, m_pGameContext->Server()->Port());
	if(sqlite3_step(Statement.Get()) != SQLITE_DONE)
		log_warn("braintee_antibot", "failed to record shared join: %s", sqlite3_errmsg(m_pDatabase));
}

void CBrainTeeAntiBot::RecordSharedChat(const SChatSample &Sample)
{
	if(!m_pDatabase)
		return;
	char aClientKey[96];
	str_format(aClientKey, sizeof(aClientKey), "%d:%d:%lld",
		m_pGameContext->Server()->Port(), Sample.m_ClientId,
		(long long)m_aClientStates[Sample.m_ClientId].m_EnterTime);
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase,
		   "INSERT INTO chats(at_ms,ip,client_key,message_hash,trusted,server_port)"
		   " VALUES(?1,?2,?3,?4,?5,?6)",
		   Statement))
		return;
	sqlite3_bind_int64(Statement.Get(), 1, Sample.m_Time);
	sqlite3_bind_text(Statement.Get(), 2, Sample.m_Address.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 3, aClientKey, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(Statement.Get(), 4, Sample.m_MessageHash.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_int(Statement.Get(), 5, Sample.m_Trusted ? 1 : 0);
	sqlite3_bind_int(Statement.Get(), 6, m_pGameContext->Server()->Port());
	if(sqlite3_step(Statement.Get()) != SQLITE_DONE)
		log_warn("braintee_antibot", "failed to record shared chat: %s", sqlite3_errmsg(m_pDatabase));
}

int CBrainTeeAntiBot::SharedJoinCount(int64_t Since, const char *pColumn, const std::string &Value, int *pDistinctAddresses) const
{
	if(pDistinctAddresses)
		*pDistinctAddresses = 0;
	if(!m_pDatabase || (pColumn && !IsJoinColumn(pColumn)))
		return -1;

	char aSql[384];
	if(pColumn)
	{
		str_format(aSql, sizeof(aSql),
			"SELECT COUNT(*),COUNT(DISTINCT ip) FROM joins"
			" WHERE at_ms>=?1 AND trusted=0 AND %s=?2",
			pColumn);
	}
	else
	{
		str_copy(aSql,
			"SELECT COUNT(*),COUNT(DISTINCT ip) FROM joins"
			" WHERE at_ms>=?1 AND trusted=0");
	}

	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase, aSql, Statement))
		return -1;
	sqlite3_bind_int64(Statement.Get(), 1, Since);
	if(pColumn)
		sqlite3_bind_text(Statement.Get(), 2, Value.c_str(), -1, SQLITE_TRANSIENT);
	if(sqlite3_step(Statement.Get()) != SQLITE_ROW)
		return -1;
	if(pDistinctAddresses)
		*pDistinctAddresses = sqlite3_column_int(Statement.Get(), 1);
	return sqlite3_column_int(Statement.Get(), 0);
}

int CBrainTeeAntiBot::SharedChatCount(int64_t Since, const std::string &MessageHash, int *pDistinctAddresses) const
{
	if(pDistinctAddresses)
		*pDistinctAddresses = 0;
	if(!m_pDatabase)
		return -1;
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase,
		   "SELECT COUNT(DISTINCT client_key),COUNT(DISTINCT ip) FROM chats"
		   " WHERE at_ms>=?1 AND trusted=0 AND message_hash=?2",
		   Statement))
		return -1;
	sqlite3_bind_int64(Statement.Get(), 1, Since);
	sqlite3_bind_text(Statement.Get(), 2, MessageHash.c_str(), -1, SQLITE_TRANSIENT);
	if(sqlite3_step(Statement.Get()) != SQLITE_ROW)
		return -1;
	if(pDistinctAddresses)
		*pDistinctAddresses = sqlite3_column_int(Statement.Get(), 1);
	return sqlite3_column_int(Statement.Get(), 0);
}

std::vector<std::string> CBrainTeeAntiBot::SharedJoinAddresses(int64_t Since, const char *pColumn, const std::string &Value, bool UntrustedOnly) const
{
	std::vector<std::string> vAddresses;
	if(!m_pDatabase || (pColumn && !IsJoinColumn(pColumn)))
		return vAddresses;

	char aSql[512];
	const char *pTrustedClause = UntrustedOnly ?
		" AND trusted=0 AND NOT EXISTS("
		"SELECT 1 FROM trusted_ips t WHERE t.ip=joins.ip AND t.trusted_until_ms>?3)" :
		"";
	if(pColumn)
	{
		str_format(aSql, sizeof(aSql),
			"SELECT DISTINCT ip FROM joins WHERE at_ms>=?1 AND %s=?2%s",
			pColumn, pTrustedClause);
	}
	else
	{
		str_format(aSql, sizeof(aSql),
			"SELECT DISTINCT ip FROM joins WHERE at_ms>=?1%s",
			UntrustedOnly ?
				" AND trusted=0 AND NOT EXISTS("
				"SELECT 1 FROM trusted_ips t WHERE t.ip=joins.ip AND t.trusted_until_ms>?2)" :
				"");
	}

	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase, aSql, Statement))
		return vAddresses;
	sqlite3_bind_int64(Statement.Get(), 1, Since);
	if(pColumn)
		sqlite3_bind_text(Statement.Get(), 2, Value.c_str(), -1, SQLITE_TRANSIENT);
	if(UntrustedOnly)
		sqlite3_bind_int64(Statement.Get(), pColumn ? 3 : 2, NowMilliseconds());
	while(sqlite3_step(Statement.Get()) == SQLITE_ROW)
	{
		const unsigned char *pAddress = sqlite3_column_text(Statement.Get(), 0);
		if(pAddress)
			AddUnique(vAddresses, (const char *)pAddress);
	}
	return vAddresses;
}

std::vector<std::string> CBrainTeeAntiBot::SharedChatAddresses(int64_t Since, const std::string &MessageHash, bool UntrustedOnly) const
{
	std::vector<std::string> vAddresses;
	if(!m_pDatabase)
		return vAddresses;
	const char *pSql = UntrustedOnly ?
		"SELECT DISTINCT ip FROM chats WHERE at_ms>=?1 AND message_hash=?2 AND trusted=0"
		" AND NOT EXISTS(SELECT 1 FROM trusted_ips t WHERE t.ip=chats.ip AND t.trusted_until_ms>?3)" :
		"SELECT DISTINCT ip FROM chats WHERE at_ms>=?1 AND message_hash=?2";
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase, pSql, Statement))
		return vAddresses;
	sqlite3_bind_int64(Statement.Get(), 1, Since);
	sqlite3_bind_text(Statement.Get(), 2, MessageHash.c_str(), -1, SQLITE_TRANSIENT);
	if(UntrustedOnly)
		sqlite3_bind_int64(Statement.Get(), 3, NowMilliseconds());
	while(sqlite3_step(Statement.Get()) == SQLITE_ROW)
	{
		const unsigned char *pAddress = sqlite3_column_text(Statement.Get(), 0);
		if(pAddress)
			AddUnique(vAddresses, (const char *)pAddress);
	}
	return vAddresses;
}

bool CBrainTeeAntiBot::IsSharedBanned(const std::string &Address, int64_t Now) const
{
	if(!m_pDatabase || Address.empty())
		return false;
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase, "SELECT 1 FROM bans WHERE ip=?1 AND expires_ms>?2", Statement))
		return false;
	sqlite3_bind_text(Statement.Get(), 1, Address.c_str(), -1, SQLITE_TRANSIENT);
	sqlite3_bind_int64(Statement.Get(), 2, Now);
	return sqlite3_step(Statement.Get()) == SQLITE_ROW;
}

void CBrainTeeAntiBot::AddSharedBans(const std::vector<std::string> &vAddresses, int64_t Now, const char *pReason)
{
	if(!m_pDatabase)
		return;
	const int64_t Expires = Now + (int64_t)g_Config.m_SvBrainTeeAntibotBanMinutes * 60 * 1000;
	for(const std::string &Address : vAddresses)
	{
		if(Address.empty())
			continue;
		CSqliteStatement Statement;
		if(!Prepare(m_pDatabase,
			   "INSERT INTO bans(ip,expires_ms,reason) VALUES(?1,?2,?3)"
			   " ON CONFLICT(ip) DO UPDATE SET"
			   " expires_ms=MAX(expires_ms,excluded.expires_ms),reason=excluded.reason",
			   Statement))
			continue;
		sqlite3_bind_text(Statement.Get(), 1, Address.c_str(), -1, SQLITE_TRANSIENT);
		sqlite3_bind_int64(Statement.Get(), 2, Expires);
		sqlite3_bind_text(Statement.Get(), 3, pReason, -1, SQLITE_TRANSIENT);
		sqlite3_step(Statement.Get());
	}
}

void CBrainTeeAntiBot::ActivateAttackMode(int64_t Now, const char *pReason)
{
	const bool WasAlreadyActive = Now < m_AttackUntil;
	const int64_t Until = Now + (int64_t)g_Config.m_SvBrainTeeAntibotAttackSeconds * 1000;
	m_AttackUntil = std::max(m_AttackUntil, Until);
	if(m_pDatabase)
	{
		CSqliteStatement Statement;
		if(Prepare(m_pDatabase,
			   "INSERT INTO state(key,value) VALUES('attack_until',?1)"
			   " ON CONFLICT(key) DO UPDATE SET value=MAX(value,excluded.value)",
			   Statement))
		{
			sqlite3_bind_int64(Statement.Get(), 1, Until);
			sqlite3_step(Statement.Get());
		}
	}
	log_warn("braintee_antibot", "attack mode for %d seconds: %s",
		g_Config.m_SvBrainTeeAntibotAttackSeconds, pReason);
	if(!WasAlreadyActive)
		m_pGameContext->BrainTeeDiscordLogger()->LogBotAttack(pReason);
}

void CBrainTeeAntiBot::BanAddresses(const std::vector<std::string> &vAddresses, const char *pReason)
{
	if(!m_pGameContext || vAddresses.empty())
		return;

	std::vector<std::string> vUniqueAddresses;
	for(const std::string &Address : vAddresses)
		AddUnique(vUniqueAddresses, Address);
	if(vUniqueAddresses.empty())
		return;
	const int64_t Now = NowMilliseconds();
	AddSharedBans(vUniqueAddresses, Now, pReason);
	m_pGameContext->BrainTeeDiscordLogger()->LogBotBans(pReason, vUniqueAddresses);

	std::unordered_set<std::string> Addresses(vUniqueAddresses.begin(), vUniqueAddresses.end());
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) || IsExempt(ClientId))
			continue;
		const std::string Address = AddressString(*m_pGameContext->Server()->ClientAddr(ClientId));
		if(!Addresses.contains(Address))
			continue;
		log_warn("braintee_antibot", "ban cid=%d name='%s' ip=%s reason='%s'",
			ClientId, m_pGameContext->Server()->ClientName(ClientId), Address.c_str(), pReason);
		m_pGameContext->Server()->Ban(
			ClientId,
			g_Config.m_SvBrainTeeAntibotBanMinutes * 60,
			g_Config.m_SvBrainTeeAntibotBanReason,
			false);
	}
}

void CBrainTeeAntiBot::BanClients(const std::vector<int> &vClientIds, const char *pReason)
{
	std::vector<std::string> vAddresses;
	for(int ClientId : vClientIds)
	{
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || !IsActiveSampleClient(ClientId, m_aClientStates[ClientId].m_Addr) || IsExempt(ClientId))
			continue;
		if(m_aClientStates[ClientId].m_Trusted)
			continue;
		AddUnique(vAddresses, m_aClientStates[ClientId].m_Address);
	}
	BanAddresses(vAddresses, pReason);
}

void CBrainTeeAntiBot::EnforceSharedBans(int64_t Now)
{
	if(!m_pDatabase || !m_pGameContext)
		return;

	std::unordered_map<std::string, std::string> Bans;
	CSqliteStatement Statement;
	if(!Prepare(m_pDatabase, "SELECT ip,reason FROM bans WHERE expires_ms>?1", Statement))
		return;
	sqlite3_bind_int64(Statement.Get(), 1, Now);
	while(sqlite3_step(Statement.Get()) == SQLITE_ROW)
	{
		const unsigned char *pAddress = sqlite3_column_text(Statement.Get(), 0);
		const unsigned char *pReason = sqlite3_column_text(Statement.Get(), 1);
		if(pAddress)
			Bans[(const char *)pAddress] = pReason ? (const char *)pReason : "shared bot wave";
	}

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) || IsExempt(ClientId))
			continue;
		const std::string Address = AddressString(*m_pGameContext->Server()->ClientAddr(ClientId));
		const auto It = Bans.find(Address);
		if(It == Bans.end())
			continue;
		log_warn("braintee_antibot", "enforce shared ban cid=%d name='%s' ip=%s reason='%s'",
			ClientId, m_pGameContext->Server()->ClientName(ClientId), Address.c_str(), It->second.c_str());
		m_pGameContext->Server()->Ban(
			ClientId,
			g_Config.m_SvBrainTeeAntibotBanMinutes * 60,
			g_Config.m_SvBrainTeeAntibotBanReason,
			false);
	}
}

void CBrainTeeAntiBot::MaintainSharedState(int64_t Now)
{
	if(!m_pDatabase)
		return;

	if(Now >= m_NextCleanupTime)
	{
		m_NextCleanupTime = Now + CLEANUP_INTERVAL_MS;
		char aCleanup[512];
		str_format(aCleanup, sizeof(aCleanup),
			"DELETE FROM joins WHERE at_ms<%lld;"
			"DELETE FROM chats WHERE at_ms<%lld;"
			"DELETE FROM bans WHERE expires_ms<=%lld;"
			"DELETE FROM trusted_ips WHERE trusted_until_ms<=%lld;",
			(long long)(Now - SHARED_HISTORY_MS),
			(long long)(Now - SHARED_HISTORY_MS),
			(long long)Now,
			(long long)Now);
		SqlExec(m_pDatabase, aCleanup, "cleanup shared state");
	}

	CSqliteStatement AttackState;
	if(Prepare(m_pDatabase, "SELECT value FROM state WHERE key='attack_until'", AttackState) &&
		sqlite3_step(AttackState.Get()) == SQLITE_ROW)
	{
		m_AttackUntil = std::max(m_AttackUntil, (int64_t)sqlite3_column_int64(AttackState.Get(), 0));
	}
	EnforceSharedBans(Now);
}

bool CBrainTeeAntiBot::DetectJoinWave(const SJoinSample &Sample, int64_t Now)
{
	if(Sample.m_Trusted)
		return false;

	const int64_t Since = Now - JOIN_WINDOW_MS;
	auto LocalCount = [&](const char *pColumn, const std::string &Value, int *pDistinct) {
		int Count = 0;
		std::set<std::string> Addresses;
		for(const SJoinSample &Join : m_vJoinSamples)
		{
			if(Join.m_Time < Since || Join.m_Trusted)
				continue;
			bool Match = pColumn == nullptr;
			if(pColumn && str_comp(pColumn, "ip") == 0)
				Match = Join.m_Address == Value;
			else if(pColumn && str_comp(pColumn, "subnet") == 0)
				Match = Join.m_Subnet == Value;
			else if(pColumn && str_comp(pColumn, "fingerprint") == 0)
				Match = Join.m_Fingerprint == Value;
			else if(pColumn && str_comp(pColumn, "name_shape") == 0)
				Match = Join.m_NameShape == Value;
			else if(pColumn && str_comp(pColumn, "numbered_key") == 0)
				Match = Join.m_NumberedNameKey == Value;
			if(Match)
			{
				Count++;
				Addresses.insert(Join.m_Address);
			}
		}
		if(pDistinct)
			*pDistinct = (int)Addresses.size();
		return Count;
	};
	auto Count = [&](const char *pColumn, const std::string &Value, int *pDistinct) {
		const int Shared = SharedJoinCount(Since, pColumn, Value, pDistinct);
		return Shared >= 0 ? Shared : LocalCount(pColumn, Value, pDistinct);
	};
	auto LocalAddresses = [&](const char *pColumn, const std::string &Value) {
		std::vector<std::string> vAddresses;
		for(const SJoinSample &Join : m_vJoinSamples)
		{
			if(Join.m_Time < Since || Join.m_Trusted)
				continue;
			bool Match = pColumn == nullptr;
			if(pColumn && str_comp(pColumn, "ip") == 0)
				Match = Join.m_Address == Value;
			else if(pColumn && str_comp(pColumn, "subnet") == 0)
				Match = Join.m_Subnet == Value;
			else if(pColumn && str_comp(pColumn, "fingerprint") == 0)
				Match = Join.m_Fingerprint == Value;
			else if(pColumn && str_comp(pColumn, "name_shape") == 0)
				Match = Join.m_NameShape == Value;
			else if(pColumn && str_comp(pColumn, "numbered_key") == 0)
				Match = Join.m_NumberedNameKey == Value;
			if(Match)
				AddUnique(vAddresses, Join.m_Address);
		}
		return vAddresses;
	};
	auto Addresses = [&](const char *pColumn, const std::string &Value) {
		std::vector<std::string> vAddresses = SharedJoinAddresses(Since, pColumn, Value, true);
		return vAddresses.empty() ? LocalAddresses(pColumn, Value) : vAddresses;
	};

	int GlobalDistinct = 0;
	const int GlobalCount = Count(nullptr, {}, &GlobalDistinct);
	m_LastGlobalJoinCount = GlobalCount;
	m_LastGlobalDistinctAddresses = GlobalDistinct;

	int SameAddressDistinct = 0;
	const int SameAddressCount = Count("ip", Sample.m_Address, &SameAddressDistinct);
	if(SameAddressCount >= g_Config.m_SvBrainTeeAntibotIpThreshold)
	{
		ActivateAttackMode(Now, "same address connection burst");
		BanAddresses({Sample.m_Address}, "connection burst from one address");
		return true;
	}

	if(!Sample.m_NumberedNameKey.empty())
	{
		int NumberedDistinct = 0;
		const int NumberedCount = Count("numbered_key", Sample.m_NumberedNameKey, &NumberedDistinct);
		if(NumberedCount >= 3 && NumberedDistinct >= 2)
		{
			ActivateAttackMode(Now, "numbered name cohort");
			BanAddresses(Addresses("numbered_key", Sample.m_NumberedNameKey), "numbered name cohort");
			return IsSharedBanned(Sample.m_Address, Now);
		}
	}

	if(Sample.m_NameSuspicion >= 4 && GlobalCount >= 3)
	{
		BanAddresses({Sample.m_Address}, "generated bot name inside a join burst");
		return true;
	}

	if(Sample.m_StrongFingerprint)
	{
		int FingerprintDistinct = 0;
		const int FingerprintCount = Count("fingerprint", Sample.m_Fingerprint, &FingerprintDistinct);
		const int RequiredDistinct = std::max(3, g_Config.m_SvBrainTeeAntibotJoinThreshold / 2);
		if(FingerprintCount >= g_Config.m_SvBrainTeeAntibotJoinThreshold && FingerprintDistinct >= RequiredDistinct)
		{
			ActivateAttackMode(Now, "matching client fingerprint cohort");
			BanAddresses(Addresses("fingerprint", Sample.m_Fingerprint), "matching client fingerprint cohort");
			return IsSharedBanned(Sample.m_Address, Now);
		}
	}

	int SubnetDistinct = 0;
	const int SubnetCount = Count("subnet", Sample.m_Subnet, &SubnetDistinct);
	if(SubnetCount >= std::max(8, g_Config.m_SvBrainTeeAntibotJoinThreshold) &&
		SubnetDistinct >= 4 &&
		(Sample.m_NameSuspicion > 0 || Sample.m_StrongFingerprint))
	{
		ActivateAttackMode(Now, "subnet join cohort");
		BanAddresses(Addresses("subnet", Sample.m_Subnet), "subnet join cohort");
		return IsSharedBanned(Sample.m_Address, Now);
	}

	const int GlobalThreshold = g_Config.m_SvBrainTeeAntibotGlobalThreshold;
	if(GlobalCount >= GlobalThreshold && GlobalDistinct >= std::max(6, GlobalThreshold / 2))
	{
		ActivateAttackMode(Now, "distributed join wave");
		BanAddresses(Addresses(nullptr, {}), "distributed join wave");
		return IsSharedBanned(Sample.m_Address, Now);
	}

	return false;
}

bool CBrainTeeAntiBot::OnClientEnter(int ClientId)
{
	if(!m_pGameContext || !g_Config.m_SvBrainTeeAntibot || ClientId < 0 || ClientId >= MAX_CLIENTS || IsExempt(ClientId))
		return false;

	const int64_t Now = NowMilliseconds();
	PruneJoinSamples(Now);

	SJoinSample Sample;
	Sample.m_ClientId = ClientId;
	Sample.m_Time = Now;
	Sample.m_Addr = *m_pGameContext->Server()->ClientAddr(ClientId);
	Sample.m_Address = AddressString(Sample.m_Addr);
	Sample.m_Subnet = AddressSubnet(Sample.m_Addr);
	Sample.m_Fingerprint = BuildFingerprint(ClientId, &Sample.m_StrongFingerprint);
	Sample.m_NameShape = BuildNameShape(m_pGameContext->Server()->ClientName(ClientId));
	Sample.m_NameSuspicion = NameSuspicion(m_pGameContext->Server()->ClientName(ClientId), &Sample.m_NumberedNameKey);
	Sample.m_Trusted = IsTrustedAddress(Sample.m_Address, Now);

	SClientState &State = m_aClientStates[ClientId];
	State = {};
	State.m_Active = true;
	State.m_Trusted = Sample.m_Trusted;
	State.m_StrongFingerprint = Sample.m_StrongFingerprint;
	State.m_NameSuspicion = Sample.m_NameSuspicion;
	State.m_EnterTime = Now;
	State.m_Addr = Sample.m_Addr;
	State.m_Address = Sample.m_Address;
	State.m_Fingerprint = Sample.m_Fingerprint;

	if(IsSharedBanned(Sample.m_Address, Now))
	{
		log_warn("braintee_antibot", "reject shared-banned cid=%d name='%s' ip=%s",
			ClientId, m_pGameContext->Server()->ClientName(ClientId), Sample.m_Address.c_str());
		m_pGameContext->Server()->Ban(
			ClientId,
			g_Config.m_SvBrainTeeAntibotBanMinutes * 60,
			g_Config.m_SvBrainTeeAntibotBanReason,
			false);
		return true;
	}

	m_vJoinSamples.push_back(Sample);
	if(m_vJoinSamples.size() > MAX_JOIN_SAMPLES)
		m_vJoinSamples.pop_front();
	RecordSharedJoin(Sample);

	if(DetectJoinWave(Sample, Now))
		return true;
	return m_pGameContext->Server()->ClientSlotEmpty(ClientId);
}

void CBrainTeeAntiBot::OnClientDrop(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	SClientState &State = m_aClientStates[ClientId];
	if(State.m_Active && !State.m_Trusted && State.m_InputChanges >= 20)
	{
		const int64_t Now = NowMilliseconds();
		const int64_t ConnectedFor = Now - State.m_EnterTime;
		if(ConnectedFor >= (int64_t)g_Config.m_SvBrainTeeAntibotTrustSeconds * 1000 && Now >= m_AttackUntil)
			MarkTrustedAddress(State.m_Address, Now, "stable gameplay session");
	}
	State = {};
}

void CBrainTeeAntiBot::OnClientInput(int ClientId, int Direction, int TargetX, int TargetY, int Jump, int Fire, int Hook)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_aClientStates[ClientId].m_Active)
		return;

	uint64_t Signature = 1469598103934665603ULL;
	auto Mix = [&](int Value) {
		Signature ^= (uint32_t)Value;
		Signature *= 1099511628211ULL;
	};
	Mix(Direction);
	Mix(TargetX);
	Mix(TargetY);
	Mix(Jump);
	Mix(Fire);
	Mix(Hook);

	SClientState &State = m_aClientStates[ClientId];
	if(State.m_LastInputSignature != 0 && State.m_LastInputSignature != Signature)
		State.m_InputChanges = std::min(State.m_InputChanges + 1, 1000000);
	State.m_LastInputSignature = Signature;
}

void CBrainTeeAntiBot::OnTick()
{
	if(!m_pGameContext || !g_Config.m_SvBrainTeeAntibot)
		return;

	const int64_t Now = NowMilliseconds();
	if(Now >= m_NextMaintenanceTime)
	{
		m_NextMaintenanceTime = Now + MAINTENANCE_INTERVAL_MS;
		PruneJoinSamples(Now);
		PruneChatSamples(Now);
		MaintainSharedState(Now);
	}

	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		SClientState &State = m_aClientStates[ClientId];
		if(!State.m_Active)
			continue;
		if(m_pGameContext->Server()->ClientSlotEmpty(ClientId) ||
			net_addr_comp_noport(m_pGameContext->Server()->ClientAddr(ClientId), &State.m_Addr) != 0)
		{
			State = {};
			continue;
		}

		const CBrainTeeAccountManager *pAccounts = m_pGameContext->BrainTeeManager()->Accounts();
		const bool Authenticated =
			m_pGameContext->Server()->GetAuthedState(ClientId) != AUTHED_NO ||
			(pAccounts && pAccounts->IsLoggedIn(ClientId));
		if(Authenticated && !State.m_Trusted)
		{
			State.m_Trusted = true;
			MarkTrustedAddress(State.m_Address, Now, "authenticated account");
		}
		else if(!State.m_Trusted &&
			State.m_InputChanges >= 20 &&
			Now - State.m_EnterTime >= (int64_t)g_Config.m_SvBrainTeeAntibotTrustSeconds * 1000 &&
			Now >= m_AttackUntil)
		{
			State.m_Trusted = true;
			MarkTrustedAddress(State.m_Address, Now, "stable gameplay session");
		}

		if(!State.m_DnsblHandled && m_pGameContext->Server()->DnsblBlack(ClientId))
		{
			State.m_DnsblHandled = true;
			if(!State.m_Trusted && (Now < m_AttackUntil || State.m_NameSuspicion >= 2))
			{
				BanAddresses({State.m_Address}, "DNSBL matched during suspicious activity");
			}
			else
			{
				log_info("braintee_antibot", "DNSBL signal only cid=%d ip=%s trusted=%d attack=%d",
					ClientId, State.m_Address.c_str(), State.m_Trusted ? 1 : 0, Now < m_AttackUntil ? 1 : 0);
			}
		}
	}
}

bool CBrainTeeAntiBot::OnChat(int ClientId, const char *pMessage)
{
	if(!m_pGameContext || !g_Config.m_SvBrainTeeAntibot || ClientId < 0 || ClientId >= MAX_CLIENTS || IsExempt(ClientId) || !pMessage || pMessage[0] == '/')
		return false;

	SClientState &State = m_aClientStates[ClientId];
	if(!State.m_Active)
		return false;
	const int64_t Now = NowMilliseconds();
	if(IsSharedBanned(State.m_Address, Now))
		return true;

	const std::string Normalized = NormalizeChatMessage(pMessage);
	if(Normalized.size() < 6)
		return false;

	SChatSample Sample;
	Sample.m_ClientId = ClientId;
	Sample.m_Time = Now;
	Sample.m_Addr = State.m_Addr;
	Sample.m_Address = State.m_Address;
	Sample.m_MessageHash = HashText(Normalized);
	Sample.m_Trusted = State.m_Trusted;
	m_vChatSamples.push_back(Sample);
	if(m_vChatSamples.size() > MAX_CHAT_SAMPLES)
		m_vChatSamples.pop_front();
	PruneChatSamples(Now);
	RecordSharedChat(Sample);

	int DistinctAddresses = 0;
	int ClientCount = SharedChatCount(Now - CHAT_WINDOW_MS, Sample.m_MessageHash, &DistinctAddresses);
	if(ClientCount < 0)
	{
		std::set<int> ClientIds;
		std::set<std::string> Addresses;
		for(const SChatSample &Chat : m_vChatSamples)
		{
			if(Chat.m_Time < Now - CHAT_WINDOW_MS || Chat.m_Trusted || Chat.m_MessageHash != Sample.m_MessageHash)
				continue;
			if(!IsActiveSampleClient(Chat.m_ClientId, Chat.m_Addr))
				continue;
			ClientIds.insert(Chat.m_ClientId);
			Addresses.insert(Chat.m_Address);
		}
		ClientCount = (int)ClientIds.size();
		DistinctAddresses = (int)Addresses.size();
	}

	const int Threshold = g_Config.m_SvBrainTeeAntibotChatThreshold;
	const bool DistributedSpam = ClientCount >= Threshold && DistinctAddresses >= std::max(2, Threshold - 1);
	const bool SameAddressSpam = ClientCount >= Threshold + 2 && DistinctAddresses == 1;
	if(DistributedSpam || SameAddressSpam)
	{
		std::vector<std::string> vAddresses = SharedChatAddresses(Now - CHAT_WINDOW_MS, Sample.m_MessageHash, true);
		if(vAddresses.empty())
		{
			for(const SChatSample &Chat : m_vChatSamples)
			{
				if(Chat.m_Time >= Now - CHAT_WINDOW_MS && !Chat.m_Trusted && Chat.m_MessageHash == Sample.m_MessageHash)
					AddUnique(vAddresses, Chat.m_Address);
			}
		}
		ActivateAttackMode(Now, "coordinated normalized chat spam");
		BanAddresses(vAddresses, "coordinated normalized chat spam");
		return true;
	}

	if(!State.m_Trusted && Now < m_AttackUntil && Now - State.m_EnterTime < 10000)
	{
		log_info("braintee_antibot", "suppressed new-client chat during attack cid=%d ip=%s",
			ClientId, State.m_Address.c_str());
		return true;
	}
	return false;
}

void CBrainTeeAntiBot::PrintStatus() const
{
	if(!m_pGameContext)
		return;
	const int64_t Now = NowMilliseconds();
	int DistinctAddresses = 0;
	const int RecentJoins = SharedJoinCount(Now - JOIN_WINDOW_MS, nullptr, {}, &DistinctAddresses);
	int BanCount = 0;
	int TrustedCount = 0;
	if(m_pDatabase)
	{
		CSqliteStatement Statement;
		if(Prepare(m_pDatabase,
			   "SELECT"
			   " (SELECT COUNT(*) FROM bans WHERE expires_ms>?1),"
			   " (SELECT COUNT(*) FROM trusted_ips WHERE trusted_until_ms>?1)",
			   Statement))
		{
			sqlite3_bind_int64(Statement.Get(), 1, Now);
			if(sqlite3_step(Statement.Get()) == SQLITE_ROW)
			{
				BanCount = sqlite3_column_int(Statement.Get(), 0);
				TrustedCount = sqlite3_column_int(Statement.Get(), 1);
			}
		}
	}

	char aStatus[512];
	str_format(aStatus, sizeof(aStatus),
		"BrainTee BotGuard: enabled=%d shared_db=%s attack=%s recent_joins=%d distinct_ips=%d shared_bans=%d trusted_ips=%d",
		g_Config.m_SvBrainTeeAntibot,
		m_pDatabase ? "ready" : "fallback",
		Now < m_AttackUntil ? "active" : "idle",
		RecentJoins >= 0 ? RecentJoins : m_LastGlobalJoinCount,
		RecentJoins >= 0 ? DistinctAddresses : m_LastGlobalDistinctAddresses,
		BanCount,
		TrustedCount);
	m_pGameContext->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "braintee_antibot", aStatus);
}
