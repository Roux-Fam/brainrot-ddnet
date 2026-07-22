/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "heli_rocket.h"

#include "character.h"

#include <generated/protocol.h>

#include <game/server/gamecontext.h>

#include <cmath>

namespace HeliRocket
{
static constexpr float MAX_TARGET_DISTANCE = 64.0f * 32.0f;
static constexpr float HIT_RADIUS = 10.0f;
static constexpr float MAX_SPEED = 11.5f;
static constexpr float MIN_SPEED = 5.5f;
static constexpr float ACCELERATION = 0.35f;
static constexpr float WOBBLE_STRENGTH = 0.22f;
static constexpr float LEAD_FACTOR = 8.0f;
static constexpr int SLOW_SECONDS = 5;
static constexpr float CLOSE_DODGE_RADIUS = 7.0f * 32.0f;
static constexpr float LOOP_TRIGGER_CHANCE = 0.012f;
static constexpr int LOOP_DURATION_TICKS = 18;
static constexpr int LOOP_TRIGGER_DENOMINATOR = 83;
}

CHeliRocket::CHeliRocket(CGameWorld *pGameWorld, int OwnerId, int TargetId, int TargetSpawnTick, vec2 Pos, vec2 InitialVelocity) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_PROJECTILE, true, Pos),
	m_OwnerId(OwnerId),
	m_TargetId(TargetId),
	m_TargetSpawnTick(TargetSpawnTick),
	m_Vel(InitialVelocity)
{
	for(auto &SnapId : m_aTrailSnapIds)
		SnapId = Server()->SnapNewId();
	for(auto &SnapId : m_aRocketLaserSnapIds)
		SnapId = Server()->SnapNewId();
	PushTrailPoint(Pos);
	GameWorld()->InsertEntity(this);
}

CHeliRocket::~CHeliRocket()
{
	for(const auto &SnapId : m_aTrailSnapIds)
	{
		if(SnapId.has_value())
			Server()->SnapFreeId(SnapId.value());
	}
	for(const auto &SnapId : m_aRocketLaserSnapIds)
	{
		if(SnapId.has_value())
			Server()->SnapFreeId(SnapId.value());
	}
}

void CHeliRocket::Reset()
{
	m_MarkedForDestroy = true;
}

CCharacter *CHeliRocket::OwnerChar()
{
	return GameServer()->GetPlayerChar(m_OwnerId);
}

CCharacter *CHeliRocket::TargetChar()
{
	return GameServer()->GetPlayerChar(m_TargetId);
}

void CHeliRocket::Explode(CCharacter *pHit, vec2 Pos)
{
	GameServer()->CreateExplosion(Pos, m_OwnerId, WEAPON_GRENADE, false, pHit ? pHit->Team() : -1, CClientMask().set());
	GameServer()->CreateSound(Pos, SOUND_GRENADE_EXPLODE, CClientMask().set());
	if(pHit && pHit->IsAlive())
		pHit->ApplySlowEffect(HeliRocket::SLOW_SECONDS);
	m_MarkedForDestroy = true;
}

void CHeliRocket::PushTrailPoint(vec2 Pos)
{
	m_aTrailPositions[m_TrailHead] = Pos;
	m_TrailHead = (m_TrailHead + 1) % TRAIL_HISTORY_POINTS;
	m_TrailCount = std::min(m_TrailCount + 1, TRAIL_HISTORY_POINTS);
}

void CHeliRocket::SnapTrailPoint(int SnappingClient, int SnapId, const vec2 &Pos)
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
			Server()->SnapNewItem(SnapId, Projectile);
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

void CHeliRocket::SnapLaserSegment(int SnappingClient, int SnapId, vec2 From, vec2 To)
{
	if(NetworkClippedLine(SnappingClient, From, To))
		return;
	const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Context(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient);
	GameServer()->SnapLaserObject(Context, SnapId, To, From, Server()->Tick(), m_OwnerId, LASERTYPE_GUN, 0, -1);
}

void CHeliRocket::Tick()
{
	CCharacter *pOwner = OwnerChar();
	CCharacter *pTarget = TargetChar();
	if(!pOwner || !pOwner->IsAlive() || !pTarget || !pTarget->IsAlive() || pTarget->m_SpawnTick != m_TargetSpawnTick)
	{
		m_MarkedForDestroy = true;
		return;
	}

	if(distance(m_Pos, pTarget->m_Pos) > HeliRocket::MAX_TARGET_DISTANCE)
	{
		m_MarkedForDestroy = true;
		return;
	}
	if(m_DistanceTravelled >= HeliRocket::MAX_TARGET_DISTANCE)
	{
		m_MarkedForDestroy = true;
		return;
	}

	vec2 PredictedTargetPos = pTarget->m_Pos + pTarget->Core()->m_Vel * HeliRocket::LEAD_FACTOR;
	vec2 DesiredDir = normalize(PredictedTargetPos - m_Pos);
	if(length(DesiredDir) < 0.001f)
		DesiredDir = vec2(1.0f, 0.0f);

	const vec2 Perp(-DesiredDir.y, DesiredDir.x);
	m_WobblePhase += 0.4f;
	DesiredDir = normalize(DesiredDir + Perp * (std::sin(m_WobblePhase) * HeliRocket::WOBBLE_STRENGTH));
	if(m_LoopTicksRemaining <= 0 && Server()->Tick() % 5 == 0 && GameWorld()->m_Core.RandomOr0(HeliRocket::LOOP_TRIGGER_DENOMINATOR) == 0)
	{
		m_LoopTicksRemaining = HeliRocket::LOOP_DURATION_TICKS;
		m_LoopDirection = GameWorld()->m_Core.RandomOr0(2) == 0 ? -1 : 1;
	}
	if(m_LoopTicksRemaining > 0)
	{
		const float LoopProgress = 1.0f - (float)m_LoopTicksRemaining / (float)HeliRocket::LOOP_DURATION_TICKS;
		const float LoopAngle = LoopProgress * pi * 2.0f;
		DesiredDir = normalize(DesiredDir * 0.15f + Perp * (std::sin(LoopAngle) * 1.2f * (float)m_LoopDirection) - DesiredDir * (std::cos(LoopAngle) * 0.7f));
		m_LoopTicksRemaining--;
	}

	float Speed = length(m_Vel);
	if(Speed < HeliRocket::MIN_SPEED)
		Speed = HeliRocket::MIN_SPEED;
	const float TargetDistance = distance(m_Pos, pTarget->m_Pos);
	const vec2 CurrentDir = length(m_Vel) > 0.001f ? normalize(m_Vel) : DesiredDir;
	float HomingWeight = 0.18f;
	if(TargetDistance < HeliRocket::CLOSE_DODGE_RADIUS)
	{
		const float CloseFactor = std::clamp(TargetDistance / HeliRocket::CLOSE_DODGE_RADIUS, 0.15f, 1.0f);
		HomingWeight *= CloseFactor;
		Speed = std::max(HeliRocket::MIN_SPEED, Speed * (0.93f + 0.07f * CloseFactor));
	}
	vec2 NewDir = normalize(CurrentDir * (1.0f - HomingWeight) + DesiredDir * HomingWeight);
	if(length(NewDir) < 0.001f)
		NewDir = DesiredDir;
	Speed = std::min(HeliRocket::MAX_SPEED, Speed + HeliRocket::ACCELERATION);
	m_Vel = NewDir * Speed;

	const vec2 PrevPos = m_Pos;
	const vec2 NextPos = m_Pos + m_Vel;

	vec2 HitPos = NextPos;
	CCharacter *pHit = GameWorld()->IntersectCharacter(PrevPos, NextPos, HeliRocket::HIT_RADIUS, HitPos, pOwner, m_OwnerId);
	if(pHit)
	{
		Explode(pHit, HitPos);
		return;
	}

	if(GameLayerClipped(NextPos))
	{
		m_MarkedForDestroy = true;
		return;
	}

	m_Pos = NextPos;
	m_DistanceTravelled += distance(PrevPos, NextPos);
	PushTrailPoint(m_Pos);
}

void CHeliRocket::TickPaused()
{
}

void CHeliRocket::Snap(int SnappingClient)
{
	if(NetworkClipped(SnappingClient, m_Pos) || !GetId().has_value())
		return;

	vec2 Forward = length(m_Vel) > 0.001f ? normalize(m_Vel) : vec2(1.0f, 0.0f);
	vec2 Perp(-Forward.y, Forward.x);

	const vec2 NoseTip = m_Pos + Forward * 11.5f;
	const vec2 NoseBase = m_Pos + Forward * 5.0f;
	const vec2 CoreFront = m_Pos + Forward * 1.5f;
	const vec2 CoreBack = m_Pos - Forward * 4.0f;
	const vec2 Tail = m_Pos - Forward * 9.5f;
	const vec2 WingA = m_Pos + Perp * 4.0f - Forward * 1.0f;
	const vec2 WingB = m_Pos - Perp * 4.0f - Forward * 1.0f;
	const vec2 FinA = m_Pos + Perp * 2.0f - Forward * 5.5f;
	const vec2 FinB = m_Pos - Perp * 2.0f - Forward * 5.5f;
	const vec2 Flame = m_Pos - Forward * 13.0f;

	const std::pair<vec2, vec2> aSegments[ROCKET_LASER_SEGMENTS] = {
		{NoseTip, NoseBase},
		{NoseBase, Tail},
		{WingA, WingB},
		{NoseBase, WingA},
		{NoseBase, WingB},
		{CoreBack, FinA},
		{CoreBack, FinB},
		{Tail, Flame}
	};
	for(int i = 0; i < ROCKET_LASER_SEGMENTS; i++)
	{
		if(!m_aRocketLaserSnapIds[i].has_value())
			continue;
		SnapLaserSegment(SnappingClient, m_aRocketLaserSnapIds[i].value(), aSegments[i].first, aSegments[i].second);
	}

	int SnapIndex = 0;

	for(int i = 0; i < m_TrailCount && SnapIndex < TRAIL_SNAP_POINTS; i++)
	{
		const int Index = (m_TrailHead - 1 - i + TRAIL_HISTORY_POINTS) % TRAIL_HISTORY_POINTS;
		const vec2 Pos = m_aTrailPositions[Index];
		if(NetworkClipped(SnappingClient, Pos))
			continue;

		vec2 Dir = vec2(1.0f, 0.0f);
		if(i + 1 < m_TrailCount)
		{
			const int PrevIndex = (m_TrailHead - 2 - i + TRAIL_HISTORY_POINTS) % TRAIL_HISTORY_POINTS;
			const vec2 Delta = Pos - m_aTrailPositions[PrevIndex];
			if(length(Delta) > 0.001f)
				Dir = normalize(Delta);
		}
		else if(length(m_Vel) > 0.001f)
			Dir = normalize(m_Vel);
		const vec2 Perp(-Dir.y, Dir.x);
		const float Age = (float)i / std::max(1, m_TrailCount - 1);
		const float Spread = 1.5f + (1.0f - Age) * 5.5f;
		const float BackOffset = 3.0f + (1.0f - Age) * 4.0f;
		const float Phase = m_WobblePhase * 0.7f + i * 0.9f;
		const float ChaosA = std::sin(Phase) * Spread;
		const float ChaosB = std::cos(Phase * 1.37f) * Spread * 0.85f;
		const float ChaosC = std::sin(Phase * 1.91f + 1.3f) * Spread * 0.4f;
		const vec2 SmokeCenter = Pos - Dir * BackOffset;

		if(m_aTrailSnapIds[SnapIndex].has_value())
			SnapTrailPoint(SnappingClient, m_aTrailSnapIds[SnapIndex].value(), SmokeCenter);
		SnapIndex++;

		if(i < m_TrailCount - 1 && SnapIndex < TRAIL_SNAP_POINTS)
		{
			const vec2 SideA = SmokeCenter + Perp * ChaosA;
			if(m_aTrailSnapIds[SnapIndex].has_value() && !NetworkClipped(SnappingClient, SideA))
				SnapTrailPoint(SnappingClient, m_aTrailSnapIds[SnapIndex].value(), SideA);
			SnapIndex++;
		}
		if(i < m_TrailCount - 1 && SnapIndex < TRAIL_SNAP_POINTS)
		{
			const vec2 SideB = SmokeCenter - Perp * ChaosB;
			if(m_aTrailSnapIds[SnapIndex].has_value() && !NetworkClipped(SnappingClient, SideB))
				SnapTrailPoint(SnappingClient, m_aTrailSnapIds[SnapIndex].value(), SideB);
			SnapIndex++;
		}
		if(i < 3 && SnapIndex < TRAIL_SNAP_POINTS)
		{
			const vec2 Puff = SmokeCenter + Perp * ChaosC - Dir * ((float)(i + 1) * 1.5f);
			if(m_aTrailSnapIds[SnapIndex].has_value() && !NetworkClipped(SnappingClient, Puff))
				SnapTrailPoint(SnappingClient, m_aTrailSnapIds[SnapIndex].value(), Puff);
			SnapIndex++;
		}
	}
}
