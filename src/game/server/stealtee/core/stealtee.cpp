#include <game/server/stealtee/core/stealtee.h>

#include <game/server/stealtee/core/debug.h>
#include <game/server/stealtee/gameplay/entity.h>
#include <game/server/stealtee/gameplay/tiles.h>

#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <base/log.h>
#include <base/io.h>
#include <base/str.h>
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

#include <generated/protocol.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <vector>

#include <sqlite3.h>

#include <game/prng.h>

static constexpr int STEALTEE_UPGRADE_MAX_LEVEL = 10;
static constexpr int STEALTEE_HAMMER_MAX_LEVEL = 30;
static constexpr int STEALTEE_MAX_REBIRTHS = 14;
static constexpr int STEALTEE_REBIRTH_BASE_COST = 10000;
static constexpr int STEALTEE_BASE_DOOR_SECONDS = 20;
static constexpr int STEALTEE_BASE_TIMER_SECONDS_PER_LEVEL = 10;
static constexpr int s_aBaseTimerUpgradeCosts[STEALTEE_UPGRADE_MAX_LEVEL] = {3333, 8333, 20000, 41667, 91667, 200000, 416667, 833333, 1500000, 2500000};
static constexpr int s_aHammerStrengthUpgradeCosts[STEALTEE_UPGRADE_MAX_LEVEL] = {13333, 30000, 66667, 133333, 250000, 466667, 833333, 1416667, 2166667, 3166667};
static constexpr int s_aHammerCritChanceUpgradeCosts[STEALTEE_UPGRADE_MAX_LEVEL] = {20000, 46667, 100000, 200000, 383333, 700000, 1200000, 1916667, 2916667, 4166667};
static constexpr int s_aHammerCritPowerUpgradeCosts[STEALTEE_UPGRADE_MAX_LEVEL] = {16667, 36667, 83333, 166667, 316667, 583333, 1033333, 1666667, 2500000, 3666667};
static constexpr int STEALTEE_BASE_SHOTGUN_COST = 20000;
static constexpr int STEALTEE_BASE_GRENADE_COST = 75000;
static constexpr int STEALTEE_BASE_LASER_COST = 233333;
static constexpr int STEALTEE_BASE_INVISIBLE_COST = 833333;
static constexpr int64_t STEALTEE_BASE_INVISIBLE_RENT_SECONDS = 12 * 60 * 60;
static constexpr int STEALTEE_STEALTEE_TRANSFER_COST = 166667;
static constexpr int64_t STEALTEE_BASE_WEAPON_RENT_SECONDS = 12 * 60 * 60;
static constexpr int64_t STEALTEE_STEALTEE_TRANSFER_RENT_SECONDS = 12 * 60 * 60;
static constexpr int64_t STEALTEE_CUSTOM_WEAPON_SECONDS = 12 * 60 * 60;
static constexpr int64_t STEALTEE_HAMMER_RENT_SECONDS = 12 * 60 * 60;
static constexpr int STEALTEE_HAMMER_STRENGTH_PURCHASE_COST = 13333;
static constexpr int STEALTEE_HAMMER_CRIT_PURCHASE_COST = 41667;
static constexpr int STEALTEE_WEAPON_VACUUM_COST = 4166667;
static constexpr int STEALTEE_WEAPON_SWAPPER_COST = 583333;
static constexpr int STEALTEE_WEAPON_HELI_COST = 2000000;
static constexpr int STEALTEE_WEAPON_GORGONE_COST = 1166667;
static constexpr int STEALTEE_WEAPON_BURBULATOR_COST = 1666667;
static constexpr int STEALTEE_DONATE_MODERATOR_RUBLES = 500;
static constexpr int STEALTEE_DONATE_DOOR_TOKEN_RUBLES = 50;
static constexpr int STEALTEE_DONATE_VIP_RUBLES = 200;
static constexpr int STEALTEE_DONATE_UNJAIL_RUBLES = 100;
static constexpr int64_t STEALTEE_VIP_SECONDS = 30 * 24 * 60 * 60;
static const char *STEALTEE_JAIL_FILE = "braintee_jails.txt";
static const char *STEALTEE_PUNISHMENTS_DATABASE = "braintee_punishments.sqlite3";
static const char *STEALTEE_TUTORIAL_IP_FILE = "braintee_tutorial_ips.txt";
static const char *STEALTEE_GLOBAL_LUCK_FILE = "braintee_admin_luck_global.txt";

static int64_t StealTeeAddClamped(int64_t Left, int64_t Right)
{
	if(Left <= 0)
		return std::max<int64_t>(0, Right);
	if(Right <= 0)
		return Left;
	if(Left > std::numeric_limits<int64_t>::max() - Right)
		return std::numeric_limits<int64_t>::max();
	return Left + Right;
}

static int64_t StealTeeMultiplyClamped(int64_t Value, int64_t Multiplier)
{
	if(Value <= 0 || Multiplier <= 0)
		return 0;
	if(Value > std::numeric_limits<int64_t>::max() / Multiplier)
		return std::numeric_limits<int64_t>::max();
	return Value * Multiplier;
}

static int64_t StealTeeIncomeForPeriod(int64_t IncomePerSecond, int64_t Seconds, int MultiplierTenths)
{
	if(IncomePerSecond <= 0 || Seconds <= 0 || MultiplierTenths <= 0)
		return 0;

	const int64_t Whole = IncomePerSecond / 20;
	const int64_t Remainder = IncomePerSecond % 20;
	const int64_t Main = StealTeeMultiplyClamped(
		StealTeeMultiplyClamped(Whole, MultiplierTenths),
		Seconds);
	const int64_t SmallMultiplier = Remainder * MultiplierTenths;
	const int64_t Tail = StealTeeAddClamped(
		StealTeeMultiplyClamped(Seconds / 20, SmallMultiplier),
		(Seconds % 20) * SmallMultiplier / 20);
	return StealTeeAddClamped(Main, Tail);
}

static int64_t StealTeeSellPrice(int64_t Cost)
{
	if(Cost <= 0)
		return 0;
	return (Cost / 10) * 7 + (Cost % 10) * 7 / 10;
}

static unsigned char AdminCustomWeaponBit(const char *pWeapon)
{
	if(str_comp_nocase(pWeapon, "vacuum") == 0) return 1 << 0;
	if(str_comp_nocase(pWeapon, "swapper") == 0) return 1 << 1;
	if(str_comp_nocase(pWeapon, "heli") == 0) return 1 << 2;
	if(str_comp_nocase(pWeapon, "gorgone") == 0) return 1 << 3;
	if(str_comp_nocase(pWeapon, "telekinesis") == 0) return 1 << 4;
	if(str_comp_nocase(pWeapon, "burbulator") == 0) return 1 << 5;
	return 0;
}

static bool StealTeeGameServerFeaturesEnabled()
{
	return g_Config.m_SvStealTeeServerId >= 1 && g_Config.m_SvStealTeeServerId <= 6;
}

static void StealTeeNoFreeBaseMessage(char *pBuf, int BufSize, const char *pName)
{
	const int ServerId = g_Config.m_SvStealTeeServerId;
	if(ServerId >= 1 && ServerId <= 3)
	{
		char aServers[64] = "";
		for(int Id = 1; Id <= 3; Id++)
		{
			if(Id == ServerId)
				continue;
			char aPart[16];
			str_format(aPart, sizeof(aPart), "RUS %d%s", Id, aServers[0] ? " или " : "");
			str_append(aServers, aPart, sizeof(aServers));
		}
		str_format(pBuf, BufSize, "%s, свободных баз сейчас нет. Попробуйте подключиться к %s.", pName, aServers);
	}
	else
		str_format(pBuf, BufSize, "%s, к сожалению, свободных баз сейчас нет. Приятного блока!", pName);
}
static constexpr int STEALTEE_SERVER_LUCK_SECONDS = 15 * 60;
static constexpr int STEALTEE_VIP_DOOR_BONUS_SECONDS = 60;

static int StealTeeClampUpgradeLevel(int Level)
{
	return std::clamp(Level, 0, STEALTEE_UPGRADE_MAX_LEVEL);
}

static int StealTeeClampHammerLevel(int Level)
{
	return std::clamp(Level, 0, STEALTEE_HAMMER_MAX_LEVEL);
}

static bool StealTeeIsActiveUntil(int64_t Until)
{
	return Until > time_timestamp();
}

static int64_t StealTeeExtendUntil(int64_t Until, int64_t Duration)
{
	return std::max<int64_t>(Until, time_timestamp()) + Duration;
}

static void StealTeeFormatClientIp(const NETADDR *pAddr, char *pOut, int OutSize)
{
	if(!pAddr || OutSize <= 0)
	{
		if(OutSize > 0)
			pOut[0] = '\0';
		return;
	}
	NETADDR Addr = *pAddr;
	Addr.port = 0;
	net_addr_str(&Addr, pOut, OutSize, false);
}

static void StealTeeTimeoutHash(const char *pCode, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return;
	pOut[0] = '\0';
	if(!pCode || !pCode[0])
		return;
	sha256_str(sha256(pCode, str_length(pCode)), pOut, OutSize);
}

static void StealTeeSnapStrToInts(int *pInts, size_t NumInts, const char *pString)
{
	char aBuf[256];
	dbg_assert(NumInts * sizeof(int) <= sizeof(aBuf), "StealTeeSnapStrToInts buffer too small");
	str_copy(aBuf, pString, (int)(NumInts * sizeof(int)));
	StrToInts(pInts, NumInts, aBuf);
}

static void StealTeeSnapTutorialPoint(CGameContext *pGameContext, int ClientId, int SnapId, vec2 Pos)
{
	const int Version = pGameContext->GetClientVersion(ClientId);
	if(Version >= VERSION_DDNET_ENTITY_NETOBJS)
	{
		CNetObj_DDNetProjectile Projectile = {};
		Projectile.m_X = round_to_int(Pos.x * 100.0f);
		Projectile.m_Y = round_to_int(Pos.y * 100.0f);
		Projectile.m_Type = WEAPON_HAMMER;
		Projectile.m_StartTick = pGameContext->Server()->Tick();
		Projectile.m_Owner = -1;
		pGameContext->Server()->SnapNewItem(SnapId, Projectile);
	}
	else if(Version >= VERSION_DDNET_ANTIPING_PROJECTILE)
	{
		CNetObj_DDRaceProjectile Projectile = {};
		Projectile.m_X = round_to_int(Pos.x * 100.0f);
		Projectile.m_Y = round_to_int(Pos.y * 100.0f);
		Projectile.m_Data = LEGACYPROJECTILEFLAG_IS_DDNET;
		Projectile.m_StartTick = pGameContext->Server()->Tick();
		Projectile.m_Type = WEAPON_HAMMER;
		if(Version >= VERSION_DDNET_MSG_LEGACY)
			pGameContext->Server()->SnapNewItem(SnapId, Projectile);
		else
		{
			CNetObj_Projectile VanillaProjectile = {};
			static_assert(sizeof(Projectile) == sizeof(VanillaProjectile));
			mem_copy(&VanillaProjectile, &Projectile, sizeof(VanillaProjectile));
			pGameContext->Server()->SnapNewItem(SnapId, VanillaProjectile);
		}
	}
	else
	{
		CNetObj_Projectile Projectile = {};
		Projectile.m_X = round_to_int(Pos.x);
		Projectile.m_Y = round_to_int(Pos.y);
		Projectile.m_StartTick = pGameContext->Server()->Tick();
		Projectile.m_Type = WEAPON_HAMMER;
		pGameContext->Server()->SnapNewItem(SnapId, Projectile);
	}
}

static const char *StealTeeRarityNameRu(EStealTeeRarity Rarity)
{
	switch(Rarity)
	{
	case EStealTeeRarity::BASIC: return "Базовая";
	case EStealTeeRarity::COMMON: return "Обычная";
	case EStealTeeRarity::RARE: return "Редкая";
	case EStealTeeRarity::EPIC: return "Эпическая";
	case EStealTeeRarity::LEGENDARY: return "Легендарная";
	case EStealTeeRarity::MYTHIC: return "Мифическая";
	case EStealTeeRarity::ELITE: return "Elite";
	case EStealTeeRarity::SECRET: return "Секретная";
	case EStealTeeRarity::OG: return "OG";
	case EStealTeeRarity::NUM:
	default: return "Неизвестная";
	}
}

static const char *StealTeeMutationNameRu(EStealTeeMutation Mutation)
{
	switch(Mutation)
	{
	case EStealTeeMutation::RAINBOW: return "Радужная";
	case EStealTeeMutation::RADIATION: return "Радиация";
	case EStealTeeMutation::FIRE: return "Огненная";
	case EStealTeeMutation::NONE:
	default: return "Нет";
	}
}

void StealTeeRepairWorldSwitchers(CGameContext *pGameContext)
{
	if(!pGameContext)
		return;

	const int HighestSwitchNumber = pGameContext->Collision() ? pGameContext->Collision()->m_HighestSwitchNumber : 0;
	std::vector<SSwitchers> &Switchers = pGameContext->Switchers();

	StealTeeDbg("RepairWorldSwitchers: highest map switch %d, vector size before %d",
		HighestSwitchNumber, (int)Switchers.size());

	if(HighestSwitchNumber <= 0)
	{
		Switchers.clear();
		StealTeeDbg("RepairWorldSwitchers: done, vector size 0");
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

	StealTeeDbg("RepairWorldSwitchers: done, vector size %d", (int)Switchers.size());
}

void StealTeeActivateDoorSwitchFilter(CGameContext *pGameContext)
{
	if(!pGameContext)
		return;
	extern bool StealTeeDoorSwitchFilter(unsigned char SwitchNumber, int ClientId, bool DefaultActive);
	SetStealTeeDoorSwitchFilter(StealTeeDoorSwitchFilter);
	StealTeeDbg("door switch filter activated");
}

void StealTeeDeactivateDoorSwitchFilter()
{
	SetStealTeeDoorSwitchFilter(nullptr);
	StealTeeDbg("door switch filter deactivated");
}

void CStealTeeManager::Init(CGameContext *pGameContext)
{
	StealTeeDbg("Init: begin");
	m_pGameContext = pGameContext;
	m_Roulette.Init(this);
	Reset();
	m_MapTiles.clear();
	m_MapTileWidth = 0;
	m_MapTileHeight = 0;
	StealTeeDbg("Init: bases.Init");
	m_Bases.Init(pGameContext);
	m_Mount.ClearAll();
	StealTeeDbg("Init: accounts.LoadFromDisk");
	if(!m_Accounts.Init(pGameContext->Storage()))
		log_error("braintee", "account database is unavailable; account operations are disabled");
	LoadJails();
	LoadTutorialIps();
	StealTeeDbg("Init: reload config");
	ReloadConfig();
	m_Roulette.OnConfigLoaded();
	m_Spawner.Init(&m_Registry, m_pGameContext->m_World.m_Core.m_pPrng);
	if(m_Registry.IsLoaded())
		log_info("braintee", "ready (%d definitions)", (int)m_Registry.Definitions().size());
	StealTeeDbg("Init: done");
}

bool CStealTeeManager::ReloadConfig()
{
	if(!m_pGameContext)
		return false;
	return m_Registry.Load(m_pGameContext->Storage(), g_Config.m_SvStealTeeFile);
}

void CStealTeeManager::Reset()
{
	m_Roulette.ResetRuntime();
	m_vpEntities.clear();
	m_vSpawnPoints.clear();
	m_vJailSpawns.clear();
	std::fill(std::begin(m_aClientJailRecord), std::end(m_aClientJailRecord), -1);
	mem_zero(m_aClientJailApplied, sizeof(m_aClientJailApplied));
	m_LastJailBroadcastTick = 0;
	m_PreparingMapShutdown = false;
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		m_avTutorialMessages[ClientId].clear();
		m_aTutorialNextMessageTick[ClientId] = 0;
		m_aTutorialGuideVisible[ClientId] = false;
		m_aTutorialWaitingForBase[ClientId] = false;
		m_aTutorialTargetBase[ClientId] = -1;
		m_aaTutorialLineSnapIds[ClientId].fill(std::nullopt);
		m_aLogoutEndTick[ClientId] = 0;
		m_aLogoutLastSeconds[ClientId] = -1;
	}
	m_LastGuaranteedEliteSpawnTick = m_pGameContext ? m_pGameContext->Server()->Tick() : 0;
	m_LastDupeDetectionTick = 0;
	m_DupeLogUntilTick.clear();
	m_CompleteBaseInventories.clear();
	mem_zero(m_aVanishReturnValid, sizeof(m_aVanishReturnValid));
	mem_zero(m_aVanishPreviousSuper, sizeof(m_aVanishPreviousSuper));
	mem_zero(m_aVanishPreviousSolo, sizeof(m_aVanishPreviousSolo));
	mem_zero(m_aVanishPreviousInvincible, sizeof(m_aVanishPreviousInvincible));
	mem_zero(m_aVanishPreviousCollisionDisabled, sizeof(m_aVanishPreviousCollisionDisabled));
	mem_zero(m_aVanishPreviousHookHitDisabled, sizeof(m_aVanishPreviousHookHitDisabled));
	mem_zero(m_aBaseInvincibleApplied, sizeof(m_aBaseInvincibleApplied));
	mem_zero(m_aBaseInvinciblePreviousInvincible, sizeof(m_aBaseInvinciblePreviousInvincible));
	mem_zero(m_aBaseInvinciblePreviousSuper, sizeof(m_aBaseInvinciblePreviousSuper));
	mem_zero(m_aBaseInvinciblePreviousEndlessJump, sizeof(m_aBaseInvinciblePreviousEndlessJump));
	mem_zero(m_aAdminAllCustomWeapons, sizeof(m_aAdminAllCustomWeapons));
	mem_zero(m_aAdminCustomWeaponMask, sizeof(m_aAdminCustomWeaponMask));
	mem_zero(m_aAdminCustomWeaponCooldownDisabled, sizeof(m_aAdminCustomWeaponCooldownDisabled));
	mem_zero(m_aVirtualClientIdsUsed, sizeof(m_aVirtualClientIdsUsed));
	m_BaseOwnerVirtualIds.clear();
}

void CStealTeeManager::PrepareMapShutdown()
{
	StealTeeDbg("PrepareMapShutdown: begin");
	StealTeeDeactivateDoorSwitchFilter();
	m_PreparingMapShutdown = true;
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		OnPlayerDisconnect(ClientId);
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		ReleaseTutorialLineIds(ClientId);

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(m_Mount.Get(ClientId) && m_Mount.Get(ClientId)->m_Active)
			m_Mount.Dismount(*this, ClientId);
	}
	m_Mount.ClearAll();
	m_PreparingMapShutdown = false;

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity)
			continue;
		pEntity->UnregisterWorldCore();
	}

	m_vpEntities.clear();
	m_vSpawnPoints.clear();
	m_vJailSpawns.clear();
	m_MapTiles.clear();
	m_MapTileWidth = 0;
	m_MapTileHeight = 0;
	mem_zero(m_aVirtualClientIdsUsed, sizeof(m_aVirtualClientIdsUsed));
	m_BaseOwnerVirtualIds.clear();
	m_CompleteBaseInventories.clear();
	StealTeeDbg("PrepareMapShutdown: done");
}

void CStealTeeManager::BuildBases()
{
	StealTeeDbg("BuildBases: begin");

	StealTeeDbg("BuildBases: ScanMapTiles");
	ScanMapTiles();
	StealTeeDbg("BuildBases: bases.Init");
	m_Bases.Init(m_pGameContext);
	StealTeeDbg("BuildBases: BuildFromMap");
	m_Bases.BuildFromMap();
	// Bases are runtime ownership. Restoring an account after an unclean stop
	// creates an occupied base and a virtual owner tee although nobody is online.
	// Saved StealTees stay on the account and are restored after the next claim.
	StealTeeDbg("BuildBases: skip stale runtime ownership restore");
	StealTeeDbg("BuildBases: RegisterMapSpawns");
	RegisterMapSpawns();
	if(m_pGameContext)
		m_Bases.SpawnDoorEntities();
	if(m_pGameContext)
		StealTeeActivateDoorSwitchFilter(m_pGameContext);
	StealTeeDbg("BuildBases: done");
	if(m_pGameContext)
		StealTeeRepairWorldSwitchers(m_pGameContext);
}

void CStealTeeManager::ScanMapTiles()
{
	m_MapTiles.clear();
	m_Roulette.OnMapScanBegin();
	m_vJailSpawns.clear();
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

	// StealTee markers may live in an ordinary (design) tiles layer rather than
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
					if(!StealTeeTiles::IsStealTeeTile(Index))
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

	// Some maps paint StealTee markers on the game layer instead of a design layer.
	const CTile *pGameTiles = pCollision->GameLayer();
	if(pGameTiles)
	{
		for(int Y = 0; Y < Height; Y++)
		{
			for(int X = 0; X < Width; X++)
			{
				const int Index = pGameTiles[Y * Width + X].m_Index;
				if(!StealTeeTiles::IsStealTeeTile(Index))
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
		const int X = Entry.first % m_MapTileWidth;
		const int Y = Entry.first / m_MapTileWidth;
		const vec2 Pos(X * 32.0f + 16.0f, Y * 32.0f + 16.0f);
		m_Roulette.OnMapTile(Entry.second, Pos);
		if(StealTeeTiles::IsJailTile(Entry.second))
		{
			m_vJailSpawns.push_back(Pos);
		}
		else if(StealTeeTiles::IsBaseTile(Entry.second))
			NumBases++;
		else if(StealTeeTiles::IsDoorTopTile(Entry.second))
			NumDoorTop++;
		else if(StealTeeTiles::IsDoorBottomTile(Entry.second))
			NumDoorBottom++;
		else if(StealTeeTiles::IsButtonTile(Entry.second))
			NumButton++;
	}

	log_info("braintee", "scanned %d braintee tiles from map (base=%d door_top=%d door_bot=%d button=%d jail=%d)",
		(int)m_MapTiles.size(), NumBases, NumDoorTop, NumDoorBottom, NumButton, (int)m_vJailSpawns.size());
}

int CStealTeeManager::MapTileAt(int TileX, int TileY) const
{
	if(m_MapTileWidth <= 0 || m_MapTileHeight <= 0 || TileX < 0 || TileY < 0 || TileX >= m_MapTileWidth || TileY >= m_MapTileHeight)
		return 0;
	auto It = m_MapTiles.find(TileY * m_MapTileWidth + TileX);
	return It == m_MapTiles.end() ? 0 : It->second;
}

void CStealTeeManager::RegisterMapSpawns()
{
	if(m_MapTileWidth <= 0)
		return;

	for(const auto &Entry : m_MapTiles)
	{
		const StealTeeTiles::ESpawnerType Type = StealTeeTiles::SpawnerTypeFromGameTile(Entry.second);
		if(Type == StealTeeTiles::SPAWNER_NONE)
			continue;

		const int X = Entry.first % m_MapTileWidth;
		const int Y = Entry.first / m_MapTileWidth;
		const vec2 Pos(X * 32.0f + 16.0f, Y * 32.0f + 16.0f);

		RegisterSpawnPoint(Type, Pos);
		SpawnAt(Type, Pos);
	}
	ReconcileVirtualClientIds();
}

int CStealTeeManager::AllocateVirtualClientId()
{
	for(int i = 0; i < VIRTUAL_CLIENT_ID_COUNT; i++)
	{
		if(VIRTUAL_CLIENT_ID_FIRST + i == TUTORIAL_GUIDE_CLIENT_ID)
			continue;
		if(m_aVirtualClientIdsUsed[i])
			continue;
		m_aVirtualClientIdsUsed[i] = true;
		return VIRTUAL_CLIENT_ID_FIRST + i;
	}
	return -1;
}

bool CStealTeeManager::MountOwnsVirtualId(int VirtualClientId) const
{
	if(VirtualClientId < 0)
		return false;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
		if(pMount && pMount->m_Active && pMount->m_VirtualClientId == VirtualClientId)
			return true;
	}
	return false;
}

void CStealTeeManager::ReconcileVirtualClientIds()
{
	mem_zero(m_aVirtualClientIdsUsed, sizeof(m_aVirtualClientIdsUsed));
	const int GuideIndex = TUTORIAL_GUIDE_CLIENT_ID - VIRTUAL_CLIENT_ID_FIRST;
	if(GuideIndex >= 0 && GuideIndex < VIRTUAL_CLIENT_ID_COUNT)
		m_aVirtualClientIdsUsed[GuideIndex] = true;

	for(const CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;

		const int Index = pEntity->VirtualClientId() - VIRTUAL_CLIENT_ID_FIRST;
		if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
			m_aVirtualClientIdsUsed[Index] = true;
	}

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
		if(!pMount || !pMount->m_Active)
			continue;

		const int Index = pMount->m_VirtualClientId - VIRTUAL_CLIENT_ID_FIRST;
		if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
			m_aVirtualClientIdsUsed[Index] = true;
	}

	for(const auto &Entry : m_BaseOwnerVirtualIds)
	{
		const int Index = Entry.second - VIRTUAL_CLIENT_ID_FIRST;
		if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
			m_aVirtualClientIdsUsed[Index] = true;
	}
}

void CStealTeeManager::ReleaseVirtualClientId(int ClientId)
{
	if(ClientId == TUTORIAL_GUIDE_CLIENT_ID)
		return;
	const int Index = ClientId - VIRTUAL_CLIENT_ID_FIRST;
	if(Index >= 0 && Index < VIRTUAL_CLIENT_ID_COUNT)
		m_aVirtualClientIdsUsed[Index] = false;
}

void CStealTeeManager::OnEntityDestroyed(CStealTeeEntity *pEntity)
{
	if(!pEntity)
		return;

	if(!MountOwnsVirtualId(pEntity->VirtualClientId()))
		ReleaseVirtualClientId(pEntity->VirtualClientId());

	auto It = std::find(m_vpEntities.begin(), m_vpEntities.end(), pEntity);
	if(It != m_vpEntities.end())
		m_vpEntities.erase(It);
}

int CStealTeeManager::ClearLooseWorldStealTees()
{
	int Removed = 0;
	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;

		const CStealTeeEntity::EState State = pEntity->State();
		if(State != CStealTeeEntity::EState::FREE && State != CStealTeeEntity::EState::ABANDONED)
			continue;

		pEntity->ScheduleDestroy();
		Removed++;
	}
	return Removed;
}

void CStealTeeManager::SnapBaseOwners(int SnappingClient)
{
	if(!m_pGameContext || !m_pGameContext->Server())
		return;

	for(auto It = m_BaseOwnerVirtualIds.begin(); It != m_BaseOwnerVirtualIds.end();)
	{
		const SStealTeeBase *pBase = m_Bases.GetBase(It->first);
		if(!pBase || !pBase->m_aOwnerLogin[0])
		{
			ReleaseVirtualClientId(It->second);
			It = m_BaseOwnerVirtualIds.erase(It);
		}
		else
			++It;
	}

	for(int BaseId = 0; BaseId < m_Bases.NumBases(); BaseId++)
	{
		const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase || !pBase->m_HasDoor || !pBase->m_aOwnerLogin[0])
			continue;

		int &VirtualClientId = m_BaseOwnerVirtualIds[BaseId];
		if(VirtualClientId <= 0)
		{
			VirtualClientId = AllocateVirtualClientId();
			if(VirtualClientId < 0)
			{
				m_BaseOwnerVirtualIds.erase(BaseId);
				continue;
			}
		}
		if(VirtualClientId >= MAX_CLIENTS || !m_pGameContext->Server()->ClientSlotEmpty(VirtualClientId))
			continue;

		const CPlayer *pOwner = nullptr;
		for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		{
			const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
			if(pAcc && str_comp(pAcc->m_aLogin, pBase->m_aOwnerLogin) == 0)
			{
				pOwner = m_pGameContext->m_apPlayers[ClientId];
				break;
			}
		}

		CNetObj_ClientInfo ClientInfo = {};
		StealTeeSnapStrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), pOwner ? m_pGameContext->Server()->ClientName(pOwner->GetCid()) : pBase->m_aOwnerLogin);
		StealTeeSnapStrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), "");
		StealTeeSnapStrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), pOwner ? pOwner->m_TeeInfos.m_aSkinName : "default");
		ClientInfo.m_Country = 0;
		ClientInfo.m_UseCustomColor = pOwner ? pOwner->m_TeeInfos.m_UseCustomColor : 0;
		ClientInfo.m_ColorBody = pOwner ? pOwner->m_TeeInfos.m_ColorBody : 0;
		ClientInfo.m_ColorFeet = pOwner ? pOwner->m_TeeInfos.m_ColorFeet : 0;
		m_pGameContext->Server()->SnapNewItem(VirtualClientId, ClientInfo);

		CNetObj_PlayerInfo PlayerInfo = {};
		PlayerInfo.m_ClientId = VirtualClientId;
		PlayerInfo.m_Team = TEAM_BLUE;
		PlayerInfo.m_Score = -1;
		m_pGameContext->Server()->SnapNewItem(VirtualClientId, PlayerInfo);

		// First move one tile above the top door tile, then three tiles in the
		// same horizontal direction in which the door timer is displayed.
		const float TimerDirectionX = pBase->m_HasSell && pBase->m_SellPos.x < pBase->m_DoorTop.x ? 1.0f : -1.0f;
		const vec2 Pos = pBase->m_DoorTop + vec2(TimerDirectionX * 3.0f * 32.0f, -32.0f);
		CNetObj_Character Character = {};
		Character.m_Tick = m_pGameContext->Server()->Tick();
		Character.m_X = (int)Pos.x;
		Character.m_Y = (int)Pos.y;
		Character.m_Health = 10;
		Character.m_Weapon = -1;
		Character.m_Emote = EMOTE_NORMAL;
		m_pGameContext->Server()->SnapNewItem(VirtualClientId, Character);

		CNetObj_DDNetCharacter DDNetCharacter = {};
		DDNetCharacter.m_Flags = CHARACTERFLAG_SOLO | CHARACTERFLAG_COLLISION_DISABLED;
		DDNetCharacter.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;
		m_pGameContext->Server()->SnapNewItem(VirtualClientId, DDNetCharacter);
	}
	(void)SnappingClient;
}

void CStealTeeManager::SnapMutationEffects(int SnappingClient)
{
	// Cosmetic particles are deliberately snapped after every character and
	// gameplay object. If the snapshot reaches its item limit, only cosmetics
	// may be dropped instead of leaving a StealTee name without its character.
	for(const CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() == CStealTeeEntity::EState::CARRIED)
			continue;
		pEntity->SnapMutationEffect(SnappingClient);
	}
}

bool CStealTeeManager::HasSpawnAt(vec2 Pos) const
{
	for(const CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(pEntity && !pEntity->IsMarkedForDestroy() && pEntity->State() != CStealTeeEntity::EState::CARRIED && distance(pEntity->m_Pos, Pos) < 1.0f)
			return true;
	}
	return false;
}

void CStealTeeManager::RegisterSpawnPoint(StealTeeTiles::ESpawnerType Type, vec2 Pos)
{
	if(Type == StealTeeTiles::SPAWNER_NONE || !m_pGameContext)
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

void CStealTeeManager::ProcessSpawns()
{
	if(!m_pGameContext || m_vSpawnPoints.empty())
		return;

	ReconcileVirtualClientIds();

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int SpawnIntervalTicks = SPAWN_INTERVAL_SECONDS * m_pGameContext->Server()->TickSpeed();

	for(SSpawnPoint &Point : m_vSpawnPoints)
	{
		if(!Point.m_SpawnedOnce)
			continue;

		if(Point.m_LastSpawnTick < 0 || CurrentTick - Point.m_LastSpawnTick >= SpawnIntervalTicks)
		{
			SpawnAt(Point.m_Type, Point.m_Pos);
			Point.m_LastSpawnTick = CurrentTick;
		}
	}
}

int CStealTeeManager::FindDefinitionIndex(const SStealTeeDefinition &Def) const
{
	const auto &Defs = m_Registry.Definitions();
	for(int i = 0; i < (int)Defs.size(); i++)
	{
		if(str_comp(Defs[i].m_aId, Def.m_aId) == 0)
			return i;
	}
	return -1;
}

bool CStealTeeManager::SpawnDefinitionAt(const SStealTeeDefinition &Def, vec2 Pos, EStealTeeMutation Mutation, bool Broadcast)
{
	if(HasSpawnAt(Pos))
		return false;

	const int VirtualClientId = AllocateVirtualClientId();
	if(VirtualClientId < 0)
		return false;

	const int DefIndex = FindDefinitionIndex(Def);
	CStealTeeEntity *pEntity = new CStealTeeEntity(&m_pGameContext->m_World, Pos, Def, DefIndex, VirtualClientId, Mutation);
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

void CStealTeeManager::SpawnAt(StealTeeTiles::ESpawnerType Type, vec2 Pos)
{
	if(!m_Registry.IsLoaded())
		return;

	SStealTeeDefinition Def;
	EStealTeeMutation Mutation = EStealTeeMutation::NONE;
	const int Tier = Type == StealTeeTiles::SPAWNER_TIER_3 ? 3 : Type == StealTeeTiles::SPAWNER_TIER_2 ? 2 : 1;
	if(!m_Spawner.PickDefinitionForTier(Tier, Def, Mutation))
	{
		log_warn("stealtee", "no tier %d Tee definition at (%.0f, %.0f)", Tier, Pos.x, Pos.y);
		return;
	}

	SpawnDefinitionAt(Def, Pos, Mutation, Tier >= 3);
}

bool CStealTeeManager::SpawnById(const char *pId, vec2 Pos, bool Broadcast)
{
	if(!m_Registry.IsLoaded() || !pId)
		return false;

	SStealTeeDefinition Def;
	if(!m_Spawner.PickById(pId, Def))
		return false;

	return SpawnDefinitionAt(Def, Pos, EStealTeeMutation::NONE, Broadcast);
}

void CStealTeeManager::OnSpawnTile(int EntityIndex, vec2 Pos)
{
	const StealTeeTiles::ESpawnerType Type = StealTeeTiles::SpawnerTypeFromEntity(EntityIndex);
	if(Type != StealTeeTiles::SPAWNER_NONE)
	{
		RegisterSpawnPoint(Type, Pos);
		SpawnAt(Type, Pos);
	}
}

void CStealTeeManager::OnGameTile(int TileIndex, vec2 Pos)
{
	const StealTeeTiles::ESpawnerType Type = StealTeeTiles::SpawnerTypeFromGameTile(TileIndex);
	if(Type != StealTeeTiles::SPAWNER_NONE)
	{
		RegisterSpawnPoint(Type, Pos);
		SpawnAt(Type, Pos);
	}
}

CStealTeeEntity *CStealTeeManager::FindByVirtualClientId(int VirtualClientId) const
{
	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(pEntity && !pEntity->IsMarkedForDestroy() && pEntity->VirtualClientId() == VirtualClientId)
			return pEntity;
	}
	return nullptr;
}

CStealTeeEntity *CStealTeeManager::FindBasedAt(int BaseId, int SlotIndex) const
{
	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() == CStealTeeEntity::EState::BASED && pEntity->BaseId() == BaseId && pEntity->SlotIndex() == SlotIndex)
			return pEntity;
	}
	return nullptr;
}

bool CStealTeeManager::HasFreeBaseSlot(int BaseId) const
{
	const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase)
		return false;
	for(int i = 0; i < (int)pBase->m_vSlots.size(); i++)
	{
		if(!FindBasedAt(BaseId, i))
			return true;
	}
	return false;
}

bool CStealTeeManager::PlayerCarriesStealTee(int ClientId) const
{
	return m_Mount.Get(ClientId) && m_Mount.Get(ClientId)->m_Active;
}

bool CStealTeeManager::PlayerOwnsClaimedStealTee(int ClientId) const
{
	for(const CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() == CStealTeeEntity::EState::CLAIMED && pEntity->CarrierClientId() == ClientId)
			return true;
	}
	return false;
}

bool CStealTeeManager::IsOnRichHookTile(vec2 Pos) const
{
	const int TileX = (int)Pos.x / 32;
	const int TileY = (int)Pos.y / 32;
	return StealTeeTiles::IsRichHookTile(MapTileAt(TileX, TileY));
}

void CStealTeeManager::ProcessHookDenials()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
		if(!pPlayer)
			continue;
		const int HookedId = pPlayer->Core()->HookedPlayer();
		if(m_Accounts.IsVanished(ClientId))
			continue;
		if(!IsVirtualClientId(HookedId))
			continue;

		CStealTeeEntity *pStealTee = FindByVirtualClientId(HookedId);
		if(!pStealTee)
			continue;

		if(pStealTee->State() == CStealTeeEntity::EState::CARRIED && pStealTee->CarrierClientId() == ClientId)
			continue;

		if(pStealTee->State() == CStealTeeEntity::EState::CLAIMED && pStealTee->CarrierClientId() == ClientId)
			continue;

		if(pStealTee->State() == CStealTeeEntity::EState::BASED)
		{
			pPlayer->ReleaseHook();
			continue;
		}

		if(pStealTee->State() == CStealTeeEntity::EState::CLAIMED)
		{
			pPlayer->ReleaseHook();
			continue;
		}

		if(IsOnRichHookTile(pPlayer->m_Pos))
		{
			const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
			const int64_t Balance = pAcc ? pAcc->m_Balance : 0;
			if(Balance < pStealTee->EffectiveCost())
				pPlayer->ReleaseHook();
		}
	}
}

void CStealTeeManager::ProcessBaseClaims()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
		if(!pPlayer)
			continue;
		if(m_Accounts.IsVanished(ClientId))
			continue;

		const int BaseId = m_Bases.BaseIdAt(pPlayer->m_Pos);
		if(BaseId < 0)
			continue;

		const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase || pBase->m_aOwnerLogin[0])
			continue;

		m_Bases.TryClaimBase(ClientId, BaseId);
	}
}

void CStealTeeManager::ProcessIncome()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	if(m_LastIncomeTick > 0 && CurrentTick - m_LastIncomeTick < TickSpeed)
		return;
	m_LastIncomeTick = CurrentTick;
	std::unordered_map<std::string, int> ExperienceByOwner;

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::BASED)
			continue;
		if(!pEntity->OwnerLogin()[0])
			continue;
		if(m_Accounts.FindClientByLogin(pEntity->OwnerLogin()) < 0)
			continue;

		const int BaseAt = m_Bases.BaseIdAt(pEntity->m_Pos);
		if(BaseAt != pEntity->BaseId() || !m_Bases.IsOwner(BaseAt, pEntity->OwnerLogin()))
			continue;

		const SStealTeeAccount *pOwner = m_Accounts.GetByLogin(pEntity->OwnerLogin());
		const int Rebirths = pOwner ? std::clamp(pOwner->m_Rebirths, 0, STEALTEE_MAX_REBIRTHS) : 0;
		const int VipMultiplier = pOwner && pOwner->IsVipActive() ? 2 : 1;
		const int64_t IncomeTenths = StealTeeMultiplyClamped(
			StealTeeMultiplyClamped(pEntity->EffectiveIncome(), 10 + Rebirths),
			VipMultiplier);
		pEntity->AddStoredIncomeTenths(IncomeTenths);
		ExperienceByOwner[pEntity->OwnerLogin()] += pEntity->EffectiveExperience();
	}

	for(const auto &[Login, Experience] : ExperienceByOwner)
	{
		if(Experience > 0)
			m_Accounts.AddExperience(Login.c_str(), Experience);
	}
}

void CStealTeeManager::ApplyVipOfflineIncome(int ClientId, const char *pLogin)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByLogin(pLogin);
	if(!pAcc)
		return;

	const int64_t Now = time_timestamp();
	const int64_t Since = pAcc->m_OfflineIncomeSince;
	const int64_t Until = std::min(Now, pAcc->m_VipUntil);
	int64_t Added = 0;
	const std::vector<SStealTeeSavedSlot> *pSavedSlots = m_Accounts.GetSavedBaseStealTees(pLogin);
	if(Since > 0 && Until > Since && pSavedSlots && !pSavedSlots->empty())
	{
		std::vector<SStealTeeSavedSlot> Slots = *pSavedSlots;
		const int64_t Seconds = Until - Since;
		for(SStealTeeSavedSlot &Slot : Slots)
		{
			if(!Slot.m_Purchased)
				continue;
			const SStealTeeDefinition *pDef = m_Registry.FindById(Slot.m_aDefinitionId);
			if(!pDef)
				continue;
			const int Rebirths = std::clamp(pAcc->m_Rebirths, 0, STEALTEE_MAX_REBIRTHS);
			const int64_t Income = StealTeeIncomeForPeriod(
				pDef->EffectiveIncome(Slot.m_Mutation),
				Seconds,
				10 + Rebirths);
			if(Income <= 0)
				continue;
			const int64_t NewStored = StealTeeAddClamped(Slot.m_StoredBalance, Income);
			Added = StealTeeAddClamped(Added, NewStored - Slot.m_StoredBalance);
			Slot.m_StoredBalance = NewStored;
		}
		m_Accounts.SetSavedBaseStealTees(pLogin, Slots);
	}

	m_Accounts.SetOfflineIncomeSince(pLogin, Now);
	if(Added > 0 && ClientId >= 0)
	{
		char aBuf[96];
		str_format(aBuf, sizeof(aBuf), "VIP оффлайн доход: +%lld", (long long)Added);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
	}
}

void CStealTeeManager::SellStealTee(CStealTeeEntity *pEntity, const char *pBaseOwnerLogin, int NotifyClientId)
{
	if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPurchased())
		return;
	if(!pBaseOwnerLogin || !pBaseOwnerLogin[0])
		return;

	const int64_t Stored = pEntity->StoredBalance();
	const SStealTeeAccount *pOwner = m_Accounts.GetByLogin(pBaseOwnerLogin);
	const int64_t SellPrice = pOwner && pOwner->IsVipActive() ? pEntity->EffectiveCost() : StealTeeSellPrice(pEntity->EffectiveCost());
	const int64_t Payout = StealTeeAddClamped(SellPrice, Stored);

	int NotifyId = NotifyClientId;
	if(NotifyId < 0)
	{
		for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		{
			const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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
				str_format(aBuf, sizeof(aBuf), "Продано за %lld монет (%lld + %lld накоплено)", (long long)Payout, (long long)SellPrice, (long long)Stored);
				m_pGameContext->SendChatTarget(NotifyId, aBuf);
			}
		}
		else if(NotifyId >= 0)
		{
			m_pGameContext->SendChatTarget(NotifyId, "Ошибка продажи: аккаунт не найден");
		}
	}

	const bool WasBased = pEntity->State() == CStealTeeEntity::EState::BASED;
	pEntity->ScheduleDestroy();

	if(WasBased)
		PersistBaseInventory(pBaseOwnerLogin);
}

void CStealTeeManager::ProcessSellTiles()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPurchased())
			continue;
		if(pEntity->SellImmuneUntilTick() >= 0 && CurrentTick <= pEntity->SellImmuneUntilTick())
			continue;
		if(pEntity->State() != CStealTeeEntity::EState::BASED &&
			pEntity->State() != CStealTeeEntity::EState::ABANDONED &&
			pEntity->State() != CStealTeeEntity::EState::CLAIMED)
			continue;

		const int BaseId = m_Bases.FindBaseIdAtSell(pEntity->m_Pos);
		if(BaseId < 0)
			continue;

		const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase || !pBase->m_aOwnerLogin[0])
			continue;

		if(str_comp(pEntity->OwnerLogin(), pBase->m_aOwnerLogin) != 0)
			continue;

		SellStealTee(pEntity, pBase->m_aOwnerLogin);
	}
}

void CStealTeeManager::CollectMoneyOnHit(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->StoredBalance() <= 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || !pEntity->OwnerLogin()[0] || str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) != 0)
		return;

	const int64_t Amount = pEntity->TakeStoredBalance();
	if(Amount <= 0)
		return;

	if(!m_Accounts.AddBalance(pAcc->m_aLogin, Amount))
	{
		pEntity->AddStoredIncome(Amount);
		return;
	}

	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "+%lld", (long long)Amount);
	m_pGameContext->SendChatTarget(ClientId, aBuf);
}

void CStealTeeManager::ProcessSessionIntegrity()
{
	if(!m_pGameContext || !m_pGameContext->Server())
		return;

	m_Accounts.ProcessDuplicateSessions(m_pGameContext->Server());
	const int TickSpeed = std::max(1, m_pGameContext->Server()->TickSpeed());
	if(m_pGameContext->Server()->Tick() % TickSpeed != 0)
		return;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SStealTeeAccount *pAccount = m_Accounts.GetByClient(ClientId);
		if(!pAccount)
			continue;
		const int RuntimeBaseId = m_Bases.BaseIdForOwner(pAccount->m_aLogin);
		if(RuntimeBaseId >= 0 && (!pAccount->m_OwnsBase || pAccount->m_BaseId != RuntimeBaseId))
		{
			ClearRuntimeBase(RuntimeBaseId, pAccount->m_aLogin);
			m_Bases.ReleaseBase(RuntimeBaseId);
			continue;
		}
		if(pAccount && pAccount->m_OwnsBase && pAccount->m_BaseId >= 0)
			SyncTeamToBase(pAccount->m_aLogin);
	}
}

void CStealTeeManager::OnPlayerLoggedIn(int ClientId, const char *pLogin)
{
	if(!m_pGameContext || !pLogin || !pLogin[0])
		return;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;

	const SStealTeeAccount *pAcc = m_Accounts.GetByLogin(pLogin);
	if(!pAcc)
		return;
	m_Roulette.OnPlayerLoggedIn(ClientId);
	ApplyVipOfflineIncome(ClientId, pLogin);
	pAcc = m_Accounts.GetByLogin(pLogin);
	if(!pAcc)
		return;

	int AuthLevel = AUTHED_NO;
	if(pAcc->m_RconRole == EStealTeeAccountRole::HEADADMIN)
		AuthLevel = AUTHED_ADMIN;
	else if(pAcc->m_RconRole == EStealTeeAccountRole::MODERATOR)
		AuthLevel = AUTHED_MOD;
	m_pGameContext->Server()->SetAccountRconAuth(ClientId, AuthLevel, pAcc->m_aLogin);

	CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
	if(pPlayer && pPlayer->m_aTimeoutCode[0] && pAcc->m_AutoLogin)
		m_Accounts.UpdateSessionCredentials(ClientId, m_pGameContext->Server()->ClientAddr(ClientId), pPlayer->m_aTimeoutCode);

	if(ResolveJailForClient(ClientId, true) >= 0)
		ReleaseBaseForJail(ClientId);

	if(pAcc->m_TutorialStage < 3)
	{
		if(!pAcc->m_SavedBaseStealTees.empty())
		{
			m_Accounts.SetTutorialStage(pAcc->m_aLogin, 3);
			char aBuf[256];
			str_format(aBuf, sizeof(aBuf), "%s, молодец, ты уже выполнил все шаги обучения!", m_pGameContext->Server()->ClientName(ClientId));
			QueueGuideMessage(ClientId, aBuf);
		}
		else if(pAcc->m_TutorialStage == 0 && pAcc->m_OwnsBase && pAcc->m_BaseId >= 0)
		{
			AdvanceTutorialAfterBase(ClientId);
		}
		else if(pAcc->m_TutorialStage == 0)
		{
			CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
			const int FreeBaseId = m_Bases.NearestFreeBaseId(pChr ? pChr->m_Pos : vec2(0, 0));
			m_aTutorialTargetBase[ClientId] = FreeBaseId;
			char aBuf[384];
			if(FreeBaseId >= 0)
			{
				m_aTutorialWaitingForBase[ClientId] = false;
				str_format(aBuf, sizeof(aBuf), "%s, теперь займи свободную базу. Следуй за линией из точек.", m_pGameContext->Server()->ClientName(ClientId));
			}
			else
			{
				m_aTutorialWaitingForBase[ClientId] = true;
				StealTeeNoFreeBaseMessage(aBuf, sizeof(aBuf), m_pGameContext->Server()->ClientName(ClientId));
			}
			QueueGuideMessage(ClientId, aBuf);
		}
		else if(pAcc->m_TutorialStage == 1)
		{
			char aBuf[384];
			str_format(aBuf, sizeof(aBuf), "%s, скорее беги покупать своего первого StealTee! Чтобы купить его, достаточно ударить его молотком.", m_pGameContext->Server()->ClientName(ClientId));
			QueueGuideMessage(ClientId, aBuf);
		}
		else if(pAcc->m_TutorialStage == 2)
		{
			char aBuf[512];
			str_format(aBuf, sizeof(aBuf), "%s, скорее неси StealTee на базу и поставь его на одну из стоек.", m_pGameContext->Server()->ClientName(ClientId));
			QueueGuideMessage(ClientId, aBuf);
		}
	}

	if(pAcc->m_OwnsBase && pAcc->m_BaseId >= 0)
	{
		SStealTeeBase *pBase = m_Bases.GetBase(pAcc->m_BaseId);
		if(pBase && (!pBase->m_aOwnerLogin[0] || str_comp(pBase->m_aOwnerLogin, pAcc->m_aLogin) == 0))
		{
			str_copy(pBase->m_aOwnerLogin, pAcc->m_aLogin);
			pBase->m_Members = pAcc->m_Members;
			SyncTeamToBase(pAcc->m_aLogin);
			LoadBaseStealTees(pAcc->m_aLogin, pAcc->m_BaseId);
		}
		else
		{
			log_warn("braintee", "not restoring stale base %d for '%s': occupied locally", pAcc->m_BaseId, pAcc->m_aLogin);
			m_Accounts.ClearBaseOwnership(pAcc->m_aLogin);
			m_pGameContext->SendChatTarget(ClientId, "Your previous base is occupied. Claim a free base; your StealTees are safe.");
		}
	}
}

void CStealTeeManager::OnTimeoutCode(int ClientId, const char *pTimeoutCode)
{
	if(!m_pGameContext || !pTimeoutCode || !pTimeoutCode[0])
		return;
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;
	if(m_pGameContext->Server()->ClientSlotEmpty(ClientId))
		return;

	const NETADDR *pAddr = m_pGameContext->Server()->ClientAddr(ClientId);
	ResolveJailForClient(ClientId, true);
	if(m_Accounts.IsLoggedIn(ClientId))
	{
		m_Accounts.UpdateSessionCredentials(ClientId, pAddr, pTimeoutCode);
		return;
	}

	if(!m_Accounts.TryAutoLogin(ClientId, pAddr, pTimeoutCode))
		return;

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return;

	OnPlayerLoggedIn(ClientId, pAcc->m_aLogin);

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "Автовход выполнен. Баланс: %lld", (long long)pAcc->m_Balance);
	m_pGameContext->SendChatTarget(ClientId, aBuf);
}

void CStealTeeManager::ProcessUnpinPlacement()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() != CStealTeeEntity::EState::ABANDONED || pEntity->UnpinReadyTick() < 0)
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

		const SStealTeeAccount *pAcc = nullptr;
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
			const int64_t Cost = pEntity->EffectiveCost();
			if(pAcc->m_Balance < Cost)
				continue;
			if(!m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
				continue;
			pEntity->SetPurchased(true);
		}

		pEntity->SetBased(BaseId, SlotIndex, pAcc->m_aLogin, pEntity->IsPurchased());
		const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(pBase)
			pEntity->m_Pos = pBase->m_vSlots[SlotIndex];
		PersistBaseInventory(pAcc->m_aLogin);
	}
}

void CStealTeeManager::ProcessCarryDrop(int ClientId)
{
	if(!m_Mount.Get(ClientId) || !m_Mount.Get(ClientId)->m_Active)
		return;

	CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
	if(!pPlayer)
	{
		DropCarriedStealTeeOnDeath(ClientId);
		return;
	}

	if(!pPlayer->IsAlive())
		DropCarriedStealTeeOnDeath(ClientId);
}

void CStealTeeManager::ProcessStolenReturns()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
		if(!pMount || !pMount->m_Active || !pMount->m_IsStolen)
			continue;

		CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
		if(!pPlayer || !pPlayer->IsAlive() || pPlayer->m_FreezeTime <= 0)
			continue;

		ReturnCarriedStealTee(ClientId);
	}
}

void CStealTeeManager::RewardInterruptedStealOnDisconnect(int OwnerClientId)
{
	if(!m_pGameContext || OwnerClientId < 0 || OwnerClientId >= SERVER_MAX_CLIENTS)
		return;

	const SStealTeeAccount *pOwnerAcc = m_Accounts.GetByClient(OwnerClientId);
	if(!pOwnerAcc)
		return;

	char aOwnerLogin[sizeof(pOwnerAcc->m_aLogin)];
	str_copy(aOwnerLogin, pOwnerAcc->m_aLogin);
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int ActiveWindow = CStealTeeEntity::HAMMER_HIT_WINDOW_SECONDS * m_pGameContext->Server()->TickSpeed();
	std::array<CStealTeeEntity *, SERVER_MAX_CLIENTS> apBestCandidate{};

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::BASED)
			continue;
		if(str_comp(pEntity->OwnerLogin(), aOwnerLogin) != 0 || pEntity->HammerHits() < 3)
			continue;
		if(pEntity->LastHammerTick() < 0 || CurrentTick - pEntity->LastHammerTick() > ActiveWindow)
			continue;

		const int ThiefId = pEntity->HammerClientId();
		if(ThiefId < 0 || ThiefId >= SERVER_MAX_CLIENTS || ThiefId == OwnerClientId)
			continue;
		if(m_pGameContext->Server()->ClientSlotEmpty(ThiefId) || !m_pGameContext->m_apPlayers[ThiefId])
			continue;
		CCharacter *pThief = m_pGameContext->GetPlayerChar(ThiefId);
		const SStealTeeAccount *pThiefAcc = m_Accounts.GetByClient(ThiefId);
		if(!pThief || !pThief->IsAlive() || !pThiefAcc || m_Bases.BaseIdForOwner(pThiefAcc->m_aLogin) < 0 || PlayerCarriesStealTee(ThiefId))
			continue;

		CStealTeeEntity *pCurrentBest = apBestCandidate[ThiefId];
		if(!pCurrentBest || pEntity->HammerHits() > pCurrentBest->HammerHits() ||
			(pEntity->HammerHits() == pCurrentBest->HammerHits() && pEntity->LastHammerTick() > pCurrentBest->LastHammerTick()))
			apBestCandidate[ThiefId] = pEntity;
	}

	bool InventoryChanged = false;
	for(int ThiefId = 0; ThiefId < SERVER_MAX_CLIENTS; ThiefId++)
	{
		CStealTeeEntity *pEntity = apBestCandidate[ThiefId];
		CCharacter *pThief = m_pGameContext->GetPlayerChar(ThiefId);
		if(!pEntity || !pThief || PlayerCarriesStealTee(ThiefId) ||
			pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::BASED ||
			str_comp(pEntity->OwnerLogin(), aOwnerLogin) != 0)
			continue;
		if(!m_Mount.TryMount(pThief, pEntity, true))
			continue;

		pEntity->ClearLastOwnerLogin();
		pEntity->SetCarried(ThiefId);
		InventoryChanged = true;
		m_pGameContext->SendChatTarget(ThiefId, "Хозяин вышел — StealTee сразу оказался у вас на голове");
	}

	if(InventoryChanged)
		PersistBaseInventory(aOwnerLogin);
}

bool CStealTeeManager::SpawnCarriedStealTee(const SStealTeeMountState &Mount, int BaseId, int SlotIndex, int CarrierClientId, bool TransferOwnershipToCarrier)
{
	const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || SlotIndex < 0 || SlotIndex >= (int)pBase->m_vSlots.size())
		return false;
	if(FindBasedAt(BaseId, SlotIndex))
		return false;

	vec2 Pos = pBase->m_vSlots[SlotIndex];
	if(HasSpawnAt(Pos))
		return false;

	const char *pOwnerLogin = Mount.m_aStealTeeOwnerLogin;
	if(Mount.m_IsStolen && TransferOwnershipToCarrier)
	{
		const SStealTeeAccount *pCarrierAcc = m_Accounts.GetByClient(CarrierClientId);
		if(!pCarrierAcc)
			return false;
		pOwnerLogin = pCarrierAcc->m_aLogin;
	}

	CStealTeeEntity *pEntity = FindByVirtualClientId(Mount.m_VirtualClientId);
	if(!pEntity)
	{
		pEntity = new CStealTeeEntity(&m_pGameContext->m_World, Pos, Mount.m_Definition, Mount.m_DefinitionIndex, Mount.m_VirtualClientId, Mount.m_Mutation);
		m_vpEntities.push_back(pEntity);
		pEntity->SetPurchased(Mount.m_Purchased);
		if(Mount.m_StoredBalance > 0)
			pEntity->AddStoredIncome(Mount.m_StoredBalance);
	}
	pEntity->m_Pos = Pos;
	pEntity->Core().m_Pos = Pos;
	pEntity->Core().m_Vel = vec2(0, 0);
	pEntity->SetBased(BaseId, SlotIndex, pOwnerLogin, Mount.m_Purchased);
	if(pOwnerLogin && pOwnerLogin[0])
		PersistBaseInventory(pOwnerLogin);
	return true;
}

bool CStealTeeManager::DropCarriedStealTeeOnDeath(int ClientId)
{
	const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active) return false;
	if(pMount->m_IsStolen) return ReturnCarriedStealTee(ClientId);
	const SStealTeeMountState MountCopy = *pMount;
	CStealTeeEntity *pEntity = FindByVirtualClientId(MountCopy.m_VirtualClientId);
	vec2 DropPos = pEntity ? pEntity->m_Pos : vec2(0.0f, 0.0f);
	if(CCharacter *pCarrier = m_pGameContext->GetPlayerChar(ClientId)) DropPos = pCarrier->m_Pos;
	if(!pEntity)
	{
		pEntity = new CStealTeeEntity(&m_pGameContext->m_World, DropPos, MountCopy.m_Definition, MountCopy.m_DefinitionIndex, MountCopy.m_VirtualClientId, MountCopy.m_Mutation);
		m_vpEntities.push_back(pEntity);
		pEntity->SetPurchased(MountCopy.m_Purchased);
		if(MountCopy.m_StoredBalance > 0) pEntity->AddStoredIncome(MountCopy.m_StoredBalance);
	}
	m_Mount.Dismount(*this, ClientId, false);
	pEntity->m_Pos = DropPos; pEntity->Core().m_Pos = DropPos; pEntity->Core().m_Vel = vec2(0.0f, 0.0f);
	pEntity->ReleaseToNeutral(m_pGameContext->Server()->Tick());
	return true;
}

bool CStealTeeManager::ReturnCarriedStealTee(int ClientId)
{
	const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active)
		return false;

	const int MountedVirtualClientId = pMount->m_VirtualClientId;
	const auto ReleaseInWorld = [&]() {
		CStealTeeEntity *pEntity = FindByVirtualClientId(MountedVirtualClientId);
		m_Mount.Dismount(*this, ClientId, pEntity == nullptr);
		if(!pEntity)
			return;
		if(CCharacter *pCarrier = m_pGameContext->GetPlayerChar(ClientId))
		{
			pEntity->m_Pos = pCarrier->m_Pos;
			pEntity->Core().m_Pos = pCarrier->m_Pos;
		}
		pEntity->ReleaseToNeutral(m_pGameContext->Server()->Tick());
	};

	int BaseId = m_Bases.BaseIdForOwner(pMount->m_aStealTeeOwnerLogin);
	if(BaseId < 0)
		BaseId = pMount->m_OriginalBaseId;

	int SlotIndex = pMount->m_OriginalSlotIndex;
	if(BaseId < 0)
	{
		ReleaseInWorld();
		return false;
	}

	if(SlotIndex < 0 || FindBasedAt(BaseId, SlotIndex))
	{
		SlotIndex = -1;
		const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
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
		ReleaseInWorld();
		return false;
	}

	const SStealTeeMountState MountCopy = *pMount;
	if(!SpawnCarriedStealTee(MountCopy, BaseId, SlotIndex, ClientId, false))
	{
		ReleaseInWorld();
		return false;
	}

	m_Mount.Dismount(*this, ClientId, false);
	return true;
}

bool CStealTeeManager::TryDropMountedStealTee(CCharacter *pPlayer)
{
	if(!pPlayer || !m_pGameContext)
		return false;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	if(m_Roulette.IsRewardMounted(ClientId))
	{
		m_pGameContext->SendChatTarget(ClientId, "Награду рулетки нельзя бросить: отнесите её на базу");
		return true;
	}
	SStealTeeMountState *pMount = m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active)
		return false;
	if(pMount->m_IsStolen)
		return false;

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int WindowTicks = CStealTeeEntity::UNPIN_HIT_WINDOW_SECONDS * m_pGameContext->Server()->TickSpeed();
	if(pMount->m_LastDropHammerTick >= 0 && CurrentTick - pMount->m_LastDropHammerTick >= WindowTicks)
		pMount->m_DropHammerHits = 0;

	if(pMount->m_DropHammerHits == 0)
		pMount->m_LastDropHammerTick = CurrentTick;
	pMount->m_DropHammerHits++;

	if(pMount->m_DropHammerHits < CStealTeeEntity::OWNER_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Бросить braintee: %d/%d", pMount->m_DropHammerHits, CStealTeeEntity::OWNER_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return true;
	}

	const SStealTeeMountState MountCopy = *pMount;
	CStealTeeEntity *pEntity = FindByVirtualClientId(MountCopy.m_VirtualClientId);
	if(!pEntity)
	{
		pEntity = new CStealTeeEntity(&m_pGameContext->m_World, pPlayer->m_Pos, MountCopy.m_Definition, MountCopy.m_DefinitionIndex, MountCopy.m_VirtualClientId, MountCopy.m_Mutation);
		m_vpEntities.push_back(pEntity);
		pEntity->SetPurchased(MountCopy.m_Purchased);
		if(MountCopy.m_StoredBalance > 0)
			pEntity->AddStoredIncome(MountCopy.m_StoredBalance);
	}
	m_Mount.Dismount(*this, ClientId, false);

	const float Side = pPlayer->Core()->m_Input.m_Direction < 0 ? -1.0f : 1.0f;
	const vec2 aDropOffsets[] = {
		vec2(Side * 64.0f, 0.0f),
		vec2(-Side * 64.0f, 0.0f),
		vec2(Side * 48.0f, 32.0f),
		vec2(0.0f, 48.0f)};
	vec2 DropPos = pPlayer->m_Pos;
	for(const vec2 &Offset : aDropOffsets)
	{
		const vec2 Candidate = pPlayer->m_Pos + Offset;
		if(!m_pGameContext->Collision()->TestBox(Candidate, CCharacterCore::PhysicalSizeVec2()))
		{
			DropPos = Candidate;
			break;
		}
	}
	pEntity->m_Pos = DropPos;
	pEntity->Core().m_Pos = DropPos;
	pEntity->ReleaseToNeutral(CurrentTick);
	pEntity->SetRawVelocity(vec2(Side * 6.0f, -2.0f));

	m_pGameContext->SendChatTarget(ClientId, "Braintee брошен");
	return true;
}

bool CStealTeeManager::PlaceCarriedAt(int ClientId, int BaseId, int SlotIndex)
{
	if(m_Accounts.IsVanished(ClientId))
		return false;

	const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
	if(!pMount || !pMount->m_Active)
		return false;

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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
		const int OwnerBaseId = m_Bases.BaseIdForOwner(pMount->m_aStealTeeOwnerLogin);
		const bool OnCarrierBase = CarrierBaseId >= 0 && BaseId == CarrierBaseId;
		const bool OnOwnerBase = OwnerBaseId >= 0 && BaseId == OwnerBaseId &&
			m_Accounts.AreTeammates(pMount->m_aStealTeeOwnerLogin, pAcc->m_aLogin);
		if(!OnCarrierBase && !OnOwnerBase)
			return false;
	}

	if(!m_Roulette.PreparePlacement(ClientId, BaseId, SlotIndex))
		return false;
	if(!SpawnCarriedStealTee(*pMount, BaseId, SlotIndex, ClientId, pMount->m_IsStolen))
	{
		m_Roulette.PlacementFailed(ClientId);
		return false;
	}

	if(!m_Roulette.PlacementFinished(ClientId))
	{
		if(CStealTeeEntity *pEntity = FindByVirtualClientId(pMount->m_VirtualClientId))
			pEntity->SetCarried(ClientId);
		return false;
	}
	m_Mount.Dismount(*this, ClientId, false);
	AdvanceTutorialAfterPlacement(ClientId);
	return true;
}

void CStealTeeManager::ProcessGuaranteedEliteSpawn()
{
	if(!m_pGameContext || !m_Registry.IsLoaded() || m_vSpawnPoints.empty())
		return;

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int IntervalTicks = GUARANTEED_ELITE_SPAWN_SECONDS * m_pGameContext->Server()->TickSpeed();
	if(CurrentTick - m_LastGuaranteedEliteSpawnTick < IntervalTicks)
		return;

	CPrng *pPrng = m_pGameContext->m_World.m_Core.m_pPrng;
	if(!pPrng)
		return;

	std::vector<const SStealTeeDefinition *> vpEliteTees;
	for(const SStealTeeDefinition &Def : m_Registry.Definitions())
	{
		if(Def.m_Rarity == EStealTeeRarity::ELITE)
			vpEliteTees.push_back(&Def);
	}
	if(vpEliteTees.empty())
		return;

	std::vector<int> vFreeSpawns;
	for(int i = 0; i < (int)m_vSpawnPoints.size(); i++)
	{
		if(m_vSpawnPoints[i].m_Type == StealTeeTiles::SPAWNER_TIER_3 && !HasSpawnAt(m_vSpawnPoints[i].m_Pos))
			vFreeSpawns.push_back(i);
	}
	if(vFreeSpawns.empty())
		return;

	const SStealTeeDefinition &Def = *vpEliteTees[pPrng->RandomBits() % vpEliteTees.size()];
	const int SpawnIndex = vFreeSpawns[pPrng->RandomBits() % vFreeSpawns.size()];
	if(SpawnDefinitionAt(Def, m_vSpawnPoints[SpawnIndex].m_Pos, EStealTeeMutation::NONE, true))
	{
		m_LastGuaranteedEliteSpawnTick = CurrentTick;
		m_pGameContext->CreateSoundGlobal(SOUND_CTF_RETURN);
	}
}

void CStealTeeManager::TryBuyAndClaim(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();

	if(PlayerCarriesStealTee(ClientId))
	{
		m_pGameContext->SendChatTarget(ClientId, "You are already carrying a stolen braintee");
		return;
	}

	if(PlayerOwnsClaimedStealTee(ClientId))
	{
		m_pGameContext->SendChatTarget(ClientId, "You already own a braintee");
		return;
	}

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		m_pGameContext->SendChatTarget(ClientId, "Login to buy braintees");
		return;
	}
	const int RuntimeBaseId = m_Bases.BaseIdForOwner(pAcc->m_aLogin);
	if(RuntimeBaseId < 0)
	{
		m_pGameContext->SendChatTarget(ClientId, "Сначала займите базу");
		return;
	}
	if(!HasFreeBaseSlot(RuntimeBaseId))
	{
		m_pGameContext->SendChatTarget(ClientId, "На базе нет свободной стойки");
		return;
	}

	const int64_t Cost = pEntity->EffectiveCost();
	bool BoughtNow = false;
	if(!pEntity->IsPurchased())
	{
		if(pAcc->m_Balance < Cost)
		{
			char aBuf[64];
			str_format(aBuf, sizeof(aBuf), "не хватает %lld", (long long)Cost);
			m_pGameContext->SendChatTarget(ClientId, aBuf);
			return;
		}

		SStealTeeAccount *pMutable = m_Accounts.GetByClient(ClientId);
		if(!pMutable || !m_Accounts.SpendBalance(pAcc->m_aLogin, Cost))
		{
			char aDetails[256];
			str_format(aDetails, sizeof(aDetails), "purchase debit rejected: braintee=%s id=%s cost=%lld cached_balance=%lld",
				pEntity->Definition().m_aName, pEntity->Definition().m_aId, (long long)Cost, (long long)pAcc->m_Balance);
			m_pGameContext->StealTeeDiscordLogger()->LogPossibleDupe(ClientId, pAcc->m_aLogin, "account debit failed", aDetails);
			m_pGameContext->SendChatTarget(ClientId, "Покупка не прошла: баланс изменился. Попробуйте ещё раз");
			return;
		}
		pEntity->SetPurchased(true);
		BoughtNow = true;

		const SStealTeeAccount *pUpdated = m_Accounts.GetByClient(ClientId);
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "-%lld [%lld]", (long long)Cost, (long long)(pUpdated ? pUpdated->m_Balance : 0));
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		m_pGameContext->StealTeeDiscordLogger()->LogPurchase(
			ClientId,
			pAcc->m_aLogin,
			pEntity->Definition().m_aId,
			pEntity->Definition().m_aName,
			Cost,
			pUpdated ? pUpdated->m_Balance : 0);
	}

	pEntity->SetClaimed(ClientId, pAcc->m_aLogin);
	if(m_Mount.TryMount(pPlayer, pEntity, false))
	{
		pEntity->SetCarried(ClientId);
	}
	if(BoughtNow)
		AdvanceTutorialAfterPurchase(ClientId);
}

void CStealTeeManager::ReleaseClaim(CStealTeeEntity *pEntity)
{
	if(!pEntity || pEntity->State() != CStealTeeEntity::EState::CLAIMED)
		return;

	pEntity->ReleaseToNeutral(m_pGameContext->Server()->Tick());
}

void CStealTeeManager::ReleaseClaimByOwner(int ClientId)
{
	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		if(pEntity->State() == CStealTeeEntity::EState::CLAIMED && pEntity->CarrierClientId() == ClientId)
			ReleaseClaim(pEntity);
	}
}

void CStealTeeManager::ProcessClaimedRelease()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int FreezeReleaseTicks = CStealTeeEntity::CLAIM_FREEZE_RELEASE_SECONDS * TickSpeed;

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::CLAIMED)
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
		if(Dist > (float)CStealTeeEntity::CLAIM_MAX_DISTANCE)
			ReleaseClaim(pEntity);
	}
}

void CStealTeeManager::ProcessClaimedPlacement()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::CLAIMED)
			continue;

		if(pEntity->SellImmuneUntilTick() >= 0 && CurrentTick <= pEntity->SellImmuneUntilTick())
			continue;

		const int ClientId = pEntity->CarrierClientId();
		if(m_Accounts.IsVanished(ClientId))
		{
			ReleaseClaimByOwner(ClientId);
			continue;
		}
		const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pAcc || pAcc->m_BaseId < 0)
			continue;

		const int BaseId = m_Bases.BaseIdAt(pEntity->m_Pos);
		if(BaseId < 0 || !m_Bases.CanUseBase(BaseId, pAcc->m_aLogin))
			continue;

		const int SlotIndex = m_Bases.SlotIndexAt(BaseId, pEntity->m_Pos);
		if(SlotIndex < 0 || FindBasedAt(BaseId, SlotIndex))
			continue;

		const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
		if(!pBase)
			continue;

		const vec2 SlotPos = pBase->m_vSlots[SlotIndex];
		pEntity->m_Pos = SlotPos;
		pEntity->Core().m_Pos = SlotPos;
		pEntity->Core().m_Vel = vec2(0, 0);
		pEntity->SetBased(BaseId, SlotIndex, pAcc->m_aLogin, pEntity->IsPurchased());
		PersistBaseInventory(pAcc->m_aLogin);
		AdvanceTutorialAfterPlacement(ClientId);
	}
}

void CStealTeeManager::TryStealFromBase(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CStealTeeEntity::EState::BASED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		m_pGameContext->SendChatTarget(ClientId, "Login to steal braintees");
		return;
	}
	if(m_Bases.BaseIdForOwner(pAcc->m_aLogin) < 0)
	{
		m_pGameContext->SendChatTarget(ClientId, "Сначала займите базу");
		return;
	}

	if(str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0)
		return;

	pEntity->RegisterHammerHit(ClientId, m_pGameContext->Server()->Tick());
	if(pEntity->HammerHits() < CStealTeeEntity::STEAL_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Кража: %d/%d", pEntity->HammerHits(), CStealTeeEntity::STEAL_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	if(PlayerCarriesStealTee(ClientId))
		return;

	if(m_Mount.TryMount(pPlayer, pEntity, true))
	{
		pEntity->ClearLastOwnerLogin();
		const int VictimClientId = m_Accounts.FindClientByLogin(pEntity->OwnerLogin());
		if(VictimClientId >= 0)
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "%s крадёт ваш braintee!", m_pGameContext->Server()->ClientName(ClientId));
			m_pGameContext->SendBroadcast(aBuf, VictimClientId);
		}

		pEntity->SetCarried(ClientId);
		PersistBaseInventory(pEntity->OwnerLogin());
	}
}

void CStealTeeManager::TryCollectFarm(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CStealTeeEntity::EState::BASED)
		return;
	if(pEntity->StoredBalance() <= 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) != 0)
		return;

	const int64_t Amount = pEntity->TakeStoredBalance();
	if(Amount <= 0)
		return;
	if(!m_Accounts.AddBalance(pAcc->m_aLogin, Amount))
	{
		pEntity->AddStoredIncome(Amount);
		return;
	}

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "Собрано %lld монет с braintee", (long long)Amount);
	m_pGameContext->SendChatTarget(ClientId, aBuf);

	const CClientMask EventMask = m_pGameContext->m_pController->GetMaskForPlayerWorldEvent(ClientId);
	m_pGameContext->CreateHammerHit(pEntity->m_Pos, EventMask);
	m_pGameContext->CreateSound(pEntity->m_Pos, SOUND_HAMMER_FIRE, EventMask);
}

void CStealTeeManager::TryOwnerUnpin(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CStealTeeEntity::EState::BASED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return;
	if(m_Bases.BaseIdForOwner(pAcc->m_aLogin) < 0)
	{
		m_pGameContext->SendChatTarget(ClientId, "Сначала займите базу");
		return;
	}

	const bool IsEntityOwner = pEntity->OwnerLogin()[0] && str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0;
	const bool IsBaseOwner = pEntity->BaseId() >= 0 && m_Bases.IsOwner(pEntity->BaseId(), pAcc->m_aLogin);
	if(!IsEntityOwner && !IsBaseOwner)
		return;
	pEntity->RegisterUnpinHit(m_pGameContext->Server()->Tick());
	CollectMoneyOnHit(pPlayer, pEntity);
	if(pEntity->UnpinHammerHits() < CStealTeeEntity::OWNER_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Снятие со стойки: %d/%d", pEntity->UnpinHammerHits(), CStealTeeEntity::OWNER_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	const int OriginalBaseId = pEntity->BaseId();
	const int OriginalSlotIndex = pEntity->SlotIndex();
	char aOriginalOwner[64];
	str_copy(aOriginalOwner, pEntity->OwnerLogin());
	pEntity->SetClaimed(ClientId, pAcc->m_aLogin, true);
	if(!PersistBaseInventory(pAcc->m_aLogin))
	{
		pEntity->SetBased(OriginalBaseId, OriginalSlotIndex, aOriginalOwner, pEntity->IsPurchased());
		const SStealTeeBase *pBase = m_Bases.GetBase(OriginalBaseId);
		if(pBase && OriginalSlotIndex >= 0 && OriginalSlotIndex < (int)pBase->m_vSlots.size())
		{
			pEntity->m_Pos = pBase->m_vSlots[OriginalSlotIndex];
			pEntity->Core().m_Pos = pEntity->m_Pos;
			pEntity->Core().m_Vel = vec2(0, 0);
		}
		m_pGameContext->SendChatTarget(ClientId, "Не удалось сохранить снятие. StealTee остался на стойке");
		return;
	}
	m_pGameContext->SendChatTarget(ClientId, "Braintee снят со стойки");
}

void CStealTeeManager::TryOwnerDropClaim(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || pEntity->State() != CStealTeeEntity::EState::CLAIMED)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	if(pEntity->CarrierClientId() != ClientId)
		return;

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) != 0)
		return;

	pEntity->RegisterUnpinHit(m_pGameContext->Server()->Tick());
	if(pEntity->UnpinHammerHits() < CStealTeeEntity::OWNER_HAMMER_HITS)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "Бросить braintee: %d/%d", pEntity->UnpinHammerHits(), CStealTeeEntity::OWNER_HAMMER_HITS);
		m_pGameContext->SendChatTarget(ClientId, aBuf);
		return;
	}

	if(pPlayer->Core()->HookedPlayer() == pEntity->VirtualClientId())
		pPlayer->ReleaseHook();

	ReleaseClaim(pEntity);
	m_pGameContext->SendChatTarget(ClientId, "Braintee брошен");
}

void CStealTeeManager::OnPlayerHammerHit(CCharacter *pPlayer, CStealTeeEntity *pEntity)
{
	if(!pPlayer || !pEntity || !pEntity->CanBeHitBy(pPlayer->GetPlayer()->GetCid()))
		return;
	if(m_Accounts.IsVanished(pPlayer->GetPlayer()->GetCid()))
		return;

	if(pEntity->State() == CStealTeeEntity::EState::BASED)
	{
		const int ClientId = pPlayer->GetPlayer()->GetCid();
		const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pAcc)
		{
			m_pGameContext->SendChatTarget(ClientId, "Login to interact with braintees");
			return;
		}

		const bool IsEntityOwner = pEntity->OwnerLogin()[0] && str_comp(pEntity->OwnerLogin(), pAcc->m_aLogin) == 0;
		const bool IsBaseOwner = pEntity->BaseId() >= 0 && m_Bases.IsOwner(pEntity->BaseId(), pAcc->m_aLogin);
		if(IsEntityOwner || IsBaseOwner)
		{
			TryOwnerUnpin(pPlayer, pEntity);
		}
		else
		{
			TryStealFromBase(pPlayer, pEntity);
		}
		return;
	}

	if(pEntity->State() == CStealTeeEntity::EState::CLAIMED)
	{
		TryOwnerDropClaim(pPlayer, pEntity);
		return;
	}

	if(pEntity->State() == CStealTeeEntity::EState::FREE || pEntity->State() == CStealTeeEntity::EState::ABANDONED)
		TryBuyAndClaim(pPlayer, pEntity);
}

void CStealTeeManager::OnButtonHammerHit(CCharacter *pPlayer, int BaseId)
{
	if(!pPlayer || BaseId < 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	if(m_Accounts.IsVanished(ClientId))
		return;
	const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || !pBase->m_HasButton)
		return;

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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

	m_pGameContext->SendChatTarget(ClientId, "Дверь открыта");
}


void CStealTeeManager::OnDoorHammerHit(CCharacter *pPlayer, int BaseId)
{
	if(!m_pGameContext || !pPlayer || BaseId < 0)
		return;

	const int ClientId = pPlayer->GetPlayer()->GetCid();
	const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || !pBase->m_HasDoor)
		return;

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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

void CStealTeeManager::CreateRconParticles(int Effect)
{
	static const vec2 s_aOffsets[] = {
		vec2(0.0f, -34.0f), vec2(30.0f, -18.0f), vec2(30.0f, 18.0f), vec2(0.0f, 34.0f),
		vec2(-30.0f, 18.0f), vec2(-30.0f, -18.0f), vec2(46.0f, 0.0f), vec2(-46.0f, 0.0f)};
	const int TickSpeed = m_pGameContext->Server()->TickSpeed() > 0 ? m_pGameContext->Server()->TickSpeed() : 1;
	const int OffsetTick = m_pGameContext->Server()->Tick() / TickSpeed;
	int Index = 0;
	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		const vec2 Pos = pEntity->m_Pos;
		m_pGameContext->CreatePlayerSpawn(Pos);
		m_pGameContext->CreateDeath(Pos + s_aOffsets[(OffsetTick + Index) % std::size(s_aOffsets)], -1);
		if(Effect >= 3)
		{
			m_pGameContext->CreateHammerHit(Pos + s_aOffsets[(OffsetTick + Index + 2) % std::size(s_aOffsets)]);
			m_pGameContext->CreateExplosionVisual(Pos + s_aOffsets[(OffsetTick + Index + 4) % std::size(s_aOffsets)]);
			m_pGameContext->CreateSound(Pos, SOUND_PLAYER_SPAWN);
		}
		Index++;
	}
}

void CStealTeeManager::OnPlayerHooked(int ClientId, int HookedId)
{
	(void)ClientId;
	(void)HookedId;
}

void CStealTeeManager::OnPlayerDeath(int ClientId)
{
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS)
		m_aBaseInvincibleApplied[ClientId] = false;
	if(!m_Roulette.StashMountedReward(ClientId))
		DropCarriedStealTeeOnDeath(ClientId);
	ReleaseClaimByOwner(ClientId);
}

bool CStealTeeManager::StartRouletteSelection(int ClientId, std::string &ErrorOut)
{
	return m_Roulette.StartSelection(ClientId, ErrorOut);
}

bool CStealTeeManager::OnRouletteHammerFire(CCharacter *pPlayer, vec2 TargetPos)
{
	return m_Roulette.OnHammerFire(pPlayer, TargetPos);
}

std::string CStealTeeManager::RouletteStatus() const
{
	return m_Roulette.Status();
}

bool CStealTeeManager::CancelRoulette(std::string &MessageOut)
{
	return m_Roulette.Cancel(MessageOut);
}

bool CStealTeeManager::ForceRouletteResult(int Result, std::string &MessageOut)
{
	return m_Roulette.ForceNextResult(Result, MessageOut);
}

bool CStealTeeManager::RequestLogout(int ClientId, std::string &ErrorOut)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
	{
		ErrorOut = "Команда доступна только игроку";
		return false;
	}
	if(!m_Accounts.GetByClient(ClientId))
	{
		ErrorOut = "Вы не вошли в аккаунт";
		return false;
	}
	if(m_aLogoutEndTick[ClientId] > m_pGameContext->Server()->Tick())
	{
		ErrorOut = "Выход из аккаунта уже запущен";
		return false;
	}
	if(!m_pGameContext->m_apPlayers[ClientId]->GetCharacter())
	{
		ErrorOut = "Для выхода из аккаунта нужно быть живым";
		return false;
	}

	const int TickSpeed = std::max(1, m_pGameContext->Server()->TickSpeed());
	m_aLogoutEndTick[ClientId] = m_pGameContext->Server()->Tick() + LOGOUT_DELAY_SECONDS * TickSpeed;
	m_aLogoutLastSeconds[ClientId] = -1;
	return true;
}

void CStealTeeManager::ProcessLogouts()
{
	if(!m_pGameContext || !m_pGameContext->Server())
		return;

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = std::max(1, m_pGameContext->Server()->TickSpeed());
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(m_aLogoutEndTick[ClientId] <= 0)
			continue;

		CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
		if(!pPlayer || !m_Accounts.GetByClient(ClientId))
		{
			m_aLogoutEndTick[ClientId] = 0;
			m_aLogoutLastSeconds[ClientId] = -1;
			continue;
		}

		const int RemainingTicks = m_aLogoutEndTick[ClientId] - CurrentTick;
		if(RemainingTicks > 0)
		{
			const int RemainingSeconds = (RemainingTicks + TickSpeed - 1) / TickSpeed;
			if(RemainingSeconds != m_aLogoutLastSeconds[ClientId])
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), "Выход из аккаунта через %d сек.", RemainingSeconds);
				m_pGameContext->SendBroadcast(aBuf, ClientId, true);
				m_aLogoutLastSeconds[ClientId] = RemainingSeconds;
			}
			continue;
		}

		m_aLogoutEndTick[ClientId] = 0;
		m_aLogoutLastSeconds[ClientId] = -1;
		if(!pPlayer->GetCharacter())
		{
			m_pGameContext->SendBroadcast("", ClientId, true);
			m_pGameContext->SendChatTarget(ClientId, "Выход отменен: персонаж должен быть живым");
			continue;
		}

		pPlayer->KillCharacter(WEAPON_SELF);
		OnPlayerLogout(ClientId);
		pPlayer->Respawn();
		m_pGameContext->SendBroadcast("", ClientId, true);
		m_pGameContext->SendChatTarget(ClientId, "Вы вышли из аккаунта");
	}
}

void CStealTeeManager::OnPlayerLogout(int ClientId)
{
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS)
	{
		m_aLogoutEndTick[ClientId] = 0;
		m_aLogoutLastSeconds[ClientId] = -1;
		m_aAdminAllCustomWeapons[ClientId] = false;
		m_aAdminCustomWeaponMask[ClientId] = 0;
	}
	const bool RouletteRewardStashed = m_Roulette.StashMountedReward(ClientId);
	if(!RouletteRewardStashed)
		ReturnCarriedStealTee(ClientId);
	ProcessCarryDrop(ClientId);
	ReleaseClaimByOwner(ClientId);

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(pAcc && pAcc->m_Vanish)
	{
		std::string Error;
		if(!ToggleVanish(ClientId, Error))
			m_Accounts.SetVanish(pAcc->m_aLogin, false);
	}
	RemoveBaseInvincibleEffect(ClientId);
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS)
		m_aVanishReturnValid[ClientId] = false;
	pAcc = m_Accounts.GetByClient(ClientId);
	char aOfflineLogin[64] = "";
	if(pAcc)
		str_copy(aOfflineLogin, pAcc->m_aLogin);
	if(pAcc)
	{
		char aLogin[sizeof(pAcc->m_aLogin)];
		str_copy(aLogin, pAcc->m_aLogin);
		const int RuntimeBaseId = m_Bases.BaseIdForOwner(aLogin);

		if(RuntimeBaseId >= 0)
		{
			StealTeeDbg("OnPlayerLogout: client %d save and clear base %d for '%s'", ClientId, RuntimeBaseId, aLogin);
			PersistBaseInventory(aLogin);
			ClearRuntimeBase(RuntimeBaseId, aLogin);
			m_Bases.ReleaseBase(RuntimeBaseId);
		}
		// Always clear the shared ownership record. The local account cache can
		// be stale when another server wrote the claim.
		m_Accounts.ClearBaseOwnership(aLogin);
	}
	if(aOfflineLogin[0])
		m_Accounts.SetOfflineIncomeSince(aOfflineLogin, time_timestamp());

	if(m_pGameContext && m_pGameContext->Server() && !m_pGameContext->Server()->ClientSlotEmpty(ClientId))
		m_pGameContext->Server()->SetAccountRconAuth(ClientId, AUTHED_NO, nullptr);
	m_Accounts.OnDisconnect(ClientId);
}

void CStealTeeManager::OnPlayerDisconnect(int ClientId)
{
	if(!m_PreparingMapShutdown)
		RewardInterruptedStealOnDisconnect(ClientId);
	OnPlayerLogout(ClientId);
	m_Roulette.OnPlayerDisconnect(ClientId);
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS)
	{
		m_aClientJailRecord[ClientId] = -1;
		m_aClientJailApplied[ClientId] = false;
		m_avTutorialMessages[ClientId].clear();
		m_aTutorialGuideVisible[ClientId] = false;
		m_aTutorialWaitingForBase[ClientId] = false;
		m_aTutorialTargetBase[ClientId] = -1;
		ReleaseTutorialLineIds(ClientId);
	}
}

bool CStealTeeManager::GiveMoney(int ClientId, int Amount)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return false;
	return m_Accounts.AddBalance(pAcc->m_aLogin, Amount);
}

int CStealTeeManager::MaxUpgradeLevel() const
{
	return STEALTEE_UPGRADE_MAX_LEVEL;
}

int CStealTeeManager::MaxHammerUpgradeLevel() const
{
	return STEALTEE_HAMMER_MAX_LEVEL;
}

int CStealTeeManager::BaseTimerUpgradeLevel(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? StealTeeClampUpgradeLevel(pAcc->m_BaseTimerUpgradeLevel) : 0;
}

int CStealTeeManager::HammerStrengthUpgradeLevel(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? StealTeeClampHammerLevel(pAcc->m_HammerStrengthUpgradeLevel) : 0;
}

int CStealTeeManager::HammerCritChanceUpgradeLevel(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? StealTeeClampHammerLevel(pAcc->m_HammerCritChanceUpgradeLevel) : 0;
}

int CStealTeeManager::HammerCritPowerUpgradeLevel(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? StealTeeClampHammerLevel(pAcc->m_HammerCritPowerUpgradeLevel) : 0;
}

int CStealTeeManager::BaseTimerUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > STEALTEE_UPGRADE_MAX_LEVEL)
		return -1;
	return s_aBaseTimerUpgradeCosts[Level - 1];
}

int CStealTeeManager::HammerStrengthUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > STEALTEE_HAMMER_MAX_LEVEL)
		return -1;
	return std::max(1, (s_aHammerStrengthUpgradeCosts[(Level - 1) / 3] + 2) / 3);
}

int CStealTeeManager::HammerCritChanceUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > STEALTEE_HAMMER_MAX_LEVEL)
		return -1;
	return std::max(1, (s_aHammerCritChanceUpgradeCosts[(Level - 1) / 3] + 2) / 3);
}

int CStealTeeManager::HammerCritPowerUpgradeCostForLevel(int Level) const
{
	if(Level <= 0 || Level > STEALTEE_HAMMER_MAX_LEVEL)
		return -1;
	return std::max(1, (s_aHammerCritPowerUpgradeCosts[(Level - 1) / 3] + 2) / 3);
}

int CStealTeeManager::BaseDoorCloseSecondsForLevel(int Level) const
{
	return STEALTEE_BASE_DOOR_SECONDS + StealTeeClampUpgradeLevel(Level) * STEALTEE_BASE_TIMER_SECONDS_PER_LEVEL;
}

int CStealTeeManager::HammerStrengthPercentForLevel(int Level) const
{
	return (StealTeeClampHammerLevel(Level) * 40 + STEALTEE_HAMMER_MAX_LEVEL / 2) / STEALTEE_HAMMER_MAX_LEVEL;
}

int CStealTeeManager::HammerCritChancePercentForLevel(int Level) const
{
	return (StealTeeClampHammerLevel(Level) * 20 + STEALTEE_HAMMER_MAX_LEVEL / 2) / STEALTEE_HAMMER_MAX_LEVEL;
}

int CStealTeeManager::HammerCritPowerPercentForLevel(int Level) const
{
	return (StealTeeClampHammerLevel(Level) * 100 + STEALTEE_HAMMER_MAX_LEVEL / 2) / STEALTEE_HAMMER_MAX_LEVEL;
}

bool CStealTeeManager::HasBaseShotgun(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && StealTeeIsActiveUntil(pAcc->m_BaseShotgunUntil);
}

bool CStealTeeManager::HasBaseGrenade(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && StealTeeIsActiveUntil(pAcc->m_BaseGrenadeUntil);
}

bool CStealTeeManager::HasBaseLaser(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && StealTeeIsActiveUntil(pAcc->m_BaseLaserUntil);
}

bool CStealTeeManager::HasBaseInvisible(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && StealTeeIsActiveUntil(pAcc->m_BaseInvisibleUntil);
}

bool CStealTeeManager::IsBaseInvisible(int ClientId) const
{
	if(!HasBaseInvisible(ClientId) || !m_pGameContext)
		return false;
	const CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pChr || !pAcc)
		return false;
	const int BaseId = m_Bases.BaseIdAt(pChr->m_Pos);
	return BaseId >= 0 && m_Bases.CanUseBase(BaseId, pAcc->m_aLogin);
}

bool CStealTeeManager::HasStealTeeTransfer(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && StealTeeIsActiveUntil(pAcc->m_StealTeeTransferUntil);
}

bool CStealTeeManager::BaseShotgunEnabled(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && HasBaseShotgun(ClientId) && pAcc->m_BaseShotgunEnabled;
}

bool CStealTeeManager::BaseGrenadeEnabled(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && HasBaseGrenade(ClientId) && pAcc->m_BaseGrenadeEnabled;
}

bool CStealTeeManager::BaseLaserEnabled(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc && HasBaseLaser(ClientId) && pAcc->m_BaseLaserEnabled;
}

int CStealTeeManager::BaseShotgunUses(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseShotgunUses : 0;
}

int CStealTeeManager::BaseGrenadeUses(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseGrenadeUses : 0;
}

int CStealTeeManager::BaseLaserUses(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseLaserUses : 0;
}

int CStealTeeManager::BaseShotgunCost() const
{
	return STEALTEE_BASE_SHOTGUN_COST;
}

int CStealTeeManager::BaseGrenadeCost() const
{
	return STEALTEE_BASE_GRENADE_COST;
}

int CStealTeeManager::BaseLaserCost() const
{
	return STEALTEE_BASE_LASER_COST;
}

int CStealTeeManager::BaseInvisibleCost() const
{
	return STEALTEE_BASE_INVISIBLE_COST;
}

int CStealTeeManager::StealTeeTransferCost() const
{
	return STEALTEE_STEALTEE_TRANSFER_COST;
}

int CStealTeeManager::CustomWeaponCost(const char *pWeapon) const
{
	if(str_comp_nocase(pWeapon, "vacuum") == 0)
		return STEALTEE_WEAPON_VACUUM_COST;
	if(str_comp_nocase(pWeapon, "swapper") == 0)
		return STEALTEE_WEAPON_SWAPPER_COST;
	if(str_comp_nocase(pWeapon, "heli") == 0)
		return STEALTEE_WEAPON_HELI_COST;
	if(str_comp_nocase(pWeapon, "gorgone") == 0)
		return STEALTEE_WEAPON_GORGONE_COST;
	if(str_comp_nocase(pWeapon, "burbulator") == 0)
		return STEALTEE_WEAPON_BURBULATOR_COST;
	return -1;
}

int64_t CStealTeeManager::CustomWeaponUntil(int ClientId, const char *pWeapon) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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
	if(str_comp_nocase(pWeapon, "burbulator") == 0)
		return pAcc->m_WeaponBurbulatorUntil;
	return 0;
}

bool CStealTeeManager::HasCustomWeapon(int ClientId, const char *pWeapon) const
{
	return StealTeeIsActiveUntil(CustomWeaponUntil(ClientId, pWeapon));
}

bool CStealTeeManager::CustomWeaponEnabled(int ClientId, const char *pWeapon) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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
	if(str_comp_nocase(pWeapon, "burbulator") == 0)
		return pAcc->m_WeaponBurbulatorEnabled;
	return false;
}

int64_t CStealTeeManager::HammerStrengthUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_HammerStrengthUntil : 0;
}

int64_t CStealTeeManager::HammerCritChanceUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_HammerCritChanceUntil : 0;
}

int64_t CStealTeeManager::HammerCritPowerUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_HammerCritPowerUntil : 0;
}

int64_t CStealTeeManager::BaseShotgunUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseShotgunUntil : 0;
}

int64_t CStealTeeManager::BaseGrenadeUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseGrenadeUntil : 0;
}

int64_t CStealTeeManager::BaseLaserUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_BaseLaserUntil : 0;
}

int64_t CStealTeeManager::StealTeeTransferUntil(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? pAcc->m_StealTeeTransferUntil : 0;
}

int CStealTeeManager::HammerMode(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? std::clamp(pAcc->m_HammerMode, 0, 2) : 0;
}

int CStealTeeManager::HammerStrengthPurchaseCost() const
{
	return STEALTEE_HAMMER_STRENGTH_PURCHASE_COST;
}

int CStealTeeManager::HammerCritPurchaseCost() const
{
	return STEALTEE_HAMMER_CRIT_PURCHASE_COST;
}

int CStealTeeManager::BaseDoorCloseSecondsForLogin(const char *pOwnerLogin) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByLogin(pOwnerLogin);
	const int RebirthBonus = pAcc ? std::clamp(pAcc->m_Rebirths, 0, STEALTEE_MAX_REBIRTHS) * 15 : 0;
	return BaseDoorCloseSecondsForLevel(pAcc ? pAcc->m_BaseTimerUpgradeLevel : 0) + RebirthBonus + (pAcc && pAcc->IsVipActive() ? STEALTEE_VIP_DOOR_BONUS_SECONDS : 0);
}

int CStealTeeManager::RebirthCount(int ClientId) const
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	return pAcc ? std::clamp(pAcc->m_Rebirths, 0, STEALTEE_MAX_REBIRTHS) : 0;
}

int CStealTeeManager::MaxRebirths() const
{
	return STEALTEE_MAX_REBIRTHS;
}

int CStealTeeManager::RebirthCost(int ClientId) const
{
	const int Count = RebirthCount(ClientId);
	if(Count >= STEALTEE_MAX_REBIRTHS)
		return -1;
	return STEALTEE_REBIRTH_BASE_COST * (1 << Count);
}

float CStealTeeManager::RebirthIncomeMultiplier(int ClientId) const
{
	return 1.0f + RebirthCount(ClientId) * 0.1f;
}

float CStealTeeManager::HammerStrengthMultiplier(int ClientId) const
{
	if(HammerMode(ClientId) != 2 || !StealTeeIsActiveUntil(HammerStrengthUntil(ClientId)))
		return 1.0f;
	return 1.0f + HammerStrengthPercentForLevel(HammerStrengthUpgradeLevel(ClientId)) / 100.0f;
}

float CStealTeeManager::HammerHitMultiplier(int ClientId, bool *pCritical) const
{
	if(pCritical)
		*pCritical = false;

	float Multiplier = HammerStrengthMultiplier(ClientId);
	const bool CritActive = HammerMode(ClientId) == 1 && StealTeeIsActiveUntil(HammerCritChanceUntil(ClientId));
	const int CritChance = CritActive ? HammerCritChancePercentForLevel(HammerCritChanceUpgradeLevel(ClientId)) : 0;
	const int CritPower = CritActive ? HammerCritPowerPercentForLevel(HammerCritPowerUpgradeLevel(ClientId)) : 0;
	if(CritChance > 0 && CritPower > 0 && rand() % 100 < CritChance)
	{
		if(pCritical)
			*pCritical = true;
		Multiplier *= 1.0f + CritPower / 100.0f;
	}
	return Multiplier;
}

bool CStealTeeManager::BuyBaseTimerUpgrade(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int NextLevel = StealTeeClampUpgradeLevel(pAcc->m_BaseTimerUpgradeLevel) + 1;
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

bool CStealTeeManager::BuyRebirth(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	const int RebirthBaseId = pAcc->m_BaseId;
	const int Cost = RebirthCost(ClientId);
	if(Cost < 0)
	{
		ErrorOut = "Достигнут максимум перерождений";
		return false;
	}

	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	const SStealTeeMountState *pOwnMount = m_Mount.Get(ClientId);
	if(pOwnMount && pOwnMount->m_Active && pOwnMount->m_IsStolen)
		ReturnCarriedStealTee(ClientId);

	if(!m_Accounts.PerformRebirth(aLogin, Cost, STEALTEE_MAX_REBIRTHS, ErrorOut))
		return false;
	if(!m_Roulette.DiscardAccountWagers(aLogin, ClientId))
		log_error("braintee", "failed to persist roulette cleanup for reborn account '%s'", aLogin);

	for(int CarrierId = 0; CarrierId < SERVER_MAX_CLIENTS; CarrierId++)
	{
		const SStealTeeMountState *pMount = m_Mount.Get(CarrierId);
		if(!pMount || !pMount->m_Active || str_comp(pMount->m_aStealTeeOwnerLogin, aLogin) != 0)
			continue;
		CStealTeeEntity *pEntity = FindByVirtualClientId(pMount->m_VirtualClientId);
		m_Mount.Dismount(*this, CarrierId, pEntity == nullptr);
		if(pEntity)
			pEntity->ScheduleDestroy();
	}

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;
		const bool OwnedByAccount = pEntity->OwnerLogin()[0] && str_comp(pEntity->OwnerLogin(), aLogin) == 0;
		const bool LastOwnedByAccount = pEntity->LastOwnerLogin()[0] && str_comp(pEntity->LastOwnerLogin(), aLogin) == 0;
		const bool OnAccountBase = RebirthBaseId >= 0 && m_Bases.BaseIdAt(pEntity->m_Pos) == RebirthBaseId;
		if(OwnedByAccount || LastOwnedByAccount || OnAccountBase)
			pEntity->ScheduleDestroy();
	}
	return true;
}

bool CStealTeeManager::BuyHammerStrengthUpgrade(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int CurrentLevel = StealTeeClampHammerLevel(pAcc->m_HammerStrengthUpgradeLevel);
	const bool FirstPurchase = CurrentLevel == 0;
	if(!FirstPurchase && !StealTeeIsActiveUntil(pAcc->m_HammerStrengthUntil))
	{
		ErrorOut = "Сначала продлите пассивный хаммер в инвентаре";
		return false;
	}
	if(CurrentLevel >= MaxHammerUpgradeLevel())
	{
		ErrorOut = "Пассивная сила хаммера уже максимального уровня";
		return false;
	}
	const int NextLevel = CurrentLevel + 1;
	const int Cost = FirstPurchase ? HammerStrengthPurchaseCost() : HammerStrengthUpgradeCostForLevel(NextLevel);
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
	if(FirstPurchase)
	{
		m_Accounts.SetHammerStrengthUntil(pAcc->m_aLogin, time_timestamp() + STEALTEE_HAMMER_RENT_SECONDS);
		m_Accounts.SetHammerMode(pAcc->m_aLogin, 2);
	}
	return true;
}

bool CStealTeeManager::BuyHammerCrit(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(pAcc->m_HammerCritChanceUpgradeLevel > 0 || pAcc->m_HammerCritPowerUpgradeLevel > 0)
	{
		ErrorOut = "Хаммер-крит уже куплен; продление находится в инвентаре";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, HammerCritPurchaseCost()))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	const int64_t Until = time_timestamp() + STEALTEE_HAMMER_RENT_SECONDS;
	if(!m_Accounts.SetHammerCritChanceUpgradeLevel(pAcc->m_aLogin, 1) ||
		!m_Accounts.SetHammerCritPowerUpgradeLevel(pAcc->m_aLogin, 1))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, HammerCritPurchaseCost());
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetHammerCritChanceUntil(pAcc->m_aLogin, Until);
	m_Accounts.SetHammerCritPowerUntil(pAcc->m_aLogin, Until);
	m_Accounts.SetHammerMode(pAcc->m_aLogin, 1);
	return true;
}

bool CStealTeeManager::BuyHammerCritChanceUpgrade(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int CurrentLevel = StealTeeClampHammerLevel(pAcc->m_HammerCritChanceUpgradeLevel);
	if(CurrentLevel <= 0)
	{
		ErrorOut = "Сначала купите хаммер-крит";
		return false;
	}
	if(!StealTeeIsActiveUntil(pAcc->m_HammerCritChanceUntil))
	{
		ErrorOut = "Сначала продлите хаммер-крит в инвентаре";
		return false;
	}
	const int NextLevel = CurrentLevel + 1;
	const int Cost = HammerCritChanceUpgradeCostForLevel(NextLevel);
	if(Cost < 0)
	{
		ErrorOut = "Шанс крита хаммера уже максимального уровня";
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
	return true;
}

bool CStealTeeManager::BuyHammerCritPowerUpgrade(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}

	const int CurrentLevel = StealTeeClampHammerLevel(pAcc->m_HammerCritPowerUpgradeLevel);
	if(CurrentLevel <= 0)
	{
		ErrorOut = "Сначала купите хаммер-крит";
		return false;
	}
	if(!StealTeeIsActiveUntil(pAcc->m_HammerCritChanceUntil))
	{
		ErrorOut = "Сначала продлите хаммер-крит в инвентаре";
		return false;
	}
	const int NextLevel = CurrentLevel + 1;
	const int Cost = HammerCritPowerUpgradeCostForLevel(NextLevel);
	if(Cost < 0)
	{
		ErrorOut = "Сила крита хаммера уже максимального уровня";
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
	return true;
}

bool CStealTeeManager::RenewHammerStrength(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || pAcc->m_HammerStrengthUpgradeLevel <= 0)
	{
		ErrorOut = "Пассивная сила хаммера ещё не куплена";
		return false;
	}
	if(StealTeeIsActiveUntil(pAcc->m_HammerStrengthUntil))
	{
		ErrorOut = "Пассивная сила хаммера ещё активна";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, HammerStrengthPurchaseCost()))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	m_Accounts.SetHammerStrengthUntil(pAcc->m_aLogin, time_timestamp() + STEALTEE_HAMMER_RENT_SECONDS);
	m_Accounts.SetHammerMode(pAcc->m_aLogin, 2);
	return true;
}

bool CStealTeeManager::RenewHammerCrit(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || (pAcc->m_HammerCritChanceUpgradeLevel <= 0 && pAcc->m_HammerCritPowerUpgradeLevel <= 0))
	{
		ErrorOut = "Хаммер-крит ещё не куплен";
		return false;
	}
	if(StealTeeIsActiveUntil(pAcc->m_HammerCritChanceUntil))
	{
		ErrorOut = "Хаммер-крит ещё активен";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, HammerCritPurchaseCost()))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	const int64_t Until = time_timestamp() + STEALTEE_HAMMER_RENT_SECONDS;
	m_Accounts.SetHammerCritChanceUntil(pAcc->m_aLogin, Until);
	m_Accounts.SetHammerCritPowerUntil(pAcc->m_aLogin, Until);
	m_Accounts.SetHammerMode(pAcc->m_aLogin, 1);
	return true;
}

bool CStealTeeManager::ToggleHammerMode(int ClientId, int Mode, std::string &ErrorOut)
{
	SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(Mode == 1 && (pAcc->m_HammerCritChanceUpgradeLevel <= 0 || !StealTeeIsActiveUntil(pAcc->m_HammerCritChanceUntil)))
	{
		ErrorOut = "Хаммер-крит не активен";
		return false;
	}
	if(Mode == 2 && (pAcc->m_HammerStrengthUpgradeLevel <= 0 || !StealTeeIsActiveUntil(pAcc->m_HammerStrengthUntil)))
	{
		ErrorOut = "Пассивная сила хаммера не активна";
		return false;
	}
	if(Mode != 1 && Mode != 2)
		return false;
	return m_Accounts.SetHammerMode(pAcc->m_aLogin, pAcc->m_HammerMode == Mode ? 0 : Mode);
}

bool CStealTeeManager::ToggleVanish(int ClientId, std::string &ErrorOut)
{
	SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || (pAcc->m_RconRole == EStealTeeAccountRole::NONE && m_pGameContext->Server()->GetAuthedState(ClientId) < AUTHED_MOD))
	{
		ErrorOut = "Vanish доступен только moderator и headadmin";
		return false;
	}

	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pChr)
	{
		ErrorOut = "Сначала заспавнитесь";
		return false;
	}

	if(!pAcc->m_Vanish)
	{
		ReturnCarriedStealTee(ClientId);
		ReleaseClaimByOwner(ClientId);
		m_aVanishReturnPos[ClientId] = pChr->m_Pos;
		m_aVanishReturnValid[ClientId] = true;
		m_aVanishPreviousSuper[ClientId] = pChr->Core()->m_Super;
		m_aVanishPreviousSolo[ClientId] = pChr->Core()->m_Solo;
		m_aVanishPreviousInvincible[ClientId] = pChr->Core()->m_Invincible;
		m_aVanishPreviousCollisionDisabled[ClientId] = pChr->Core()->m_CollisionDisabled;
		m_aVanishPreviousHookHitDisabled[ClientId] = pChr->Core()->m_HookHitDisabled;
		if(!m_Accounts.SetVanish(pAcc->m_aLogin, true))
		{
			m_aVanishReturnValid[ClientId] = false;
			ErrorOut = "Не удалось включить vanish";
			return false;
		}
		pChr->ReleaseHook();
		pChr->SetInvincible(true);
		pChr->SetSolo(true);
		pChr->SetCollisionDisabled(true);
		pChr->SetHookHitDisabled(true);
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "'%s' has left the game", m_pGameContext->Server()->ClientName(ClientId));
		m_pGameContext->SendChat(-1, TEAM_ALL, aBuf, -1, CGameContext::FLAG_SIX);
		return true;
	}

	if(!m_Accounts.SetVanish(pAcc->m_aLogin, false))
	{
		ErrorOut = "Не удалось выключить vanish";
		return false;
	}
	pChr->ReleaseHook();
	pChr->SetInvincible(false);
	pChr->SetSuper(false);
	pChr->SetSolo(m_aVanishPreviousSolo[ClientId]);
	pChr->SetCollisionDisabled(m_aVanishPreviousCollisionDisabled[ClientId]);
	pChr->SetHookHitDisabled(m_aVanishPreviousHookHitDisabled[ClientId]);
	if(m_aVanishPreviousInvincible[ClientId])
		pChr->SetInvincible(true);
	else if(m_aVanishPreviousSuper[ClientId])
		pChr->SetSuper(true);
	if(m_aVanishReturnValid[ClientId])
	{
		pChr->SetPosition(m_aVanishReturnPos[ClientId]);
		pChr->ResetVelocity();
	}
	m_aVanishReturnValid[ClientId] = false;
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "'%s' entered and joined the game", m_pGameContext->Server()->ClientName(ClientId));
	m_pGameContext->SendChat(-1, TEAM_ALL, aBuf, -1, CGameContext::FLAG_SIX);
	return true;
}

bool CStealTeeManager::BuyBaseShotgun(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, STEALTEE_BASE_SHOTGUN_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseShotgunUntil(pAcc->m_aLogin, StealTeeExtendUntil(pAcc->m_BaseShotgunUntil, STEALTEE_BASE_WEAPON_RENT_SECONDS)))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, STEALTEE_BASE_SHOTGUN_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetBaseShotgunEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CStealTeeManager::BuyBaseGrenade(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, STEALTEE_BASE_GRENADE_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseGrenadeUntil(pAcc->m_aLogin, StealTeeExtendUntil(pAcc->m_BaseGrenadeUntil, STEALTEE_BASE_WEAPON_RENT_SECONDS)))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, STEALTEE_BASE_GRENADE_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetBaseGrenadeEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CStealTeeManager::BuyBaseLaser(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, STEALTEE_BASE_LASER_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseLaserUntil(pAcc->m_aLogin, StealTeeExtendUntil(pAcc->m_BaseLaserUntil, STEALTEE_BASE_WEAPON_RENT_SECONDS)))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, STEALTEE_BASE_LASER_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	m_Accounts.SetBaseLaserEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CStealTeeManager::BuyBaseInvisible(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, STEALTEE_BASE_INVISIBLE_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetBaseInvisibleUntil(pAcc->m_aLogin, StealTeeExtendUntil(pAcc->m_BaseInvisibleUntil, STEALTEE_BASE_INVISIBLE_RENT_SECONDS)))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, STEALTEE_BASE_INVISIBLE_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	return true;
}

bool CStealTeeManager::BuyStealTeeTransfer(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!m_Accounts.SpendBalance(pAcc->m_aLogin, STEALTEE_STEALTEE_TRANSFER_COST))
	{
		ErrorOut = "Недостаточно монет";
		return false;
	}
	if(!m_Accounts.SetStealTeeTransferUntil(pAcc->m_aLogin, StealTeeExtendUntil(pAcc->m_StealTeeTransferUntil, STEALTEE_STEALTEE_TRANSFER_RENT_SECONDS)))
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, STEALTEE_STEALTEE_TRANSFER_COST);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	return true;
}

bool CStealTeeManager::BuyCustomWeapon(int ClientId, const char *pWeapon, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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

	const int64_t NewUntil = StealTeeExtendUntil(CustomWeaponUntil(ClientId, pWeapon), STEALTEE_CUSTOM_WEAPON_SECONDS);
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
	else if(str_comp_nocase(pWeapon, "burbulator") == 0)
	{
		Saved = m_Accounts.SetWeaponBurbulatorUntil(pAcc->m_aLogin, NewUntil);
		m_Accounts.SetWeaponBurbulatorEnabled(pAcc->m_aLogin, true);
	}

	if(!Saved)
	{
		m_Accounts.AddBalance(pAcc->m_aLogin, Cost);
		ErrorOut = "Не удалось сохранить покупку";
		return false;
	}
	return true;
}

bool CStealTeeManager::BuyModeratorWithRubles(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(pAcc->m_RconRole != EStealTeeAccountRole::NONE)
	{
		ErrorOut = "You already have moderator/admin access";
		return false;
	}
	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, STEALTEE_DONATE_MODERATOR_RUBLES))
	{
		ErrorOut = "Not enough DDubles";
		return false;
	}
	if(!m_Accounts.SetRconRole(pAcc->m_aLogin, EStealTeeAccountRole::MODERATOR))
	{
		m_Accounts.AddRubles(pAcc->m_aLogin, STEALTEE_DONATE_MODERATOR_RUBLES);
		ErrorOut = "Failed to grant moderator";
		return false;
	}
	OnPlayerLoggedIn(ClientId, pAcc->m_aLogin);
	return true;
}

bool CStealTeeManager::BuyDoorTokenWithRubles(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, STEALTEE_DONATE_DOOR_TOKEN_RUBLES))
	{
		ErrorOut = "Not enough DDubles";
		return false;
	}
	if(!m_Accounts.AddDoorTokens(pAcc->m_aLogin, 1))
	{
		m_Accounts.AddRubles(pAcc->m_aLogin, STEALTEE_DONATE_DOOR_TOKEN_RUBLES);
		ErrorOut = "Failed to grant Door Key";
		return false;
	}
	return true;
}

bool CStealTeeManager::BuyVipWithRubles(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(pAcc->IsVipActive())
	{
		ErrorOut = "VIP already active";
		return false;
	}
	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, STEALTEE_DONATE_VIP_RUBLES))
	{
		ErrorOut = "Not enough DDubles";
		return false;
	}
	if(!m_Accounts.SetVipUntil(pAcc->m_aLogin, time_timestamp() + STEALTEE_VIP_SECONDS))
	{
		m_Accounts.AddRubles(pAcc->m_aLogin, STEALTEE_DONATE_VIP_RUBLES);
		ErrorOut = "Failed to grant VIP";
		return false;
	}
	m_Accounts.SetOfflineIncomeSince(pAcc->m_aLogin, time_timestamp());
	m_Accounts.SetVipPrefixEnabled(pAcc->m_aLogin, true);
	return true;
}

bool CStealTeeManager::BuyUnjailWithRubles(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}
	if(JailUntil(ClientId) <= time_timestamp())
	{
		ErrorOut = "You are not jailed";
		return false;
	}
	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	if(!m_Accounts.SpendRubles(aLogin, STEALTEE_DONATE_UNJAIL_RUBLES))
	{
		ErrorOut = "Not enough DDubles";
		return false;
	}
	if(!UnjailPlayer(ClientId, ErrorOut))
	{
		m_Accounts.AddRubles(aLogin, STEALTEE_DONATE_UNJAIL_RUBLES);
		return false;
	}
	return true;
}

int CStealTeeManager::ServerLuckRublesCost(int Multiplier) const
{
	switch(Multiplier)
	{
	case 2: return 25;
	case 3: return 50;
	case 4: return 75;
	case 5: return 100;
	case 6: return 125;
	default: return 0;
	}
}

bool CStealTeeManager::ActivateServerLuck(int Multiplier, int Minutes)
{
	if(Multiplier < 1 || Minutes <= 0)
		return false;

	m_LuckMultiplier = Multiplier;
	m_LuckUntil = time_timestamp() + (int64_t)Minutes * 60;
	m_Spawner.SetLuckMultiplier(m_LuckMultiplier);
	return true;
}

bool CStealTeeManager::ActivateGlobalServerLuck(int Multiplier, int Minutes)
{
	if(!m_pGameContext || Multiplier < 1 || Minutes <= 0)
		return false;

	const int64_t Until = time_timestamp() + (int64_t)Minutes * 60;
	IOHANDLE File = m_pGameContext->Storage()->OpenFile(STEALTEE_GLOBAL_LUCK_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
		return false;

	char aState[96];
	str_format(aState, sizeof(aState), "%d %lld\n", Multiplier, (long long)Until);
	io_write(File, aState, str_length(aState));
	io_close(File);

	m_LuckMultiplier = Multiplier;
	m_LuckUntil = Until;
	m_LastGlobalLuckUntil = Until;
	m_Spawner.SetLuckMultiplier(Multiplier);
	return true;
}

int CStealTeeManager::ServerLuckMultiplier() const
{
	return StealTeeIsActiveUntil(m_LuckUntil) ? m_LuckMultiplier : 1;
}

int64_t CStealTeeManager::ServerLuckUntil() const
{
	return StealTeeIsActiveUntil(m_LuckUntil) ? m_LuckUntil : 0;
}

bool CStealTeeManager::BuyServerLuckWithRubles(int ClientId, int Multiplier, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Login first";
		return false;
	}

	const int CurrentMultiplier = ServerLuckMultiplier();
	if(CurrentMultiplier >= 6)
	{
		ErrorOut = "Maximum server luck already active";
		return false;
	}

	const int ExpectedMultiplier = CurrentMultiplier > 1 ? CurrentMultiplier + 1 : 2;
	if(Multiplier != ExpectedMultiplier)
	{
		ErrorOut = "Buy the next luck tier first";
		return false;
	}

	const int TargetCost = ServerLuckRublesCost(Multiplier);
	const int CurrentCost = CurrentMultiplier > 1 ? ServerLuckRublesCost(CurrentMultiplier) : 0;
	const int Cost = TargetCost - CurrentCost;
	if(Cost <= 0)
	{
		ErrorOut = "Unknown luck tier";
		return false;
	}

	if(!m_Accounts.SpendRubles(pAcc->m_aLogin, Cost))
	{
		ErrorOut = "Not enough DDubles";
		return false;
	}

	if(CurrentMultiplier == 1)
		ActivateServerLuck(Multiplier, STEALTEE_SERVER_LUCK_SECONDS / 60);
	else
	{
		m_LuckMultiplier = Multiplier;
		m_Spawner.SetLuckMultiplier(m_LuckMultiplier);
	}
	return true;
}

int CStealTeeManager::GuaranteedEliteSpawnSecondsLeft() const
{
	if(!m_pGameContext)
		return GUARANTEED_ELITE_SPAWN_SECONDS;
	const int TickSpeed = std::max(1, m_pGameContext->Server()->TickSpeed());
	const int ElapsedTicks = m_pGameContext->Server()->Tick() - m_LastGuaranteedEliteSpawnTick;
	const int RemainingTicks = std::max(0, GUARANTEED_ELITE_SPAWN_SECONDS * TickSpeed - ElapsedTicks);
	return (RemainingTicks + TickSpeed - 1) / TickSpeed;
}

bool CStealTeeManager::ToggleBaseShotgunEnabled(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!HasBaseShotgun(ClientId))
	{
		ErrorOut = "Сначала купите дробовик";
		return false;
	}
	return m_Accounts.SetBaseShotgunEnabled(pAcc->m_aLogin, !pAcc->m_BaseShotgunEnabled);
}

bool CStealTeeManager::ToggleBaseGrenadeEnabled(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!HasBaseGrenade(ClientId))
	{
		ErrorOut = "Сначала купите гранатомёт";
		return false;
	}
	return m_Accounts.SetBaseGrenadeEnabled(pAcc->m_aLogin, !pAcc->m_BaseGrenadeEnabled);
}

bool CStealTeeManager::ToggleBaseLaserEnabled(int ClientId, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
	{
		ErrorOut = "Сначала войдите в аккаунт";
		return false;
	}
	if(!HasBaseLaser(ClientId))
	{
		ErrorOut = "Сначала купите лазер";
		return false;
	}
	return m_Accounts.SetBaseLaserEnabled(pAcc->m_aLogin, !pAcc->m_BaseLaserEnabled);
}

bool CStealTeeManager::ToggleCustomWeaponEnabled(int ClientId, const char *pWeapon, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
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
	if(str_comp_nocase(pWeapon, "burbulator") == 0)
		return m_Accounts.SetWeaponBurbulatorEnabled(pAcc->m_aLogin, !pAcc->m_WeaponBurbulatorEnabled);

	ErrorOut = "Неизвестное оружие";
	return false;
}

void CStealTeeManager::UpdateBaseWeaponLoadout(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pChr || !pChr->IsAlive())
		return;

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	const int BaseId = pAcc ? m_Bases.BaseIdAt(pChr->m_Pos) : -1;
	const bool InAccessibleBase = pAcc && BaseId >= 0 && m_Bases.CanUseBase(BaseId, pAcc->m_aLogin);
	const bool WantBaseInvincible = InAccessibleBase && StealTeeIsActiveUntil(pAcc->m_BaseInvisibleUntil);
	if(WantBaseInvincible)
	{
		if(!m_aBaseInvincibleApplied[ClientId])
		{
			m_aBaseInvinciblePreviousInvincible[ClientId] = pChr->Core()->m_Invincible;
			m_aBaseInvinciblePreviousSuper[ClientId] = pChr->Core()->m_Super;
			m_aBaseInvinciblePreviousEndlessJump[ClientId] = pChr->Core()->m_EndlessJump;
			m_aBaseInvincibleApplied[ClientId] = true;
		}
		if(!pChr->Core()->m_Invincible)
		{
			pChr->SetInvincible(true);
			pChr->SetEndlessJump(m_aBaseInvinciblePreviousEndlessJump[ClientId]);
		}
	}
	else
		RemoveBaseInvincibleEffect(ClientId);
	if(!pAcc)
		return;

	const bool WantShotgun = StealTeeIsActiveUntil(pAcc->m_BaseShotgunUntil) && pAcc->m_BaseShotgunEnabled;
	const bool WantGrenade = StealTeeIsActiveUntil(pAcc->m_BaseGrenadeUntil) && pAcc->m_BaseGrenadeEnabled;
	const bool WantLaser = StealTeeIsActiveUntil(pAcc->m_BaseLaserUntil) && pAcc->m_BaseLaserEnabled;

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
			}
		}
	}
	for(const auto &WeaponInfo : aWeapons)
	{
		if(!WeaponInfo.m_Wanted && pChr->HasBaseAutoWeapon(WeaponInfo.m_Weapon))
		{
			pChr->GiveWeapon(WeaponInfo.m_Weapon, true);
			pChr->SetBaseAutoWeapon(WeaponInfo.m_Weapon, false);
		}
	}

	const bool CanUseVacuum = StealTeeIsActiveUntil(pAcc->m_WeaponVacuumUntil) && pAcc->m_WeaponVacuumEnabled;
	const bool CanUseSwapper = StealTeeIsActiveUntil(pAcc->m_WeaponSwapperUntil) && pAcc->m_WeaponSwapperEnabled;
	const bool CanUseHeli = StealTeeIsActiveUntil(pAcc->m_WeaponHeliUntil) && pAcc->m_WeaponHeliEnabled;
	const bool CanUseGorgone = StealTeeIsActiveUntil(pAcc->m_WeaponGorgoneUntil) && pAcc->m_WeaponGorgoneEnabled;
	const bool CanUseTelekinesis = StealTeeIsActiveUntil(pAcc->m_WeaponTelekinesisUntil) && pAcc->m_WeaponTelekinesisEnabled;
	const bool CanUseBurbulator = StealTeeIsActiveUntil(pAcc->m_WeaponBurbulatorUntil) && pAcc->m_WeaponBurbulatorEnabled;
	const bool AdminAllCustomWeapons = ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS && m_aAdminAllCustomWeapons[ClientId];
	const unsigned char AdminWeaponMask = ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS ? m_aAdminCustomWeaponMask[ClientId] : 0;
	const bool HasAdminTelekinesis = pAcc->m_RconRole == EStealTeeAccountRole::HEADADMIN ||
		m_pGameContext->Server()->GetAuthedState(ClientId) == AUTHED_ADMIN;
	const bool WantVacuum = (InAccessibleBase && CanUseVacuum) || AdminAllCustomWeapons || (AdminWeaponMask & (1 << 0));
	const bool WantSwapper = (InAccessibleBase && CanUseSwapper) || AdminAllCustomWeapons || (AdminWeaponMask & (1 << 1));
	const bool WantHeli = (InAccessibleBase && CanUseHeli) || AdminAllCustomWeapons || (AdminWeaponMask & (1 << 2));
	const bool WantGorgone = (InAccessibleBase && CanUseGorgone) || AdminAllCustomWeapons || (AdminWeaponMask & (1 << 3));
	const bool WantTelekinesis = (InAccessibleBase && CanUseTelekinesis) || AdminAllCustomWeapons || (AdminWeaponMask & (1 << 4));
	const bool WantBurbulator = (InAccessibleBase && CanUseBurbulator) || AdminAllCustomWeapons || (AdminWeaponMask & (1 << 5));

	if(WantVacuum && !pChr->HasVacuumWeapon())
		pChr->GiveVacuumWeapon(false);
	else if(!CanUseVacuum && !AdminAllCustomWeapons && !(AdminWeaponMask & (1 << 0)) && pChr->HasVacuumWeapon())
		pChr->GiveVacuumWeapon(true);

	if(WantSwapper && !pChr->HasSwapHammerWeapon())
		pChr->GiveSwapHammerWeapon(false);
	else if(!CanUseSwapper && !AdminAllCustomWeapons && !(AdminWeaponMask & (1 << 1)) && pChr->HasSwapHammerWeapon())
		pChr->GiveSwapHammerWeapon(true);

	if(WantGorgone && !pChr->HasGorgoneWeapon())
		pChr->GiveGorgoneWeapon(false);
	else if(!CanUseGorgone && !AdminAllCustomWeapons && !(AdminWeaponMask & (1 << 3)) && pChr->HasGorgoneWeapon())
		pChr->GiveGorgoneWeapon(true);

	if(WantTelekinesis && !pChr->HasTelekinesisWeapon())
		pChr->GiveTelekinesisWeapon(false);
	else if(!CanUseTelekinesis && !HasAdminTelekinesis && !AdminAllCustomWeapons && !(AdminWeaponMask & (1 << 4)) && pChr->HasTelekinesisWeapon())
		pChr->GiveTelekinesisWeapon(true);

	if(WantBurbulator && !pChr->HasBurbulatorWeapon())
		pChr->GiveBurbulatorWeapon(false);
	else if(!CanUseBurbulator && !AdminAllCustomWeapons && !(AdminWeaponMask & (1 << 5)) && pChr->HasBurbulatorWeapon())
		pChr->GiveBurbulatorWeapon(true);

	CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
	if(pPlayer)
	{
		if(WantHeli)
		{
			pPlayer->m_HasHeliCompanion = true;
			pChr->EnsureHeliCompanion();
		}
		else if(!CanUseHeli && !AdminAllCustomWeapons && !(AdminWeaponMask & (1 << 2)) && pPlayer->m_HasHeliCompanion)
		{
			pPlayer->m_HasHeliCompanion = false;
			pChr->RemoveHeliCompanion();
		}
	}
}

void CStealTeeManager::ProcessBaseWeaponLoadouts()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		UpdateBaseWeaponLoadout(ClientId);
}

void CStealTeeManager::SyncTeamToBase(const char *pOwnerLogin)
{
	if(!pOwnerLogin || !pOwnerLogin[0])
		return;

	const SStealTeeAccount *pOwner = m_Accounts.GetByLogin(pOwnerLogin);
	if(!pOwner || pOwner->m_BaseId < 0)
		return;

	SStealTeeBase *pBase = m_Bases.GetBase(pOwner->m_BaseId);
	if(!pBase)
		return;

	pBase->m_Members = pOwner->m_Members;
}

std::vector<SStealTeeSavedSlot> CStealTeeManager::CollectBaseStealTees(int BaseId, const char *pOwnerLogin) const
{
	std::vector<SStealTeeSavedSlot> Slots;
	if(BaseId < 0 || !pOwnerLogin || !pOwnerLogin[0])
		return Slots;

	for(const CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::BASED)
			continue;
		if(pEntity->BaseId() != BaseId || str_comp(pEntity->OwnerLogin(), pOwnerLogin) != 0)
			continue;

		SStealTeeSavedSlot Slot;
		str_copy(Slot.m_aDefinitionId, pEntity->Definition().m_aId);
		Slot.m_SlotIndex = pEntity->SlotIndex();
		Slot.m_Purchased = pEntity->IsPurchased();
		Slot.m_Mutation = pEntity->Mutation();
		Slot.m_StoredBalance = pEntity->StoredBalance();
		Slots.push_back(Slot);
	}
	std::sort(Slots.begin(), Slots.end(), [](const SStealTeeSavedSlot &A, const SStealTeeSavedSlot &B) {
		return A.m_SlotIndex < B.m_SlotIndex;
	});

	return Slots;
}

bool CStealTeeManager::PersistBaseInventory(const char *pOwnerLogin)
{
	if(!pOwnerLogin || !pOwnerLogin[0])
		return false;

	const int RuntimeBaseId = m_Bases.BaseIdForOwner(pOwnerLogin);
	if(RuntimeBaseId < 0 || !m_Bases.IsOwner(RuntimeBaseId, pOwnerLogin))
	{
		StealTeeDbg("PersistBaseInventory: skip '%s' without a locally owned base", pOwnerLogin);
		return false;
	}
	if(m_CompleteBaseInventories.find(pOwnerLogin) == m_CompleteBaseInventories.end())
	{
		StealTeeDbg("PersistBaseInventory: skip incomplete inventory for '%s'", pOwnerLogin);
		return false;
	}

	const auto Slots = CollectBaseStealTees(RuntimeBaseId, pOwnerLogin);
	StealTeeDbg("PersistBaseInventory: '%s' base %d -> %d saved slots", pOwnerLogin, RuntimeBaseId, (int)Slots.size());
	if(!m_Accounts.SetSavedBaseStealTees(pOwnerLogin, Slots))
	{
		log_error("braintee", "failed to persist base inventory for '%s'", pOwnerLogin);
		return false;
	}
	return true;
}

void CStealTeeManager::ClearRuntimeBase(int BaseId, const char *pOwnerLogin)
{
	if(BaseId < 0 || !pOwnerLogin || !pOwnerLogin[0])
		return;
	m_CompleteBaseInventories.erase(pOwnerLogin);

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || pEntity->State() != CStealTeeEntity::EState::BASED)
			continue;
		if(pEntity->BaseId() != BaseId || str_comp(pEntity->OwnerLogin(), pOwnerLogin) != 0)
			continue;
		pEntity->ScheduleDestroy();
	}
}

bool CStealTeeManager::SpawnSavedStealTee(const SStealTeeSavedSlot &Slot, int BaseId, const char *pOwnerLogin)
{
	StealTeeDbg("SpawnSavedStealTee: id='%s' slot=%d base=%d owner='%s'",
		Slot.m_aDefinitionId, Slot.m_SlotIndex, BaseId, pOwnerLogin ? pOwnerLogin : "");
	if(!m_Registry.IsLoaded() || BaseId < 0 || !pOwnerLogin || !pOwnerLogin[0])
		return false;
	if(!Slot.m_aDefinitionId[0] || Slot.m_SlotIndex < 0)
		return false;

	const SStealTeeDefinition *pDef = m_Registry.FindById(Slot.m_aDefinitionId);
	if(!pDef)
	{
		log_warn("braintee", "saved braintee '%s' not found in registry", Slot.m_aDefinitionId);
		return false;
	}

	const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase)
	{
		StealTeeDbg("SpawnSavedStealTee: FAIL base %d not found", BaseId);
		return false;
	}
	if(Slot.m_SlotIndex >= (int)pBase->m_vSlots.size())
	{
		StealTeeDbg("SpawnSavedStealTee: FAIL slot %d out of range (base has %d slots)",
			Slot.m_SlotIndex, (int)pBase->m_vSlots.size());
		return false;
	}
	if(FindBasedAt(BaseId, Slot.m_SlotIndex))
		return false;

	const vec2 Pos = pBase->m_vSlots[Slot.m_SlotIndex];
	const int VirtualClientId = AllocateVirtualClientId();
	if(VirtualClientId < 0)
	{
		// Saved inventory has priority over temporary world spawns. The entity is
		// retried by ProcessPeriodicPersist after the scheduled destroy frees an ID.
		for(CStealTeeEntity *pCandidate : m_vpEntities)
		{
			if(!pCandidate || pCandidate->IsMarkedForDestroy() || pCandidate->IsPurchased() ||
				pCandidate->State() == CStealTeeEntity::EState::BASED || pCandidate->State() == CStealTeeEntity::EState::CARRIED)
				continue;
			pCandidate->ScheduleDestroy();
			break;
		}
		return false;
	}

	const int DefIndex = FindDefinitionIndex(*pDef);
	CStealTeeEntity *pEntity = new CStealTeeEntity(&m_pGameContext->m_World, Pos, *pDef, DefIndex, VirtualClientId, Slot.m_Mutation);
	m_vpEntities.push_back(pEntity);
	pEntity->SetBased(BaseId, Slot.m_SlotIndex, pOwnerLogin, Slot.m_Purchased);
	if(Slot.m_StoredBalance > 0)
		pEntity->AddStoredIncome(Slot.m_StoredBalance);
	return true;
}

bool CStealTeeManager::LoadBaseStealTees(const char *pOwnerLogin, int BaseId)
{
	StealTeeDbg("LoadBaseStealTees: owner='%s' base=%d", pOwnerLogin ? pOwnerLogin : "", BaseId);
	if(!pOwnerLogin || !pOwnerLogin[0] || BaseId < 0)
		return false;
	m_CompleteBaseInventories.erase(pOwnerLogin);
	const std::vector<SStealTeeSavedSlot> *pSlots = m_Accounts.GetSavedBaseStealTees(pOwnerLogin);
	if(!pSlots)
		return false;
	if(pSlots->empty())
	{
		StealTeeDbg("LoadBaseStealTees: no saved slots for '%s'", pOwnerLogin);
		m_CompleteBaseInventories.insert(pOwnerLogin);
		return true;
	}

	StealTeeDbg("LoadBaseStealTees: %d saved slots to spawn", (int)pSlots->size());

	int Loaded = 0;
	for(const SStealTeeSavedSlot &Slot : *pSlots)
	{
		CStealTeeEntity *pExisting = FindBasedAt(BaseId, Slot.m_SlotIndex);
		if(pExisting && str_comp(pExisting->OwnerLogin(), pOwnerLogin) == 0 &&
			str_comp(pExisting->Definition().m_aId, Slot.m_aDefinitionId) == 0 &&
			pExisting->Mutation() == Slot.m_Mutation)
		{
			Loaded++;
			continue;
		}
		if(!pExisting && SpawnSavedStealTee(Slot, BaseId, pOwnerLogin))
			Loaded++;
	}

	if(Loaded != (int)pSlots->size())
	{
		log_error("braintee", "base inventory for '%s' is incomplete on base %d: %d/%d loaded; database snapshot is protected",
			pOwnerLogin, BaseId, Loaded, (int)pSlots->size());
		return false;
	}
	m_CompleteBaseInventories.insert(pOwnerLogin);
	log_info("braintee", "loaded %d braintees for '%s' on base %d", Loaded, pOwnerLogin, BaseId);
	return true;
}

void CStealTeeManager::OnBaseClaimed(const char *pOwnerLogin, int BaseId)
{
	if(!pOwnerLogin || !pOwnerLogin[0] || BaseId < 0)
		return;

	SyncTeamToBase(pOwnerLogin);
	LoadBaseStealTees(pOwnerLogin, BaseId);
	const int ClientId = m_Accounts.FindClientByLogin(pOwnerLogin);
	if(ClientId >= 0)
		AdvanceTutorialAfterBase(ClientId);
}

void CStealTeeManager::ProcessPeriodicPersist()
{
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int PersistIntervalTicks = 30 * TickSpeed;
	if(m_LastPersistTick > 0 && CurrentTick - m_LastPersistTick < PersistIntervalTicks)
		return;
	m_LastPersistTick = CurrentTick;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pAcc || m_Bases.BaseIdForOwner(pAcc->m_aLogin) < 0)
			continue;
		const int BaseId = m_Bases.BaseIdForOwner(pAcc->m_aLogin);
		if(m_CompleteBaseInventories.find(pAcc->m_aLogin) == m_CompleteBaseInventories.end())
			LoadBaseStealTees(pAcc->m_aLogin, BaseId);
		else
			PersistBaseInventory(pAcc->m_aLogin);
	}
}

void CStealTeeManager::ProcessServerLuck()
{
	if(!StealTeeIsActiveUntil(m_LuckUntil))
	{
		m_LuckMultiplier = 1;
		m_LuckUntil = 0;
		m_Spawner.SetLuckMultiplier(1);
		return;
	}

	m_Spawner.SetLuckMultiplier(m_LuckMultiplier);
}

void CStealTeeManager::ProcessGlobalServerLuck()
{
	if(!m_pGameContext)
		return;
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int PollTicks = std::max(1, m_pGameContext->Server()->TickSpeed());
	if(m_LastGlobalLuckPollTick > 0 && CurrentTick - m_LastGlobalLuckPollTick < PollTicks)
		return;
	m_LastGlobalLuckPollTick = CurrentTick;

	IOHANDLE File = m_pGameContext->Storage()->OpenFile(STEALTEE_GLOBAL_LUCK_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return;
	char aState[96];
	const unsigned Read = io_read(File, aState, sizeof(aState) - 1);
	io_close(File);
	aState[Read] = '\0';

	int Multiplier = 0;
	long long UntilValue = 0;
	std::istringstream State(aState);
	if(!(State >> Multiplier >> UntilValue) || Multiplier < 1 || UntilValue < 0)
		return;
	const int64_t Until = UntilValue;
	if(StealTeeIsActiveUntil(Until))
	{
		m_LuckMultiplier = Multiplier;
		m_LuckUntil = Until;
		m_LastGlobalLuckUntil = Until;
		m_Spawner.SetLuckMultiplier(Multiplier);
	}
	else if(m_LastGlobalLuckUntil > 0 && m_LuckUntil == m_LastGlobalLuckUntil)
	{
		m_LuckMultiplier = 1;
		m_LuckUntil = 0;
		m_LastGlobalLuckUntil = 0;
		m_Spawner.SetLuckMultiplier(1);
	}
}

void CStealTeeManager::ProcessVanish()
{
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(!m_Accounts.IsVanished(ClientId))
			continue;
		CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
		if(!pChr)
			continue;
		pChr->SetInvincible(true);
		pChr->SetSolo(true);
		pChr->SetCollisionDisabled(true);
		pChr->SetHookHitDisabled(true);
	}
}

CStealTeeEntity *CStealTeeManager::HoverTarget(int ClientId) const
{
        if(ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
                return nullptr;
        return m_apHoverTarget[ClientId];
}

void CStealTeeManager::ProcessHoverInfo()
{
        if(!m_pGameContext)
                return;

        static bool s_aHoverBroadcastActive[SERVER_MAX_CLIENTS] = {};
        const int CurrentTick = m_pGameContext->Server()->Tick();
        if(CurrentTick % 10 != 0)
                return;

        for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
        {
                m_apHoverTarget[ClientId] = nullptr;
                CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
                if(!pChr)
                {
                        if(s_aHoverBroadcastActive[ClientId])
                                m_pGameContext->SendBroadcast("", ClientId, false);
                        s_aHoverBroadcastActive[ClientId] = false;
                        continue;
                }
                if(m_Accounts.IsVanished(ClientId))
                {
                        if(s_aHoverBroadcastActive[ClientId])
                                m_pGameContext->SendBroadcast("", ClientId, false);
                        s_aHoverBroadcastActive[ClientId] = false;
                        continue;
                }

                const CCharacterCore *pCore = pChr->Core();
                if(!pCore)
                        continue;

                const vec2 Target = vec2(pCore->m_Input.m_TargetX, pCore->m_Input.m_TargetY);
                if(length(Target) < 0.001f)
                {
                        if(s_aHoverBroadcastActive[ClientId])
                        {
                                m_pGameContext->SendBroadcast("", ClientId, false);
                                s_aHoverBroadcastActive[ClientId] = false;
                        }
                        continue;
                }

                const vec2 CursorPos = pChr->m_Pos + Target;
                CStealTeeEntity *pBest = nullptr;
                float BestDistance = 64.0f;
                for(CStealTeeEntity *pEntity : m_vpEntities)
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

                m_apHoverTarget[ClientId] = pBest;

                char aBuf[1024];
                str_format(aBuf, sizeof(aBuf),
                        "StealTee\n"
                        "%s\n"
                        "Редкость: %s\n"
                        "Мутация: %s\n"
                        "Доход: %lld/сек | Цена: %lld\n"
                        "Накоплено: %lld                                                                                                                                                                                                                                                                                                            ",
                        pBest->Definition().m_aName,
                        StealTeeRarityNameRu(pBest->Definition().m_Rarity),
                        StealTeeMutationNameRu(pBest->Mutation()),
                        (long long)pBest->EffectiveIncome(),
                        (long long)pBest->EffectiveCost(),
                        (long long)pBest->StoredBalance());
                m_pGameContext->SendBroadcast(aBuf, ClientId, false);
                s_aHoverBroadcastActive[ClientId] = true;
}

}

void CStealTeeManager::LoadTutorialIps()
{
	m_TutorialSeenIps.clear();
	if(!m_pGameContext || !m_pGameContext->Storage())
		return;
	IOHANDLE File = m_pGameContext->Storage()->OpenFile(STEALTEE_TUTORIAL_IP_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
		return;
	char *pData = io_read_all_str(File);
	io_close(File);
	if(!pData)
		return;
	std::istringstream Input(pData);
	std::string Ip;
	while(Input >> Ip)
		m_TutorialSeenIps.insert(Ip);
	free(pData);
}

bool CStealTeeManager::SaveTutorialIps() const
{
	if(!m_pGameContext || !m_pGameContext->Storage())
		return false;
	IOHANDLE File = m_pGameContext->Storage()->OpenFile(STEALTEE_TUTORIAL_IP_FILE, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
		return false;
	for(const std::string &Ip : m_TutorialSeenIps)
	{
		io_write(File, Ip.c_str(), Ip.size());
		io_write(File, "\n", 1);
	}
	io_close(File);
	return true;
}

void CStealTeeManager::QueueGuideMessage(int ClientId, const char *pMessage)
{
	if(ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS || !pMessage || !pMessage[0])
		return;
	m_avTutorialMessages[ClientId].emplace_back(pMessage);
	m_aTutorialGuideVisible[ClientId] = true;
	if(m_aTutorialNextMessageTick[ClientId] <= m_pGameContext->Server()->Tick())
		m_aTutorialNextMessageTick[ClientId] = m_pGameContext->Server()->Tick() + m_pGameContext->Server()->TickSpeed();
}

void CStealTeeManager::OnPlayerEnter(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;
	char aIp[48];
	StealTeeFormatClientIp(m_pGameContext->Server()->ClientAddr(ClientId), aIp, sizeof(aIp));
	if(!aIp[0] || !m_TutorialSeenIps.insert(aIp).second)
		return;
	SaveTutorialIps();
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "Привет, %s! Зарегистрируйся или войди в свой аккаунт: /register или /login.", m_pGameContext->Server()->ClientName(ClientId));
	QueueGuideMessage(ClientId, aBuf);
	if(g_Config.m_SvStealTeeServerId >= 1 && g_Config.m_SvStealTeeServerId <= 6)
		QueueGuideMessage(ClientId, "Перед игрой обязательно ознакомься с правилами: /rules");
}

void CStealTeeManager::AdvanceTutorialAfterBase(int ClientId)
{
	SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || pAcc->m_TutorialStage != 0)
		return;
	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	m_Accounts.SetTutorialStage(aLogin, 1);
	m_aTutorialTargetBase[ClientId] = -1;
	m_aTutorialWaitingForBase[ClientId] = false;
	ReleaseTutorialLineIds(ClientId);
	char aBuf[384];
	str_format(aBuf, sizeof(aBuf), "%s, скорее беги покупать своего первого StealTee! Чтобы купить его, достаточно ударить его молотком.", m_pGameContext->Server()->ClientName(ClientId));
	QueueGuideMessage(ClientId, aBuf);
}

void CStealTeeManager::AdvanceTutorialAfterPurchase(int ClientId)
{
	SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || pAcc->m_TutorialStage != 1)
		return;
	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	m_Accounts.SetTutorialStage(aLogin, 2);
	char aBuf[512];
	str_format(aBuf, sizeof(aBuf), "%s, скорее неси его на базу! Другие игроки не смогут его забрать, пока не убьют тебя. Поставь StealTee на одну из стоек своей базы.", m_pGameContext->Server()->ClientName(ClientId));
	QueueGuideMessage(ClientId, aBuf);
}

void CStealTeeManager::AdvanceTutorialAfterPlacement(int ClientId)
{
	SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || pAcc->m_TutorialStage != 2)
		return;
	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	m_Accounts.SetTutorialStage(aLogin, 3);
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "%s, молодец, ты прошёл обучение!", m_pGameContext->Server()->ClientName(ClientId));
	QueueGuideMessage(ClientId, aBuf);
}

void CStealTeeManager::ProcessTutorials()
{
	if(!m_pGameContext)
		return;
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(!m_pGameContext->m_apPlayers[ClientId])
			continue;
		SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(pAcc && pAcc->m_TutorialStage == 0 && CurrentTick % TickSpeed == 0)
		{
			CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
			const vec2 Pos = pChr ? pChr->m_Pos : vec2(0, 0);
			const int FreeBaseId = m_Bases.NearestFreeBaseId(Pos);
			m_aTutorialTargetBase[ClientId] = FreeBaseId;
			if(FreeBaseId >= 0 && m_aTutorialWaitingForBase[ClientId])
			{
				m_aTutorialWaitingForBase[ClientId] = false;
				char aBuf[256];
				str_format(aBuf, sizeof(aBuf), "%s, появилась свободная база! Скорее займи её.", m_pGameContext->Server()->ClientName(ClientId));
				QueueGuideMessage(ClientId, aBuf);
			}
			else if(FreeBaseId < 0)
			{
				m_aTutorialWaitingForBase[ClientId] = true;
				if(CurrentTick % (TickSpeed * 30) == 0)
				{
					char aBuf[256];
					StealTeeNoFreeBaseMessage(aBuf, sizeof(aBuf), m_pGameContext->Server()->ClientName(ClientId));
					QueueGuideMessage(ClientId, aBuf);
				}
			}
		}

		if(!m_avTutorialMessages[ClientId].empty() && CurrentTick >= m_aTutorialNextMessageTick[ClientId])
		{
			CNetMsg_Sv_Chat Msg;
			Msg.m_Team = 0;
			Msg.m_ClientId = TUTORIAL_GUIDE_CLIENT_ID;
			Msg.m_pMessage = m_avTutorialMessages[ClientId].front().c_str();
			m_pGameContext->Server()->SendPackMsg(&Msg, MSGFLAG_VITAL | MSGFLAG_NORECORD, ClientId);
			m_avTutorialMessages[ClientId].erase(m_avTutorialMessages[ClientId].begin());
			m_aTutorialNextMessageTick[ClientId] = CurrentTick + TickSpeed;
		}
		if(m_avTutorialMessages[ClientId].empty() && (!pAcc || pAcc->m_TutorialStage >= 3))
			m_aTutorialGuideVisible[ClientId] = false;
	}
}

bool CStealTeeManager::AdminCustomWeaponCooldownDisabled(int ClientId) const
{
	return ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS && m_aAdminCustomWeaponCooldownDisabled[ClientId];
}

bool CStealTeeManager::ToggleAdminCustomWeaponCooldown(int ClientId, std::string &ErrorOut)
{
	if(ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
	{
		ErrorOut = "Invalid client";
		return false;
	}
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	const bool IsHeadAdmin = m_pGameContext && m_pGameContext->Server()->GetAuthedState(ClientId) == AUTHED_ADMIN;
	if(!IsHeadAdmin && (!pAcc || pAcc->m_RconRole != EStealTeeAccountRole::HEADADMIN))
	{
		ErrorOut = "Headadmin only";
		return false;
	}
	m_aAdminCustomWeaponCooldownDisabled[ClientId] = !m_aAdminCustomWeaponCooldownDisabled[ClientId];
	if(m_aAdminCustomWeaponCooldownDisabled[ClientId])
		if(CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId))
			pChr->ResetCustomWeaponCooldowns();
	return true;
}

bool CStealTeeManager::GiveAllCustomWeapons(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;
	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pChr || !pChr->IsAlive())
		return false;
	m_aAdminAllCustomWeapons[ClientId] = true;
	m_aAdminCustomWeaponMask[ClientId] = 0x3f;
	pChr->GiveVacuumWeapon(false);
	pChr->GiveSwapHammerWeapon(false);
	pChr->GiveGorgoneWeapon(false);
	pChr->GiveTelekinesisWeapon(false);
	pChr->GiveBurbulatorWeapon(false);
	return true;
}

bool CStealTeeManager::ToggleAdminCustomWeapon(int ClientId, const char *pWeapon, bool &Enabled)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
		return false;
	const unsigned char Bit = AdminCustomWeaponBit(pWeapon);
	if(!Bit)
		return false;
	m_aAdminAllCustomWeapons[ClientId] = false;
	Enabled = (m_aAdminCustomWeaponMask[ClientId] & Bit) == 0;
	if(Enabled)
		m_aAdminCustomWeaponMask[ClientId] |= Bit;
	else
		m_aAdminCustomWeaponMask[ClientId] &= ~Bit;
	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pChr || !pChr->IsAlive())
		return false;
	if(str_comp_nocase(pWeapon, "vacuum") == 0) pChr->GiveVacuumWeapon(!Enabled);
	else if(str_comp_nocase(pWeapon, "swapper") == 0) pChr->GiveSwapHammerWeapon(!Enabled);
	else if(str_comp_nocase(pWeapon, "heli") == 0)
	{
		CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
		if(pPlayer) { pPlayer->m_HasHeliCompanion = Enabled; if(Enabled) pChr->EnsureHeliCompanion(); else pChr->RemoveHeliCompanion(); }
	}
	else if(str_comp_nocase(pWeapon, "gorgone") == 0) pChr->GiveGorgoneWeapon(!Enabled);
	else if(str_comp_nocase(pWeapon, "telekinesis") == 0) pChr->GiveTelekinesisWeapon(!Enabled);
	else if(str_comp_nocase(pWeapon, "burbulator") == 0) pChr->GiveBurbulatorWeapon(!Enabled);
	return true;
}

void CStealTeeManager::RemoveBaseInvincibleEffect(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= MAX_CLIENTS || !m_aBaseInvincibleApplied[ClientId] || m_Accounts.IsVanished(ClientId))
		return;
	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pChr || !pChr->IsAlive())
	{
		m_aBaseInvincibleApplied[ClientId] = false;
		return;
	}

	const bool PreviousInvincible = m_aBaseInvinciblePreviousInvincible[ClientId];
	const bool PreviousSuper = m_aBaseInvinciblePreviousSuper[ClientId];
	const bool PreviousEndlessJump = m_aBaseInvinciblePreviousEndlessJump[ClientId];
	m_aBaseInvincibleApplied[ClientId] = false;
	pChr->SetInvincible(false);
	if(PreviousInvincible)
		pChr->SetInvincible(true);
	else
	{
		if(PreviousSuper)
			pChr->SetSuper(true);
		pChr->SetEndlessJump(PreviousEndlessJump);
	}
}

void CStealTeeManager::RefreshBaseEffects(int ClientId)
{
	UpdateBaseWeaponLoadout(ClientId);
}

void CStealTeeManager::ProcessBaseAfk()
{
	if(!m_pGameContext || !StealTeeGameServerFeaturesEnabled())
		return;
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	if(TickSpeed <= 0 || m_pGameContext->Server()->Tick() % (TickSpeed * 5) != 0)
		return;

	const int64_t AfkTicks = 15LL * 60 * time_freq();
	const int64_t Now = time_get();
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
		const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
		if(!pPlayer || !pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId < 0 || pPlayer->m_LastPlaytime <= 0 || Now - pPlayer->m_LastPlaytime < AfkTicks)
			continue;

		char aLogin[sizeof(pAcc->m_aLogin)];
		str_copy(aLogin, pAcc->m_aLogin);
		const int BaseId = pAcc->m_BaseId;
		PersistBaseInventory(aLogin);
		ClearRuntimeBase(BaseId, aLogin);
		m_Bases.ReleaseBase(BaseId);
		m_Accounts.ClearBaseOwnership(aLogin);
		m_Accounts.SetOfflineIncomeSince(aLogin, time_timestamp());
		m_pGameContext->SendChatTarget(ClientId, "База освобождена из-за 15 минут бездействия.");
	}
}

void CStealTeeManager::ReleaseTutorialLineIds(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
		return;
	for(std::optional<int> &SnapId : m_aaTutorialLineSnapIds[ClientId])
	{
		if(SnapId.has_value())
			m_pGameContext->Server()->SnapFreeId(SnapId.value());
		SnapId.reset();
	}
}

void CStealTeeManager::SnapTutorial(int ClientId)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;
	if(m_aTutorialGuideVisible[ClientId] && m_pGameContext->Server()->ClientSlotEmpty(TUTORIAL_GUIDE_CLIENT_ID))
	{
		CNetObj_ClientInfo ClientInfo = {};
		StealTeeSnapStrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), "Гид");
		StealTeeSnapStrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), "Обучение");
		StealTeeSnapStrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), "default");
		ClientInfo.m_Country = 0;
		ClientInfo.m_UseCustomColor = 0;
		m_pGameContext->Server()->SnapNewItem(TUTORIAL_GUIDE_CLIENT_ID, ClientInfo);
	}

	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || pAcc->m_TutorialStage != 0 || m_aTutorialTargetBase[ClientId] < 0)
		return;
	const SStealTeeBase *pBase = m_Bases.GetBase(m_aTutorialTargetBase[ClientId]);
	CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
	if(!pBase || pBase->m_aOwnerLogin[0] || !pChr)
		return;

	const vec2 From = pChr->m_Pos;
	const vec2 To = pBase->m_HasDoor ? m_Bases.DoorCenter(pBase->m_BaseId) : pBase->m_AnchorPos;
	const float Distance = distance(From, To);
	const int NumPoints = std::clamp((int)std::ceil(Distance / 32.0f), 2, TUTORIAL_LINE_MAX_POINTS);
	for(int i = 0; i < NumPoints; i++)
	{
		std::optional<int> &SnapId = m_aaTutorialLineSnapIds[ClientId][i];
		if(!SnapId.has_value())
			SnapId = m_pGameContext->Server()->SnapNewId();
		if(!SnapId.has_value())
			continue;
		const vec2 Pos = mix(From, To, (i + 1.0f) / NumPoints);
		StealTeeSnapTutorialPoint(m_pGameContext, ClientId, SnapId.value(), Pos);
	}
}

void CStealTeeManager::LoadJails(bool Log)
{
	m_vJails.clear();
	if(!m_pGameContext || !m_pGameContext->Storage())
		return;
	char aPath[IO_MAX_PATH_LENGTH];
	m_pGameContext->Storage()->GetCompletePath(IStorage::TYPE_SAVE, STEALTEE_PUNISHMENTS_DATABASE, aPath, sizeof(aPath));
	sqlite3 *pDatabase = nullptr;
	if(sqlite3_open_v2(aPath, &pDatabase, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK)
	{
		sqlite3_busy_timeout(pDatabase, 500);
		sqlite3_exec(pDatabase, "CREATE TABLE IF NOT EXISTS shared_jails(id INTEGER PRIMARY KEY,expires INTEGER NOT NULL,nickname TEXT NOT NULL DEFAULT '',login TEXT NOT NULL DEFAULT '',ip TEXT NOT NULL DEFAULT '',timeout_hash TEXT NOT NULL DEFAULT '',reason TEXT NOT NULL DEFAULT ''); CREATE INDEX IF NOT EXISTS idx_shared_jails_expires ON shared_jails(expires); CREATE TABLE IF NOT EXISTS punishment_meta(key TEXT PRIMARY KEY,value TEXT NOT NULL);", nullptr, nullptr, nullptr);
		bool Migrated = false;
		sqlite3_stmt *pMeta = nullptr;
		if(sqlite3_prepare_v2(pDatabase, "SELECT 1 FROM punishment_meta WHERE key='jails_migrated'", -1, &pMeta, nullptr) == SQLITE_OK)
			Migrated = sqlite3_step(pMeta) == SQLITE_ROW;
		if(pMeta)
			sqlite3_finalize(pMeta);
		sqlite3_stmt *pStmt = nullptr;
		if(sqlite3_prepare_v2(pDatabase, "SELECT expires,nickname,login,ip,timeout_hash,reason FROM shared_jails WHERE expires>?1 ORDER BY id", -1, &pStmt, nullptr) == SQLITE_OK)
		{
			sqlite3_bind_int64(pStmt, 1, time_timestamp());
			while(sqlite3_step(pStmt) == SQLITE_ROW)
			{
				SJailRecord Record;
				Record.m_Until = sqlite3_column_int64(pStmt, 0);
				const auto Text = [&](int Column) { const unsigned char *pText = sqlite3_column_text(pStmt, Column); return pText ? (const char *)pText : ""; };
				str_copy(Record.m_aNickname, Text(1));
				str_copy(Record.m_aLogin, Text(2));
				str_copy(Record.m_aIp, Text(3));
				str_copy(Record.m_aTimeoutHash, Text(4));
				str_copy(Record.m_aReason, Text(5));
				m_vJails.push_back(Record);
			}
		}
		if(pStmt)
			sqlite3_finalize(pStmt);
		sqlite3_stmt *pCleanup = nullptr;
		if(sqlite3_prepare_v2(pDatabase, "DELETE FROM shared_jails WHERE expires<=?1", -1, &pCleanup, nullptr) == SQLITE_OK)
		{
			sqlite3_bind_int64(pCleanup, 1, time_timestamp());
			sqlite3_step(pCleanup);
		}
		if(pCleanup)
			sqlite3_finalize(pCleanup);
		sqlite3_close(pDatabase);
		if(Migrated)
		{
			std::fill(std::begin(m_aClientJailRecord), std::end(m_aClientJailRecord), -1);
			return;
		}
	}
	else if(pDatabase)
		sqlite3_close(pDatabase);

	IOHANDLE File = m_pGameContext->Storage()->OpenFile(STEALTEE_JAIL_FILE, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(!File)
	{
		SaveJails();
		return;
	}
	char *pData = io_read_all_str(File);
	io_close(File);
	if(!pData)
		return;

	std::istringstream Input(pData);
	std::string Line;
	const int64_t Now = time_timestamp();
	while(std::getline(Input, Line))
	{
		std::istringstream Row(Line);
		SJailRecord Record;
		std::string VersionOrUntil;
		std::string Login;
		std::string Ip;
		std::string TimeoutHash;
		std::string NameHash;
		if(!(Row >> VersionOrUntil))
			continue;
		if(VersionOrUntil == "v3")
		{
			std::string EncodedLogin;
			if(!(Row >> Record.m_Until >> EncodedLogin >> Ip >> TimeoutHash >> NameHash))
				continue;
			if(EncodedLogin != "-")
			{
				char aDecodedLogin[64];
				const int DecodedLength = str_base64_decode(aDecodedLogin, sizeof(aDecodedLogin) - 1, EncodedLogin.c_str());
				if(DecodedLength <= 0 || DecodedLength >= (int)sizeof(aDecodedLogin))
					continue;
				bool ContainsNull = false;
				for(int i = 0; i < DecodedLength; i++)
					ContainsNull |= aDecodedLogin[i] == '\0';
				if(ContainsNull)
					continue;
				aDecodedLogin[DecodedLength] = '\0';
				if(!str_utf8_check(aDecodedLogin))
					continue;
				Login = aDecodedLogin;
			}
		}
		else if(VersionOrUntil == "v2")
		{
			if(!(Row >> Record.m_Until >> Login >> Ip >> TimeoutHash >> NameHash))
				continue;
		}
		else
		{
			std::istringstream UntilParser(VersionOrUntil);
			if(!(UntilParser >> Record.m_Until) || !(Row >> Login >> Ip >> TimeoutHash))
				continue;
		}
		if(Record.m_Until <= Now)
			continue;
		std::string Reason;
		std::getline(Row >> std::ws, Reason);
		if(Login != "-")
			str_copy(Record.m_aLogin, Login.c_str());
		if(Ip != "-")
			str_copy(Record.m_aIp, Ip.c_str());
		if(TimeoutHash != "-")
			str_copy(Record.m_aTimeoutHash, TimeoutHash.c_str());
		// Legacy files stored only a nickname hash, which cannot be restored.
		if(!Reason.empty())
			str_copy(Record.m_aReason, Reason.c_str());
		if(Record.m_aLogin[0] || Record.m_aIp[0] || Record.m_aTimeoutHash[0])
			m_vJails.push_back(Record);
	}
	free(pData);
	std::fill(std::begin(m_aClientJailRecord), std::end(m_aClientJailRecord), -1);
	if(Log)
		log_info("braintee", "loaded %d active jail records", (int)m_vJails.size());
	if(!m_vJails.empty())
		SaveJails();
}

bool CStealTeeManager::SaveJails() const
{
	if(!m_pGameContext || !m_pGameContext->Storage())
		return false;
	char aPath[IO_MAX_PATH_LENGTH];
	m_pGameContext->Storage()->GetCompletePath(IStorage::TYPE_SAVE, STEALTEE_PUNISHMENTS_DATABASE, aPath, sizeof(aPath));
	sqlite3 *pDatabase = nullptr;
	if(sqlite3_open_v2(aPath, &pDatabase, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
		return false;
	sqlite3_busy_timeout(pDatabase, 1000);
	bool Success = sqlite3_exec(pDatabase, "BEGIN IMMEDIATE; CREATE TABLE IF NOT EXISTS shared_jails(id INTEGER PRIMARY KEY,expires INTEGER NOT NULL,nickname TEXT NOT NULL DEFAULT '',login TEXT NOT NULL DEFAULT '',ip TEXT NOT NULL DEFAULT '',timeout_hash TEXT NOT NULL DEFAULT '',reason TEXT NOT NULL DEFAULT ''); CREATE TABLE IF NOT EXISTS punishment_meta(key TEXT PRIMARY KEY,value TEXT NOT NULL); DELETE FROM shared_jails;", nullptr, nullptr, nullptr) == SQLITE_OK;
	for(const SJailRecord &Record : m_vJails)
	{
		if(!Success || Record.m_Until <= time_timestamp())
			continue;
		sqlite3_stmt *pStmt = nullptr;
		Success = sqlite3_prepare_v2(pDatabase, "INSERT INTO shared_jails(expires,nickname,login,ip,timeout_hash,reason) VALUES(?1,?2,?3,?4,?5,?6)", -1, &pStmt, nullptr) == SQLITE_OK;
		if(Success)
		{
			sqlite3_bind_int64(pStmt, 1, Record.m_Until);
			sqlite3_bind_text(pStmt, 2, Record.m_aNickname, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 3, Record.m_aLogin, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 4, Record.m_aIp, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 5, Record.m_aTimeoutHash, -1, SQLITE_TRANSIENT);
			sqlite3_bind_text(pStmt, 6, Record.m_aReason, -1, SQLITE_TRANSIENT);
			Success = sqlite3_step(pStmt) == SQLITE_DONE;
		}
		if(pStmt)
			sqlite3_finalize(pStmt);
	}
	Success = Success && sqlite3_exec(pDatabase, "INSERT OR REPLACE INTO punishment_meta(key,value) VALUES('jails_migrated','1'); COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK;
	if(!Success)
		sqlite3_exec(pDatabase, "ROLLBACK", nullptr, nullptr, nullptr);
	sqlite3_close(pDatabase);
	return Success;
}

int CStealTeeManager::ResolveJailForClient(int ClientId, bool UpdateIdentity)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS ||
		!m_pGameContext->m_apPlayers[ClientId] || m_pGameContext->Server()->ClientSlotEmpty(ClientId))
		return -1;

	char aLogin[64] = "";
	char aIp[48] = "";
	char aTimeoutHash[SHA256_MAXSTRSIZE] = "";
	char aNickname[MAX_NAME_LENGTH] = "";
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(pAcc)
		str_copy(aLogin, pAcc->m_aLogin);
	StealTeeFormatClientIp(m_pGameContext->Server()->ClientAddr(ClientId), aIp, sizeof(aIp));
	StealTeeTimeoutHash(m_pGameContext->m_apPlayers[ClientId]->m_aTimeoutCode, aTimeoutHash, sizeof(aTimeoutHash));
	str_copy(aNickname, m_pGameContext->Server()->ClientName(ClientId));
	auto MatchPriority = [&](const SJailRecord &Record) {
		if(aIp[0] && Record.m_aIp[0] && str_comp(aIp, Record.m_aIp) == 0)
			return 3;
		if(aTimeoutHash[0] && Record.m_aTimeoutHash[0] && str_comp(aTimeoutHash, Record.m_aTimeoutHash) == 0)
			return 2;
		if(aLogin[0] && Record.m_aLogin[0] && str_comp_nocase(aLogin, Record.m_aLogin) == 0)
			return 1;
		return 0;
	};

	int RecordIndex = -1;
	int BestPriority = 0;
	for(int i = 0; i < (int)m_vJails.size(); i++)
	{
		const int Priority = m_vJails[i].m_Until > time_timestamp() ? MatchPriority(m_vJails[i]) : 0;
		if(Priority > BestPriority)
		{
			BestPriority = Priority;
			RecordIndex = i;
			if(Priority == 3)
				break;
		}
	}
	m_aClientJailRecord[ClientId] = RecordIndex;
	if(RecordIndex < 0)
		return -1;

	if(UpdateIdentity)
	{
		SJailRecord &Record = m_vJails[RecordIndex];
		bool Changed = false;
		if(aLogin[0] && str_comp_nocase(Record.m_aLogin, aLogin) != 0)
		{
			str_copy(Record.m_aLogin, aLogin);
			Changed = true;
		}
		if(aIp[0] && str_comp(Record.m_aIp, aIp) != 0)
		{
			str_copy(Record.m_aIp, aIp);
			Changed = true;
		}
		if(aTimeoutHash[0] && str_comp(Record.m_aTimeoutHash, aTimeoutHash) != 0)
		{
			str_copy(Record.m_aTimeoutHash, aTimeoutHash);
			Changed = true;
		}
		if(aNickname[0] && str_comp(Record.m_aNickname, aNickname) != 0)
		{
			str_copy(Record.m_aNickname, aNickname);
			Changed = true;
		}
		if(Changed)
			SaveJails();
	}
	return RecordIndex;
}

void CStealTeeManager::ReleaseBaseForJail(int ClientId)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc || !pAcc->m_OwnsBase || pAcc->m_BaseId < 0)
		return;
	char aLogin[sizeof(pAcc->m_aLogin)];
	str_copy(aLogin, pAcc->m_aLogin);
	const int BaseId = pAcc->m_BaseId;
	PersistBaseInventory(aLogin);
	ClearRuntimeBase(BaseId, aLogin);
	m_Bases.ReleaseBase(BaseId);
	m_Accounts.ClearBaseOwnership(aLogin);
}

bool CStealTeeManager::JailPlayer(int ClientId, int Hours, const char *pReason, std::string &ErrorOut)
{
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
	{
		ErrorOut = "Player not found";
		return false;
	}
	if(m_vJailSpawns.empty())
	{
		ErrorOut = "Map has no jail tile 200";
		return false;
	}
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	char aTimeoutHash[SHA256_MAXSTRSIZE] = "";
	char aNickname[MAX_NAME_LENGTH] = "";
	StealTeeTimeoutHash(m_pGameContext->m_apPlayers[ClientId]->m_aTimeoutCode, aTimeoutHash, sizeof(aTimeoutHash));
	str_copy(aNickname, m_pGameContext->Server()->ClientName(ClientId));
	Hours = std::clamp(Hours, 1, 24 * 365);
	// Other game server processes use the same punishment database. Merge their
	// latest changes before modifying the shared jail state locally.
	LoadJails(false);
	int RecordIndex = ResolveJailForClient(ClientId, false);
	if(RecordIndex < 0)
	{
		SJailRecord Record;
		m_vJails.push_back(Record);
		RecordIndex = (int)m_vJails.size() - 1;
		m_aClientJailRecord[ClientId] = RecordIndex;
	}
	SJailRecord &Record = m_vJails[RecordIndex];
	if(pAcc)
		str_copy(Record.m_aLogin, pAcc->m_aLogin);
	StealTeeFormatClientIp(m_pGameContext->Server()->ClientAddr(ClientId), Record.m_aIp, sizeof(Record.m_aIp));
	str_copy(Record.m_aTimeoutHash, aTimeoutHash);
	str_copy(Record.m_aNickname, aNickname);
	str_copy(Record.m_aReason, pReason && pReason[0] ? pReason : "Причина не указана");
	Record.m_Until = std::max<int64_t>(Record.m_Until, time_timestamp()) + (int64_t)Hours * 60 * 60;
	SaveJails();

	// ClientId only selects the target. Identity matching decides which other
	// connected sessions belong to the same punishment.
	for(int OtherId = 0; OtherId < SERVER_MAX_CLIENTS; OtherId++)
	{
		if(!m_pGameContext->m_apPlayers[OtherId] || m_pGameContext->Server()->ClientSlotEmpty(OtherId))
			continue;
		if(ResolveJailForClient(OtherId, false) != RecordIndex)
			continue;
		m_aClientJailRecord[OtherId] = RecordIndex;
		m_aClientJailApplied[OtherId] = true;
		ReleaseBaseForJail(OtherId);
		CPlayer *pPlayer = m_pGameContext->m_apPlayers[OtherId];
		pPlayer->KillCharacter(WEAPON_GAME);
		pPlayer->Respawn();
	}
	return true;
}

bool CStealTeeManager::UnjailPlayer(int ClientId, std::string &ErrorOut)
{
	LoadJails(false);
	const int RecordIndex = ResolveJailForClient(ClientId, false);
	if(RecordIndex < 0)
	{
		ErrorOut = "Player is not jailed";
		return false;
	}
	bool aReleasedClients[SERVER_MAX_CLIENTS] = {};
	for(int OtherId = 0; OtherId < SERVER_MAX_CLIENTS; OtherId++)
	{
		if(m_pGameContext->m_apPlayers[OtherId] && ResolveJailForClient(OtherId, false) == RecordIndex)
			aReleasedClients[OtherId] = true;
	}
	m_vJails.erase(m_vJails.begin() + RecordIndex);
	std::fill(std::begin(m_aClientJailRecord), std::end(m_aClientJailRecord), -1);
	SaveJails();
	for(int OtherId = 0; OtherId < SERVER_MAX_CLIENTS; OtherId++)
	{
		if(!aReleasedClients[OtherId])
			continue;
		m_aClientJailApplied[OtherId] = false;
		CPlayer *pPlayer = m_pGameContext->m_apPlayers[OtherId];
		pPlayer->KillCharacter(WEAPON_GAME);
		pPlayer->Respawn();
	}
	return true;
}

int64_t CStealTeeManager::JailUntil(int ClientId)
{
	const int RecordIndex = ResolveJailForClient(ClientId, false);
	return RecordIndex >= 0 ? m_vJails[RecordIndex].m_Until : 0;
}

bool CStealTeeManager::JailSpawnForClient(int ClientId, vec2 &SpawnPos)
{
	if(m_vJailSpawns.empty() || ResolveJailForClient(ClientId, false) < 0)
		return false;
	const int Index = (m_pGameContext->Server()->Tick() + ClientId) % (int)m_vJailSpawns.size();
	SpawnPos = m_vJailSpawns[Index];
	return true;
}

void CStealTeeManager::ProcessJails()
{
	if(!m_pGameContext)
		return;
	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	if(CurrentTick - m_LastJailBroadcastTick < TickSpeed)
		return;
	m_LastJailBroadcastTick = CurrentTick;

	// Jail state is shared by all RUS processes. Reload once per second so a
	// jail or unjail issued on one server takes effect on the others.
	LoadJails(false);

	const int64_t Now = time_timestamp();
	bool Removed = false;
	for(auto It = m_vJails.begin(); It != m_vJails.end();)
	{
		if(It->m_Until <= Now)
		{
			It = m_vJails.erase(It);
			Removed = true;
		}
		else
			++It;
	}
	if(Removed)
	{
		std::fill(std::begin(m_aClientJailRecord), std::end(m_aClientJailRecord), -1);
		SaveJails();
	}
	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		const int RecordIndex = ResolveJailForClient(ClientId, false);
		if(RecordIndex < 0)
		{
			if(m_aClientJailApplied[ClientId] && m_pGameContext->m_apPlayers[ClientId])
			{
				m_pGameContext->SendBroadcast("", ClientId, false);
				m_pGameContext->SendChatTarget(ClientId, "Jail time is over");
				m_aClientJailApplied[ClientId] = false;
				CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
				pPlayer->KillCharacter(WEAPON_GAME);
				pPlayer->Respawn();
			}
			continue;
		}
		if(!m_aClientJailApplied[ClientId])
		{
			m_aClientJailApplied[ClientId] = true;
			ReleaseBaseForJail(ClientId);
			CPlayer *pPlayer = m_pGameContext->m_apPlayers[ClientId];
			pPlayer->KillCharacter(WEAPON_GAME);
			pPlayer->Respawn();
		}
		int64_t Seconds = std::max<int64_t>(0, m_vJails[RecordIndex].m_Until - Now);
		const int Days = (int)(Seconds / 86400);
		Seconds %= 86400;
		const int Hours = (int)(Seconds / 3600);
		Seconds %= 3600;
		const int Minutes = (int)(Seconds / 60);
		const int Secs = (int)(Seconds % 60);
		char aBuf[256];
		const char *pReason = m_vJails[RecordIndex].m_aReason[0] ? m_vJails[RecordIndex].m_aReason : "Причина не указана";
		if(Days > 0)
			str_format(aBuf, sizeof(aBuf), "Осталось %dд %02dч %02dм [%s]", Days, Hours, Minutes, pReason);
		else
			str_format(aBuf, sizeof(aBuf), "Осталось %02dч %02dм %02dс [%s]", Hours, Minutes, Secs, pReason);
		m_pGameContext->SendBroadcast(aBuf, ClientId, false);
	}
}

bool CStealTeeManager::ClearBaseForAccount(const char *pLogin)
{
	SStealTeeAccount *pAcc = m_Accounts.GetByLogin(pLogin);
	if(!pAcc)
		return false;
	const int RuntimeBaseId = m_Bases.BaseIdForOwner(pLogin);
	const int BaseId = RuntimeBaseId >= 0 ? RuntimeBaseId : (pAcc->m_OwnsBase ? pAcc->m_BaseId : -1);
	if(BaseId >= 0)
	{
		PersistBaseInventory(pLogin);
		ClearRuntimeBase(BaseId, pLogin);
		m_Bases.ReleaseBase(BaseId);
	}
	return m_Accounts.ClearBaseOwnership(pLogin, true);
}

void CStealTeeManager::FillPunishmentIdentity(int ClientId, char *pLogin, int LoginSize, char *pTimeoutHash, int TimeoutHashSize) const
{
	if(LoginSize > 0)
		pLogin[0] = '\0';
	if(TimeoutHashSize > 0)
		pTimeoutHash[0] = '\0';
	if(!m_pGameContext || ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS || !m_pGameContext->m_apPlayers[ClientId])
		return;
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(pAcc)
		str_copy(pLogin, pAcc->m_aLogin, LoginSize);
	StealTeeTimeoutHash(m_pGameContext->m_apPlayers[ClientId]->m_aTimeoutCode, pTimeoutHash, TimeoutHashSize);
}

bool CStealTeeManager::GiveStealTeeOnBase(const char *pLogin, const char *pDefinitionId, EStealTeeMutation Mutation, std::string &ErrorOut)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByLogin(pLogin);
	if(!pAcc)
	{
		ErrorOut = "account not found";
		return false;
	}
	if(!m_Registry.FindById(pDefinitionId))
	{
		ErrorOut = "braintee id not found";
		return false;
	}

	const int RuntimeBaseId = m_Bases.BaseIdForOwner(pLogin);
	const int BaseId = RuntimeBaseId >= 0 ? RuntimeBaseId : (pAcc->m_OwnsBase ? pAcc->m_BaseId : -1);
	const SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase || !m_Bases.IsOwner(BaseId, pLogin))
	{
		ErrorOut = "account has no active base on this server";
		return false;
	}

	int FreeSlot = -1;
	for(int Slot = 0; Slot < (int)pBase->m_vSlots.size(); Slot++)
	{
		if(!FindBasedAt(BaseId, Slot))
		{
			FreeSlot = Slot;
			break;
		}
	}
	if(FreeSlot < 0)
	{
		ErrorOut = "base has no free slots";
		return false;
	}

	SStealTeeSavedSlot Slot;
	str_copy(Slot.m_aDefinitionId, pDefinitionId);
	Slot.m_SlotIndex = FreeSlot;
	Slot.m_Purchased = true;
	Slot.m_Mutation = Mutation;
	if(!SpawnSavedStealTee(Slot, BaseId, pLogin))
	{
		ErrorOut = "failed to spawn braintee";
		return false;
	}
	PersistBaseInventory(pLogin);
	return true;
}

bool CStealTeeManager::SetBaseForClient(int ClientId, int BaseId)
{
	const SStealTeeAccount *pAcc = m_Accounts.GetByClient(ClientId);
	if(!pAcc)
		return false;

	SStealTeeBase *pBase = m_Bases.GetBase(BaseId);
	if(!pBase)
		return false;
	// An account may own exactly one base.  This path is also used by
	// commands/admin flows, so enforce the invariant here as well as in the
	// tile claim handler.
	if(pAcc->m_BaseId >= 0 && pAcc->m_BaseId != BaseId)
		return false;
	if(pBase->m_aOwnerLogin[0] && str_comp(pBase->m_aOwnerLogin, pAcc->m_aLogin) != 0)
		return false;

	str_copy(pBase->m_aOwnerLogin, pAcc->m_aLogin);
	pBase->m_Members = pAcc->m_Members;
	if(!m_Accounts.SetBase(pAcc->m_aLogin, BaseId))
	{
		pBase->m_aOwnerLogin[0] = '\0';
		pBase->m_Members.clear();
		return false;
	}
	OnBaseClaimed(pAcc->m_aLogin, BaseId);
	return true;
}

#if 0 // Removed StealTee upgrader implementation.
void CStealTeeManager::ProcessUpgrader()
{
	if(!m_UpgraderCenter.has_value() || !m_pGameContext)
		return;

	const vec2 Center = *m_UpgraderCenter;
	const vec2 LeftPos = Center + vec2(-8.0f * 32.0f, 0.0f);
	const vec2 RightPos = Center + vec2(8.0f * 32.0f, 0.0f);
	const auto InZone = [&](const vec2 Pos) {
		const int Tile = MapTileAt((int)std::floor(Pos.x / 32.0f), (int)std::floor(Pos.y / 32.0f));
		return Tile == TILE_STEALTEE_UPGRADER_CENTER || Tile == TILE_STEALTEE_UPGRADER_ZONE || distance(Pos, Center) <= 3.5f * 32.0f;
	};

	if(m_UpgraderOwnerClientId >= 0)
	{
		CCharacter *pOwner = m_pGameContext->GetPlayerChar(m_UpgraderOwnerClientId);
		if(!pOwner || !InZone(pOwner->m_Pos) || !m_pUpgraderLeft || m_pUpgraderLeft->IsMarkedForDestroy())
		{
			if(m_pUpgraderLeft && !m_pUpgraderLeft->IsMarkedForDestroy())
			{
				m_pUpgraderLeft->m_Pos = m_UpgraderRestorePos;
				m_pUpgraderLeft->Core().m_Pos = m_UpgraderRestorePos;
				m_pUpgraderLeft->SetRawVelocity(vec2(0, 0));
			}
			m_pUpgraderLeft = nullptr;
			m_UpgraderOwnerClientId = -1;
			m_UpgraderBetTick = -1;
		}
		else
		{
			m_pUpgraderLeft->m_Pos = LeftPos;
			m_pUpgraderLeft->Core().m_Pos = LeftPos;
			m_pUpgraderLeft->SetRawVelocity(vec2(0, 0));
		}
	}

	if(m_UpgraderOwnerClientId < 0)
	{
		for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		{
			CCharacter *pPlayer = m_pGameContext->GetPlayerChar(ClientId);
			if(!pPlayer || !InZone(pPlayer->m_Pos))
				continue;

			CStealTeeEntity *pCarried = nullptr;
			const SStealTeeMountState *pMount = m_Mount.Get(ClientId);
			if(pMount && pMount->m_Active)
				pCarried = FindByVirtualClientId(pMount->m_VirtualClientId);
			if(!pCarried)
			{
				for(CStealTeeEntity *pEntity : m_vpEntities)
					if(pEntity && pEntity->State() == CStealTeeEntity::EState::CLAIMED && pEntity->CarrierClientId() == ClientId)
						pCarried = pEntity;
			}
			if(!pCarried)
				continue;

			m_UpgraderOwnerClientId = ClientId;
			m_pUpgraderLeft = pCarried;
			m_UpgraderRestorePos = pCarried->m_Pos;
			pCarried->m_Pos = LeftPos;
			pCarried->Core().m_Pos = LeftPos;
			pCarried->SetRawVelocity(vec2(0, 0));
			m_pGameContext->SendBroadcast("Апгрейдер: напишите /bet для попытки улучшения", ClientId, false);
			break;
		}
	}

	if(m_UpgraderBetTick >= 0 && m_pGameContext->Server()->Tick() - m_UpgraderBetTick >= 2 * m_pGameContext->Server()->TickSpeed())
	{
		if(m_UpgraderBetSuccess && m_pUpgraderLeft && m_pUpgraderRight && !m_pUpgraderLeft->IsMarkedForDestroy())
		{
			m_pUpgraderLeft->UpgradeTo(m_pUpgraderRight->Definition(), m_pUpgraderRight->DefinitionIndex());
			m_pGameContext->SendBroadcast("Апгрейд успешен!", m_UpgraderOwnerClientId, false);
		}
		else if(m_UpgraderOwnerClientId >= 0)
			m_pGameContext->SendBroadcast("Апгрейд не удался", m_UpgraderOwnerClientId, false);
		m_UpgraderBetTick = -1;
	}

	if(!m_pUpgraderLeft || m_pUpgraderLeft->IsMarkedForDestroy())
		return;

	const SStealTeeDefinition *pNext = nullptr;
	int NextIndex = -1;
	for(int i = 0; i < (int)m_Registry.Definitions().size(); i++)
	{
		const SStealTeeDefinition &Def = m_Registry.Definitions()[i];
		if(Def.m_Cost > m_pUpgraderLeft->EffectiveCost() && (!pNext || Def.m_Cost < pNext->m_Cost))
		{
			pNext = &Def;
			NextIndex = i;
		}
	}
	if(!pNext)
		return;

	if(!m_pUpgraderRight || m_pUpgraderRight->IsMarkedForDestroy() || m_pUpgraderRight == m_pUpgraderLeft || m_pUpgraderRight->State() != CStealTeeEntity::EState::FREE)
	{
		m_pUpgraderRight = nullptr;
		for(CStealTeeEntity *pEntity : m_vpEntities)
			if(pEntity && pEntity != m_pUpgraderLeft && !pEntity->IsMarkedForDestroy() && pEntity->State() == CStealTeeEntity::EState::FREE)
			{
				m_pUpgraderRight = pEntity;
				break;
			}
	}
	if(m_pUpgraderRight)
	{
		m_pUpgraderRight->UpgradeTo(*pNext, NextIndex);
		m_pUpgraderRight->m_Pos = RightPos;
		m_pUpgraderRight->Core().m_Pos = RightPos;
		m_pUpgraderRight->SetRawVelocity(vec2(0, 0));
	}
}

bool CStealTeeManager::StartUpgraderBet(int ClientId)
{
	if(m_UpgraderOwnerClientId != ClientId || !m_pUpgraderLeft || !m_pUpgraderRight)
		return false;
	if(m_UpgraderBetTick >= 0)
		return true;
	m_UpgraderBetTick = m_pGameContext->Server()->Tick();
	m_UpgraderBetSuccess = (m_pGameContext->m_World.m_Core.m_pPrng->RandomBits() % 100) < 50;
	m_pGameContext->SendBroadcast("Апгрейдер запущен", ClientId, false);
	return true;
}

void CStealTeeManager::SnapUpgrader(int SnappingClient)
{
	if(!m_UpgraderCenter.has_value() || !m_pGameContext || SnappingClient < 0)
		return;
	const vec2 Center = *m_UpgraderCenter;
	const float Radius = 3.5f * 32.0f;
	const int Segments = UPGRADER_RING_SEGMENTS;
	const int Filled = Segments / 2;
	const float Start = pi / 2.0f;
	const int Tick = m_pGameContext->Server()->Tick();
	const float Rotation = m_UpgraderBetTick >= 0 ? (Tick - m_UpgraderBetTick) * 0.10f : 0.0f;
	const int ClientVersion = m_pGameContext->GetClientVersion(SnappingClient);
	for(int i = 0; i < Segments; i++)
	{
		const float A0 = Start + Rotation + (2.0f * pi * i) / Segments;
		const float A1 = Start + Rotation + (2.0f * pi * (i + 1)) / Segments;
		const vec2 From = Center + vec2(std::cos(A0), std::sin(A0)) * Radius;
		const vec2 To = Center + vec2(std::cos(A1), std::sin(A1)) * Radius;
		std::optional<int> &Id = m_aUpgraderRingSnapIds[i];
		if(!Id.has_value())
			Id = m_pGameContext->Server()->SnapNewId();
		if(!Id.has_value())
			continue;
		m_pGameContext->SnapLaserObject(CSnapContext(ClientVersion, m_pGameContext->Server()->IsSixup(SnappingClient), SnappingClient), Id.value(), From, To, Tick, -1, LASERTYPE_RIFLE, 0, -1);
	}
}

bool CStealTeeManager::TryUpgraderFire(CCharacter *pPlayer)
{
	if(!pPlayer || m_UpgraderOwnerClientId != pPlayer->GetPlayer()->GetCid() || !m_pUpgraderRight)
		return false;
	return StartUpgraderBet(pPlayer->GetPlayer()->GetCid());
}
#endif

void CStealTeeManager::ProcessDupeDetection()
{
	if(!m_pGameContext)
		return;

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = std::max(1, m_pGameContext->Server()->TickSpeed());
	if(m_LastDupeDetectionTick > 0 && CurrentTick < m_LastDupeDetectionTick + 5 * TickSpeed)
		return;
	m_LastDupeDetectionTick = CurrentTick;

	struct SBasedGroup
	{
		int m_Count = 0;
		int m_BaseId = -1;
		int m_SlotIndex = -1;
		std::string m_Login;
		std::string m_Definitions;
	};
	struct SCarrierGroup
	{
		int m_Count = 0;
		std::string m_Login;
		std::string m_Definitions;
	};

	std::unordered_map<std::string, SBasedGroup> BasedGroups;
	std::unordered_map<int, SCarrierGroup> CarrierGroups;
	for(const CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy() || !pEntity->IsPurchased())
			continue;

		if(pEntity->State() == CStealTeeEntity::EState::BASED &&
			pEntity->OwnerLogin()[0] && pEntity->BaseId() >= 0 && pEntity->SlotIndex() >= 0)
		{
			char aKey[192];
			str_format(aKey, sizeof(aKey), "%s|%d|%d", pEntity->OwnerLogin(), pEntity->BaseId(), pEntity->SlotIndex());
			SBasedGroup &Group = BasedGroups[aKey];
			Group.m_Count++;
			Group.m_BaseId = pEntity->BaseId();
			Group.m_SlotIndex = pEntity->SlotIndex();
			Group.m_Login = pEntity->OwnerLogin();
			if(!Group.m_Definitions.empty())
				Group.m_Definitions.append(",");
			Group.m_Definitions.append(pEntity->Definition().m_aId);
		}

		if((pEntity->State() == CStealTeeEntity::EState::CLAIMED || pEntity->State() == CStealTeeEntity::EState::CARRIED) &&
			pEntity->CarrierClientId() >= 0 && pEntity->CarrierClientId() < SERVER_MAX_CLIENTS)
		{
			const int CarrierClientId = pEntity->CarrierClientId();
			SCarrierGroup &Group = CarrierGroups[CarrierClientId];
			Group.m_Count++;
			if(const SStealTeeAccount *pAccount = m_Accounts.GetByClient(CarrierClientId))
				Group.m_Login = pAccount->m_aLogin;
			else if(pEntity->OwnerLogin()[0])
				Group.m_Login = pEntity->OwnerLogin();
			if(!Group.m_Definitions.empty())
				Group.m_Definitions.append(",");
			Group.m_Definitions.append(pEntity->Definition().m_aId);
		}
	}

	const int LogInterval = 5 * 60 * TickSpeed;
	const auto ShouldLog = [&](const std::string &Signature) {
		const auto It = m_DupeLogUntilTick.find(Signature);
		if(It != m_DupeLogUntilTick.end() && CurrentTick < It->second)
			return false;
		m_DupeLogUntilTick[Signature] = CurrentTick + LogInterval;
		return true;
	};

	for(const auto &[Key, Group] : BasedGroups)
	{
		if(Group.m_Count <= 1)
			continue;
		const std::string Signature = "base-slot:" + Key;
		if(!ShouldLog(Signature))
			continue;
		char aDetails[512];
		str_format(aDetails, sizeof(aDetails), "count=%d base=%d slot=%d entities=%s",
			Group.m_Count, Group.m_BaseId, Group.m_SlotIndex, Group.m_Definitions.c_str());
		m_pGameContext->StealTeeDiscordLogger()->LogPossibleDupe(
			m_Accounts.FindClientByLogin(Group.m_Login.c_str()),
			Group.m_Login.c_str(),
			"duplicate purchased entities in one base slot",
			aDetails);
	}

	for(const auto &[ClientId, Group] : CarrierGroups)
	{
		if(Group.m_Count <= 1)
			continue;
		const std::string Signature = "carrier:" + std::to_string(ClientId);
		if(!ShouldLog(Signature))
			continue;
		char aDetails[512];
		str_format(aDetails, sizeof(aDetails), "count=%d carrier_cid=%d entities=%s",
			Group.m_Count, ClientId, Group.m_Definitions.c_str());
		m_pGameContext->StealTeeDiscordLogger()->LogPossibleDupe(
			ClientId,
			Group.m_Login.c_str(),
			"one client carries multiple purchased entities",
			aDetails);
	}

	if(m_DupeLogUntilTick.size() > 512)
	{
		std::erase_if(m_DupeLogUntilTick, [&](const auto &Entry) {
			return CurrentTick >= Entry.second;
		});
	}
}

void CStealTeeManager::Tick()
{
	ProcessLogouts();
	ProcessServerLuck();
	ProcessGlobalServerLuck();
	ProcessVanish();
	ProcessTutorials();
	ProcessBaseAfk();
	m_Bases.Tick();
	ProcessSessionIntegrity();
	ProcessHookDenials();
	ProcessBaseClaims();
	ProcessSpawns();
	ProcessGuaranteedEliteSpawn();
	ProcessIncome();
	ProcessSellTiles();
	ProcessBaseWeaponLoadouts();
	ProcessUnpinPlacement();
	ProcessClaimedRelease();
	ProcessClaimedPlacement();
	m_Roulette.Tick();
	m_Mount.Tick(*this);
	ProcessStolenReturns();
	ProcessHoverInfo();
	ProcessJails();
	ProcessPeriodicPersist();
	ProcessDupeDetection();

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
		ProcessCarryDrop(ClientId);

	const int CurrentTick = m_pGameContext->Server()->Tick();
	const int TickSpeed = m_pGameContext->Server()->TickSpeed();
	const int AbandonBaseTicks = CStealTeeEntity::ABANDON_DESPAWN_BASE_SECONDS * TickSpeed;
	const int AbandonOwnerTicks = CStealTeeEntity::ABANDON_DESPAWN_OWNER_SECONDS * TickSpeed;
	const int ClaimReleasedTicks = CStealTeeEntity::CLAIM_RELEASED_DESPAWN_SECONDS * TickSpeed;
	const int FreeDespawnTicks = FREE_DESPAWN_SECONDS * TickSpeed;

	for(CStealTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->IsMarkedForDestroy())
			continue;

		if(pEntity->State() == CStealTeeEntity::EState::ABANDONED)
		{
			const int DespawnTicks = pEntity->AbandonReason() == CStealTeeEntity::EAbandonReason::CLAIM_RELEASED ? ClaimReleasedTicks :
				pEntity->AbandonReason() == CStealTeeEntity::EAbandonReason::OWNER_REMOVED ? AbandonOwnerTicks :
				AbandonBaseTicks;
			if(pEntity->AbandonStartTick() >= 0 && CurrentTick - pEntity->AbandonStartTick() >= DespawnTicks)
				pEntity->ScheduleDestroy();
		}
		else if(pEntity->State() == CStealTeeEntity::EState::FREE)
		{
			if(pEntity->SpawnTick() >= 0 && CurrentTick - pEntity->SpawnTick() >= FreeDespawnTicks)
				pEntity->ScheduleDestroy();
		}
	}

	// Entities marked for destroy are cleaned up by CGameWorld::RemoveEntities(),
	// which calls Destroy() -> ~CStealTeeEntity() -> OnEntityDestroyed(), removing
	// them from m_vpEntities. Destroying them here as well would double-free.
}

void CStealTeeManager::SnapRoulette(int SnappingClient)
{
	m_Roulette.Snap(SnappingClient);
}
