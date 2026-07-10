#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_MANAGER_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_MANAGER_H

#include "braintee_mount.h"
#include "braintee_registry.h"
#include "braintee_spawner.h"

#include <vector>

class CGameContext;
class CCharacter;
class CBrainTeeEntity;

class CBrainTeeManager
{
	CGameContext *m_pGameContext = nullptr;
	CBrainTeeRegistry m_Registry;
	CBrainTeeSpawner m_Spawner;
	CBrainTeeMount m_Mount;
	std::vector<CBrainTeeEntity *> m_vpEntities;

	int FindDefinitionIndex(const struct SBrainTeeDefinition &Def) const;
	void SpawnAt(int Tier, vec2 Pos);

public:
	void Init(CGameContext *pGameContext);
	bool ReloadConfig();
	void Reset();

	void OnSpawnTile(int EntityIndex, vec2 Pos);
	void OnGameTile(int TileIndex, vec2 Pos);
	void OnTuneTile(int TuneNumber, vec2 Pos);

	void Tick();
	void OnPlayerHammer(CCharacter *pPlayer, vec2 HammerPos);

	void UpdateMountedPosition(int ClientId, vec2 Pos);

	CGameContext *GameServer() const { return m_pGameContext; }
	CBrainTeeMount &Mount() { return m_Mount; }
	const CBrainTeeRegistry &Registry() const { return m_Registry; }
};

#endif
