#include "braintee_spawner.h"

#include <base/str.h>

#include <game/prng.h>

#include <algorithm>
#include <vector>

static constexpr int BRAINTEE_MUTATION_CHANCE_PERCENT = 1;

void CBrainTeeSpawner::Init(const CBrainTeeRegistry *pRegistry, CPrng *pPrng)
{
	m_pRegistry = pRegistry;
	m_pPrng = pPrng;
}

static EBrainTeeMutation PickMutation(CPrng *pPrng)
{
	if(!pPrng || BRAINTEE_MUTATION_CHANCE_PERCENT <= 0)
		return EBrainTeeMutation::NONE;

	if((int)(pPrng->RandomBits() % 100) >= BRAINTEE_MUTATION_CHANCE_PERCENT)
		return EBrainTeeMutation::NONE;

	const int Roll = (int)(pPrng->RandomBits() % 3);
	if(Roll == 0)
		return EBrainTeeMutation::RAINBOW;
	if(Roll == 1)
		return EBrainTeeMutation::RADIATION;
	return EBrainTeeMutation::FIRE;
}

bool CBrainTeeSpawner::PickDefinition(SBrainTeeDefinition &DefOut, EBrainTeeMutation &MutationOut) const
{
	if(!m_pRegistry || !m_pRegistry->IsLoaded() || !m_pPrng)
		return false;

	const auto &Definitions = m_pRegistry->Definitions();

	std::vector<int> Candidates;
	std::vector<int> CandidateWeights;
	int TotalWeight = 0;

	for(int i = 0; i < (int)Definitions.size(); i++)
	{
		const SBrainTeeDefinition &Def = Definitions[i];
		if(Def.m_HardSpawn)
			continue;
		if(Def.m_SpawnChancePercent <= 0)
			continue;

		const int Weight = Def.m_SpawnChancePercent * m_pRegistry->Weights().GetWeight(Def.m_Rarity);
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
		const SBrainTeeDefinition &Def = Definitions[Candidates[i]];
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

bool CBrainTeeSpawner::PickHardDefinition(SBrainTeeDefinition &DefOut, EBrainTeeMutation &MutationOut) const
{
	if(!m_pRegistry || !m_pRegistry->IsLoaded() || !m_pPrng)
		return false;

	const auto &Definitions = m_pRegistry->Definitions();
	std::vector<int> Candidates;
	std::vector<int> CandidateWeights;
	int TotalWeight = 0;

	for(int i = 0; i < (int)Definitions.size(); i++)
	{
		const SBrainTeeDefinition &Def = Definitions[i];
		if(!Def.m_HardSpawn || Def.m_SpawnChancePercent <= 0)
			continue;
		const int Weight = Def.m_SpawnChancePercent * m_pRegistry->Weights().GetWeight(Def.m_Rarity);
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
		const SBrainTeeDefinition &Def = Definitions[Candidates[i]];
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

bool CBrainTeeSpawner::PickById(const char *pId, SBrainTeeDefinition &DefOut) const
{
	if(!m_pRegistry || !pId || !pId[0])
		return false;

	for(const SBrainTeeDefinition &Def : m_pRegistry->Definitions())
	{
		if(str_comp(Def.m_aId, pId) == 0)
		{
			DefOut = Def;
			return true;
		}
	}
	return false;
}
