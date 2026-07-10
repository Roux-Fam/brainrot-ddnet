#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_ENTITY_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_ENTITY_H

#include "braintee_definition.h"

#include <game/gamecore.h>
#include <game/server/entity.h>

class CBrainTeeEntity : public CEntity
{
	SBrainTeeDefinition m_Definition;
	int m_DefinitionIndex;
	CCharacterCore m_Core;
	bool m_Mounted;
	int m_CarrierClientId;

	void SettleOnGround();

public:
	CBrainTeeEntity(CGameWorld *pGameWorld, vec2 Pos, const SBrainTeeDefinition &Definition, int DefinitionIndex);

	const SBrainTeeDefinition &Definition() const { return m_Definition; }
	int DefinitionIndex() const { return m_DefinitionIndex; }

	bool IsMounted() const { return m_Mounted; }
	int CarrierClientId() const { return m_CarrierClientId; }

	void SetMounted(int CarrierClientId, vec2 Pos);
	void ClearMount();

	void Reset() override;
	void Tick() override;
	void Snap(int SnappingClient) override;
};

#endif
