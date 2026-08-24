#include <game/server/stealtee/gameplay/spawner.h>

#include <base/str.h>

#include <game/prng.h>

#include <algorithm>
#include <cmath>
#include <vector>

static constexpr int STEALTEE_MUTATION_CHANCE_PERCENT = 1;

void CStealTeeSpawner::Init(const CStealTeeRegistry *pRegistry, CPrng *pPrng)
{
	m_pRegistry = pRegistry;
	m_pPrng = pPrng;
	m_LuckMultiplier = 1;
}

void CStealTeeSpawner::SetLuckMultiplier(int Multiplier)
{
	m_LuckMultiplier = std::max(1, Multiplier);
}

static EStealTeeMutation PickMutation(CPrng *pPrng)
{
	if(!pPrng || STEALTEE_MUTATION_CHANCE_PERCENT <= 0)
		return EStealTeeMutation::NONE;

	if((int)(pPrng->RandomBits() % 100) >= STEALTEE_MUTATION_CHANCE_PERCENT)
		return EStealTeeMutation::NONE;

	const int Roll = (int)(pPrng->RandomBits() % 3);
	if(Roll == 0)
		return EStealTeeMutation::RAINBOW;
	if(Roll == 1)
		return EStealTeeMutation::RADIATION;
	return EStealTeeMutation::FIRE;
}

static int ApplyLuckWeight(int Weight, EStealTeeRarity Rarity, int LuckMultiplier)
{
	if(Weight <= 0)
		return Weight;
	if(Rarity == EStealTeeRarity::BASIC || Rarity == EStealTeeRarity::COMMON)
		return Weight;

	// Give every naturally rare StealTee a small permanent boost without
	// noticeably flattening the configured rarity progression.
		Weight = std::max(1, (Weight * 6 + 4) / 5);
	if(LuckMultiplier <= 1)
		return Weight;

	const int RarityIndex = (int)Rarity;
	const float Power = 0.75f + 0.5f * std::max(0, RarityIndex - (int)EStealTeeRarity::COMMON);
	const double Boosted = (double)Weight * std::pow((double)LuckMultiplier, Power);
	return (int)std::clamp(Boosted, 1.0, 2000000000.0);
}

bool CStealTeeSpawner::PickDefinition(SStealTeeDefinition &DefOut, EStealTeeMutation &MutationOut) const
{
	if(!m_pRegistry || !m_pRegistry->IsLoaded() || !m_pPrng)
		return false;

	const auto &Definitions = m_pRegistry->Definitions();

	std::vector<int> Candidates;
	std::vector<int> CandidateWeights;
	int TotalWeight = 0;

	for(int i = 0; i < (int)Definitions.size(); i++)
	{
		const SStealTeeDefinition &Def = Definitions[i];
		if(Def.m_SpawnChancePercent <= 0)
			continue;

		const int Weight = ApplyLuckWeight(Def.m_SpawnChancePercent * m_pRegistry->Weights().GetWeight(Def.m_Rarity), Def.m_Rarity, m_LuckMultiplier);
		if(Weight <= 0)
			continue;
		TotalWeight += Weight;
		Candidates.push_back(i);
		CandidateWeights.push_back(Weight);
	}

	if(Candidates.empty() || TotalWeight <= 0)
		return false;

	int Roll = (int)(m_pPrng->RandomBits() % (unsigned)TotalWeight);
	for(size_t i = 0; i < Candidates.size(); i++)
	{
		const SStealTeeDefinition &Def = Definitions[Candidates[i]];
		Roll -= CandidateWeights[i];
		if(Roll < 0)
		{
			DefOut = Def;
			MutationOut = PickMutation(m_pPrng);
			return true;
		}
	}

	DefOut = Definitions[Candidates.back()];
	MutationOut = PickMutation(m_pPrng);
	return true;
}

bool CStealTeeSpawner::PickHardDefinition(SStealTeeDefinition &DefOut, EStealTeeMutation &MutationOut) const
{
	if(!m_pRegistry || !m_pRegistry->IsLoaded() || !m_pPrng)
		return false;

	const auto &Definitions = m_pRegistry->Definitions();
	std::vector<int> Candidates;
	std::vector<int> CandidateWeights;
	int TotalWeight = 0;

	for(int i = 0; i < (int)Definitions.size(); i++)
	{
		const SStealTeeDefinition &Def = Definitions[i];
		if(!Def.m_HardSpawn || Def.m_SpawnChancePercent <= 0)
			continue;
		const int Weight = ApplyLuckWeight(Def.m_SpawnChancePercent * m_pRegistry->Weights().GetWeight(Def.m_Rarity), Def.m_Rarity, m_LuckMultiplier);
		if(Weight <= 0)
			continue;
		TotalWeight += Weight;
		Candidates.push_back(i);
		CandidateWeights.push_back(Weight);
	}

	if(Candidates.empty() || TotalWeight <= 0)
		return false;

	int Roll = (int)(m_pPrng->RandomBits() % (unsigned)TotalWeight);
	for(size_t i = 0; i < Candidates.size(); i++)
	{
		const SStealTeeDefinition &Def = Definitions[Candidates[i]];
		Roll -= CandidateWeights[i];
		if(Roll < 0)
		{
			DefOut = Def;
			MutationOut = PickMutation(m_pPrng);
			return true;
		}
	}

	DefOut = Definitions[Candidates.back()];
	MutationOut = PickMutation(m_pPrng);
	return true;
}

bool CStealTeeSpawner::PickById(const char *pId, SStealTeeDefinition &DefOut) const
{
	if(!m_pRegistry || !pId || !pId[0])
		return false;

	for(const SStealTeeDefinition &Def : m_pRegistry->Definitions())
	{
		if(str_comp(Def.m_aId, pId) == 0)
		{
			DefOut = Def;
			return true;
		}
	}
	return false;
}
