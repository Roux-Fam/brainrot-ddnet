#include "braintee_mount.h"

#include "braintee_entity.h"
#include "braintee_manager.h"

#include <game/server/entities/character.h>
#include <game/server/player.h>

vec2 CBrainTeeMount::HeadOffset()
{
	return vec2(0.0f, -32.0f);
}

bool CBrainTeeMount::TryMount(CCharacter *pCarrier, CBrainTeeEntity *pBrainTee)
{
	if(!pCarrier || !pBrainTee || pBrainTee->IsMounted())
		return false;

	const int ClientId = pCarrier->GetPlayer()->GetCid();
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	if(m_aMounts[ClientId].m_Active)
		return false;

	m_aMounts[ClientId].m_Active = true;
	m_aMounts[ClientId].m_CarrierClientId = ClientId;
	m_aMounts[ClientId].m_DefinitionIndex = pBrainTee->DefinitionIndex();
	m_aMounts[ClientId].m_Definition = pBrainTee->Definition();

	pBrainTee->SetMounted(ClientId, pCarrier->m_Pos + HeadOffset());

	return true;
}

void CBrainTeeMount::Dismount(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;
	m_aMounts[ClientId] = SBrainTeeMountState();
}

void CBrainTeeMount::Tick(CBrainTeeManager &Manager)
{
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(!m_aMounts[i].m_Active)
			continue;

		CCharacter *pCarrier = Manager.GameServer()->GetPlayerChar(i);
		if(!pCarrier)
		{
			Dismount(i);
			continue;
		}

		Manager.UpdateMountedPosition(i, pCarrier->m_Pos + HeadOffset());
	}
}

void CBrainTeeMount::Snap(CBrainTeeManager &Manager, int SnappingClient)
{
	(void)Manager;
	(void)SnappingClient;
}

SBrainTeeMountState *CBrainTeeMount::Get(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	return m_aMounts[ClientId].m_Active ? &m_aMounts[ClientId] : nullptr;
}

const SBrainTeeMountState *CBrainTeeMount::Get(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	return m_aMounts[ClientId].m_Active ? &m_aMounts[ClientId] : nullptr;
}
