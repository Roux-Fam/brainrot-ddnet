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
