#include "braintee_spawner.h"

#include <game/prng.h>

#include <vector>

void CBrainTeeSpawner::Init(const CBrainTeeRegistry *pRegistry, CPrng *pPrng)
{
	m_pRegistry = pRegistry;
	m_pPrng = pPrng;
}

bool CBrainTeeSpawner::PickDefinition(int Tier, SBrainTeeDefinition &DefOut) const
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
		if(Def.m_Tier != Tier)
			continue;

		const int Weight = Weights.GetWeight(Tier, Def.m_Rarity);
		if(Weight <= 0)
			continue;

		TotalWeight += Weight;
		Candidates.push_back(i);
	}

	if(Candidates.empty() || TotalWeight <= 0)
		return false;

	int Roll = m_pPrng->RandomInt(TotalWeight);
	for(int Index : Candidates)
	{
		const SBrainTeeDefinition &Def = Definitions[Index];
		Roll -= Weights.GetWeight(Tier, Def.m_Rarity);
		if(Roll < 0)
		{
			DefOut = Def;
			return true;
		}
	}

	DefOut = Definitions[Candidates.back()];
	return true;
}
