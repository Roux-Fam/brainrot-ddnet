#include "braintee_manager.h"

#include "braintee_debug.h"
#include "braintee_entity.h"
#include "braintee_tiles.h"

#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <base/log.h>
#include <base/time.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/layers.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/gameworld.h>
#include <game/server/player.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

#include <game/prng.h>

static constexpr int BRAINTEE_UPGRADE_MAX_LEVEL = 10;
static constexpr int BRAINTEE_BASE_DOOR_SECONDS = 30;
static constexpr int BRAINTEE_BASE_TIMER_SECONDS_PER_LEVEL = 10;
static constexpr int BRAINTEE_HAMMER_STRENGTH_PERCENT_PER_LEVEL = 3;
static constexpr int BRAINTEE_HAMMER_CRIT_CHANCE_PERCENT_PER_LEVEL = 2;
static constexpr int BRAINTEE_HAMMER_CRIT_POWER_PERCENT_PER_LEVEL = 10;
static constexpr int s_aBaseTimerUpgradeCosts[BRAINTEE_UPGRADE_MAX_LEVEL] = {750, 1800, 4000, 9000, 20000, 45000, 100000, 220000, 500000, 1100000};
static constexpr int s_aHammerStrengthUpgradeCosts[BRAINTEE_UPGRADE_MAX_LEVEL] = {2000, 4500, 9000, 18000, 40000, 85000, 180000, 380000, 780000, 1300000};
static constexpr int s_aHammerCritChanceUpgradeCosts[BRAINTEE_UPGRADE_MAX_LEVEL] = {4000, 9000, 18000, 40000, 85000, 180000, 380000, 750000, 1300000, 2000000};
static constexpr int s_aHammerCritPowerUpgradeCosts[BRAINTEE_UPGRADE_MAX_LEVEL] = {3000, 7000, 14000, 30000, 65000, 140000, 300000, 620000, 1100000, 1600000};
static constexpr int BRAINTEE_BASE_SHOTGUN_COST = 2500;
static constexpr int BRAINTEE_BASE_GRENADE_COST = 9000;
static constexpr int BRAINTEE_BASE_LASER_COST = 30000;
static constexpr int BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE = 50;
static constexpr int64_t BRAINTEE_CUSTOM_WEAPON_SECONDS = 3 * 24 * 60 * 60;
static constexpr int64_t BRAINTEE_HAMMER_RENT_SECONDS = 5 * 24 * 60 * 60;
static constexpr int BRAINTEE_WEAPON_VACUUM_COST = 90000;
static constexpr int BRAINTEE_WEAPON_SWAPPER_COST = 140000;
static constexpr int BRAINTEE_WEAPON_HELI_COST = 350000;
static constexpr int BRAINTEE_WEAPON_GORGONE_COST = 220000;
static constexpr int BRAINTEE_WEAPON_TELEKINESIS_COST = 260000;
static constexpr int BRAINTEE_DONATE_MODERATOR_RUBLES = 500;
static constexpr int BRAINTEE_DONATE_DOOR_TOKEN_RUBLES = 25;
static constexpr int BRAINTEE_DONATE_VIP_RUBLES = 150;
static constexpr int BRAINTEE_SERVER_LUCK_SECONDS = 15 * 60;
static constexpr int BRAINTEE_VIP_DOOR_BONUS_SECONDS = 60;

static int BrainTeeClampUpgradeLevel(int Level)
{
	return std::clamp(Level, 0, BRAINTEE_UPGRADE_MAX_LEVEL);
}

static bool BrainTeeIsActiveUntil(int64_t Until)
{
	return Until > time_timestamp();
}

static int64_t BrainTeeExtendUntil(int64_t Until, int64_t Duration)
{
	return std::max<int64_t>(Until, time_timestamp()) + Duration;
}

static const char *BrainTeeRarityNameRu(EBrainTeeRarity Rarity)
{
	switch(Rarity)
	{
	case EBrainTeeRarity::BASIC: return "Базовая";
	case EBrainTeeRarity::COMMON: return "Обычная";
	case EBrainTeeRarity::RARE: return "Редкая";
	case EBrainTeeRarity::EPIC: return "Эпическая";
	case EBrainTeeRarity::LEGENDARY: return "Легендарная";
	case EBrainTeeRarity::MYTHIC: return "Мифическая";
	case EBrainTeeRarity::BRAINROT_GOD: return "Brainrot God";
	case EBrainTeeRarity::SECRET: return "Секретная";
	case EBrainTeeRarity::NUM:
	default: return "Неизвестная";
	}
}

static const char *BrainTeeMutationNameRu(EBrainTeeMutation Mutation)
{
	switch(Mutation)
	{
	case EBrainTeeMutation::RAINBOW: return "Радужная";
	case EBrainTeeMutation::RADIATION: return "Радиация";
	case EBrainTeeMutation::FIRE: return "Огненная";
	case EBrainTeeMutation::NONE:
	default: return "Нет";
	}
}

void BrainTeeRepairWorldSwitchers(CGameContext *pGameContext)
{
	if(!pGameContext)
		return;

	const int HighestSwitchNumber = pGameContext->Collision() ? pGameContext->Collision()->m_HighestSwitchNumber : 0;
	std::vector<SSwitchers> &Switchers = pGameContext->Switchers();

	BrainTeeDbg("RepairWorldSwitchers: highest map switch %d, vector size before %d",
		HighestSwitchNumber, (int)Switchers.size());

	if(HighestSwitchNumber <= 0)
	{
		Switchers.clear();
		BrainTeeDbg("RepairWorldSwitchers: done, vector size 0");
		return;
	}

	const int TargetSize = HighestSwitchNumber + 1;
	if((int)Switchers.size() < TargetSize)
	{
		const int OldSize = (int)Switchers.size();
		Switchers.resize(TargetSize);
		for(int i = OldSize; i < TargetSize; i++)
		{
			Switchers[i].m_Initial = true;
			for(int j = 0; j < NUM_DDRACE_TEAMS; j++)
			{
				Switchers[i].m_aStatus[j] = true;
				Switchers[i].m_aEndTick[j] = 0;
				Switchers[i].m_aType[j] = 0;
				Switchers[i].m_aLastUpdateTick[j] = 0;
			}
		}
	}

	BrainTeeDbg("RepairWorldSwitchers: done, vector size %d", (int)Switchers.size());
}

void BrainTeeActivateDoorSwitchFilter(CGameContext *pGameContext)
{
	if(!pGameContext)
		return;
	extern bool BrainTeeDoorSwitchFilter(unsigned char SwitchNumber, int ClientId, bool DefaultActive);
	SetBrainTeeDoorSwitchFilter(BrainTeeDoorSwitchFilter);
	BrainTeeDbg("door switch filter activated");
}

void BrainTeeDeactivateDoorSwitchFilter()
{
	SetBrainTeeDoorSwitchFilter(nullptr);
	BrainTeeDbg("door switch filter deactivated");
}

void CBrainTeeManager::Init(CGameContext *pGameContext)
{
	BrainTeeDbg("Init: begin");
	m_pGameContext = pGameContext;
	Reset();
	m_MapTiles.clear();
	m_MapTileWidth = 0;
	m_MapTileHeight = 0;
	BrainTeeDbg("Init: bases.Init");
	m_Bases.Init(pGameContext);
	m_Mount.ClearAll();
	BrainTeeDbg("Init: accounts.LoadFromDisk");
	m_Accounts.Init(pGameContext->Storage());
	BrainTeeDbg("Init: reload config");
	ReloadConfig();
	m_Spawner.Init(&m_Registry, m_pGameContext->m_World.m_Core.m_pPrng);
	if(m_Registry.IsLoaded())
		log_info("braintee", "ready (%d definitions)", (int)m_Registry.Definitions().size());
	BrainTeeDbg("Init: done");
}

bool CBrainTeeManager::ReloadConfig()
{
	if(!m_pGameContext)
		return false;
	return m_Registry.Load(m_pGameContext->Storage(), g_Config.m_SvBrainTeeFile);
}

void CBrainTeeManager::Reset()
{
	m_vpEntities.clear();
	m_vSpawnPoints.clear();
	m_LastGlobalHardRollTick = 0;
	mem_zero(m_aVirtualClientIdsUsed, sizeof(m_aVirtualClientIdsUsed));
}

void CBrainTeeManager::PrepareMapShutdown()
{
	BrainTeeDbg("PrepareMapShutdown: begin");
	BrainTeeDeactivateDoorSwitchFilter();
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		OnPlayerDisconnect(ClientId);

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(m_Mount.Get(ClientId) && m_Mount.Get(ClientId)->m_Active)
			m_Mount.Dismount(*this, ClientId);
	}
	m_Mount.ClearAll();

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity)
			continue;
		pEntity->UnregisterWorldCore();
	}

	m_vpEntities.clear();
	m_vSpawnPoints.clear();
	m_MapTiles.clear();
	m_MapTileWidth = 0;
	m_MapTileHeight = 0;
	mem_zero(m_aVirtualClientIdsUsed, sizeof(m_aVirtualClientIdsUsed));
	BrainTeeDbg("PrepareMapShutdown: done");
}

void CBrainTeeManager::BuildBases()
{
	BrainTeeDbg("BuildBases: begin");

	BrainTeeDbg("BuildBases: ScanMapTiles");
	ScanMapTiles();
	BrainTeeDbg("BuildBases: bases.Init");
	m_Bases.Init(m_pGameContext);
	BrainTeeDbg("BuildBases: BuildFromMap");
	m_Bases.BuildFromMap();
	BrainTeeDbg("BuildBases: RestoreOwnership (%d accounts)", (int)m_Accounts.Accounts().size());
	m_Bases.RestoreOwnership(m_Accounts);
	for(const auto &Entry : m_Accounts.Accounts())
	{
		const SBrainTeeAccount &Acc = Entry.second;
		if(Acc.m_OwnsBase && Acc.m_BaseId >= 0)
		{
			BrainTeeDbg("BuildBases: restore '%s' base_id=%d saved_braintees=%d",
				Acc.m_aLogin, Acc.m_BaseId, (int)Acc.m_SavedBaseBrainTees.size());
			SyncTeamToBase(Acc.m_aLogin);
			LoadBaseBrainTees(Acc.m_aLogin, Acc.m_BaseId);
		}
	}
	BrainTeeDbg("BuildBases: RegisterMapSpawns");
	RegisterMapSpawns();
	if(m_pGameContext)
		m_Bases.SpawnDoorEntities();
	if(m_pGameContext)
		BrainTeeActivateDoorSwitchFilter(m_pGameContext);
	BrainTeeDbg("BuildBases: done");
	if(m_pGameContext)
		BrainTeeRepairWorldSwitchers(m_pGameContext);
}

void CBrainTeeManager::ScanMapTiles()
{
	m_MapTiles.clear();
	m_MapTileWidth = 0;
	m_MapTileHeight = 0;

	if(!m_pGameContext)
		return;

	CLayers *pLayers = m_pGameContext->Layers();
	CCollision *pCollision = m_pGameContext->Collision();
	if(!pLayers || !pLayers->Map() || !pCollision)
		return;

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	m_MapTileWidth = Width;
	m_MapTileHeight = Height;

	// BrainTee markers may live in an ordinary (design) tiles layer rather than
	// the game layer, so scan every non-entity tiles layer for them. This keeps
	// collision/physics untouched (we never overwrite the game layer).
	for(int GroupIndex = 0; GroupIndex < pLayers->NumGroups(); GroupIndex++)
	{
		const CMapItemGroup *pGroup = pLayers->GetGroup(GroupIndex);
		if(!pGroup)
			continue;

		const int OffsetX = pGroup->m_OffsetX / 32;
		const int OffsetY = pGroup->m_OffsetY / 32;

		for(int LayerIndex = 0; LayerIndex < pGroup->m_NumLayers; LayerIndex++)
		{
			const CMapItemLayer *pLayer = pLayers->GetLayer(pGroup->m_StartLayer + LayerIndex);
			if(!pLayer || pLayer->m_Type != LAYERTYPE_TILES)
				continue;

			const CMapItemLayerTilemap *pTilemap = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
			if(pTilemap->m_Flags & (TILESLAYERFLAG_GAME | TILESLAYERFLAG_TELE | TILESLAYERFLAG_SPEEDUP | TILESLAYERFLAG_FRONT | TILESLAYERFLAG_SWITCH | TILESLAYERFLAG_TUNE))
				continue;

			const int LayerWidth = pTilemap->m_Width;
			const int LayerHeight = pTilemap->m_Height;
			const CTile *pTiles = static_cast<CTile *>(pLayers->Map()->GetData(pTilemap->m_Data));
			if(!pTiles)
				continue;

			for(int y = 0; y < LayerHeight; y++)
			{
				for(int x = 0; x < LayerWidth; x++)
				{
					const int Index = pTiles[y * LayerWidth + x].m_Index;
					if(!BrainTeeTiles::IsBrainTeeTile(Index))
						continue;

					const int WorldX = x + OffsetX;
					const int WorldY = y + OffsetY;
					if(WorldX < 0 || WorldY < 0 || WorldX >= Width || WorldY >= Height)
						continue;

					m_MapTiles[WorldY * Width + WorldX] = Index;
				}
			}
		}
	}

	// Some maps paint BrainTee markers on the game layer instead of a design layer.
	const CTile *pGameTiles = pCollision->GameLayer();
	if(pGameTiles)
	{
		for(int Y = 0; Y < Height; Y++)
		{
			for(int X = 0; X < Width; X++)
			{
				const int Index = pGameTiles[Y * Width + X].m_Index;
				if(!BrainTeeTiles::IsBrainTeeTile(Index))
					continue;

				const int Key = Y * Width + X;
				if(m_MapTiles.find(Key) == m_MapTiles.end())
					m_MapTiles[Key] = Index;
			}
		}
	}

	int NumBases = 0;
	int NumDoorTop = 0;
	int NumDoorBottom = 0;
	int NumButton = 0;
	for(const auto &Entry : m_MapTiles)
	{
		if(BrainTeeTiles::IsBaseTile(Entry.second))
			NumBases++;
		else if(BrainTeeTiles::IsDoorTopTile(Entry.second))
			NumDoorTop++;
		else if(BrainTeeTiles::IsDoorBottomTile(Entry.second))
			NumDoorBottom++;
		else if(BrainTeeTiles::IsButtonTile(Entry.second))
			NumButton++;
	}

	log_info("braintee", "scanned %d braintee tiles from map (base=%d door_top=%d door_bot=%d button=%d)",
		(int)m_MapTiles.size(), NumBases, NumDoorTop, NumDoorBottom, NumButton);
}

int CBrainTeeManager::MapTileAt(int TileX, int TileY) const
{
	if(m_MapTileWidth <= 0 || m_MapTileHeight <= 0 || TileX < 0 || TileY < 0 || TileX >= m_MapTileWidth || TileY >= m_MapTileHeight)
		return 0;
	auto It = m_MapTiles.find(TileY * m_MapTileWidth + TileX);
	return It == m_MapTiles.end() ? 0 : It->second;
}

void CBrainTeeManager::RegisterMapSpawns()
{
	if(m_MapTileWidth <= 0)
		return;

	for(const auto &Entry : m_MapTiles)
	{
		const BrainTeeTiles::ESpawnerType Type = BrainTeeTiles::SpawnerTypeFromGameTile(Entry.second);
		if(Type == BrainTeeTiles::SPAWNER_NONE)
			continue;

		const int X = Entry.first % m_MapTileWidth;
		const int Y = Entry.first / m_MapTileWidth;
		const vec2 Pos(X * 32.0f + 16.0f, Y * 32.0f + 16.0f);

		RegisterSpawnPoint(Type, Pos);
		if(Type == BrainTeeTiles::SPAWNER_NORMAL)
			SpawnAt(Type, Pos);
	}
	ReconcileVirtualClientIds();
}

int CBrainTeeManager::AllocateVirtualClientId()
{
	for(int i = 0; i < VIRTUAL_CLIENT_ID_COUNT; i++)
	{
		if(m_aVirtualClientIdsUsed[i])
			continue;
		m_aVirtualClientIdsUsed[i] = true;
		return VIRTUAL_CLIENT_ID_FIRST + i;
	}
	return -1;
}

bool CBrainTeeManager::MountOwnsVirtualId(int VirtualClientId) const
{
	if(VirtualClientId < 0)
		return false;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SBrainTeeMountState *pMount = m_Mount.Get(ClientId);
		if(pMount && pMount->m_Active && pMount->m_VirtualClientId == VirtualClientId)
			return true;
	}
	return false;
}

void CBrainTeeManager::ReconcileVirtualClientIds()
{
	mem_zero(m_aVirtualClientIdsUsed, sizeof(m_aVirtualClientIdsUsed));

	for(const CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;

		const int Index = pEntity->VirtualClientId() - VIRTUAL_CLIENT_ID_FIRST;
		if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
			m_aVirtualClientIdsUsed[Index] = true;
	}

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SBrainTeeMountState *pMount = m_Mount.Get(ClientId);
		if(!pMount || !pMount->m_Active)
			continue;

		const int Index = pMount->m_VirtualClientId - VIRTUAL_CLIENT_ID_FIRST;
		if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
			m_aVirtualClientIdsUsed[Index] = true;
	}
}

void CBrainTeeManager::ReleaseVirtualClientId(int ClientId)
{
	const int Index = ClientId - VIRTUAL_CLIENT_ID_FIRST;
	if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
		m_aVirtualClientIdsUsed[Index] = false;
}

void CBrainTeeManager::OnEntityDestroyed(CBrainTeeEntity *pEntity)
{
	if(!pEntity)
		return;

	if(!MountOwnsVirtualId(pEntity->VirtualClientId()))
		ReleaseVirtualClientId(pEntity->VirtualClientId());

	auto It = std::find(m_vpEntities.begin(), m_vpEntities.end(), pEntity);
	if(It != m_vpEntities.end())
		m_vpEntities.erase(It);
}

bool CBrainTeeManager::HasSpawnAt(vec2 Pos) const
{
	for(const CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(pEntity && !pEntity->IsMarkedForDestroy() && distance(pEntity->m_Pos, Pos) < 1.0f)
			return true;
	}
	return false;
}

void CBrainTeeManager::RegisterSpawnPoint(BrainTeeTiles::ESpawnerType Type, vec2 Pos)
{
	if(Type == BrainTeeTiles::SPAWNER_NONE || !m_pGameContext)
		return;

	for(const SSpawnPoint &Point : m_vSpawnPoints)
	{
		if(distance(Point.m_Pos, Pos) < 1.0f)
			return;
	}

	SSpawnPoint Point;
	Point.m_Pos = Pos;
	Point.m_Type = Type;
	Point.m_LastSpawnTick = m_pGameContext->Server()->Tick();
	m_vSpawnPoints.push_back(Point);
}

void CBrainTeeManager::ProcessSpawns()
{
	if(!m_pGameContext || m_vSpawnPoints.empty())
		return;

	ReconcileVirtualClientIds();

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int SpawnIntervalTicks = SPAWN_INTERVAL_SECONDS * m_pGameContext->Server()->TickSpeed();

	for(SSpawnPoint &Point : m_vSpawnPoints)
	{
		if(Point.m_Type != BrainTeeTiles::SPAWNER_NORMAL)
			continue;

		if(!Point.m_SpawnedOnce)
			continue;

		if(Point.m_LastSpawnTick < 0 || CurrentTick - Point.m_LastSpawnTick >= SpawnIntervalTicks)
		{
			SpawnAt(Point.m_Type, Point.m_Pos);
			Point.m_LastSpawnTick = CurrentTick;
		}
	}
}

void CBrainTeeManager::ProcessGlobalHardSpawn()
{
	if(!m_pGameContext || !m_Registry.IsLoaded())
		return;

	CPrng *pPrng = m_pGameContext->m_World.m_Core.m_pPrng;
	if(!pPrng)
		return;

	std::vector<int> HardIndices;
	for(int i = 0; i < (int)m_vSpawnPoints.size(); i++)
	{
		if(m_vSpawnPoints[i].m_Type == BrainTeeTiles::SPAWNER_HARD)
			HardIndices.push_back(i);
	}
	if(HardIndices.empty())
		return;

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int HardIntervalTicks = HARD_SPAWN_INTERVAL_SECONDS * m_pGameContext->Server()->TickSpeed();
	if(m_LastGlobalHardRollTick > 0 && CurrentTick - m_LastGlobalHardRollTick < HardIntervalTicks)
		return;
	m_LastGlobalHardRollTick = CurrentTick;

	if((int)(pPrng->RandomBits() % HARD_SPAWN_ROLL_DENOMINATOR) != 0)
		return;

	const int Pick = (int)(pPrng->RandomBits() % (unsigned)HardIndices.size());
	SpawnHard(m_vSpawnPoints[HardIndices[Pick]].m_Pos);
}

int CBrainTeeManager::FindDefinitionIndex(const SBrainTeeDefinition &Def) const
{
	const auto &Defs = m_Registry.Definitions();
	for(int i = 0; i < (int)Defs.size(); i++)
	{
		if(str_comp(Defs[i].m_aId, Def.m_aId) == 0)
			return i;
	}
	return -1;
}

bool CBrainTeeManager::SpawnDefinitionAt(const SBrainTeeDefinition &Def, vec2 Pos, EBrainTeeMutation Mutation, bool Broadcast)
{
	if(HasSpawnAt(Pos))
		return false;

	const int VirtualClientId = AllocateVirtualClientId();
	if(VirtualClientId < 0)
		return false;

	const int DefIndex = FindDefinitionIndex(Def);
	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, Def, DefIndex, VirtualClientId, Mutation);
	m_vpEntities.push_back(pEntity);

	for(SSpawnPoint &Point : m_vSpawnPoints)
	{
		if(distance(Point.m_Pos, Pos) < 1.0f)
			Point.m_SpawnedOnce = true;
	}

	if(Broadcast)
	{
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "Заспавнился редкий брейнти '%s'!", Def.m_aName);
		m_pGameContext->SendChat(-1, TEAM_ALL, aBuf);
	}

	log_debug("braintee", "spawned '%s' at (%.0f, %.0f) as client %d", Def.m_aName, Pos.x, Pos.y, VirtualClientId);
	return true;
}

void CBrainTeeManager::SpawnAt(BrainTeeTiles::ESpawnerType Type, vec2 Pos)
{
	if(!m_Registry.IsLoaded())
		return;

	SBrainTeeDefinition Def;
	EBrainTeeMutation Mutation = EBrainTeeMutation::NONE;
	if(Type == BrainTeeTiles::SPAWNER_HARD)
	{
		if(!m_Spawner.PickHardDefinition(Def, Mutation))
			return;
		SpawnDefinitionAt(Def, Pos, Mutation, true);
		return;
	}

	if(!m_Spawner.PickDefinition(Def, Mutation))
	{
		log_warn("braintee", "no braintee definition at (%.0f, %.0f)", Pos.x, Pos.y);
		return;
	}

	SpawnDefinitionAt(Def, Pos, Mutation, false);
}

bool CBrainTeeManager::SpawnById(const char *pId, vec2 Pos, bool Broadcast)
{
	if(!m_Registry.IsLoaded() || !pId)
		return false;

	SBrainTeeDefinition Def;
	if(!m_Spawner.PickById(pId, Def))
		return false;

	return SpawnDefinitionAt(Def, Pos, EBrainTeeMutation::NONE, Broadcast);
}

bool CBrainTeeManager::SpawnHard(vec2 Pos)
{
	if(!m_Registry.IsLoaded())
		return false;

	SBrainTeeDefinition Def;
	EBrainTeeMutation Mutation = EBrainTeeMutation::NONE;
	if(!m_Spawner.PickHardDefinition(Def, Mutation))
		return false;

	return SpawnDefinitionAt(Def, Pos, Mutation, true);
}

void CBrainTeeManager::OnSpawnTile(int EntityIndex, vec2 Pos)
{
	const BrainTeeTiles::ESpawnerType Type = BrainTeeTiles::SpawnerTypeFromEntity(EntityIndex);
	if(Type != BrainTeeTiles::SPAWNER_NONE)
	{
		RegisterSpawnPoint(Type, Pos);
		if(Type == BrainTeeTiles::SPAWNER_NORMAL)
			SpawnAt(Type, Pos);
	}
}

void CBrainTeeManager::OnGameTile(int TileIndex, vec2 Pos)
{
	const BrainTeeTiles::ESpawnerType Type = BrainTeeTiles::SpawnerTypeFromGameTile(TileIndex);
	if(Type != BrainTeeTiles::SPAWNER_NONE)
	{
		RegisterSpawnPoint(Type, Pos);
		if(Type == BrainTeeTiles::SPAWNER_NORMAL)
			SpawnAt(Type, Pos);
	}
}

CBrainTeeEntity *CBrainTeeManager::FindByVirtualClientId(int VirtualClientId) const
{
	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(pEntity && !pEntity->IsMarkedForDestroy() && pEntity->VirtualClientId() == VirtualClientId)
			return pEntity;
	}
	return nullptr;
}

CBrainTeeEntity *CBrainTeeManager::FindBasedAt(int BaseId, int SlotIndex) const
{
	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() == CBrainTeeEntity::EState::BASED && pEntity->BaseId() == BaseId && pEntity->SlotIndex() == SlotIndex)
			return pEntity;
	}
	return nullptr;
}

bool CBrainTeeManager::PlayerCarriesBrainTee(int ClientId) const
{
	return m_Mount.Get(ClientId) && m_Mount.Get(ClientId)->m_Active;
}

bool CBrainTeeManager::PlayerOwnsClaimedBrainTee(int ClientId) const
{
	for(const CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() == CBrainTeeEntity::EState::CLAIMED && pEntity->CarrierClientId() == ClientId)
			return true;
	}
	return false;
}

bool CBrainTeeManager::IsOnRichHookTile(vec2 Pos) const
{
	const int TileX = (int)Pos.x / 32;
	const int TileY = (int)Pos.y / 32;
	return BrainTeeTiles::IsRichHookTile(MapTileAt(TileX, TileY));
}

void CBrainTeeManager::ProcessHookDenials()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
		if(!pPlayer)
			continue;

		const int HookedId = pPlayer->Core()->HookedPlayer();
		if(!IsVirtualClientId(HookedId))
			continue;

		CBrainTeeEntity *pBrainTee = FindByVirtualClientId(HookedId);
		if(!pBrainTee)
			continue;

		if(pBrainTee->State() == CBrainTeeEntity::EState::CARRIED && pBrainTee->CarrierClientId() == ClientId)
			continue;

		if(pBrainTee->State() == CBrainTeeEntity::EState::CLAIMED && pBrainTee->CarrierClientId() == ClientId)
			continue;

		if(pBrainTee->State() == CBrainTeeEntity::EState::BASED)
		{
			pPlayer->ReleaseHook();
			continue;
		}

		if(pBrainTee->State() == CBrainTeeEntity::EState::CLAIMED)
		{
			pPlayer->ReleaseHook();
			continue;
		}

		if(IsOnRichHookTile(pPlayer->m_Pos))
		{
			const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
			const int Balance = pAcc ? pAcc->m_Balance : 0;
			if(Balance < pBrainTee->EffectiveCost())
				pPlayer->ReleaseHook();
		}
	}
}

void CBrainTeeManager::ProcessBaseClaims()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
		if(!pPlayer)
			continue;

		const int BaseId = m_Bases.BaseIdAt(pPlayer->m_Pos);
		if(BaseId < 0)
			continue;

		const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase || pBase->m_aOwnerLogin[0])
			continue;

		m_Bases.TryClaimBase(ClientId, BaseId);
	}
}

void CBrainTeeManager::ProcessIncome()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	if(m_LastIncomeTick > 0 && CurrentTick - m_LastIncomeTick < TickSpeed)
		return;
	m_LastIncomeTick = CurrentTick;

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CBrainTeeEntity::EState::BASED)
			continue;
		if(!pEntity->OwnerLogin()[0])
			continue;

		const int BaseAt = m_Bases.BaseIdAt(pEntity->m_Pos);
		if(BaseAt != pEntity->BaseId() || !m_Bases.IsOwner(BaseAt, pEntity->OwnerLogin()))
			continue;

		const SBrainTeeAccount *pOwner = m_Accounts.GetByLogin(pEntity->OwnerLogin());
		const int Income = pEntity->EffectiveIncome() * (pOwner && pOwner->m_Vip ? 2 : 1);
		pEntity->AddStoredIncome(Income);
	}
}

void CBrainTeeManager::SellBrainTee(CBrainTeeEntity *pEntity, const char *pBaseOwnerLogin, int NotifyClientId)
{
	if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPurchased())
		return;
	if(!pBaseOwnerLogin || !pBaseOwnerLogin[0])
		return;

	const int Stored = pEntity->StoredBalance();
	const SBrainTeeAccount *pOwner = m_Accounts.GetByLogin(pBaseOwnerLogin);
	const int SellPrice = pOwner && pOwner->m_Vip ? pEntity->EffectiveCost() : (int)(pEntity->EffectiveCost() * 0.7f);
	const int Payout = SellPrice + Stored;

	int NotifyId = NotifyClientId;
	if(NotifyId < 0)
	{
		for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		{
			const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
			if(pAcc && str_comp(pAcc->m_aLogin, pBaseOwnerLogin) == 0)
			{
				NotifyId = ClientId;
				break;
			}
		}
	}

	if(Payout > 0)
	{
		if(m_Accounts.AddBalance(pBaseOwnerLogin, Payout))
		{
			if(NotifyId >= 0)
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), "Продано за %d монет (%d + %d накоплено)", Payout, SellPrice, Stored);
				m_pGameContext->SendChatTarget(NotifyId, aBuf);
			}
		}
		else if(NotifyId >= 0)
		{
			m_pGameContext->SendChatTarget(NotifyId, "Ошибка продажи: аккаунт не найден");
		}
	}

	const bool WasBased = pEntity->State() == CBrainTeeEntity::EState::BASED;
	pEntity->ScheduleDestroy();

	if(WasBased)
		PersistBaseInventory(pBaseOwnerLogin);
}

void CBrainTeeManager::ProcessSellTiles()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPurchased())
			continue;
		if(pEntity->SellImmuneUntilTick() >= 0 && CurrentTick <= pEntity->SellImmuneUntilTick())
			continue;
		if(pEntity->State() != CBrainTeeEntity::EState::BASED &&
			pEntity->State() != CBrainTeeEntity::EState::ABANDONED &&
			pEntity->State() != CBrainTeeEntity::EState::CLAIMED)
			continue;

		const int BaseId = m_Bases.FindBaseIdAtSell(pEntity->m_Pos);
		if(BaseId < 0)
			continue;

		const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase || !pBase->m_aOwnerLogin[0])
			continue;

		SellBrainTee(pEntity, pBase->m_aOwnerLogin);
	}
}

void CBrainTeeManager::CollectMoneyOnHit(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->StoredBalance() <= 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return;

	const int Amount = pEntity->TakeStoredBalance();
	if(Amount <= 0)
		return;

	if(!m_Accounts.AddBalance(pAcc->m_aLogin, Amount))
	{
		pEntity->AddStoredIncome(Amount);
		return;
	}

	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "+%d", Amount);
	m_pGameContext->SendChatTarget(ClientId, aBuf);
}

void CBrainTeeManager::ProcessSessionIntegrity()
{
	if(m_pGameContext && m_pGameContext->Server())
		m_Accounts.ProcessDuplicateSessions(m_pGameContext->Server());
}

void CBrainTeeManager::OnPlayerLoggedIn(int ClientId, const char *pLogin)
{
	if(!m_pGameContext || !pLogin || !pLogin[0])
		return;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByLogin(pLogin);
	if(!pAcc)
		return;

	int AuthLevel = AUTHED_NO;
	if(pAcc->m_RconRole == EBrainTeeAccountRole::HEADADMIN)
		AuthLevel = AUTHED_ADMIN;
	else if(pAcc->m_RconRole == EBrainTeeAccountRole::MODERATOR)
		AuthLevel = AUTHED_MOD;
	m_pGameContext->Server()->SetAccountRconAuth(ClientId, AuthLevel, pAcc->m_aLogin);

	CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->m_aTimeoutCode[0] && pAcc->m_AutoLogin)
		m_Accounts.UpdateSessionCredentials(ClientId, m_pGameContext->Server()->ClientAddr(ClientId), pPlayer->m_aTimeoutCode);

	if(pAcc->m_OwnsBase && pAcc->m_BaseId >= 0)
	{
		SyncTeamToBase(pAcc->m_aLogin);
		LoadBaseBrainTees(pAcc->m_aLogin, pAcc->m_BaseId);
	}
}

void CBrainTeeManager::OnTimeoutCode(int ClientId, const char *pTimeoutCode)
{
	if(!m_pGameContext || !pTimeoutCode || !pTimeoutCode[0])
		return;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;
	if(m_pGameContext->Server()->ClientSlotEmpty(ClientId))
		return;

	const NETADDR *pAddr = m_pGameContext->Server()->ClientAddr(ClientId);
	if(m_Accounts.IsLoggedIn(ClientId))
	{
		m_Accounts.UpdateSessionCredentials(ClientId, pAddr, pTimeoutCode);
		return;
	}

	if(!m_Accounts.TryAutoLogin(ClientId, pAddr, pTimeoutCode))
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return;

	OnPlayerLoggedIn(ClientId, pAcc->m_aLogin);

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "Автовход выполнен. Баланс: %d", pAcc->m_Balance);
	m_pGameContext->SendChatTarget(ClientId, aBuf);
}

void CBrainTeeManager::ProcessUnpinPlacement()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() != CBrainTeeEntity::EState::ABANDONED || pEntity->UnpinReadyTick() < 0)
			continue;
		if(CurrentTick > pEntity->UnpinReadyTick())
		{
			pEntity->ClearUnpinReady();
			continue;
		}

		const int BaseId = m_Bases.BaseIdAt(pEntity->m_Pos);
		if(BaseId < 0)
			continue;

		const int SlotIndex = m_Bases.SlotIndexAt(BaseId, pEntity->m_Pos);
		if(SlotIndex < 0)
			continue;
		if(FindBasedAt(BaseId, SlotIndex))
			continue;

		const SBrainTeeAccount *pAcc = nullptr;
		for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		{
			CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
			if(!pPlayer || distance(pPlayer->m_Pos, pEntity->m_Pos) > 64.0f)
				continue;
			pAcc = m_Accounts.GetByClient(ClientId);
			if(pAcc && m_Bases.IsOwner(BaseId, pAcc->m_aLogin))
				break;
			pAcc = nullptr;
		}

		if(!pAcc)
			continue;

		if(!pEntity->IsPurchased())
		{
			const int Cost = pEntity->EffectiveCost();
			if(pAcc->m_Balance < Cost)
				continue;
			m_Accounts.AddBalance(pAcc->m_aLogin, -Cost);
			pEntity->SetPurchased(true);
		}

		pEntity->SetBased(BaseId, SlotIndex, pAcc->m_aLogin, pEntity->IsPurchased());
		const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(pBase)
			pEntity->m_Pos = pBase->m_vSlots[SlotIndex];
		PersistBaseInventory(pAcc->m_aLogin);
	}
}

void CBrainTeeManager::ProcessCarryDrop(int ClientId)
{
	if(!m_Mount.Get(ClientId) || !m_Mount.Get(ClientId)->m_Active)
		return;

	CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
	if(!pPlayer)
	{
		ReturnCarriedBrainTee(ClientId);
		return;
	}

	if(!pPlayer->IsAlive())
		ReturnCarriedBrainTee(ClientId);
}

void CBrainTeeManager::ProcessStolenReturns()
{
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int FreezeReturnTicks = 15 * TickSpeed;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SBrainTeeMountState *pMount = m_Mount.Get(ClientId);
		if(!pMount || !pMount->m_Active || !pMount->m_IsStolen)
			continue;

		CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
		if(!pPlayer || !pPlayer->IsAlive() || pPlayer->m_FreezeTime <= 0)
			continue;

		if(m_pGameContext->Server()->Tick() - pPlayer->Core()->m_FreezeStart >= FreezeReturnTicks)
			ReturnCarriedBrainTee(ClientId);
	}
}

bool CBrainTeeManager::SpawnCarriedBrainTee(const SBrainTeeMountState &Mount, int BaseId, int SlotIndex, int CarrierClientId, bool TransferOwnershipToCarrier)
{
	const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || SlotIndex < 0 || SlotIndex >= (int)pBase->m_vSlots.size())
		return false;
	if(FindBasedAt(BaseId, SlotIndex))
		return false;

	vec2 Pos = pBase->m_vSlots[SlotIndex];
	if(HasSpawnAt(Pos))
		return false;

	const char *pOwnerLogin = Mount.m_aBrainTeeOwnerLogin;
	if(Mount.m_IsStolen && TransferOwnershipToCarrier)
	{
		const SBrainTeeAccount *pCarrierAcc = m_Accounts.GetByClient(CarrierClientId);
		if(!pCarrierAcc)
			return false;
		pOwnerLogin = pCarrierAcc->m_aLogin;
	}

	const int VirtualClientId = AllocateVirtualClientId();
	if(VirtualClientId < 0)
		return false;

	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, Mount.m_Definition, Mount.m_DefinitionIndex, VirtualClientId, Mount.m_Mutation);
	m_vpEntities.push_back(pEntity);
	pEntity->SetBased(BaseId, SlotIndex, pOwnerLogin, Mount.m_Purchased);
	if(Mount.m_StoredBalance > 0)
		pEntity->AddStoredIncome(Mount.m_StoredBalance);
	if(pOwnerLogin && pOwnerLogin[0])
		PersistBaseInventory(pOwnerLogin);
	return true;
}

bool CBrainTeeManager::ReturnCarriedBrainTee(int ClientId)
{
	const SBrainTeeMountState *pMount = m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active)
		return false;

	int BaseId = m_Bases.BaseIdForOwner(pMount->m_aBrainTeeOwnerLogin);
	if(BaseId < 0)
		BaseId = pMount->m_OriginalBaseId;

	int SlotIndex = pMount->m_OriginalSlotIndex;
	if(BaseId < 0)
	{
		m_Mount.Dismount(*this, ClientId);
		return false;
	}

	if(SlotIndex < 0 || FindBasedAt(BaseId, SlotIndex))
	{
		SlotIndex = -1;
		const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(pBase)
		{
			for(int i = 0; i < (int)pBase->m_vSlots.size(); i++)
			{
				if(!FindBasedAt(BaseId, i))
				{
					SlotIndex = i;
					break;
				}
			}
		}
	}

	if(SlotIndex < 0)
	{
		m_Mount.Dismount(*this, ClientId);
		return false;
	}

	const SBrainTeeMountState MountCopy = *pMount;
	if(!SpawnCarriedBrainTee(MountCopy, BaseId, SlotIndex, ClientId, false))
	{
		m_Mount.Dismount(*this, ClientId);
		return false;
	}

	m_Mount.Dismount(*this, ClientId);
	return true;
}

bool CBrainTeeManager::PlaceCarriedAt(int ClientId, int BaseId, int SlotIndex)
{
	const SBrainTeeMountState *pMount = m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active)
		return false;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return false;

	const int CarrierBaseId = m_Bases.BaseIdForOwner(pAcc->m_aLogin);
	if(pMount->m_IsStolen)
	{
		if(CarrierBaseId < 0 || BaseId != CarrierBaseId)
			return false;
	}
	else
	{
		const int OwnerBaseId = m_Bases.BaseIdForOwner(pMount->m_aBrainTeeOwnerLogin);
		const bool OnCarrierBase = CarrierBaseId >= 0 && BaseId == CarrierBaseId;
		const bool OnOwnerBase = OwnerBaseId >= 0 && BaseId == OwnerBaseId &&
			m_Accounts.AreTeammates(pMount->m_aBrainTeeOwnerLogin, pAcc->m_aLogin);
		if(!OnCarrierBase && !OnOwnerBase)
			return false;
	}

	if(!SpawnCarriedBrainTee(*pMount, BaseId, SlotIndex, ClientId, pMount->m_IsStolen))
		return false;

	m_Mount.Dismount(*this, ClientId);
	return true;
}

void CBrainTeeManager::TryBuyAndClaim(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();

	if(PlayerCarriesBrainTee(ClientId))
	{
		m_pGameContext->SendChatTarget(ClientId, "You are already carrying a stolen braintee");
		return;
	}

	if(PlayerOwnsClaimedBrainTee(ClientId))
	{
		m_pGameContext->SendChatTarget(ClientId, "You already own a braintee");
		return;
	}

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		m_pGameContext->SendChatTarget(ClientId, "Login to buy braintees");
		return;
	}

	const int Cost = pEntity->EffectiveCost();
	if(!pEntity->IsPurchased())
	{
		if(pAcc->m_Balance < Cost)
		{
			char aBuf[64];
			str_format(aBuf, sizeof(aBuf), "не хватает %d", Cost);
			m_pGameContext->SendChatTarget(ClientId, aBuf);
			return;
		}

		SBrainTeeAccount *pMutable = m_Accounts.GetByClient(ClientId);
		m_Accounts.AddBalance(pMutable->m_aLogin, -Cost);
		pEntity->SetPurchased(true);

		const SBrainTeeAccount *pUpdated = m_Accounts.GetByClient(ClientId);
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "-%d [%d]", Cost, pUpdated ? pUpdated->m_Balance : 0);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
	}

	pEntity->SetClaimed(ClientId, pAcc->m_aLogin);
}

void CBrainTeeManager::ReleaseClaim(CBrainTeeEntity *pEntity)
{
	if(!pEntity || pEntity->State() != CBrainTeeEntity::EState::CLAIMED)
		return;

	pEntity->ReleaseToNeutral(m_pGameContext->Server()->Tick());
}

void CBrainTeeManager::ReleaseClaimByOwner(int ClientId)
{
	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() == CBrainTeeEntity::EState::CLAIMED && pEntity->CarrierClientId() == ClientId)
			ReleaseClaim(pEntity);
	}
}

void CBrainTeeManager::ProcessClaimedRelease()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int FreezeReleaseTicks = CBrainTeeEntity::CLAIM_FREEZE_RELEASE_SECONDS * TickSpeed;

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CBrainTeeEntity::EState::CLAIMED)
			continue;

		const int ClientId = pEntity->CarrierClientId();
		CCharacter *pCarrier = m_pGameContext->GetPlayerChar(ClientId);
		if(!pCarrier || !pCarrier->IsAlive())
		{
			ReleaseClaim(pEntity);
			continue;
		}

		if(pCarrier->Core()->m_IsInFreeze)
		{
			if(pEntity->ClaimFreezeStartTick() < 0)
				pEntity->SetClaimFreezeStartTick(CurrentTick);
			else if(CurrentTick - pEntity->ClaimFreezeStartTick() >= FreezeReleaseTicks)
				ReleaseClaim(pEntity);
		}
		else
		{
			pEntity->SetClaimFreezeStartTick(-1);
		}

		const float Dist = distance(pCarrier->m_Pos, pEntity->m_Pos);
		if(Dist > (float)CBrainTeeEntity::CLAIM_MAX_DISTANCE)
			ReleaseClaim(pEntity);
	}
}

void CBrainTeeManager::ProcessClaimedPlacement()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CBrainTeeEntity::EState::CLAIMED)
			continue;

		if(pEntity->SellImmuneUntilTick() >= 0 && CurrentTick <= pEntity->SellImmuneUntilTick())
			continue;

		const int ClientId = pEntity->CarrierClientId();
		const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pAcc || pAcc->m_BaseId < 0)
			continue;

		const int BaseId = m_Bases.BaseIdAt(pEntity->m_Pos);
		if(BaseId < 0 || !m_Bases.CanUseBase(BaseId, pAcc->m_aLogin))
			continue;

		const int SlotIndex = m_Bases.SlotIndexAt(BaseId, pEntity->m_Pos);
		if(SlotIndex < 0 || FindBasedAt(BaseId, SlotIndex))
			continue;

		const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase)
			continue;

		const vec2 SlotPos = pBase->m_vSlots[SlotIndex];
		pEntity->m_Pos = SlotPos;
		pEntity->Core().m_Pos = SlotPos;
		pEntity->Core().m_Vel = vec2(0, 0);
		pEntity->SetBased(BaseId, SlotIndex, pAcc->m_aLogin, pEntity->IsPurchased());
		PersistBaseInventory(pAcc->m_aLogin);
	}
}

void CBrainTeeManager::TryStealFromBase(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CBrainTeeEntity::EState::BASED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		m_pGameContext->SendChatTarget(ClientId, "Login to steal braintees");
		return;
	}

	if(str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0)
		return;
	if(m_Accounts.AreTeammates(pEntity->OwnerLogin(), pAcc->m_aLogin))
		return;

	pEntity->RegisterHammerHit(m_pGameContext->Server()->Tick());
	if(pEntity->HammerHits() < CBrainTeeEntity::STEAL_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Кража: %d/%d", pEntity->HammerHits(), CBrainTeeEntity::STEAL_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	if(PlayerCarriesBrainTee(ClientId))
		return;

	if(m_Mount.TryMount(pPlayer, pEntity, true))
	{
		const int VictimClientId = m_Accounts.FindClientByLogin(pEntity->OwnerLogin());
		if(VictimClientId >= 0)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "%s крадёт ваш braintee!", m_pGameContext->Server()->ClientName(ClientId));
			m_pGameContext->SendBroadcast(aBuf, VictimClientId);
		}

		pEntity->SetCarried(ClientId);
		pEntity->ScheduleDestroy();
		PersistBaseInventory(pEntity->OwnerLogin());
	}
}

void CBrainTeeManager::TryTeammateUnpin(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CBrainTeeEntity::EState::BASED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0)
		return;
	if(!m_Accounts.AreTeammates(pEntity->OwnerLogin(), pAcc->m_aLogin))
		return;

	pEntity->RegisterUnpinHit(m_pGameContext->Server()->Tick());
	CollectMoneyOnHit(pPlayer, pEntity);
	if(pEntity->UnpinHammerHits() < CBrainTeeEntity::OWNER_HAMMER_HITS)
		return;

	pEntity->Abandon(m_pGameContext->Server()->Tick(), CBrainTeeEntity::EAbandonReason::OWNER_REMOVED);
	pEntity->SetUnpinReady(m_pGameContext->Server()->Tick());
	PersistBaseInventory(pEntity->OwnerLogin());
}

void CBrainTeeManager::TryCollectFarm(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CBrainTeeEntity::EState::BASED)
		return;
	if(pEntity->StoredBalance() <= 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) != 0)
		return;

	const int Amount = pEntity->TakeStoredBalance();
	if(Amount <= 0)
		return;
	if(!m_Accounts.AddBalance(pAcc->m_aLogin, Amount))
	{
		pEntity->AddStoredIncome(Amount);
		return;
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "Собрано %d монет с braintee", Amount);
	m_pGameContext->SendChatTarget(ClientId, aBuf);

	const CClientMask EventMask = m_pGameContext->m_pController->GetMaskForPlayerWorldEvent(ClientId);
	m_pGameContext->CreateHammerHit(pEntity->m_Pos, EventMask);
	m_pGameContext->CreateSound(pEntity->m_Pos, SOUND_HAMMER_FIRE, EventMask);
}

void CBrainTeeManager::TryOwnerUnpin(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CBrainTeeEntity::EState::BASED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return;

	const bool IsEntityOwner = pEntity->OwnerLogin()[0] && str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0;
	const bool IsBaseOwner = pEntity->BaseId() >= 0 && m_Bases.IsOwner(pEntity->BaseId(), pAcc->m_aLogin);
	if(!IsEntityOwner && !IsBaseOwner)
		return;

	pEntity->RegisterUnpinHit(m_pGameContext->Server()->Tick());
	CollectMoneyOnHit(pPlayer, pEntity);
	if(pEntity->UnpinHammerHits() < CBrainTeeEntity::OWNER_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Снятие со стойки: %d/%d", pEntity->UnpinHammerHits(), CBrainTeeEntity::OWNER_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	pEntity->SetClaimed(ClientId, pAcc->m_aLogin, true);
	m_pGameContext->SendChatTarget(ClientId, "Braintee снят со стойки");
	PersistBaseInventory(pAcc->m_aLogin);
}

void CBrainTeeManager::TryOwnerDropClaim(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CBrainTeeEntity::EState::CLAIMED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	if(pEntity->CarrierClientId() != ClientId)
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) != 0)
		return;

	pEntity->RegisterUnpinHit(m_pGameContext->Server()->Tick());
	if(pEntity->UnpinHammerHits() < CBrainTeeEntity::OWNER_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Бросить braintee: %d/%d", pEntity->UnpinHammerHits(), CBrainTeeEntity::OWNER_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	if(pPlayer->Core()->HookedPlayer() == pEntity->VirtualClientId())
		pPlayer->ReleaseHook();

	ReleaseClaim(pEntity);
	m_pGameContext->SendChatTarget(ClientId, "Braintee брошен");
}

void CBrainTeeManager::OnPlayerHammerHit(CCharacter *pPlayer, CBrainTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || !pEntity->CanBeHitBy(pPlayer->GetPlayer()->GetCid()))
		return;

	if(pEntity->State() == CBrainTeeEntity::EState::BASED)
	{
		const int ClientId = pPlayer->GetPlayer()->GetCid();
		const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pAcc)
		{
			m_pGameContext->SendChatTarget(ClientId, "Login to interact with braintees");
			return;
		}

		const bool IsEntityOwner = pEntity->OwnerLogin()[0] && str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0;
		if(IsEntityOwner)
		{
			TryOwnerUnpin(pPlayer, pEntity);
		}
		else if(m_Accounts.AreTeammates(pEntity->OwnerLogin(), pAcc->m_aLogin))
		{
			TryTeammateUnpin(pPlayer, pEntity);
		}
		else
		{
			TryStealFromBase(pPlayer, pEntity);
		}
		return;
	}

	if(pEntity->State() == CBrainTeeEntity::EState::CLAIMED)
	{
		TryOwnerDropClaim(pPlayer, pEntity);
		return;
	}

	if(pEntity->State() == CBrainTeeEntity::EState::FREE || pEntity->State() == CBrainTeeEntity::EState::ABANDONED)
		TryBuyAndClaim(pPlayer, pEntity);
}

void CBrainTeeManager::OnButtonHammerHit(CCharacter *pPlayer, int BaseId)
{
	if(!pPlayer || BaseId < 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || !pBase->m_HasButton)
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		m_pGameContext->SendChatTarget(ClientId, "Сначала /register и /login");
		return;
	}

	if(!m_Bases.CanUseBase(BaseId, pAcc->m_aLogin))
	{
		m_pGameContext->SendChatTarget(ClientId, "Button is only for base owner and team");
		return;
	}

	if(!pBase->m_HasDoor)
	{
		m_pGameContext->SendChatTarget(ClientId, "У этой базы нет двери");
		return;
	}

	const bool WasClosed = pBase->m_DoorClosed;
	const int CloseSeconds = BaseDoorCloseSecondsForLogin(pBase->m_aOwnerLogin);
	m_Bases.OnButtonHit(BaseId, CloseSeconds);

	const vec2 ButtonPos = pBase->m_ButtonPos;
	const CClientMask EventMask = m_pGameContext->m_pController->GetMaskForPlayerWorldEvent(ClientId);
	m_pGameContext->CreateHammerHit(ButtonPos, EventMask);
	m_pGameContext->CreateSound(ButtonPos, SOUND_HAMMER_FIRE, EventMask);
	if(!WasClosed)
	{
		char aBuf[96];
		str_format(aBuf, sizeof(aBuf), "Дверь закрыта на %d секунд", CloseSeconds);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	if(!WasClosed)
		m_pGameContext->SendChatTarget(ClientId, "Дверь закрыта на 30 секунд");
	else
		m_pGameContext->SendChatTarget(ClientId, "Дверь открыта");
}


void CBrainTeeManager::OnDoorHammerHit(CCharacter *pPlayer, int BaseId)
{
	if(!m_pGameContext || !pPlayer || BaseId < 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || !pBase->m_HasDoor)
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		m_pGameContext->SendChatTarget(ClientId, "Login first: /register and /login");
		return;
	}

	if(m_Bases.CanUseBase(BaseId, pAcc->m_aLogin))
		return;

	if(!pBase->m_DoorClosed)
	{
		m_pGameContext->SendChatTarget(ClientId, "Enemy door is already open");
		return;
	}
	if(!pAcc->m_DoorTokenEnabled)
	{
		m_pGameContext->SendChatTarget(ClientId, "Enable Door Key in inventory first");
		return;
	}
	if(!m_Accounts.SpendDoorToken(pAcc->m_aLogin))
	{
		m_pGameContext->SendChatTarget(ClientId, "You need a Door Key token");
		return;
	}
	m_Accounts.SetDoorTokenEnabled(pAcc->m_aLogin, false);

	m_Bases.SetDoorClosed(BaseId, false);
	const vec2 DoorPos = m_Bases.DoorCenter(BaseId);
	const CClientMask EventMask = m_pGameContext->m_pController->GetMaskForPlayerWorldEvent(ClientId);
	m_pGameContext->CreateHammerHit(DoorPos, EventMask);
	m_pGameContext->CreateSound(DoorPos, SOUND_HAMMER_FIRE, EventMask);
	m_pGameContext->SendChatTarget(ClientId, "Door Key used: enemy door opened");
}

void CBrainTeeManager::OnPlayerHooked(int ClientId, int HookedId)
{
	(void)ClientId;
	(void)HookedId;
}

void CBrainTeeManager::OnPlayerDeath(int ClientId)
{
	ReturnCarriedBrainTee(ClientId);
	ProcessCarryDrop(ClientId);
	ReleaseClaimByOwner(ClientId);
}

void CBrainTeeManager::OnPlayerLogout(int ClientId)
{
	ReturnCarriedBrainTee(ClientId);
	ProcessCarryDrop(ClientId);
	ReleaseClaimByOwner(ClientId);

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(pAcc && pAcc->m_OwnsBase && pAcc->m_BaseId >= 0)
	{
		char aLogin[sizeof(pAcc->m_aLogin)];
		str_copy(aLogin, pAcc->m_aLogin);
		const int BaseId = pAcc->m_BaseId;

		BrainTeeDbg("OnPlayerLogout: client %d save and clear base %d for '%s'", ClientId, BaseId, aLogin);
		PersistBaseInventory(aLogin);
		ClearRuntimeBase(BaseId, aLogin);
		m_Bases.ReleaseBase(BaseId);
		m_Accounts.ClearBaseOwnership(aLogin);
	}

	if(m_pGameContext && m_pGameContext->Server() && !m_pGameContext->Server()->ClientSlotEmpty(ClientId))
		m_pGameContext->Server()->SetAccountRconAuth(ClientId, AUTHED_NO, nullptr);
	m_Accounts.OnDisconnect(ClientId);
}

void CBrainTeeManager::OnPlayerDisconnect(int ClientId)
{
	OnPlayerLogout(ClientId);
}

bool CBrainTeeManager::GiveMoney(int ClientId, int Amount)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return false;
	return m_Accounts.AddBalance(pAcc->m_aLogin, Amount);
}

int CBrainTeeManager::MaxUpgradeLevel() const
{
	return BRAINTEE_UPGRADE_MAX_LEVEL;
}

int CBrainTeeManager::BaseTimerUpgradeLevel(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? BrainTeeClampUpgradeLevel(pAcc->m_BaseTimerUpgradeLevel) : 0;
}

int CBrainTeeManager::HammerStrengthUpgradeLevel(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? BrainTeeClampUpgradeLevel(pAcc->m_HammerStrengthUpgradeLevel) : 0;
}

int CBrainTeeManager::HammerCritChanceUpgradeLevel(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? BrainTeeClampUpgradeLevel(pAcc->m_HammerCritChanceUpgradeLevel) : 0;
}

int CBrainTeeManager::HammerCritPowerUpgradeLevel(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? BrainTeeClampUpgradeLevel(pAcc->m_HammerCritPowerUpgradeLevel) : 0;
}

int CBrainTeeManager::BaseTimerUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > BRAINTEE_UPGRADE_MAX_LEVEL)
		return -1;
	return s_aBaseTimerUpgradeCosts[Level - 1];
}

int CBrainTeeManager::HammerStrengthUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > BRAINTEE_UPGRADE_MAX_LEVEL)
		return -1;
	return s_aHammerStrengthUpgradeCosts[Level - 1];
}

int CBrainTeeManager::HammerCritChanceUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > BRAINTEE_UPGRADE_MAX_LEVEL)
		return -1;
	return s_aHammerCritChanceUpgradeCosts[Level - 1];
}

int CBrainTeeManager::HammerCritPowerUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > BRAINTEE_UPGRADE_MAX_LEVEL)
		return -1;
	return s_aHammerCritPowerUpgradeCosts[Level - 1];
}

int CBrainTeeManager::BaseDoorCloseSecondsForLevel(int Level) const
{
	return BRAINTEE_BASE_DOOR_SECONDS + BrainTeeClampUpgradeLevel(Level) * BRAINTEE_BASE_TIMER_SECONDS_PER_LEVEL;
}

int CBrainTeeManager::HammerStrengthPercentForLevel(int Level) const
{
	return BrainTeeClampUpgradeLevel(Level) * BRAINTEE_HAMMER_STRENGTH_PERCENT_PER_LEVEL;
}

int CBrainTeeManager::HammerCritChancePercentForLevel(int Level) const
{
	return BrainTeeClampUpgradeLevel(Level) * BRAINTEE_HAMMER_CRIT_CHANCE_PERCENT_PER_LEVEL;
}

int CBrainTeeManager::HammerCritPowerPercentForLevel(int Level) const
{
	return BrainTeeClampUpgradeLevel(Level) * BRAINTEE_HAMMER_CRIT_POWER_PERCENT_PER_LEVEL;
}

bool CBrainTeeManager::HasBaseShotgun(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && pAcc->m_BaseShotgunUses > 0;
}

bool CBrainTeeManager::HasBaseGrenade(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && pAcc->m_BaseGrenadeUses > 0;
}

bool CBrainTeeManager::HasBaseLaser(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && pAcc->m_BaseLaserUses > 0;
}

bool CBrainTeeManager::BaseShotgunEnabled(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && pAcc->m_BaseShotgunEnabled;
}

bool CBrainTeeManager::BaseGrenadeEnabled(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && pAcc->m_BaseGrenadeEnabled;
}

bool CBrainTeeManager::BaseLaserEnabled(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && pAcc->m_BaseLaserEnabled;
}

int CBrainTeeManager::BaseShotgunUses(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseShotgunUses : 0;
}

int CBrainTeeManager::BaseGrenadeUses(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseGrenadeUses : 0;
}

int CBrainTeeManager::BaseLaserUses(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseLaserUses : 0;
}

int CBrainTeeManager::BaseShotgunCost() const
{
	return BRAINTEE_BASE_SHOTGUN_COST;
}

int CBrainTeeManager::BaseGrenadeCost() const
{
	return BRAINTEE_BASE_GRENADE_COST;
}

int CBrainTeeManager::BaseLaserCost() const
{
	return BRAINTEE_BASE_LASER_COST;
}

int CBrainTeeManager::CustomWeaponCost(const char *pWeapon) const
{
	if(str_comp_nocase(pWeapon, "vacuum") == 0)
		return BRAINTEE_WEAPON_VACUUM_COST;
	if(str_comp_nocase(pWeapon, "swapper") == 0)
		return BRAINTEE_WEAPON_SWAPPER_COST;
	if(str_comp_nocase(pWeapon, "heli") == 0)
		return BRAINTEE_WEAPON_HELI_COST;
	if(str_comp_nocase(pWeapon, "gorgone") == 0)
		return BRAINTEE_WEAPON_GORGONE_COST;
	if(str_comp_nocase(pWeapon, "telekinesis") == 0)
		return BRAINTEE_WEAPON_TELEKINESIS_COST;
	return -1;
}

int64_t CBrainTeeManager::CustomWeaponUntil(int ClientId, const char *pWeapon) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return 0;
	if(str_comp_nocase(pWeapon, "vacuum") == 0)
		return pAcc->m_WeaponVacuumUntil;
	if(str_comp_nocase(pWeapon, "swapper") == 0)
		return pAcc->m_WeaponSwapperUntil;
	if(str_comp_nocase(pWeapon, "heli") == 0)
		return pAcc->m_WeaponHeliUntil;
	if(str_comp_nocase(pWeapon, "gorgone") == 0)
		return pAcc->m_WeaponGorgoneUntil;
	if(str_comp_nocase(pWeapon, "telekinesis") == 0)
		return pAcc->m_WeaponTelekinesisUntil;
	return 0;
}

bool CBrainTeeManager::HasCustomWeapon(int ClientId, const char *pWeapon) const
{
	return BrainTeeIsActiveUntil(CustomWeaponUntil(ClientId, pWeapon));
}

bool CBrainTeeManager::CustomWeaponEnabled(int ClientId, const char *pWeapon) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || !HasCustomWeapon(ClientId, pWeapon))
		return false;
	if(str_comp_nocase(pWeapon, "vacuum") == 0)
		return pAcc->m_WeaponVacuumEnabled;
	if(str_comp_nocase(pWeapon, "swapper") == 0)
		return pAcc->m_WeaponSwapperEnabled;
	if(str_comp_nocase(pWeapon, "heli") == 0)
		return pAcc->m_WeaponHeliEnabled;
	if(str_comp_nocase(pWeapon, "gorgone") == 0)
		return pAcc->m_WeaponGorgoneEnabled;
	if(str_comp_nocase(pWeapon, "telekinesis") == 0)
		return pAcc->m_WeaponTelekinesisEnabled;
	return false;
}

int64_t CBrainTeeManager::HammerStrengthUntil(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_HammerStrengthUntil : 0;
}

int64_t CBrainTeeManager::HammerCritChanceUntil(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_HammerCritChanceUntil : 0;
}

int64_t CBrainTeeManager::HammerCritPowerUntil(int ClientId) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_HammerCritPowerUntil : 0;
}

int CBrainTeeManager::BaseDoorCloseSecondsForLogin(const char *pOwnerLogin) const
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByLogin(pOwnerLogin);
	return BaseDoorCloseSecondsForLevel(pAcc ? pAcc->m_BaseTimerUpgradeLevel : 0) + (pAcc && pAcc->m_Vip ? BRAINTEE_VIP_DOOR_BONUS_SECONDS : 0);
}

float CBrainTeeManager::HammerStrengthMultiplier(int ClientId) const
{
	if(!BrainTeeIsActiveUntil(HammerStrengthUntil(ClientId)))
		return 1.0f;
	return 1.0f + HammerStrengthPercentForLevel(HammerStrengthUpgradeLevel(ClientId)) / 100.0f;
}

float CBrainTeeManager::HammerHitMultiplier(int ClientId, bool *pCritical) const
{
	if(pCritical)
		*pCritical = false;

	float Multiplier = HammerStrengthMultiplier(ClientId);
	const int CritChance = BrainTeeIsActiveUntil(HammerCritChanceUntil(ClientId)) ? HammerCritChancePercentForLevel(HammerCritChanceUpgradeLevel(ClientId)) : 0;
	const int CritPower = BrainTeeIsActiveUntil(HammerCritPowerUntil(ClientId)) ? HammerCritPowerPercentForLevel(HammerCritPowerUpgradeLevel(ClientId)) : 0;
	if(CritChance > 0 && CritPower > 0 && rand() % 100 < CritChance)
	{
		if(pCritical)
			*pCritical = true;
		Multiplier *= 1.0f + CritPower / 100.0f;
	}
	return Multiplier;
}

bool CBrainTeeManager::BuyBaseTimerUpgrade(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int NextLevel = BrainTeeClampUpgradeLevel(pAcc->m_BaseTimerUpgradeLevel) + 1;
	const int Cost = BaseTimerUpgradeCostForLevel(NextLevel);
	if(Cost < 0)
	{
		ErrorOut = "Таймер базы уже максимального уровня";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseTimerUpgradeLevel(pAcc->m_aLogin, NextLevel))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, Cost);
		ErrorOut = "Не удалось сохранить улучшение";
		return false;
	}
	return true;
}

bool CBrainTeeManager::BuyHammerStrengthUpgrade(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int CurrentLevel = BrainTeeClampUpgradeLevel(pAcc->m_HammerStrengthUpgradeLevel);
	const int NextLevel = CurrentLevel < MaxUpgradeLevel() ? CurrentLevel + 1 : CurrentLevel;
	const int Cost = HammerStrengthUpgradeCostForLevel(NextLevel);
	if(Cost < 0)
	{
		ErrorOut = "Сила хаммера уже максимального уровня";
		return false;
	}
	if(CurrentLevel >= MaxUpgradeLevel() && BrainTeeIsActiveUntil(pAcc->m_HammerStrengthUntil))
	{
		ErrorOut = "Сила хаммера уже максимальна и активна";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetHammerStrengthUpgradeLevel(pAcc->m_aLogin, NextLevel))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, Cost);
		ErrorOut = "Не удалось сохранить улучшение";
		return false;
	}
	m_Accounts.SetHammerStrengthUntil(pAcc->m_aLogin, BrainTeeExtendUntil(pAcc->m_HammerStrengthUntil, BRAINTEE_HAMMER_RENT_SECONDS));
	return true;
}

bool CBrainTeeManager::BuyHammerCritChanceUpgrade(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int CurrentLevel = BrainTeeClampUpgradeLevel(pAcc->m_HammerCritChanceUpgradeLevel);
	const int NextLevel = CurrentLevel < MaxUpgradeLevel() ? CurrentLevel + 1 : CurrentLevel;
	const int Cost = HammerCritChanceUpgradeCostForLevel(NextLevel);
	if(Cost < 0)
	{
		ErrorOut = "Шанс крита хаммера уже максимального уровня";
		return false;
	}
	if(CurrentLevel >= MaxUpgradeLevel() && BrainTeeIsActiveUntil(pAcc->m_HammerCritChanceUntil))
	{
		ErrorOut = "Шанс крита хаммера уже максимален и активен";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetHammerCritChanceUpgradeLevel(pAcc->m_aLogin, NextLevel))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, Cost);
		ErrorOut = "Не удалось сохранить улучшение";
		return false;
	}
	m_Accounts.SetHammerCritChanceUntil(pAcc->m_aLogin, BrainTeeExtendUntil(pAcc->m_HammerCritChanceUntil, BRAINTEE_HAMMER_RENT_SECONDS));
	return true;
}

bool CBrainTeeManager::BuyHammerCritPowerUpgrade(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int CurrentLevel = BrainTeeClampUpgradeLevel(pAcc->m_HammerCritPowerUpgradeLevel);
	const int NextLevel = CurrentLevel < MaxUpgradeLevel() ? CurrentLevel + 1 : CurrentLevel;
	const int Cost = HammerCritPowerUpgradeCostForLevel(NextLevel);
	if(Cost < 0)
	{
		ErrorOut = "Сила крита хаммера уже максимального уровня";
		return false;
	}
	if(CurrentLevel >= MaxUpgradeLevel() && BrainTeeIsActiveUntil(pAcc->m_HammerCritPowerUntil))
	{
		ErrorOut = "Сила крита хаммера уже максимальна и активна";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetHammerCritPowerUpgradeLevel(pAcc->m_aLogin, NextLevel))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, Cost);
		ErrorOut = "Не удалось сохранить улучшение";
		return false;
	}
	m_Accounts.SetHammerCritPowerUntil(pAcc->m_aLogin, BrainTeeExtendUntil(pAcc->m_HammerCritPowerUntil, BRAINTEE_HAMMER_RENT_SECONDS));
	return true;
}

bool CBrainTeeManager::BuyBaseShotgun(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, BRAINTEE_BASE_SHOTGUN_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseShotgunUses(pAcc->m_aLogin, pAcc->m_BaseShotgunUses + BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, BRAINTEE_BASE_SHOTGUN_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetBaseShotgunEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CBrainTeeManager::BuyBaseGrenade(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, BRAINTEE_BASE_GRENADE_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseGrenadeUses(pAcc->m_aLogin, pAcc->m_BaseGrenadeUses + BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, BRAINTEE_BASE_GRENADE_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetBaseGrenadeEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CBrainTeeManager::BuyBaseLaser(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, BRAINTEE_BASE_LASER_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseLaserUses(pAcc->m_aLogin, pAcc->m_BaseLaserUses + BRAINTEE_BASE_WEAPON_USES_PER_PURCHASE))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, BRAINTEE_BASE_LASER_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetBaseLaserEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CBrainTeeManager::BuyCustomWeapon(int ClientId, const char *pWeapon, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int Cost = CustomWeaponCost(pWeapon);
	if(Cost < 0)
	{
		ErrorOut = "Неизвестное оружие";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}

	const int64_t NewUntil = BrainTeeExtendUntil(CustomWeaponUntil(ClientId, pWeapon), BRAINTEE_CUSTOM_WEAPON_SECONDS);
	bool Saved = false;
	if(str_comp_nocase(pWeapon, "vacuum") == 0)
	{
		Saved = m_Accounts.SetWeaponVacuumUntil(pAcc->m_aLogin, NewUntil);
		m_Accounts.SetWeaponVacuumEnabled(pAcc->m_aLogin, true);
	}
	else if(str_comp_nocase(pWeapon, "swapper") == 0)
	{
		Saved = m_Accounts.SetWeaponSwapperUntil(pAcc->m_aLogin, NewUntil);
		m_Accounts.SetWeaponSwapperEnabled(pAcc->m_aLogin, true);
	}
	else if(str_comp_nocase(pWeapon, "heli") == 0)
	{
		Saved = m_Accounts.SetWeaponHeliUntil(pAcc->m_aLogin, NewUntil);
		m_Accounts.SetWeaponHeliEnabled(pAcc->m_aLogin, true);
	}
	else if(str_comp_nocase(pWeapon, "gorgone") == 0)
	{
		Saved = m_Accounts.SetWeaponGorgoneUntil(pAcc->m_aLogin, NewUntil);
		m_Accounts.SetWeaponGorgoneEnabled(pAcc->m_aLogin, true);
	}
	else if(str_comp_nocase(pWeapon, "telekinesis") == 0)
	{
		Saved = m_Accounts.SetWeaponTelekinesisUntil(pAcc->m_aLogin, NewUntil);
		m_Accounts.SetWeaponTelekinesisEnabled(pAcc->m_aLogin, true);
	}

	if(!Saved)
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, Cost);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	return true;
}

bool CBrainTeeManager::BuyModeratorWithRubles(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(pAcc->m_RconRole != EBrainTeeAccountRole::NONE)
	{
		ErrorOut = "You already have moderator/admin access";
		return false;
	}
	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, BRAINTEE_DONATE_MODERATOR_RUBLES))
	{
		ErrorOut = "Not enough rubles";
		return false;
	}
	if(!m_Accounts.SetRconRole(pAcc->m_aLogin, EBrainTeeAccountRole::MODERATOR))
	{
		m_Accounts.AddRubles(pAcc->m_aLogin, BRAINTEE_DONATE_MODERATOR_RUBLES);
		ErrorOut = "Failed to grant moderator";
		return false;
	}
	OnPlayerLoggedIn(ClientId, pAcc->m_aLogin);
	return true;
}

bool CBrainTeeManager::BuyDoorTokenWithRubles(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, BRAINTEE_DONATE_DOOR_TOKEN_RUBLES))
	{
		ErrorOut = "Not enough rubles";
		return false;
	}
	if(!m_Accounts.AddDoorTokens(pAcc->m_aLogin, 1))
	{
		m_Accounts.AddRubles(pAcc->m_aLogin, BRAINTEE_DONATE_DOOR_TOKEN_RUBLES);
		ErrorOut = "Failed to grant Door Key";
		return false;
	}
	return true;
}

bool CBrainTeeManager::BuyVipWithRubles(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(pAcc->m_Vip)
	{
		ErrorOut = "VIP already active";
		return false;
	}
	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, BRAINTEE_DONATE_VIP_RUBLES))
	{
		ErrorOut = "Not enough rubles";
		return false;
	}
	if(!m_Accounts.SetVip(pAcc->m_aLogin, true))
	{
		m_Accounts.AddRubles(pAcc->m_aLogin, BRAINTEE_DONATE_VIP_RUBLES);
		ErrorOut = "Failed to grant VIP";
		return false;
	}
	m_Accounts.SetVipPrefixEnabled(pAcc->m_aLogin, true);
	return true;
}

int CBrainTeeManager::ServerLuckRublesCost(int Multiplier) const
{
	switch(Multiplier)
	{
	case 2: return 50;
	case 3: return 75;
	case 4: return 100;
	case 5: return 150;
	case 6: return 200;
	default: return 0;
	}
}

bool CBrainTeeManager::ActivateServerLuck(int Multiplier, int Minutes)
{
	if(Multiplier < 1 || Minutes <= 0)
		return false;

	m_LuckMultiplier = Multiplier;
	m_LuckUntil = time_timestamp() + (int64_t)Minutes * 60;
	m_Spawner.SetLuckMultiplier(m_LuckMultiplier);
	return true;
}

int CBrainTeeManager::ServerLuckMultiplier() const
{
	return BrainTeeIsActiveUntil(m_LuckUntil) ? m_LuckMultiplier : 1;
}

int64_t CBrainTeeManager::ServerLuckUntil() const
{
	return BrainTeeIsActiveUntil(m_LuckUntil) ? m_LuckUntil : 0;
}

bool CBrainTeeManager::BuyServerLuckWithRubles(int ClientId, int Multiplier, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}

	const int Cost = ServerLuckRublesCost(Multiplier);
	if(!Cost)
	{
		ErrorOut = "Unknown luck tier";
		return false;
	}

	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Not enough rubles";
		return false;
	}

	ActivateServerLuck(Multiplier, BRAINTEE_SERVER_LUCK_SECONDS / 60);
	return true;
}

bool CBrainTeeManager::ToggleBaseShotgunEnabled(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(pAcc->m_BaseShotgunUses <= 0)
	{
		ErrorOut = "Сначала купите дробовик для базы";
		return false;
	}
	return m_Accounts.SetBaseShotgunEnabled(pAcc->m_aLogin, !pAcc->m_BaseShotgunEnabled);
}

bool CBrainTeeManager::ToggleBaseGrenadeEnabled(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(pAcc->m_BaseGrenadeUses <= 0)
	{
		ErrorOut = "Сначала купите гранатомёт для базы";
		return false;
	}
	return m_Accounts.SetBaseGrenadeEnabled(pAcc->m_aLogin, !pAcc->m_BaseGrenadeEnabled);
}

bool CBrainTeeManager::ToggleBaseLaserEnabled(int ClientId, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(pAcc->m_BaseLaserUses <= 0)
	{
		ErrorOut = "Сначала купите лазер для базы";
		return false;
	}
	return m_Accounts.SetBaseLaserEnabled(pAcc->m_aLogin, !pAcc->m_BaseLaserEnabled);
}

bool CBrainTeeManager::ToggleCustomWeaponEnabled(int ClientId, const char *pWeapon, std::string &ErrorOut)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!HasCustomWeapon(ClientId, pWeapon))
	{
		ErrorOut = "Сначала арендуйте это оружие в магазине";
		return false;
	}

	if(str_comp_nocase(pWeapon, "vacuum") == 0)
		return m_Accounts.SetWeaponVacuumEnabled(pAcc->m_aLogin, !pAcc->m_WeaponVacuumEnabled);
	if(str_comp_nocase(pWeapon, "swapper") == 0)
		return m_Accounts.SetWeaponSwapperEnabled(pAcc->m_aLogin, !pAcc->m_WeaponSwapperEnabled);
	if(str_comp_nocase(pWeapon, "heli") == 0)
		return m_Accounts.SetWeaponHeliEnabled(pAcc->m_aLogin, !pAcc->m_WeaponHeliEnabled);
	if(str_comp_nocase(pWeapon, "gorgone") == 0)
		return m_Accounts.SetWeaponGorgoneEnabled(pAcc->m_aLogin, !pAcc->m_WeaponGorgoneEnabled);
	if(str_comp_nocase(pWeapon, "telekinesis") == 0)
		return m_Accounts.SetWeaponTelekinesisEnabled(pAcc->m_aLogin, !pAcc->m_WeaponTelekinesisEnabled);

	ErrorOut = "Неизвестное оружие";
	return false;
}

void CBrainTeeManager::UpdateBaseWeaponLoadout(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pChr || !pChr->IsAlive())
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return;

	const int BaseId = m_Bases.BaseIdAt(pChr->m_Pos);
	const bool InAccessibleBase = BaseId >= 0 && m_Bases.CanUseBase(BaseId, pAcc->m_aLogin);

	const bool WantShotgun = pAcc && pAcc->m_BaseShotgunUses > 0 && pAcc->m_BaseShotgunEnabled;
	const bool WantGrenade = pAcc && pAcc->m_BaseGrenadeUses > 0 && pAcc->m_BaseGrenadeEnabled;
	const bool WantLaser = pAcc && pAcc->m_BaseLaserUses > 0 && pAcc->m_BaseLaserEnabled;

	const struct
	{
		int m_Weapon;
		bool m_Wanted;
	} aWeapons[] = {
		{WEAPON_SHOTGUN, WantShotgun},
		{WEAPON_GRENADE, WantGrenade},
		{WEAPON_LASER, WantLaser},
	};

	if(InAccessibleBase)
	{
		for(const auto &WeaponInfo : aWeapons)
		{
			const bool AutoGranted = pChr->HasBaseAutoWeapon(WeaponInfo.m_Weapon);
			if(WeaponInfo.m_Wanted && !AutoGranted)
			{
				pChr->GiveWeapon(WeaponInfo.m_Weapon);
				pChr->SetBaseAutoWeapon(WeaponInfo.m_Weapon, true);
				if(WeaponInfo.m_Weapon == WEAPON_SHOTGUN)
					m_Accounts.SetBaseShotgunUses(pAcc->m_aLogin, pAcc->m_BaseShotgunUses - 1);
				else if(WeaponInfo.m_Weapon == WEAPON_GRENADE)
					m_Accounts.SetBaseGrenadeUses(pAcc->m_aLogin, pAcc->m_BaseGrenadeUses - 1);
				else if(WeaponInfo.m_Weapon == WEAPON_LASER)
					m_Accounts.SetBaseLaserUses(pAcc->m_aLogin, pAcc->m_BaseLaserUses - 1);
			}
		}
	}

	const bool CanUseVacuum = BrainTeeIsActiveUntil(pAcc->m_WeaponVacuumUntil) && pAcc->m_WeaponVacuumEnabled;
	const bool CanUseSwapper = BrainTeeIsActiveUntil(pAcc->m_WeaponSwapperUntil) && pAcc->m_WeaponSwapperEnabled;
	const bool CanUseHeli = BrainTeeIsActiveUntil(pAcc->m_WeaponHeliUntil) && pAcc->m_WeaponHeliEnabled;
	const bool CanUseGorgone = BrainTeeIsActiveUntil(pAcc->m_WeaponGorgoneUntil) && pAcc->m_WeaponGorgoneEnabled;
	const bool CanUseTelekinesis = BrainTeeIsActiveUntil(pAcc->m_WeaponTelekinesisUntil) && pAcc->m_WeaponTelekinesisEnabled;
	const bool WantVacuum = InAccessibleBase && CanUseVacuum;
	const bool WantSwapper = InAccessibleBase && CanUseSwapper;
	const bool WantHeli = InAccessibleBase && CanUseHeli;
	const bool WantGorgone = InAccessibleBase && CanUseGorgone;
	const bool WantTelekinesis = InAccessibleBase && CanUseTelekinesis;

	if(WantVacuum && !pChr->HasVacuumWeapon())
		pChr->GiveVacuumWeapon(false);
	else if(!CanUseVacuum && pChr->HasVacuumWeapon())
		pChr->GiveVacuumWeapon(true);

	if(WantSwapper && !pChr->HasSwapHammerWeapon())
		pChr->GiveSwapHammerWeapon(false);
	else if(!CanUseSwapper && pChr->HasSwapHammerWeapon())
		pChr->GiveSwapHammerWeapon(true);

	if(WantGorgone && !pChr->HasGorgoneWeapon())
		pChr->GiveGorgoneWeapon(false);
	else if(!CanUseGorgone && pChr->HasGorgoneWeapon())
		pChr->GiveGorgoneWeapon(true);

	if(WantTelekinesis && !pChr->HasTelekinesisWeapon())
		pChr->GiveTelekinesisWeapon(false);
	else if(!CanUseTelekinesis && pChr->HasTelekinesisWeapon())
		pChr->GiveTelekinesisWeapon(true);

	CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
	if(pPlayer)
	{
		if(WantHeli)
		{
			pPlayer->m_HasHeliCompanion = true;
			pChr->EnsureHeliCompanion();
		}
		else if(!CanUseHeli && pPlayer->m_HasHeliCompanion)
		{
			pPlayer->m_HasHeliCompanion = false;
			pChr->RemoveHeliCompanion();
		}
	}
}

void CBrainTeeManager::ProcessBaseWeaponLoadouts()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		UpdateBaseWeaponLoadout(ClientId);
}

void CBrainTeeManager::SyncTeamToBase(const char *pOwnerLogin)
{
	if(!pOwnerLogin || !pOwnerLogin[0])
		return;

	const SBrainTeeAccount *pOwner = m_Accounts.GetByLogin(pOwnerLogin);
	if(!pOwner || pOwner->m_BaseId < 0)
		return;

	SBrainTeeBase *pBase = m_Bases.GetBase(pOwner->m_BaseId);
	if(!pBase)
		return;

	pBase->m_Members = pOwner->m_Members;
}

std::vector<SBrainTeeSavedSlot> CBrainTeeManager::CollectBaseBrainTees(int BaseId, const char *pOwnerLogin) const
{
	std::vector<SBrainTeeSavedSlot> Slots;
	if(BaseId < 0 || !pOwnerLogin || !pOwnerLogin[0])
		return Slots;

	for(const CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CBrainTeeEntity::EState::BASED)
			continue;
		if(pEntity->BaseId() != BaseId || str_comp(pEntity->OwnerLogin(), pOwnerLogin) != 0)
			continue;

		SBrainTeeSavedSlot Slot;
		str_copy(Slot.m_aDefinitionId, pEntity->Definition().m_aId);
		Slot.m_SlotIndex = pEntity->SlotIndex();
		Slot.m_Purchased = pEntity->IsPurchased();
		Slot.m_Mutation = pEntity->Mutation();
		Slot.m_StoredBalance = pEntity->StoredBalance();
		Slots.push_back(Slot);
	}

	return Slots;
}

void CBrainTeeManager::PersistBaseInventory(const char *pOwnerLogin)
{
	if(!pOwnerLogin || !pOwnerLogin[0])
		return;

	const SBrainTeeAccount *pAcc = m_Accounts.GetByLogin(pOwnerLogin);
	if(!pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId < 0)
		return;

	const auto Slots = CollectBaseBrainTees(pAcc->m_BaseId, pOwnerLogin);
	BrainTeeDbg("PersistBaseInventory: '%s' base %d -> %d saved slots", pOwnerLogin, pAcc->m_BaseId, (int)Slots.size());
	m_Accounts.SetSavedBaseBrainTees(pOwnerLogin, Slots);
}

void CBrainTeeManager::ClearRuntimeBase(int BaseId, const char *pOwnerLogin)
{
	if(BaseId < 0 || !pOwnerLogin || !pOwnerLogin[0])
		return;

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CBrainTeeEntity::EState::BASED)
			continue;
		if(pEntity->BaseId() != BaseId || str_comp(pEntity->OwnerLogin(), pOwnerLogin) != 0)
			continue;
		pEntity->ScheduleDestroy();
	}
}

bool CBrainTeeManager::SpawnSavedBrainTee(const SBrainTeeSavedSlot &Slot, int BaseId, const char *pOwnerLogin)
{
	BrainTeeDbg("SpawnSavedBrainTee: id='%s' slot=%d base=%d owner='%s'",
		Slot.m_aDefinitionId, Slot.m_SlotIndex, BaseId, pOwnerLogin ? pOwnerLogin : "");
	if(!m_Registry.IsLoaded() || BaseId < 0 || !pOwnerLogin || !pOwnerLogin[0])
		return false;
	if(!Slot.m_aDefinitionId[0] || Slot.m_SlotIndex < 0)
		return false;

	const SBrainTeeDefinition *pDef = m_Registry.FindById(Slot.m_aDefinitionId);
	if(!pDef)
	{
		log_warn("braintee", "saved braintee '%s' not found in registry", Slot.m_aDefinitionId);
		return false;
	}

	const SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase)
	{
		BrainTeeDbg("SpawnSavedBrainTee: FAIL base %d not found", BaseId);
		return false;
	}
	if(Slot.m_SlotIndex >= (int)pBase->m_vSlots.size())
	{
		BrainTeeDbg("SpawnSavedBrainTee: FAIL slot %d out of range (base has %d slots)",
			Slot.m_SlotIndex, (int)pBase->m_vSlots.size());
		return false;
	}
	if(FindBasedAt(BaseId, Slot.m_SlotIndex))
		return false;

	const vec2 Pos = pBase->m_vSlots[Slot.m_SlotIndex];
	const int VirtualClientId = AllocateVirtualClientId();
	if(VirtualClientId < 0)
		return false;

	const int DefIndex = FindDefinitionIndex(*pDef);
	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, *pDef, DefIndex, VirtualClientId, Slot.m_Mutation);
	m_vpEntities.push_back(pEntity);
	pEntity->SetBased(BaseId, Slot.m_SlotIndex, pOwnerLogin, Slot.m_Purchased);
	if(Slot.m_StoredBalance > 0)
		pEntity->AddStoredIncome(Slot.m_StoredBalance);
	return true;
}

void CBrainTeeManager::LoadBaseBrainTees(const char *pOwnerLogin, int BaseId)
{
	BrainTeeDbg("LoadBaseBrainTees: owner='%s' base=%d", pOwnerLogin ? pOwnerLogin : "", BaseId);
	const std::vector<SBrainTeeSavedSlot> *pSlots = m_Accounts.GetSavedBaseBrainTees(pOwnerLogin);
	if(!pSlots || pSlots->empty())
	{
		BrainTeeDbg("LoadBaseBrainTees: no saved slots for '%s'", pOwnerLogin ? pOwnerLogin : "");
		return;
	}

	BrainTeeDbg("LoadBaseBrainTees: %d saved slots to spawn", (int)pSlots->size());

	int Loaded = 0;
	for(const SBrainTeeSavedSlot &Slot : *pSlots)
	{
		if(SpawnSavedBrainTee(Slot, BaseId, pOwnerLogin))
			Loaded++;
	}

	if(Loaded > 0)
		log_info("braintee", "loaded %d braintees for '%s' on base %d", Loaded, pOwnerLogin, BaseId);
}

void CBrainTeeManager::OnBaseClaimed(const char *pOwnerLogin, int BaseId)
{
	if(!pOwnerLogin || !pOwnerLogin[0] || BaseId < 0)
		return;

	SyncTeamToBase(pOwnerLogin);
	LoadBaseBrainTees(pOwnerLogin, BaseId);
}

void CBrainTeeManager::ProcessPeriodicPersist()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int PersistIntervalTicks = 30 * TickSpeed;
	if(m_LastPersistTick > 0 && CurrentTick - m_LastPersistTick < PersistIntervalTicks)
		return;
	m_LastPersistTick = CurrentTick;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId < 0)
			continue;
		PersistBaseInventory(pAcc->m_aLogin);
	}
}

void CBrainTeeManager::ProcessServerLuck()
{
	if(!BrainTeeIsActiveUntil(m_LuckUntil))
	{
		if(m_LuckMultiplier != 1)
		{
			m_LuckMultiplier = 1;
			m_Spawner.SetLuckMultiplier(1);
		}
		return;
	}

	m_Spawner.SetLuckMultiplier(m_LuckMultiplier);
}

void CBrainTeeManager::ProcessHoverInfo()
{
	if(!m_pGameContext)
		return;

	static bool s_aHoverBroadcastActive[SERVER_MAX_CLIENTS] = {};
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	if(CurrentTick % std::max(1, TickSpeed / 5) != 0)
		return;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
		if(!pChr)
		{
			s_aHoverBroadcastActive[ClientId] = false;
			continue;
		}

		const CCharacterCore *pCore = pChr->Core();
		if(!pCore)
			continue;

		const vec2 CursorPos = pChr->m_Pos + vec2(pCore->m_Input.m_TargetX, pCore->m_Input.m_TargetY);
		CBrainTeeEntity *pBest = nullptr;
		float BestDistance = 64.0f;
		for(CBrainTeeEntity *pEntity : m_vpEntities)
		{
			if(!pEntity || pEntity->IsMarkedForDestroy())
				continue;
			const float Dist = distance(CursorPos, pEntity->m_Pos);
			if(Dist < BestDistance)
			{
				BestDistance = Dist;
				pBest = pEntity;
			}
		}

		if(!pBest)
		{
			if(s_aHoverBroadcastActive[ClientId])
			{
				m_pGameContext->SendBroadcast("", ClientId, false);
				s_aHoverBroadcastActive[ClientId] = false;
			}
			continue;
		}

		char aBuf[512];
		str_format(aBuf, sizeof(aBuf),
			"BrainTee\n"
			"%s\n"
			"Редкость: %s\n"
			"Мутация: %s\n"
			"Доход: %d/сек | Цена: %d\n"
			"Накоплено: %d",
			pBest->Definition().m_aName,
			BrainTeeRarityNameRu(pBest->Definition().m_Rarity),
			BrainTeeMutationNameRu(pBest->Mutation()),
			pBest->EffectiveIncome(),
			pBest->EffectiveCost(),
			pBest->StoredBalance());
		m_pGameContext->SendBroadcast(aBuf, ClientId, false);
		s_aHoverBroadcastActive[ClientId] = true;
	}
}

bool CBrainTeeManager::SetBaseForClient(int ClientId, int BaseId)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return false;

	SBrainTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase)
		return false;

	str_copy(pBase->m_aOwnerLogin, pAcc->m_aLogin);
	pBase->m_Members = pAcc->m_Members;
	return m_Accounts.SetBase(pAcc->m_aLogin, BaseId);
}

void CBrainTeeManager::Tick()
{
	ProcessServerLuck();
	m_Bases.Tick();
	ProcessSessionIntegrity();
	ProcessHookDenials();
	ProcessBaseClaims();
	ProcessSpawns();
	ProcessGlobalHardSpawn();
	ProcessIncome();
	ProcessSellTiles();
	ProcessBaseWeaponLoadouts();
	ProcessUnpinPlacement();
	ProcessClaimedRelease();
	ProcessClaimedPlacement();
	m_Mount.Tick(*this);
	ProcessStolenReturns();
	ProcessHoverInfo();
	ProcessPeriodicPersist();

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		ProcessCarryDrop(ClientId);

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int AbandonBaseTicks = CBrainTeeEntity::ABANDON_DESPAWN_BASE_SECONDS * TickSpeed;
	const int AbandonOwnerTicks = CBrainTeeEntity::ABANDON_DESPAWN_OWNER_SECONDS * TickSpeed;
	const int FreeDespawnTicks = FREE_DESPAWN_SECONDS * TickSpeed;

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;

		if(pEntity->State() == CBrainTeeEntity::EState::ABANDONED)
		{
			if(pEntity->AbandonReason() == CBrainTeeEntity::EAbandonReason::CLAIM_RELEASED)
				continue;
			const int DespawnTicks = pEntity->AbandonReason() == CBrainTeeEntity::EAbandonReason::OWNER_REMOVED ? AbandonOwnerTicks : AbandonBaseTicks;
			if(pEntity->AbandonStartTick() >= 0 && CurrentTick - pEntity->AbandonStartTick() >= DespawnTicks)
				pEntity->ScheduleDestroy();
		}
		else if(pEntity->State() == CBrainTeeEntity::EState::FREE)
		{
			if(pEntity->SpawnTick() >= 0 && CurrentTick - pEntity->SpawnTick() >= FreeDespawnTicks)
				pEntity->ScheduleDestroy();
		}
	}

	// Entities marked for destroy are cleaned up by CGameWorld::RemoveEntities(),
	// which calls Destroy() -> ~CBrainTeeEntity() -> OnEntityDestroyed(), removing
	// them from m_vpEntities. Destroying them here as well would double-free.
}
