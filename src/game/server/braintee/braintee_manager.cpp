#include "braintee_manager.h"

#include "braintee_debug.h"
#include "braintee_entity.h"
#include "braintee_tiles.h"

#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <base/log.h>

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
#include <vector>

#include <game/prng.h>

void BrainTeeRepairWorldSwitchers(CGameContext *pGameContext)
{
	if(!pGameContext)
		return;

	CWorldCore &Core = pGameContext->m_World.m_Core;
	const int HighestSwitchNumber = pGameContext->Collision() ? pGameContext->Collision()->m_HighestSwitchNumber : 0;

	BrainTeeDbg("RepairWorldSwitchers: highest map switch %d, vector size before %d",
		HighestSwitchNumber, (int)Core.m_vSwitchers.size());

	if(HighestSwitchNumber <= 0)
	{
		Core.m_vSwitchers.clear();
		BrainTeeDbg("RepairWorldSwitchers: done, vector size 0");
		return;
	}

	const int TargetSize = HighestSwitchNumber + 1;
	if((int)Core.m_vSwitchers.size() < TargetSize)
	{
		const int OldSize = (int)Core.m_vSwitchers.size();
		Core.m_vSwitchers.resize(TargetSize);
		for(int i = OldSize; i < TargetSize; i++)
		{
			Core.m_vSwitchers[i].m_Initial = true;
			for(int j = 0; j < NUM_DDRACE_TEAMS; j++)
			{
				Core.m_vSwitchers[i].m_aStatus[j] = true;
				Core.m_vSwitchers[i].m_aEndTick[j] = 0;
				Core.m_vSwitchers[i].m_aType[j] = 0;
				Core.m_vSwitchers[i].m_aLastUpdateTick[j] = 0;
			}
		}
	}

	BrainTeeDbg("RepairWorldSwitchers: done, vector size %d", (int)Core.m_vSwitchers.size());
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

bool CBrainTeeManager::SpawnDefinitionAt(const SBrainTeeDefinition &Def, vec2 Pos, bool IsRainbow, bool Broadcast)
{
	if(HasSpawnAt(Pos))
		return false;

	const int VirtualClientId = AllocateVirtualClientId();
	if(VirtualClientId < 0)
		return false;

	const int DefIndex = FindDefinitionIndex(Def);
	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, Def, DefIndex, VirtualClientId, IsRainbow);
	m_vpEntities.push_back(pEntity);

	for(SSpawnPoint &Point : m_vSpawnPoints)
	{
		if(distance(Point.m_Pos, Pos) < 1.0f)
			Point.m_SpawnedOnce = true;
	}

	if(Broadcast)
	{
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "A rare braintee '%s' has spawned!", Def.m_aName);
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
	bool Rainbow = false;
	if(Type == BrainTeeTiles::SPAWNER_HARD)
	{
		if(!m_Spawner.PickHardDefinition(Def, Rainbow))
			return;
		SpawnDefinitionAt(Def, Pos, Rainbow, true);
		return;
	}

	if(!m_Spawner.PickDefinition(Def, Rainbow))
	{
		log_warn("braintee", "no braintee definition at (%.0f, %.0f)", Pos.x, Pos.y);
		return;
	}

	SpawnDefinitionAt(Def, Pos, Rainbow, false);
}

bool CBrainTeeManager::SpawnById(const char *pId, vec2 Pos, bool Broadcast)
{
	if(!m_Registry.IsLoaded() || !pId)
		return false;

	SBrainTeeDefinition Def;
	if(!m_Spawner.PickById(pId, Def))
		return false;

	return SpawnDefinitionAt(Def, Pos, false, Broadcast);
}

bool CBrainTeeManager::SpawnHard(vec2 Pos)
{
	if(!m_Registry.IsLoaded())
		return false;

	SBrainTeeDefinition Def;
	bool Rainbow = false;
	if(!m_Spawner.PickHardDefinition(Def, Rainbow))
		return false;

	return SpawnDefinitionAt(Def, Pos, Rainbow, true);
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

		pEntity->AddStoredIncome(pEntity->EffectiveIncome());
	}
}

void CBrainTeeManager::SellBrainTee(CBrainTeeEntity *pEntity, const char *pBaseOwnerLogin, int NotifyClientId)
{
	if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPurchased())
		return;
	if(!pBaseOwnerLogin || !pBaseOwnerLogin[0])
		return;

	const int Stored = pEntity->StoredBalance();
	const int SellPrice = (int)(pEntity->EffectiveCost() * 0.7f);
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

	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, Mount.m_Definition, Mount.m_DefinitionIndex, VirtualClientId, Mount.m_IsRainbow);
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
		return;

	if(str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0)
		return;
	if(m_Accounts.AreTeammates(pEntity->OwnerLogin(), pAcc->m_aLogin))
		return;

	pEntity->RegisterHammerHit(m_pGameContext->Server()->Tick());
	if(pEntity->HammerHits() < CBrainTeeEntity::STEAL_HAMMER_HITS)
		return;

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
		const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(pPlayer->GetPlayer()->GetCid());
		if(pAcc && ((pEntity->OwnerLogin()[0] && str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0) ||
				(pEntity->BaseId() >= 0 && m_Bases.IsOwner(pEntity->BaseId(), pAcc->m_aLogin))))
		{
			const int HitsBefore = pEntity->UnpinHammerHits();
			TryOwnerUnpin(pPlayer, pEntity);
			if(pEntity->State() == CBrainTeeEntity::EState::BASED && pEntity->StoredBalance() > 0 && HitsBefore == 0)
				TryCollectFarm(pPlayer, pEntity);
		}
		else if(pAcc && m_Accounts.AreTeammates(pEntity->OwnerLogin(), pAcc->m_aLogin))
			TryTeammateUnpin(pPlayer, pEntity);
		else
			TryStealFromBase(pPlayer, pEntity);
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
		m_pGameContext->SendChatTarget(ClientId, "Кнопка только для владельца и команды базы");
		return;
	}

	if(!pBase->m_HasDoor)
	{
		m_pGameContext->SendChatTarget(ClientId, "У этой базы нет двери");
		return;
	}

	const bool WasClosed = pBase->m_DoorClosed;
	m_Bases.OnButtonHit(BaseId);

	const vec2 ButtonPos = pBase->m_ButtonPos;
	const CClientMask EventMask = m_pGameContext->m_pController->GetMaskForPlayerWorldEvent(ClientId);
	m_pGameContext->CreateHammerHit(ButtonPos, EventMask);
	m_pGameContext->CreateSound(ButtonPos, SOUND_HAMMER_FIRE, EventMask);

	if(!WasClosed)
		m_pGameContext->SendChatTarget(ClientId, "Дверь закрыта на 30 секунд");
	else
		m_pGameContext->SendChatTarget(ClientId, "Дверь открыта");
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

void CBrainTeeManager::OnPlayerDisconnect(int ClientId)
{
	ReturnCarriedBrainTee(ClientId);
	ProcessCarryDrop(ClientId);
	ReleaseClaimByOwner(ClientId);

	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(pAcc && pAcc->m_OwnsBase && pAcc->m_BaseId >= 0)
	{
		PersistBaseInventory(pAcc->m_aLogin);
		ClearRuntimeBase(pAcc->m_BaseId, pAcc->m_aLogin);
		m_Bases.ReleaseBase(pAcc->m_BaseId);
		m_Accounts.ClearBaseOwnership(pAcc->m_aLogin);
	}

	m_Accounts.OnDisconnect(ClientId);
}

bool CBrainTeeManager::GiveMoney(int ClientId, int Amount)
{
	const SBrainTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return false;
	return m_Accounts.AddBalance(pAcc->m_aLogin, Amount);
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
		Slot.m_IsRainbow = pEntity->IsRainbow();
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
	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, *pDef, DefIndex, VirtualClientId, Slot.m_IsRainbow);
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
	m_Bases.Tick();
	ProcessHookDenials();
	ProcessBaseClaims();
	ProcessSpawns();
	ProcessGlobalHardSpawn();
	ProcessIncome();
	ProcessSellTiles();
	ProcessUnpinPlacement();
	ProcessClaimedRelease();
	ProcessClaimedPlacement();
	m_Mount.Tick(*this);
	ProcessStolenReturns();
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
