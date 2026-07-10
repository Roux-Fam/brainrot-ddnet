#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_SPAWNER_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_SPAWNER_H

#include "braintee_definition.h"
#include "braintee_registry.h"

class CPrng;

class CBrainTeeSpawner
{
	const CBrainTeeRegistry *m_pRegistry = nullptr;
	CPrng *m_pPrng = nullptr;

public:
	void Init(const CBrainTeeRegistry *pRegistry, CPrng *pPrng);

	bool PickDefinition(int Tier, SBrainTeeDefinition &DefOut) const;
};

#endif
