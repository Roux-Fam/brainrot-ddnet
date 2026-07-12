#include "braintee_account.h"

#include "braintee_debug.h"

#include <engine/external/json-parser/json.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <base/hash.h>
#include <base/io.h>
#include <base/log.h>
#include <base/str.h>

#include <algorithm>

static const char *ACCOUNT_FILE = "braintee_accounts.json";

void CBrainTeeAccountManager::Init(IStorage *pStorage)
{
	m_pStorage = pStorage;
	LoadFromDisk();
}

void CBrainTeeAccountManager::HashPassword(const char *pPassword, char *pOut, int OutSize) const
{
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%sbraintee_salt", pPassword);
	const SHA256_DIGEST Digest = sha256(aBuf, str_length(aBuf));
	sha256_str(Digest, pOut, OutSize);
}

bool CBrainTeeAccountManager::LoadFromDisk()
{
	BrainTeeDbg("LoadFromDisk: begin");
	m_Accounts.clear();
	m_ClientLogins.clear();
	if(!m_pStorage)
	{
		BrainTeeDbg("LoadFromDisk: no storage");
		return false;
	}

	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!m_pStorage->ReadFile(ACCOUNT_FILE, IStorage::TYPE_SAVE_OR_ABSOLUTE, &pFileData, &FileSize))
	{
		BrainTeeDbg("LoadFromDisk: no file '%s', starting empty", ACCOUNT_FILE);
		return true;
	}

	BrainTeeDbg("LoadFromDisk: read %u bytes from '%s'", FileSize, ACCOUNT_FILE);

	json_settings JsonSettings{};
	char aError[256];
	json_value *pRoot = JsonParseEx(&JsonSettings, (const json_char *)pFileData, FileSize, aError);
	free(pFileData);
	if(!pRoot || pRoot->type != json_object)
	{
		if(pRoot)
			json_value_free(pRoot);
		log_error("braintee", "failed to parse '%s': %s", ACCOUNT_FILE, aError[0] ? aError : "invalid json");
		return false;
	}

	const json_value *pAccounts = json_object_get(pRoot, "accounts");
	if(pAccounts && pAccounts->type == json_array)
	{
		for(int i = 0; i < json_array_length(pAccounts); i++)
		{
			const json_value *pObj = json_array_get(pAccounts, i);
			if(!pObj || pObj->type != json_object)
				continue;

			SBrainTeeAccount Acc;
			const json_value *pLogin = json_object_get(pObj, "login");
			const json_value *pHash = json_object_get(pObj, "password_hash");
			if(!pLogin || pLogin->type != json_string)
				continue;
			str_copy(Acc.m_aLogin, json_string_get(pLogin));
			if(pHash && pHash->type == json_string)
				str_copy(Acc.m_aPasswordHash, json_string_get(pHash));

			const json_value *pBalance = json_object_get(pObj, "balance");
			if(pBalance && pBalance->type == json_integer)
				Acc.m_Balance = (int)json_int_get(pBalance);

			const json_value *pBaseId = json_object_get(pObj, "base_id");
			if(pBaseId && pBaseId->type == json_integer)
				Acc.m_BaseId = (int)json_int_get(pBaseId);

			const json_value *pOwnsBase = json_object_get(pObj, "owns_base");
			if(pOwnsBase && (pOwnsBase->type == json_boolean || pOwnsBase->type == json_integer))
				Acc.m_OwnsBase = json_boolean_get(pOwnsBase);
			else if(Acc.m_BaseId >= 0)
				Acc.m_OwnsBase = true;

			const json_value *pRespawn = json_object_get(pObj, "respawn_mode");
			if(pRespawn && pRespawn->type == json_integer)
				Acc.m_RespawnMode = (int)json_int_get(pRespawn);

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

			const json_value *pBrainTees = json_object_get(pObj, "braintees");
			if(pBrainTees && pBrainTees->type == json_array)
			{
				for(int b = 0; b < json_array_length(pBrainTees); b++)
				{
					const json_value *pSlot = json_array_get(pBrainTees, b);
					if(!pSlot || pSlot->type != json_object)
						continue;

					SBrainTeeSavedSlot Saved;
					const json_value *pId = json_object_get(pSlot, "id");
					if(pId && pId->type == json_string)
						str_copy(Saved.m_aDefinitionId, json_string_get(pId));

					const json_value *pSlotIndex = json_object_get(pSlot, "slot");
					if(pSlotIndex && pSlotIndex->type == json_integer)
						Saved.m_SlotIndex = (int)json_int_get(pSlotIndex);

					const json_value *pPurchased = json_object_get(pSlot, "purchased");
					if(pPurchased && (pPurchased->type == json_boolean || pPurchased->type == json_integer))
						Saved.m_Purchased = json_boolean_get(pPurchased);

					const json_value *pRainbow = json_object_get(pSlot, "rainbow");
					if(pRainbow && (pRainbow->type == json_boolean || pRainbow->type == json_integer))
						Saved.m_IsRainbow = json_boolean_get(pRainbow);

					const json_value *pStored = json_object_get(pSlot, "stored");
					if(pStored && pStored->type == json_integer)
						Saved.m_StoredBalance = (int)json_int_get(pStored);

					if(Saved.m_aDefinitionId[0] && Saved.m_SlotIndex >= 0)
						Acc.m_SavedBaseBrainTees.push_back(Saved);
				}
			}

			Acc.m_SessionClientId = -1;
			m_Accounts[Acc.m_aLogin] = Acc;
			BrainTeeDbg("LoadFromDisk: account '%s' base_id=%d owns_base=%d braintees=%d balance=%d",
				Acc.m_aLogin, Acc.m_BaseId, Acc.m_OwnsBase ? 1 : 0, (int)Acc.m_SavedBaseBrainTees.size(), Acc.m_Balance);
		}
	}

	json_value_free(pRoot);

	for(auto &Entry : m_Accounts)
	{
		SBrainTeeAccount &Acc = Entry.second;
		if(Acc.m_aTeamLeaderLogin[0])
			continue;
		for(const auto &OwnerEntry : m_Accounts)
		{
			const SBrainTeeAccount &Owner = OwnerEntry.second;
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
	BrainTeeDbg("LoadFromDisk: done (%d accounts)", (int)m_Accounts.size());
	return true;
}

bool CBrainTeeAccountManager::SaveToDisk() const
{
	BrainTeeDbg("SaveToDisk: begin (%d accounts)", (int)m_Accounts.size());
	if(!m_pStorage)
	{
		BrainTeeDbg("SaveToDisk: FAIL no storage");
		return false;
	}

	IOHANDLE File = m_pStorage->OpenFile(ACCOUNT_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
	{
		BrainTeeDbg("SaveToDisk: FAIL open '%s'", ACCOUNT_FILE);
		return false;
	}

	static const char aHeader[] = "{\n  \"accounts\": [\n";
	io_write(File, aHeader, str_length(aHeader));

	bool First = true;
	for(const auto &Entry : m_Accounts)
	{
		const SBrainTeeAccount &Acc = Entry.second;
		char aBuf[1024];
		str_format(aBuf, sizeof(aBuf),
			"%s    {\"login\":\"%s\",\"password_hash\":\"%s\",\"balance\":%d,\"base_id\":%d,\"owns_base\":%s,\"respawn_mode\":%d,\"team_leader\":\"%s\",\"members\":[",
			First ? "" : ",\n", Acc.m_aLogin, Acc.m_aPasswordHash, Acc.m_Balance, Acc.m_BaseId, Acc.m_OwnsBase ? "true" : "false", Acc.m_RespawnMode, Acc.m_aTeamLeaderLogin);
		io_write(File, aBuf, str_length(aBuf));
		First = false;

		for(size_t m = 0; m < Acc.m_Members.size(); m++)
		{
			char aMember[128];
			str_format(aMember, sizeof(aMember), "%s\"%s\"", m == 0 ? "" : ",", Acc.m_Members[m].c_str());
			io_write(File, aMember, str_length(aMember));
		}

		static const char aBrainTeeHeader[] = "],\"braintees\":[";
		io_write(File, aBrainTeeHeader, str_length(aBrainTeeHeader));

		for(size_t b = 0; b < Acc.m_SavedBaseBrainTees.size(); b++)
		{
			const SBrainTeeSavedSlot &Slot = Acc.m_SavedBaseBrainTees[b];
			char aSlot[256];
			str_format(aSlot, sizeof(aSlot),
				"%s{\"id\":\"%s\",\"slot\":%d,\"purchased\":%s,\"rainbow\":%s,\"stored\":%d}",
				b == 0 ? "" : ",", Slot.m_aDefinitionId, Slot.m_SlotIndex, Slot.m_Purchased ? "true" : "false",
				Slot.m_IsRainbow ? "true" : "false", Slot.m_StoredBalance);
			io_write(File, aSlot, str_length(aSlot));
		}

		static const char aAccountEnd[] = "]}";
		io_write(File, aAccountEnd, str_length(aAccountEnd));
	}

	static const char aFooter[] = "\n  ]\n}\n";
	io_write(File, aFooter, str_length(aFooter));
	io_close(File);
	BrainTeeDbg("SaveToDisk: done -> '%s'", ACCOUNT_FILE);
	return true;
}

bool CBrainTeeAccountManager::Register(const char *pLogin, const char *pPassword, std::string &ErrorOut)
{
	if(!pLogin || str_length(pLogin) < 3)
	{
		ErrorOut = "Login must be at least 3 characters";
		return false;
	}
	if(!pPassword || str_length(pPassword) < 4)
	{
		ErrorOut = "Password must be at least 4 characters";
		return false;
	}
	if(m_Accounts.find(pLogin) != m_Accounts.end())
	{
		ErrorOut = "Login already exists";
		return false;
	}

	SBrainTeeAccount Acc;
	str_copy(Acc.m_aLogin, pLogin);
	HashPassword(pPassword, Acc.m_aPasswordHash, sizeof(Acc.m_aPasswordHash));
	Acc.m_Balance = 0;
	Acc.m_BaseId = -1;
	Acc.m_RespawnMode = 0;
	Acc.m_SessionClientId = -1;
	m_Accounts[pLogin] = Acc;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::Login(int ClientId, const char *pLogin, const char *pPassword, std::string &ErrorOut)
{
	auto It = m_Accounts.find(pLogin);
	if(It == m_Accounts.end())
	{
		ErrorOut = "Account not found";
		return false;
	}

	char aHash[128];
	HashPassword(pPassword, aHash, sizeof(aHash));
	if(str_comp(It->second.m_aPasswordHash, aHash) != 0)
	{
		ErrorOut = "Wrong password";
		return false;
	}

	if(It->second.m_SessionClientId >= 0 && It->second.m_SessionClientId != ClientId)
		It->second.m_SessionClientId = -1;

	It->second.m_SessionClientId = ClientId;
	m_ClientLogins[ClientId] = pLogin;
	SaveToDisk();
	return true;
}

void CBrainTeeAccountManager::Logout(int ClientId)
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return;

	auto AccIt = m_Accounts.find(It->second);
	if(AccIt != m_Accounts.end())
		AccIt->second.m_SessionClientId = -1;

	m_ClientLogins.erase(It);
}

void CBrainTeeAccountManager::OnDisconnect(int ClientId)
{
	Logout(ClientId);
	ClearInvitesForClient(ClientId);
}

const SBrainTeeAccount *CBrainTeeAccountManager::GetByClient(int ClientId) const
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return nullptr;
	return GetByLogin(It->second.c_str());
}

SBrainTeeAccount *CBrainTeeAccountManager::GetByClient(int ClientId)
{
	auto It = m_ClientLogins.find(ClientId);
	if(It == m_ClientLogins.end())
		return nullptr;
	return GetByLogin(It->second.c_str());
}

const SBrainTeeAccount *CBrainTeeAccountManager::GetByLogin(const char *pLogin) const
{
	if(!pLogin)
		return nullptr;
	auto It = m_Accounts.find(pLogin);
	return It == m_Accounts.end() ? nullptr : &It->second;
}

SBrainTeeAccount *CBrainTeeAccountManager::GetByLogin(const char *pLogin)
{
	if(!pLogin)
		return nullptr;
	auto It = m_Accounts.find(pLogin);
	return It == m_Accounts.end() ? nullptr : &It->second;
}

bool CBrainTeeAccountManager::IsLoggedIn(int ClientId) const
{
	return GetByClient(ClientId) != nullptr;
}

int CBrainTeeAccountManager::Balance(int ClientId) const
{
	const SBrainTeeAccount *pAcc = GetByClient(ClientId);
	return pAcc ? pAcc->m_Balance : 0;
}

bool CBrainTeeAccountManager::AddBalance(const char *pLogin, int Amount)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_Balance += Amount;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::Transfer(const char *pFromLogin, const char *pToLogin, int Amount, std::string &ErrorOut)
{
	if(Amount <= 0)
	{
		ErrorOut = "Amount must be positive";
		return false;
	}
	SBrainTeeAccount *pFrom = GetByLogin(pFromLogin);
	SBrainTeeAccount *pTo = GetByLogin(pToLogin);
	if(!pFrom || !pTo)
	{
		ErrorOut = "Account not found";
		return false;
	}
	if(pFrom->m_Balance < Amount)
	{
		ErrorOut = "Not enough money";
		return false;
	}
	pFrom->m_Balance -= Amount;
	pTo->m_Balance += Amount;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetBase(const char *pLogin, int BaseId)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseId = BaseId;
	pAcc->m_OwnsBase = BaseId >= 0;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::ClearBaseOwnership(const char *pLogin)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_BaseId = -1;
	pAcc->m_OwnsBase = false;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SetSavedBaseBrainTees(const char *pLogin, const std::vector<SBrainTeeSavedSlot> &Slots)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_SavedBaseBrainTees = Slots;
	SaveToDisk();
	return true;
}

const std::vector<SBrainTeeSavedSlot> *CBrainTeeAccountManager::GetSavedBaseBrainTees(const char *pLogin) const
{
	const SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return nullptr;
	return &pAcc->m_SavedBaseBrainTees;
}

bool CBrainTeeAccountManager::SetRespawnMode(const char *pLogin, int Mode)
{
	SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc)
		return false;
	pAcc->m_RespawnMode = Mode;
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::AddTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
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
	if(pMember->m_aTeamLeaderLogin[0])
	{
		ErrorOut = "That player is already in a team";
		return false;
	}
	for(const std::string &Member : pOwner->m_Members)
	{
		if(Member == pMemberLogin)
			return true;
	}
	pOwner->m_Members.emplace_back(pMemberLogin);
	str_copy(pMember->m_aTeamLeaderLogin, pOwnerLogin);
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::SendTeamInvite(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	const SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	const SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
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
	if(pMember->m_aTeamLeaderLogin[0])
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

	for(const SBrainTeeTeamInvite &Invite : m_PendingInvites[MemberClientId])
	{
		if(str_comp(Invite.m_aFromLogin, pOwnerLogin) == 0)
			return true;
	}

	SBrainTeeTeamInvite Invite;
	str_copy(Invite.m_aFromLogin, pOwnerLogin);
	m_PendingInvites[MemberClientId].push_back(Invite);
	return true;
}

bool CBrainTeeAccountManager::AcceptTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut)
{
	const SBrainTeeAccount *pMember = GetByClient(ClientId);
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

	const char *pOwnerLogin = It->second[InviteIndex].m_aFromLogin;
	It->second.erase(It->second.begin() + InviteIndex);
	if(It->second.empty())
		m_PendingInvites.erase(It);

	return AddTeamMember(pOwnerLogin, pMember->m_aLogin, ErrorOut);
}

bool CBrainTeeAccountManager::DeclineTeamInvite(int ClientId, const char *pFromLogin, std::string &ErrorOut)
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

bool CBrainTeeAccountManager::RemoveTeamMember(const char *pOwnerLogin, const char *pMemberLogin, std::string &ErrorOut)
{
	SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pOwner || !pMember)
	{
		ErrorOut = "Account not found";
		return false;
	}

	bool Found = false;
	for(auto MemberIt = pOwner->m_Members.begin(); MemberIt != pOwner->m_Members.end(); ++MemberIt)
	{
		if(*MemberIt == pMemberLogin)
		{
			pOwner->m_Members.erase(MemberIt);
			Found = true;
			break;
		}
	}
	if(!Found)
	{
		ErrorOut = "That player is not in your team";
		return false;
	}

	if(str_comp(pMember->m_aTeamLeaderLogin, pOwnerLogin) == 0)
		pMember->m_aTeamLeaderLogin[0] = '\0';
	SaveToDisk();
	return true;
}

bool CBrainTeeAccountManager::LeaveTeam(const char *pMemberLogin, std::string &ErrorOut)
{
	SBrainTeeAccount *pMember = GetByLogin(pMemberLogin);
	if(!pMember || !pMember->m_aTeamLeaderLogin[0])
	{
		ErrorOut = "You are not in a team";
		return false;
	}
	return RemoveTeamMember(pMember->m_aTeamLeaderLogin, pMemberLogin, ErrorOut);
}

bool CBrainTeeAccountManager::IsTeammateOf(const char *pOwnerLogin, const char *pMemberLogin) const
{
	if(!pOwnerLogin || !pMemberLogin || !pOwnerLogin[0] || !pMemberLogin[0])
		return false;
	if(str_comp(pOwnerLogin, pMemberLogin) == 0)
		return true;
	return IsTeamMember(pOwnerLogin, pMemberLogin);
}

bool CBrainTeeAccountManager::AreTeammates(const char *pLoginA, const char *pLoginB) const
{
	if(!pLoginA || !pLoginB || !pLoginA[0] || !pLoginB[0])
		return false;
	if(str_comp(pLoginA, pLoginB) == 0)
		return true;
	if(IsTeammateOf(pLoginA, pLoginB) || IsTeammateOf(pLoginB, pLoginA))
		return true;

	const SBrainTeeAccount *pA = GetByLogin(pLoginA);
	const SBrainTeeAccount *pB = GetByLogin(pLoginB);
	if(!pA || !pB)
		return false;

	if(pA->m_aTeamLeaderLogin[0] && pB->m_aTeamLeaderLogin[0] &&
		str_comp(pA->m_aTeamLeaderLogin, pB->m_aTeamLeaderLogin) == 0)
		return true;

	return false;
}

int CBrainTeeAccountManager::FindClientByLogin(const char *pLogin) const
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

void CBrainTeeAccountManager::ClearInvitesForClient(int ClientId)
{
	m_PendingInvites.erase(ClientId);
	for(auto &Entry : m_PendingInvites)
	{
		auto &Invites = Entry.second;
		for(auto InviteIt = Invites.begin(); InviteIt != Invites.end();)
		{
			const SBrainTeeAccount *pOwner = GetByLogin(InviteIt->m_aFromLogin);
			if(!pOwner || pOwner->m_SessionClientId == ClientId)
				InviteIt = Invites.erase(InviteIt);
			else
				++InviteIt;
		}
	}
}

bool CBrainTeeAccountManager::IsTeamMember(const char *pOwnerLogin, const char *pMemberLogin) const
{
	const SBrainTeeAccount *pOwner = GetByLogin(pOwnerLogin);
	if(!pOwner)
		return false;
	for(const std::string &Member : pOwner->m_Members)
	{
		if(Member == pMemberLogin)
			return true;
	}
	return false;
}

bool CBrainTeeAccountManager::CanAccessBase(const char *pLogin, int BaseId) const
{
	const SBrainTeeAccount *pAcc = GetByLogin(pLogin);
	if(!pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId != BaseId)
		return false;
	return true;
}
