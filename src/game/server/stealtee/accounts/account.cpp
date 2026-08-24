#include <game/server/stealtee/accounts/account.h>

#include <game/server/stealtee/core/debug.h>

#include <engine/external/json-parser/json.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <engine/server.h>

#include <sqlite3.h>

#include <base/hash.h>
#include <base/hash_ctxt.h>
#include <base/fs.h>
#include <base/io.h>
#include <base/log.h>
#include <base/mem.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/time.h>

#if defined(CONF_OPENSSL)
#include <openssl/evp.h>
#endif

#include <algorithm>
#include <limits>

#if defined(CONF_FAMILY_UNIX)
#include <sys/stat.h>
#endif

static const char *ACCOUNT_FILE = "braintee_accounts.json";
static const char *ACCOUNT_DATABASE_FILE = "braintee_accounts.sqlite3";
static constexpr int64_t STEALTEE_SESSION_TIMEOUT_SECONDS = 60;
static constexpr int64_t STEALTEE_SESSION_HEARTBEAT_SECONDS = 10;
static constexpr int64_t STEALTEE_ACCOUNT_REFRESH_SECONDS = 1;
static constexpr int64_t STEALTEE_DATABASE_BACKUP_INTERVAL_SECONDS = 30 * 60;
static constexpr int STEALTEE_START_BALANCE = 250;
static constexpr int STEALTEE_BASE_WEAPON_USES_PER_PURCHASE = 50;
static constexpr int64_t STEALTEE_VIP_DURATION_SECONDS = 30 * 24 * 60 * 60;
static constexpr int STEALTEE_PBKDF2_ITERATIONS = 60000;
static constexpr int STEALTEE_SECRET_SALT_BYTES = 16;
static constexpr const char *STEALTEE_PBKDF2_PREFIX = "pbkdf2-sha256$";

static int64_t AddBalanceClamped(int64_t Balance, int64_t Amount)
{
	Balance = std::max<int64_t>(0, Balance);
	if(Amount >= 0)
	{
		if(Balance > std::numeric_limits<int64_t>::max() - Amount)
			return std::numeric_limits<int64_t>::max();
		return Balance + Amount;
	}
	if(Amount == std::numeric_limits<int64_t>::min())
		return 0;
	return Balance > -Amount ? Balance + Amount : 0;
}

static int64_t NormalizeStoredBalance(int64_t Value)
{
	if(Value >= 0)
		return Value;

	// Old builds stored this value as a signed 32-bit integer. Recover its
	// unsigned representation once, then persist it as a proper 64-bit value.
	if(Value >= std::numeric_limits<int32_t>::min())
		return Value + (int64_t{1} << 32);
	return 0;
}

bool SStealTeeAccount::IsVipActive() const
{
	return m_VipUntil > time_timestamp() || m_RconRole != EStealTeeAccountRole::NONE;
}

static EStealTeeAccountRole ParseAccountRole(const char *pRole)
{
	if(pRole && str_comp_nocase(pRole, "headadmin") == 0)
		return EStealTeeAccountRole::HEADADMIN;
	if(pRole && str_comp_nocase(pRole, "moderator") == 0)
		return EStealTeeAccountRole::MODERATOR;
	return EStealTeeAccountRole::NONE;
}

static const char *AccountRoleName(EStealTeeAccountRole Role)
{
	switch(Role)
	{
	case EStealTeeAccountRole::HEADADMIN: return "headadmin";
	case EStealTeeAccountRole::MODERATOR: return "moderator";
	case EStealTeeAccountRole::NONE:
	default: return "none";
	}
}

static void FormatClientIp(const NETADDR *pAddr, char *pOut, int OutSize)
{
	if(!pAddr || OutSize <= 0)
	{
		if(OutSize > 0)
			pOut[0] = '\0';
		return;
	}

	NETADDR Addr = *pAddr;
	Addr.port = 0;
	net_addr_str(&Addr, pOut, OutSize, false);
}

static bool IpMatchesStored(const NETADDR *pAddr, const char *pStoredIp)
{
	if(!pAddr || !pStoredIp || !pStoredIp[0])
		return false;

	char aCurrentIp[48];
	FormatClientIp(pAddr, aCurrentIp, sizeof(aCurrentIp));
	return str_comp(aCurrentIp, pStoredIp) == 0;
}

static bool IsActiveSession(const CStealTeeAccountManager &Accounts, const SStealTeeAccount &Acc)
{
	if(Acc.m_SessionClientId < 0)
		return false;
	return Accounts.GetByClient(Acc.m_SessionClientId) != nullptr;
}

static bool JsonBool(const json_value *pValue, bool Default = false)
{
	if(!pValue)
		return Default;
	if(pValue->type == json_boolean)
		return json_boolean_get(pValue) != 0;
	if(pValue->type == json_integer)
		return json_int_get(pValue) != 0;
	return Default;
}

static void EscapeAccountJson(char *pOut, int OutSize, const char *pString)
{
	if(OutSize <= 0)
		return;

	pOut[0] = '\0';
	if(!pString)
		return;

	char *pDst = pOut;
	char *pEnd = pOut + OutSize - 1;
	while(*pString && pDst < pEnd)
	{
		const unsigned char c = (unsigned char)*pString++;
		if(c == '"' || c == '\\')
		{
			if(pEnd - pDst < 2)
				break;
			*pDst++ = '\\';
			*pDst++ = (char)c;
		}
		else if(c == '\b' || c == '\n' || c == '\r' || c == '\t')
		{
			if(pEnd - pDst < 2)
				break;
			*pDst++ = '\\';
			*pDst++ = c == '\b' ? 'b' : c == '\n' ? 'n' : c == '\r' ? 'r' : 't';
		}
		else if(c < 0x20)
		{
			if(pEnd - pDst < 6)
				break;
			str_format(pDst, pEnd - pDst + 1, "\\u%04x", c);
			pDst += 6;
		}
		else
		{
			*pDst++ = (char)c;
		}
	}
	*pDst = '\0';
}

bool CStealTeeAccountManager::Init(IStorage *pStorage)
{
	m_pStorage = pStorage;
	str_format(m_aServerSessionId, sizeof(m_aServerSessionId), "%lld-%p", (long long)time_get(), (void *)this);
	return LoadFromDisk();
}

CStealTeeAccountManager::~CStealTeeAccountManager()
{
	std::vector<std::pair<int, std::string>> vSessions;
	for(const auto &Entry : m_ClientLogins)
		vSessions.emplace_back(Entry.first, Entry.second);
	for(const auto &Entry : vSessions)
		ReleaseDatabaseSession(Entry.first, Entry.second.c_str());
	if(m_pDatabase)
		sqlite3_close(m_pDatabase);
}

#if !defined(CONF_OPENSSL)
static SHA256_DIGEST StealTeeHmacSha256(const void *pKey, size_t KeySize, const void *pData, size_t DataSize)
{
	unsigned char aKeyBlock[64];
	mem_zero(aKeyBlock, sizeof(aKeyBlock));
	if(KeySize > sizeof(aKeyBlock))
	{
		const SHA256_DIGEST KeyDigest = sha256(pKey, KeySize);
		mem_copy(aKeyBlock, KeyDigest.data, sizeof(KeyDigest.data));
	}
	else if(KeySize > 0)
		mem_copy(aKeyBlock, pKey, KeySize);

	unsigned char aInnerPad[64];
	unsigned char aOuterPad[64];
	for(size_t i = 0; i < sizeof(aKeyBlock); i++)
	{
		aInnerPad[i] = aKeyBlock[i] ^ 0x36;
		aOuterPad[i] = aKeyBlock[i] ^ 0x5c;
	}

	SHA256_CTX Context;
	sha256_init(&Context);
	sha256_update(&Context, aInnerPad, sizeof(aInnerPad));
	sha256_update(&Context, pData, DataSize);
	const SHA256_DIGEST InnerDigest = sha256_finish(&Context);

	sha256_init(&Context);
	sha256_update(&Context, aOuterPad, sizeof(aOuterPad));
	sha256_update(&Context, InnerDigest.data, sizeof(InnerDigest.data));
	return sha256_finish(&Context);
}
#endif

static bool StealTeePbkdf2Sha256(const char *pSecret, const unsigned char aSalt[STEALTEE_SECRET_SALT_BYTES], int Iterations, SHA256_DIGEST &Result)
{
#if defined(CONF_OPENSSL)
	return PKCS5_PBKDF2_HMAC(pSecret, str_length(pSecret), aSalt, STEALTEE_SECRET_SALT_BYTES, Iterations, EVP_sha256(), sizeof(Result.data), Result.data) == 1;
#else
	unsigned char aSaltBlock[STEALTEE_SECRET_SALT_BYTES + 4];
	mem_copy(aSaltBlock, aSalt, STEALTEE_SECRET_SALT_BYTES);
	aSaltBlock[STEALTEE_SECRET_SALT_BYTES] = 0;
	aSaltBlock[STEALTEE_SECRET_SALT_BYTES + 1] = 0;
	aSaltBlock[STEALTEE_SECRET_SALT_BYTES + 2] = 0;
	aSaltBlock[STEALTEE_SECRET_SALT_BYTES + 3] = 1;

	const size_t SecretLength = str_length(pSecret);
	SHA256_DIGEST Iteration = StealTeeHmacSha256(pSecret, SecretLength, aSaltBlock, sizeof(aSaltBlock));
	Result = Iteration;
	for(int i = 1; i < Iterations; i++)
	{
		Iteration = StealTeeHmacSha256(pSecret, SecretLength, Iteration.data, sizeof(Iteration.data));
		for(size_t Byte = 0; Byte < sizeof(Result.data); Byte++)
			Result.data[Byte] ^= Iteration.data[Byte];
	}
	return true;
#endif
}

static bool StealTeeConstantTimeEqual(const unsigned char *pLeft, const unsigned char *pRight, size_t Size)
{
	unsigned char Difference = 0;
	for(size_t i = 0; i < Size; i++)
		Difference |= pLeft[i] ^ pRight[i];
	return Difference == 0;
}

static void StealTeeLegacyHash(const char *pSecret, const char *pSuffix, char *pOut, int OutSize)
{
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%s%s", pSecret, pSuffix);
	const SHA256_DIGEST Digest = sha256(aBuf, str_length(aBuf));
	sha256_str(Digest, pOut, OutSize);
}

static bool StealTeeHashSecret(const char *pSecret, char *pOut, int OutSize)
{
	if(!pSecret || OutSize < 119)
		return false;
	unsigned char aSalt[STEALTEE_SECRET_SALT_BYTES];
	secure_random_fill(aSalt, sizeof(aSalt));
	char aSaltBase64[32];
	str_base64(aSaltBase64, sizeof(aSaltBase64), aSalt, sizeof(aSalt));
	SHA256_DIGEST Digest;
	if(!StealTeePbkdf2Sha256(pSecret, aSalt, STEALTEE_PBKDF2_ITERATIONS, Digest))
		return false;
	char aDigest[SHA256_MAXSTRSIZE];
	sha256_str(Digest, aDigest, sizeof(aDigest));
	str_format(pOut, OutSize, "%s%d$%s$%s", STEALTEE_PBKDF2_PREFIX, STEALTEE_PBKDF2_ITERATIONS, aSaltBase64, aDigest);
	return str_length(pOut) < OutSize;
}

static bool StealTeeVerifySecret(const char *pSecret, const char *pStoredHash, const char *pLegacySuffix)
{
	if(!pSecret || !pStoredHash || !pStoredHash[0])
		return false;
	const char *pIterations = str_startswith(pStoredHash, STEALTEE_PBKDF2_PREFIX);
	if(!pIterations)
	{
		char aLegacyHash[SHA256_MAXSTRSIZE];
		StealTeeLegacyHash(pSecret, pLegacySuffix, aLegacyHash, sizeof(aLegacyHash));
		SHA256_DIGEST Expected;
		SHA256_DIGEST Actual;
		return sha256_from_str(&Expected, pStoredHash) == 0 && sha256_from_str(&Actual, aLegacyHash) == 0 &&
			StealTeeConstantTimeEqual(Expected.data, Actual.data, sizeof(Expected.data));
	}

	const char *pSaltSeparator = str_find(pIterations, "$"), *pDigestSeparator = nullptr;
	if(!pSaltSeparator)
		return false;
	pDigestSeparator = str_find(pSaltSeparator + 1, "$");
	if(!pDigestSeparator || str_find(pDigestSeparator + 1, "$"))
		return false;

	int Iterations = 0;
	for(const char *pCurrent = pIterations; pCurrent < pSaltSeparator; pCurrent++)
	{
		if(*pCurrent < '0' || *pCurrent > '9' || Iterations > 100000)
			return false;
		Iterations = Iterations * 10 + (*pCurrent - '0');
	}
	if(Iterations < 10000 || Iterations > 1000000)
		return false;

	const size_t SaltLength = pDigestSeparator - (pSaltSeparator + 1);
	if(SaltLength != 24 || str_length(pDigestSeparator + 1) != SHA256_MAXSTRSIZE - 1)
		return false;
	char aSaltBase64[25];
	mem_copy(aSaltBase64, pSaltSeparator + 1, SaltLength);
	aSaltBase64[SaltLength] = '\0';
	// The base64 decoder validates against the unpadded 18-byte upper bound
	// before accounting for == padding, so decode into that full bound.
	unsigned char aDecodedSalt[18];
	if(str_base64_decode(aDecodedSalt, sizeof(aDecodedSalt), aSaltBase64) != STEALTEE_SECRET_SALT_BYTES)
		return false;

	SHA256_DIGEST StoredDigest;
	if(sha256_from_str(&StoredDigest, pDigestSeparator + 1) != 0)
		return false;
	SHA256_DIGEST ActualDigest;
	if(!StealTeePbkdf2Sha256(pSecret, aDecodedSalt, Iterations, ActualDigest))
		return false;
	return StealTeeConstantTimeEqual(StoredDigest.data, ActualDigest.data, sizeof(StoredDigest.data));
}

bool CStealTeeAccountManager::HashPassword(const char *pPassword, char *pOut, int OutSize) const
{
	return StealTeeHashSecret(pPassword, pOut, OutSize);
}

bool CStealTeeAccountManager::VerifyPassword(const char *pPassword, const char *pStoredHash) const
{
	return StealTeeVerifySecret(pPassword, pStoredHash, "braintee_salt");
}

bool CStealTeeAccountManager::HashPin(const char *pPin, char *pOut, int OutSize) const
{
	return StealTeeHashSecret(pPin, pOut, OutSize);
}

bool CStealTeeAccountManager::VerifyPin(const char *pPin, const char *pStoredHash) const
{
	return StealTeeVerifySecret(pPin, pStoredHash, "braintee_pin_salt");
}

static bool IsValidAccountLogin(const char *pLogin, bool Strict)
{
	if(!pLogin)
		return false;
	const int Length = str_length(pLogin);
	if(Length < 3 || Length >= (int)sizeof(((SStealTeeAccount *)nullptr)->m_aLogin) || !str_utf8_check(pLogin))
		return false;
	if(pLogin[0] == ' ' || pLogin[0] == '.' || pLogin[Length - 1] == ' ' || pLogin[Length - 1] == '.')
		return false;
	if(str_find(pLogin, "..") || str_find(pLogin, "/") || str_find(pLogin, "\\"))
		return false;

	const char *pCurrent = pLogin;
	while(*pCurrent)
	{
		const int Codepoint = str_utf8_decode(&pCurrent);
		if(Codepoint <= 0 || Codepoint < 0x20 || (Codepoint >= 0x7f && Codepoint <= 0x9f) || (str_utf8_isspace(Codepoint) && Codepoint != ' '))
			return false;
		if(Strict && Codepoint < 0x80 && !((Codepoint >= 'a' && Codepoint <= 'z') || (Codepoint >= 'A' && Codepoint <= 'Z') ||
			(Codepoint >= '0' && Codepoint <= '9') || Codepoint == '_' || Codepoint == '-' || Codepoint == '.' || Codepoint == ' '))
			return false;
	}
	return true;
}

static bool IsValidAccountPin(const char *pPin)
{
	if(!pPin || str_length(pPin) != 4)
		return false;
	for(int i = 0; i < 4; i++)
	{
		if(pPin[i] < '0' || pPin[i] > '9')
			return false;
	}
	return true;
}

static bool StealTeeSqlExec(sqlite3 *pDb, const char *pSql, const char *pContext)
{
	char *pError = nullptr;
	const int Result = sqlite3_exec(pDb, pSql, nullptr, nullptr, &pError);
	if(Result == SQLITE_OK)
		return true;
	log_error("braintee_sql", "%s: %s", pContext, pError ? pError : sqlite3_errmsg(pDb));
	if(pError)
		sqlite3_free(pError);
	return false;
}

bool CStealTeeAccountManager::OpenDatabase()
{
	if(m_pDatabase)
		return true;
	if(!m_pStorage)
		return false;

	char aPath[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, ACCOUNT_DATABASE_FILE, aPath, sizeof(aPath));
	if(sqlite3_open_v2(aPath, &m_pDatabase, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
	{
		log_error("braintee_sql", "failed to open '%s': %s", aPath, m_pDatabase ? sqlite3_errmsg(m_pDatabase) : "unknown error");
		if(m_pDatabase)
			sqlite3_close_v2(m_pDatabase);
		m_pDatabase = nullptr;
		return false;
	}
#if defined(CONF_FAMILY_UNIX)
	if(chmod(aPath, S_IRUSR | S_IWUSR) != 0)
		log_warn("braintee_security", "could not restrict account database permissions");
#endif
	sqlite3_busy_timeout(m_pDatabase, 5000);
	return StealTeeSqlExec(m_pDatabase, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;", "database pragmas");
}

bool CStealTeeAccountManager::CreateDatabaseSchema()
{
	static const char *pSchema =
		"CREATE TABLE IF NOT EXISTS accounts ("
		" login TEXT PRIMARY KEY COLLATE NOCASE, password_hash TEXT NOT NULL,"
		" auth_ip TEXT NOT NULL DEFAULT '', timeout_code TEXT NOT NULL DEFAULT '',"
		" team_leader_login TEXT NOT NULL DEFAULT '', rcon_role TEXT NOT NULL DEFAULT 'none'"
		");"
		"CREATE TABLE IF NOT EXISTS account_pins ("
		" login TEXT PRIMARY KEY COLLATE NOCASE, pin_hash TEXT NOT NULL,"
		" FOREIGN KEY(login) REFERENCES accounts(login) ON DELETE CASCADE"
		");"
		"CREATE TABLE IF NOT EXISTS metadata (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
		"CREATE TABLE IF NOT EXISTS account_values ("
		" login TEXT NOT NULL, name TEXT NOT NULL, value INTEGER NOT NULL,"
		" PRIMARY KEY(login,name), FOREIGN KEY(login) REFERENCES accounts(login) ON DELETE CASCADE"
		");"
		"CREATE TABLE IF NOT EXISTS team_members ("
		" owner_login TEXT NOT NULL, member_login TEXT NOT NULL, PRIMARY KEY(owner_login,member_login),"
		" FOREIGN KEY(owner_login) REFERENCES accounts(login) ON DELETE CASCADE"
		");"
		"CREATE TABLE IF NOT EXISTS saved_braintees ("
		" login TEXT NOT NULL, slot_index INTEGER NOT NULL, definition_id TEXT NOT NULL,"
		" purchased INTEGER NOT NULL, mutation INTEGER NOT NULL, stored_balance INTEGER NOT NULL,"
		" PRIMARY KEY(login,slot_index), FOREIGN KEY(login) REFERENCES accounts(login) ON DELETE CASCADE"
		");"
		"CREATE TABLE IF NOT EXISTS account_sessions ("
		" login TEXT PRIMARY KEY COLLATE NOCASE, token TEXT NOT NULL, server_id TEXT NOT NULL,"
		" client_id INTEGER NOT NULL, heartbeat INTEGER NOT NULL,"
		" FOREIGN KEY(login) REFERENCES accounts(login) ON DELETE CASCADE"
		");"
		"CREATE TABLE IF NOT EXISTS base_leases ("
		" login TEXT PRIMARY KEY COLLATE NOCASE, token TEXT NOT NULL, server_id TEXT NOT NULL,"
		" base_id INTEGER NOT NULL,"
		" FOREIGN KEY(login) REFERENCES accounts(login) ON DELETE CASCADE"
		");"
		"CREATE INDEX IF NOT EXISTS idx_accounts_autologin ON accounts(auth_ip,timeout_code);"
		"CREATE INDEX IF NOT EXISTS idx_sessions_heartbeat ON account_sessions(heartbeat);"
		"CREATE INDEX IF NOT EXISTS idx_base_leases_token ON base_leases(token);";
	return StealTeeSqlExec(m_pDatabase, pSchema, "create schema");
}

bool CStealTeeAccountManager::LoadAccountFromDatabase(const char *pLogin, bool UpdateBaseline)
{
	if(!m_pDatabase || !pLogin || !pLogin[0])
		return false;
	const bool OwnTransaction = sqlite3_get_autocommit(m_pDatabase) != 0;
	if(OwnTransaction && !StealTeeSqlExec(m_pDatabase, "BEGIN", "begin account load"))
		return false;
	auto FinishLoad = [&](bool Success) {
		if(!OwnTransaction)
			return Success;
		return StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit account load" : "rollback account load") && Success;
	};

	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase, "SELECT login,password_hash,auth_ip,timeout_code,team_leader_login,rcon_role FROM accounts WHERE login=?1", -1, &pStmt, nullptr) != SQLITE_OK)
		return FinishLoad(false);
	sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
	if(sqlite3_step(pStmt) != SQLITE_ROW)
	{
		sqlite3_finalize(pStmt);
		return FinishLoad(false);
	}

	SStealTeeAccount Acc;
	str_copy(Acc.m_aLogin, (const char *)sqlite3_column_text(pStmt, 0));
	str_copy(Acc.m_aPasswordHash, (const char *)sqlite3_column_text(pStmt, 1));
	str_copy(Acc.m_aAuthIp, (const char *)sqlite3_column_text(pStmt, 2));
	str_copy(Acc.m_aTimeoutCode, (const char *)sqlite3_column_text(pStmt, 3));
	str_copy(Acc.m_aTeamLeaderLogin, (const char *)sqlite3_column_text(pStmt, 4));
	Acc.m_RconRole = ParseAccountRole((const char *)sqlite3_column_text(pStmt, 5));
	sqlite3_finalize(pStmt);

	auto SetValue = [&](const char *pName, int64_t Value) {
		if(str_comp(pName, "balance") == 0) Acc.m_Balance = std::max<int64_t>(0, Value);
		else if(str_comp(pName, "rubles") == 0) Acc.m_Rubles = (int)Value;
		else if(str_comp(pName, "vip_until") == 0) Acc.m_VipUntil = Value;
		else if(str_comp(pName, "offline_income_since") == 0) Acc.m_OfflineIncomeSince = Value;
		else if(str_comp(pName, "experience") == 0) Acc.m_Experience = (int)std::max<int64_t>(0, Value);
		else if(str_comp(pName, "vip_prefix_enabled") == 0) Acc.m_VipPrefixEnabled = Value != 0;
		else if(str_comp(pName, "rebirths") == 0) Acc.m_Rebirths = std::max(0, (int)Value);
		else if(str_comp(pName, "base_id") == 0) Acc.m_BaseId = (int)Value;
		else if(str_comp(pName, "owns_base") == 0) Acc.m_OwnsBase = Value != 0;
		else if(str_comp(pName, "base_timer_upgrade") == 0) Acc.m_BaseTimerUpgradeLevel = (int)Value;
		else if(str_comp(pName, "hammer_strength_upgrade") == 0) Acc.m_HammerStrengthUpgradeLevel = (int)Value;
		else if(str_comp(pName, "hammer_crit_chance_upgrade") == 0) Acc.m_HammerCritChanceUpgradeLevel = (int)Value;
		else if(str_comp(pName, "hammer_crit_power_upgrade") == 0) Acc.m_HammerCritPowerUpgradeLevel = (int)Value;
		else if(str_comp(pName, "hammer_strength_until") == 0) Acc.m_HammerStrengthUntil = Value;
		else if(str_comp(pName, "hammer_crit_chance_until") == 0) Acc.m_HammerCritChanceUntil = Value;
		else if(str_comp(pName, "hammer_crit_power_until") == 0) Acc.m_HammerCritPowerUntil = Value;
		else if(str_comp(pName, "hammer_mode") == 0) Acc.m_HammerMode = (int)Value;
		else if(str_comp(pName, "base_shotgun_purchased") == 0) Acc.m_BaseShotgunPurchased = Value != 0;
		else if(str_comp(pName, "base_grenade_purchased") == 0) Acc.m_BaseGrenadePurchased = Value != 0;
		else if(str_comp(pName, "base_laser_purchased") == 0) Acc.m_BaseLaserPurchased = Value != 0;
		else if(str_comp(pName, "base_invisible_until") == 0) Acc.m_BaseInvisibleUntil = Value;
		else if(str_comp(pName, "base_shotgun_uses") == 0) Acc.m_BaseShotgunUses = (int)Value;
		else if(str_comp(pName, "base_grenade_uses") == 0) Acc.m_BaseGrenadeUses = (int)Value;
		else if(str_comp(pName, "base_laser_uses") == 0) Acc.m_BaseLaserUses = (int)Value;
		else if(str_comp(pName, "base_shotgun_until") == 0) Acc.m_BaseShotgunUntil = Value;
		else if(str_comp(pName, "base_grenade_until") == 0) Acc.m_BaseGrenadeUntil = Value;
		else if(str_comp(pName, "base_laser_until") == 0) Acc.m_BaseLaserUntil = Value;
		else if(str_comp(pName, "braintee_transfer_until") == 0) Acc.m_StealTeeTransferUntil = Value;
		else if(str_comp(pName, "base_shotgun_enabled") == 0) Acc.m_BaseShotgunEnabled = Value != 0;
		else if(str_comp(pName, "base_grenade_enabled") == 0) Acc.m_BaseGrenadeEnabled = Value != 0;
		else if(str_comp(pName, "base_laser_enabled") == 0) Acc.m_BaseLaserEnabled = Value != 0;
		else if(str_comp(pName, "weapon_vacuum_until") == 0) Acc.m_WeaponVacuumUntil = Value;
		else if(str_comp(pName, "weapon_swapper_until") == 0) Acc.m_WeaponSwapperUntil = Value;
		else if(str_comp(pName, "weapon_heli_until") == 0) Acc.m_WeaponHeliUntil = Value;
		else if(str_comp(pName, "weapon_gorgone_until") == 0) Acc.m_WeaponGorgoneUntil = Value;
		else if(str_comp(pName, "weapon_telekinesis_until") == 0) Acc.m_WeaponTelekinesisUntil = Value;
		else if(str_comp(pName, "weapon_burbulator_until") == 0) Acc.m_WeaponBurbulatorUntil = Value;
		else if(str_comp(pName, "weapon_vacuum_enabled") == 0) Acc.m_WeaponVacuumEnabled = Value != 0;
		else if(str_comp(pName, "weapon_swapper_enabled") == 0) Acc.m_WeaponSwapperEnabled = Value != 0;
		else if(str_comp(pName, "weapon_heli_enabled") == 0) Acc.m_WeaponHeliEnabled = Value != 0;
		else if(str_comp(pName, "weapon_gorgone_enabled") == 0) Acc.m_WeaponGorgoneEnabled = Value != 0;
		else if(str_comp(pName, "weapon_telekinesis_enabled") == 0) Acc.m_WeaponTelekinesisEnabled = Value != 0;
		else if(str_comp(pName, "weapon_burbulator_enabled") == 0) Acc.m_WeaponBurbulatorEnabled = Value != 0;
		else if(str_comp(pName, "respawn_mode") == 0) Acc.m_RespawnMode = (int)Value;
		else if(str_comp(pName, "tutorial_stage") == 0) Acc.m_TutorialStage = (int)Value;
		else if(str_comp(pName, "auto_login") == 0) Acc.m_AutoLogin = Value != 0;
		else if(str_comp(pName, "door_tokens") == 0) Acc.m_DoorTokens = (int)Value;
		else if(str_comp(pName, "door_token_enabled") == 0) Acc.m_DoorTokenEnabled = Value != 0;
	};

	if(sqlite3_prepare_v2(m_pDatabase, "SELECT name,value FROM account_values WHERE login=?1", -1, &pStmt, nullptr) != SQLITE_OK)
		return FinishLoad(false);
	sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
	int StepResult = SQLITE_ROW;
	while((StepResult = sqlite3_step(pStmt)) == SQLITE_ROW)
		SetValue((const char *)sqlite3_column_text(pStmt, 0), sqlite3_column_int64(pStmt, 1));
	sqlite3_finalize(pStmt);
	if(StepResult != SQLITE_DONE)
		return FinishLoad(false);

	if(sqlite3_prepare_v2(m_pDatabase, "SELECT member_login FROM team_members WHERE owner_login=?1 ORDER BY member_login", -1, &pStmt, nullptr) != SQLITE_OK)
		return FinishLoad(false);
	sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
	while((StepResult = sqlite3_step(pStmt)) == SQLITE_ROW)
		Acc.m_Members.emplace_back((const char *)sqlite3_column_text(pStmt, 0));
	sqlite3_finalize(pStmt);
	if(StepResult != SQLITE_DONE)
		return FinishLoad(false);

	if(sqlite3_prepare_v2(m_pDatabase, "SELECT definition_id,slot_index,purchased,mutation,stored_balance FROM saved_braintees WHERE login=?1 ORDER BY slot_index", -1, &pStmt, nullptr) != SQLITE_OK)
		return FinishLoad(false);
	sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
	while((StepResult = sqlite3_step(pStmt)) == SQLITE_ROW)
	{
		SStealTeeSavedSlot Slot;
		str_copy(Slot.m_aDefinitionId, (const char *)sqlite3_column_text(pStmt, 0));
		Slot.m_SlotIndex = sqlite3_column_int(pStmt, 1);
		Slot.m_Purchased = sqlite3_column_int(pStmt, 2) != 0;
		Slot.m_Mutation = (EStealTeeMutation)sqlite3_column_int(pStmt, 3);
		Slot.m_StoredBalance = NormalizeStoredBalance(sqlite3_column_int64(pStmt, 4));
		Acc.m_SavedBaseStealTees.push_back(Slot);
	}
	sqlite3_finalize(pStmt);
	if(StepResult != SQLITE_DONE)
		return FinishLoad(false);
	if(!FinishLoad(true))
		return false;

	Acc.m_Vanish = false;
	auto Existing = m_Accounts.find(Acc.m_aLogin);
	if(Existing != m_Accounts.end())
	{
		Acc.m_SessionClientId = Existing->second.m_SessionClientId;
		Acc.m_Vanish = Existing->second.m_Vanish;
	}
	m_Accounts[Acc.m_aLogin] = Acc;
	if(UpdateBaseline)
		m_LastSavedAccounts[Acc.m_aLogin] = Acc;
	return true;
}

bool CStealTeeAccountManager::LoadAccountsFromDatabase()
{
	std::vector<std::string> vLogins;
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase, "SELECT login FROM accounts ORDER BY login", -1, &pStmt, nullptr) != SQLITE_OK)
		return false;
	while(sqlite3_step(pStmt) == SQLITE_ROW)
		vLogins.emplace_back((const char *)sqlite3_column_text(pStmt, 0));
	sqlite3_finalize(pStmt);
	for(const std::string &Login : vLogins)
	{
		if(!LoadAccountFromDatabase(Login.c_str()))
			return false;
	}
	return true;
}

bool CStealTeeAccountManager::LoadFromDisk()
{
	m_Accounts.clear();
	m_ClientLogins.clear();
	m_ClientSessionTokens.clear();
	m_LastSavedAccounts.clear();
	if(!OpenDatabase() || !CreateDatabaseSchema() || !LoadAccountsFromDatabase())
	{
		log_error("braintee_sql", "account database initialization failed; disabling account writes");
		m_Accounts.clear();
		m_LastSavedAccounts.clear();
		if(m_pDatabase)
			sqlite3_close_v2(m_pDatabase);
		m_pDatabase = nullptr;
		return false;
	}

	bool LegacyMigrationComplete = false;
	sqlite3_stmt *pMigrationStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase, "SELECT value FROM metadata WHERE key='legacy_json_migrated'", -1, &pMigrationStmt, nullptr) == SQLITE_OK)
		LegacyMigrationComplete = sqlite3_step(pMigrationStmt) == SQLITE_ROW;
	if(pMigrationStmt) sqlite3_finalize(pMigrationStmt);

	if(m_Accounts.empty() && !LegacyMigrationComplete)
	{
		if(!LoadLegacyJson())
			return false;
		if(!m_Accounts.empty())
		{
			log_info("braintee_sql", "migrating %d JSON accounts to SQLite", (int)m_Accounts.size());
			if(!SaveToDisk())
				return false;
		}
	}
	StealTeeSqlExec(m_pDatabase, "INSERT OR REPLACE INTO metadata(key,value) VALUES('legacy_json_migrated','1')", "mark legacy migration complete");
	m_LastSavedAccounts = m_Accounts;
	log_info("braintee_sql", "loaded %d accounts from %s", (int)m_Accounts.size(), ACCOUNT_DATABASE_FILE);
	return true;
}

bool CStealTeeAccountManager::RefreshAccount(const char *pLogin)
{
	return LoadAccountFromDatabase(pLogin);
}

bool CStealTeeAccountManager::LoadLegacyJson()
{
	StealTeeDbg("LoadFromDisk: begin");
	m_Accounts.clear();
	m_ClientLogins.clear();
	if(!m_pStorage)
	{
		StealTeeDbg("LoadFromDisk: no storage");
		return false;
	}

	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!m_pStorage->ReadFile(ACCOUNT_FILE, IStorage::TYPE_SAVE_OR_ABSOLUTE, &pFileData, &FileSize))
	{
		StealTeeDbg("LoadFromDisk: no file '%s', starting empty", ACCOUNT_FILE);
		return true;
	}

	StealTeeDbg("LoadFromDisk: read %u bytes from '%s'", FileSize, ACCOUNT_FILE);

	json_settings JsonSettings{};
	char aError[256];
	json_value *pRoot = JsonParseEx(&JsonSettings, (const json_char *)pFileData, FileSize, aError);
	free(pFileData);
	if(!pRoot || pRoot->type != json_object)
	{
		if(pRoot)
			json_value_free(pRoot);
		log_error("braintee", "failed to parse '%s': %s; starting with empty accounts", ACCOUNT_FILE, aError[0] ? aError : "invalid json");
		return true;
	}

	bool MigratedLegacyVip = false;
	bool MigratedBaseWeapons = false;
	const json_value *pAccounts = json_object_get(pRoot, "accounts");
	if(pAccounts && pAccounts->type == json_array)
	{
		for(int i = 0; i < json_array_length(pAccounts); i++)
		{
			const json_value *pObj = json_array_get(pAccounts, i);
			if(!pObj || pObj->type != json_object)
				continue;

			SStealTeeAccount Acc;
			const json_value *pLogin = json_object_get(pObj, "login");
			const json_value *pHash = json_object_get(pObj, "password_hash");
			if(!pLogin || pLogin->type != json_string)
				continue;
			str_copy(Acc.m_aLogin, json_string_get(pLogin));
			if(!Acc.m_aLogin[0])
				continue;
			if(pHash && pHash->type == json_string)
				str_copy(Acc.m_aPasswordHash, json_string_get(pHash));

			const json_value *pBalance = json_object_get(pObj, "balance");
			if(pBalance && pBalance->type == json_integer)
				Acc.m_Balance = std::max<int64_t>(0, json_int64_get(pBalance));

			const json_value *pRubles = json_object_get(pObj, "rubles");
			if(pRubles && pRubles->type == json_integer)
				Acc.m_Rubles = std::max(0, (int)json_int_get(pRubles));

			const json_value *pVipUntil = json_object_get(pObj, "vip_until");
			if(pVipUntil && pVipUntil->type == json_integer)
				Acc.m_VipUntil = std::max<int64_t>(0, json_int64_get(pVipUntil));
			else
			{
				const json_value *pVip = json_object_get(pObj, "vip");
				if(pVip && (pVip->type == json_boolean || pVip->type == json_integer) && JsonBool(pVip))
				{
					Acc.m_VipUntil = time_timestamp() + STEALTEE_VIP_DURATION_SECONDS;
					MigratedLegacyVip = true;
				}
			}

			const json_value *pVipPrefixEnabled = json_object_get(pObj, "vip_prefix_enabled");
			if(pVipPrefixEnabled && (pVipPrefixEnabled->type == json_boolean || pVipPrefixEnabled->type == json_integer))
				Acc.m_VipPrefixEnabled = JsonBool(pVipPrefixEnabled);

			const json_value *pRebirths = json_object_get(pObj, "rebirths");
			if(pRebirths && pRebirths->type == json_integer)
				Acc.m_Rebirths = std::max(0, (int)json_int_get(pRebirths));
			if(!Acc.IsVipActive())
				Acc.m_VipPrefixEnabled = false;

			const json_value *pBaseId = json_object_get(pObj, "base_id");
			if(pBaseId && pBaseId->type == json_integer)
				Acc.m_BaseId = (int)json_int_get(pBaseId);

			const json_value *pOwnsBase = json_object_get(pObj, "owns_base");
			if(pOwnsBase && (pOwnsBase->type == json_boolean || pOwnsBase->type == json_integer))
				Acc.m_OwnsBase = JsonBool(pOwnsBase);
			else if(Acc.m_BaseId >= 0)
				Acc.m_OwnsBase = true;

			const json_value *pBaseTimerUpgrade = json_object_get(pObj, "base_timer_upgrade");
			if(pBaseTimerUpgrade && pBaseTimerUpgrade->type == json_integer)
				Acc.m_BaseTimerUpgradeLevel = std::max(0, (int)json_int_get(pBaseTimerUpgrade));

			const json_value *pHammerStrengthUpgrade = json_object_get(pObj, "hammer_strength_upgrade");
			if(pHammerStrengthUpgrade && pHammerStrengthUpgrade->type == json_integer)
				Acc.m_HammerStrengthUpgradeLevel = std::max(0, (int)json_int_get(pHammerStrengthUpgrade));

			const json_value *pHammerCritChanceUpgrade = json_object_get(pObj, "hammer_crit_chance_upgrade");
			if(pHammerCritChanceUpgrade && pHammerCritChanceUpgrade->type == json_integer)
				Acc.m_HammerCritChanceUpgradeLevel = std::max(0, (int)json_int_get(pHammerCritChanceUpgrade));

			const json_value *pHammerCritPowerUpgrade = json_object_get(pObj, "hammer_crit_power_upgrade");
			if(pHammerCritPowerUpgrade && pHammerCritPowerUpgrade->type == json_integer)
				Acc.m_HammerCritPowerUpgradeLevel = std::max(0, (int)json_int_get(pHammerCritPowerUpgrade));

			const json_value *pHammerStrengthUntil = json_object_get(pObj, "hammer_strength_until");
			if(pHammerStrengthUntil && pHammerStrengthUntil->type == json_integer)
				Acc.m_HammerStrengthUntil = json_int64_get(pHammerStrengthUntil);

			const json_value *pHammerCritChanceUntil = json_object_get(pObj, "hammer_crit_chance_until");
			if(pHammerCritChanceUntil && pHammerCritChanceUntil->type == json_integer)
				Acc.m_HammerCritChanceUntil = json_int64_get(pHammerCritChanceUntil);

			const json_value *pHammerCritPowerUntil = json_object_get(pObj, "hammer_crit_power_until");
			if(pHammerCritPowerUntil && pHammerCritPowerUntil->type == json_integer)
				Acc.m_HammerCritPowerUntil = json_int64_get(pHammerCritPowerUntil);

			const json_value *pHammerLevelsV2 = json_object_get(pObj, "hammer_levels_v2");
			if(!pHammerLevelsV2 || !JsonBool(pHammerLevelsV2))
			{
				Acc.m_HammerStrengthUpgradeLevel = std::min(30, Acc.m_HammerStrengthUpgradeLevel * 3);
				Acc.m_HammerCritChanceUpgradeLevel = std::min(30, Acc.m_HammerCritChanceUpgradeLevel * 3);
				Acc.m_HammerCritPowerUpgradeLevel = std::min(30, Acc.m_HammerCritPowerUpgradeLevel * 3);
			}
			const json_value *pHammerMode = json_object_get(pObj, "hammer_mode");
			if(pHammerMode && pHammerMode->type == json_integer)
				Acc.m_HammerMode = std::clamp((int)json_int_get(pHammerMode), 0, 2);
			Acc.m_HammerCritChanceUntil = std::max(Acc.m_HammerCritChanceUntil, Acc.m_HammerCritPowerUntil);
			Acc.m_HammerCritPowerUntil = Acc.m_HammerCritChanceUntil;

			const json_value *pBaseShotgunPurchased = json_object_get(pObj, "base_shotgun_purchased");
			if(pBaseShotgunPurchased && (pBaseShotgunPurchased->type == json_boolean || pBaseShotgunPurchased->type == json_integer))
				Acc.m_BaseShotgunPurchased = JsonBool(pBaseShotgunPurchased);

			const json_value *pBaseGrenadePurchased = json_object_get(pObj, "base_grenade_purchased");
			if(pBaseGrenadePurchased && (pBaseGrenadePurchased->type == json_boolean || pBaseGrenadePurchased->type == json_integer))
				Acc.m_BaseGrenadePurchased = JsonBool(pBaseGrenadePurchased);

			const json_value *pBaseLaserPurchased = json_object_get(pObj, "base_laser_purchased");
			if(pBaseLaserPurchased && (pBaseLaserPurchased->type == json_boolean || pBaseLaserPurchased->type == json_integer))
				Acc.m_BaseLaserPurchased = JsonBool(pBaseLaserPurchased);

			const json_value *pBaseInvisibleUntil = json_object_get(pObj, "base_invisible_until");
			if(pBaseInvisibleUntil && pBaseInvisibleUntil->type == json_integer)
				Acc.m_BaseInvisibleUntil = std::max<int64_t>(0, json_int64_get(pBaseInvisibleUntil));

			const json_value *pBaseShotgunUses = json_object_get(pObj, "base_shotgun_uses");
			if(pBaseShotgunUses && pBaseShotgunUses->type == json_integer)
				Acc.m_BaseShotgunUses = std::max(0, (int)json_int_get(pBaseShotgunUses));
			else if(Acc.m_BaseShotgunPurchased)
				Acc.m_BaseShotgunUses = STEALTEE_BASE_WEAPON_USES_PER_PURCHASE;

			const json_value *pBaseGrenadeUses = json_object_get(pObj, "base_grenade_uses");
			if(pBaseGrenadeUses && pBaseGrenadeUses->type == json_integer)
				Acc.m_BaseGrenadeUses = std::max(0, (int)json_int_get(pBaseGrenadeUses));
			else if(Acc.m_BaseGrenadePurchased)
				Acc.m_BaseGrenadeUses = STEALTEE_BASE_WEAPON_USES_PER_PURCHASE;

			const json_value *pBaseLaserUses = json_object_get(pObj, "base_laser_uses");
			if(pBaseLaserUses && pBaseLaserUses->type == json_integer)
				Acc.m_BaseLaserUses = std::max(0, (int)json_int_get(pBaseLaserUses));
			else if(Acc.m_BaseLaserPurchased)
				Acc.m_BaseLaserUses = STEALTEE_BASE_WEAPON_USES_PER_PURCHASE;

			Acc.m_BaseShotgunPurchased = Acc.m_BaseShotgunUses > 0;
			Acc.m_BaseGrenadePurchased = Acc.m_BaseGrenadeUses > 0;
			Acc.m_BaseLaserPurchased = Acc.m_BaseLaserUses > 0;

			const json_value *pBaseShotgunUntil = json_object_get(pObj, "base_shotgun_until");
			const json_value *pBaseGrenadeUntil = json_object_get(pObj, "base_grenade_until");
			const json_value *pBaseLaserUntil = json_object_get(pObj, "base_laser_until");
			if(pBaseShotgunUntil && pBaseShotgunUntil->type == json_integer)
				Acc.m_BaseShotgunUntil = std::max<int64_t>(0, json_int64_get(pBaseShotgunUntil));
			else if(Acc.m_BaseShotgunUses > 0)
			{
				Acc.m_BaseShotgunUntil = time_timestamp() + 12 * 60 * 60;
				MigratedBaseWeapons = true;
			}
			if(pBaseGrenadeUntil && pBaseGrenadeUntil->type == json_integer)
				Acc.m_BaseGrenadeUntil = std::max<int64_t>(0, json_int64_get(pBaseGrenadeUntil));
			else if(Acc.m_BaseGrenadeUses > 0)
			{
				Acc.m_BaseGrenadeUntil = time_timestamp() + 12 * 60 * 60;
				MigratedBaseWeapons = true;
			}
			if(pBaseLaserUntil && pBaseLaserUntil->type == json_integer)
				Acc.m_BaseLaserUntil = std::max<int64_t>(0, json_int64_get(pBaseLaserUntil));
			else if(Acc.m_BaseLaserUses > 0)
			{
				Acc.m_BaseLaserUntil = time_timestamp() + 12 * 60 * 60;
				MigratedBaseWeapons = true;
			}

			const json_value *pBaseShotgunEnabled = json_object_get(pObj, "base_shotgun_enabled");
			if(pBaseShotgunEnabled && (pBaseShotgunEnabled->type == json_boolean || pBaseShotgunEnabled->type == json_integer))
				Acc.m_BaseShotgunEnabled = JsonBool(pBaseShotgunEnabled, true);

			const json_value *pBaseGrenadeEnabled = json_object_get(pObj, "base_grenade_enabled");
			if(pBaseGrenadeEnabled && (pBaseGrenadeEnabled->type == json_boolean || pBaseGrenadeEnabled->type == json_integer))
				Acc.m_BaseGrenadeEnabled = JsonBool(pBaseGrenadeEnabled, true);

			const json_value *pBaseLaserEnabled = json_object_get(pObj, "base_laser_enabled");
			if(pBaseLaserEnabled && (pBaseLaserEnabled->type == json_boolean || pBaseLaserEnabled->type == json_integer))
				Acc.m_BaseLaserEnabled = JsonBool(pBaseLaserEnabled, true);

			const json_value *pWeaponVacuumUntil = json_object_get(pObj, "weapon_vacuum_until");
			if(pWeaponVacuumUntil && pWeaponVacuumUntil->type == json_integer)
				Acc.m_WeaponVacuumUntil = json_int64_get(pWeaponVacuumUntil);

			const json_value *pWeaponSwapperUntil = json_object_get(pObj, "weapon_swapper_until");
			if(pWeaponSwapperUntil && pWeaponSwapperUntil->type == json_integer)
				Acc.m_WeaponSwapperUntil = json_int64_get(pWeaponSwapperUntil);

			const json_value *pWeaponHeliUntil = json_object_get(pObj, "weapon_heli_until");
			if(pWeaponHeliUntil && pWeaponHeliUntil->type == json_integer)
				Acc.m_WeaponHeliUntil = json_int64_get(pWeaponHeliUntil);

			const json_value *pWeaponGorgoneUntil = json_object_get(pObj, "weapon_gorgone_until");
			if(pWeaponGorgoneUntil && pWeaponGorgoneUntil->type == json_integer)
				Acc.m_WeaponGorgoneUntil = json_int64_get(pWeaponGorgoneUntil);
			const json_value *pWeaponTelekinesisUntil = json_object_get(pObj, "weapon_telekinesis_until");
			if(pWeaponTelekinesisUntil && pWeaponTelekinesisUntil->type == json_integer)
				Acc.m_WeaponTelekinesisUntil = json_int64_get(pWeaponTelekinesisUntil);

			const json_value *pWeaponVacuumEnabled = json_object_get(pObj, "weapon_vacuum_enabled");
			if(pWeaponVacuumEnabled && (pWeaponVacuumEnabled->type == json_boolean || pWeaponVacuumEnabled->type == json_integer))
				Acc.m_WeaponVacuumEnabled = JsonBool(pWeaponVacuumEnabled, true);

			const json_value *pWeaponSwapperEnabled = json_object_get(pObj, "weapon_swapper_enabled");
			if(pWeaponSwapperEnabled && (pWeaponSwapperEnabled->type == json_boolean || pWeaponSwapperEnabled->type == json_integer))
				Acc.m_WeaponSwapperEnabled = JsonBool(pWeaponSwapperEnabled, true);

			const json_value *pWeaponHeliEnabled = json_object_get(pObj, "weapon_heli_enabled");
			if(pWeaponHeliEnabled && (pWeaponHeliEnabled->type == json_boolean || pWeaponHeliEnabled->type == json_integer))
				Acc.m_WeaponHeliEnabled = JsonBool(pWeaponHeliEnabled, true);

			const json_value *pWeaponGorgoneEnabled = json_object_get(pObj, "weapon_gorgone_enabled");
			if(pWeaponGorgoneEnabled && (pWeaponGorgoneEnabled->type == json_boolean || pWeaponGorgoneEnabled->type == json_integer))
				Acc.m_WeaponGorgoneEnabled = JsonBool(pWeaponGorgoneEnabled, true);
			const json_value *pWeaponTelekinesisEnabled = json_object_get(pObj, "weapon_telekinesis_enabled");
			if(pWeaponTelekinesisEnabled && (pWeaponTelekinesisEnabled->type == json_boolean || pWeaponTelekinesisEnabled->type == json_integer))
				Acc.m_WeaponTelekinesisEnabled = JsonBool(pWeaponTelekinesisEnabled, true);

			const json_value *pRespawn = json_object_get(pObj, "respawn_mode");
			if(pRespawn && pRespawn->type == json_integer)
				Acc.m_RespawnMode = (int)json_int_get(pRespawn);
			const json_value *pTutorialStage = json_object_get(pObj, "tutorial_stage");
			if(pTutorialStage && pTutorialStage->type == json_integer)
				Acc.m_TutorialStage = std::clamp((int)json_int_get(pTutorialStage), 0, 3);

			const json_value *pAutoLogin = json_object_get(pObj, "auto_login");
			if(pAutoLogin && (pAutoLogin->type == json_boolean || pAutoLogin->type == json_integer))
				Acc.m_AutoLogin = JsonBool(pAutoLogin, true);

			const json_value *pDoorTokens = json_object_get(pObj, "door_tokens");
			if(pDoorTokens && pDoorTokens->type == json_integer)
				Acc.m_DoorTokens = std::max(0, (int)json_int_get(pDoorTokens));

			const json_value *pDoorTokenEnabled = json_object_get(pObj, "door_token_enabled");
			if(pDoorTokenEnabled && (pDoorTokenEnabled->type == json_boolean || pDoorTokenEnabled->type == json_integer))
				Acc.m_DoorTokenEnabled = JsonBool(pDoorTokenEnabled);
			if(Acc.m_DoorTokens <= 0)
				Acc.m_DoorTokenEnabled = false;

			const json_value *pRconRole = json_object_get(pObj, "rcon_role");
			if(pRconRole && pRconRole->type == json_string)
				Acc.m_RconRole = ParseAccountRole(json_string_get(pRconRole));

			const json_value *pVanish = json_object_get(pObj, "vanish");
			if(pVanish && (pVanish->type == json_boolean || pVanish->type == json_integer))
				Acc.m_Vanish = JsonBool(pVanish);
			// Vanish is session-only because its return position is runtime state.
			Acc.m_Vanish = false;
			if(Acc.m_RconRole == EStealTeeAccountRole::NONE)
				Acc.m_Vanish = false;

			const json_value *pAuthIp = json_object_get(pObj, "auth_ip");
			if(pAuthIp && pAuthIp->type == json_string)
				str_copy(Acc.m_aAuthIp, json_string_get(pAuthIp));

			const json_value *pTimeoutCode = json_object_get(pObj, "timeout_code");
			if(pTimeoutCode && pTimeoutCode->type == json_string)
				str_copy(Acc.m_aTimeoutCode, json_string_get(pTimeoutCode));

			const json_value *pTeamLeader = json_object_get(pObj, "team_leader");
			if(pTeamLeader && pTeamLeader->type == json_string)
				str_copy(Acc.m_aTeamLeaderLogin, json_string_get(pTeamLeader));

			const json_value *pMembers = json_object_get(pObj, "members");
			if(pMembers && pMembers->type == json_array)
			{
				for(int m = 0; m < json_array_length(pMembers); m++)
				{
					const json_value *pMember = json_array_get(pMembers, m);
					if(pMember && pMember->type == json_string)
						Acc.m_Members.emplace_back(json_string_get(pMember));
				}
			}

			const json_value *pStealTees = json_object_get(pObj, "braintees");
			if(pStealTees && pStealTees->type == json_array)
			{
				for(int b = 0; b < json_array_length(pStealTees); b++)
				{
					const json_value *pSlot = json_array_get(pStealTees, b);
					if(!pSlot || pSlot->type != json_object)
						continue;

					SStealTeeSavedSlot Saved;
					const json_value *pId = json_object_get(pSlot, "id");
					if(pId && pId->type == json_string)
						str_copy(Saved.m_aDefinitionId, json_string_get(pId));

					const json_value *pSlotIndex = json_object_get(pSlot, "slot");
					if(pSlotIndex && pSlotIndex->type == json_integer)
						Saved.m_SlotIndex = (int)json_int_get(pSlotIndex);

					const json_value *pPurchased = json_object_get(pSlot, "purchased");
					if(pPurchased && (pPurchased->type == json_boolean || pPurchased->type == json_integer))
						Saved.m_Purchased = JsonBool(pPurchased);

					const json_value *pRainbow = json_object_get(pSlot, "rainbow");
					if(pRainbow && (pRainbow->type == json_boolean || pRainbow->type == json_integer))
						Saved.m_Mutation = JsonBool(pRainbow) ? EStealTeeMutation::RAINBOW : EStealTeeMutation::NONE;

					const json_value *pMutation = json_object_get(pSlot, "mutation");
					if(pMutation && pMutation->type == json_string)
					{
						const char *pMutationName = json_string_get(pMutation);
						if(str_comp_nocase(pMutationName, "rainbow") == 0)
							Saved.m_Mutation = EStealTeeMutation::RAINBOW;
						else if(str_comp_nocase(pMutationName, "radiation") == 0)
							Saved.m_Mutation = EStealTeeMutation::RADIATION;
						else if(str_comp_nocase(pMutationName, "fire") == 0)
							Saved.m_Mutation = EStealTeeMutation::FIRE;
						else
							Saved.m_Mutation = EStealTeeMutation::NONE;
					}

					const json_value *pStored = json_object_get(pSlot, "stored");
					if(pStored && pStored->type == json_integer)
						Saved.m_StoredBalance = NormalizeStoredBalance(json_int64_get(pStored));

					if(Saved.m_aDefinitionId[0] && Saved.m_SlotIndex >= 0 && Acc.m_SavedBaseStealTees.size() < 256)
						Acc.m_SavedBaseStealTees.push_back(Saved);
				}
			}

			Acc.m_SessionClientId = -1;
			m_Accounts[Acc.m_aLogin] = Acc;
			StealTeeDbg("LoadFromDisk: account '%s' base_id=%d owns_base=%d braintees=%d balance=%lld",
				Acc.m_aLogin, Acc.m_BaseId, Acc.m_OwnsBase ? 1 : 0, (int)Acc.m_SavedBaseStealTees.size(), (long long)Acc.m_Balance);
		}
	}

	json_value_free(pRoot);

	for(auto &Entry : m_Accounts)
	{
		SStealTeeAccount &Acc = Entry.second;
		if(Acc.m_aTeamLeaderLogin[0])
			continue;
		for(const auto &OwnerEntry : m_Accounts)
		{
			const SStealTeeAccount &Owner = OwnerEntry.second;
			for(const std::string &Member : Owner.m_Members)
			{
				if(Member == Acc.m_aLogin)
				{
					str_copy(Acc.m_aTeamLeaderLogin, Owner.m_aLogin);
					if(!Acc.m_OwnsBase && Acc.m_BaseId == Owner.m_BaseId)
						Acc.m_BaseId = -1;
					break;
				}
			}
		}
	}

	log_info("braintee", "loaded %d accounts", (int)m_Accounts.size());
	if(MigratedLegacyVip || MigratedBaseWeapons)
	{
		if(MigratedLegacyVip)
			log_info("braintee", "migrating legacy permanent VIP accounts to 30-day VIP");
		if(MigratedBaseWeapons)
			log_info("braintee", "migrating base weapon uses to 3-day rentals");
		SaveToDisk();
	}
	StealTeeDbg("LoadFromDisk: done (%d accounts)", (int)m_Accounts.size());
	return true;
}

#if 0 // Legacy JSON writer kept only as migration reference. SQLite is authoritative.
bool CStealTeeAccountManager::SaveToDisk() const
{
	StealTeeDbg("SaveToDisk: begin (%d accounts)", (int)m_Accounts.size());
	if(!m_pStorage)
	{
		StealTeeDbg("SaveToDisk: FAIL no storage");
		return false;
	}

	IOHANDLE File = m_pStorage->OpenFile(ACCOUNT_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
	{
		StealTeeDbg("SaveToDisk: FAIL open '%s'", ACCOUNT_FILE);
		return false;
	}

	static const char aHeader[] = "{\n  \"accounts\": [\n";
	io_write(File, aHeader, str_length(aHeader));

	bool First = true;
	for(const auto &Entry : m_Accounts)
	{
		const SStealTeeAccount &Acc = Entry.second;
		char aLogin[256];
		char aPasswordHash[256];
		char aAuthIp[128];
		char aTimeoutCode[256];
		char aTeamLeader[256];
		EscapeAccountJson(aLogin, sizeof(aLogin), Acc.m_aLogin);
		EscapeAccountJson(aPasswordHash, sizeof(aPasswordHash), Acc.m_aPasswordHash);
		EscapeAccountJson(aAuthIp, sizeof(aAuthIp), Acc.m_aAuthIp);
		EscapeAccountJson(aTimeoutCode, sizeof(aTimeoutCode), Acc.m_aTimeoutCode);
		EscapeAccountJson(aTeamLeader, sizeof(aTeamLeader), Acc.m_aTeamLeaderLogin);
		char aBuf[4096];
		str_format(aBuf, sizeof(aBuf),
			"%s    {\"login\":\"%s\",\"password_hash\":\"%s\",\"balance\":%lld,\"rubles\":%d,\"vip\":%s,\"vip_until\":%lld,\"vip_prefix_enabled\":%s,\"base_id\":%d,\"owns_base\":%s,\"base_timer_upgrade\":%d,\"hammer_strength_upgrade\":%d,\"hammer_crit_chance_upgrade\":%d,\"hammer_crit_power_upgrade\":%d,\"hammer_strength_until\":%lld,\"hammer_crit_chance_until\":%lld,\"hammer_crit_power_until\":%lld,\"hammer_levels_v2\":true,\"hammer_mode\":%d,\"base_shotgun_purchased\":%s,\"base_grenade_purchased\":%s,\"base_laser_purchased\":%s,\"base_shotgun_uses\":%d,\"base_grenade_uses\":%d,\"base_laser_uses\":%d,\"base_shotgun_enabled\":%s,\"base_grenade_enabled\":%s,\"base_laser_enabled\":%s,\"weapon_vacuum_until\":%lld,\"weapon_swapper_until\":%lld,\"weapon_heli_until\":%lld,\"weapon_gorgone_until\":%lld,\"weapon_telekinesis_until\":%lld,\"weapon_vacuum_enabled\":%s,\"weapon_swapper_enabled\":%s,\"weapon_heli_enabled\":%s,\"weapon_gorgone_enabled\":%s,\"weapon_telekinesis_enabled\":%s,\"respawn_mode\":%d,\"tutorial_stage\":%d,\"auto_login\":%s,\"door_tokens\":%d,\"door_token_enabled\":%s,\"rcon_role\":\"%s\",\"vanish\":%s,\"auth_ip\":\"%s\",\"timeout_code\":\"%s\",\"team_leader\":\"%s\",\"members\":[",
			First ? "" : ",\n", aLogin, aPasswordHash, (long long)Acc.m_Balance, Acc.m_Rubles, Acc.IsVipActive() ? "true" : "false", (long long)Acc.m_VipUntil, Acc.m_VipPrefixEnabled ? "true" : "false", Acc.m_BaseId, Acc.m_OwnsBase ? "true" : "false",
			Acc.m_BaseTimerUpgradeLevel, Acc.m_HammerStrengthUpgradeLevel, Acc.m_HammerCritChanceUpgradeLevel, Acc.m_HammerCritPowerUpgradeLevel,
			(long long)Acc.m_HammerStrengthUntil, (long long)Acc.m_HammerCritChanceUntil, (long long)Acc.m_HammerCritPowerUntil, Acc.m_HammerMode,
			Acc.m_BaseShotgunPurchased ? "true" : "false", Acc.m_BaseGrenadePurchased ? "true" : "false", Acc.m_BaseLaserPurchased ? "true" : "false",
			Acc.m_BaseShotgunUses, Acc.m_BaseGrenadeUses, Acc.m_BaseLaserUses,
			Acc.m_BaseShotgunEnabled ? "true" : "false", Acc.m_BaseGrenadeEnabled ? "true" : "false", Acc.m_BaseLaserEnabled ? "true" : "false",
			(long long)Acc.m_WeaponVacuumUntil, (long long)Acc.m_WeaponSwapperUntil, (long long)Acc.m_WeaponHeliUntil, (long long)Acc.m_WeaponGorgoneUntil, (long long)Acc.m_WeaponTelekinesisUntil,
			Acc.m_WeaponVacuumEnabled ? "true" : "false", Acc.m_WeaponSwapperEnabled ? "true" : "false", Acc.m_WeaponHeliEnabled ? "true" : "false", Acc.m_WeaponGorgoneEnabled ? "true" : "false", Acc.m_WeaponTelekinesisEnabled ? "true" : "false",
			Acc.m_RespawnMode, Acc.m_TutorialStage, Acc.m_AutoLogin ? "true" : "false", Acc.m_DoorTokens, Acc.m_DoorTokenEnabled ? "true" : "false", AccountRoleName(Acc.m_RconRole), Acc.m_Vanish ? "true" : "false",
			aAuthIp, aTimeoutCode, aTeamLeader);
		io_write(File, aBuf, str_length(aBuf));
		First = false;

		for(size_t m = 0; m < Acc.m_Members.size(); m++)
		{
			char aEscapedMember[256];
			EscapeAccountJson(aEscapedMember, sizeof(aEscapedMember), Acc.m_Members[m].c_str());
			char aMember[320];
			str_format(aMember, sizeof(aMember), "%s\"%s\"", m == 0 ? "" : ",", aEscapedMember);
			io_write(File, aMember, str_length(aMember));
		}

		char aStealTeeHeader[256];
		str_format(aStealTeeHeader, sizeof(aStealTeeHeader),
			"],\"base_shotgun_until\":%lld,\"base_grenade_until\":%lld,\"base_laser_until\":%lld,\"braintees\":[",
			(long long)Acc.m_BaseShotgunUntil, (long long)Acc.m_BaseGrenadeUntil, (long long)Acc.m_BaseLaserUntil);
		io_write(File, aStealTeeHeader, str_length(aStealTeeHeader));

		for(size_t b = 0; b < Acc.m_SavedBaseStealTees.size(); b++)
		{
			const SStealTeeSavedSlot &Slot = Acc.m_SavedBaseStealTees[b];
			char aEscapedId[256];
			EscapeAccountJson(aEscapedId, sizeof(aEscapedId), Slot.m_aDefinitionId);
			char aSlot[256];
			const char *pMutation = "none";
			if(Slot.m_Mutation == EStealTeeMutation::RAINBOW)
				pMutation = "rainbow";
			else if(Slot.m_Mutation == EStealTeeMutation::RADIATION)
				pMutation = "radiation";
			else if(Slot.m_Mutation == EStealTeeMutation::FIRE)
				pMutation = "fire";
			str_format(aSlot, sizeof(aSlot),
				"%s{\"id\":\"%s\",\"slot\":%d,\"purchased\":%s,\"rainbow\":%s,\"mutation\":\"%s\",\"stored\":%lld}",
				b == 0 ? "" : ",", aEscapedId, Slot.m_SlotIndex, Slot.m_Purchased ? "true" : "false",
				Slot.m_Mutation == EStealTeeMutation::RAINBOW ? "true" : "false", pMutation, (long long)Slot.m_StoredBalance);
			io_write(File, aSlot, str_length(aSlot));
		}

		static const char aAccountEnd[] = "]}";
		io_write(File, aAccountEnd, str_length(aAccountEnd));
	}

	static const char aFooter[] = "\n  ]\n}\n";
	io_write(File, aFooter, str_length(aFooter));
	io_close(File);
	StealTeeDbg("SaveToDisk: done -> '%s'", ACCOUNT_FILE);
	return true;
}
#endif

bool CStealTeeAccountManager::AccountPersistedEqual(const SStealTeeAccount &A, const SStealTeeAccount &B) const
{
	if(str_comp(A.m_aPasswordHash, B.m_aPasswordHash) != 0 || A.m_Balance != B.m_Balance || A.m_Experience != B.m_Experience || A.m_Rubles != B.m_Rubles ||
		A.m_VipUntil != B.m_VipUntil || A.m_OfflineIncomeSince != B.m_OfflineIncomeSince || A.m_VipPrefixEnabled != B.m_VipPrefixEnabled || A.m_Rebirths != B.m_Rebirths || A.m_BaseId != B.m_BaseId ||
		A.m_OwnsBase != B.m_OwnsBase || A.m_BaseTimerUpgradeLevel != B.m_BaseTimerUpgradeLevel ||
		A.m_HammerStrengthUpgradeLevel != B.m_HammerStrengthUpgradeLevel || A.m_HammerCritChanceUpgradeLevel != B.m_HammerCritChanceUpgradeLevel ||
		A.m_HammerCritPowerUpgradeLevel != B.m_HammerCritPowerUpgradeLevel || A.m_HammerStrengthUntil != B.m_HammerStrengthUntil ||
		A.m_HammerCritChanceUntil != B.m_HammerCritChanceUntil || A.m_HammerCritPowerUntil != B.m_HammerCritPowerUntil || A.m_HammerMode != B.m_HammerMode ||
		A.m_BaseShotgunPurchased != B.m_BaseShotgunPurchased || A.m_BaseGrenadePurchased != B.m_BaseGrenadePurchased || A.m_BaseLaserPurchased != B.m_BaseLaserPurchased || A.m_BaseInvisibleUntil != B.m_BaseInvisibleUntil ||
		A.m_BaseShotgunUses != B.m_BaseShotgunUses || A.m_BaseGrenadeUses != B.m_BaseGrenadeUses || A.m_BaseLaserUses != B.m_BaseLaserUses ||
		A.m_BaseShotgunUntil != B.m_BaseShotgunUntil || A.m_BaseGrenadeUntil != B.m_BaseGrenadeUntil || A.m_BaseLaserUntil != B.m_BaseLaserUntil || A.m_StealTeeTransferUntil != B.m_StealTeeTransferUntil ||
		A.m_BaseShotgunEnabled != B.m_BaseShotgunEnabled || A.m_BaseGrenadeEnabled != B.m_BaseGrenadeEnabled || A.m_BaseLaserEnabled != B.m_BaseLaserEnabled ||
		A.m_WeaponVacuumUntil != B.m_WeaponVacuumUntil || A.m_WeaponSwapperUntil != B.m_WeaponSwapperUntil || A.m_WeaponHeliUntil != B.m_WeaponHeliUntil ||
		A.m_WeaponGorgoneUntil != B.m_WeaponGorgoneUntil || A.m_WeaponTelekinesisUntil != B.m_WeaponTelekinesisUntil || A.m_WeaponBurbulatorUntil != B.m_WeaponBurbulatorUntil ||
		A.m_WeaponVacuumEnabled != B.m_WeaponVacuumEnabled || A.m_WeaponSwapperEnabled != B.m_WeaponSwapperEnabled || A.m_WeaponHeliEnabled != B.m_WeaponHeliEnabled ||
		A.m_WeaponGorgoneEnabled != B.m_WeaponGorgoneEnabled || A.m_WeaponTelekinesisEnabled != B.m_WeaponTelekinesisEnabled || A.m_WeaponBurbulatorEnabled != B.m_WeaponBurbulatorEnabled ||
		A.m_RespawnMode != B.m_RespawnMode || A.m_TutorialStage != B.m_TutorialStage || A.m_AutoLogin != B.m_AutoLogin ||
		A.m_DoorTokens != B.m_DoorTokens || A.m_DoorTokenEnabled != B.m_DoorTokenEnabled || A.m_RconRole != B.m_RconRole ||
		str_comp(A.m_aAuthIp, B.m_aAuthIp) != 0 || str_comp(A.m_aTimeoutCode, B.m_aTimeoutCode) != 0 ||
		str_comp(A.m_aTeamLeaderLogin, B.m_aTeamLeaderLogin) != 0 || A.m_Members != B.m_Members ||
		A.m_SavedBaseStealTees.size() != B.m_SavedBaseStealTees.size())
		return false;
	for(size_t i = 0; i < A.m_SavedBaseStealTees.size(); i++)
	{
		const SStealTeeSavedSlot &X = A.m_SavedBaseStealTees[i];
		const SStealTeeSavedSlot &Y = B.m_SavedBaseStealTees[i];
		if(str_comp(X.m_aDefinitionId, Y.m_aDefinitionId) != 0 || X.m_SlotIndex != Y.m_SlotIndex || X.m_Purchased != Y.m_Purchased || X.m_Mutation != Y.m_Mutation || X.m_StoredBalance != Y.m_StoredBalance)
			return false;
	}
	return true;
}

static bool SavedStealTeesEqual(const std::vector<SStealTeeSavedSlot> &A, const std::vector<SStealTeeSavedSlot> &B)
{
	if(A.size() != B.size())
		return false;
	for(size_t i = 0; i < A.size(); i++)
	{
		if(str_comp(A[i].m_aDefinitionId, B[i].m_aDefinitionId) != 0 || A[i].m_SlotIndex != B[i].m_SlotIndex ||
			A[i].m_Purchased != B[i].m_Purchased || A[i].m_Mutation != B[i].m_Mutation || A[i].m_StoredBalance != B[i].m_StoredBalance)
			return false;
	}
	return true;
}

static void MergeConcurrentAccountChanges(const SStealTeeAccount &Base, const SStealTeeAccount &Local, SStealTeeAccount &Remote)
{
	// Balance, experience, DDubles and door tokens are already updated atomically by their
	// dedicated methods. Only merge them when an older composite operation changed
	// the local snapshot (for example rebirth or transfer).
	if(Local.m_Balance != Base.m_Balance)
		Remote.m_Balance = AddBalanceClamped(Remote.m_Balance, Local.m_Balance - Base.m_Balance);
	if(Local.m_Rubles != Base.m_Rubles)
		Remote.m_Rubles = std::max(0, Remote.m_Rubles + (Local.m_Rubles - Base.m_Rubles));
	if(Local.m_DoorTokens != Base.m_DoorTokens)
		Remote.m_DoorTokens = std::max(0, Remote.m_DoorTokens + (Local.m_DoorTokens - Base.m_DoorTokens));

#define MERGE_ACCOUNT_FIELD(Field) \
	if(Local.Field != Base.Field) \
		Remote.Field = Local.Field
	MERGE_ACCOUNT_FIELD(m_VipUntil);
	MERGE_ACCOUNT_FIELD(m_OfflineIncomeSince);
	MERGE_ACCOUNT_FIELD(m_VipPrefixEnabled);
	MERGE_ACCOUNT_FIELD(m_Rebirths);
	MERGE_ACCOUNT_FIELD(m_BaseId);
	MERGE_ACCOUNT_FIELD(m_OwnsBase);
	MERGE_ACCOUNT_FIELD(m_BaseTimerUpgradeLevel);
	MERGE_ACCOUNT_FIELD(m_HammerStrengthUpgradeLevel);
	MERGE_ACCOUNT_FIELD(m_HammerCritChanceUpgradeLevel);
	MERGE_ACCOUNT_FIELD(m_HammerCritPowerUpgradeLevel);
	MERGE_ACCOUNT_FIELD(m_HammerStrengthUntil);
	MERGE_ACCOUNT_FIELD(m_HammerCritChanceUntil);
	MERGE_ACCOUNT_FIELD(m_HammerCritPowerUntil);
	MERGE_ACCOUNT_FIELD(m_HammerMode);
	MERGE_ACCOUNT_FIELD(m_BaseShotgunPurchased);
	MERGE_ACCOUNT_FIELD(m_BaseGrenadePurchased);
	MERGE_ACCOUNT_FIELD(m_BaseLaserPurchased);
	MERGE_ACCOUNT_FIELD(m_BaseInvisibleUntil);
	MERGE_ACCOUNT_FIELD(m_BaseShotgunUses);
	MERGE_ACCOUNT_FIELD(m_BaseGrenadeUses);
	MERGE_ACCOUNT_FIELD(m_BaseLaserUses);
	MERGE_ACCOUNT_FIELD(m_BaseShotgunUntil);
	MERGE_ACCOUNT_FIELD(m_BaseGrenadeUntil);
	MERGE_ACCOUNT_FIELD(m_BaseLaserUntil);
	MERGE_ACCOUNT_FIELD(m_StealTeeTransferUntil);
	MERGE_ACCOUNT_FIELD(m_BaseShotgunEnabled);
	MERGE_ACCOUNT_FIELD(m_BaseGrenadeEnabled);
	MERGE_ACCOUNT_FIELD(m_BaseLaserEnabled);
	MERGE_ACCOUNT_FIELD(m_WeaponVacuumUntil);
	MERGE_ACCOUNT_FIELD(m_WeaponSwapperUntil);
	MERGE_ACCOUNT_FIELD(m_WeaponHeliUntil);
	MERGE_ACCOUNT_FIELD(m_WeaponGorgoneUntil);
	MERGE_ACCOUNT_FIELD(m_WeaponTelekinesisUntil);
	MERGE_ACCOUNT_FIELD(m_WeaponBurbulatorUntil);
	MERGE_ACCOUNT_FIELD(m_WeaponVacuumEnabled);
	MERGE_ACCOUNT_FIELD(m_WeaponSwapperEnabled);
	MERGE_ACCOUNT_FIELD(m_WeaponHeliEnabled);
	MERGE_ACCOUNT_FIELD(m_WeaponGorgoneEnabled);
	MERGE_ACCOUNT_FIELD(m_WeaponTelekinesisEnabled);
	MERGE_ACCOUNT_FIELD(m_WeaponBurbulatorEnabled);
	MERGE_ACCOUNT_FIELD(m_RespawnMode);
	MERGE_ACCOUNT_FIELD(m_TutorialStage);
	MERGE_ACCOUNT_FIELD(m_AutoLogin);
	MERGE_ACCOUNT_FIELD(m_DoorTokenEnabled);
	MERGE_ACCOUNT_FIELD(m_RconRole);
	if(str_comp(Local.m_aPasswordHash, Base.m_aPasswordHash) != 0)
		str_copy(Remote.m_aPasswordHash, Local.m_aPasswordHash);
	if(str_comp(Local.m_aAuthIp, Base.m_aAuthIp) != 0)
		str_copy(Remote.m_aAuthIp, Local.m_aAuthIp);
	if(str_comp(Local.m_aTimeoutCode, Base.m_aTimeoutCode) != 0)
		str_copy(Remote.m_aTimeoutCode, Local.m_aTimeoutCode);
	if(str_comp(Local.m_aTeamLeaderLogin, Base.m_aTeamLeaderLogin) != 0)
		str_copy(Remote.m_aTeamLeaderLogin, Local.m_aTeamLeaderLogin);
	if(Local.m_Members != Base.m_Members)
		Remote.m_Members = Local.m_Members;
	if(!SavedStealTeesEqual(Local.m_SavedBaseStealTees, Base.m_SavedBaseStealTees))
		Remote.m_SavedBaseStealTees = Local.m_SavedBaseStealTees;
#undef MERGE_ACCOUNT_FIELD

	Remote.m_SessionClientId = Local.m_SessionClientId;
	Remote.m_Vanish = Local.m_Vanish;
}

bool CStealTeeAccountManager::ValidateDatabaseSessionForWrite(const char *pLogin) const
{
	if(!m_pDatabase || !pLogin || !pLogin[0])
		return false;

	bool HasLocalSession = false;
	for(const auto &Entry : m_ClientLogins)
	{
		if(str_comp_nocase(Entry.second.c_str(), pLogin) != 0)
			continue;
		HasLocalSession = true;
		const auto TokenIt = m_ClientSessionTokens.find(Entry.first);
		if(TokenIt == m_ClientSessionTokens.end() || TokenIt->second.empty())
			continue;

		sqlite3_stmt *pStmt = nullptr;
		bool OwnsSession = sqlite3_prepare_v2(m_pDatabase,
			"SELECT 1 FROM account_sessions WHERE login=?1 AND token=?2", -1, &pStmt, nullptr) == SQLITE_OK;
		if(OwnsSession)
		{
			sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 2, TokenIt->second.c_str(), -1, SQLITE_TRANSIENT);
			OwnsSession = sqlite3_step(pStmt) == SQLITE_ROW;
		}
		if(pStmt)
			sqlite3_finalize(pStmt);
		if(OwnsSession)
			return true;
	}

	// Offline RCON operations have no local player session. Active players must
	// still own the shared SQLite session before this process may write.
	return !HasLocalSession;
}

const std::string *CStealTeeAccountManager::LocalSessionTokenForLogin(const char *pLogin) const
{
	if(!pLogin || !pLogin[0])
		return nullptr;
	for(const auto &Entry : m_ClientLogins)
	{
		if(str_comp_nocase(Entry.second.c_str(), pLogin) != 0)
			continue;
		const auto TokenIt = m_ClientSessionTokens.find(Entry.first);
		if(TokenIt != m_ClientSessionTokens.end() && !TokenIt->second.empty())
			return &TokenIt->second;
	}
	return nullptr;
}

void CStealTeeAccountManager::ClearCachedBaseOwnership(const char *pLogin)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return;
	pAcc->m_BaseId = -1;
	pAcc->m_OwnsBase = false;
	pAcc->m_RespawnMode = 0;
	auto BaselineIt = m_LastSavedAccounts.find(pAcc->m_aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
	{
		BaselineIt->second.m_BaseId = -1;
		BaselineIt->second.m_OwnsBase = false;
		BaselineIt->second.m_RespawnMode = 0;
	}
}

bool CStealTeeAccountManager::SaveAccountToDatabase(const SStealTeeAccount &LocalAcc, SStealTeeAccount *pSavedAcc)
{
	// LoadAccountFromDatabase replaces the object stored in m_Accounts. LocalAcc
	// usually references that exact object, so keep an independent snapshot or
	// concurrent merge will silently lose local changes (notably saved braintees).
	const SStealTeeAccount LocalSnapshot = LocalAcc;
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin account save"))
		return false;
	if(!ValidateDatabaseSessionForWrite(LocalSnapshot.m_aLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback account save without session");
		log_warn("braintee_sql", "blocked stale account write for '%s'", LocalSnapshot.m_aLogin);
		return false;
	}

	SStealTeeAccount Acc = LocalSnapshot;
	const auto BaselineIt = m_LastSavedAccounts.find(LocalSnapshot.m_aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
	{
		if(!LoadAccountFromDatabase(LocalSnapshot.m_aLogin, false))
		{
			StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback missing account");
			return false;
		}
		const SStealTeeAccount *pRemote = GetByLogin(LocalSnapshot.m_aLogin);
		if(!pRemote)
		{
			StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback missing account cache");
			return false;
		}
		Acc = *pRemote;
		MergeConcurrentAccountChanges(BaselineIt->second, LocalSnapshot, Acc);
	}
	bool Success = true;
	sqlite3_stmt *pStmt = nullptr;
	auto Prepare = [&](const char *pSql) {
		return sqlite3_prepare_v2(m_pDatabase, pSql, -1, &pStmt, nullptr) == SQLITE_OK;
	};
	auto Done = [&]() {
		const bool Ok = sqlite3_step(pStmt) == SQLITE_DONE;
		sqlite3_finalize(pStmt);
		pStmt = nullptr;
		return Ok;
	};

	if(Prepare("INSERT INTO accounts(login,password_hash,auth_ip,timeout_code,team_leader_login,rcon_role) VALUES(?1,?2,?3,?4,?5,?6) "
		"ON CONFLICT(login) DO UPDATE SET password_hash=excluded.password_hash,auth_ip=excluded.auth_ip,timeout_code=excluded.timeout_code,team_leader_login=excluded.team_leader_login,rcon_role=excluded.rcon_role"))
	{
		sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, Acc.m_aPasswordHash, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 3, Acc.m_aAuthIp, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 4, Acc.m_aTimeoutCode, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 5, Acc.m_aTeamLeaderLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 6, AccountRoleName(Acc.m_RconRole), -1, SQLITE_TRANSIENT);
		Success = Done();
	}
	else
		Success = false;

	if(Success && Prepare("INSERT INTO account_values(login,name,value) VALUES(?1,?2,?3) "
		"ON CONFLICT(login,name) DO UPDATE SET value=excluded.value"))
	{
		auto Value = [&](const char *pName, int64_t Number) {
			sqlite3_reset(pStmt);
			sqlite3_clear_bindings(pStmt);
			sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 2, pName, -1, SQLITE_TRANSIENT);
			sqlite3_bind_int64(pStmt, 3, Number);
			return sqlite3_step(pStmt) == SQLITE_DONE;
		};
#define SAVE_ACCOUNT_VALUE(Name, Field) Success = Success && Value(Name, Acc.Field)
		SAVE_ACCOUNT_VALUE("balance", m_Balance); SAVE_ACCOUNT_VALUE("experience", m_Experience); SAVE_ACCOUNT_VALUE("rubles", m_Rubles); SAVE_ACCOUNT_VALUE("vip_until", m_VipUntil); SAVE_ACCOUNT_VALUE("offline_income_since", m_OfflineIncomeSince); SAVE_ACCOUNT_VALUE("vip_prefix_enabled", m_VipPrefixEnabled); SAVE_ACCOUNT_VALUE("rebirths", m_Rebirths);
		SAVE_ACCOUNT_VALUE("base_id", m_BaseId); SAVE_ACCOUNT_VALUE("owns_base", m_OwnsBase); SAVE_ACCOUNT_VALUE("base_timer_upgrade", m_BaseTimerUpgradeLevel);
		SAVE_ACCOUNT_VALUE("hammer_strength_upgrade", m_HammerStrengthUpgradeLevel); SAVE_ACCOUNT_VALUE("hammer_crit_chance_upgrade", m_HammerCritChanceUpgradeLevel); SAVE_ACCOUNT_VALUE("hammer_crit_power_upgrade", m_HammerCritPowerUpgradeLevel);
		SAVE_ACCOUNT_VALUE("hammer_strength_until", m_HammerStrengthUntil); SAVE_ACCOUNT_VALUE("hammer_crit_chance_until", m_HammerCritChanceUntil); SAVE_ACCOUNT_VALUE("hammer_crit_power_until", m_HammerCritPowerUntil); SAVE_ACCOUNT_VALUE("hammer_mode", m_HammerMode);
		SAVE_ACCOUNT_VALUE("base_shotgun_purchased", m_BaseShotgunPurchased); SAVE_ACCOUNT_VALUE("base_grenade_purchased", m_BaseGrenadePurchased); SAVE_ACCOUNT_VALUE("base_laser_purchased", m_BaseLaserPurchased);
		SAVE_ACCOUNT_VALUE("base_invisible_until", m_BaseInvisibleUntil);
		SAVE_ACCOUNT_VALUE("base_shotgun_uses", m_BaseShotgunUses); SAVE_ACCOUNT_VALUE("base_grenade_uses", m_BaseGrenadeUses); SAVE_ACCOUNT_VALUE("base_laser_uses", m_BaseLaserUses);
		SAVE_ACCOUNT_VALUE("base_shotgun_until", m_BaseShotgunUntil); SAVE_ACCOUNT_VALUE("base_grenade_until", m_BaseGrenadeUntil); SAVE_ACCOUNT_VALUE("base_laser_until", m_BaseLaserUntil); SAVE_ACCOUNT_VALUE("braintee_transfer_until", m_StealTeeTransferUntil);
		SAVE_ACCOUNT_VALUE("base_shotgun_enabled", m_BaseShotgunEnabled); SAVE_ACCOUNT_VALUE("base_grenade_enabled", m_BaseGrenadeEnabled); SAVE_ACCOUNT_VALUE("base_laser_enabled", m_BaseLaserEnabled);
		SAVE_ACCOUNT_VALUE("weapon_vacuum_until", m_WeaponVacuumUntil); SAVE_ACCOUNT_VALUE("weapon_swapper_until", m_WeaponSwapperUntil); SAVE_ACCOUNT_VALUE("weapon_heli_until", m_WeaponHeliUntil); SAVE_ACCOUNT_VALUE("weapon_gorgone_until", m_WeaponGorgoneUntil); SAVE_ACCOUNT_VALUE("weapon_telekinesis_until", m_WeaponTelekinesisUntil); SAVE_ACCOUNT_VALUE("weapon_burbulator_until", m_WeaponBurbulatorUntil);
		SAVE_ACCOUNT_VALUE("weapon_vacuum_enabled", m_WeaponVacuumEnabled); SAVE_ACCOUNT_VALUE("weapon_swapper_enabled", m_WeaponSwapperEnabled); SAVE_ACCOUNT_VALUE("weapon_heli_enabled", m_WeaponHeliEnabled); SAVE_ACCOUNT_VALUE("weapon_gorgone_enabled", m_WeaponGorgoneEnabled); SAVE_ACCOUNT_VALUE("weapon_telekinesis_enabled", m_WeaponTelekinesisEnabled); SAVE_ACCOUNT_VALUE("weapon_burbulator_enabled", m_WeaponBurbulatorEnabled);
		SAVE_ACCOUNT_VALUE("respawn_mode", m_RespawnMode); SAVE_ACCOUNT_VALUE("tutorial_stage", m_TutorialStage); SAVE_ACCOUNT_VALUE("auto_login", m_AutoLogin); SAVE_ACCOUNT_VALUE("door_tokens", m_DoorTokens); SAVE_ACCOUNT_VALUE("door_token_enabled", m_DoorTokenEnabled);
#undef SAVE_ACCOUNT_VALUE
		sqlite3_finalize(pStmt);
		pStmt = nullptr;
	}
	else if(Success)
		Success = false;

	auto DeleteChildren = [&](const char *pTable) {
		char aSql[128];
		str_format(aSql, sizeof(aSql), "DELETE FROM %s WHERE login=?1", pTable);
		if(!Prepare(aSql)) return false;
		sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
		return Done();
	};
	if(Success) Success = DeleteChildren("saved_braintees");

	if(Success && Prepare("INSERT INTO saved_braintees(login,slot_index,definition_id,purchased,mutation,stored_balance) VALUES(?1,?2,?3,?4,?5,?6)"))
	{
		for(const SStealTeeSavedSlot &Slot : Acc.m_SavedBaseStealTees)
		{
			sqlite3_reset(pStmt); sqlite3_clear_bindings(pStmt);
			sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
			sqlite3_bind_int(pStmt, 2, Slot.m_SlotIndex);
			sqlite3_bind_text(pStmt, 3, Slot.m_aDefinitionId, -1, SQLITE_TRANSIENT);
			sqlite3_bind_int(pStmt, 4, Slot.m_Purchased); sqlite3_bind_int(pStmt, 5, (int)Slot.m_Mutation); sqlite3_bind_int64(pStmt, 6, Slot.m_StoredBalance);
			if(sqlite3_step(pStmt) != SQLITE_DONE) { Success = false; break; }
		}
		sqlite3_finalize(pStmt); pStmt = nullptr;
	}
	else if(Success) Success = false;

	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit account save" : "rollback account save"))
		Success = false;
	if(!Success)
		log_error("braintee_sql", "failed saving account '%s': %s", Acc.m_aLogin, sqlite3_errmsg(m_pDatabase));
	else if(pSavedAcc)
		*pSavedAcc = Acc;
	return Success;
}

bool CStealTeeAccountManager::ReadAccountValue(const char *pLogin, const char *pName, int &Value) const
{
	if(!m_pDatabase || !pLogin || !pName) return false;
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "SELECT value FROM account_values WHERE login=?1 AND name=?2", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pName, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_ROW;
		if(Success) Value = sqlite3_column_int(pStmt, 0);
	}
	if(pStmt) sqlite3_finalize(pStmt);
	return Success;
}

bool CStealTeeAccountManager::ChangeAccountValue(const char *pLogin, const char *pName, int Amount, bool SetValue, bool RequireFunds, bool ClampToZero, int &NewValue)
{
	if(!m_pDatabase || !pLogin || !pName || !StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin atomic account value update")) return false;
	if(!ValidateDatabaseSessionForWrite(pLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback account value update without session");
		log_warn("braintee_sql", "blocked stale account value write for '%s'", pLogin);
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "INSERT OR IGNORE INTO account_values(login,name,value) VALUES(?1,?2,0)", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT); sqlite3_bind_text(pStmt, 2, pName, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;
	const char *pSql = SetValue ? "UPDATE account_values SET value=?1 WHERE login=?2 AND name=?3" : RequireFunds ? "UPDATE account_values SET value=value-?1 WHERE login=?2 AND name=?3 AND value>=?1" : ClampToZero ? "UPDATE account_values SET value=MAX(0,value+?1) WHERE login=?2 AND name=?3" : "UPDATE account_values SET value=value+?1 WHERE login=?2 AND name=?3";
	if(Success) Success = sqlite3_prepare_v2(m_pDatabase, pSql, -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_int(pStmt, 1, Amount); sqlite3_bind_text(pStmt, 2, pLogin, -1, SQLITE_TRANSIENT); sqlite3_bind_text(pStmt, 3, pName, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	if(Success) Success = ReadAccountValue(pLogin, pName, NewValue);
	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit atomic account value update" : "rollback atomic account value update")) Success = false;
	return Success;
}

bool CStealTeeAccountManager::ReadBalanceValue(const char *pLogin, int64_t &Value) const
{
	if(!m_pDatabase || !pLogin)
		return false;
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "SELECT value FROM account_values WHERE login=?1 AND name='balance'", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_ROW;
		if(Success)
			Value = std::max<int64_t>(0, sqlite3_column_int64(pStmt, 0));
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	return Success;
}

bool CStealTeeAccountManager::ChangeBalanceValue(const char *pLogin, int64_t Amount, bool SetValue, bool RequireFunds, int64_t &NewValue)
{
	if(!m_pDatabase || !pLogin || !StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin atomic balance update"))
		return false;
	if(!ValidateDatabaseSessionForWrite(pLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback balance update without session");
		log_warn("braintee_sql", "blocked stale balance write for '%s'", pLogin);
		return false;
	}

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "INSERT OR IGNORE INTO account_values(login,name,value) VALUES(?1,'balance',0)", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;

	int64_t CurrentValue = 0;
	if(Success)
		Success = ReadBalanceValue(pLogin, CurrentValue);
	if(Success)
	{
		if(SetValue)
			NewValue = std::max<int64_t>(0, Amount);
		else if(RequireFunds)
		{
			if(Amount < 0 || CurrentValue < Amount)
				Success = false;
			else
				NewValue = CurrentValue - Amount;
		}
		else
			NewValue = AddBalanceClamped(CurrentValue, Amount);
	}

	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase, "UPDATE account_values SET value=?1 WHERE login=?2 AND name='balance'", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_int64(pStmt, 1, NewValue);
		sqlite3_bind_text(pStmt, 2, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit atomic balance update" : "rollback atomic balance update"))
		Success = false;
	return Success;
}

bool CStealTeeAccountManager::SaveToDisk()
{
	if(!m_pDatabase)
		return false;
	bool Success = true;
	for(auto &Entry : m_Accounts)
	{
		auto Old = m_LastSavedAccounts.find(Entry.first);
		if(Old != m_LastSavedAccounts.end() && AccountPersistedEqual(Entry.second, Old->second))
			continue;
		SStealTeeAccount SavedAcc;
		if(!SaveAccountToDatabase(Entry.second, &SavedAcc))
			Success = false;
		else
		{
			Entry.second = SavedAcc;
			m_LastSavedAccounts[Entry.first] = SavedAcc;
		}
	}
	return Success;
}

bool CStealTeeAccountManager::ClaimDatabaseSession(const char *pLogin, int ClientId, std::string &ErrorOut)
{
	if(!m_pDatabase)
		return false;
	char aToken[128];
	str_format(aToken, sizeof(aToken), "%s:%d", m_aServerSessionId, ClientId);
	const int64_t Now = time_timestamp();
	const int64_t ExpiredBefore = Now - STEALTEE_SESSION_TIMEOUT_SECONDS;
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin session claim"))
		return false;

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"INSERT OR IGNORE INTO account_sessions(login,token,server_id,client_id,heartbeat) VALUES(?1,'','',-1,0)", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	pStmt = nullptr;

	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"UPDATE account_sessions SET token=?1,server_id=?2,client_id=?3,heartbeat=?4 "
			"WHERE login=?5 AND (token='' OR heartbeat<?6 OR token=?1)", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aToken, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, m_aServerSessionId, -1, SQLITE_TRANSIENT);
		sqlite3_bind_int(pStmt, 3, ClientId);
		sqlite3_bind_int64(pStmt, 4, Now);
		sqlite3_bind_text(pStmt, 5, pLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_int64(pStmt, 6, ExpiredBefore);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	pStmt = nullptr;

	// A base only exists inside one live game-server process. Tie its database
	// ownership to that exact account session so a claim left by a crash cannot
	// be restored on another RUS instance or into somebody else's runtime base.
	bool KeepBaseLease = false;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"SELECT 1 FROM base_leases l "
			"JOIN account_values o ON o.login=l.login AND o.name='owns_base' AND o.value<>0 "
			"JOIN account_values b ON b.login=l.login AND b.name='base_id' AND b.value=l.base_id "
			"WHERE l.login=?1 AND l.token=?2",
			-1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, aToken, -1, SQLITE_TRANSIENT);
		const int Result = sqlite3_step(pStmt);
		KeepBaseLease = Result == SQLITE_ROW;
		Success = Result == SQLITE_ROW || Result == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;

	if(Success && !KeepBaseLease)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"INSERT OR REPLACE INTO account_values(login,name,value) "
			"VALUES(?1,'base_id',-1),(?1,'owns_base',0),(?1,'respawn_mode',0)",
			-1, &pStmt, nullptr) == SQLITE_OK;
	if(Success && !KeepBaseLease)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;

	if(Success && !KeepBaseLease)
		Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM base_leases WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success && !KeepBaseLease)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);

	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit session claim" : "rollback session claim"))
		Success = false;
	if(!Success)
	{
		ErrorOut = "This account is already logged in on another server";
		return false;
	}
	m_ClientSessionTokens[ClientId] = aToken;
	if(!KeepBaseLease)
		ClearCachedBaseOwnership(pLogin);
	return true;
}

void CStealTeeAccountManager::ReleaseDatabaseSession(int ClientId, const char *pLogin)
{
	auto TokenIt = m_ClientSessionTokens.find(ClientId);
	if(!m_pDatabase || TokenIt == m_ClientSessionTokens.end() || !pLogin)
		return;
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase, "DELETE FROM account_sessions WHERE login=?1 AND token=?2", -1, &pStmt, nullptr) == SQLITE_OK)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, TokenIt->second.c_str(), -1, SQLITE_TRANSIENT);
		sqlite3_step(pStmt);
	}
	if(pStmt) sqlite3_finalize(pStmt);
	m_ClientSessionTokens.erase(TokenIt);
}

void CStealTeeAccountManager::HeartbeatDatabaseSessions(IServer *pServer)
{
	const int64_t Now = time_timestamp();
	if(!m_pDatabase || Now - m_LastSessionHeartbeat < STEALTEE_SESSION_HEARTBEAT_SECONDS)
		return;
	m_LastSessionHeartbeat = Now;
	std::vector<int> vLostClients;
	for(const auto &Entry : m_ClientLogins)
	{
		const int ClientId = Entry.first;
		auto TokenIt = m_ClientSessionTokens.find(ClientId);
		if(TokenIt == m_ClientSessionTokens.end())
			continue;
		sqlite3_stmt *pStmt = nullptr;
		bool Updated = sqlite3_prepare_v2(m_pDatabase, "UPDATE account_sessions SET heartbeat=?1 WHERE login=?2 AND token=?3", -1, &pStmt, nullptr) == SQLITE_OK;
		if(Updated)
		{
			sqlite3_bind_int64(pStmt, 1, Now);
			sqlite3_bind_text(pStmt, 2, Entry.second.c_str(), -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 3, TokenIt->second.c_str(), -1, SQLITE_TRANSIENT);
			Updated = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
		}
		if(pStmt) sqlite3_finalize(pStmt);
		if(!Updated)
			vLostClients.push_back(ClientId);
	}
	for(int ClientId : vLostClients)
	{
		if(pServer && pServer->ClientIngame(ClientId))
			pServer->Kick(ClientId, "Account session was opened on another server");
	}
}

static bool ApplySynchronizedAccountValue(SStealTeeAccount &Acc, const char *pName, int64_t Value)
{
	if(str_comp(pName, "balance") == 0) Acc.m_Balance = std::max<int64_t>(0, Value);
	else if(str_comp(pName, "rubles") == 0) Acc.m_Rubles = (int)Value;
	else if(str_comp(pName, "hammer_strength_upgrade") == 0) Acc.m_HammerStrengthUpgradeLevel = (int)Value;
	else if(str_comp(pName, "hammer_crit_chance_upgrade") == 0) Acc.m_HammerCritChanceUpgradeLevel = (int)Value;
	else if(str_comp(pName, "hammer_crit_power_upgrade") == 0) Acc.m_HammerCritPowerUpgradeLevel = (int)Value;
	else if(str_comp(pName, "hammer_strength_until") == 0) Acc.m_HammerStrengthUntil = Value;
	else if(str_comp(pName, "hammer_crit_chance_until") == 0) Acc.m_HammerCritChanceUntil = Value;
	else if(str_comp(pName, "hammer_crit_power_until") == 0) Acc.m_HammerCritPowerUntil = Value;
	else if(str_comp(pName, "hammer_mode") == 0) Acc.m_HammerMode = (int)Value;
	else if(str_comp(pName, "base_shotgun_purchased") == 0) Acc.m_BaseShotgunPurchased = Value != 0;
	else if(str_comp(pName, "base_grenade_purchased") == 0) Acc.m_BaseGrenadePurchased = Value != 0;
	else if(str_comp(pName, "base_laser_purchased") == 0) Acc.m_BaseLaserPurchased = Value != 0;
	else if(str_comp(pName, "base_shotgun_uses") == 0) Acc.m_BaseShotgunUses = (int)Value;
	else if(str_comp(pName, "base_grenade_uses") == 0) Acc.m_BaseGrenadeUses = (int)Value;
	else if(str_comp(pName, "base_laser_uses") == 0) Acc.m_BaseLaserUses = (int)Value;
	else if(str_comp(pName, "base_shotgun_until") == 0) Acc.m_BaseShotgunUntil = Value;
	else if(str_comp(pName, "base_grenade_until") == 0) Acc.m_BaseGrenadeUntil = Value;
	else if(str_comp(pName, "base_laser_until") == 0) Acc.m_BaseLaserUntil = Value;
	else if(str_comp(pName, "base_shotgun_enabled") == 0) Acc.m_BaseShotgunEnabled = Value != 0;
	else if(str_comp(pName, "base_grenade_enabled") == 0) Acc.m_BaseGrenadeEnabled = Value != 0;
	else if(str_comp(pName, "base_laser_enabled") == 0) Acc.m_BaseLaserEnabled = Value != 0;
	else if(str_comp(pName, "weapon_vacuum_until") == 0) Acc.m_WeaponVacuumUntil = Value;
	else if(str_comp(pName, "weapon_swapper_until") == 0) Acc.m_WeaponSwapperUntil = Value;
	else if(str_comp(pName, "weapon_heli_until") == 0) Acc.m_WeaponHeliUntil = Value;
	else if(str_comp(pName, "weapon_gorgone_until") == 0) Acc.m_WeaponGorgoneUntil = Value;
	else if(str_comp(pName, "weapon_telekinesis_until") == 0) Acc.m_WeaponTelekinesisUntil = Value;
	else if(str_comp(pName, "weapon_burbulator_until") == 0) Acc.m_WeaponBurbulatorUntil = Value;
	else if(str_comp(pName, "weapon_vacuum_enabled") == 0) Acc.m_WeaponVacuumEnabled = Value != 0;
	else if(str_comp(pName, "weapon_swapper_enabled") == 0) Acc.m_WeaponSwapperEnabled = Value != 0;
	else if(str_comp(pName, "weapon_heli_enabled") == 0) Acc.m_WeaponHeliEnabled = Value != 0;
	else if(str_comp(pName, "weapon_gorgone_enabled") == 0) Acc.m_WeaponGorgoneEnabled = Value != 0;
	else if(str_comp(pName, "weapon_telekinesis_enabled") == 0) Acc.m_WeaponTelekinesisEnabled = Value != 0;
	else if(str_comp(pName, "weapon_burbulator_enabled") == 0) Acc.m_WeaponBurbulatorEnabled = Value != 0;
	else if(str_comp(pName, "base_id") == 0) Acc.m_BaseId = (int)Value;
	else if(str_comp(pName, "owns_base") == 0) Acc.m_OwnsBase = Value != 0;
	else if(str_comp(pName, "respawn_mode") == 0) Acc.m_RespawnMode = (int)Value;
	else return false;
	return true;
}

void CStealTeeAccountManager::RefreshActiveAccountValues()
{
	const int64_t Now = time_timestamp();
	if(!m_pDatabase || Now - m_LastAccountRefresh < STEALTEE_ACCOUNT_REFRESH_SECONDS)
		return;
	m_LastAccountRefresh = Now;

	sqlite3_stmt *pValuesStmt = nullptr;
	sqlite3_stmt *pLeaderStmt = nullptr;
	sqlite3_stmt *pMembersStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase, "SELECT name,value FROM account_values WHERE login=?1", -1, &pValuesStmt, nullptr) != SQLITE_OK ||
		sqlite3_prepare_v2(m_pDatabase, "SELECT team_leader_login FROM accounts WHERE login=?1 COLLATE NOCASE", -1, &pLeaderStmt, nullptr) != SQLITE_OK ||
		sqlite3_prepare_v2(m_pDatabase, "SELECT member_login FROM team_members WHERE owner_login=?1 COLLATE NOCASE ORDER BY member_login", -1, &pMembersStmt, nullptr) != SQLITE_OK)
	{
		if(pValuesStmt)
			sqlite3_finalize(pValuesStmt);
		if(pLeaderStmt)
			sqlite3_finalize(pLeaderStmt);
		if(pMembersStmt)
			sqlite3_finalize(pMembersStmt);
		return;
	}
	for(const auto &Entry : m_ClientLogins)
	{
		auto AccountIt = m_Accounts.find(Entry.second);
		if(AccountIt == m_Accounts.end())
			continue;
		auto BaselineIt = m_LastSavedAccounts.find(Entry.second);
		if(BaselineIt == m_LastSavedAccounts.end())
			BaselineIt = m_LastSavedAccounts.emplace(Entry.second, AccountIt->second).first;

		SStealTeeAccount RefreshedAccount = AccountIt->second;
		SStealTeeAccount RefreshedBaseline = BaselineIt->second;
		sqlite3_bind_text(pValuesStmt, 1, Entry.second.c_str(), -1, SQLITE_TRANSIENT);
		int StepResult = SQLITE_ROW;
		while((StepResult = sqlite3_step(pValuesStmt)) == SQLITE_ROW)
		{
			const char *pName = (const char *)sqlite3_column_text(pValuesStmt, 0);
			const int64_t Value = sqlite3_column_int64(pValuesStmt, 1);
			if(ApplySynchronizedAccountValue(RefreshedAccount, pName, Value))
				ApplySynchronizedAccountValue(RefreshedBaseline, pName, Value);
		}
		sqlite3_reset(pValuesStmt);
		sqlite3_clear_bindings(pValuesStmt);
		if(StepResult != SQLITE_DONE)
			continue;

		sqlite3_bind_text(pLeaderStmt, 1, Entry.second.c_str(), -1, SQLITE_TRANSIENT);
		if(sqlite3_step(pLeaderStmt) != SQLITE_ROW)
		{
			sqlite3_reset(pLeaderStmt);
			sqlite3_clear_bindings(pLeaderStmt);
			continue;
		}
		const char *pLeader = (const char *)sqlite3_column_text(pLeaderStmt, 0);
		str_copy(RefreshedAccount.m_aTeamLeaderLogin, pLeader ? pLeader : "");
		str_copy(RefreshedBaseline.m_aTeamLeaderLogin, pLeader ? pLeader : "");
		sqlite3_reset(pLeaderStmt);
		sqlite3_clear_bindings(pLeaderStmt);

		std::vector<std::string> Members;
		sqlite3_bind_text(pMembersStmt, 1, Entry.second.c_str(), -1, SQLITE_TRANSIENT);
		while((StepResult = sqlite3_step(pMembersStmt)) == SQLITE_ROW)
			Members.emplace_back((const char *)sqlite3_column_text(pMembersStmt, 0));
		sqlite3_reset(pMembersStmt);
		sqlite3_clear_bindings(pMembersStmt);
		if(StepResult != SQLITE_DONE)
			continue;

		RefreshedAccount.m_Members = Members;
		RefreshedBaseline.m_Members = Members;
		AccountIt->second = RefreshedAccount;
		BaselineIt->second = RefreshedBaseline;
	}
	sqlite3_finalize(pValuesStmt);
	sqlite3_finalize(pLeaderStmt);
	sqlite3_finalize(pMembersStmt);
}

bool CStealTeeAccountManager::CreateRotatingDatabaseBackup()
{
	if(!m_pDatabase || !m_pStorage)
		return false;
	char aTemp[IO_MAX_PATH_LENGTH];
	char aLatest[IO_MAX_PATH_LENGTH];
	char aBackup30[IO_MAX_PATH_LENGTH];
	char aBackup60[IO_MAX_PATH_LENGTH];
	char aBackup90[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "braintee_accounts.backup_tmp.sqlite3", aTemp, sizeof(aTemp));
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "braintee_accounts.backup_latest.sqlite3", aLatest, sizeof(aLatest));
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "braintee_accounts.backup_30m.sqlite3", aBackup30, sizeof(aBackup30));
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "braintee_accounts.backup_60m.sqlite3", aBackup60, sizeof(aBackup60));
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "braintee_accounts.backup_90m.sqlite3", aBackup90, sizeof(aBackup90));
	if(fs_is_file(aTemp))
		(void)fs_remove(aTemp);

	sqlite3 *pBackupDb = nullptr;
	if(sqlite3_open_v2(aTemp, &pBackupDb, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK)
	{
		if(pBackupDb) sqlite3_close(pBackupDb);
		return false;
	}
	sqlite3_backup *pBackup = sqlite3_backup_init(pBackupDb, "main", m_pDatabase, "main");
	bool Success = pBackup != nullptr;
	if(Success)
	{
		const int Result = sqlite3_backup_step(pBackup, -1);
		Success = Result == SQLITE_DONE;
		sqlite3_backup_finish(pBackup);
	}
	if(sqlite3_close(pBackupDb) != SQLITE_OK)
		Success = false;
	if(!Success)
	{
		(void)fs_remove(aTemp);
		log_error("braintee_sql", "failed to create rotating database backup");
		return false;
	}

	if(fs_is_file(aBackup60) && fs_rename(aBackup60, aBackup90) != 0)
		return false;
	if(fs_is_file(aBackup30) && fs_rename(aBackup30, aBackup60) != 0)
		return false;
	if(fs_is_file(aLatest) && fs_rename(aLatest, aBackup30) != 0)
		return false;
	if(fs_rename(aTemp, aLatest) != 0)
		return false;
	log_info("braintee_sql", "created rotating database snapshot");
	return true;
}

void CStealTeeAccountManager::ProcessDatabaseBackups()
{
	if(g_Config.m_SvStealTeeServerId != 1)
		return;
	const int64_t Now = time_timestamp();
	if(m_LastDatabaseBackup == 0)
	{
		char aLatest[IO_MAX_PATH_LENGTH];
		m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "braintee_accounts.backup_latest.sqlite3", aLatest, sizeof(aLatest));
		if(!fs_is_file(aLatest))
		{
			CreateRotatingDatabaseBackup();
			m_LastDatabaseBackup = Now;
		}
		else
		{
			time_t Created = 0;
			time_t Modified = 0;
			m_LastDatabaseBackup = fs_file_time(aLatest, &Created, &Modified) == 0 ? std::min<int64_t>(Now, Modified) : Now;
		}
	}
	if(Now - m_LastDatabaseBackup < STEALTEE_DATABASE_BACKUP_INTERVAL_SECONDS)
		return;
	if(CreateRotatingDatabaseBackup())
		m_LastDatabaseBackup = Now;
}

void CStealTeeAccountManager::UpgradePasswordHash(const char *pLogin, const char *pPassword)
{
	SStealTeeAccount *pAccount = GetByLogin(pLogin);
	if(!m_pDatabase || !pAccount || str_startswith(pAccount->m_aPasswordHash, STEALTEE_PBKDF2_PREFIX))
		return;

	char aOldHash[sizeof(pAccount->m_aPasswordHash)];
	char aNewHash[sizeof(pAccount->m_aPasswordHash)];
	str_copy(aOldHash, pAccount->m_aPasswordHash);
	if(!HashPassword(pPassword, aNewHash, sizeof(aNewHash)))
		return;

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"UPDATE accounts SET password_hash=?1 WHERE login=?2 AND password_hash=?3", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aNewHash, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pAccount->m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 3, aOldHash, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(!Success)
	{
		log_warn("braintee_security", "could not upgrade password hash for account '%s'", pAccount->m_aLogin);
		return;
	}

	str_copy(pAccount->m_aPasswordHash, aNewHash);
	auto BaselineIt = m_LastSavedAccounts.find(pAccount->m_aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
		str_copy(BaselineIt->second.m_aPasswordHash, aNewHash);
	log_info("braintee_security", "upgraded password hash for account '%s'", pAccount->m_aLogin);
}

bool CStealTeeAccountManager::Register(const char *pLogin, const char *pPassword, std::string &ErrorOut)
{
	if(!IsValidAccountLogin(pLogin, true))
	{
		ErrorOut = "Login must be 3-63 characters and contain only letters, numbers, spaces, '.', '_' or '-'";
		return false;
	}
	if(!pPassword || str_length(pPassword) < 4 || str_length(pPassword) > 100)
	{
		ErrorOut = "Password must contain 4-100 characters";
		return false;
	}
	const int64_t Now = time_get();
	if(m_LastPublicPasswordKdf && Now - m_LastPublicPasswordKdf < time_freq() / 10)
	{
		ErrorOut = "Account service is busy. Please try again";
		return false;
	}
	m_LastPublicPasswordKdf = Now;
	LoadAccountFromDatabase(pLogin);
	if(m_Accounts.find(pLogin) != m_Accounts.end())
	{
		ErrorOut = "Login already exists";
		return false;
	}

	SStealTeeAccount Acc;
	str_copy(Acc.m_aLogin, pLogin);
	if(!HashPassword(pPassword, Acc.m_aPasswordHash, sizeof(Acc.m_aPasswordHash)))
	{
		ErrorOut = "Could not securely hash password";
		return false;
	}
	Acc.m_Balance = STEALTEE_START_BALANCE;
	Acc.m_BaseId = -1;
	Acc.m_RespawnMode = 0;
	Acc.m_SessionClientId = -1;
	if(!m_pDatabase || !StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin account registration"))
	{
		ErrorOut = "Database is unavailable";
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	bool Inserted = sqlite3_prepare_v2(m_pDatabase, "INSERT INTO accounts(login,password_hash) VALUES(?1,?2)", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Inserted)
	{
		sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, Acc.m_aPasswordHash, -1, SQLITE_TRANSIENT);
		Inserted = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Inserted)
		Inserted = sqlite3_prepare_v2(m_pDatabase,
			"INSERT INTO account_values(login,name,value) VALUES(?1,'balance',?2)", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Inserted)
	{
		sqlite3_bind_text(pStmt, 1, Acc.m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_int64(pStmt, 2, Acc.m_Balance);
		Inserted = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(!StealTeeSqlExec(m_pDatabase, Inserted ? "COMMIT" : "ROLLBACK", "finish account registration"))
		Inserted = false;
	if(!Inserted)
	{
		ErrorOut = "Login already exists";
		return false;
	}
	m_Accounts[pLogin] = Acc;
	if(!SaveToDisk())
		log_warn("braintee_sql", "account '%s' was registered with defaults; full initialization will be retried", pLogin);
	return true;
}

bool CStealTeeAccountManager::Login(int ClientId, const char *pLogin, const char *pPassword, std::string &ErrorOut)
{
	if(IsLoggedIn(ClientId))
	{
		ErrorOut = "You are already logged in. Use /logout first";
		return false;
	}
	const int64_t Now = time_get();
	auto LastAttempt = m_ClientLoginAttemptTimes.find(ClientId);
	if(LastAttempt != m_ClientLoginAttemptTimes.end() && Now - LastAttempt->second < time_freq())
	{
		ErrorOut = "Please wait before trying to log in again";
		return false;
	}
	m_ClientLoginAttemptTimes[ClientId] = Now;
	if(!IsValidAccountLogin(pLogin, false) || !pPassword || str_length(pPassword) < 4 || str_length(pPassword) > 100)
	{
		ErrorOut = "Invalid login or password";
		return false;
	}
	if(m_LastPublicPasswordKdf && Now - m_LastPublicPasswordKdf < time_freq() / 10)
	{
		ErrorOut = "Account service is busy. Please try again";
		return false;
	}
	m_LastPublicPasswordKdf = Now;
	if(!m_pDatabase || !LoadAccountFromDatabase(pLogin))
	{
		ErrorOut = "Account not found or database is unavailable";
		return false;
	}
	auto It = std::find_if(m_Accounts.begin(), m_Accounts.end(), [&](const auto &Entry) {
		return str_comp_nocase(Entry.first.c_str(), pLogin) == 0;
	});
	if(It == m_Accounts.end())
	{
		ErrorOut = "Account not found";
		return false;
	}

	if(!VerifyPassword(pPassword, It->second.m_aPasswordHash))
	{
		ErrorOut = "Wrong password";
		return false;
	}
	const bool NeedsPasswordHashUpgrade = !str_startswith(It->second.m_aPasswordHash, STEALTEE_PBKDF2_PREFIX);

	if(It->second.m_SessionClientId >= 0 && It->second.m_SessionClientId != ClientId && IsActiveSession(*this, It->second))
	{
		ErrorOut = "This account is already logged in on the server";
		return false;
	}

	if(It->second.m_SessionClientId >= 0 && It->second.m_SessionClientId != ClientId)
		It->second.m_SessionClientId = -1;
	if(!ClaimDatabaseSession(It->second.m_aLogin, ClientId, ErrorOut))
		return false;
	if(NeedsPasswordHashUpgrade)
		UpgradePasswordHash(It->second.m_aLogin, pPassword);

	It->second.m_SessionClientId = ClientId;
	m_ClientLogins[ClientId] = It->second.m_aLogin;
	return true;
}

bool CStealTeeAccountManager::SetPin(int ClientId, const char *pPin, std::string &ErrorOut)
{
	SStealTeeAccount *pAcc = GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!IsValidAccountPin(pPin))
	{
		ErrorOut = "PIN должен состоять ровно из 4 цифр";
		return false;
	}
	if(!m_pDatabase)
	{
		ErrorOut = "База аккаунтов временно недоступна";
		return false;
	}

	char aLogin[sizeof(pAcc->m_aLogin)];
	char aPinHash[128];
	str_copy(aLogin, pAcc->m_aLogin);
	if(!HashPin(pPin, aPinHash, sizeof(aPinHash)))
	{
		ErrorOut = "Не удалось безопасно сохранить PIN";
		return false;
	}
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin pin setup"))
	{
		ErrorOut = "Не удалось установить PIN";
		return false;
	}
	if(!ValidateDatabaseSessionForWrite(aLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback pin setup without session");
		ErrorOut = "Сессия аккаунта устарела. Войдите заново";
		return false;
	}

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"INSERT OR IGNORE INTO account_pins(login,pin_hash) VALUES(?1,?2)", -1, &pStmt, nullptr) == SQLITE_OK;
	bool AlreadySet = false;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, aPinHash, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
		AlreadySet = Success && sqlite3_changes(m_pDatabase) == 0;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);

	if(AlreadySet)
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback duplicate pin setup");
		ErrorOut = "PIN уже установлен. Изменить его может только администратор";
		return false;
	}
	if(Success)
		Success = StealTeeSqlExec(m_pDatabase, "COMMIT", "commit pin setup");
	else
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback failed pin setup");
	if(!Success)
	{
		ErrorOut = "Не удалось установить PIN";
		return false;
	}

	log_info("braintee_security", "account '%s' configured a PIN", aLogin);
	return true;
}

bool CStealTeeAccountManager::ChangePassword(int ClientId, const char *pOldPassword, const char *pNewPassword, const char *pPin, std::string &ErrorOut)
{
	SStealTeeAccount *pAcc = GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!pOldPassword || !pOldPassword[0] || str_length(pOldPassword) > 100)
	{
		ErrorOut = "Введите текущий пароль";
		return false;
	}
	if(!pNewPassword || str_length(pNewPassword) < 4)
	{
		ErrorOut = "Новый пароль должен содержать минимум 4 символа";
		return false;
	}
	if(str_length(pNewPassword) > 100)
	{
		ErrorOut = "Новый пароль слишком длинный";
		return false;
	}
	if(!IsValidAccountPin(pPin))
	{
		ErrorOut = "Введите PIN из 4 цифр";
		return false;
	}
	if(!m_pDatabase)
	{
		ErrorOut = "База аккаунтов временно недоступна";
		return false;
	}

	char aLogin[sizeof(pAcc->m_aLogin)];
	char aNewHash[sizeof(pAcc->m_aPasswordHash)];
	str_copy(aLogin, pAcc->m_aLogin);
	if(str_comp(pOldPassword, pNewPassword) == 0)
	{
		ErrorOut = "Новый пароль должен отличаться от текущего";
		return false;
	}
	if(!HashPassword(pNewPassword, aNewHash, sizeof(aNewHash)))
	{
		ErrorOut = "Не удалось безопасно сохранить новый пароль";
		return false;
	}

	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin password change"))
	{
		ErrorOut = "Не удалось изменить пароль";
		return false;
	}
	if(!ValidateDatabaseSessionForWrite(aLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback password change without session");
		ErrorOut = "Сессия аккаунта устарела. Войдите заново";
		return false;
	}

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"SELECT a.password_hash,COALESCE(p.pin_hash,'') FROM accounts a "
		"LEFT JOIN account_pins p ON p.login=a.login WHERE a.login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	bool WrongPassword = false;
	bool MissingPin = false;
	bool WrongPin = false;
	char aStoredHash[sizeof(pAcc->m_aPasswordHash)] = "";
	char aStoredPinHash[128] = "";
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_ROW;
		if(Success)
		{
			const char *pStoredHash = (const char *)sqlite3_column_text(pStmt, 0);
			const char *pStoredPinHash = (const char *)sqlite3_column_text(pStmt, 1);
			if(pStoredHash)
				str_copy(aStoredHash, pStoredHash);
			if(pStoredPinHash)
				str_copy(aStoredPinHash, pStoredPinHash);
			WrongPassword = !VerifyPassword(pOldPassword, aStoredHash);
			MissingPin = !pStoredPinHash || !pStoredPinHash[0];
			WrongPin = !MissingPin && !VerifyPin(pPin, aStoredPinHash);
		}
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;

	if(Success && !WrongPassword && !MissingPin && !WrongPin)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"UPDATE accounts SET password_hash=?1 WHERE login=?2 AND password_hash=?3", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success && !WrongPassword && !MissingPin && !WrongPin)
	{
		sqlite3_bind_text(pStmt, 1, aNewHash, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 3, aStoredHash, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;

	if(Success && !WrongPassword && !MissingPin && !WrongPin && !str_startswith(aStoredPinHash, STEALTEE_PBKDF2_PREFIX))
	{
		char aNewPinHash[128];
		Success = HashPin(pPin, aNewPinHash, sizeof(aNewPinHash)) && sqlite3_prepare_v2(m_pDatabase,
			"UPDATE account_pins SET pin_hash=?1 WHERE login=?2 AND pin_hash=?3", -1, &pStmt, nullptr) == SQLITE_OK;
		if(Success)
		{
			sqlite3_bind_text(pStmt, 1, aNewPinHash, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 2, aLogin, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 3, aStoredPinHash, -1, SQLITE_TRANSIENT);
			Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
		}
		if(pStmt)
			sqlite3_finalize(pStmt);
		pStmt = nullptr;
	}

	if(MissingPin)
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback password change without pin");
		ErrorOut = "Сначала установите PIN командой /pin <4 цифры>";
		return false;
	}
	if(WrongPin)
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback password change with wrong pin");
		ErrorOut = "Неверный PIN";
		return false;
	}
	if(WrongPassword)
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback password change with wrong password");
		ErrorOut = "Текущий пароль указан неверно";
		return false;
	}
	if(Success)
		Success = StealTeeSqlExec(m_pDatabase, "COMMIT", "commit password change");
	else
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback failed password change");
	if(!Success)
	{
		ErrorOut = "Не удалось изменить пароль";
		return false;
	}

	pAcc = GetByLogin(aLogin);
	if(pAcc)
		str_copy(pAcc->m_aPasswordHash, aNewHash);
	auto BaselineIt = m_LastSavedAccounts.find(aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
		str_copy(BaselineIt->second.m_aPasswordHash, aNewHash);
	log_info("braintee_security", "account '%s' changed its password with PIN confirmation", aLogin);
	return true;
}

bool CStealTeeAccountManager::ForceChangePassword(const char *pLogin, const char *pNewPassword, std::string &ErrorOut)
{
	if(!IsValidAccountLogin(pLogin, false))
	{
		ErrorOut = "Введите логин аккаунта";
		return false;
	}
	if(!pNewPassword || str_length(pNewPassword) < 4 || str_length(pNewPassword) > 100)
	{
		ErrorOut = "Пароль должен содержать от 4 до 100 символов";
		return false;
	}
	if(!m_pDatabase || !LoadAccountFromDatabase(pLogin))
	{
		ErrorOut = "Аккаунт не найден или база недоступна";
		return false;
	}

	auto AccountIt = std::find_if(m_Accounts.begin(), m_Accounts.end(), [&](const auto &Entry) {
		return str_comp_nocase(Entry.first.c_str(), pLogin) == 0;
	});
	if(AccountIt == m_Accounts.end())
	{
		ErrorOut = "Аккаунт не найден";
		return false;
	}
	char aLogin[sizeof(AccountIt->second.m_aLogin)];
	char aPasswordHash[sizeof(AccountIt->second.m_aPasswordHash)];
	str_copy(aLogin, AccountIt->second.m_aLogin);
	if(!HashPassword(pNewPassword, aPasswordHash, sizeof(aPasswordHash)))
	{
		ErrorOut = "Не удалось безопасно сохранить пароль";
		return false;
	}

	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin forced password change"))
	{
		ErrorOut = "Не удалось изменить пароль";
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"UPDATE accounts SET password_hash=?1,auth_ip='',timeout_code='' WHERE login=?2", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aPasswordHash, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, aLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM account_sessions WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(Success)
		Success = StealTeeSqlExec(m_pDatabase, "COMMIT", "commit forced password change");
	else
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback forced password change");
	if(!Success)
	{
		ErrorOut = "Не удалось изменить пароль";
		return false;
	}

	SStealTeeAccount &Acc = AccountIt->second;
	str_copy(Acc.m_aPasswordHash, aPasswordHash);
	Acc.m_aAuthIp[0] = '\0';
	Acc.m_aTimeoutCode[0] = '\0';
	auto BaselineIt = m_LastSavedAccounts.find(AccountIt->first);
	if(BaselineIt != m_LastSavedAccounts.end())
	{
		str_copy(BaselineIt->second.m_aPasswordHash, aPasswordHash);
		BaselineIt->second.m_aAuthIp[0] = '\0';
		BaselineIt->second.m_aTimeoutCode[0] = '\0';
	}
	log_warn("braintee_security", "administrator forcibly changed password for account '%s' and invalidated sessions", aLogin);
	return true;
}

bool CStealTeeAccountManager::ForceChangePin(const char *pLogin, const char *pNewPin, std::string &ErrorOut)
{
	if(!IsValidAccountLogin(pLogin, false))
	{
		ErrorOut = "Введите логин аккаунта";
		return false;
	}
	if(!IsValidAccountPin(pNewPin))
	{
		ErrorOut = "PIN должен состоять ровно из 4 цифр";
		return false;
	}
	if(!m_pDatabase || !LoadAccountFromDatabase(pLogin))
	{
		ErrorOut = "Аккаунт не найден или база недоступна";
		return false;
	}
	auto AccountIt = std::find_if(m_Accounts.begin(), m_Accounts.end(), [&](const auto &Entry) {
		return str_comp_nocase(Entry.first.c_str(), pLogin) == 0;
	});
	if(AccountIt == m_Accounts.end())
	{
		ErrorOut = "Аккаунт не найден";
		return false;
	}

	char aPinHash[128];
	if(!HashPin(pNewPin, aPinHash, sizeof(aPinHash)))
	{
		ErrorOut = "Не удалось безопасно сохранить PIN";
		return false;
	}
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin forced pin change"))
	{
		ErrorOut = "Не удалось изменить PIN";
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"INSERT INTO account_pins(login,pin_hash) VALUES(?1,?2) "
		"ON CONFLICT(login) DO UPDATE SET pin_hash=excluded.pin_hash", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, AccountIt->second.m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, aPinHash, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(Success)
		Success = StealTeeSqlExec(m_pDatabase, "COMMIT", "commit forced pin change");
	else
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback forced pin change");
	if(!Success)
	{
		ErrorOut = "Не удалось изменить PIN";
		return false;
	}
	log_warn("braintee_security", "administrator changed PIN for account '%s'", AccountIt->second.m_aLogin);
	return true;
}

bool CStealTeeAccountManager::TryAutoLogin(int ClientId, const NETADDR *pAddr, const char *pTimeoutCode)
{
	if(IsLoggedIn(ClientId) || !m_pDatabase || !pAddr || !pTimeoutCode || !pTimeoutCode[0])
		return false;
	char aCurrentIp[48];
	FormatClientIp(pAddr, aCurrentIp, sizeof(aCurrentIp));

	sqlite3_stmt *pStmt = nullptr;
	std::vector<std::string> vMatches;
	if(sqlite3_prepare_v2(m_pDatabase,
		"SELECT a.login FROM accounts a "
		"JOIN account_values v ON v.login=a.login AND v.name='auto_login' AND v.value<>0 "
		"WHERE a.auth_ip=?1 AND a.timeout_code=?2 ORDER BY a.login LIMIT 2",
		-1, &pStmt, nullptr) != SQLITE_OK)
		return false;
	sqlite3_bind_text(pStmt, 1, aCurrentIp, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(pStmt, 2, pTimeoutCode, -1, SQLITE_TRANSIENT);
	int StepResult = SQLITE_ROW;
	while((StepResult = sqlite3_step(pStmt)) == SQLITE_ROW)
		vMatches.emplace_back((const char *)sqlite3_column_text(pStmt, 0));
	sqlite3_finalize(pStmt);
	if(StepResult != SQLITE_DONE)
		return false;
	if(vMatches.size() != 1)
	{
		if(vMatches.size() > 1)
			log_warn("braintee_sql", "ambiguous autologin credentials rejected");
		return false;
	}
	const std::string Login = vMatches.front();
	if(!LoadAccountFromDatabase(Login.c_str()))
		return false;

	auto It = m_Accounts.find(Login);
	if(It == m_Accounts.end() || !It->second.m_AutoLogin)
		return false;
	SStealTeeAccount &Acc = It->second;
	if(Acc.m_SessionClientId >= 0 && Acc.m_SessionClientId != ClientId && IsActiveSession(*this, Acc))
		return false;

	if(Acc.m_SessionClientId >= 0 && Acc.m_SessionClientId != ClientId)
		Acc.m_SessionClientId = -1;
	std::string Error;
	if(!ClaimDatabaseSession(Acc.m_aLogin, ClientId, Error))
		return false;

	Acc.m_SessionClientId = ClientId;
	m_ClientLogins[ClientId] = Acc.m_aLogin;
	return true;
}

bool CStealTeeAccountManager::UpdateSessionCredentials(int ClientId, const NETADDR *pAddr, const char *pTimeoutCode)
{
	SStealTeeAccount *pAcc = GetByClient(ClientId);
	if(!pAcc || !m_pDatabase || !pAddr || !pTimeoutCode || !pTimeoutCode[0])
		return false;

	char aCurrentIp[sizeof(pAcc->m_aAuthIp)];
	FormatClientIp(pAddr, aCurrentIp, sizeof(aCurrentIp));
	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin autologin credential update"))
		return false;
	if(!ValidateDatabaseSessionForWrite(aLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback autologin credential update without session");
		return false;
	}

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase,
		"UPDATE accounts SET auth_ip='',timeout_code='' WHERE login<>?1 AND auth_ip=?2 AND timeout_code=?3",
		-1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, aCurrentIp, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 3, pTimeoutCode, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"UPDATE accounts SET auth_ip=?1,timeout_code=?2 WHERE login=?3", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, aCurrentIp, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pTimeoutCode, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 3, aLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) == 1;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(Success)
		Success = StealTeeSqlExec(m_pDatabase, "COMMIT", "commit autologin credential update");
	else
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback autologin credential update");
	if(!Success)
		return false;

	for(auto &Entry : m_Accounts)
	{
		SStealTeeAccount &Acc = Entry.second;
		if(str_comp_nocase(Acc.m_aLogin, aLogin) != 0 && str_comp(Acc.m_aAuthIp, aCurrentIp) == 0 && str_comp(Acc.m_aTimeoutCode, pTimeoutCode) == 0)
		{
			Acc.m_aAuthIp[0] = '\0';
			Acc.m_aTimeoutCode[0] = '\0';
			auto BaselineIt = m_LastSavedAccounts.find(Entry.first);
			if(BaselineIt != m_LastSavedAccounts.end())
			{
				BaselineIt->second.m_aAuthIp[0] = '\0';
				BaselineIt->second.m_aTimeoutCode[0] = '\0';
			}
		}
	}
	pAcc = GetByLogin(aLogin);
	if(!pAcc)
		return false;
	str_copy(pAcc->m_aAuthIp, aCurrentIp);
	str_copy(pAcc->m_aTimeoutCode, pTimeoutCode);
	auto BaselineIt = m_LastSavedAccounts.find(aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
	{
		str_copy(BaselineIt->second.m_aAuthIp, aCurrentIp);
		str_copy(BaselineIt->second.m_aTimeoutCode, pTimeoutCode);
	}
	return true;
}

void CStealTeeAccountManager::ProcessDuplicateSessions(IServer *pServer)
{
	if(!pServer)
		return;
	HeartbeatDatabaseSessions(pServer);
	RefreshActiveAccountValues();
	ProcessDatabaseBackups();

	std::unordered_map<std::string, int> ActiveLogins;
	for(const auto &Entry : m_ClientLogins)
	{
		const int ClientId = Entry.first;
		const std::string &Login = Entry.second;
		if(!pServer->ClientIngame(ClientId))
			continue;

		auto It = ActiveLogins.find(Login);
		if(It == ActiveLogins.end())
		{
			ActiveLogins[Login] = ClientId;
			continue;
		}

		const int KickId = std::max(It->second, ClientId);
		pServer->Kick(KickId, "Nice Try :D");
		if(It->second == KickId)
			ActiveLogins[Login] = std::min(It->second, ClientId);
	}
}

void CStealTeeAccountManager::Logout(int ClientId)
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return;

	auto AccIt = m_Accounts.find(It->second);
	if(AccIt != m_Accounts.end())
		AccIt->second.m_SessionClientId = -1;
	ReleaseDatabaseSession(ClientId, It->second.c_str());

	m_ClientLogins.erase(It);
}

void CStealTeeAccountManager::OnDisconnect(int ClientId)
{
	Logout(ClientId);
	ClearInvitesForClient(ClientId);
	m_ClientLoginAttemptTimes.erase(ClientId);
}

const SStealTeeAccount *CStealTeeAccountManager::GetByClient(int ClientId) const
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return nullptr;
	return GetByLogin(It->second.c_str());
}

SStealTeeAccount *CStealTeeAccountManager::GetByClient(int ClientId)
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return nullptr;
	return GetByLogin(It->second.c_str());
}

const SStealTeeAccount *CStealTeeAccountManager::GetByLogin(const char *pLogin) const
{
	if(!pLogin)
		return nullptr;
	auto It = m_Accounts.find(pLogin);
	return It == m_Accounts.end() ? nullptr : &It->second;
}

SStealTeeAccount *CStealTeeAccountManager::GetByLogin(const char *pLogin)
{
	if(!pLogin)
		return nullptr;
	auto It = m_Accounts.find(pLogin);
	return It == m_Accounts.end() ? nullptr : &It->second;
}


bool CStealTeeAccountManager::GetLeaderboardSnapshot(std::vector<SStealTeeAccount> &AccountsOut) const
{
	AccountsOut.clear();
	if(!m_pDatabase)
		return false;

	static const char *pSql =
		"SELECT a.login,COALESCE(v.value,0),s.definition_id,s.slot_index,"
		"s.purchased,s.mutation,s.stored_balance "
		"FROM accounts a "
		"LEFT JOIN account_values v ON v.login=a.login AND v.name='balance' "
		"LEFT JOIN saved_braintees s ON s.login=a.login "
		"ORDER BY a.login COLLATE NOCASE,s.slot_index";
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase, pSql, -1, &pStmt, nullptr) != SQLITE_OK)
		return false;

	std::unordered_map<std::string, size_t> AccountIndexes;
	int StepResult = SQLITE_ROW;
	while((StepResult = sqlite3_step(pStmt)) == SQLITE_ROW)
	{
		const char *pLogin = (const char *)sqlite3_column_text(pStmt, 0);
		if(!pLogin || !pLogin[0])
			continue;

		size_t AccountIndex;
		const auto It = AccountIndexes.find(pLogin);
		if(It == AccountIndexes.end())
		{
			SStealTeeAccount Account;
			str_copy(Account.m_aLogin, pLogin);
			Account.m_Balance = std::max<int64_t>(0, sqlite3_column_int64(pStmt, 1));
			AccountIndex = AccountsOut.size();
			AccountIndexes.emplace(Account.m_aLogin, AccountIndex);
			AccountsOut.push_back(Account);
		}
		else
			AccountIndex = It->second;

		if(sqlite3_column_type(pStmt, 2) == SQLITE_NULL)
			continue;
		SStealTeeSavedSlot Slot;
		str_copy(Slot.m_aDefinitionId, (const char *)sqlite3_column_text(pStmt, 2));
		Slot.m_SlotIndex = sqlite3_column_int(pStmt, 3);
		Slot.m_Purchased = sqlite3_column_int(pStmt, 4) != 0;
		const int Mutation = sqlite3_column_int(pStmt, 5);
		Slot.m_Mutation = Mutation >= (int)EStealTeeMutation::NONE && Mutation <= (int)EStealTeeMutation::FIRE ?
			(EStealTeeMutation)Mutation : EStealTeeMutation::NONE;
		Slot.m_StoredBalance = NormalizeStoredBalance(sqlite3_column_int64(pStmt, 6));
		AccountsOut[AccountIndex].m_SavedBaseStealTees.push_back(Slot);
	}
	sqlite3_finalize(pStmt);
	if(StepResult != SQLITE_DONE)
	{
		AccountsOut.clear();
		return false;
	}
	return true;
}

bool CStealTeeAccountManager::IsLoggedIn(int ClientId) const
{
	return GetByClient(ClientId) != nullptr;
}

int64_t CStealTeeAccountManager::Balance(int ClientId) const
{
	const SStealTeeAccount *pAcc = GetByClient(ClientId);
	return pAcc ? pAcc->m_Balance : 0;
}

bool CStealTeeAccountManager::AddBalance(const char *pLogin, int64_t Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin); int64_t NewValue = 0;
	if(!pAcc || !ChangeBalanceValue(pLogin, Amount, false, false, NewValue)) return false;
	pAcc->m_Balance = NewValue; m_LastSavedAccounts[pLogin].m_Balance = NewValue; return true;
}

bool CStealTeeAccountManager::AddExperience(const char *pLogin, int Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	int NewValue = 0;
	if(!pAcc || !ChangeAccountValue(pLogin, "experience", Amount, false, false, true, NewValue))
		return false;
	pAcc->m_Experience = NewValue;
	m_LastSavedAccounts[pLogin].m_Experience = NewValue;
	return true;
}

bool CStealTeeAccountManager::SetExperience(const char *pLogin, int Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	int NewValue = 0;
	if(!pAcc || !ChangeAccountValue(pLogin, "experience", std::max(0, Amount), true, false, false, NewValue))
		return false;
	pAcc->m_Experience = NewValue;
	m_LastSavedAccounts[pLogin].m_Experience = NewValue;
	return true;
}

bool CStealTeeAccountManager::SetBalance(const char *pLogin, int64_t Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin); int64_t NewValue = 0;
	if(!pAcc || !ChangeBalanceValue(pLogin, std::max<int64_t>(0, Amount), true, false, NewValue)) return false;
	pAcc->m_Balance = NewValue; m_LastSavedAccounts[pLogin].m_Balance = NewValue; return true;
}

bool CStealTeeAccountManager::SpendBalance(const char *pLogin, int64_t Amount)
{
	if(Amount < 0) return false;
	SStealTeeAccount *pAcc = GetByLogin(pLogin); int64_t NewValue = 0;
	if(!pAcc || !ChangeBalanceValue(pLogin, Amount, false, true, NewValue)) return false;
	pAcc->m_Balance = NewValue; m_LastSavedAccounts[pLogin].m_Balance = NewValue; return true;
}

bool CStealTeeAccountManager::AddRubles(const char *pLogin, int Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin); int NewValue = 0;
	if(!pAcc || !ChangeAccountValue(pLogin, "rubles", Amount, false, false, true, NewValue)) return false;
	pAcc->m_Rubles = NewValue; m_LastSavedAccounts[pLogin].m_Rubles = NewValue; return true;
}

bool CStealTeeAccountManager::SetRubles(const char *pLogin, int Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin); int NewValue = 0;
	if(!pAcc || !ChangeAccountValue(pLogin, "rubles", std::max(0, Amount), true, false, false, NewValue)) return false;
	pAcc->m_Rubles = NewValue; m_LastSavedAccounts[pLogin].m_Rubles = NewValue; return true;
}

bool CStealTeeAccountManager::SetRebirths(const char *pLogin, int Rebirths)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	int NewValue = 0;
	if(!pAcc || !ChangeAccountValue(pLogin, "rebirths", std::max(0, Rebirths), true, false, false, NewValue))
		return false;
	pAcc->m_Rebirths = NewValue;
	m_LastSavedAccounts[pLogin].m_Rebirths = NewValue;
	return true;
}

bool CStealTeeAccountManager::SpendRubles(const char *pLogin, int Amount)
{
	if(Amount < 0) return false;
	SStealTeeAccount *pAcc = GetByLogin(pLogin); int NewValue = 0;
	if(!pAcc || !ChangeAccountValue(pLogin, "rubles", Amount, false, true, false, NewValue)) return false;
	pAcc->m_Rubles = NewValue; m_LastSavedAccounts[pLogin].m_Rubles = NewValue; return true;
}

bool CStealTeeAccountManager::SetVipUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_VipUntil = std::max<int64_t>(0, Until);
	if(!pAcc->IsVipActive())
		pAcc->m_VipPrefixEnabled = false;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetVipPrefixEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !pAcc->IsVipActive())
		return false;
	pAcc->m_VipPrefixEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::AddDoorTokens(const char *pLogin, int Amount)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_DoorTokens = std::max(0, pAcc->m_DoorTokens + Amount);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SpendDoorToken(const char *pLogin)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || pAcc->m_DoorTokens <= 0)
		return false;
	pAcc->m_DoorTokens--;
	if(pAcc->m_DoorTokens <= 0)
		pAcc->m_DoorTokenEnabled = false;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetDoorTokenEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_DoorTokenEnabled = Enabled && pAcc->m_DoorTokens > 0;
	return SaveToDisk();
}

bool CStealTeeAccountManager::Transfer(const char *pFromLogin, const char *pToLogin, int64_t Amount, std::string &ErrorOut)
{
	if(Amount <= 0)
	{
		ErrorOut = "Amount must be positive";
		return false;
	}
	SStealTeeAccount *pFrom = GetByLogin(pFromLogin);
	SStealTeeAccount *pTo = GetByLogin(pToLogin);
	if(!pFrom || !pTo)
	{
		ErrorOut = "РђРєРєР°СѓРЅС‚ РЅРµ РЅР°Р№РґРµРЅ";
		return false;
	}
	if(pFrom->m_Balance < Amount)
	{
		ErrorOut = "РќРµРґРѕСЃС‚Р°С‚РѕС‡РЅРѕ РјРѕРЅРµС‚";
		return false;
	}
	if(pTo->m_Balance > std::numeric_limits<int64_t>::max() - Amount)
	{
		ErrorOut = "Balance limit reached";
		return false;
	}
	pFrom->m_Balance -= Amount;
	pTo->m_Balance += Amount;
	SaveToDisk();
	return true;
}

bool CStealTeeAccountManager::DeleteAccount(const char *pLogin)
{
	if(!pLogin || !pLogin[0] || !m_pDatabase)
		return false;
	if(m_Accounts.find(pLogin) == m_Accounts.end() && !LoadAccountFromDatabase(pLogin))
		return false;
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin account delete"))
		return false;
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM team_members WHERE member_login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success) { sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT); Success = sqlite3_step(pStmt) == SQLITE_DONE; }
	if(pStmt) sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success) Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM accounts WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success) { sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT); Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) > 0; }
	if(pStmt) sqlite3_finalize(pStmt);
	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit account delete" : "rollback account delete")) Success = false;
	if(!Success) return false;
	m_Accounts.erase(pLogin);
	m_LastSavedAccounts.erase(pLogin);
	for(auto &Entry : m_Accounts)
	{
		SStealTeeAccount &Acc = Entry.second;
		Acc.m_Members.erase(std::remove(Acc.m_Members.begin(), Acc.m_Members.end(), std::string(pLogin)), Acc.m_Members.end());
		if(str_comp_nocase(Acc.m_aTeamLeaderLogin, pLogin) == 0)
			Acc.m_aTeamLeaderLogin[0] = '\0';
	}
	m_PendingInvites.clear();
	return SaveToDisk();
}

bool CStealTeeAccountManager::ResetToFactorySettings(const char *pLogin)
{
	if(!pLogin || !pLogin[0] || !m_pDatabase)
		return false;
	if(m_Accounts.find(pLogin) == m_Accounts.end() && !LoadAccountFromDatabase(pLogin))
		return false;
	SStealTeeAccount *pCurrent = GetByLogin(pLogin);
	if(!pCurrent)
		return false;
	const SStealTeeAccount Backup = *pCurrent;

	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin factory account reset"))
		return false;
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM team_members WHERE owner_login=?1 OR member_login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM base_leases WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase, "UPDATE accounts SET team_leader_login='' WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt) sqlite3_finalize(pStmt);
	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit factory account reset" : "rollback factory account reset"))
		Success = false;
	if(!Success)
		return false;

	SStealTeeAccount Fresh;
	str_copy(Fresh.m_aLogin, Backup.m_aLogin);
	str_copy(Fresh.m_aPasswordHash, Backup.m_aPasswordHash);
	str_copy(Fresh.m_aAuthIp, Backup.m_aAuthIp);
	str_copy(Fresh.m_aTimeoutCode, Backup.m_aTimeoutCode);
	Fresh.m_RconRole = Backup.m_RconRole;
	Fresh.m_SessionClientId = Backup.m_SessionClientId;
	Fresh.m_Vanish = Backup.m_Vanish;
	Fresh.m_Balance = STEALTEE_START_BALANCE;
	m_Accounts[pLogin] = Fresh;
	m_LastSavedAccounts.erase(pLogin);

	for(auto &Entry : m_Accounts)
	{
		SStealTeeAccount &Acc = Entry.second;
		Acc.m_Members.erase(std::remove(Acc.m_Members.begin(), Acc.m_Members.end(), std::string(pLogin)), Acc.m_Members.end());
		if(str_comp_nocase(Acc.m_aTeamLeaderLogin, pLogin) == 0)
			Acc.m_aTeamLeaderLogin[0] = '\0';
	}
	m_PendingInvites.clear();
	if(SaveToDisk())
		return true;
	m_Accounts[pLogin] = Backup;
	return false;
}

bool CStealTeeAccountManager::SetBase(const char *pLogin, int BaseId)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !m_pDatabase || BaseId < 0)
		return false;
	const std::string *pSessionToken = LocalSessionTokenForLogin(pAcc->m_aLogin);
	if(!pSessionToken)
		return false;
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin atomic base claim"))
		return false;
	if(!ValidateDatabaseSessionForWrite(pAcc->m_aLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback base claim without session");
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	int OwnsBase = 0;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "SELECT value FROM account_values WHERE login=?1 AND name='owns_base'", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pAcc->m_aLogin, -1, SQLITE_TRANSIENT);
		if(sqlite3_step(pStmt) == SQLITE_ROW)
			OwnsBase = sqlite3_column_int(pStmt, 0);
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success && OwnsBase != 0)
		Success = false;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"INSERT INTO base_leases(login,token,server_id,base_id) VALUES(?1,?2,?3,?4) "
			"ON CONFLICT(login) DO UPDATE SET token=excluded.token,server_id=excluded.server_id,base_id=excluded.base_id",
			-1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pAcc->m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pSessionToken->c_str(), -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 3, m_aServerSessionId, -1, SQLITE_TRANSIENT);
		sqlite3_bind_int(pStmt, 4, BaseId);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"INSERT OR REPLACE INTO account_values(login,name,value) VALUES(?1,'base_id',?2),(?1,'owns_base',1),(?1,'respawn_mode',1)",
			-1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pAcc->m_aLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_int(pStmt, 2, BaseId);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", "finish atomic base claim"))
		Success = false;
	if(!Success)
		return false;

	pAcc->m_BaseId = BaseId;
	pAcc->m_OwnsBase = true;
	pAcc->m_RespawnMode = 1;
	auto BaselineIt = m_LastSavedAccounts.find(pAcc->m_aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
	{
		BaselineIt->second.m_BaseId = BaseId;
		BaselineIt->second.m_OwnsBase = true;
		BaselineIt->second.m_RespawnMode = 1;
	}
	return true;
}

bool CStealTeeAccountManager::ClearBaseOwnership(const char *pLogin, bool Force)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !m_pDatabase)
		return false;
	if(!StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin atomic base release"))
		return false;
	if(!Force && !ValidateDatabaseSessionForWrite(pAcc->m_aLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback base release without session");
		return false;
	}
	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "UPDATE account_values SET value=CASE name WHEN 'base_id' THEN -1 ELSE 0 END WHERE login=?1 AND name IN ('base_id','owns_base','respawn_mode')", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pAcc->m_aLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;
	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM base_leases WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pAcc->m_aLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", "finish atomic base release"))
		Success = false;
	if(!Success)
		return false;

	ClearCachedBaseOwnership(pAcc->m_aLogin);
	return true;
}

bool CStealTeeAccountManager::SaveSavedBaseStealTeesToDatabase(const char *pLogin, const std::vector<SStealTeeSavedSlot> &Slots)
{
	if(!m_pDatabase || !pLogin || !pLogin[0] || !StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin saved braintee update"))
		return false;
	if(!ValidateDatabaseSessionForWrite(pLogin))
	{
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback saved braintee update without session");
		log_warn("braintee_sql", "blocked stale saved braintee write for '%s'", pLogin);
		return false;
	}

	sqlite3_stmt *pStmt = nullptr;
	bool Success = sqlite3_prepare_v2(m_pDatabase, "DELETE FROM saved_braintees WHERE login=?1", -1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	if(pStmt)
		sqlite3_finalize(pStmt);
	pStmt = nullptr;

	if(Success)
		Success = sqlite3_prepare_v2(m_pDatabase,
			"INSERT INTO saved_braintees(login,slot_index,definition_id,purchased,mutation,stored_balance) VALUES(?1,?2,?3,?4,?5,?6)",
			-1, &pStmt, nullptr) == SQLITE_OK;
	if(Success)
	{
		for(const SStealTeeSavedSlot &Slot : Slots)
		{
			sqlite3_reset(pStmt);
			sqlite3_clear_bindings(pStmt);
			sqlite3_bind_text(pStmt, 1, pLogin, -1, SQLITE_TRANSIENT);
			sqlite3_bind_int(pStmt, 2, Slot.m_SlotIndex);
			sqlite3_bind_text(pStmt, 3, Slot.m_aDefinitionId, -1, SQLITE_TRANSIENT);
			sqlite3_bind_int(pStmt, 4, Slot.m_Purchased);
			sqlite3_bind_int(pStmt, 5, (int)Slot.m_Mutation);
			sqlite3_bind_int64(pStmt, 6, Slot.m_StoredBalance);
			if(sqlite3_step(pStmt) != SQLITE_DONE)
			{
				Success = false;
				break;
			}
		}
	}
	if(pStmt)
		sqlite3_finalize(pStmt);

	if(Success)
		Success = StealTeeSqlExec(m_pDatabase, "COMMIT", "commit saved braintee update");
	else
		StealTeeSqlExec(m_pDatabase, "ROLLBACK", "rollback saved braintee update");
	if(!Success)
		log_error("braintee_sql", "failed saving braintees for '%s': %s", pLogin, sqlite3_errmsg(m_pDatabase));
	return Success;
}

bool CStealTeeAccountManager::SetSavedBaseStealTees(const char *pLogin, const std::vector<SStealTeeSavedSlot> &Slots)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	if(!SaveSavedBaseStealTeesToDatabase(pAcc->m_aLogin, Slots))
		return false;
	pAcc->m_SavedBaseStealTees = Slots;
	auto BaselineIt = m_LastSavedAccounts.find(pAcc->m_aLogin);
	if(BaselineIt != m_LastSavedAccounts.end())
		BaselineIt->second.m_SavedBaseStealTees = Slots;
	else
		m_LastSavedAccounts[pAcc->m_aLogin] = *pAcc;
	return true;
}

const std::vector<SStealTeeSavedSlot> *CStealTeeAccountManager::GetSavedBaseStealTees(const char *pLogin) const
{
	const SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return nullptr;
	return &pAcc->m_SavedBaseStealTees;
}

bool CStealTeeAccountManager::SetBaseTimerUpgradeLevel(const char *pLogin, int Level)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseTimerUpgradeLevel = std::max(0, Level);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerStrengthUpgradeLevel(const char *pLogin, int Level)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerStrengthUpgradeLevel = std::max(0, Level);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerCritChanceUpgradeLevel(const char *pLogin, int Level)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritChanceUpgradeLevel = std::max(0, Level);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerCritPowerUpgradeLevel(const char *pLogin, int Level)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritPowerUpgradeLevel = std::max(0, Level);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerStrengthUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerStrengthUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerCritChanceUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritChanceUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerCritPowerUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerCritPowerUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseShotgunPurchased(const char *pLogin, bool Purchased)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunPurchased = Purchased;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseGrenadePurchased(const char *pLogin, bool Purchased)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadePurchased = Purchased;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseLaserPurchased(const char *pLogin, bool Purchased)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserPurchased = Purchased;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseShotgunUses(const char *pLogin, int Uses)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunUses = std::max(0, Uses);
	pAcc->m_BaseShotgunPurchased = pAcc->m_BaseShotgunUses > 0;
	if(!pAcc->m_BaseShotgunPurchased)
		pAcc->m_BaseShotgunEnabled = false;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseGrenadeUses(const char *pLogin, int Uses)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadeUses = std::max(0, Uses);
	pAcc->m_BaseGrenadePurchased = pAcc->m_BaseGrenadeUses > 0;
	if(!pAcc->m_BaseGrenadePurchased)
		pAcc->m_BaseGrenadeEnabled = false;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseLaserUses(const char *pLogin, int Uses)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserUses = std::max(0, Uses);
	pAcc->m_BaseLaserPurchased = pAcc->m_BaseLaserUses > 0;
	if(!pAcc->m_BaseLaserPurchased)
		pAcc->m_BaseLaserEnabled = false;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseShotgunEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseGrenadeEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadeEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseLaserEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponVacuumUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponVacuumUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponSwapperUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponSwapperUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponHeliUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponHeliUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponGorgoneUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponGorgoneUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponTelekinesisUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponTelekinesisUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponVacuumEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponVacuumEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponSwapperEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponSwapperEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponHeliEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponHeliEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponGorgoneEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponGorgoneEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponTelekinesisEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_WeaponTelekinesisEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetRespawnMode(const char *pLogin, int Mode)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_RespawnMode = Mode;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseInvisibleUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseInvisibleUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponBurbulatorEnabled(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc) return false;
	pAcc->m_WeaponBurbulatorEnabled = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetWeaponBurbulatorUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc) return false;
	pAcc->m_WeaponBurbulatorUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::PerformRebirth(const char *pLogin, int Cost, int MaxRebirths, std::string &ErrorOut)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
	{
		ErrorOut = "РЎРЅР°С‡Р°Р»Р° РІРѕР№РґРёС‚Рµ РІ Р°РєРєР°СѓРЅС‚";
		return false;
	}
	if(pAcc->m_Rebirths >= MaxRebirths)
	{
		ErrorOut = "Р”РѕСЃС‚РёРіРЅСѓС‚ РјР°РєСЃРёРјСѓРј РїРµСЂРµСЂРѕР¶РґРµРЅРёР№";
		return false;
	}
	if(Cost < 0 || pAcc->m_Balance < Cost)
	{
		char aError[160];
		str_format(aError, sizeof(aError), "Недостаточно монет для перерождения. Нужно: %d, у вас: %lld", std::max(0, Cost), (long long)pAcc->m_Balance);
		ErrorOut = aError;
		return false;
	}



	const SStealTeeAccount Backup = *pAcc;
	pAcc->m_Rebirths++;
	pAcc->m_Balance = STEALTEE_START_BALANCE;
	pAcc->m_BaseTimerUpgradeLevel = 0;
	pAcc->m_HammerStrengthUpgradeLevel = 0;
	pAcc->m_HammerCritChanceUpgradeLevel = 0;
	pAcc->m_HammerCritPowerUpgradeLevel = 0;
	pAcc->m_HammerStrengthUntil = 0;
	pAcc->m_HammerCritChanceUntil = 0;
	pAcc->m_HammerCritPowerUntil = 0;
	pAcc->m_HammerMode = 0;
	pAcc->m_BaseShotgunPurchased = false;
	pAcc->m_BaseGrenadePurchased = false;
	pAcc->m_BaseLaserPurchased = false;
	pAcc->m_BaseShotgunUses = 0;
	pAcc->m_BaseGrenadeUses = 0;
	pAcc->m_BaseLaserUses = 0;
	pAcc->m_BaseShotgunUntil = 0;
	pAcc->m_BaseGrenadeUntil = 0;
	pAcc->m_BaseLaserUntil = 0;
	pAcc->m_BaseInvisibleUntil = 0;
	pAcc->m_StealTeeTransferUntil = 0;
	pAcc->m_BaseShotgunEnabled = true;
	pAcc->m_BaseGrenadeEnabled = true;
	pAcc->m_BaseLaserEnabled = true;
	pAcc->m_WeaponVacuumUntil = 0;
	pAcc->m_WeaponSwapperUntil = 0;
	pAcc->m_WeaponHeliUntil = 0;
	pAcc->m_WeaponGorgoneUntil = 0;
	pAcc->m_WeaponTelekinesisUntil = 0;
	pAcc->m_WeaponBurbulatorUntil = 0;
	pAcc->m_WeaponVacuumEnabled = true;
	pAcc->m_WeaponSwapperEnabled = true;
	pAcc->m_WeaponHeliEnabled = true;
	pAcc->m_WeaponGorgoneEnabled = true;
	pAcc->m_WeaponTelekinesisEnabled = true;
	pAcc->m_WeaponBurbulatorEnabled = true;
	pAcc->m_SavedBaseStealTees.clear();

	if(!SaveToDisk())
	{
		*pAcc = Backup;
		ErrorOut = "РќРµ СѓРґР°Р»РѕСЃСЊ СЃРѕС…СЂР°РЅРёС‚СЊ РїРµСЂРµСЂРѕР¶РґРµРЅРёРµ";
		return false;
	}
	return true;
}

bool CStealTeeAccountManager::SetTutorialStage(const char *pLogin, int Stage)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_TutorialStage = std::clamp(Stage, 0, 3);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetOfflineIncomeSince(const char *pLogin, int64_t Since)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_OfflineIncomeSince = std::max<int64_t>(0, Since);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseShotgunUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseShotgunUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseGrenadeUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseGrenadeUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetBaseLaserUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseLaserUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetStealTeeTransferUntil(const char *pLogin, int64_t Until)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_StealTeeTransferUntil = std::max<int64_t>(0, Until);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetHammerMode(const char *pLogin, int Mode)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_HammerMode = std::clamp(Mode, 0, 2);
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetAutoLogin(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_AutoLogin = Enabled;
	if(!Enabled)
	{
		pAcc->m_aAuthIp[0] = '\0';
		pAcc->m_aTimeoutCode[0] = '\0';
	}
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetRconRole(const char *pLogin, EStealTeeAccountRole Role)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_RconRole = Role;
	if(Role == EStealTeeAccountRole::NONE)
		pAcc->m_Vanish = false;
	return SaveToDisk();
}

bool CStealTeeAccountManager::SetVanish(const char *pLogin, bool Enabled)
{
	SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Vanish = Enabled;
	return SaveToDisk();
}

bool CStealTeeAccountManager::IsVanished(int ClientId) const
{
	const SStealTeeAccount *pAcc = GetByClient(ClientId);
	return pAcc && pAcc->m_Vanish;
}

bool CStealTeeAccountManager::GetDatabaseTeamLeader(const char *pMemberLogin, char *pOwnerLogin, int OwnerLoginSize) const
{
	if(pOwnerLogin && OwnerLoginSize > 0)
		pOwnerLogin[0] = '\0';
	if(!m_pDatabase || !pMemberLogin || !pMemberLogin[0] || !pOwnerLogin || OwnerLoginSize <= 0)
		return false;

	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase,
		"SELECT owner_login FROM team_members WHERE member_login=?1 COLLATE NOCASE LIMIT 1",
		-1, &pStmt, nullptr) != SQLITE_OK)
		return false;
	sqlite3_bind_text(pStmt, 1, pMemberLogin, -1, SQLITE_TRANSIENT);
	const bool Found = sqlite3_step(pStmt) == SQLITE_ROW;
	if(Found)
		str_copy(pOwnerLogin, (const char *)sqlite3_column_text(pStmt, 0), OwnerLoginSize);
	sqlite3_finalize(pStmt);
	return Found;
}

bool CStealTeeAccountManager::DatabaseAreTeammates(const char *pLoginA, const char *pLoginB) const
{
	if(!m_pDatabase || !pLoginA || !pLoginB || !pLoginA[0] || !pLoginB[0])
		return false;

	sqlite3_stmt *pStmt = nullptr;
	const char *pSql =
		"WITH team_logins(login,owner_login) AS ("
		" SELECT owner_login,owner_login FROM team_members"
		" UNION SELECT member_login,owner_login FROM team_members"
		") SELECT 1 FROM team_logins a JOIN team_logins b"
		" ON a.owner_login=b.owner_login COLLATE NOCASE"
		" WHERE a.login=?1 COLLATE NOCASE AND b.login=?2 COLLATE NOCASE LIMIT 1";
	if(sqlite3_prepare_v2(m_pDatabase, pSql, -1, &pStmt, nullptr) != SQLITE_OK)
		return false;
	sqlite3_bind_text(pStmt, 1, pLoginA, -1, SQLITE_TRANSIENT);
	sqlite3_bind_text(pStmt, 2, pLoginB, -1, SQLITE_TRANSIENT);
	const bool Found = sqlite3_step(pStmt) == SQLITE_ROW;
	sqlite3_finalize(pStmt);
	return Found;
}

bool CStealTeeAccountManager::AddDatabaseTeamMember(const char *pOwnerLogin, const char *pMemberLogin)
{
	if(!m_pDatabase || !StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin team add"))
		return false;

	bool Success = true;
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase,
		"SELECT owner_login FROM team_members WHERE member_login=?1 COLLATE NOCASE LIMIT 1",
		-1, &pStmt, nullptr) == SQLITE_OK)
	{
		sqlite3_bind_text(pStmt, 1, pMemberLogin, -1, SQLITE_TRANSIENT);
		const int Result = sqlite3_step(pStmt);
		Success = Result == SQLITE_DONE || (Result == SQLITE_ROW && str_comp_nocase((const char *)sqlite3_column_text(pStmt, 0), pOwnerLogin) == 0);
	}
	else
		Success = false;
	if(pStmt)
		sqlite3_finalize(pStmt);

	pStmt = nullptr;
	if(Success && sqlite3_prepare_v2(m_pDatabase,
		"INSERT OR IGNORE INTO team_members(owner_login,member_login) VALUES(?1,?2)",
		-1, &pStmt, nullptr) == SQLITE_OK)
	{
		sqlite3_bind_text(pStmt, 1, pOwnerLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pMemberLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	else if(Success)
		Success = false;
	if(pStmt)
		sqlite3_finalize(pStmt);

	pStmt = nullptr;
	if(Success && sqlite3_prepare_v2(m_pDatabase,
		"UPDATE accounts SET team_leader_login=?1 WHERE login=?2 COLLATE NOCASE",
		-1, &pStmt, nullptr) == SQLITE_OK)
	{
		sqlite3_bind_text(pStmt, 1, pOwnerLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pMemberLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	else if(Success)
		Success = false;
	if(pStmt)
		sqlite3_finalize(pStmt);

	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit team add" : "rollback team add"))
		Success = false;
	return Success;
}

bool CStealTeeAccountManager::RemoveDatabaseTeamMember(const char *pOwnerLogin, const char *pMemberLogin)
{
	if(!m_pDatabase || !StealTeeSqlExec(m_pDatabase, "BEGIN IMMEDIATE", "begin team remove"))
		return false;

	bool Success = true;
	sqlite3_stmt *pStmt = nullptr;
	if(sqlite3_prepare_v2(m_pDatabase,
		"DELETE FROM team_members WHERE owner_login=?1 COLLATE NOCASE AND member_login=?2 COLLATE NOCASE",
		-1, &pStmt, nullptr) == SQLITE_OK)
	{
		sqlite3_bind_text(pStmt, 1, pOwnerLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pMemberLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE && sqlite3_changes(m_pDatabase) > 0;
	}
	else
		Success = false;
	if(pStmt)
		sqlite3_finalize(pStmt);

	pStmt = nullptr;
	if(Success && sqlite3_prepare_v2(m_pDatabase,
		"UPDATE accounts SET team_leader_login='' WHERE login=?1 COLLATE NOCASE AND team_leader_login=?2 COLLATE NOCASE",
		-1, &pStmt, nullptr) == SQLITE_OK)
	{
		sqlite3_bind_text(pStmt, 1, pMemberLogin, -1, SQLITE_TRANSIENT);
		sqlite3_bind_text(pStmt, 2, pOwnerLogin, -1, SQLITE_TRANSIENT);
		Success = sqlite3_step(pStmt) == SQLITE_DONE;
	}
	else if(Success)
		Success = false;
	if(pStmt)
		sqlite3_finalize(pStmt);

	if(!StealTeeSqlExec(m_pDatabase, Success ? "COMMIT" : "ROLLBACK", Success ? "commit team remove" : "rollback team remove"))
		Success = false;
	return Success;
}

bool CStealTeeAccountManager::AddTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	SStealTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	SStealTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}
	if(pOwner->m_BaseId < 0)
	{
		ErrorOut = "You don't own a base";
		return false;
	}
	char aCurrentOwner[64];
	if(GetDatabaseTeamLeader(pMemberLogin, aCurrentOwner, sizeof(aCurrentOwner)))
	{
		if(str_comp_nocase(aCurrentOwner, pOwnerLogin) == 0)
			return true;
		ErrorOut = "That player is already in a team";
		return false;
	}
	if(!AddDatabaseTeamMember(pOwnerLogin, pMemberLogin))
	{
		ErrorOut = "Failed to save team";
		return false;
	}
	pOwner->m_Members.emplace_back(pMemberLogin);
	str_copy(pMember->m_aTeamLeaderLogin, pOwnerLogin);
	return true;
}

bool CStealTeeAccountManager::SendTeamInvite(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	const SStealTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	const SStealTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}
	if(pOwner->m_BaseId < 0)
	{
		ErrorOut = "You don't own a base";
		return false;
	}
	if(str_comp(pOwnerLogin, pMemberLogin) == 0)
	{
		ErrorOut = "You can't invite yourself";
		return false;
	}
	char aCurrentOwner[64];
	if(GetDatabaseTeamLeader(pMemberLogin, aCurrentOwner, sizeof(aCurrentOwner)))
	{
		ErrorOut = "That player is already in a team";
		return false;
	}
	if(IsTeamMember(pOwnerLogin, pMemberLogin))
	{
		ErrorOut = "That player is already in your team";
		return false;
	}

	const int MemberClientId = FindClientByLogin(pMemberLogin);
	if(MemberClientId < 0)
	{
		ErrorOut = "That player is not online";
		return false;
	}

	for(const SStealTeeTeamInvite &Invite : m_PendingInvites[MemberClientId])
	{
		if(str_comp(Invite.m_aFromLogin, pOwnerLogin) == 0)
			return true;
	}

	SStealTeeTeamInvite Invite;
	str_copy(Invite.m_aFromLogin, pOwnerLogin);
	m_PendingInvites[MemberClientId].push_back(Invite);
	return true;
}

bool CStealTeeAccountManager::AcceptTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut)
{
	const SStealTeeAccount *pMember = GetByClient(ClientId);
	if(!pMember)
	{
		ErrorOut = "You must be logged in";
		return false;
	}

	auto It = m_PendingInvites.find(ClientId);
	if(It == m_PendingInvites.end() || It->second.empty())
	{
		ErrorOut = "No pending team invites";
		return false;
	}

	int InviteIndex = -1;
	if(pFromLogin && pFromLogin[0])
	{
		for(size_t i = 0; i < It->second.size(); i++)
		{
			if(str_comp(It->second[i].m_aFromLogin, pFromLogin) == 0)
			{
				InviteIndex = (int)i;
				break;
			}
		}
		if(InviteIndex < 0)
		{
			ErrorOut = "No invite from that player";
			return false;
		}
	}
	else
	{
		InviteIndex = (int)It->second.size() - 1;
	}

	char aOwnerLogin[64];
	str_copy(aOwnerLogin, It->second[InviteIndex].m_aFromLogin);
	It->second.erase(It->second.begin() + InviteIndex);
	if(It->second.empty())
		m_PendingInvites.erase(It);

	return AddTeamMember(aOwnerLogin, pMember->m_aLogin, ErrorOut);
}

bool CStealTeeAccountManager::DeclineTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut)
{
	auto It = m_PendingInvites.find(ClientId);
	if(It == m_PendingInvites.end() || It->second.empty())
	{
		ErrorOut = "No pending team invites";
		return false;
	}

	if(pFromLogin && pFromLogin[0])
	{
		bool Erased = false;
		for(auto InviteIt = It->second.begin(); InviteIt != It->second.end(); ++InviteIt)
		{
			if(str_comp(InviteIt->m_aFromLogin, pFromLogin) == 0)
			{
				It->second.erase(InviteIt);
				Erased = true;
				break;
			}
		}
		if(!Erased)
		{
			ErrorOut = "No invite from that player";
			return false;
		}
	}
	else
	{
		It->second.pop_back();
	}

	if(It->second.empty())
		m_PendingInvites.erase(It);
	return true;
}

bool CStealTeeAccountManager::RemoveTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	SStealTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	SStealTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}

	if(!RemoveDatabaseTeamMember(pOwnerLogin, pMemberLogin))
	{
		ErrorOut = "That player is not in your team";
		return false;
	}

	for(auto MemberIt = pOwner->m_Members.begin(); MemberIt != pOwner->m_Members.end(); ++MemberIt)
	{
		if(*MemberIt == pMemberLogin)
		{
			pOwner->m_Members.erase(MemberIt);
			break;
		}
	}

	if(str_comp(pMember->m_aTeamLeaderLogin, pOwnerLogin) == 0)
		pMember->m_aTeamLeaderLogin[0] = '\0';
	return true;
}

bool CStealTeeAccountManager::LeaveTeam(const char *pMemberLogin, std::string &ErrorOut)
{
	SStealTeeAccount *pMember = GetByLogin(pMemberLogin);
	char aOwnerLogin[64];
	if(!pMember || !GetDatabaseTeamLeader(pMemberLogin, aOwnerLogin, sizeof(aOwnerLogin)))
	{
		ErrorOut = "You are not in a team";
		return false;
	}
	return RemoveTeamMember(aOwnerLogin, pMemberLogin, ErrorOut);
}

bool CStealTeeAccountManager::IsTeammateOf(const char *pOwnerLogin, const char *pMemberLogin) const
{
	if(!pOwnerLogin || !pMemberLogin || !pOwnerLogin[0] || !pMemberLogin[0])
		return false;
	if(str_comp(pOwnerLogin, pMemberLogin) == 0)
		return true;
	return IsTeamMember(pOwnerLogin, pMemberLogin);
}

bool CStealTeeAccountManager::AreTeammates(const char *pLoginA, const char *pLoginB) const
{
	if(!pLoginA || !pLoginB || !pLoginA[0] || !pLoginB[0])
		return false;
	if(str_comp(pLoginA, pLoginB) == 0)
		return true;
	return DatabaseAreTeammates(pLoginA, pLoginB);
}

int CStealTeeAccountManager::FindClientByLogin(const char *pLogin) const
{
	if(!pLogin || !pLogin[0])
		return -1;
	for(const auto &Entry : m_ClientLogins)
	{
		if(Entry.second == pLogin)
			return Entry.first;
	}
	return -1;
}

void CStealTeeAccountManager::ClearInvitesForClient(int ClientId)
{
	m_PendingInvites.erase(ClientId);
	for(auto &Entry : m_PendingInvites)
	{
		auto &Invites = Entry.second;
		for(auto InviteIt = Invites.begin(); InviteIt != Invites.end();)
		{
			const SStealTeeAccount *pOwner = GetByLogin(InviteIt->m_aFromLogin);
			if(!pOwner || pOwner->m_SessionClientId == ClientId)
				InviteIt = Invites.erase(InviteIt);
			else
				++InviteIt;
		}
	}
}

bool CStealTeeAccountManager::IsTeamMember(const char *pOwnerLogin, const char *pMemberLogin) const
{
	const SStealTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	if(!pOwner)
		return false;
	for(const std::string &Member : pOwner->m_Members)
	{
		if(Member == pMemberLogin)
			return true;
	}
	return false;
}

bool CStealTeeAccountManager::CanAccessBase(const char *pLogin, int BaseId) const
{
	const SStealTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId != BaseId)
		return false;
	return true;
}
