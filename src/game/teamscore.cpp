/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#include "teamscore.h"

#include <base/dbg.h>

#include <engine/shared/config.h>

static bool IsBrainTeeClient(int ClientId)
{
	return ClientId >= SERVER_MAX_CLIENTS && ClientId < MAX_CLIENTS;
}

CTeamsCore::CTeamsCore()
{
	Reset();
}

bool CTeamsCore::SameTeam(int ClientId1, int ClientId2) const
{
	return m_aTeam[ClientId1] == TEAM_SUPER || m_aTeam[ClientId2] == TEAM_SUPER || m_aTeam[ClientId1] == m_aTeam[ClientId2];
}

int CTeamsCore::Team(int ClientId) const
{
	return m_aTeam[ClientId];
}

void CTeamsCore::Team(int ClientId, int Team)
{
	dbg_assert(Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS, "Invalid Team: %d", Team);
	m_aTeam[ClientId] = Team;
}

bool CTeamsCore::CanHook(int HookerId, int TargetId) const
{
	// A braintee owned by someone else cannot be hooked (hook flies through).
	if(IsBrainTeeClient(TargetId) && m_aBrainTeeOwner[TargetId] >= 0 && m_aBrainTeeOwner[TargetId] != HookerId)
		return false;
	// A player that owns a braintee may only hook braintees that are their own.
	if(HookerId >= 0 && HookerId < MAX_CLIENTS && m_aOwnedBrainTee[HookerId] >= 0 && IsBrainTeeClient(TargetId))
		return TargetId == m_aOwnedBrainTee[HookerId];
	return true;
}

void CTeamsCore::SetBrainTeeOwner(int BrainTeeId, int OwnerClientId)
{
	if(BrainTeeId < 0 || BrainTeeId >= MAX_CLIENTS)
		return;

	const int OldOwner = m_aBrainTeeOwner[BrainTeeId];
	if(OldOwner >= 0 && OldOwner < MAX_CLIENTS && m_aOwnedBrainTee[OldOwner] == BrainTeeId)
		m_aOwnedBrainTee[OldOwner] = -1;

	m_aBrainTeeOwner[BrainTeeId] = OwnerClientId;
	if(OwnerClientId >= 0 && OwnerClientId < MAX_CLIENTS)
		m_aOwnedBrainTee[OwnerClientId] = BrainTeeId;
}

int CTeamsCore::BrainTeeOwner(int BrainTeeId) const
{
	if(BrainTeeId < 0 || BrainTeeId >= MAX_CLIENTS)
		return -1;
	return m_aBrainTeeOwner[BrainTeeId];
}

int CTeamsCore::OwnedBrainTee(int OwnerClientId) const
{
	if(OwnerClientId < 0 || OwnerClientId >= MAX_CLIENTS)
		return -1;
	return m_aOwnedBrainTee[OwnerClientId];
}

bool CTeamsCore::CanKeepHook(int ClientId1, int ClientId2) const
{
	if(ClientId1 == ClientId2)
		return true;
	if(!CanHook(ClientId1, ClientId2))
		return false;
	if(IsBrainTeeClient(ClientId1) != IsBrainTeeClient(ClientId2))
		return true;
	if(m_aTeam[ClientId1] == (m_IsDDRace16 ? VANILLA_TEAM_SUPER : TEAM_SUPER) || m_aTeam[ClientId2] == (m_IsDDRace16 ? VANILLA_TEAM_SUPER : TEAM_SUPER))
		return true;
	return m_aTeam[ClientId1] == m_aTeam[ClientId2];
}

bool CTeamsCore::CanCollide(int ClientId1, int ClientId2) const
{
	if(ClientId1 == ClientId2)
		return true;
	if(IsBrainTeeClient(ClientId1) != IsBrainTeeClient(ClientId2))
	{
		const int BrainTeeId = IsBrainTeeClient(ClientId1) ? ClientId1 : ClientId2;
		const int HumanId = IsBrainTeeClient(ClientId1) ? ClientId2 : ClientId1;
		const int Owner = m_aBrainTeeOwner[BrainTeeId];
		if(Owner >= 0)
			return Owner == HumanId;
		return true;
	}
	if(m_aTeam[ClientId1] == (m_IsDDRace16 ? VANILLA_TEAM_SUPER : TEAM_SUPER) || m_aTeam[ClientId2] == (m_IsDDRace16 ? VANILLA_TEAM_SUPER : TEAM_SUPER))
		return true;
	if(m_aIsSolo[ClientId1] || m_aIsSolo[ClientId2])
		return false;
	return m_aTeam[ClientId1] == m_aTeam[ClientId2];
}

void CTeamsCore::Reset()
{
	m_IsDDRace16 = false;

	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		if(g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO)
			m_aTeam[i] = i;
		else
			m_aTeam[i] = TEAM_FLOCK;
		m_aIsSolo[i] = false;
		m_aBrainTeeOwner[i] = -1;
		m_aOwnedBrainTee[i] = -1;
	}
}

void CTeamsCore::SetSolo(int ClientId, bool Value)
{
	dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS, "Invalid client id");
	m_aIsSolo[ClientId] = Value;
}

bool CTeamsCore::GetSolo(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	return m_aIsSolo[ClientId];
}
