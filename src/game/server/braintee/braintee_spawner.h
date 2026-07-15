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

	bool PickDefinition(SBrainTeeDefinition &DefOut, EBrainTeeMutation &MutationOut) const;
	bool PickHardDefinition(SBrainTeeDefinition &DefOut, EBrainTeeMutation &MutationOut) const;
	bool PickById(const char *pId, SBrainTeeDefinition &DefOut) const;
};

#endif
