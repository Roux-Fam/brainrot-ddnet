#include "braintee_weights.h"

#include <engine/external/json-parser/json.h>
#include <engine/shared/json.h>

#include <algorithm>

#include <base/str.h>

void CBrainTeeWeights::SetDefaults()
{
	static const int s_aTier1[(int)EBrainTeeRarity::NUM] = {5, 15, 25, 30, 20, 5};
	static const int s_aTier2[(int)EBrainTeeRarity::NUM] = {15, 25, 25, 20, 10, 5};
	static const int s_aTier3[(int)EBrainTeeRarity::NUM] = {30, 35, 20, 10, 4, 1};

	for(int i = 0; i < (int)EBrainTeeRarity::NUM; i++)
	{
		m_aaWeights[1][i] = s_aTier1[i];
		m_aaWeights[2][i] = s_aTier2[i];
		m_aaWeights[3][i] = s_aTier3[i];
	}
}

bool CBrainTeeWeights::LoadFromJson(const json_value *pTierWeightsObject)
{
	if(!pTierWeightsObject || pTierWeightsObject->type != json_object)
		return false;

	SetDefaults();

	for(int Tier = 1; Tier <= 3; Tier++)
	{
		char aTierKey[4];
		str_format(aTierKey, sizeof(aTierKey), "%d", Tier);
		const json_value *pTierObject = json_object_get(pTierWeightsObject, aTierKey);
		if(!pTierObject || pTierObject->type != json_object)
			continue;

		for(int Rarity = 0; Rarity < (int)EBrainTeeRarity::NUM; Rarity++)
		{
			const json_value *pWeight = json_object_get(pTierObject, BrainTeeRarityToString((EBrainTeeRarity)Rarity));
			if(pWeight && pWeight->type == json_integer)
				m_aaWeights[Tier][Rarity] = std::max(0, json_int_get(pWeight));
		}
	}

	return true;
}

int CBrainTeeWeights::GetWeight(int Tier, EBrainTeeRarity Rarity) const
{
	if(Tier < 1 || Tier > 3)
		return 0;
	const int RarityIndex = (int)Rarity;
	if(RarityIndex < 0 || RarityIndex >= (int)EBrainTeeRarity::NUM)
		return 0;
	return std::max(0, m_aaWeights[Tier][RarityIndex]);
}
