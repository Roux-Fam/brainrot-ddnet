#ifndef GAME_SERVER_STEALTEE_SERVICES_ANTIBOT_H
#define GAME_SERVER_STEALTEE_SERVICES_ANTIBOT_H

#include <base/net.h>

#include <engine/shared/protocol.h>

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

class CGameContext;
struct sqlite3;

class CStealTeeAntiBot
{
	struct SJoinSample
	{
		int m_ClientId = -1;
		int64_t m_Time = 0;
		NETADDR m_Addr = {};
		std::string m_Address;
		std::string m_Subnet;
		std::string m_Fingerprint;
		std::string m_NameShape;
		int m_NameSuspicion = 0;
		std::string m_NumberedNameKey;
		bool m_StrongFingerprint = false;
		bool m_Trusted = false;
	};

	struct SChatSample
	{
		int m_ClientId = -1;
		int64_t m_Time = 0;
		NETADDR m_Addr = {};
		std::string m_Address;
		std::string m_MessageHash;
		std::string m_PatternHash;
		int m_ContentSuspicion = 0;
		int m_MessageLength = 0;
		bool m_Trusted = false;
	};

	struct SClientState
	{
		bool m_Active = false;
		bool m_Trusted = false;
		bool m_DnsblHandled = false;
		bool m_StrongFingerprint = false;
		bool m_Quarantined = false;
		bool m_GuardChecked = false;
		int m_NameSuspicion = 0;
		int m_RiskScore = 0;
		int m_InputChanges = 0;
		int m_AimChanges = 0;
		int m_ActionMask = 0;
		int m_NameChanges = 0;
		int m_SuspiciousChatMessages = 0;
		int m_RepeatedPatternMessages = 0;
		int m_RepeatedExactMessages = 0;
		int m_LastTargetX = 0;
		int m_LastTargetY = 0;
		int64_t m_EnterTime = 0;
		int64_t m_LastIdentityCheck = 0;
		int64_t m_LastRiskDecay = 0;
		uint64_t m_LastInputSignature = 0;
		NETADDR m_Addr = {};
		std::string m_Address;
		std::string m_Fingerprint;
		std::string m_Name;
		std::string m_LastChatHash;
		std::string m_LastChatPattern;
		std::deque<int64_t> m_vChatTimes;
		std::deque<int64_t> m_vCommandTimes;
	};

	CGameContext *m_pGameContext = nullptr;
	sqlite3 *m_pDatabase = nullptr;
	std::deque<SJoinSample> m_vJoinSamples;
	std::deque<SChatSample> m_vChatSamples;
	std::array<SClientState, MAX_CLIENTS> m_aClientStates;
	int64_t m_NextMaintenanceTime = 0;
	int64_t m_NextCleanupTime = 0;
	int64_t m_AttackUntil = 0;
	int m_LastGlobalJoinCount = 0;
	int m_LastGlobalDistinctAddresses = 0;
	int m_LastSlowJoinCount = 0;
	int m_LastSlowDistinctAddresses = 0;
	int m_QuarantineEvents = 0;

	bool IsExempt(int ClientId) const;
	bool IsPrivileged(int ClientId) const;
	bool IsActiveSampleClient(int ClientId, const NETADDR &Addr) const;
	bool IsTrustedAddress(const std::string &Address, int64_t Now) const;
	void MarkTrustedAddress(const std::string &Address, int64_t Now, const char *pReason);
	int NameSuspicion(const char *pName, std::string *pNumberedNameKey = nullptr) const;
	std::string BuildFingerprint(int ClientId, bool *pStrong) const;
	static std::string BuildNameShape(const char *pName);
	static std::string AddressString(const NETADDR &Addr);
	static std::string AddressSubnet(const NETADDR &Addr);
	static std::string NormalizeChatMessage(const char *pMessage);
	static std::string BuildChatPattern(const char *pMessage, int *pContentSuspicion, int *pMessageLength);
	static std::string HashText(const std::string &Text);
	void PruneJoinSamples(int64_t Now);
	void PruneChatSamples(int64_t Now);
	void PruneClientActivity(SClientState &State, int64_t Now) const;
	bool OpenSharedDatabase();
	void CloseSharedDatabase();
	void RecordSharedJoin(const SJoinSample &Sample);
	void RecordSharedChat(const SChatSample &Sample);
	int SharedJoinCount(int64_t Since, const char *pColumn, const std::string &Value, int *pDistinctAddresses = nullptr) const;
	int SharedJoinPairCount(int64_t Since, const std::string &Fingerprint, const std::string &NameShape, int *pDistinctAddresses = nullptr) const;
	int SharedChatCount(int64_t Since, const std::string &Hash, bool Pattern, int *pDistinctAddresses = nullptr) const;
	std::vector<std::string> SharedJoinAddresses(int64_t Since, const char *pColumn, const std::string &Value, bool UntrustedOnly) const;
	std::vector<std::string> SharedJoinPairAddresses(int64_t Since, const std::string &Fingerprint, const std::string &NameShape, bool UntrustedOnly) const;
	std::vector<std::string> SharedChatAddresses(int64_t Since, const std::string &Hash, bool Pattern, bool UntrustedOnly) const;
	bool IsSharedBanned(const std::string &Address, int64_t Now) const;
	void AddSharedBans(const std::vector<std::string> &vAddresses, int64_t Now, const char *pReason);
	void ActivateAttackMode(int64_t Now, const char *pReason);
	void EnforceSharedBans(int64_t Now);
	void MaintainSharedState(int64_t Now);
	void BanAddresses(const std::vector<std::string> &vAddresses, const char *pReason);
	void BanClients(const std::vector<int> &vClientIds, const char *pReason);
	bool AddClientRisk(int ClientId, int Points, const char *pReason, int64_t Now);
	bool RefreshClientIdentity(int ClientId, int64_t Now);
	bool DetectJoinWave(const SJoinSample &Sample, int64_t Now);

public:
	~CStealTeeAntiBot();

	void Init(CGameContext *pGameContext);
	bool OnClientEnter(int ClientId);
	void OnClientDrop(int ClientId);
	void OnClientInput(int ClientId, int Direction, int TargetX, int TargetY, int Jump, int Fire, int Hook);
	void OnTick();
	bool OnChat(int ClientId, const char *pMessage);
	bool UnbanAddress(const char *pAddress, char *pCanonicalAddress, int CanonicalAddressSize);
	void PrintStatus() const;
};

#endif
