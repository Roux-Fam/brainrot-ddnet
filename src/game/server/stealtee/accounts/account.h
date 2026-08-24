#ifndef GAME_SERVER_STEALTEE_ACCOUNTS_ACCOUNT_H
#define GAME_SERVER_STEALTEE_ACCOUNTS_ACCOUNT_H

#include <game/server/stealtee/core/definition.h>

#include <base/net.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class IStorage;
class IServer;
struct sqlite3;

enum class EStealTeeAccountRole
{
	NONE = 0,
	MODERATOR,
	HEADADMIN,
};

struct SStealTeeSavedSlot
{
	char m_aDefinitionId[64] = "";
	int m_SlotIndex = -1;
	bool m_Purchased = false;
	EStealTeeMutation m_Mutation = EStealTeeMutation::NONE;
	int64_t m_StoredBalance = 0;
};

struct SStealTeeAccount
{
	char m_aLogin[64] = "";
	char m_aPasswordHash[128] = "";
	int64_t m_Balance = 0;
	int m_Experience = 0;
	int m_Rubles = 0;
	int64_t m_VipUntil = 0;
	int64_t m_OfflineIncomeSince = 0;
	bool m_VipPrefixEnabled = false;
	int m_Rebirths = 0;
	int m_BaseId = -1;
	bool m_OwnsBase = false;
	int m_BaseTimerUpgradeLevel = 0;
	int m_HammerStrengthUpgradeLevel = 0;
	int m_HammerCritChanceUpgradeLevel = 0;
	int m_HammerCritPowerUpgradeLevel = 0;
	int64_t m_HammerStrengthUntil = 0;
	int64_t m_HammerCritChanceUntil = 0;
	int64_t m_HammerCritPowerUntil = 0;
	int m_HammerMode = 0;
	bool m_BaseShotgunPurchased = false;
	bool m_BaseGrenadePurchased = false;
	bool m_BaseLaserPurchased = false;
	int64_t m_BaseInvisibleUntil = 0;
	int m_BaseShotgunUses = 0;
	int m_BaseGrenadeUses = 0;
	int m_BaseLaserUses = 0;
	int64_t m_BaseShotgunUntil = 0;
	int64_t m_BaseGrenadeUntil = 0;
	int64_t m_BaseLaserUntil = 0;
	int64_t m_StealTeeTransferUntil = 0;
	bool m_BaseShotgunEnabled = true;
	bool m_BaseGrenadeEnabled = true;
	bool m_BaseLaserEnabled = true;
	int64_t m_WeaponVacuumUntil = 0;
	int64_t m_WeaponSwapperUntil = 0;
	int64_t m_WeaponHeliUntil = 0;
	int64_t m_WeaponGorgoneUntil = 0;
	int64_t m_WeaponTelekinesisUntil = 0;
	int64_t m_WeaponBurbulatorUntil = 0;
	bool m_WeaponVacuumEnabled = true;
	bool m_WeaponSwapperEnabled = true;
	bool m_WeaponHeliEnabled = true;
	bool m_WeaponGorgoneEnabled = true;
	bool m_WeaponTelekinesisEnabled = true;
	bool m_WeaponBurbulatorEnabled = true;
	int m_RespawnMode = 0;
	int m_TutorialStage = 0;
	bool m_AutoLogin = true;
	int m_DoorTokens = 0;
	bool m_DoorTokenEnabled = false;
	EStealTeeAccountRole m_RconRole = EStealTeeAccountRole::NONE;
	bool m_Vanish = false;
	int m_SessionClientId = -1;
	char m_aAuthIp[48] = "";
	char m_aTimeoutCode[64] = "";
	char m_aTeamLeaderLogin[64] = "";
	std::vector<std::string> m_Members;
	std::vector<SStealTeeSavedSlot> m_SavedBaseStealTees;

	bool IsVipActive() const;
};

struct SStealTeeTeamInvite
{
	char m_aFromLogin[64] = "";
};

class CStealTeeAccountManager
{
	std::unordered_map<std::string, SStealTeeAccount> m_Accounts;
	std::unordered_map<int, std::string> m_ClientLogins;
	std::unordered_map<int, std::vector<SStealTeeTeamInvite>> m_PendingInvites;
	std::unordered_map<std::string, SStealTeeAccount> m_LastSavedAccounts;
	std::unordered_map<int, std::string> m_ClientSessionTokens;
	std::unordered_map<int, int64_t> m_ClientLoginAttemptTimes;
	IStorage *m_pStorage = nullptr;
	sqlite3 *m_pDatabase = nullptr;
	int64_t m_LastSessionHeartbeat = 0;
	int64_t m_LastAccountRefresh = 0;
	int64_t m_LastDatabaseBackup = 0;
	int64_t m_LastPublicPasswordKdf = 0;
	char m_aServerSessionId[64] = "";

	bool HashPassword(const char *pPassword, char *pOut, int OutSize) const;
	bool VerifyPassword(const char *pPassword, const char *pStoredHash) const;
	bool HashPin(const char *pPin, char *pOut, int OutSize) const;
	bool VerifyPin(const char *pPin, const char *pStoredHash) const;
	void UpgradePasswordHash(const char *pLogin, const char *pPassword);
	bool SaveToDisk();
	bool LoadLegacyJson();
	bool OpenDatabase();
	bool CreateDatabaseSchema();
	bool LoadAccountsFromDatabase();
	bool LoadAccountFromDatabase(const char *pLogin, bool UpdateBaseline = true);
	bool SaveAccountToDatabase(const SStealTeeAccount &LocalAcc, SStealTeeAccount *pSavedAcc = nullptr);
	bool SaveSavedBaseStealTeesToDatabase(const char *pLogin, const std::vector<SStealTeeSavedSlot> &Slots);
	bool ValidateDatabaseSessionForWrite(const char *pLogin) const;
	const std::string *LocalSessionTokenForLogin(const char *pLogin) const;
	void ClearCachedBaseOwnership(const char *pLogin);
	bool ReadAccountValue(const char *pLogin, const char *pName, int &Value) const;
	bool ChangeAccountValue(const char *pLogin, const char *pName, int Amount, bool SetValue, bool RequireFunds, bool ClampToZero, int &NewValue);
	bool ReadBalanceValue(const char *pLogin, int64_t &Value) const;
	bool ChangeBalanceValue(const char *pLogin, int64_t Amount, bool SetValue, bool RequireFunds, int64_t &NewValue);
	bool GetDatabaseTeamLeader(const char *pMemberLogin, char *pOwnerLogin, int OwnerLoginSize) const;
	bool DatabaseAreTeammates(const char *pLoginA, const char *pLoginB) const;
	bool AddDatabaseTeamMember(const char *pOwnerLogin, const char *pMemberLogin);
	bool RemoveDatabaseTeamMember(const char *pOwnerLogin, const char *pMemberLogin);
	bool AccountPersistedEqual(const SStealTeeAccount &A, const SStealTeeAccount &B) const;
	bool ClaimDatabaseSession(const char *pLogin, int ClientId, std::string &ErrorOut);
	void ReleaseDatabaseSession(int ClientId, const char *pLogin);
	void HeartbeatDatabaseSessions(IServer *pServer);
	void RefreshActiveAccountValues();
	bool CreateRotatingDatabaseBackup();
	void ProcessDatabaseBackups();

public:
	~CStealTeeAccountManager();
	bool Init(IStorage *pStorage);
	bool LoadFromDisk();
	bool RefreshAccount(const char *pLogin);

	bool Register(const char *pLogin, const char *pPassword, std::string &ErrorOut);
	bool Login(int ClientId, const char *pLogin, const char *pPassword, std::string &ErrorOut);
	bool SetPin(int ClientId, const char *pPin, std::string &ErrorOut);
	bool ChangePassword(int ClientId, const char *pOldPassword, const char *pNewPassword, const char *pPin, std::string &ErrorOut);
	bool ForceChangePassword(const char *pLogin, const char *pNewPassword, std::string &ErrorOut);
	bool ForceChangePin(const char *pLogin, const char *pNewPin, std::string &ErrorOut);
	bool TryAutoLogin(int ClientId, const NETADDR *pAddr, const char *pTimeoutCode);
	bool UpdateSessionCredentials(int ClientId, const NETADDR *pAddr, const char *pTimeoutCode);
	void ProcessDuplicateSessions(class IServer *pServer);
	void Logout(int ClientId);
	void OnDisconnect(int ClientId);

	const SStealTeeAccount *GetByClient(int ClientId) const;
	SStealTeeAccount *GetByClient(int ClientId);
	const SStealTeeAccount *GetByLogin(const char *pLogin) const;
	SStealTeeAccount *GetByLogin(const char *pLogin);
	bool GetLeaderboardSnapshot(std::vector<SStealTeeAccount> &AccountsOut) const;

	bool IsLoggedIn(int ClientId) const;
	int64_t Balance(int ClientId) const;
	bool AddBalance(const char *pLogin, int64_t Amount);
	bool AddExperience(const char *pLogin, int Amount);
	bool SetExperience(const char *pLogin, int Amount);
	bool SetBalance(const char *pLogin, int64_t Amount);
	bool SpendBalance(const char *pLogin, int64_t Amount);
	bool PerformRebirth(const char *pLogin, int Cost, int MaxRebirths, std::string &ErrorOut);
	bool AddRubles(const char *pLogin, int Amount);
	bool SetRubles(const char *pLogin, int Amount);
	bool SpendRubles(const char *pLogin, int Amount);
	bool SetRebirths(const char *pLogin, int Rebirths);
	bool SetVipUntil(const char *pLogin, int64_t Until);
	bool SetOfflineIncomeSince(const char *pLogin, int64_t Since);
	bool SetVipPrefixEnabled(const char *pLogin, bool Enabled);
	bool AddDoorTokens(const char *pLogin, int Amount);
	bool SpendDoorToken(const char *pLogin);
	bool SetDoorTokenEnabled(const char *pLogin, bool Enabled);
	bool Transfer(const char *pFromLogin, const char *pToLogin, int64_t Amount, std::string &ErrorOut);
	bool SetBase(const char *pLogin, int BaseId);
	bool ClearBaseOwnership(const char *pLogin, bool Force = false);
	bool DeleteAccount(const char *pLogin);
	bool ResetToFactorySettings(const char *pLogin);
	bool SetSavedBaseStealTees(const char *pLogin, const std::vector<SStealTeeSavedSlot> &Slots);
	const std::vector<SStealTeeSavedSlot> *GetSavedBaseStealTees(const char *pLogin) const;
	bool SetBaseTimerUpgradeLevel(const char *pLogin, int Level);
	bool SetHammerStrengthUpgradeLevel(const char *pLogin, int Level);
	bool SetHammerCritChanceUpgradeLevel(const char *pLogin, int Level);
	bool SetHammerCritPowerUpgradeLevel(const char *pLogin, int Level);
	bool SetHammerStrengthUntil(const char *pLogin, int64_t Until);
	bool SetHammerCritChanceUntil(const char *pLogin, int64_t Until);
	bool SetHammerCritPowerUntil(const char *pLogin, int64_t Until);
	bool SetHammerMode(const char *pLogin, int Mode);
	bool SetBaseShotgunPurchased(const char *pLogin, bool Purchased);
	bool SetBaseGrenadePurchased(const char *pLogin, bool Purchased);
	bool SetBaseLaserPurchased(const char *pLogin, bool Purchased);
	bool SetBaseInvisibleUntil(const char *pLogin, int64_t Until);
	bool SetBaseShotgunUses(const char *pLogin, int Uses);
	bool SetBaseGrenadeUses(const char *pLogin, int Uses);
	bool SetBaseLaserUses(const char *pLogin, int Uses);
	bool SetBaseShotgunUntil(const char *pLogin, int64_t Until);
	bool SetBaseGrenadeUntil(const char *pLogin, int64_t Until);
	bool SetBaseLaserUntil(const char *pLogin, int64_t Until);
	bool SetStealTeeTransferUntil(const char *pLogin, int64_t Until);
	bool SetBaseShotgunEnabled(const char *pLogin, bool Enabled);
	bool SetBaseGrenadeEnabled(const char *pLogin, bool Enabled);
	bool SetBaseLaserEnabled(const char *pLogin, bool Enabled);
	bool SetWeaponVacuumUntil(const char *pLogin, int64_t Until);
	bool SetWeaponSwapperUntil(const char *pLogin, int64_t Until);
	bool SetWeaponHeliUntil(const char *pLogin, int64_t Until);
	bool SetWeaponGorgoneUntil(const char *pLogin, int64_t Until);
	bool SetWeaponTelekinesisUntil(const char *pLogin, int64_t Until);
	bool SetWeaponBurbulatorUntil(const char *pLogin, int64_t Until);
	bool SetWeaponVacuumEnabled(const char *pLogin, bool Enabled);
	bool SetWeaponSwapperEnabled(const char *pLogin, bool Enabled);
	bool SetWeaponHeliEnabled(const char *pLogin, bool Enabled);
	bool SetWeaponGorgoneEnabled(const char *pLogin, bool Enabled);
	bool SetWeaponTelekinesisEnabled(const char *pLogin, bool Enabled);
	bool SetWeaponBurbulatorEnabled(const char *pLogin, bool Enabled);
	bool SetRespawnMode(const char *pLogin, int Mode);
	bool SetTutorialStage(const char *pLogin, int Stage);
	bool SetAutoLogin(const char *pLogin, bool Enabled);
	bool SetRconRole(const char *pLogin, EStealTeeAccountRole Role);
	bool SetVanish(const char *pLogin, bool Enabled);
	bool IsVanished(int ClientId) const;
	bool SendTeamInvite(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut);
	bool AcceptTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut);
	bool DeclineTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut);
	bool RemoveTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut);
	bool LeaveTeam(const char *pMemberLogin, std::string &ErrorOut);
	bool IsTeammateOf(const char *pOwnerLogin, const char *pMemberLogin) const;
	bool AreTeammates(const char *pLoginA, const char *pLoginB) const;
	int FindClientByLogin(const char *pLogin) const;
	void ClearInvitesForClient(int ClientId);
	bool AddTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut);
	bool IsTeamMember(const char *pOwnerLogin, const char *pMemberLogin) const;
	bool CanAccessBase(const char *pLogin, int BaseId) const;

	const std::unordered_map<std::string, SStealTeeAccount> &Accounts() const { return m_Accounts; }
};

#endif
