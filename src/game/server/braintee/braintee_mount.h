#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_MOUNT_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_MOUNT_H

#include "braintee_definition.h"

#include <base/vmath.h>
#include <engine/shared/protocol.h>

class CBrainTeeEntity;
class CCharacter;

struct SBrainTeeMountState
{
	int m_CarrierClientId = -1;
	int m_DefinitionIndex = -1;
	int m_VirtualClientId = -1;
	SBrainTeeDefinition m_Definition;
	EBrainTeeMutation m_Mutation = EBrainTeeMutation::NONE;
	bool m_Purchased = false;
	bool m_Active = false;
	bool m_IsStolen = false;
	char m_aBrainTeeOwnerLogin[64] = "";
	int m_OriginalBaseId = -1;
	int m_OriginalSlotIndex = -1;
	int64_t m_StoredBalance = 0;
	int m_DropHammerHits = 0;
	int m_LastDropHammerTick = -1;
};

class CBrainTeeMount
{
public:
	bool TryMount(CCharacter *pCarrier, CBrainTeeEntity *pBrainTee, bool Stolen = false);
	void Dismount(class CBrainTeeManager &Manager, int ClientId, bool ReleaseVirtualClientId = true);
	void ClearAll();
	void Tick(class CBrainTeeManager &Manager);
	void Snap(class CBrainTeeManager &Manager, int SnappingClient);

	SBrainTeeMountState *Get(int ClientId);
	const SBrainTeeMountState *Get(int ClientId) const;

private:
	SBrainTeeMountState m_aMounts[MAX_CLIENTS];
};

#endif
