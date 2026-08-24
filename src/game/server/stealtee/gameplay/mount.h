#ifndef GAME_SERVER_STEALTEE_GAMEPLAY_MOUNT_H
#define GAME_SERVER_STEALTEE_GAMEPLAY_MOUNT_H

#include <game/server/stealtee/core/definition.h>

#include <base/vmath.h>
#include <engine/shared/protocol.h>

class CStealTeeEntity;
class CCharacter;

struct SStealTeeMountState
{
	int m_CarrierClientId = -1;
	int m_DefinitionIndex = -1;
	int m_VirtualClientId = -1;
	SStealTeeDefinition m_Definition;
	EStealTeeMutation m_Mutation = EStealTeeMutation::NONE;
	bool m_Purchased = false;
	bool m_Active = false;
	bool m_IsStolen = false;
	char m_aStealTeeOwnerLogin[64] = "";
	int m_OriginalBaseId = -1;
	int m_OriginalSlotIndex = -1;
	int64_t m_StoredBalance = 0;
	int m_DropHammerHits = 0;
	int m_LastDropHammerTick = -1;
};

class CStealTeeMount
{
public:
	bool TryMount(CCharacter *pCarrier, CStealTeeEntity *pStealTee, bool Stolen = false);
	void Dismount(class CStealTeeManager &Manager, int ClientId, bool ReleaseVirtualClientId = true);
	void ClearAll();
	void Tick(class CStealTeeManager &Manager);
	void Snap(class CStealTeeManager &Manager, int SnappingClient);

	SStealTeeMountState *Get(int ClientId);
	const SStealTeeMountState *Get(int ClientId) const;

private:
	SStealTeeMountState m_aMounts[MAX_CLIENTS];
};

#endif
