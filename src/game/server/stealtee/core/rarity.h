#ifndef GAME_SERVER_STEALTEE_CORE_RARITY_H
#define GAME_SERVER_STEALTEE_CORE_RARITY_H

#include <cstdint>

enum class EStealTeeRarity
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

const char *StealTeeRarityToString(EStealTeeRarity Rarity);
const char *StealTeeRarityShort(EStealTeeRarity Rarity);
void StealTeeFormatClan(char *pBuf, int BufSize, EStealTeeRarity Rarity, int64_t Cost, int64_t IncomePerSecond);
int StealTeeRainbowColor(int Tick, int HueOffset);
int StealTeeRadiationColor(int Tick, int HueOffset);
int StealTeeFireColor(int Tick, int HueOffset);
bool StealTeeRarityFromString(const char *pStr, EStealTeeRarity &RarityOut);

#endif
