#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_RARITY_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_RARITY_H

enum class EBrainTeeRarity
{
	BASIC,
	COMMON,
	RARE,
	EPIC,
	LEGENDARY,
	MYTHIC,
	NUM
};

const char *BrainTeeRarityToString(EBrainTeeRarity Rarity);
bool BrainTeeRarityFromString(const char *pStr, EBrainTeeRarity &RarityOut);

#endif
