#include "braintee_spawner.h"

#include <base/str.h>

#include <game/prng.h>

#include <vector>

void CBrainTeeSpawner::Init(const CBrainTeeRegistry *pRegistry, CPrng *pPrng)
{
	m_pRegistry = pRegistry;
	m_pPrng = pPrng;
}

bool CBrainTeeSpawner::PickDefinition(SBrainTeeDefinition &DefOut, bool &RainbowOut) const
{
	if(!m_pRegistry || !m_pRegistry->IsLoaded() || !m_pPrng)
		return false;

	const auto &Definitions = m_pRegistry->Definitions();
	const CBrainTeeWeights &Weights = m_pRegistry->Weights();

	std::vector<int> Candidates;
	int TotalWeight = 0;

	for(int i = 0; i < (int)Definitions.size(); i++)
	{
		const SBrainTeeDefinition &Def = Definitions[i];
		if(Def.m_HardSpawn)
			continue;

		const int Weight = Weights.GetWeight(Def.m_Rarity);
		if(Weight <= 0)
			continue;

		TotalWeight += Weight;
		Candidates.push_back(i);
	}

	if(Candidates.empty() || TotalWeight <= 0)
		return false;

	int Roll = (int)(m_pPrng->RandomBits() % (unsigned)TotalWeight);
	for(int Index : Candidates)
	{
		const SBrainTeeDefinition &Def = Definitions[Index];
		Roll -= Weights.GetWeight(Def.m_Rarity);
		if(Roll < 0)
		{
			DefOut = Def;
			RainbowOut = (int)(m_pPrng->RandomBits() % 100) < Def.m_RainbowChance;
			return true;
		}
	}

	DefOut = Definitions[Candidates.back()];
	RainbowOut = (int)(m_pPrng->RandomBits() % 100) < DefOut.m_RainbowChance;
	return true;
}

bool CBrainTeeSpawner::PickHardDefinition(SBrainTeeDefinition &DefOut, bool &RainbowOut) const
{
	if(!m_pRegistry || !m_pRegistry->IsLoaded() || !m_pPrng)
		return false;

	const auto &Definitions = m_pRegistry->Definitions();
	std::vector<int> Candidates;
	int TotalWeight = 0;

	for(int i = 0; i < (int)Definitions.size(); i++)
	{
		if(!Definitions[i].m_HardSpawn)
			continue;
		const int Weight = m_pRegistry->Weights().GetWeight(Definitions[i].m_Rarity);
		if(Weight <= 0)
			continue;
		TotalWeight += Weight;
		Candidates.push_back(i);
	}

	if(Candidates.empty() || TotalWeight <= 0)
		return false;

	int Roll = (int)(m_pPrng->RandomBits() % (unsigned)TotalWeight);
	for(int Index : Candidates)
	{
		Roll -= m_pRegistry->Weights().GetWeight(Definitions[Index].m_Rarity);
		if(Roll < 0)
		{
			DefOut = Definitions[Index];
			RainbowOut = (int)(m_pPrng->RandomBits() % 100) < DefOut.m_RainbowChance;
			return true;
		}
	}

	DefOut = Definitions[Candidates.back()];
	RainbowOut = (int)(m_pPrng->RandomBits() % 100) < DefOut.m_RainbowChance;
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
