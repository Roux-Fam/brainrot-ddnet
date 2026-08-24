#ifndef GAME_SERVER_STEALTEE_CORE_DEFINITION_H
#define GAME_SERVER_STEALTEE_CORE_DEFINITION_H

#include <game/server/stealtee/core/rarity.h>

#include <engine/shared/protocol.h>

#include <cstdint>
#include <limits>

static constexpr int STEALTEE_NAME_LENGTH = 512;

enum class EStealTeeMutation
{
	NONE = 0,
	RAINBOW,
	RADIATION,
	FIRE,
};

struct SStealTeeDefinition
{
	char m_aId[64] = "";
	char m_aName[STEALTEE_NAME_LENGTH] = "";
	char m_aSkin[MAX_SKIN_LENGTH] = "default";
	bool m_UseCustomColor = true;
	int m_ColorBody = 0;
	int m_ColorFeet = 0;
	EStealTeeRarity m_Rarity = EStealTeeRarity::COMMON;
	int64_t m_Cost = 0;
	int64_t m_IncomePerSecond = 0;
	int m_ExperiencePerSecond = 0;
	int m_SpawnChancePercent = 100;
	int m_SpawnTier = 1;
	uint64_t m_ExtraDataHash = 0;

	static int64_t MultiplyClamped(int64_t Value, int Multiplier)
	{
		if(Value <= 0 || Multiplier <= 0)
			return 0;
		if(Value > std::numeric_limits<int64_t>::max() / Multiplier)
			return std::numeric_limits<int64_t>::max();
		return Value * Multiplier;
	}

	int64_t EffectiveCost(EStealTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EStealTeeMutation::RAINBOW: return MultiplyClamped(m_Cost, 5);
		case EStealTeeMutation::RADIATION: return MultiplyClamped(m_Cost, 2);
		case EStealTeeMutation::FIRE: return m_Cost;
		case EStealTeeMutation::NONE:
		default: return m_Cost;
		}
	}

	int64_t EffectiveIncome(EStealTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EStealTeeMutation::RAINBOW: return MultiplyClamped(m_IncomePerSecond, 5);
		case EStealTeeMutation::RADIATION: return MultiplyClamped(m_IncomePerSecond, 5);
		case EStealTeeMutation::FIRE: return MultiplyClamped(m_IncomePerSecond, 3);
		case EStealTeeMutation::NONE:
		default: return m_IncomePerSecond;
		}
	}

	int EffectiveExperience(EStealTeeMutation Mutation) const
	{
		switch(Mutation)
		{
		case EStealTeeMutation::RAINBOW: return m_ExperiencePerSecond * 5;
		case EStealTeeMutation::RADIATION: return m_ExperiencePerSecond * 3;
		case EStealTeeMutation::FIRE: return m_ExperiencePerSecond * 2;
		case EStealTeeMutation::NONE:
		default: return m_ExperiencePerSecond;
		}
	}
};

#endif
