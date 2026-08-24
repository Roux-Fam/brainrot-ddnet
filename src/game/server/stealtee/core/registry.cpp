#include <game/server/stealtee/core/registry.h>

#include <engine/external/json-parser/json.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <base/io.h>
#include <base/log.h>
#include <base/str.h>

#include <algorithm>

namespace
{
bool IsSafeDefinitionsPath(const char *pPath)
{
	if(!pPath || !pPath[0] || pPath[0] == '/' || pPath[0] == '\\' ||
		str_find(pPath, "..") || str_find(pPath, "\\") || str_find(pPath, ":"))
		return false;

	const bool IsStealTeePath = str_startswith(pPath, "stealtee/") != nullptr;
	const bool IsLegacyBrainTeePath = str_startswith(pPath, "braintee/") != nullptr;
	return (IsStealTeePath || IsLegacyBrainTeePath) && str_endswith(pPath, ".json");
}
}

bool CStealTeeRegistry::ParseDefinition(const json_value *pObject, SStealTeeDefinition &DefOut)
{
	if(!pObject || pObject->type != json_object)
		return false;

	const json_value *pId = json_object_get(pObject, "id");
	if(!pId || pId->type != json_string)
		return false;
	const char *pIdValue = json_string_get(pId);
	if(!pIdValue[0] || str_length(pIdValue) >= (int)sizeof(DefOut.m_aId) || !str_utf8_check(pIdValue) ||
		str_find(pIdValue, "..") || str_find(pIdValue, "/") || str_find(pIdValue, "\\"))
		return false;
	str_copy(DefOut.m_aId, pIdValue);

	const json_value *pName = json_object_get(pObject, "name");
	if(!pName || pName->type != json_string)
		return false;
	const char *pNameValue = json_string_get(pName);
	if(!pNameValue[0] || str_length(pNameValue) >= (int)sizeof(DefOut.m_aName) || !str_utf8_check(pNameValue))
		return false;
	str_copy(DefOut.m_aName, pNameValue);

	const json_value *pSkin = json_object_get(pObject, "skin");
	if(pSkin && pSkin->type == json_string)
	{
		const char *pSkinValue = json_string_get(pSkin);
		if(!pSkinValue[0] || str_length(pSkinValue) >= (int)sizeof(DefOut.m_aSkin) || !str_utf8_check(pSkinValue) ||
			str_find(pSkinValue, "..") || str_find(pSkinValue, "/") || str_find(pSkinValue, "\\"))
			return false;
		str_copy(DefOut.m_aSkin, pSkinValue);
	}

	DefOut.m_UseCustomColor = true;

	const json_value *pColorBody = json_object_get(pObject, "color_body");
	if(pColorBody && pColorBody->type == json_integer)
		DefOut.m_ColorBody = json_int_get(pColorBody);

	const json_value *pColorFeet = json_object_get(pObject, "color_feet");
	if(pColorFeet && pColorFeet->type == json_integer)
		DefOut.m_ColorFeet = json_int_get(pColorFeet);

	if(DefOut.m_ColorBody == 0 || DefOut.m_ColorFeet == 0)
	{
		DefOut.m_UseCustomColor = false;
		DefOut.m_ColorBody = 0;
		DefOut.m_ColorFeet = 0;
	}

	const json_value *pRarity = json_object_get(pObject, "rarity");
	if(!pRarity || pRarity->type != json_string || !StealTeeRarityFromString(json_string_get(pRarity), DefOut.m_Rarity))
		DefOut.m_Rarity = EStealTeeRarity::COMMON;

	const json_value *pCost = json_object_get(pObject, "cost");
	if(pCost && pCost->type == json_integer)
		DefOut.m_Cost = std::max<int64_t>(0, json_int64_get(pCost));

	const json_value *pIncome = json_object_get(pObject, "income_per_second");
	if(pIncome && pIncome->type == json_integer)
		DefOut.m_IncomePerSecond = std::max<int64_t>(0, json_int64_get(pIncome));

	const json_value *pExperience = json_object_get(pObject, "experience_per_second");
	if(!pExperience || pExperience->type != json_integer)
		return false;
	DefOut.m_ExperiencePerSecond = std::clamp((int)json_int_get(pExperience), 0, 1000000);

	const json_value *pSpawnChance = json_object_get(pObject, "spawn_chance_percent");
	if(pSpawnChance && pSpawnChance->type == json_integer)
		DefOut.m_SpawnChancePercent = std::clamp((int)json_int_get(pSpawnChance), 0, 100);

	const json_value *pSpawnTier = json_object_get(pObject, "spawn_tier");
	if(!pSpawnTier || pSpawnTier->type != json_integer)
		return false;
	DefOut.m_SpawnTier = std::clamp((int)json_int_get(pSpawnTier), 1, 3);

	return true;
}

bool CStealTeeRegistry::Load(IStorage *pStorage, const char *pPath)
{
	Clear();

	static constexpr unsigned MAX_CONFIG_SIZE = 8 * 1024 * 1024;
	if(!pStorage || !IsSafeDefinitionsPath(pPath))
	{
		log_error("braintee", "refusing unsafe StealTee definitions path");
		return false;
	}

	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!pStorage->ReadFile(pPath, IStorage::TYPE_ALL, &pFileData, &FileSize))
	{
		log_error("braintee", "failed to open '%s'", pPath);
		return false;
	}
	if(FileSize == 0 || FileSize > MAX_CONFIG_SIZE)
	{
		free(pFileData);
		log_error("braintee", "refusing braintee config with invalid size: %u bytes", FileSize);
		return false;
	}

	json_settings JsonSettings{};
	char aError[256];
	json_value *pRoot = JsonParseEx(&JsonSettings, (const json_char *)pFileData, FileSize, aError);
	free(pFileData);

	if(!pRoot)
	{
		log_error("braintee", "failed to parse '%s': %s", pPath, aError);
		return false;
	}

	if(pRoot->type != json_object)
	{
		json_value_free(pRoot);
		log_error("braintee", "root of '%s' must be an object", pPath);
		return false;
	}

	const json_value *pWeights = json_object_get(pRoot, "rarity_weights");
	if(pWeights)
		m_Weights.LoadFromJson(pWeights);
	else
		m_Weights.SetDefaults();

	const json_value *pStealTees = json_object_get(pRoot, "stealtees");
	if(!pStealTees)
		pStealTees = json_object_get(pRoot, "braintees"); // Legacy schema.
	if(!pStealTees || pStealTees->type != json_array)
	{
		json_value_free(pRoot);
		log_error("braintee", "'stealtees' array missing in '%s'", pPath);
		return false;
	}
	if(json_array_length(pStealTees) > 4096)
	{
		json_value_free(pRoot);
		log_error("braintee", "braintee config contains too many definitions");
		return false;
	}

	for(int i = 0; i < json_array_length(pStealTees); i++)
	{
		SStealTeeDefinition Def;
		if(ParseDefinition(json_array_get(pStealTees, i), Def) &&
			std::none_of(m_vDefinitions.begin(), m_vDefinitions.end(), [&](const SStealTeeDefinition &Existing) { return str_comp(Existing.m_aId, Def.m_aId) == 0; }))
			m_vDefinitions.push_back(Def);
	}

	json_value_free(pRoot);

	if(m_vDefinitions.empty())
	{
		log_error("braintee", "no valid braintees in '%s'", pPath);
		return false;
	}

	m_Loaded = true;
	log_info("braintee", "loaded %d braintees from '%s'", (int)m_vDefinitions.size(), pPath);
	return true;
}

void CStealTeeRegistry::Clear()
{
	m_vDefinitions.clear();
	m_Weights.SetDefaults();
	m_Loaded = false;
}

const SStealTeeDefinition *CStealTeeRegistry::FindById(const char *pId) const
{
	if(!pId || !pId[0])
		return nullptr;
	for(const SStealTeeDefinition &Def : m_vDefinitions)
	{
		if(str_comp(Def.m_aId, pId) == 0)
			return &Def;
	}
	return nullptr;
}

int CStealTeeRegistry::FindIndexById(const char *pId) const
{
	if(!pId || !pId[0])
		return -1;
	for(int i = 0; i < (int)m_vDefinitions.size(); i++)
	{
		if(str_comp(m_vDefinitions[i].m_aId, pId) == 0)
			return i;
	}
	return -1;
}
