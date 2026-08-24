#ifndef GAME_SERVER_STEALTEE_CORE_REGISTRY_H
#define GAME_SERVER_STEALTEE_CORE_REGISTRY_H

#include <game/server/stealtee/core/definition.h>
#include <game/server/stealtee/core/weights.h>

#include <vector>

class IStorage;

class CStealTeeRegistry
{
	std::vector<SStealTeeDefinition> m_vDefinitions;
	CStealTeeWeights m_Weights;
	bool m_Loaded = false;

	static bool ParseDefinition(const struct _json_value *pObject, SStealTeeDefinition &DefOut);

public:
	bool Load(IStorage *pStorage, const char *pPath);
	void Clear();

	const std::vector<SStealTeeDefinition> &Definitions() const { return m_vDefinitions; }
	const CStealTeeWeights &Weights() const { return m_Weights; }
	bool IsLoaded() const { return m_Loaded; }

	const SStealTeeDefinition *FindById(const char *pId) const;
	int FindIndexById(const char *pId) const;
};

#endif
