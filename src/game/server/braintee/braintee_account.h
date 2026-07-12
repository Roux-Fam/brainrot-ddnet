#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_ACCOUNT_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_ACCOUNT_H

#include <engine/shared/protocol.h>

#include <string>
#include <unordered_map>
#include <vector>

class IStorage;

struct SBrainTeeSavedSlot
{
	char m_aDefinitionId[64] = "";
	int m_SlotIndex = -1;
	bool m_Purchased = false;
	bool m_IsRainbow = false;
	int m_StoredBalance = 0;
};

struct SBrainTeeAccount
{
	char m_aLogin[64] = "";
	char m_aPasswordHash[128] = "";
	int m_Balance = 0;
	int m_BaseId = -1;
	bool m_OwnsBase = false;
	int m_RespawnMode = 0;
	int m_SessionClientId = -1;
	char m_aTeamLeaderLogin[64] = "";
	std::vector<std::string> m_Members;
	std::vector<SBrainTeeSavedSlot> m_SavedBaseBrainTees;
};

struct SBrainTeeTeamInvite
{
	char m_aFromLogin[64] = "";
};

class CBrainTeeAccountManager
{
	std::unordered_map<std::string, SBrainTeeAccount> m_Accounts;
	std::unordered_map<int, std::string> m_ClientLogins;
	std::unordered_map<int, std::vector<SBrainTeeTeamInvite>> m_PendingInvites;
	IStorage *m_pStorage = nullptr;

	void HashPassword(const char *pPassword, char *pOut, int OutSize) const;
	bool SaveToDisk() const;

public:
	void Init(IStorage *pStorage);
	bool LoadFromDisk();

	bool Register(const char *pLogin, const char *pPassword, std::string &ErrorOut);
	bool Login(int ClientId, const char *pLogin, const char *pPassword, std::string &ErrorOut);
	void Logout(int ClientId);
	void OnDisconnect(int ClientId);

	const SBrainTeeAccount *GetByClient(int ClientId) const;
	SBrainTeeAccount *GetByClient(int ClientId);
	const SBrainTeeAccount *GetByLogin(const char *pLogin) const;
	SBrainTeeAccount *GetByLogin(const char *pLogin);

	bool IsLoggedIn(int ClientId) const;
	int Balance(int ClientId) const;
	bool AddBalance(const char *pLogin, int Amount);
	bool Transfer(const char *pFromLogin, const char *pToLogin, int Amount, std::string &ErrorOut);
	bool SetBase(const char *pLogin, int BaseId);
	bool ClearBaseOwnership(const char *pLogin);
	bool SetSavedBaseBrainTees(const char *pLogin, const std::vector<SBrainTeeSavedSlot> &Slots);
	const std::vector<SBrainTeeSavedSlot> *GetSavedBaseBrainTees(const char *pLogin) const;
	bool SetRespawnMode(const char *pLogin, int Mode);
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

	const std::unordered_map<std::string, SBrainTeeAccount> &Accounts() const { return m_Accounts; }
};

#endif
