#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_WEIGHTS_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_WEIGHTS_H

#include "braintee_rarity.h"

class CBrainTeeWeights
{
	int m_aWeights[(int)EBrainTeeRarity::NUM] = {};

public:
	void SetDefaults();
	bool LoadFromJson(const struct _json_value *pWeightsObject);
	int GetWeight(EBrainTeeRarity Rarity) const;
};

#endif
