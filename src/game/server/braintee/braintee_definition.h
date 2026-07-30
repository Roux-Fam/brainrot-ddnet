#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DEFINITION_H

#include "braintee_rarity.h"

#include <engine/shared/protocol.h>

#include <cstdint>
#include <limits>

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
	int64_t m_Cost = 0;
	int64_t m_IncomePerSecond = 0;
	int m_SpawnChancePercent = 100;
	bool m_HardSpawn = false;
	uint64_t m_ExtraDataHash = 0;

	static int64_t MultiplyClamped(int64_t Value, int Multiplier)
	{
		if(Value <= 0 || Multiplier <= 0)
			return 0;
		if(Value > std::numeric_limits<int64_t>::max() / Multiplier)
			return std::numeric_limits<int64_t>::max();
		return Value * Multiplier;
	}

	int64_t EffectiveCost(EBrainTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EBrainTeeMutation::RAINBOW: return MultiplyClamped(m_Cost, 5);
		case EBrainTeeMutation::RADIATION: return MultiplyClamped(m_Cost, 2);
		case EBrainTeeMutation::FIRE: return m_Cost;
		case EBrainTeeMutation::NONE:
		default: return m_Cost;
		}
	}

	int64_t EffectiveIncome(EBrainTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EBrainTeeMutation::RAINBOW: return MultiplyClamped(m_IncomePerSecond, 5);
		case EBrainTeeMutation::RADIATION: return MultiplyClamped(m_IncomePerSecond, 5);
		case EBrainTeeMutation::FIRE: return MultiplyClamped(m_IncomePerSecond, 3);
		case EBrainTeeMutation::NONE:
		default: return m_IncomePerSecond;
		}
	}
};

#endif
