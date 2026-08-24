#include <game/server/stealtee/core/rarity.h>

#include <base/color.h>
#include <base/str.h>

#include <algorithm>
#include <cmath>
#include <iterator>

const char *StealTeeRarityToString(EStealTeeRarity Rarity)
{
	switch(Rarity)
	{
	case EStealTeeRarity::BASIC: return "Basic";
	case EStealTeeRarity::COMMON: return "Common";
	case EStealTeeRarity::RARE: return "Rare";
	case EStealTeeRarity::EPIC: return "Epic";
	case EStealTeeRarity::LEGENDARY: return "Legendary";
	case EStealTeeRarity::MYTHIC: return "Mythic";
	case EStealTeeRarity::BRAINROT_GOD: return "Brainrot God";
	case EStealTeeRarity::SECRET: return "Secret";
	case EStealTeeRarity::OG: return "OG";
	default: return "Common";
	}
}

const char *StealTeeRarityShort(EStealTeeRarity Rarity)
{
	switch(Rarity)
	{
	case EStealTeeRarity::BASIC: return "Ba";
	case EStealTeeRarity::COMMON: return "Cm";
	case EStealTeeRarity::RARE: return "Ra";
	case EStealTeeRarity::EPIC: return "Ep";
	case EStealTeeRarity::LEGENDARY: return "Lg";
	case EStealTeeRarity::MYTHIC: return "My";
	case EStealTeeRarity::BRAINROT_GOD: return "Gd";
	case EStealTeeRarity::SECRET: return "Sc";
	case EStealTeeRarity::OG: return "OG";
	default: return "Cm";
	}
}

void StealTeeFormatClan(char *pBuf, int BufSize, EStealTeeRarity Rarity, int64_t Cost, int64_t IncomePerSecond)
{
	(void)Rarity;
	auto FormatCompact = [](int64_t Value, char *pOut, int OutSize) {
		static const char *const s_apSuffixes[] = {"", "k", "M", "B", "T", "Q", "E"};
		const uint64_t Positive = Value > 0 ? static_cast<uint64_t>(Value) : 0;
		uint64_t Divisor = 1;
		int Suffix = 0;
		while(Suffix + 1 < (int)std::size(s_apSuffixes) && Positive / Divisor >= 1000)
		{
			Divisor *= 1000;
			Suffix++;
		}
		uint64_t Compact = Positive / Divisor;
		if(Positive % Divisor >= (Divisor + 1) / 2)
			Compact++;
		if(Compact >= 1000 && Suffix + 1 < (int)std::size(s_apSuffixes))
		{
			Compact = 1;
			Suffix++;
		}
		str_format(pOut, OutSize, "%llu%s", (unsigned long long)Compact, s_apSuffixes[Suffix]);
	};

	char aCost[16];
	char aIncome[16];
	FormatCompact(Cost, aCost, sizeof(aCost));
	FormatCompact(IncomePerSecond, aIncome, sizeof(aIncome));
	str_format(pBuf, BufSize, "%s %s/s", aCost, aIncome);
}

int StealTeeRainbowColor(int Tick, int HueOffset)
{
	const int HueTick = ((Tick + HueOffset) % 300 + 300) % 300;
	const float Hue = HueTick / 300.0f;
	return ColorHSLA(Hue, 1.0f, 0.55f).Pack(ColorHSLA::DARKEST_LGT);
}

int StealTeeRadiationColor(int Tick, int HueOffset)
{
	const int Phase = ((Tick / 3) + HueOffset) % 120;
	const int Wave = Phase < 60 ? Phase : 119 - Phase;
	const float Lightness = 0.42f + (Wave / 59.0f) * 0.30f;
	return ColorHSLA(1.0f / 3.0f, 1.0f, Lightness).Pack(ColorHSLA::DARKEST_LGT);
}

int StealTeeFireColor(int Tick, int HueOffset)
{
	const int Phase = ((Tick / 2) + HueOffset) % 120;
	const float Wave = (Phase < 60 ? Phase : 119 - Phase) / 59.0f;
	const float Hue = 0.02f + Wave * 0.10f;
	const float Lightness = 0.45f + Wave * 0.22f;
	return ColorHSLA(Hue, 1.0f, Lightness).Pack(ColorHSLA::DARKEST_LGT);
}

bool StealTeeRarityFromString(const char *pStr, EStealTeeRarity &RarityOut)
{
	if(!pStr)
		return false;

	if(str_comp_nocase(pStr, "Basic") == 0)
		RarityOut = EStealTeeRarity::BASIC;
	else if(str_comp_nocase(pStr, "Common") == 0)
		RarityOut = EStealTeeRarity::COMMON;
	else if(str_comp_nocase(pStr, "Rare") == 0)
		RarityOut = EStealTeeRarity::RARE;
	else if(str_comp_nocase(pStr, "Epic") == 0)
		RarityOut = EStealTeeRarity::EPIC;
	else if(str_comp_nocase(pStr, "Legendary") == 0)
		RarityOut = EStealTeeRarity::LEGENDARY;
	else if(str_comp_nocase(pStr, "Mythic") == 0)
		RarityOut = EStealTeeRarity::MYTHIC;
	else if(str_comp_nocase(pStr, "Brainrot God") == 0)
		RarityOut = EStealTeeRarity::BRAINROT_GOD;
	else if(str_comp_nocase(pStr, "Secret") == 0)
		RarityOut = EStealTeeRarity::SECRET;
	else if(str_comp_nocase(pStr, "OG") == 0)
		RarityOut = EStealTeeRarity::OG;
	else
		return false;

	return true;
}
