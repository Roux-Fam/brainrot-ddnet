#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_MOUNT_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_MOUNT_H

#include "braintee_definition.h"

class CBrainTeeEntity;
class CCharacter;

struct SBrainTeeMountState
{
	int m_CarrierClientId = -1;
	int m_DefinitionIndex = -1;
	SBrainTeeDefinition m_Definition;
	bool m_Active = false;
};

class CBrainTeeMount
{
public:
	static vec2 HeadOffset();

	bool TryMount(CCharacter *pCarrier, CBrainTeeEntity *pBrainTee);
	void Dismount(int ClientId);
	void Tick(class CBrainTeeManager &Manager);
	void Snap(class CBrainTeeManager &Manager, int SnappingClient);

	SBrainTeeMountState *Get(int ClientId);
	const SBrainTeeMountState *Get(int ClientId) const;

private:
	SBrainTeeMountState m_aMounts[MAX_CLIENTS];
};

#endif
