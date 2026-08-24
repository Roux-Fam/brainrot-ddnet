#include "braintee_weights.h"

#include <engine/external/json-parser/json.h>
#include <engine/shared/json.h>

#include <algorithm>

#include <base/str.h>

void CBrainTeeWeights::SetDefaults()
{
	static const int s_aDefaults[(int)EBrainTeeRarity::NUM] = {100, 70, 35, 14, 5, 2, 1, 1, 1};
	for(int i = 0; i < (int)EBrainTeeRarity::NUM; i++)
		m_aWeights[i] = s_aDefaults[i];
}

bool CBrainTeeWeights::LoadFromJson(const json_value *pWeightsObject)
{
	if(!pWeightsObject || pWeightsObject->type != json_object)
		return false;

	SetDefaults();

	for(int Rarity = 0; Rarity < (int)EBrainTeeRarity::NUM; Rarity++)
	{
		const json_value *pWeight = json_object_get(pWeightsObject, BrainTeeRarityToString((EBrainTeeRarity)Rarity));
		if(pWeight && pWeight->type == json_integer)
			m_aWeights[Rarity] = std::max(0, json_int_get(pWeight));
	}

	return true;
}

int CBrainTeeWeights::GetWeight(EBrainTeeRarity Rarity) const
{
	const int RarityIndex = (int)Rarity;
	if(RarityIndex < 0 || RarityIndex >= (int)EBrainTeeRarity::NUM)
		return 0;
	return std::max(0, m_aWeights[RarityIndex]);
}
