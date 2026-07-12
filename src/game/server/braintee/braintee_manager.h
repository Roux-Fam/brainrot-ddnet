#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_MANAGER_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_MANAGER_H

#include "braintee_account.h"
#include "braintee_base.h"
#include "braintee_mount.h"
#include "braintee_registry.h"
#include "braintee_spawner.h"
#include "braintee_tiles.h"

#include <engine/shared/protocol.h>

#include <base/vmath.h>

#include <unordered_map>
#include <vector>

class CGameContext;
class CCharacter;
class CBrainTeeEntity;

class CBrainTeeManager
{
	static constexpr int VIRTUAL_CLIENT_ID_FIRST = SERVER_MAX_CLIENTS;
	static constexpr int VIRTUAL_CLIENT_ID_COUNT = MAX_CLIENTS - SERVER_MAX_CLIENTS;
	static constexpr int SPAWN_INTERVAL_SECONDS = 6;
	static constexpr int HARD_SPAWN_INTERVAL_SECONDS = 60;
	static constexpr int HARD_SPAWN_ROLL_DENOMINATOR = 2500;
	static constexpr int FREE_DESPAWN_SECONDS = 60;

	struct SSpawnPoint
	{
		vec2 m_Pos;
		BrainTeeTiles::ESpawnerType m_Type;
		int m_LastSpawnTick;
		bool m_SpawnedOnce = false;
	};

	CGameContext *m_pGameContext = nullptr;
	CBrainTeeRegistry m_Registry;
	CBrainTeeSpawner m_Spawner;
	CBrainTeeAccountManager m_Accounts;
	CBrainTeeBaseManager m_Bases;
	CBrainTeeMount m_Mount;
	std::vector<CBrainTeeEntity *> m_vpEntities;
	std::vector<SSpawnPoint> m_vSpawnPoints;
	std::unordered_map<int, int> m_MapTiles;
	int m_MapTileWidth = 0;
	int m_MapTileHeight = 0;
	bool m_aVirtualClientIdsUsed[VIRTUAL_CLIENT_ID_COUNT] = {};
	int m_LastIncomeTick = 0;
	int m_LastGlobalHardRollTick = 0;
	int m_LastPersistTick = 0;

	std::vector<SBrainTeeSavedSlot> CollectBaseBrainTees(int BaseId, const char *pOwnerLogin) const;
	void PersistBaseInventory(const char *pOwnerLogin);
	void ClearRuntimeBase(int BaseId, const char *pOwnerLogin);
	void LoadBaseBrainTees(const char *pOwnerLogin, int BaseId);
	bool SpawnSavedBrainTee(const SBrainTeeSavedSlot &Slot, int BaseId, const char *pOwnerLogin);
	void ProcessPeriodicPersist();

	int FindDefinitionIndex(const SBrainTeeDefinition &Def) const;
	int AllocateVirtualClientId();
	bool MountOwnsVirtualId(int VirtualClientId) const;
	void ReconcileVirtualClientIds();
	bool HasSpawnAt(vec2 Pos) const;
	void RegisterSpawnPoint(BrainTeeTiles::ESpawnerType Type, vec2 Pos);
	void ScanMapTiles();
	void RegisterMapSpawns();
	void ProcessSpawns();
	void ProcessGlobalHardSpawn();

	CBrainTeeEntity *FindByVirtualClientId(int VirtualClientId) const;
	CBrainTeeEntity *FindBasedAt(int BaseId, int SlotIndex) const;
	bool PlayerCarriesBrainTee(int ClientId) const;
	bool PlayerOwnsClaimedBrainTee(int ClientId) const;
	bool IsOnRichHookTile(vec2 Pos) const;
	void ProcessHookDenials();
	void ProcessBaseClaims();
	void ProcessIncome();
	void ProcessSellTiles();
	void ProcessUnpinPlacement();
	void ProcessCarryDrop(int ClientId);
	void ProcessStolenReturns();
	void ProcessClaimedRelease();
	void ProcessClaimedPlacement();
	void TryBuyAndClaim(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	void ReleaseClaim(CBrainTeeEntity *pEntity);
	void ReleaseClaimByOwner(int ClientId);
	void TryStealFromBase(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	void TryTeammateUnpin(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	void TryOwnerUnpin(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	void TryOwnerDropClaim(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	void TryCollectFarm(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	bool ReturnCarriedBrainTee(int ClientId);
	bool SpawnCarriedBrainTee(const SBrainTeeMountState &Mount, int BaseId, int SlotIndex, int CarrierClientId, bool TransferOwnershipToCarrier = false);
	void SellBrainTee(CBrainTeeEntity *pEntity, const char *pBaseOwnerLogin, int NotifyClientId = -1);
	bool SpawnDefinitionAt(const SBrainTeeDefinition &Def, vec2 Pos, bool IsRainbow, bool Broadcast);

public:
	void Init(CGameContext *pGameContext);
	bool ReloadConfig();
	void Reset();
	void PrepareMapShutdown();
	void BuildBases();

	void OnSpawnTile(int EntityIndex, vec2 Pos);
	void OnGameTile(int TileIndex, vec2 Pos);
	void SpawnAt(BrainTeeTiles::ESpawnerType Type, vec2 Pos);
	bool SpawnById(const char *pId, vec2 Pos, bool Broadcast = false);
	bool SpawnHard(vec2 Pos);
	bool GiveMoney(int ClientId, int Amount);
	bool SetBaseForClient(int ClientId, int BaseId);
	bool PlaceCarriedAt(int ClientId, int BaseId, int SlotIndex);
	void ReleaseVirtualClientId(int ClientId);

	void SyncTeamToBase(const char *pOwnerLogin);
	void OnBaseClaimed(const char *pOwnerLogin, int BaseId);

	void Tick();
	void OnPlayerDeath(int ClientId);
	void OnPlayerDisconnect(int ClientId);
	void OnEntityDestroyed(CBrainTeeEntity *pEntity);
	void OnPlayerHooked(int ClientId, int HookedId);
	void OnPlayerHammerHit(CCharacter *pPlayer, CBrainTeeEntity *pEntity);
	void OnButtonHammerHit(CCharacter *pPlayer, int BaseId);

	static bool IsVirtualClientId(int ClientId) { return ClientId >= VIRTUAL_CLIENT_ID_FIRST && ClientId < MAX_CLIENTS; }

	CGameContext *GameServer() const { return m_pGameContext; }
	const CBrainTeeRegistry &Registry() const { return m_Registry; }
	CBrainTeeAccountManager *Accounts() { return &m_Accounts; }
	const CBrainTeeAccountManager *Accounts() const { return &m_Accounts; }
	CBrainTeeBaseManager *Bases() { return &m_Bases; }
	const CBrainTeeBaseManager *Bases() const { return &m_Bases; }
	CBrainTeeMount *Mount() { return &m_Mount; }
	int NumEntities() const { return (int)m_vpEntities.size(); }
	int MapTileWidth() const { return m_MapTileWidth; }
	int MapTileAt(int TileX, int TileY) const;
};

#endif
