/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "spider_companion.h"

#include "character.h"
#include "heli_rocket.h"
#include "../player.h"

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/mapitems.h>
#include <game/server/braintee/braintee_manager.h>
#include <game/server/gamecontext.h>

#include <algorithm>
#include <cmath>

namespace SpiderCompanion
{
static constexpr float HELI_SCALE = 2.0f;
static constexpr float HOVER_HEIGHT = 44.0f;
static constexpr float HOVER_SIDE = 34.0f;
static constexpr float HELI_MOVE_SPEED = 9.0f;
static constexpr int CHARGE_SECONDS = 3;
static constexpr int COOLDOWN_SECONDS = 30;
}

CSpiderCompanion::CSpiderCompanion(CGameWorld *pGameWorld, int OwnerId, vec2 StartPos) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_LASER, false, StartPos),
	m_OwnerId(OwnerId)
{
	for(auto &SnapId : m_aSnapIds)
		SnapId = Server()->SnapNewId();
	m_GrenadeSnapId = Server()->SnapNewId();
	GameWorld()->InsertEntity(this);
}

CSpiderCompanion::~CSpiderCompanion()
{
	for(const auto &SnapId : m_aSnapIds)
	{
		if(SnapId.has_value())
			Server()->SnapFreeId(SnapId.value());
	}
	if(m_GrenadeSnapId.has_value())
		Server()->SnapFreeId(m_GrenadeSnapId.value());
}

void CSpiderCompanion::Reset()
{
	m_MarkedForDestroy = true;
}

CCharacter *CSpiderCompanion::OwnerChar()
{
	return GameServer()->GetPlayerChar(m_OwnerId);
}

CCharacter *CSpiderCompanion::FindAttackTarget(CCharacter *pOwner)
{
	const float Radius = TARGET_RADIUS_BLOCKS * 32.0f;
	CCharacter *pBest = nullptr;
	float BestDist = Radius;
	for(CCharacter *pChr = (CCharacter *)GameWorld()->FindFirst(CGameWorld::ENTTYPE_CHARACTER); pChr; pChr = (CCharacter *)pChr->TypeNext())
	{
		if(pChr == pOwner || !pChr->IsAlive())
			continue;
		if(!pChr->CanCollide(m_OwnerId))
			continue;
		const float Dist = distance(pOwner->m_Pos, pChr->m_Pos);
		if(Dist <= BestDist)
		{
			BestDist = Dist;
			pBest = pChr;
		}
	}
	return pBest;
}

CCharacter *CSpiderCompanion::CurrentTargetChar()
{
	CCharacter *pTarget = GameServer()->GetPlayerChar(m_TargetId);
	if(!pTarget || !pTarget->IsAlive() || pTarget->m_SpawnTick != m_TargetSpawnTick)
		return nullptr;
	return pTarget;
}

void CSpiderCompanion::ClearAttackTarget()
{
	m_TargetId = -1;
	m_TargetSpawnTick = -1;
	m_ChargeStartTick = -1;
}

void CSpiderCompanion::StartCharge(CCharacter *pTarget)
{
	if(!pTarget)
		return;
	m_TargetId = pTarget->GetPlayer()->GetCid();
	m_TargetSpawnTick = pTarget->m_SpawnTick;
	m_ChargeStartTick = Server()->Tick();
}

bool CSpiderCompanion::IsRocketOnCooldown() const
{
	if(const_cast<CSpiderCompanion *>(this)->GameServer()->BrainTeeManager()->AdminCustomWeaponCooldownDisabled(m_OwnerId))
		return false;
	return m_RocketCooldownUntilTick >= 0 && const_cast<CSpiderCompanion *>(this)->Server()->Tick() < m_RocketCooldownUntilTick;
}

void CSpiderCompanion::ResetRocketCooldown()
{
	m_RocketCooldownUntilTick = -1;
	m_ChargeStartTick = -1;
}

bool CSpiderCompanion::IsChargingRocket() const
{
	return m_ChargeStartTick >= 0;
}

void CSpiderCompanion::UpdatePosition(vec2 HoverTarget)
{
	const vec2 Delta = HoverTarget - m_Pos;
	const float Len = length(Delta);
	if(Len > 0.001f)
		m_Pos += normalize(Delta) * std::min(SpiderCompanion::HELI_MOVE_SPEED, Len);
}

void CSpiderCompanion::Tick()
{
	CCharacter *pOwner = OwnerChar();
	if(!pOwner || !pOwner->IsAlive())
	{
		Reset();
		return;
	}

	if(pOwner->Core()->m_Vel.x > 0.5f)
		m_Facing = 1;
	else if(pOwner->Core()->m_Vel.x < -0.5f)
		m_Facing = -1;

	CCharacter *pTarget = CurrentTargetChar();
	if(!pTarget && IsChargingRocket())
		ClearAttackTarget();
	if(!pTarget && !IsRocketOnCooldown())
	{
		pTarget = FindAttackTarget(pOwner);
		if(pTarget)
			StartCharge(pTarget);
	}

	vec2 HoverTarget = pOwner->m_Pos + vec2((m_Facing >= 0 ? 1.0f : -1.0f) * SpiderCompanion::HOVER_SIDE, -SpiderCompanion::HOVER_HEIGHT);
	if(pTarget)
	{
		const vec2 Halfway = pOwner->m_Pos + (pTarget->m_Pos - pOwner->m_Pos) * 0.5f;
		HoverTarget = Halfway + vec2(0.0f, -22.0f);
	}

	UpdatePosition(HoverTarget);
	if(pTarget && IsChargingRocket())
	{
		const int ChargeTicks = SpiderCompanion::CHARGE_SECONDS * Server()->TickSpeed();
		if(Server()->Tick() - m_ChargeStartTick >= ChargeTicks)
		{
			vec2 Delta = (pTarget->m_Pos + pTarget->Core()->m_Vel * 6.0f) - m_Pos;
			vec2 Dir = length(Delta) > 0.001f ? normalize(Delta) : vec2((float)m_Facing, 0.0f);
			new CHeliRocket(&GameServer()->m_World, m_OwnerId, pTarget->GetPlayer()->GetCid(), pTarget->m_SpawnTick, m_Pos, Dir * 10.0f);
			GameServer()->CreateSound(m_Pos, SOUND_GRENADE_FIRE, CClientMask().set());
			if(!GameServer()->BrainTeeManager()->AdminCustomWeaponCooldownDisabled(m_OwnerId))
				m_RocketCooldownUntilTick = Server()->Tick() + SpiderCompanion::COOLDOWN_SECONDS * Server()->TickSpeed();
			ClearAttackTarget();
		}
	}
	m_RotorPhase += 0.5f;
}

void CSpiderCompanion::TickPaused()
{
	// no-op
}

void CSpiderCompanion::BuildHeliPose(std::array<SSegment, MAX_SEGMENTS> &aSegments, int &NumSegments)
{
	NumSegments = 0;
	const float Scale = SpiderCompanion::HELI_SCALE;
	const vec2 Center = m_Pos;
	const float Facing = (float)m_Facing;
	const float RotorAnim = 0.55f + 0.45f * std::sin(m_RotorPhase);
	const float RotorHalfWidth = (9.0f + 7.0f * RotorAnim) * Scale;
	const float RotorTilt = 1.5f * std::sin(m_RotorPhase * 0.6f) * Scale;

	const vec2 Nose = Center + vec2(Facing * 13.0f * Scale, -1.0f * Scale);
	const vec2 BodyFrontTop = Center + vec2(Facing * 5.0f * Scale, -6.0f * Scale);
	const vec2 BodyBackTop = Center + vec2(-Facing * 6.0f * Scale, -5.0f * Scale);
	const vec2 BodyBackBottom = Center + vec2(-Facing * 8.0f * Scale, 4.0f * Scale);
	const vec2 BodyFrontBottom = Center + vec2(Facing * 6.0f * Scale, 5.0f * Scale);
	const vec2 TailStart = Center + vec2(-Facing * 10.0f * Scale, -1.0f * Scale);
	const vec2 TailEnd = Center + vec2(-Facing * 20.0f * Scale, -2.0f * Scale);
	const vec2 TailFin = TailEnd + vec2(-Facing * 1.0f * Scale, -6.0f * Scale);
	const vec2 SkidLeft = Center + vec2(-8.0f * Scale, 10.0f * Scale);
	const vec2 SkidRight = Center + vec2(8.0f * Scale, 10.0f * Scale);
	const vec2 SkidSupportLeft = Center + vec2(-5.0f * Scale, 4.0f * Scale);
	const vec2 SkidSupportRight = Center + vec2(4.0f * Scale, 4.0f * Scale);
	const vec2 RotorBase = Center + vec2(-1.0f * Facing * Scale, -10.0f * Scale);
	const vec2 RotorTop = RotorBase + vec2(0.0f, -4.0f * Scale);
	const vec2 RotorLeft = RotorTop + vec2(-RotorHalfWidth, -RotorTilt);
	const vec2 RotorRight = RotorTop + vec2(RotorHalfWidth, RotorTilt);

	aSegments[NumSegments++] = {BodyBackTop, BodyFrontTop};
	aSegments[NumSegments++] = {BodyFrontTop, Nose};
	aSegments[NumSegments++] = {Nose, BodyFrontBottom};
	aSegments[NumSegments++] = {BodyFrontBottom, BodyBackBottom};
	aSegments[NumSegments++] = {BodyBackBottom, BodyBackTop};
	aSegments[NumSegments++] = {TailStart, TailEnd};
	aSegments[NumSegments++] = {TailEnd, TailFin};
	aSegments[NumSegments++] = {SkidLeft, SkidRight};
	aSegments[NumSegments++] = {SkidSupportLeft, SkidLeft};
	aSegments[NumSegments++] = {SkidSupportRight, SkidRight};
	aSegments[NumSegments++] = {RotorBase, RotorTop};
	aSegments[NumSegments++] = {RotorLeft, RotorRight};
}

void CSpiderCompanion::Snap(int SnappingClient)
{
	CCharacter *pOwner = OwnerChar();
	if(!pOwner || !pOwner->IsAlive())
		return;

	std::array<SSegment, MAX_SEGMENTS> aSegments{};
	int NumSegments = 0;
	BuildHeliPose(aSegments, NumSegments);
	if(NumSegments <= 0)
		return;

	const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	const CSnapContext Context(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient);
	for(int i = 0; i < NumSegments; i++)
	{
		if(!m_aSnapIds[i].has_value())
			continue;
		if(NetworkClippedLine(SnappingClient, aSegments[i].m_From, aSegments[i].m_To))
			continue;
		GameServer()->SnapLaserObject(Context, m_aSnapIds[i].value(), aSegments[i].m_To, aSegments[i].m_From,
			Server()->Tick(), m_OwnerId, LASERTYPE_GUN, 0, -1);
	}

	if(IsChargingRocket() && m_GrenadeSnapId.has_value())
	{
		CNetObj_Projectile Projectile = {};
		const vec2 HeldPos = m_Pos + vec2((float)m_Facing * 10.0f, 2.0f);
		Projectile.m_X = round_to_int(HeldPos.x);
		Projectile.m_Y = round_to_int(HeldPos.y);
		Projectile.m_VelX = 0;
		Projectile.m_VelY = 0;
		Projectile.m_StartTick = Server()->Tick();
		Projectile.m_Type = WEAPON_GRENADE;
		Server()->SnapNewItem(m_GrenadeSnapId.value(), Projectile);
	}
}
