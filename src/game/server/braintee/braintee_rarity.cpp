#include "braintee_rarity.h"

#include <base/str.h>

const char *BrainTeeRarityToString(EBrainTeeRarity Rarity)
{
	switch(Rarity)
	{
	case EBrainTeeRarity::BASIC: return "Basic";
	case EBrainTeeRarity::COMMON: return "Common";
	case EBrainTeeRarity::RARE: return "Rare";
	case EBrainTeeRarity::EPIC: return "Epic";
	case EBrainTeeRarity::LEGENDARY: return "Legendary";
	case EBrainTeeRarity::MYTHIC: return "Mythic";
	default: return "Common";
	}
}

const char *BrainTeeRarityShort(EBrainTeeRarity Rarity)
{
	switch(Rarity)
	{
	case EBrainTeeRarity::BASIC: return "Ba";
	case EBrainTeeRarity::COMMON: return "Cm";
	case EBrainTeeRarity::RARE: return "Ra";
	case EBrainTeeRarity::EPIC: return "Ep";
	case EBrainTeeRarity::LEGENDARY: return "Lg";
	case EBrainTeeRarity::MYTHIC: return "My";
	default: return "Cm";
	}
}

void BrainTeeFormatClan(char *pBuf, int BufSize, EBrainTeeRarity Rarity, int Cost, int IncomePerSecond)
{
	(void)Rarity;
	str_format(pBuf, BufSize, "%d [%ds]", Cost, IncomePerSecond);
}

int BrainTeeRainbowColor(int Tick, int HueOffset)
{
	const int Hue = ((Tick / 2) + HueOffset) % 360;
	const float H = Hue / 60.0f;
	const int I = (int)H;
	const float F = H - I;
	const int Q = (int)(255 * (1 - F));
	const int T = (int)(255 * F);

	switch(I % 6)
	{
	case 0: return (255 << 16) | (T << 8) | 0;
	case 1: return (Q << 16) | (255 << 8) | 0;
	case 2: return (0 << 16) | (255 << 8) | T;
	case 3: return (0 << 16) | (Q << 8) | 255;
	case 4: return (T << 16) | (0 << 8) | 255;
	default: return (255 << 16) | (0 << 8) | Q;
	}
}

bool BrainTeeRarityFromString(const char *pStr, EBrainTeeRarity &RarityOut)
{
	if(!pStr)
		return false;

	if(str_comp_nocase(pStr, "Basic") == 0)
		RarityOut = EBrainTeeRarity::BASIC;
	else if(str_comp_nocase(pStr, "Common") == 0)
		RarityOut = EBrainTeeRarity::COMMON;
	else if(str_comp_nocase(pStr, "Rare") == 0)
		RarityOut = EBrainTeeRarity::RARE;
	else if(str_comp_nocase(pStr, "Epic") == 0)
		RarityOut = EBrainTeeRarity::EPIC;
	else if(str_comp_nocase(pStr, "Legendary") == 0)
		RarityOut = EBrainTeeRarity::LEGENDARY;
	else if(str_comp_nocase(pStr, "Mythic") == 0)
		RarityOut = EBrainTeeRarity::MYTHIC;
	else
		return false;

	return true;
}
