#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H

#include "braintee_rarity.h"

#include <engine/shared/protocol.h>

#include <cstdint>

struct SBrainTeeDefinition
{
	char m_aName[MAX_NAME_LENGTH] = "";
	char m_aSkin[MAX_SKIN_LENGTH] = "default";
	bool m_UseCustomColor = false;
	int m_ColorBody = 0;
	int m_ColorFeet = 0;
	char m_aClan[MAX_CLAN_LENGTH] = "";
	EBrainTeeRarity m_Rarity = EBrainTeeRarity::COMMON;
	int m_Tier = 1;
	uint64_t m_ExtraDataHash = 0;
};

#endif
