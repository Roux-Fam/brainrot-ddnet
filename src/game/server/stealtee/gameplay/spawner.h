#ifndef GAME_SERVER_STEALTEE_GAMEPLAY_SPAWNER_H
#define GAME_SERVER_STEALTEE_GAMEPLAY_SPAWNER_H

#include <game/server/stealtee/core/definition.h>
#include <game/server/stealtee/core/registry.h>

class CPrng;

class CStealTeeSpawner
{
	const CStealTeeRegistry *m_pRegistry = nullptr;
	CPrng *m_pPrng = nullptr;
	int m_LuckMultiplier = 1;

public:
	void Init(const CStealTeeRegistry *pRegistry, CPrng *pPrng);
	void SetLuckMultiplier(int Multiplier);

	bool PickDefinition(SStealTeeDefinition &DefOut, EStealTeeMutation &MutationOut) const;
	bool PickHardDefinition(SStealTeeDefinition &DefOut, EStealTeeMutation &MutationOut) const;
	bool PickById(const char *pId, SStealTeeDefinition &DefOut) const;
};

#endif
