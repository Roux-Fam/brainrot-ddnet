#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H

#include "braintee_rarity.h"

#include <engine/shared/protocol.h>

#include <cstdint>

struct SBrainTeeDefinition
{
	char m_aId[64] = "";
	char m_aName[MAX_NAME_LENGTH] = "";
	char m_aSkin[MAX_SKIN_LENGTH] = "default";
	bool m_UseCustomColor = true;
	int m_ColorBody = 0;
	int m_ColorFeet = 0;
	EBrainTeeRarity m_Rarity = EBrainTeeRarity::COMMON;
	int m_Cost = 0;
	int m_IncomePerSecond = 0;
	int m_RainbowChance = 0;
	bool m_HardSpawn = false;
	uint64_t m_ExtraDataHash = 0;

	int EffectiveCost(bool IsRainbow) const { return IsRainbow ? m_Cost * 5 : m_Cost; }
	int EffectiveIncome(bool IsRainbow) const { return IsRainbow ? m_IncomePerSecond * 5 : m_IncomePerSecond; }
};

#endif
