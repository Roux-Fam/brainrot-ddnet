#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_REGISTRY_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_REGISTRY_H

#include "braintee_definition.h"
#include "braintee_weights.h"

#include <vector>

class IStorage;

class CBrainTeeRegistry
{
	std::vector<SBrainTeeDefinition> m_vDefinitions;
	CBrainTeeWeights m_Weights;
	bool m_Loaded = false;

	static bool ParseDefinition(const struct _json_value *pObject, SBrainTeeDefinition &DefOut);

public:
	bool Load(IStorage *pStorage, const char *pPath);
	void Clear();

	const std::vector<SBrainTeeDefinition> &Definitions() const { return m_vDefinitions; }
	const CBrainTeeWeights &Weights() const { return m_Weights; }
	bool IsLoaded() const { return m_Loaded; }

	const SBrainTeeDefinition *FindById(const char *pId) const;
	int FindIndexById(const char *pId) const;
};

#endif
