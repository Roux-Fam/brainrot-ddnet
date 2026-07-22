#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H

#include "braintee_rarity.h"

#include <engine/shared/protocol.h>

#include <cstdint>

static constexpr int BRAINTEE_NAME_LENGTH = 512;

enum class EBrainTeeMutation
{
	NONE = 0,
	RAINBOW,
	RADIATION,
	FIRE,
};

struct SBrainTeeDefinition
{
	char m_aId[64] = "";
	char m_aName[BRAINTEE_NAME_LENGTH] = "";
	char m_aSkin[MAX_SKIN_LENGTH] = "default";
	bool m_UseCustomColor = true;
	int m_ColorBody = 0;
	int m_ColorFeet = 0;
	EBrainTeeRarity m_Rarity = EBrainTeeRarity::COMMON;
	int m_Cost = 0;
	int m_IncomePerSecond = 0;
	int m_SpawnChancePercent = 100;
	bool m_HardSpawn = false;
	uint64_t m_ExtraDataHash = 0;

	int EffectiveCost(EBrainTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EBrainTeeMutation::RAINBOW: return m_Cost * 5;
		case EBrainTeeMutation::RADIATION: return m_Cost * 2;
		case EBrainTeeMutation::FIRE: return m_Cost;
		case EBrainTeeMutation::NONE:
		default: return m_Cost;
		}
	}

	int EffectiveIncome(EBrainTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EBrainTeeMutation::RAINBOW: return m_IncomePerSecond * 5;
		case EBrainTeeMutation::RADIATION: return m_IncomePerSecond * 5;
		case EBrainTeeMutation::FIRE: return m_IncomePerSecond * 3;
		case EBrainTeeMutation::NONE:
		default: return m_IncomePerSecond;
		}
	}
};

#endif
