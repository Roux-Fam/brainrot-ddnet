#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_RARITY_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_RARITY_H

#include <cstdint>

enum class EBrainTeeRarity
{
	BASIC,
	COMMON,
	RARE,
	EPIC,
	LEGENDARY,
	MYTHIC,
	BRAINROT_GOD,
	SECRET,
	OG,
	NUM
};

const char *BrainTeeRarityToString(EBrainTeeRarity Rarity);
const char *BrainTeeRarityShort(EBrainTeeRarity Rarity);
void BrainTeeFormatClan(char *pBuf, int BufSize, EBrainTeeRarity Rarity, int64_t Cost, int64_t IncomePerSecond);
int BrainTeeRainbowColor(int Tick, int HueOffset);
int BrainTeeRadiationColor(int Tick, int HueOffset);
int BrainTeeFireColor(int Tick, int HueOffset);
bool BrainTeeRarityFromString(const char *pStr, EBrainTeeRarity &RarityOut);

#endif
