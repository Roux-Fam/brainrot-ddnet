#include <game/server/stealtee/gameplay/base.h>

#include <game/server/stealtee/accounts/account.h>
#include <game/server/stealtee/core/debug.h>
#include <game/server/stealtee/core/stealtee.h>
#include <game/server/stealtee/gameplay/tiles.h>

#include <engine/shared/config.h>

#include <base/log.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>
#include <game/server/gamecontroller.h>
#include <game/server/entity.h>
#include <game/server/entities/door.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <queue>
#include <unordered_set>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

static int TileKey(int X, int Y, int Width)
{
	return Y * Width + X;
}

static bool TryReadMapDoorEntity(CGameContext *pGameServer, int TileX, int TileY, vec2 &Pos, float &Rotation, int &Length);

namespace
{
static constexpr int DOOR_TIMER_DIGIT_ROWS = 5;
static constexpr int DOOR_TIMER_DIGIT_COLS = 3;
static constexpr int DOOR_TIMER_MAX_POINTS = 45;
static constexpr int BUTTON_PARTICLE_POINTS = 8;
static constexpr int DOOR_TIMER_SNAP_IDS = DOOR_TIMER_MAX_POINTS + BUTTON_PARTICLE_POINTS;
static constexpr float DOOR_TIMER_POINT_STEP = 10.0f;
static constexpr float DOOR_TIMER_X_OFFSET = 64.0f;

static const char *const s_apDoorTimerDigitMasks[10] = {
	"111"
	"101"
	"101"
	"101"
	"111",
	"010"
	"110"
	"010"
	"010"
	"111",
	"111"
	"001"
	"111"
	"100"
	"111",
	"111"
	"001"
	"111"
	"001"
	"111",
	"101"
	"101"
	"111"
	"001"
	"001",
	"111"
	"100"
	"111"
	"001"
	"111",
	"111"
	"100"
	"111"
	"101"
	"111",
	"111"
	"001"
	"001"
	"001"
	"001",
	"111"
	"101"
	"111"
	"101"
	"111",
	"111"
	"101"
	"111"
	"001"
	"111",
};

static int DoorTimerSecondsRemaining(CGameContext *pGameServer, const SStealTeeBase &Base)
{
	if(!pGameServer || !Base.m_DoorClosed || Base.m_DoorCloseUntilTick <= 0)
		return 0;

	const int TicksLeft = Base.m_DoorCloseUntilTick - pGameServer->Server()->Tick();
	if(TicksLeft <= 0)
		return 0;

	const int TickSpeed = pGameServer->Server()->TickSpeed();
	return std::clamp((TicksLeft + TickSpeed - 1) / TickSpeed, 0, 999);
}

static vec2 DoorTimerAnchor(const SStealTeeBase &Base)
{
	const float DoorX = Base.m_DoorColumnX * 32.0f + 16.0f;
	const float DoorY = (Base.m_DoorBlockMinY + Base.m_DoorBlockMaxY) * 0.5f;
	float X = DoorX;

	if(Base.m_HasSell && Base.m_SellPos.x < DoorX)
		X += DOOR_TIMER_X_OFFSET;
	else
		X -= DOOR_TIMER_X_OFFSET;

	return vec2(X, DoorY);
}

class CDoorTimerDisplay : public CEntity
{
	CStealTeeBaseManager *m_pBaseManager = nullptr;
	int m_BaseId = -1;
	std::array<std::optional<int>, DOOR_TIMER_SNAP_IDS> m_aSnapIds{};

	int FillPointPositions(vec2 *pPositions, int MaxPositions)
	{
		if(!m_pBaseManager)
			return 0;

		SStealTeeBase *pBase = m_pBaseManager->GetBase(m_BaseId);
		if(!pBase)
			return 0;

		const int Seconds = DoorTimerSecondsRemaining(GameServer(), *pBase);
		if(Seconds <= 0)
			return 0;

		const vec2 Anchor = DoorTimerAnchor(*pBase);
		const int Hundreds = Seconds / 100;
		const int Tens = (Seconds / 10) % 10;
		const int Ones = Seconds % 10;
		const int NumDigits = Hundreds > 0 ? 3 : Tens > 0 ? 2 : 1;
		const int TotalCols = NumDigits * DOOR_TIMER_DIGIT_COLS + (NumDigits - 1);
		const float StartX = Anchor.x - (TotalCols - 1) * DOOR_TIMER_POINT_STEP * 0.5f;
		const float StartY = Anchor.y - (DOOR_TIMER_DIGIT_ROWS - 1) * DOOR_TIMER_POINT_STEP * 0.5f;

		int Count = 0;
		auto AppendDigit = [&](int Digit, int ColOffset) {
			const char *pMask = s_apDoorTimerDigitMasks[Digit];
			for(int Row = 0; Row < DOOR_TIMER_DIGIT_ROWS; Row++)
			{
				for(int Col = 0; Col < DOOR_TIMER_DIGIT_COLS; Col++)
				{
					if(pMask[Row * DOOR_TIMER_DIGIT_COLS + Col] != '1')
						continue;
					if(Count >= MaxPositions)
						return;
					pPositions[Count++] = vec2(
						StartX + (ColOffset + Col) * DOOR_TIMER_POINT_STEP,
						StartY + Row * DOOR_TIMER_POINT_STEP);
				}
			}
		};

		if(NumDigits == 3)
		{
			AppendDigit(Hundreds, 0);
			AppendDigit(Tens, 4);
			AppendDigit(Ones, 8);
		}
		else if(NumDigits == 2)
		{
			AppendDigit(Tens, 0);
			AppendDigit(Ones, 4);
		}
		else
		{
			AppendDigit(Ones, 0);
		}

		return Count;
	}

	void SnapProjectile(int SnappingClient, int SnapId, const vec2 &Pos)
	{
		const int Version = GameServer()->GetClientVersion(SnappingClient);
		if(Version >= VERSION_DDNET_ENTITY_NETOBJS)
		{
			CNetObj_DDNetProjectile Projectile = {};
			Projectile.m_X = round_to_int(Pos.x * 100.0f);
			Projectile.m_Y = round_to_int(Pos.y * 100.0f);
			Projectile.m_VelX = 0;
			Projectile.m_VelY = 0;
			Projectile.m_Type = WEAPON_HAMMER;
			Projectile.m_StartTick = Server()->Tick();
			Projectile.m_Owner = -1;
			Projectile.m_SwitchNumber = 0;
			Projectile.m_TuneZone = 0;
			Projectile.m_Flags = 0;
			Server()->SnapNewItem(SnapId, Projectile);
		}
		else if(Version >= VERSION_DDNET_ANTIPING_PROJECTILE)
		{
			CNetObj_DDRaceProjectile Projectile = {};
			Projectile.m_X = round_to_int(Pos.x * 100.0f);
			Projectile.m_Y = round_to_int(Pos.y * 100.0f);
			Projectile.m_Angle = 0;
			Projectile.m_Data = LEGACYPROJECTILEFLAG_IS_DDNET;
			Projectile.m_StartTick = Server()->Tick();
			Projectile.m_Type = WEAPON_HAMMER;

			if(Version >= VERSION_DDNET_MSG_LEGACY)
			{
				Server()->SnapNewItem(SnapId, Projectile);
			}
			else
			{
				CNetObj_Projectile VanillaProjectile = {};
				static_assert(sizeof(Projectile) == sizeof(VanillaProjectile));
				mem_copy(&VanillaProjectile, &Projectile, sizeof(VanillaProjectile));
				Server()->SnapNewItem(SnapId, VanillaProjectile);
			}
		}
		else
		{
			CNetObj_Projectile Projectile = {};
			Projectile.m_X = round_to_int(Pos.x);
			Projectile.m_Y = round_to_int(Pos.y);
			Projectile.m_VelX = 0;
			Projectile.m_VelY = 0;
			Projectile.m_StartTick = Server()->Tick();
			Projectile.m_Type = WEAPON_HAMMER;
			Server()->SnapNewItem(SnapId, Projectile);
		}
	}

public:
	CDoorTimerDisplay(CGameWorld *pGameWorld, CStealTeeBaseManager *pBaseManager, int BaseId) :
		CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, false),
		m_pBaseManager(pBaseManager),
		m_BaseId(BaseId)
	{
		for(auto &SnapId : m_aSnapIds)
			SnapId = Server()->SnapNewId();
		GameWorld()->InsertEntity(this);
	}

	~CDoorTimerDisplay() override
	{
		for(const auto &SnapId : m_aSnapIds)
		{
			if(SnapId.has_value())
				Server()->SnapFreeId(SnapId.value());
		}
	}

	void Snap(int SnappingClient) override
	{
		SStealTeeBase *pBase = m_pBaseManager ? m_pBaseManager->GetBase(m_BaseId) : nullptr;
		if(pBase && pBase->m_HasButton && pBase->m_aOwnerLogin[0] && g_Config.m_SvStealTeeServerId >= 1 && g_Config.m_SvStealTeeServerId <= 6)
		{
			const SStealTeeAccount *pAccount = GameServer()->StealTeeManager()->Accounts()->GetByClient(SnappingClient);
			if(pAccount && str_comp(pAccount->m_aLogin, pBase->m_aOwnerLogin) == 0)
			{
				static const vec2 s_aOffsets[BUTTON_PARTICLE_POINTS] = {
					vec2(0.0f, -18.0f), vec2(13.0f, -13.0f), vec2(18.0f, 0.0f), vec2(13.0f, 13.0f),
					vec2(0.0f, 18.0f), vec2(-13.0f, 13.0f), vec2(-18.0f, 0.0f), vec2(-13.0f, -13.0f)};
				const int StartId = DOOR_TIMER_MAX_POINTS;
				const int Rotation = (Server()->Tick() / std::max(1, Server()->TickSpeed() / 2)) % BUTTON_PARTICLE_POINTS;
				for(int i = 0; i < BUTTON_PARTICLE_POINTS; i++)
				{
					const int PointIndex = (i + Rotation) % BUTTON_PARTICLE_POINTS;
					if(!m_aSnapIds[StartId + i].has_value() || NetworkClipped(SnappingClient, pBase->m_ButtonPos + s_aOffsets[PointIndex]))
						continue;
					SnapProjectile(SnappingClient, m_aSnapIds[StartId + i].value(), pBase->m_ButtonPos + s_aOffsets[PointIndex]);
				}
			}
		}

		vec2 aPositions[DOOR_TIMER_MAX_POINTS];
		const int NumPoints = FillPointPositions(aPositions, DOOR_TIMER_MAX_POINTS);
		if(NumPoints <= 0)
			return;
		for(int i = 0; i < NumPoints; i++)
		{
			if(!m_aSnapIds[i].has_value() || NetworkClipped(SnappingClient, aPositions[i]))
				continue;

			SnapProjectile(SnappingClient, m_aSnapIds[i].value(), aPositions[i]);
		}
	}
};
}

static void FinalizeDoorBounds(SStealTeeBase &Base)
{
	if(!Base.m_HasDoor || Base.m_DoorColumnX < 0 || Base.m_DoorTopTileY < 0)
		return;

	int TopY = Base.m_DoorTopTileY;
	int BotY = Base.m_DoorBottomTileY >= 0 ? Base.m_DoorBottomTileY : TopY;
	if(BotY < TopY)
		BotY = TopY;

	int SpanTiles = BotY - TopY + 1;
	if(SpanTiles > StealTeeTiles::MAX_DOOR_TILES)
	{
		log_warn("braintee", "base %d door height %d tiles exceeds max %d, clamping", Base.m_BaseId, SpanTiles, StealTeeTiles::MAX_DOOR_TILES);
		BotY = TopY + StealTeeTiles::MAX_DOOR_TILES - 1;
		SpanTiles = StealTeeTiles::MAX_DOOR_TILES;
	}

	Base.m_DoorBlockMinY = TopY * 32.0f;
	Base.m_DoorBlockMaxY = (BotY + 1) * 32.0f;
	Base.m_DoorTop = vec2(Base.m_DoorColumnX * 32.0f + 16.0f, TopY * 32.0f + 16.0f);
	Base.m_DoorBottom = vec2(Base.m_DoorColumnX * 32.0f + 16.0f, BotY * 32.0f + 16.0f);
}

static CGameContext *s_pStealTeeDoorGame = nullptr;

bool StealTeeDoorSwitchFilter(unsigned char SwitchNumber, int ClientId, bool DefaultActive)
{
	if(!s_pStealTeeDoorGame || !s_pStealTeeDoorGame->StealTeeManager())
		return DefaultActive;
	return s_pStealTeeDoorGame->StealTeeManager()->Bases()->FilterDoorSwitch(SwitchNumber, ClientId, DefaultActive);
}

void CStealTeeBaseManager::Init(CGameContext *pGameServer)
{
	m_pGameServer = pGameServer;
	m_vBases.clear();
	m_TileToBase.clear();
	m_NextDoorSwitchNumber = 1;
	if(pGameServer && pGameServer->Collision())
		m_NextDoorSwitchNumber = pGameServer->Collision()->m_HighestSwitchNumber + 1;

	s_pStealTeeDoorGame = pGameServer;
}

void CStealTeeBaseManager::AssignTile(int TileX, int TileY, int BaseId)
{
	if(!m_pGameServer)
		return;
	const int Width = m_pGameServer->Collision()->GetWidth();
	m_TileToBase[TileKey(TileX, TileY, Width)] = BaseId;
}

void CStealTeeBaseManager::FloodFillBase(int StartX, int StartY, int BaseId, std::vector<vec2> &vTiles)
{
	if(!m_pGameServer)
		return;

	CCollision *pCollision = m_pGameServer->Collision();
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();

	std::queue<std::pair<int, int>> Queue;
	std::unordered_set<int> Visited;

	auto Enqueue = [&](int X, int Y) {
		if(X < 0 || Y < 0 || X >= Width || Y >= Height)
			return;
		const int Key = TileKey(X, Y, Width);
		if(Visited.count(Key))
			return;
		const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(X, Y);
		if(!StealTeeTiles::IsBaseTile(Tile))
			return;
		Visited.insert(Key);
		Queue.emplace(X, Y);
	};

	Enqueue(StartX, StartY);

	while(!Queue.empty())
	{
		const auto [X, Y] = Queue.front();
		Queue.pop();
		vTiles.emplace_back(vec2(X * 32.0f + 16.0f, Y * 32.0f + 16.0f));
		AssignTile(X, Y, BaseId);
		Enqueue(X + 1, Y);
		Enqueue(X - 1, Y);
		Enqueue(X, Y + 1);
		Enqueue(X, Y - 1);
	}
}

void CStealTeeBaseManager::BuildFromMap()
{
	StealTeeDbg("BuildFromMap: begin");
	if(!m_pGameServer)
		return;

	Init(m_pGameServer);
	CCollision *pCollision = m_pGameServer->Collision();
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	std::unordered_set<int> ProcessedBaseTiles;

	for(int Y = 0; Y < Height; Y++)
	{
		for(int X = 0; X < Width; X++)
		{
			const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(X, Y);
			if(!StealTeeTiles::IsBaseTile(Tile))
				continue;

			const int Key = TileKey(X, Y, Width);
			if(ProcessedBaseTiles.count(Key))
				continue;

			SStealTeeBase Base;
			Base.m_BaseId = (int)m_vBases.size();
			FloodFillBase(X, Y, Base.m_BaseId, Base.m_vBaseTiles);
			for(const vec2 &Pos : Base.m_vBaseTiles)
			{
				const int TX = (int)(Pos.x / 32.0f);
				const int TY = (int)(Pos.y / 32.0f);
				ProcessedBaseTiles.insert(TileKey(TX, TY, Width));
			}
			if(!Base.m_vBaseTiles.empty())
				Base.m_AnchorPos = Base.m_vBaseTiles[0];
			m_vBases.push_back(Base);
		}
	}

	// BFS assign subsidiary tiles
	std::queue<std::tuple<int, int, int>> Queue;
	std::unordered_set<int> Assigned;

	for(int Y = 0; Y < Height; Y++)
	{
		for(int X = 0; X < Width; X++)
		{
			const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(X, Y);
			if(!StealTeeTiles::IsBaseRelatedTile(Tile))
				continue;

			const int Key = TileKey(X, Y, Width);
			auto It = m_TileToBase.find(Key);
			if(It == m_TileToBase.end())
				continue;

			Queue.emplace(X, Y, It->second);
			Assigned.insert(Key);
		}
	}

	const int aDX[] = {1, -1, 0, 0};
	const int aDY[] = {0, 0, 1, -1};

	while(!Queue.empty())
	{
		const auto [X, Y, BaseId] = Queue.front();
		Queue.pop();

		for(int D = 0; D < 4; D++)
		{
			const int NX = X + aDX[D];
			const int NY = Y + aDY[D];
			if(NX < 0 || NY < 0 || NX >= Width || NY >= Height)
				continue;

			const int Key = TileKey(NX, NY, Width);
			if(Assigned.count(Key))
				continue;

			const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(NX, NY);
			if(!StealTeeTiles::IsBaseRelatedTile(Tile))
				continue;

			Assigned.insert(Key);
			AssignTile(NX, NY, BaseId);
			Queue.emplace(NX, NY, BaseId);
		}
	}

	AssignOrphanBaseTiles();

	// Collect slots, doors, buttons, sell per base
	for(int Y = 0; Y < Height; Y++)
	{
		for(int X = 0; X < Width; X++)
		{
			const int Key = TileKey(X, Y, Width);
			auto It = m_TileToBase.find(Key);
			if(It == m_TileToBase.end())
				continue;

			const int BaseId = It->second;
			if(BaseId < 0 || BaseId >= (int)m_vBases.size())
				continue;

			SStealTeeBase &Base = m_vBases[BaseId];
			const vec2 Pos(X * 32.0f + 16.0f, Y * 32.0f + 16.0f);
			const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(X, Y);

			if(StealTeeTiles::IsSlotTile(Tile))
				Base.m_vSlots.push_back(Pos);
			else if(StealTeeTiles::IsDoorTopTile(Tile))
			{
				Base.m_HasDoor = true;
				if(Base.m_DoorColumnX < 0)
					Base.m_DoorColumnX = X;
				if(Base.m_DoorTopTileY < 0 || Y < Base.m_DoorTopTileY)
					Base.m_DoorTopTileY = Y;
			}
			else if(StealTeeTiles::IsDoorBottomTile(Tile))
			{
				Base.m_HasDoor = true;
				if(Base.m_DoorColumnX < 0)
					Base.m_DoorColumnX = X;
				if(Base.m_DoorBottomTileY < 0 || Y > Base.m_DoorBottomTileY)
					Base.m_DoorBottomTileY = Y;
			}
			else if(StealTeeTiles::IsButtonTile(Tile))
			{
				Base.m_ButtonPos = Pos;
				Base.m_HasButton = true;
			}
			else if(StealTeeTiles::IsSellTile(Tile))
			{
				Base.m_SellPos = Pos;
				Base.m_HasSell = true;
			}
			else if(StealTeeTiles::IsBlockerTile(Tile))
			{
				Base.m_vBlockers.push_back(Pos);
			}
		}
	}

	// Validate and finalize door bounds (max MAX_DOOR_TILES tiles high)
	for(SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasDoor)
			continue;

		if(Base.m_DoorBottomTileY >= 0 && Base.m_DoorTopTileY >= 0 && Base.m_DoorColumnX >= 0)
		{
			const int SpanTiles = Base.m_DoorBottomTileY - Base.m_DoorTopTileY + 1;
			if(SpanTiles > StealTeeTiles::MAX_DOOR_TILES)
				log_warn("braintee", "base %d door is %d tiles high (max %d)", Base.m_BaseId, SpanTiles, StealTeeTiles::MAX_DOOR_TILES);
		}
		else if(Base.m_DoorBottomTileY < 0)
			log_warn("braintee", "base %d door has no bottom tile (153)", Base.m_BaseId);

		FinalizeDoorBounds(Base);
	}

	SetupDoorSwitchesAndCollision();
	StealTeeDbg("BuildFromMap: SetupDoorSwitchesAndCollision done, next switch %d", m_NextDoorSwitchNumber);

	int DoorEntities = 0;
	int DoorsWithButton = 0;
	int BasesWithDoor = 0;
	int BasesWithButton = 0;
	for(const SStealTeeBase &Base : m_vBases)
	{
		if(Base.m_pDoor)
			DoorEntities++;
		if(Base.m_HasDoor)
			BasesWithDoor++;
		if(Base.m_HasButton)
			BasesWithButton++;
		if(Base.m_HasDoor && Base.m_HasButton)
			DoorsWithButton++;
	}
	log_info("braintee", "doors: %d entities, %d bases with door, %d with button, %d with both, highest switch %d",
		DoorEntities, BasesWithDoor, BasesWithButton, DoorsWithButton,
		m_pGameServer ? m_pGameServer->Collision()->m_HighestSwitchNumber : 0);

	log_info("braintee", "built %d bases from map", (int)m_vBases.size());
	StealTeeDbg("BuildFromMap: done (%d bases)", (int)m_vBases.size());
}

void CStealTeeBaseManager::EnsureSwitchCapacity(int SwitchNumber)
{
	if(!m_pGameServer || SwitchNumber <= 0)
		return;

	CCollision *pCollision = m_pGameServer->Collision();
	if(!pCollision)
		return;

	if(SwitchNumber > pCollision->m_HighestSwitchNumber)
		pCollision->m_HighestSwitchNumber = SwitchNumber;

	std::vector<SSwitchers> &vSwitchers = m_pGameServer->Switchers();
	if((int)vSwitchers.size() > SwitchNumber)
		return;

	const int OldSize = (int)vSwitchers.size();
	vSwitchers.resize(SwitchNumber + 1);
	for(int i = OldSize; i <= SwitchNumber; i++)
	{
		vSwitchers[i].m_Initial = true;
		for(int j = 0; j < NUM_DDRACE_TEAMS; j++)
		{
			vSwitchers[i].m_aStatus[j] = true;
			vSwitchers[i].m_aEndTick[j] = 0;
			vSwitchers[i].m_aType[j] = 0;
			vSwitchers[i].m_aLastUpdateTick[j] = 0;
		}
	}
}

void CStealTeeBaseManager::SetupDoorSwitchesAndCollision()
{
	if(!m_pGameServer)
		return;

	CCollision *pCollision = m_pGameServer->Collision();
	if(pCollision)
	{
		for(const SStealTeeBase &Base : m_vBases)
		{
			for(const vec2 &Pos : Base.m_vBlockers)
				pCollision->SetDoorCollisionAt(Pos.x, Pos.y, TILE_STOPA, 0, 0);
		}
	}

	for(SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasDoor || Base.m_DoorColumnX < 0 || Base.m_DoorTopTileY < 0)
			continue;

		if(m_NextDoorSwitchNumber > 255)
		{
			log_warn("braintee", "base %d door skipped: out of switch numbers", Base.m_BaseId);
			continue;
		}

		Base.m_DoorSwitchNumber = m_NextDoorSwitchNumber++;
		EnsureSwitchCapacity(Base.m_DoorSwitchNumber);
		SyncDoorSwitch(Base);
		SyncDoorTiles(Base);
	}
}

void CStealTeeBaseManager::SpawnDoorEntities()
{
	if(!m_pGameServer)
		return;

	for(SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasDoor || Base.m_DoorColumnX < 0 || Base.m_DoorTopTileY < 0 || Base.m_DoorSwitchNumber <= 0)
			continue;

		if(Base.m_pDoor)
			continue;

		vec2 Pos = Base.m_DoorTop;
		float Rotation = 0.0f;
		const int TopY = Base.m_DoorTopTileY;
		int BotY = Base.m_DoorBottomTileY >= 0 ? Base.m_DoorBottomTileY : TopY;
		if(BotY < TopY)
			BotY = TopY;
		int SpanTiles = BotY - TopY + 1;
		if(SpanTiles > StealTeeTiles::MAX_DOOR_TILES)
			BotY = TopY + StealTeeTiles::MAX_DOOR_TILES - 1;
		SpanTiles = std::max(1, BotY - TopY + 1);
		int Length = SpanTiles * 32;

		if(!TryReadMapDoorEntity(m_pGameServer, Base.m_DoorColumnX, TopY, Pos, Rotation, Length))
		{
			Pos = Base.m_DoorTop;
			Rotation = 0.0f;
			Length = SpanTiles * 32;
		}

		Base.m_pDoor = new CDoor(&m_pGameServer->m_World, Pos, Rotation, Length, Base.m_DoorSwitchNumber);
		vec2 LaserEnd = Base.m_DoorBottom;
		if(Base.m_DoorBottomTileY < 0)
			LaserEnd = Pos + vec2(0.0f, std::max(1.0f, (float)Length - 1.0f));
		Base.m_pDoor->SetLaserEndpoint(LaserEnd);
		Base.m_pDoor->SetLaserClosed(Base.m_DoorClosed);
		if(!Base.m_pDoorTimer)
			Base.m_pDoorTimer = new CDoorTimerDisplay(&m_pGameServer->m_World, this, Base.m_BaseId);
	}
}

void CStealTeeBaseManager::SyncDoorTiles(SStealTeeBase &Base)
{
	if(!m_pGameServer || !Base.m_HasDoor || Base.m_DoorColumnX < 0 || Base.m_DoorTopTileY < 0)
		return;

	CCollision *pCollision = m_pGameServer->Collision();
	if(!pCollision)
		return;

	if(Base.m_DoorSwitchNumber > 0)
		EnsureSwitchCapacity(Base.m_DoorSwitchNumber);

	const int TopY = Base.m_DoorTopTileY;
	int BotY = Base.m_DoorBottomTileY >= 0 ? Base.m_DoorBottomTileY : TopY;
	if(BotY < TopY)
		BotY = TopY;

	const float DoorX = Base.m_DoorColumnX * 32.0f + 16.0f;
	for(int Y = TopY; Y <= BotY; Y++)
	{
		const float DoorY = Y * 32.0f + 16.0f;
		if(Base.m_DoorClosed)
			pCollision->SetDoorCollisionAt(DoorX, DoorY, TILE_STOPA, 0, (unsigned char)Base.m_DoorSwitchNumber);
		else
			pCollision->SetDoorCollisionAt(DoorX, DoorY, TILE_AIR, 0, 0);
	}
}

void CStealTeeBaseManager::SyncDoorSwitch(const SStealTeeBase &Base)
{
	if(!m_pGameServer || Base.m_DoorSwitchNumber <= 0)
		return;

	EnsureSwitchCapacity(Base.m_DoorSwitchNumber);
	std::vector<SSwitchers> &vSwitchers = m_pGameServer->Switchers();
	if(Base.m_DoorSwitchNumber >= (int)vSwitchers.size())
		return;

	const bool SwitchActive = Base.m_DoorClosed;
	for(int Team = 0; Team < NUM_DDRACE_TEAMS; Team++)
		vSwitchers[Base.m_DoorSwitchNumber].m_aStatus[Team] = SwitchActive;
}

int CStealTeeBaseManager::BaseIdForDoorSwitch(int SwitchNumber) const
{
	if(SwitchNumber <= 0)
		return -1;
	for(const SStealTeeBase &Base : m_vBases)
	{
		if(Base.m_HasDoor && Base.m_DoorSwitchNumber == SwitchNumber)
			return Base.m_BaseId;
	}
	return -1;
}

bool CStealTeeBaseManager::FilterDoorSwitch(unsigned char SwitchNumber, int ClientId, bool DefaultActive) const
{
	if(!m_pGameServer || !m_pGameServer->m_pController)
		return DefaultActive;

	if(SwitchNumber >= m_pGameServer->Switchers().size())
		return DefaultActive;

	const int BaseId = BaseIdForDoorSwitch(SwitchNumber);
	if(BaseId < 0)
		return DefaultActive;

	const SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase || !pBase->m_DoorClosed)
		return false;

	CStealTeeAccountManager *pAccounts = m_pGameServer ? m_pGameServer->StealTeeManager()->Accounts() : nullptr;
	if(ClientId >= 0 && ClientId < SERVER_MAX_CLIENTS && pAccounts && pAccounts->IsVanished(ClientId))
		return false;
	const char *pLogin = nullptr;

	if(CStealTeeManager::IsVirtualClientId(ClientId))
	{
		if(m_pGameServer && m_pGameServer->m_pController)
		{
			const int OwnerClientId = m_pGameServer->m_pController->Teams().m_Core.StealTeeOwner(ClientId);
			if(OwnerClientId >= 0 && pAccounts)
			{
				const SStealTeeAccount *pAcc = pAccounts->GetByClient(OwnerClientId);
				if(pAcc)
					pLogin = pAcc->m_aLogin;
			}
		}
	}
	else
	{
		const SStealTeeAccount *pAcc = pAccounts ? pAccounts->GetByClient(ClientId) : nullptr;
		if(pAcc)
			pLogin = pAcc->m_aLogin;
	}

	if(pLogin && CanUseBase(BaseId, pLogin))
		return false;

	return DefaultActive;
}

static bool TryReadMapDoorEntity(CGameContext *pGameServer, int TileX, int TileY, vec2 &Pos, float &Rotation, int &Length)
{
	if(!pGameServer)
		return false;

	CCollision *pCollision = pGameServer->Collision();
	const int Index = pCollision->Entity(TileX, TileY, LAYER_GAME);
	if(Index != ENTITY_DOOR)
		return false;

	Pos = vec2(TileX * 32.0f + 16.0f, TileY * 32.0f + 16.0f);
	const int aSides[8] = {
		pCollision->Entity(TileX, TileY + 1, LAYER_GAME),
		pCollision->Entity(TileX + 1, TileY + 1, LAYER_GAME),
		pCollision->Entity(TileX + 1, TileY, LAYER_GAME),
		pCollision->Entity(TileX + 1, TileY - 1, LAYER_GAME),
		pCollision->Entity(TileX, TileY - 1, LAYER_GAME),
		pCollision->Entity(TileX - 1, TileY - 1, LAYER_GAME),
		pCollision->Entity(TileX - 1, TileY, LAYER_GAME),
		pCollision->Entity(TileX - 1, TileY + 1, LAYER_GAME)};

	for(int i = 0; i < 8; i++)
	{
		const int Side = aSides[i];
		if(Side >= ENTITY_LASER_SHORT && Side <= ENTITY_LASER_LONG)
		{
			Rotation = pi / 4.0f * (float)i;
			Length = 32 * 3 + 32 * (Side - ENTITY_LASER_SHORT) * 3;
			return true;
		}
	}

	return false;
}

void CStealTeeBaseManager::SetDoorClosed(int BaseId, bool Closed)
{
	SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase || !pBase->m_HasDoor)
		return;

	pBase->m_DoorClosed = Closed;
	SyncDoorSwitch(*pBase);
	SyncDoorTiles(*pBase);
	if(pBase->m_pDoor)
		pBase->m_pDoor->SetLaserClosed(Closed);
}

void CStealTeeBaseManager::RestoreOwnership(const CStealTeeAccountManager &Accounts)
{
	StealTeeDbg("RestoreOwnership: begin (%d bases, %d accounts)", (int)m_vBases.size(), (int)Accounts.Accounts().size());
	for(SStealTeeBase &Base : m_vBases)
	{
		Base.m_aOwnerLogin[0] = '\0';
		Base.m_Members.clear();
	}

	for(const auto &Entry : Accounts.Accounts())
	{
		const SStealTeeAccount &Acc = Entry.second;
		if(!Acc.m_OwnsBase || Acc.m_BaseId < 0)
			continue;

		SStealTeeBase *pBase = GetBase(Acc.m_BaseId);
		if(!pBase)
		{
			StealTeeDbg("RestoreOwnership: WARN '%s' base_id=%d invalid (have %d bases)",
				Acc.m_aLogin, Acc.m_BaseId, (int)m_vBases.size());
			continue;
		}
		if(pBase->m_aOwnerLogin[0])
		{
			StealTeeDbg("RestoreOwnership: WARN base %d already owned by '%s', skip '%s'",
				Acc.m_BaseId, pBase->m_aOwnerLogin, Acc.m_aLogin);
			continue;
		}

		str_copy(pBase->m_aOwnerLogin, Acc.m_aLogin);
		pBase->m_Members = Acc.m_Members;
		StealTeeDbg("RestoreOwnership: base %d -> '%s' (%d members, %d saved braintees)",
			Acc.m_BaseId, Acc.m_aLogin, (int)pBase->m_Members.size(), (int)Acc.m_SavedBaseStealTees.size());
	}
	StealTeeDbg("RestoreOwnership: done");
}

void CStealTeeBaseManager::ReleaseBase(int BaseId)
{
	SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase)
		return;

	pBase->m_aOwnerLogin[0] = '\0';
	pBase->m_Members.clear();
}

int CStealTeeBaseManager::BaseIdAtTile(int TileX, int TileY) const
{
	if(!m_pGameServer)
		return -1;
	const int Width = m_pGameServer->Collision()->GetWidth();
	auto It = m_TileToBase.find(TileKey(TileX, TileY, Width));
	return It == m_TileToBase.end() ? -1 : It->second;
}

int CStealTeeBaseManager::BaseIdAt(vec2 Pos) const
{
	return BaseIdAtTile((int)(Pos.x / 32.0f), (int)(Pos.y / 32.0f));
}

const SStealTeeBase *CStealTeeBaseManager::GetBase(int BaseId) const
{
	if(BaseId < 0 || BaseId >= (int)m_vBases.size())
		return nullptr;
	return &m_vBases[BaseId];
}

SStealTeeBase *CStealTeeBaseManager::GetBase(int BaseId)
{
	if(BaseId < 0 || BaseId >= (int)m_vBases.size())
		return nullptr;
	return &m_vBases[BaseId];
}

int CStealTeeBaseManager::SlotIndexAt(int BaseId, vec2 Pos) const
{
	const SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase)
		return -1;
	for(int i = 0; i < (int)pBase->m_vSlots.size(); i++)
	{
		if(distance(pBase->m_vSlots[i], Pos) < 16.0f)
			return i;
	}
	return -1;
}

int CStealTeeBaseManager::FindBaseIdAtButton(vec2 Pos) const
{
	if(!m_pGameServer)
		return -1;

	const int CenterX = (int)Pos.x / 32;
	const int CenterY = (int)Pos.y / 32;
	for(int DY = -2; DY <= 2; DY++)
	{
		for(int DX = -2; DX <= 2; DX++)
		{
			const int TileX = CenterX + DX;
			const int TileY = CenterY + DY;
			const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(TileX, TileY);
			if(!StealTeeTiles::IsButtonTile(Tile))
				continue;

			const int BaseId = BaseIdAtTile(TileX, TileY);
			if(BaseId >= 0)
				return BaseId;
		}
	}

	for(const SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasButton)
			continue;
		if(distance(Base.m_ButtonPos, Pos) <= 36.0f)
			return Base.m_BaseId;
	}
	return -1;
}

int CStealTeeBaseManager::FindBaseIdAtDoor(vec2 Pos) const
{
	for(const SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasDoor || Base.m_DoorColumnX < 0 || Base.m_DoorTopTileY < 0)
			continue;

		const float DoorX = Base.m_DoorColumnX * 32.0f + 16.0f;
		const float MinX = DoorX - 32.0f;
		const float MaxX = DoorX + 32.0f;
		const float MinY = Base.m_DoorBlockMinY - 32.0f;
		const float MaxY = Base.m_DoorBlockMaxY + 32.0f;
		if(Pos.x >= MinX && Pos.x <= MaxX && Pos.y >= MinY && Pos.y <= MaxY)
			return Base.m_BaseId;
	}
	return -1;
}

int CStealTeeBaseManager::FindBaseIdAtSell(vec2 Pos) const
{
	for(const SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasSell)
			continue;
		if(distance(Base.m_SellPos, Pos) <= 48.0f)
			return Base.m_BaseId;
	}
	return -1;
}

int CStealTeeBaseManager::FindNearestBaseId(int TileX, int TileY, int MaxDist) const
{
	if(m_vBases.empty() || MaxDist < 0)
		return -1;

	int BestBase = -1;
	int BestDist = MaxDist + 1;
	for(const SStealTeeBase &Base : m_vBases)
	{
		for(const vec2 &BaseTile : Base.m_vBaseTiles)
		{
			const int BX = (int)(BaseTile.x / 32.0f);
			const int BY = (int)(BaseTile.y / 32.0f);
			const int Dist = std::abs(TileX - BX) + std::abs(TileY - BY);
			if(Dist < BestDist)
			{
				BestDist = Dist;
				BestBase = Base.m_BaseId;
			}
		}
	}
	return BestDist <= MaxDist ? BestBase : -1;
}

void CStealTeeBaseManager::AssignOrphanBaseTiles()
{
	if(!m_pGameServer || m_vBases.empty())
		return;

	const int Width = m_pGameServer->Collision()->GetWidth();
	const int Height = m_pGameServer->Collision()->GetHeight();
	constexpr int MAX_ORPHAN_DIST = 32;

	int Linked = 0;
	int Orphans = 0;
	for(int Y = 0; Y < Height; Y++)
	{
		for(int X = 0; X < Width; X++)
		{
			const int Tile = m_pGameServer->StealTeeManager()->MapTileAt(X, Y);
			if(!StealTeeTiles::IsBaseRelatedTile(Tile) || StealTeeTiles::IsBaseTile(Tile))
				continue;

			const int Key = TileKey(X, Y, Width);
			if(m_TileToBase.find(Key) != m_TileToBase.end())
				continue;

			Orphans++;
			const int BaseId = FindNearestBaseId(X, Y, MAX_ORPHAN_DIST);
			if(BaseId < 0)
				continue;

			AssignTile(X, Y, BaseId);
			Linked++;
		}
	}

	if(Orphans > 0)
		log_info("braintee", "linked %d/%d orphan base tiles to nearest base (max dist %d)", Linked, Orphans, MAX_ORPHAN_DIST);
}

bool CStealTeeBaseManager::TryClaimBase(int ClientId, int BaseId)
{
	if(!m_pGameServer)
		return false;

	CStealTeeAccountManager *pAccounts = m_pGameServer->StealTeeManager()->Accounts();
	SStealTeeAccount *pAcc = pAccounts ? pAccounts->GetByClient(ClientId) : nullptr;
	if(!pAcc)
		return false;

	SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase)
		return false;

	if(pBase->m_aOwnerLogin[0])
		return false;

	if(pAcc->m_BaseId >= 0 && pAcc->m_OwnsBase)
	{
		// BaseId is stored in the shared database used by all game servers.
		// Never clear it here: doing so allowed the same account to claim a
		// second base on another server while the first one was still active.
		return false;
	}

	str_copy(pBase->m_aOwnerLogin, pAcc->m_aLogin);
	pBase->m_Members = pAcc->m_Members;
	if(!pAccounts->SetBase(pAcc->m_aLogin, BaseId))
	{
		pBase->m_aOwnerLogin[0] = '\0';
		pBase->m_Members.clear();
		return false;
	}
	m_pGameServer->StealTeeManager()->OnBaseClaimed(pAcc->m_aLogin, BaseId);
	m_pGameServer->SendChatTarget(ClientId, "You claimed this base!");
	return true;
}

bool CStealTeeBaseManager::IsOwner(int BaseId, const char *pLogin) const
{
	const SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase || !pLogin || !pLogin[0])
		return false;
	return str_comp(pBase->m_aOwnerLogin, pLogin) == 0;
}

bool CStealTeeBaseManager::CanUseBase(int BaseId, const char *pLogin) const
{
	if(!m_pGameServer || !pLogin || !pLogin[0])
		return false;
	if(IsOwner(BaseId, pLogin))
		return true;

	const SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase || !pBase->m_aOwnerLogin[0])
		return false;

	CStealTeeAccountManager *pAccounts = m_pGameServer->StealTeeManager()->Accounts();
	return pAccounts && pAccounts->AreTeammates(pBase->m_aOwnerLogin, pLogin);
}

bool CStealTeeBaseManager::CanAccess(int BaseId, const char *pLogin) const
{
	return CanUseBase(BaseId, pLogin);
}

int CStealTeeBaseManager::BaseIdForOwner(const char *pLogin) const
{
	if(!pLogin || !pLogin[0])
		return -1;
	for(const SStealTeeBase &Base : m_vBases)
	{
		if(str_comp(Base.m_aOwnerLogin, pLogin) == 0)
			return Base.m_BaseId;
	}
	return -1;
}

int CStealTeeBaseManager::NearestFreeBaseId(vec2 Pos) const
{
	int BestId = -1;
	float BestDistance = 0.0f;
	for(const SStealTeeBase &Base : m_vBases)
	{
		if(Base.m_aOwnerLogin[0])
			continue;
		const float Distance = distance(Pos, Base.m_AnchorPos);
		if(BestId < 0 || Distance < BestDistance)
		{
			BestId = Base.m_BaseId;
			BestDistance = Distance;
		}
	}
	return BestId;
}

void CStealTeeBaseManager::OnButtonHit(int BaseId, int CloseSeconds)
{
	SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase || !pBase->m_HasButton || !pBase->m_HasDoor)
		return;
	if(CloseSeconds <= 0)
		CloseSeconds = 30;

	const int CurrentTick = m_pGameServer->Server()->Tick();

	if(!pBase->m_DoorClosed)
	{
		SetDoorClosed(BaseId, true);
		if(pBase->m_DoorCloseUntilTick <= CurrentTick)
			pBase->m_DoorCloseUntilTick = CurrentTick + CloseSeconds * m_pGameServer->Server()->TickSpeed();
	}
	else
	{
		SetDoorClosed(BaseId, false);
	}
}

void CStealTeeBaseManager::Tick()
{
	if(!m_pGameServer)
		return;

	const int CurrentTick = m_pGameServer->Server()->Tick();
	for(SStealTeeBase &Base : m_vBases)
	{
		if(!Base.m_HasDoor || !Base.m_DoorClosed || Base.m_DoorCloseUntilTick <= 0)
			continue;
		if(CurrentTick >= Base.m_DoorCloseUntilTick)
			SetDoorClosed(Base.m_BaseId, false);
	}
}

bool CStealTeeBaseManager::IsDoorClosed(int BaseId) const
{
	const SStealTeeBase *pBase = GetBase(BaseId);
	return pBase && pBase->m_HasDoor && pBase->m_DoorClosed;
}

vec2 CStealTeeBaseManager::DoorCenter(int BaseId) const
{
	const SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase || !pBase->m_HasDoor)
		return vec2(0, 0);
	return vec2(pBase->m_DoorColumnX * 32.0f + 16.0f, (pBase->m_DoorBlockMinY + pBase->m_DoorBlockMaxY) * 0.5f);
}

vec2 CStealTeeBaseManager::HomeSpawnPos(int BaseId) const
{
	const SStealTeeBase *pBase = GetBase(BaseId);
	if(!pBase)
		return vec2(0, 0);

	auto IsSpawnPosValid = [&](vec2 Pos) {
		if(!m_pGameServer || !m_pGameServer->Collision())
			return false;
		const vec2 Size(CCharacterCore::PhysicalSize(), CCharacterCore::PhysicalSize());
		return !m_pGameServer->Collision()->TestBox(Pos, Size);
	};

	if(pBase->m_HasDoor && pBase->m_DoorColumnX >= 0)
	{
		const int DoorBottomY = pBase->m_DoorBottomTileY >= 0 ? pBase->m_DoorBottomTileY : pBase->m_DoorTopTileY;
		const int SpawnTileY = DoorBottomY - 1;
		const vec2 DoorSpawn(pBase->m_DoorColumnX * 32.0f + 16.0f, SpawnTileY * 32.0f + 16.0f);
		if(IsSpawnPosValid(DoorSpawn))
			return DoorSpawn;
	}

	if(!pBase->m_vBaseTiles.empty())
	{
		for(const vec2 &TilePos : pBase->m_vBaseTiles)
		{
			if(IsSpawnPosValid(TilePos))
				return TilePos;
		}
		return pBase->m_AnchorPos;
	}

	return vec2(0, 0);
}
