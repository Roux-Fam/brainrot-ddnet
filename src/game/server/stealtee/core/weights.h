#ifndef GAME_SERVER_STEALTEE_CORE_WEIGHTS_H
#define GAME_SERVER_STEALTEE_CORE_WEIGHTS_H

#include <game/server/stealtee/core/rarity.h>

class CStealTeeWeights
{
	int m_aWeights[(int)EStealTeeRarity::NUM] = {};

public:
	void SetDefaults();
	bool LoadFromJson(const struct _json_value *pWeightsObject);
	int GetWeight(EStealTeeRarity Rarity) const;
};

#endif
