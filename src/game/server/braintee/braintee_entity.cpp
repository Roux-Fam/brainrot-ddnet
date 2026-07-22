#include "braintee_entity.h"

#include "braintee_manager.h"
#include "braintee_rarity.h"

#include <engine/shared/config.h>

#include <game/collision.h>
#include <game/mapitems.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/player.h>
#include <game/teamscore.h>

#include <base/vmath.h>

#include <algorithm>

#include <cmath>
#include <vector>

#include <generated/protocol.h>

template<size_t N>
static void SnapSafeStrToInts(int *pInts, size_t NumInts, const char (&aSrc)[N])
{
	char aBuf[256];
	dbg_assert(NumInts * sizeof(int) <= sizeof(aBuf), "SnapSafeStrToInts buffer too small");
	str_copy(aBuf, aSrc, (int)(NumInts * sizeof(int)));
	StrToInts(pInts, NumInts, aBuf);
}

static void SnapSafeStrToInts(int *pInts, size_t NumInts, const char *pSrc)
{
	char aBuf[256];
	dbg_assert(NumInts * sizeof(int) <= sizeof(aBuf), "SnapSafeStrToInts buffer too small");
	str_copy(aBuf, pSrc, (int)(NumInts * sizeof(int)));
	StrToInts(pInts, NumInts, aBuf);
}

static void SnapBrainTeeParticle(CGameContext *pGameServer, int SnappingClient, int SnapId, const vec2 &Pos)
{
	if(!pGameServer)
		return;

	const int Version = pGameServer->GetClientVersion(SnappingClient);
	if(Version >= VERSION_DDNET_ENTITY_NETOBJS)
	{
		CNetObj_DDNetProjectile Projectile = {};
		Projectile.m_X = round_to_int(Pos.x * 100.0f);
		Projectile.m_Y = round_to_int(Pos.y * 100.0f);
		Projectile.m_VelX = 0;
		Projectile.m_VelY = 0;
		Projectile.m_Type = WEAPON_HAMMER;
		Projectile.m_StartTick = pGameServer->Server()->Tick();
		Projectile.m_Owner = -1;
		Projectile.m_SwitchNumber = 0;
		Projectile.m_TuneZone = 0;
		Projectile.m_Flags = 0;
		pGameServer->Server()->SnapNewItem(SnapId, Projectile);
	}
	else
	{
		CNetObj_Projectile Projectile = {};
		Projectile.m_X = round_to_int(Pos.x);
		Projectile.m_Y = round_to_int(Pos.y);
		Projectile.m_VelX = 0;
		Projectile.m_VelY = 0;
		Projectile.m_StartTick = pGameServer->Server()->Tick();
		Projectile.m_Type = WEAPON_HAMMER;
		pGameServer->Server()->SnapNewItem(SnapId, Projectile);
	}
}

static bool BrainTeeOutsideSnapDistance(CGameContext *pGameServer, int SnappingClient, const vec2 &Pos)
{
	static constexpr float MaxDistance = 50.0f * 32.0f;
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return false;
	if(!pGameServer || SnappingClient < 0 || SnappingClient >= MAX_CLIENTS)
		return true;

	const CPlayer *pPlayer = pGameServer->m_apPlayers[SnappingClient];
	if(!pPlayer)
		return true;
	if(pPlayer->GetTeam() == TEAM_SPECTATORS || pPlayer->IsPaused())
		return distance(pPlayer->m_ViewPos, Pos) > MaxDistance;

	const CCharacter *pCharacter = pGameServer->GetPlayerChar(SnappingClient);
	const vec2 Center = pCharacter ? pCharacter->m_Pos : pPlayer->m_ViewPos;
	return distance(Center, Pos) > MaxDistance;
}

CBrainTeeEntity::CBrainTeeEntity(CGameWorld *pGameWorld, vec2 Pos, const SBrainTeeDefinition &Definition, int DefinitionIndex, int VirtualClientId, EBrainTeeMutation Mutation) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_BRAINTEE, false, Pos, CCharacterCore::PhysicalSize(), VirtualClientId)
{
	m_Definition = Definition;
	m_DefinitionIndex = DefinitionIndex;
	m_VirtualClientId = VirtualClientId;
	m_Mutation = Mutation;
	m_Purchased = false;
	m_State = EState::FREE;
	m_BaseId = -1;
	m_SlotIndex = -1;
	m_aOwnerLogin[0] = '\0';
	m_aLastOwnerLogin[0] = '\0';
	m_CarrierClientId = -1;
	m_AbandonStartTick = -1;
	m_AbandonReason = EAbandonReason::FROM_BASE;
	m_SpawnTick = GameServer() ? GameServer()->Server()->Tick() : 0;
	m_HammerHits = 0;
	m_LastHammerTick = -1;
	m_UnpinHammerHits = 0;
	m_LastUnpinHammerTick = -1;
	m_UnpinReadyTick = -1;
	m_ClaimedSolo = false;
	m_ClaimFreezeStartTick = -1;
	m_StoredBalance = 0;
	if(m_Mutation == EBrainTeeMutation::RADIATION || m_Mutation == EBrainTeeMutation::FIRE)
	{
		for(auto &SnapId : m_aMutationSnapIds)
			SnapId = Server()->SnapNewId();
	}

	m_Core.Reset();
	m_Core.m_Pos = Pos;
	m_Core.m_Vel = vec2(0.0f, 0.0f);
	m_Core.m_ActiveWeapon = WEAPON_HAMMER;

	RegisterWorldCore();
	SettleOnGround();
	GameWorld()->InsertEntity(this);
}

CBrainTeeEntity::~CBrainTeeEntity()
{
	for(const auto &SnapId : m_aMutationSnapIds)
	{
		if(SnapId.has_value())
			Server()->SnapFreeId(SnapId.value());
	}
	UnregisterWorldCore();
	CGameContext *pGameServer = GameServer();
	if(pGameServer && pGameServer->BrainTeeManager())
		pGameServer->BrainTeeManager()->OnEntityDestroyed(this);
}

void CBrainTeeEntity::RegisterWorldCore()
{
	CGameContext *pGameServer = GameServer();
	if(!pGameServer || !pGameServer->m_pController)
		return;

	m_Core.Init(&GameWorld()->m_Core, Collision(), &pGameServer->m_pController->Teams().m_Core);
	m_Core.m_Id = m_VirtualClientId;
	UpdateFromMap();
	UpdateTeam();
	UpdateInteractionFlags();
	GameWorld()->m_Core.m_apCharacters[m_VirtualClientId] = &m_Core;
}

void CBrainTeeEntity::UnregisterWorldCore()
{
	if(m_VirtualClientId >= 0 && m_VirtualClientId < MAX_CLIENTS)
	{
		GameWorld()->m_Core.m_apCharacters[m_VirtualClientId] = nullptr;
		CGameContext *pGameServer = GameServer();
		if(pGameServer && pGameServer->m_pController)
			pGameServer->m_pController->Teams().m_Core.SetBrainTeeOwner(m_VirtualClientId, -1);
	}
}

void CBrainTeeEntity::UpdateTeam()
{
	CGameContext *pGameServer = GameServer();
	if(!pGameServer || !pGameServer->m_pController)
		return;

	int Team = TEAM_FLOCK;
	if((m_State == EState::CARRIED || m_State == EState::CLAIMED) && m_CarrierClientId >= 0)
		Team = pGameServer->m_pController->Teams().m_Core.Team(m_CarrierClientId);

	pGameServer->m_pController->Teams().m_Core.Team(m_VirtualClientId, Team);
	const int OwnerClientId = (m_State == EState::CARRIED || m_State == EState::CLAIMED) ? m_CarrierClientId : -1;
	pGameServer->m_pController->Teams().m_Core.SetBrainTeeOwner(m_VirtualClientId, OwnerClientId);
}

void CBrainTeeEntity::UpdateInteractionFlags()
{
	const bool Fixed = m_State == EState::BASED || m_State == EState::CARRIED || (m_State == EState::CLAIMED && m_ClaimedSolo);
	m_Core.m_Solo = Fixed;
	m_Core.m_CollisionDisabled = Fixed;
	if(Fixed)
		m_Core.m_Vel = vec2(0, 0);
}

void CBrainTeeEntity::UpdateFromMap()
{
	const int MapIndex = Collision()->GetPureMapIndex(m_Pos);
	const int TuneZone = MapIndex >= 0 ? Collision()->IsTune(MapIndex) : 0;
	m_Core.m_Tuning = GameWorld()->TuningList()[TuneZone];

	m_Core.m_IsInFreeze = false;
	if(MapIndex >= 0)
	{
		const int aTiles[] = {
			Collision()->GetTileIndex(MapIndex),
			Collision()->GetFrontTileIndex(MapIndex),
			Collision()->GetSwitchType(MapIndex)};
		for(const int Tile : aTiles)
		{
			if(Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE || Tile == TILE_DEATH)
			{
				m_Core.m_IsInFreeze = true;
				break;
			}
		}
	}
}

int CBrainTeeEntity::RainbowColor(int HueOffset) const
{
	if(m_Mutation != EBrainTeeMutation::RAINBOW)
		return 0;

	CGameContext *pGameServer = const_cast<CBrainTeeEntity *>(this)->GameServer();
	if(!pGameServer)
		return 0;

	return BrainTeeRainbowColor(pGameServer->Server()->Tick(), HueOffset);
}

int CBrainTeeEntity::MutationColor(int HueOffset, bool Feet) const
{
	CGameContext *pGameServer = const_cast<CBrainTeeEntity *>(this)->GameServer();
	const int Tick = pGameServer ? pGameServer->Server()->Tick() : 0;

	switch(m_Mutation)
	{
	case EBrainTeeMutation::RAINBOW:
		return BrainTeeRainbowColor(Tick, HueOffset);
	case EBrainTeeMutation::RADIATION:
		return BrainTeeRadiationColor(Tick, Feet ? HueOffset + 12 : HueOffset);
	case EBrainTeeMutation::FIRE:
		return BrainTeeFireColor(Tick, Feet ? HueOffset + 35 : HueOffset);
	case EBrainTeeMutation::NONE:
	default:
		return Feet ? m_Definition.m_ColorFeet : m_Definition.m_ColorBody;
	}
}

void CBrainTeeEntity::SnapMutationEffect(int SnappingClient) const
{
	if(m_Mutation != EBrainTeeMutation::RADIATION && m_Mutation != EBrainTeeMutation::FIRE)
		return;

	CGameContext *pGameServer = const_cast<CBrainTeeEntity *>(this)->GameServer();
	if(!pGameServer)
		return;
	if(BrainTeeOutsideSnapDistance(pGameServer, SnappingClient, m_Pos))
		return;

	const int Tick = pGameServer->Server()->Tick();
	for(int i = 0; i < BRAINTEE_MUTATION_PARTICLE_POINTS; i++)
	{
		const float Phase = (float)((Tick * 13 + i * 37 + m_VirtualClientId * 11) % 360) * pi / 180.0f;
		vec2 Pos = m_Pos;
		if(m_Mutation == EBrainTeeMutation::RADIATION)
		{
			const int BurstTick = Tick + i * 17 + m_VirtualClientId * 3;
			const int BurstPhase = BurstTick % 90;
			if(BurstPhase > 18)
				continue;

			const float T = BurstPhase / 18.0f;
			const float RayAngle = (float)(((BurstTick / 90) * 71 + i * 113) % 360) * pi / 180.0f;
			const vec2 Dir = vec2(std::cos(RayAngle), std::sin(RayAngle));
			const vec2 Side = vec2(-Dir.y, Dir.x);
			const float Jitter = std::sin((Tick * 19 + i * 47) * pi / 180.0f) * 5.0f;
			Pos += Dir * (12.0f + T * 70.0f) + Side * Jitter * T;
		}
		else
		{
			const int LocalTick = (Tick * 3 + i * 23) % 120;
			const float T = LocalTick / 120.0f;
			const float Side = i % 2 == 0 ? -1.0f : 1.0f;
			const float NoiseA = std::sin((Tick * 17 + i * 61) * pi / 180.0f);
			const float NoiseB = std::sin((Tick * 29 + i * 43) * pi / 180.0f);
			if(i < 4)
			{
				const float JetWidth = 3.0f + T * 9.0f;
				Pos += vec2(NoiseA * JetWidth, -18.0f - T * 58.0f);
			}
			else
			{
				const float Burst = std::max(0.0f, (T - 0.35f) / 0.65f);
				const float Spread = 8.0f + Burst * (26.0f + (i % 3) * 12.0f);
				const float Arc = -42.0f - Burst * 30.0f + Burst * Burst * 24.0f;
				Pos += vec2(Side * Spread + NoiseA * 14.0f * Burst, Arc + NoiseB * 10.0f * Burst);
			}
		}
		if(m_aMutationSnapIds[i].has_value() && !NetworkClipped(SnappingClient, Pos))
			SnapBrainTeeParticle(pGameServer, SnappingClient, m_aMutationSnapIds[i].value(), Pos);
	}
}

void CBrainTeeEntity::ApplySpeedupTile(int Index)
{
	if(Index < 0 || !Collision()->IsSpeedup(Index))
		return;

	const vec2 VelBefore = m_Core.m_Vel;
	vec2 Direction, TempVel = m_Core.m_Vel;
	int Force, Type, MaxSpeed = 0;
	Collision()->GetSpeedup(Index, &Direction, &Force, &MaxSpeed, &Type);
	const int MoveRestrictions = Collision()->GetMoveRestrictions(m_Pos);

	if(Type == TILE_SPEED_BOOST_OLD)
	{
		if(Force == 255 && MaxSpeed)
		{
			m_Core.m_Vel = VelBefore + (Direction * (MaxSpeed / 5.0f) - VelBefore) * SPEEDUP_FACTOR;
			return;
		}

		if(MaxSpeed > 0 && MaxSpeed < 5)
			MaxSpeed = 5;
		if(MaxSpeed > 0)
		{
			float SpeederAngle;
			if(Direction.x > 0.0000001f)
				SpeederAngle = -std::atan(Direction.y / Direction.x);
			else if(Direction.x < 0.0000001f)
				SpeederAngle = std::atan(Direction.y / Direction.x) + 2.0f * std::asin(1.0f);
			else if(Direction.y > 0.0000001f)
				SpeederAngle = std::asin(1.0f);
			else
				SpeederAngle = std::asin(-1.0f);

			if(SpeederAngle < 0)
				SpeederAngle = 4.0f * std::asin(1.0f) + SpeederAngle;

			float TeeAngle;
			if(TempVel.x > 0.0000001f)
				TeeAngle = -std::atan(TempVel.y / TempVel.x);
			else if(TempVel.x < 0.0000001f)
				TeeAngle = std::atan(TempVel.y / TempVel.x) + 2.0f * std::asin(1.0f);
			else if(TempVel.y > 0.0000001f)
				TeeAngle = std::asin(1.0f);
			else
				TeeAngle = std::asin(-1.0f);

			if(TeeAngle < 0)
				TeeAngle = 4.0f * std::asin(1.0f) + TeeAngle;

			const float TeeSpeed = std::sqrt(std::pow(TempVel.x, 2) + std::pow(TempVel.y, 2));
			const float DiffAngle = SpeederAngle - TeeAngle;
			float SpeedLeft = MaxSpeed / 5.0f - std::cos(DiffAngle) * TeeSpeed;
			if(absolute((int)SpeedLeft) > Force && SpeedLeft > 0.0000001f)
				TempVel += Direction * Force;
			else if(absolute((int)SpeedLeft) > Force)
				TempVel += Direction * -Force;
			else
				TempVel += Direction * SpeedLeft;
		}
		else
		{
			TempVel += Direction * Force;
		}

		m_Core.m_Vel = VelBefore + (ClampVel(MoveRestrictions, TempVel) - VelBefore) * SPEEDUP_FACTOR;
	}
	else if(Type == TILE_SPEED_BOOST)
	{
		constexpr float MaxSpeedScale = 5.0f;
		if(MaxSpeed == 0)
		{
			const float MaxRampSpeed = m_Core.m_Tuning.m_VelrampRange / (50.0f * std::log(std::max((float)m_Core.m_Tuning.m_VelrampCurvature, 1.01f)));
			MaxSpeed = (int)(std::max(MaxRampSpeed, m_Core.m_Tuning.m_VelrampStart / 50.0f) * MaxSpeedScale);
		}

		const float CurrentDirectionalSpeed = dot(Direction, m_Core.m_Vel);
		const float TempMaxSpeed = MaxSpeed / MaxSpeedScale;
		if(CurrentDirectionalSpeed + Force > TempMaxSpeed)
			TempVel += Direction * (TempMaxSpeed - CurrentDirectionalSpeed);
		else
			TempVel += Direction * Force;

		m_Core.m_Vel = VelBefore + (ClampVel(MoveRestrictions, TempVel) - VelBefore) * SPEEDUP_FACTOR;
	}
}

bool CBrainTeeEntity::TouchesDeathTile() const
{
	CCollision *pCollision = const_cast<CBrainTeeEntity *>(this)->Collision();
	const float Offset = CCharacterCore::PhysicalSize() / 3.0f;

	const auto IsDeath = [&](float X, float Y) {
		return pCollision->GetCollisionAt(X, Y) == TILE_DEATH ||
		       pCollision->GetFrontCollisionAt(X, Y) == TILE_DEATH;
	};

	return IsDeath(m_Pos.x + Offset, m_Pos.y - Offset) ||
	       IsDeath(m_Pos.x + Offset, m_Pos.y + Offset) ||
	       IsDeath(m_Pos.x - Offset, m_Pos.y - Offset) ||
	       IsDeath(m_Pos.x - Offset, m_Pos.y + Offset);
}

bool CBrainTeeEntity::BlockedByForeignBaseBlocker(vec2 Pos) const
{
	CGameContext *pGameServer = const_cast<CBrainTeeEntity *>(this)->GameServer();
	if(!pGameServer)
		return false;

	const char *pLogin = nullptr;
	if((m_State == EState::CLAIMED || m_State == EState::CARRIED) && m_CarrierClientId >= 0)
	{
		const SBrainTeeAccount *pAcc = pGameServer->BrainTeeManager()->Accounts()->GetByClient(m_CarrierClientId);
		if(pAcc)
			pLogin = pAcc->m_aLogin;
	}
	else if(m_aOwnerLogin[0])
		pLogin = m_aOwnerLogin;
	else if(m_aLastOwnerLogin[0])
		pLogin = m_aLastOwnerLogin;

	const float Offset = CCharacterCore::PhysicalSize() / 3.0f;
	const vec2 aPoints[] = {
		vec2(Pos.x + Offset, Pos.y - Offset),
		vec2(Pos.x + Offset, Pos.y + Offset),
		vec2(Pos.x - Offset, Pos.y - Offset),
		vec2(Pos.x - Offset, Pos.y + Offset)};

	for(const vec2 CheckPos : aPoints)
	{
		const int TileX = (int)(CheckPos.x / 32.0f);
		const int TileY = (int)(CheckPos.y / 32.0f);
		if(!BrainTeeTiles::IsBlockerTile(pGameServer->BrainTeeManager()->MapTileAt(TileX, TileY)))
			continue;

		const int BaseId = pGameServer->BrainTeeManager()->Bases()->BaseIdAt(CheckPos);
		if(BaseId < 0)
			return true;
		if(!pLogin || !pGameServer->BrainTeeManager()->Bases()->CanUseBase(BaseId, pLogin))
			return true;
	}
	return false;
}

bool CBrainTeeEntity::IsOnOwnBase() const
{
	if(m_State != EState::BASED || m_BaseId < 0 || !m_aOwnerLogin[0])
		return false;

	CGameContext *pGameServer = const_cast<CBrainTeeEntity *>(this)->GameServer();
	if(!pGameServer)
		return false;

	const int BaseId = pGameServer->BrainTeeManager()->Bases()->BaseIdAt(m_Pos);
	if(BaseId != m_BaseId)
		return false;

	return pGameServer->BrainTeeManager()->Bases()->IsOwner(BaseId, m_aOwnerLogin);
}

void CBrainTeeEntity::HandleDeathTiles()
{
	if(IsOnOwnBase() || !TouchesDeathTile())
		return;

	CGameContext *pGameServer = GameServer();
	if(pGameServer)
	{
		pGameServer->CreateDeath(m_Pos, -1);
		pGameServer->CreateSound(m_Pos, SOUND_PLAYER_DIE);
	}
	ScheduleDestroy();
}

void CBrainTeeEntity::ApplySpeedupTiles(const vec2 &PrevPos)
{
	const std::vector<int> vIndices = Collision()->GetMapIndices(PrevPos, m_Pos);
	if(!vIndices.empty())
	{
		for(const int Index : vIndices)
			ApplySpeedupTile(Index);
	}
	else
	{
		ApplySpeedupTile(Collision()->GetMapIndex(m_Pos));
	}
}

void CBrainTeeEntity::SettleOnGround()
{
	vec2 Pos = m_Pos;
	vec2 Vel = vec2(0.0f, 0.0f);
	for(int i = 0; i < 5; i++)
		Collision()->MoveBox(&Pos, &Vel, CCharacterCore::PhysicalSizeVec2(), vec2(0.0f, 0.0f));
	m_Pos = Pos;
	m_Core.m_Pos = Pos;
	m_Core.m_Vel = vec2(0.0f, 0.0f);
}

void CBrainTeeEntity::ReleaseFromStand()
{
	const vec2 Origin = m_Pos;
	const vec2 Size = CCharacterCore::PhysicalSizeVec2();
	const float aOffsets[] = {0.0f, -32.0f, 32.0f, -64.0f, 64.0f};

	vec2 BestPos = Origin;
	bool Found = !Collision()->TestBox(Origin, Size);

	for(const float Offset : aOffsets)
	{
		if(Found)
			break;

		const vec2 Pos = vec2(Origin.x + Offset, Origin.y);
		if(!Collision()->TestBox(Pos, Size))
		{
			BestPos = Pos;
			Found = true;
			break;
		}

		vec2 AirPos;
		if(GetNearestAirPos(Pos, Pos + vec2(0.0f, -32.0f), &AirPos) && !Collision()->TestBox(AirPos, Size))
		{
			BestPos = AirPos;
			Found = true;
			break;
		}
	}

	if(!Found)
	{
		vec2 AirPos;
		if(GetNearestAirPos(Origin, Origin + vec2(0.0f, -32.0f), &AirPos))
			BestPos = AirPos;
	}

	m_Pos = BestPos;
	m_Core.m_Pos = BestPos;
	m_Core.m_Vel = vec2(0.0f, 0.0f);
	SettleOnGround();
}

bool CBrainTeeEntity::CanBeHitBy(int ClientId)
{
	if(ClientId < 0 || ClientId >= SERVER_MAX_CLIENTS)
		return false;
	if(GameServer()->BrainTeeManager()->Accounts()->IsVanished(ClientId))
		return false;
	if(m_State == EState::CARRIED)
		return false;
	if(m_State == EState::CLAIMED)
		return ClientId == m_CarrierClientId;
	return true;
}

bool CBrainTeeEntity::CanReceiveWeaponImpulse() const
{
	return m_State == EState::FREE || m_State == EState::ABANDONED || m_State == EState::CLAIMED;
}

void CBrainTeeEntity::AddVelocity(vec2 Force)
{
	if(!CanReceiveWeaponImpulse())
		return;

	const int MoveRestrictions = Collision()->GetMoveRestrictions(m_Pos);
	m_Core.m_Vel = ClampVel(MoveRestrictions, m_Core.m_Vel + Force);
}

void CBrainTeeEntity::SetRawVelocity(vec2 Vel)
{
	if(!CanReceiveWeaponImpulse())
		return;

	const int MoveRestrictions = Collision()->GetMoveRestrictions(m_Pos);
	m_Core.m_Vel = ClampVel(MoveRestrictions, Vel);
}

void CBrainTeeEntity::ApplyShotgunImpulse(vec2 FromPos, float Strength)
{
	if(!CanReceiveWeaponImpulse())
		return;

	if(FromPos != m_Pos)
		AddVelocity(normalize(FromPos - m_Pos) * Strength);
}

void CBrainTeeEntity::RegisterHammerHit(int CurrentTick)
{
	const int WindowTicks = HAMMER_HIT_WINDOW_SECONDS * (GameServer() ? GameServer()->Server()->TickSpeed() : 50);
	if(m_LastHammerTick >= 0 && CurrentTick - m_LastHammerTick > WindowTicks)
		m_HammerHits = 0;
	m_HammerHits++;
	m_LastHammerTick = CurrentTick;
}

void CBrainTeeEntity::ResetHammerHits()
{
	m_HammerHits = 0;
	m_LastHammerTick = -1;
}

void CBrainTeeEntity::RegisterUnpinHit(int CurrentTick)
{
	const int WindowTicks = UNPIN_HIT_WINDOW_SECONDS * (GameServer() ? GameServer()->Server()->TickSpeed() : 50);
	if(m_LastUnpinHammerTick >= 0 && CurrentTick - m_LastUnpinHammerTick >= WindowTicks)
		ResetUnpinHits();
	if(m_UnpinHammerHits == 0)
		m_LastUnpinHammerTick = CurrentTick;
	m_UnpinHammerHits++;
}

void CBrainTeeEntity::ResetUnpinHits()
{
	m_UnpinHammerHits = 0;
	m_LastUnpinHammerTick = -1;
}

bool CBrainTeeEntity::CanBeClaimedFromSpawner(int ClientId) const
{
	(void)ClientId;
	return m_State == EState::FREE || m_State == EState::ABANDONED;
}

void CBrainTeeEntity::SetBased(int BaseId, int SlotIndex, const char *pOwnerLogin, bool Purchased)
{
	m_State = EState::BASED;
	m_BaseId = BaseId;
	m_SlotIndex = SlotIndex;
	m_Purchased = Purchased;
	m_CarrierClientId = -1;
	m_ClaimedSolo = false;
	if(pOwnerLogin)
	{
		str_copy(m_aOwnerLogin, pOwnerLogin);
		str_copy(m_aLastOwnerLogin, pOwnerLogin);
	}
	else
	{
		m_aOwnerLogin[0] = '\0';
		m_aLastOwnerLogin[0] = '\0';
	}
	m_AbandonStartTick = -1;
	ResetHammerHits();
	ResetUnpinHits();
	UpdateTeam();
	UpdateInteractionFlags();
}

void CBrainTeeEntity::SetClaimed(int CarrierClientId, const char *pOwnerLogin, bool FromStand)
{
	m_State = EState::CLAIMED;
	m_CarrierClientId = CarrierClientId;
	m_BaseId = -1;
	m_SlotIndex = -1;
	if(pOwnerLogin && pOwnerLogin[0])
	{
		str_copy(m_aOwnerLogin, pOwnerLogin);
		if(FromStand)
			str_copy(m_aLastOwnerLogin, pOwnerLogin);
	}
	else
		m_aOwnerLogin[0] = '\0';
	m_AbandonStartTick = -1;
	m_ClaimFreezeStartTick = -1;
	m_ClaimedSolo = false;
	ResetHammerHits();
	ResetUnpinHits();
	UpdateTeam();
	UpdateInteractionFlags();
	if(FromStand)
	{
		ReleaseFromStand();
		if(GameServer())
		{
			const int TickSpeed = GameServer()->Server()->TickSpeed();
			m_SellImmuneUntilTick = GameServer()->Server()->Tick() + UNPIN_PLACE_SECONDS * TickSpeed;
		}
	}
	else
		SettleOnGround();
}

void CBrainTeeEntity::SetClaimedSolo(bool Solo)
{
	m_ClaimedSolo = Solo;
	UpdateInteractionFlags();
}

void CBrainTeeEntity::SetCarried(int CarrierClientId)
{
	m_State = EState::CARRIED;
	m_CarrierClientId = CarrierClientId;
	m_ClaimedSolo = false;
	ResetHammerHits();
	ResetUnpinHits();
	UpdateTeam();
	UpdateInteractionFlags();
}

void CBrainTeeEntity::SetFree()
{
	m_State = EState::FREE;
	m_BaseId = -1;
	m_SlotIndex = -1;
	m_aOwnerLogin[0] = '\0';
	m_aLastOwnerLogin[0] = '\0';
	m_CarrierClientId = -1;
	m_ClaimedSolo = false;
	m_AbandonStartTick = -1;
	m_SpawnTick = GameServer() ? GameServer()->Server()->Tick() : 0;
	ResetHammerHits();
	ResetUnpinHits();
	UpdateTeam();
	UpdateInteractionFlags();
}

void CBrainTeeEntity::ReleaseToNeutral(int CurrentTick)
{
	m_CarrierClientId = -1;
	m_ClaimedSolo = false;
	m_ClaimFreezeStartTick = -1;
	Abandon(CurrentTick, EAbandonReason::CLAIM_RELEASED);
}

void CBrainTeeEntity::Abandon(int CurrentTick, EAbandonReason Reason)
{
	m_State = EState::ABANDONED;
	m_BaseId = -1;
	m_SlotIndex = -1;
	if(Reason == EAbandonReason::CLAIM_RELEASED)
		m_aOwnerLogin[0] = '\0';
	m_CarrierClientId = -1;
	m_ClaimedSolo = false;
	m_AbandonStartTick = CurrentTick;
	m_AbandonReason = Reason;
	ResetHammerHits();
	ResetUnpinHits();
	UpdateTeam();
	UpdateInteractionFlags();
}

void CBrainTeeEntity::AddStoredIncome(int Amount)
{
	if(Amount > 0)
		m_StoredBalance += Amount;
}

void CBrainTeeEntity::AddStoredIncomeTenths(int AmountTenths)
{
	if(AmountTenths <= 0)
		return;
	const int TotalTenths = m_IncomeTenthsRemainder + AmountTenths;
	m_StoredBalance += TotalTenths / 10;
	m_IncomeTenthsRemainder = TotalTenths % 10;
}

int CBrainTeeEntity::TakeStoredBalance()
{
	const int Amount = m_StoredBalance;
	m_StoredBalance = 0;
	return Amount;
}

int CBrainTeeEntity::TakeStoredBalanceAmount(int MaxAmount)
{
	if(MaxAmount <= 0 || m_StoredBalance <= 0)
		return 0;
	const int Amount = std::min(m_StoredBalance, MaxAmount);
	m_StoredBalance -= Amount;
	return Amount;
}

void CBrainTeeEntity::SetUnpinReady(int CurrentTick)
{
	m_UnpinReadyTick = CurrentTick + UNPIN_PLACE_SECONDS * (GameServer() ? GameServer()->Server()->TickSpeed() : 50);
}

void CBrainTeeEntity::ClearUnpinReady()
{
	m_UnpinReadyTick = -1;
}

void CBrainTeeEntity::Reset()
{
	Destroy();
}

void CBrainTeeEntity::Tick()
{
	if(m_UnpinHammerHits > 0 && m_LastUnpinHammerTick >= 0)
	{
		const int WindowTicks = UNPIN_HIT_WINDOW_SECONDS * (GameServer() ? GameServer()->Server()->TickSpeed() : 50);
		if((GameServer() ? GameServer()->Server()->Tick() : 0) - m_LastUnpinHammerTick >= WindowTicks)
			ResetUnpinHits();
	}

	if(m_State == EState::BASED || m_State == EState::CARRIED)
	{
		m_Core.m_Vel = vec2(0, 0);
		if(m_State == EState::BASED)
			HandleDeathTiles();
		return;
	}

	UpdateFromMap();

	CNetObj_PlayerInput Input = {};
	m_Core.m_Input = Input;
	m_Core.m_Jumped &= ~2;
	m_Core.m_JumpedTotal = 0;

	if(g_Config.m_SvNoWeakHook)
		m_Core.TickDeferred();

	m_Core.Tick(true, !g_Config.m_SvNoWeakHook);
}

void CBrainTeeEntity::TickDeferred()
{
	if(m_State == EState::BASED || m_State == EState::CARRIED)
		return;

	const vec2 PrevPos = m_Pos;
	m_Core.Move();
	m_Core.Quantize();
	if(BlockedByForeignBaseBlocker(m_Core.m_Pos))
	{
		m_Core.m_Pos = PrevPos;
		m_Core.m_Vel = vec2(0, 0);
	}
	m_Pos = m_Core.m_Pos;

	ApplySpeedupTiles(PrevPos);
	HandleDeathTiles();
}

void CBrainTeeEntity::Snap(int SnappingClient)
{
	if(m_MarkedForDestroy)
		return;

	if(m_State == EState::CARRIED)
		return;
	if(BrainTeeOutsideSnapDistance(GameServer(), SnappingClient, m_Pos))
		return;

	// Keep BrainTee snapshots bounded even when /showall is enabled. The
	// command intentionally disables normal distance clipping for players, but
	// sending every virtual BrainTee can exhaust the snapshot item budget and
	// leave clients with names/effects but no character object.
	if(SnappingClient != SERVER_DEMO_CLIENT && GameServer()->m_apPlayers[SnappingClient])
	{
		const CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];
		const vec2 ViewPos = pSnapPlayer->m_ViewPos;
		const vec2 ShowDistance = pSnapPlayer->m_ShowDistance;
		if(absolute(ViewPos.x - m_Pos.x) > ShowDistance.x || absolute(ViewPos.y - m_Pos.y) > ShowDistance.y)
			return;
	}

	// BrainTees are represented as virtual clients. The regular entity snapshot ID
	// is unrelated to the client ID and can grow beyond MAX_CLIENTS after enough
	// entities have been created. Using it here made later BrainTees invisible.
	const int SnapId = m_VirtualClientId;
	if(SnapId < 0 || SnapId >= MAX_CLIENTS)
		return;
	if(!Server()->ClientSlotEmpty(SnapId))
		return;

	CNetObj_ClientInfo ClientInfo = {};
	char aClan[MAX_CLAN_LENGTH];
	BrainTeeFormatClan(aClan, sizeof(aClan), m_Definition.m_Rarity, EffectiveCost(), EffectiveIncome());
	SnapSafeStrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), m_Definition.m_aName);
	SnapSafeStrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), aClan);
	SnapSafeStrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), m_Definition.m_aSkin);
	ClientInfo.m_Country = 0;
	        auto Brighten = [](int Color) {
	                const int R = std::min(255, ((Color >> 16) & 255) + 48);
	                const int G = std::min(255, ((Color >> 8) & 255) + 48);
	                const int B = std::min(255, (Color & 255) + 48);
	                return (R << 16) | (G << 8) | B;
	        };
	        const bool HoveredForClient = GameServer()->BrainTeeManager() && GameServer()->BrainTeeManager()->HoverTarget(SnappingClient) == this;
	ClientInfo.m_UseCustomColor = m_Mutation != EBrainTeeMutation::NONE ? 1 : m_Definition.m_UseCustomColor;
	ClientInfo.m_ColorBody = HoveredForClient ? Brighten(MutationColor(0, false)) : MutationColor(0, false);
	ClientInfo.m_ColorFeet = HoveredForClient ? Brighten(MutationColor(0, true)) : MutationColor(0, true);
	Server()->SnapNewItem(SnapId, ClientInfo);

	CNetObj_PlayerInfo PlayerInfo = {};
	PlayerInfo.m_ClientId = SnapId;
	PlayerInfo.m_Team = TEAM_BLUE;
	PlayerInfo.m_Score = -1;
	PlayerInfo.m_Latency = 0;
	PlayerInfo.m_Local = 0;
	Server()->SnapNewItem(SnapId, PlayerInfo);

	CNetObj_Character Character = {};
	m_Core.Write(&Character);
	Character.m_Tick = Server()->Tick();
	Character.m_Emote = EMOTE_NORMAL;
	Character.m_AttackTick = 0;
	Character.m_Direction = 0;
	Character.m_Weapon = -1;
	Character.m_AmmoCount = 0;
	Character.m_Health = 10;
	Character.m_Armor = 0;
	Character.m_PlayerFlags = 0;
	Server()->SnapNewItem(SnapId, Character);

	CNetObj_DDNetCharacter DDNetCharacter = {};
	DDNetCharacter.m_Flags = 0;
	if(m_Core.m_Solo || (m_State == EState::CLAIMED && m_CarrierClientId >= 0 && SnappingClient != m_CarrierClientId))
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SOLO;
	if(m_Core.m_CollisionDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_COLLISION_DISABLED;
	DDNetCharacter.m_FreezeEnd = 0;
	DDNetCharacter.m_Jumps = 0;
	DDNetCharacter.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;
	Server()->SnapNewItem(SnapId, DDNetCharacter);

	if(m_State == EState::CLAIMED && m_CarrierClientId >= 0)
	{
		const CCharacter *pOwner = GameServer()->GetPlayerChar(m_CarrierClientId);
		if(pOwner)
		{
			const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
			GameServer()->SnapLaserObject(
				CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient),
				SnapId, pOwner->m_Pos, m_Pos, Server()->Tick(), m_CarrierClientId, LASERTYPE_GUN, 0, -1);
		}
	}
}
