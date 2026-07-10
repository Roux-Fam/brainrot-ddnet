#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_WEIGHTS_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_WEIGHTS_H

#include "braintee_rarity.h"

class CBrainTeeWeights
{
	int m_aaWeights[4][(int)EBrainTeeRarity::NUM] = {};

public:
	void SetDefaults();
	bool LoadFromJson(const struct _json_value *pTierWeightsObject);
	int GetWeight(int Tier, EBrainTeeRarity Rarity) const;
};

#endif
