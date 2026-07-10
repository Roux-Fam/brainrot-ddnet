#include "braintee_registry.h"

#include <engine/external/json-parser/json.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <base/io.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <algorithm>

bool CBrainTeeRegistry::ParseDefinition(const json_value *pObject, SBrainTeeDefinition &DefOut)
{
	if(!pObject || pObject->type != json_object)
		return false;

	const json_value *pName = json_object_get(pObject, "name");
	if(!pName || pName->type != json_string)
		return false;
	str_copy(DefOut.m_aName, json_string_get(pName));

	const json_value *pSkin = json_object_get(pObject, "skin");
	if(pSkin && pSkin->type == json_string)
		str_copy(DefOut.m_aSkin, json_string_get(pSkin));

	const json_value *pUseCustomColor = json_object_get(pObject, "use_custom_color");
	if(pUseCustomColor && (pUseCustomColor->type == json_boolean || pUseCustomColor->type == json_integer))
		DefOut.m_UseCustomColor = json_boolean_get(pUseCustomColor);

	const json_value *pColorBody = json_object_get(pObject, "color_body");
	if(pColorBody && pColorBody->type == json_integer)
		DefOut.m_ColorBody = json_int_get(pColorBody);

	const json_value *pColorFeet = json_object_get(pObject, "color_feet");
	if(pColorFeet && pColorFeet->type == json_integer)
		DefOut.m_ColorFeet = json_int_get(pColorFeet);

	const json_value *pClan = json_object_get(pObject, "clan");
	if(pClan && pClan->type == json_string)
		str_copy(DefOut.m_aClan, json_string_get(pClan));

	const json_value *pRarity = json_object_get(pObject, "rarity");
	if(!pRarity || pRarity->type != json_string || !BrainTeeRarityFromString(json_string_get(pRarity), DefOut.m_Rarity))
		DefOut.m_Rarity = EBrainTeeRarity::COMMON;

	const json_value *pTier = json_object_get(pObject, "tier");
	if(pTier && pTier->type == json_integer)
		DefOut.m_Tier = std::clamp(json_int_get(pTier), 1, 3);

	(void)json_object_get(pObject, "extra");

	return true;
}

bool CBrainTeeRegistry::Load(IStorage *pStorage, const char *pPath)
{
	Clear();

	if(!pPath[0])
	{
		log_error("braintee", "braintee config path is empty");
		return false;
	}

	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!pStorage->ReadFile(pPath, IStorage::TYPE_ALL, &pFileData, &FileSize))
	{
		log_error("braintee", "failed to open '%s'", pPath);
		return false;
	}

	char aError[256];
	json_value *pRoot = JsonParseEx(nullptr, (const json_char *)pFileData, FileSize, aError);
	io_free(pFileData);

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

	const json_value *pTierWeights = json_object_get(pRoot, "tier_weights");
	if(pTierWeights)
		m_Weights.LoadFromJson(pTierWeights);
	else
		m_Weights.SetDefaults();

	const json_value *pBrainTees = json_object_get(pRoot, "braintees");
	if(!pBrainTees || pBrainTees->type != json_array)
	{
		json_value_free(pRoot);
		log_error("braintee", "'braintees' array missing in '%s'", pPath);
		return false;
	}

	for(int i = 0; i < json_array_length(pBrainTees); i++)
	{
		SBrainTeeDefinition Def;
		if(ParseDefinition(json_array_get(pBrainTees, i), Def))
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

void CBrainTeeRegistry::Clear()
{
	m_vDefinitions.clear();
	m_Weights.SetDefaults();
	m_Loaded = false;
}
