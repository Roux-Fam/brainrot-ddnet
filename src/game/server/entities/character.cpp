/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "character.h"

#include "laser.h"
#include "pickup.h"
#include "projectile.h"
#include "spider_companion.h"

#include <antibot/antibot_data.h>

#include <base/log.h>
#include <base/time.h>

#include <engine/antibot.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>
#include <generated/server_data.h>

#include <game/mapitems.h>
#include <game/server/stealtee/core/debug.h>
#include <game/server/stealtee/core/stealtee.h>
#include <game/server/stealtee/gameplay/entity.h>
#include <game/server/stealtee/gameplay/tiles.h>
#include <game/server/gamecontext.h>
#include <game/server/gamecontroller.h>
#include <game/server/player.h>
#include <game/server/score.h>
#include <game/server/teams.h>
#include <game/server/vacuum_weapon.h>
#include <game/team_state.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

MACRO_ALLOC_POOL_ID_IMPL(CCharacter, MAX_CLIENTS)

namespace GorgoneWeapon
{
static constexpr int FREEZE_SECONDS = 7;
static constexpr int EXPAND_SECONDS = 3;
static constexpr int COOLDOWN_SECONDS = 30;
static constexpr float MAX_RADIUS = 260.0f;
static constexpr float START_RADIUS = 24.0f;
static constexpr float RING_THICKNESS = 28.0f;
static constexpr int VISUAL_SEGMENTS = 16;
}

namespace SwapHammerWeapon
{
static constexpr float RANGE = 32.0f * 16.0f;
static constexpr float MARKER_RADIUS = 42.0f;
static constexpr int COOLDOWN_SECONDS = 20;
}

namespace BurbulatorWeapon
{
static constexpr int COOLDOWN_SECONDS = 13;
static constexpr float BASE_LIFE_SECONDS = 2.0f;
static constexpr float BOUNCE_BONUS_SECONDS = 0.4f;
static constexpr int MAX_BOUNCES = 5;
static constexpr int MAX_VICTIMS = 4;
static constexpr float RADIUS = 56.0f;
static constexpr float COLLISION_RADIUS = 18.0f;
static constexpr float MAX_MOVE_STEP = 4.0f;
static constexpr float SPEED = 720.0f;
static constexpr int VISUAL_SEGMENTS = 12;
}

class CGorgoneWave : public CEntity
{
	std::array<std::optional<int>, GorgoneWeapon::VISUAL_SEGMENTS> m_aSnapIds{};
	int m_Owner = -1;
	int m_StartTick = 0;
	vec2 m_Center;

	float CurrentRadius() const
	{
		auto *pSelf = const_cast<CGorgoneWave *>(this);
		const int TickSpeed = pSelf->Server()->TickSpeed();
		const int Elapsed = std::max(0, pSelf->Server()->Tick() - m_StartTick);
		const float DurationTicks = (float)(GorgoneWeapon::EXPAND_SECONDS * TickSpeed);
		const float t = DurationTicks > 0.0f ? std::clamp(Elapsed / DurationTicks, 0.0f, 1.0f) : 1.0f;
		return mix(GorgoneWeapon::START_RADIUS, GorgoneWeapon::MAX_RADIUS, t);
	}

	bool CanFreezeTarget(CCharacter *pOwnerChr, CCharacter *pTarget)
	{
		if(!pTarget || !pTarget->IsAlive() || pTarget == pOwnerChr)
			return false;
		if(pOwnerChr && GameServer()->StealTeeManager()->Accounts()->IsVanished(pOwnerChr->GetPlayer()->GetCid()))
			return false;

		if(pTarget->m_FreezeTime > 0 || pTarget->Core()->m_DeepFrozen || pTarget->Core()->m_LiveFrozen || pTarget->Core()->m_IsInFreeze)
			return false;
		return true;
	}

public:
	CGorgoneWave(CGameWorld *pWorld, vec2 Center, int Owner) :
		CEntity(pWorld, CGameWorld::ENTTYPE_LASER, false, Center),
		m_Owner(Owner),
		m_StartTick(Server()->Tick()),
		m_Center(Center)
	{
		for(auto &SnapId : m_aSnapIds)
			SnapId = Server()->SnapNewId();
		GameWorld()->InsertEntity(this);
	}

	~CGorgoneWave() override
	{
		for(const auto &SnapId : m_aSnapIds)
		{
			if(SnapId.has_value())
				Server()->SnapFreeId(SnapId.value());
		}
	}

	void Tick() override
	{
		const int MaxTicks = GorgoneWeapon::EXPAND_SECONDS * Server()->TickSpeed();
		if(Server()->Tick() - m_StartTick > MaxTicks)
		{
			m_MarkedForDestroy = true;
			return;
		}

		CCharacter *pOwnerChr = GameServer()->GetPlayerChar(m_Owner);
		CEntity *apEnts[MAX_CLIENTS];
		const float Radius = CurrentRadius();
		const float HalfThickness = GorgoneWeapon::RING_THICKNESS * 0.5f;
		const int Num = GameWorld()->FindEntities(m_Center, Radius + HalfThickness + CCharacterCore::PhysicalSize(), apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
		for(int i = 0; i < Num; i++)
		{
			CCharacter *pTarget = static_cast<CCharacter *>(apEnts[i]);
			if(!CanFreezeTarget(pOwnerChr, pTarget))
				continue;

			const float Dist = distance(m_Center, pTarget->m_Pos);
			if(Dist > Radius + HalfThickness + pTarget->GetProximityRadius())
				continue;
			if(Radius > GorgoneWeapon::START_RADIUS + HalfThickness &&
				Dist < Radius - HalfThickness - pTarget->GetProximityRadius())
				continue;

			if(pTarget->Freeze(GorgoneWeapon::FREEZE_SECONDS))
			{
				GameServer()->CreateExplosionVisual(pTarget->m_Pos, pTarget->TeamMask());
				GameServer()->CreateSound(pTarget->m_Pos, SOUND_GRENADE_EXPLODE, pTarget->TeamMask());
			}
		}
	}

	void Snap(int SnappingClient) override
	{
		if(NetworkClipped(SnappingClient, m_Center))
			return;

		const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
		const CSnapContext Context(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient);
		const float Radius = CurrentRadius();
		const float AngleStep = pi * 2.0f / (float)GorgoneWeapon::VISUAL_SEGMENTS;

		for(int i = 0; i < GorgoneWeapon::VISUAL_SEGMENTS; i++)
		{
			if(!m_aSnapIds[i].has_value())
				continue;

			const float AngleA = AngleStep * i;
			const float AngleB = AngleStep * ((i + 1) % GorgoneWeapon::VISUAL_SEGMENTS);
			const vec2 From = m_Center + vec2(std::cos(AngleA), std::sin(AngleA)) * Radius;
			const vec2 To = m_Center + vec2(std::cos(AngleB), std::sin(AngleB)) * Radius;
			if(NetworkClippedLine(SnappingClient, From, To))
				continue;

			GameServer()->SnapLaserObject(Context, m_aSnapIds[i].value(), To, From, Server()->Tick(), m_Owner, LASERTYPE_FREEZE, 0, -1);
		}
	}
};

class CBurbulatorBall : public CEntity
{
	std::array<std::optional<int>, BurbulatorWeapon::VISUAL_SEGMENTS> m_aSnapIds{};
	std::array<int, BurbulatorWeapon::MAX_VICTIMS> m_aVictims{};
	std::array<vec2, BurbulatorWeapon::MAX_VICTIMS> m_aVictimFallbackPos{};
	int m_NumVictims = 0, m_Owner = -1, m_StartTick = 0, m_Bounces = 0;
	vec2 m_Vel;

	static bool IntersectsClosedDoorAt(CGameContext *pGameServer, vec2 Pos)
	{
		CStealTeeBaseManager *pBases = pGameServer->StealTeeManager()->Bases();
		for(int BaseId = 0; BaseId < pBases->NumBases(); BaseId++)
		{
			const SStealTeeBase *pBase = pBases->GetBase(BaseId);
			if(!pBase || !pBase->m_HasDoor || !pBases->IsDoorClosed(BaseId))
				continue;
			const float MinY = std::min(pBase->m_DoorTop.y, pBase->m_DoorBottom.y) - BurbulatorWeapon::COLLISION_RADIUS;
			const float MaxY = std::max(pBase->m_DoorTop.y, pBase->m_DoorBottom.y) + BurbulatorWeapon::COLLISION_RADIUS;
			if(absolute(Pos.x - pBase->m_DoorTop.x) <= BurbulatorWeapon::COLLISION_RADIUS && Pos.y >= MinY && Pos.y <= MaxY)
				return true;
		}
		return false;
	}

	static bool PositionBlockedImpl(CGameContext *pGameServer, vec2 Pos)
	{
		constexpr int SampleStep = 4;
		constexpr int Radius = (int)BurbulatorWeapon::COLLISION_RADIUS;
		for(int Y = -Radius; Y <= Radius; Y += SampleStep)
			for(int X = -Radius; X <= Radius; X += SampleStep)
				if(X * X + Y * Y <= Radius * Radius && pGameServer->Collision()->CheckPoint(Pos + vec2(X, Y)))
					return true;
		for(int i = 0; i < 24; i++)
		{
			const float Angle = 2.0f * pi * i / 24.0f;
			if(pGameServer->Collision()->CheckPoint(Pos + vec2(std::cos(Angle), std::sin(Angle)) * BurbulatorWeapon::COLLISION_RADIUS))
				return true;
		}
		return IntersectsClosedDoorAt(pGameServer, Pos);
	}

	bool IntersectsClosedDoor(vec2 From, vec2 To, vec2 *pColPos, vec2 *pBeforePos)
	{
		CStealTeeBaseManager *pBases = GameServer()->StealTeeManager()->Bases();
		for(int BaseId = 0; BaseId < pBases->NumBases(); BaseId++)
		{
			const SStealTeeBase *pBase = pBases->GetBase(BaseId);
			if(!pBase || !pBase->m_HasDoor || !pBases->IsDoorClosed(BaseId))
				continue;
			const float DoorX = pBase->m_DoorTop.x;
			const float FromSide = From.x - DoorX;
			const float ToSide = To.x - DoorX;
			if(FromSide * ToSide > 0.0f || absolute(To.x - From.x) < 0.001f)
				continue;
			const float T = std::clamp((DoorX - From.x) / (To.x - From.x), 0.0f, 1.0f);
			const float HitY = From.y + (To.y - From.y) * T;
			const float MinY = std::min(pBase->m_DoorTop.y, pBase->m_DoorBottom.y) - 8.0f;
			const float MaxY = std::max(pBase->m_DoorTop.y, pBase->m_DoorBottom.y) + 8.0f;
			if(HitY < MinY || HitY > MaxY)
				continue;
			*pColPos = vec2(DoorX, HitY);
			*pBeforePos = *pColPos - normalize(m_Vel) * 4.0f;
			return true;
		}
		return false;
	}
	bool FindSafeReleasePos(int VictimIndex, vec2 *pOut)
	{
		const vec2 Size = CCharacterCore::PhysicalSizeVec2();
		const int VictimId = m_aVictims[VictimIndex];
		const SStealTeeAccount *pVictimAcc = GameServer()->StealTeeManager()->Accounts()->GetByClient(VictimId);
		auto IsAllowed = [&](vec2 Candidate) {
			if(GameServer()->Collision()->TestBox(Candidate, Size))
				return false;
			CStealTeeBaseManager *pBases = GameServer()->StealTeeManager()->Bases();
			const int BaseId = pBases->BaseIdAt(Candidate);
			if(BaseId >= 0 && pBases->IsDoorClosed(BaseId) && (!pVictimAcc || !pBases->CanAccess(BaseId, pVictimAcc->m_aLogin)))
				return false;
			return true;
		};
		for(int Ring = 0; Ring <= 6; Ring++)
		{
			const float Radius = Ring * 32.0f;
			const int Points = Ring == 0 ? 1 : 16;
			for(int i = 0; i < Points; i++)
			{
				const float Angle = 2.0f * pi * (i + VictimIndex * 3) / Points;
				const vec2 Candidate = m_Pos + vec2(std::cos(Angle), std::sin(Angle)) * Radius;
				if(IsAllowed(Candidate))
				{
					*pOut = Candidate;
					return true;
				}
			}
		}
		if(IsAllowed(m_aVictimFallbackPos[VictimIndex]))
		{
			*pOut = m_aVictimFallbackPos[VictimIndex];
			return true;
		}
		return false;
	}
	void ReleaseVictims()
	{
		for(int i = 0; i < m_NumVictims; i++)
		{
			CCharacter *pChr = GameServer()->GetPlayerChar(m_aVictims[i]);
			if(pChr && pChr->IsAlive())
			{
				pChr->SetCollisionDisabled(false);
				pChr->SetHookHitDisabled(false);
				vec2 SafePos;
				if(FindSafeReleasePos(i, &SafePos))
					pChr->SetPosition(SafePos);
				pChr->ResetVelocity();
			}
		}
		m_NumVictims = 0;
	}
	void Explode()
	{
		// Release captured players before applying the explosion so the normal
		// grenade damage/force reaches them as well.
		ReleaseVictims();
		CCharacter *pOwner = GameServer()->GetPlayerChar(m_Owner);
		GameServer()->CreateExplosion(m_Pos, m_Owner, WEAPON_GRENADE, false, pOwner ? pOwner->Team() : -1, pOwner ? pOwner->TeamMask() : CClientMask().set());
		GameServer()->CreateSound(m_Pos, SOUND_GRENADE_EXPLODE, pOwner ? pOwner->TeamMask() : CClientMask().set());
		m_MarkedForDestroy = true;
	}
public:
	static bool PositionBlocked(CGameContext *pGameServer, vec2 Pos) { return PositionBlockedImpl(pGameServer, Pos); }

	CBurbulatorBall(CGameWorld *pWorld, vec2 Pos, vec2 Direction, int Owner) : CEntity(pWorld, CGameWorld::ENTTYPE_LASER, false, Pos), m_Owner(Owner), m_StartTick(Server()->Tick()), m_Vel((length(Direction) > 0.01f ? normalize(Direction) : vec2(0.0f, -1.0f)) * BurbulatorWeapon::SPEED)
	{
		for(auto &Id : m_aSnapIds) Id = Server()->SnapNewId();
		m_aVictims.fill(-1); GameWorld()->InsertEntity(this);
	}
	~CBurbulatorBall() override { ReleaseVictims(); for(const auto &Id : m_aSnapIds) if(Id.has_value()) Server()->SnapFreeId(*Id); }
	void Tick() override
	{
		const float LifeSeconds = BurbulatorWeapon::BASE_LIFE_SECONDS + m_Bounces * BurbulatorWeapon::BOUNCE_BONUS_SECONDS;
		if(Server()->Tick() - m_StartTick >= (int)(LifeSeconds * Server()->TickSpeed())) { Explode(); return; }
		const vec2 Delta = m_Vel / (float)Server()->TickSpeed();
		const int MoveSteps = std::max(1, (int)std::ceil(length(Delta) / BurbulatorWeapon::MAX_MOVE_STEP));
		const vec2 MoveStep = Delta / (float)MoveSteps;
		for(int Step = 0; Step < MoveSteps; Step++)
		{
			const vec2 Candidate = m_Pos + MoveStep;
			if(!PositionBlockedImpl(GameServer(), Candidate))
			{
				m_Pos = Candidate;
				continue;
			}
			const bool BlockX = PositionBlockedImpl(GameServer(), vec2(m_Pos.x + MoveStep.x, m_Pos.y));
			const bool BlockY = PositionBlockedImpl(GameServer(), vec2(m_Pos.x, m_Pos.y + MoveStep.y));
			if(BlockX) m_Vel.x = -m_Vel.x;
			if(BlockY) m_Vel.y = -m_Vel.y;
			if(!BlockX && !BlockY) m_Vel = -m_Vel;
			m_Bounces++;
			if(m_Bounces > BurbulatorWeapon::MAX_BOUNCES) { Explode(); return; }
			break;
		}
		CEntity *apEnts[MAX_CLIENTS];
		const int Num = GameWorld()->FindEntities(m_Pos, BurbulatorWeapon::RADIUS, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
		for(int i = 0; i < Num && m_NumVictims < BurbulatorWeapon::MAX_VICTIMS; i++)
		{
			CCharacter *pChr = static_cast<CCharacter *>(apEnts[i]); if(!pChr || !pChr->IsAlive() || pChr->GetPlayer()->GetCid() == m_Owner) continue;
			bool Known = false; for(int j = 0; j < m_NumVictims; j++) Known |= m_aVictims[j] == pChr->GetPlayer()->GetCid(); if(Known) continue;
			vec2 ColPos, BeforePos;
			if(GameServer()->Collision()->IntersectLine(m_Pos, pChr->m_Pos, &ColPos, &BeforePos) || IntersectsClosedDoor(m_Pos, pChr->m_Pos, &ColPos, &BeforePos)) continue;
			m_aVictimFallbackPos[m_NumVictims] = pChr->m_Pos;
			m_aVictims[m_NumVictims++] = pChr->GetPlayer()->GetCid(); pChr->SetCollisionDisabled(true); pChr->SetHookHitDisabled(true);
		}
		for(int i = 0; i < m_NumVictims; i++) { CCharacter *pChr = GameServer()->GetPlayerChar(m_aVictims[i]); if(pChr && pChr->IsAlive()) { pChr->SetPosition(m_Pos + vec2(std::cos(i * 2.4f) * 22.0f, std::sin(i * 2.4f) * 22.0f - 24.0f)); pChr->ResetVelocity(); } }
	}
	void Snap(int SnappingClient) override
	{
		if(NetworkClipped(SnappingClient, m_Pos)) return;
		const CSnapContext Context(GameServer()->GetClientVersion(SnappingClient), Server()->IsSixup(SnappingClient), SnappingClient);
		for(int i = 0; i < BurbulatorWeapon::VISUAL_SEGMENTS; i++)
		{
			if(!m_aSnapIds[i].has_value())
				continue;
			const float A = 2.0f * pi * i / BurbulatorWeapon::VISUAL_SEGMENTS;
			const float B = 2.0f * pi * (i + 1) / BurbulatorWeapon::VISUAL_SEGMENTS;
			const vec2 From = m_Pos + vec2(std::cos(A), std::sin(A)) * BurbulatorWeapon::RADIUS;
			const vec2 To = m_Pos + vec2(std::cos(B), std::sin(B)) * BurbulatorWeapon::RADIUS;
			GameServer()->SnapLaserObject(
				Context, m_aSnapIds[i].value(), To, From,
				Server()->Tick(), m_Owner, LASERTYPE_GUN, 0, -1);
		}
	}
};

// Character, "physical" player's part
CCharacter::CCharacter(CGameWorld *pWorld, CNetObj_PlayerInput LastInput) :
	CEntity(pWorld, CGameWorld::ENTTYPE_CHARACTER, false, vec2(0, 0), CCharacterCore::PhysicalSize())
{
	m_Health = 0;
	m_Armor = 0;
	m_TriggeredEvents7 = 0;
	m_StrongWeakId = 0;

	m_Input = LastInput;
	// never initialize both to zero
	m_Input.m_TargetX = 0;
	m_Input.m_TargetY = -1;

	m_LatestPrevPrevInput = m_LatestPrevInput = m_LatestInput = m_PrevInput = m_SavedInput = m_Input;

	m_LastTimeCp = -1;
	m_LastTimeCpBroadcasted = -1;
	for(float &CurrentTimeCp : m_aCurrentTimeCp)
	{
		CurrentTimeCp = 0.0f;
	}
	for(auto &SnapId : m_aVacuumParticleSnapIds)
		SnapId = Server()->SnapNewId();
	for(auto &SnapId : m_aSwapHammerMarkerSnapIds)
		SnapId = Server()->SnapNewId();
}

CCharacter::~CCharacter()
{
	ReleaseCustomSnapIds();
}

void CCharacter::Reset()
{
	StopRecording();
	Destroy();
}

bool CCharacter::Spawn(CPlayer *pPlayer, vec2 Pos)
{
	m_EmoteStop = -1;
	m_LastAction = -1;
	m_LastWeapon = WEAPON_HAMMER;
	m_QueuedWeapon = -1;
	m_QueuedHammerMode = false;
	m_QueuedVacuumMode = false;
	m_QueuedNinjaMode = false;
	m_QueuedGunMode = false;
	mem_zero(m_aBaseAutoWeapons, sizeof(m_aBaseAutoWeapons));
	m_VacuumVictimId = -1;
	m_VacuumWeaponOwned = false;
	m_GunWeaponOwned = true;
	m_GrenadeWeaponOwned = false;
	m_LaserWeaponOwned = false;
	m_GorgoneWeaponOwned = false;
	m_TelekinesisWeaponOwned = false;
	m_SwapHammerWeaponOwned = false;
	m_BurbulatorWeaponOwned = false;
	m_SwapHammerWeaponMode = false;
	m_BurbulatorWeaponMode = false;
	m_VacuumWeaponMode = false;
	m_GorgoneWeaponMode = false;
	m_TelekinesisWeaponMode = false;
	m_VacuumLaunched = false;
	m_VacuumLauncherId = -1;
	m_VacuumLaunchStartTick = -1;
	m_VacuumLaunchGraceUntilTick = -1;
	m_VacuumHolderId = -1;
	m_VacuumPulledById = -1;
	m_VacuumCollisionDisabledByHold = false;
	m_VacuumChangedCollision = false;
	m_VacuumCaptureStartTick = -1;
	m_VacuumCooldownUntilTick = pPlayer->m_VacuumCooldownUntilTick;
	m_VacuumLastParticleTick = 0;
	m_VacuumParticleCount = 0;
	m_VacuumAimDirection = vec2(1.0f, 0.0f);
	m_GorgoneCooldownUntilTick = pPlayer->m_GorgoneCooldownUntilTick;
	m_GorgoneCooldownNoticeTick = -1;
	m_BurbulatorCooldownUntilTick = pPlayer->m_BurbulatorCooldownUntilTick;
	m_BurbulatorCooldownNoticeTick = -1;
	m_TelekinesisCooldownUntilTick = pPlayer->m_TelekinesisCooldownUntilTick;
	m_TelekinesisCooldownNoticeTick = -1;
	m_TelekinesisVictimId = -1;
	m_TelekinesisHasCursorPos = false;
	SyncGunWeaponGot();
	m_SwapHammerCooldownUntilTick = pPlayer->m_SwapHammerCooldownUntilTick;
	m_SwapHammerCooldownNoticeTick = -1;
	m_SlowEffectUntilTick = -1;
	m_CustomWeaponBroadcastState = 0;
	m_LastRefillJumps = false;
	m_LastPenalty = false;
	m_LastBonus = false;

	m_TeleGunTeleport = false;
	m_IsBlueTeleGunTeleport = false;

	m_pPlayer = pPlayer;
	m_Pos = Pos;

	mem_zero(&m_LatestPrevPrevInput, sizeof(m_LatestPrevPrevInput));
	m_LatestPrevPrevInput.m_TargetY = -1;
	m_NumInputs = 0;
	m_SpawnTick = Server()->Tick();
	m_WeaponChangeTick = Server()->Tick();
	Antibot()->OnSpawn(m_pPlayer->GetCid());

	m_Core.Reset();
	m_Core.Init(&GameServer()->m_World.m_Core, Collision());
	m_Core.m_ActiveWeapon = WEAPON_GUN;
	m_Core.m_Pos = m_Pos;
	m_Core.m_Id = m_pPlayer->GetCid();
	int TuneZone = Collision()->IsTune(Collision()->GetMapIndex(Pos));
	m_Core.m_Tuning = TuningList()[TuneZone];
	GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = &m_Core;

	m_ReckoningTick = 0;
	m_SendCore = CCharacterCore();
	m_ReckoningCore = CCharacterCore();

	GameServer()->m_World.InsertEntity(this);
	m_Alive = true;
	if(m_pPlayer->m_HasHeliCompanion)
		EnsureHeliCompanion();

	StealTeeDbg("Spawn: client %d before OnCharacterSpawn", m_pPlayer->GetCid());
	GameServer()->m_pController->OnCharacterSpawn(this);

	StealTeeDbg("Spawn: client %d before DDRaceInit", m_pPlayer->GetCid());
	DDRaceInit();

	StealTeeDbg("Spawn: client %d before SendZoneMsgs", m_pPlayer->GetCid());

	m_TuneZone = TuneZone;
	m_TuneZoneOld = -1; // no zone leave msg on spawn
	m_NeededFaketuning = 0; // reset fake tunings on respawn and send the client
	SendZoneMsgs(); // we want a entermessage also on spawn
	GameServer()->SendTuningParams(m_pPlayer->GetCid(), m_TuneZone);

	TrySetRescue(RESCUEMODE_MANUAL);
	Server()->StartRecord(m_pPlayer->GetCid());

	int Team = GameServer()->m_aTeamMapping[m_pPlayer->GetCid()];

	if(Team != -1)
	{
		GameServer()->m_pController->Teams().SetForceCharacterTeam(m_pPlayer->GetCid(), Team);
		GameServer()->m_aTeamMapping[m_pPlayer->GetCid()] = -1;

		if(GameServer()->m_apSavedTeams[Team])
		{
			GameServer()->m_apSavedTeams[Team]->Load(GameServer(), Team, true, true);
			delete GameServer()->m_apSavedTeams[Team];
			GameServer()->m_apSavedTeams[Team] = nullptr;
		}

		if(GameServer()->m_apSavedTees[m_pPlayer->GetCid()])
		{
			GameServer()->m_apSavedTees[m_pPlayer->GetCid()]->Load(m_pPlayer->GetCharacter(), Team);
			delete GameServer()->m_apSavedTees[m_pPlayer->GetCid()];
			GameServer()->m_apSavedTees[m_pPlayer->GetCid()] = nullptr;
		}
	}

	return true;
}

void CCharacter::ReleaseCustomSnapIds()
{
	for(auto &SnapId : m_aVacuumParticleSnapIds)
	{
		if(SnapId.has_value())
		{
			Server()->SnapFreeId(SnapId.value());
			SnapId.reset();
		}
	}
	for(auto &SnapId : m_aSwapHammerMarkerSnapIds)
	{
		if(SnapId.has_value())
		{
			Server()->SnapFreeId(SnapId.value());
			SnapId.reset();
		}
	}
}

void CCharacter::Destroy()
{
	ReleaseCustomSnapIds();
	if(m_pSpiderCompanion)
	{
		m_pSpiderCompanion->Reset();
		m_pSpiderCompanion = nullptr;
	}
	ReleaseVacuumVictim(false);
	ReleaseVacuumPullEffects();
	ReleaseTelekinesisVictim();
	m_VacuumLaunched = false;
	m_VacuumLauncherId = -1;
	m_VacuumLaunchStartTick = -1;
	m_VacuumLaunchGraceUntilTick = -1;
	m_VacuumHolderId = -1;
	m_VacuumPulledById = -1;
	m_VacuumCollisionDisabledByHold = false;
	m_VacuumChangedCollision = false;
	GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = nullptr;
	m_Alive = false;
	SetSolo(false);
}

void CCharacter::EnsureHeliCompanion()
{
	if(!m_pSpiderCompanion)
		m_pSpiderCompanion = new CSpiderCompanion(&GameServer()->m_World, m_pPlayer->GetCid(), m_Pos + vec2(0.0f, -24.0f));
}

void CCharacter::RemoveHeliCompanion()
{
	if(m_pSpiderCompanion)
	{
		m_pSpiderCompanion->Reset();
		m_pSpiderCompanion = nullptr;
	}
}

void CCharacter::SyncLaserWeaponGot()
{
	m_Core.m_aWeapons[WEAPON_LASER].m_Got = m_LaserWeaponOwned;
}

void CCharacter::SyncGunWeaponGot()
{
	m_Core.m_aWeapons[WEAPON_GUN].m_Got = m_GunWeaponOwned || m_TelekinesisWeaponOwned;
	m_Core.m_aWeapons[WEAPON_GUN].m_Ammo = m_Core.m_aWeapons[WEAPON_GUN].m_Got ? -1 : 0;
}

void CCharacter::SyncGrenadeWeaponGot()
{
	m_Core.m_aWeapons[WEAPON_GRENADE].m_Got = m_VacuumWeaponOwned || m_GrenadeWeaponOwned || m_BurbulatorWeaponOwned;
	m_Core.m_aWeapons[WEAPON_GRENADE].m_Ammo = m_Core.m_aWeapons[WEAPON_GRENADE].m_Got ? -1 : 0;
}

void CCharacter::SyncNinjaWeaponGot()
{
	const bool RealNinjaActive = m_Core.m_Ninja.m_ActivationTick != 0;
	const bool HasNinja = m_GorgoneWeaponOwned || RealNinjaActive;
	m_Core.m_aWeapons[WEAPON_NINJA].m_Got = HasNinja;
	m_Core.m_aWeapons[WEAPON_NINJA].m_Ammo = HasNinja ? -1 : 0;
}

bool CCharacter::IsGorgoneOnCooldown() const
{
	return m_GorgoneCooldownUntilTick >= 0 && const_cast<CCharacter *>(this)->Server()->Tick() < m_GorgoneCooldownUntilTick;
}

void CCharacter::StartGorgoneCooldown()
{
	m_GorgoneCooldownUntilTick = Server()->Tick() + GorgoneWeapon::COOLDOWN_SECONDS * Server()->TickSpeed();
}

bool CCharacter::IsSwapHammerOnCooldown() const
{
	return m_SwapHammerCooldownUntilTick >= 0 && const_cast<CCharacter *>(this)->Server()->Tick() < m_SwapHammerCooldownUntilTick;
}

void CCharacter::StartSwapHammerCooldown()
{
	m_SwapHammerCooldownUntilTick = Server()->Tick() + SwapHammerWeapon::COOLDOWN_SECONDS * Server()->TickSpeed();
}

void CCharacter::SetWeapon(int W, int LaserMode, int NinjaMode, int HammerMode, int GunMode)
{
	bool ModeChanged = false;

	if(HammerMode >= 0 && W == WEAPON_HAMMER)
	{
		const bool NewSwapHammerMode = HammerMode != 0;
		ModeChanged = m_SwapHammerWeaponMode != NewSwapHammerMode;
		m_SwapHammerWeaponMode = NewSwapHammerMode;
	}
	if(LaserMode >= 0 && W == WEAPON_GRENADE)
	{
		const bool NewVacuumMode = LaserMode == 1;
		ModeChanged = m_VacuumWeaponMode != NewVacuumMode;
		m_VacuumWeaponMode = NewVacuumMode;
		const bool NewBurbulatorMode = LaserMode == 2;
		ModeChanged = ModeChanged || m_BurbulatorWeaponMode != NewBurbulatorMode;
		m_BurbulatorWeaponMode = NewBurbulatorMode;
	}
	if(NinjaMode >= 0 && W == WEAPON_NINJA)
	{
		const bool NewGorgoneMode = NinjaMode != 0;
		ModeChanged = ModeChanged || m_GorgoneWeaponMode != NewGorgoneMode;
		m_GorgoneWeaponMode = NewGorgoneMode;
	}
	if(GunMode >= 0 && W == WEAPON_GUN)
	{
		const bool NewTelekinesisMode = GunMode != 0;
		ModeChanged = ModeChanged || m_TelekinesisWeaponMode != NewTelekinesisMode;
		m_TelekinesisWeaponMode = NewTelekinesisMode;
	}

	if(W == m_Core.m_ActiveWeapon && !ModeChanged)
		return;

	if(W == WEAPON_HAMMER && HammerMode < 0)
	{
		m_SwapHammerWeaponMode = m_SwapHammerWeaponOwned;
	}
	else if(W == WEAPON_GRENADE && LaserMode < 0)
	{
		if(m_VacuumWeaponOwned && !m_GrenadeWeaponOwned)
			m_VacuumWeaponMode = true;
		else if(!m_VacuumWeaponOwned && m_GrenadeWeaponOwned)
			m_VacuumWeaponMode = false;
		if(m_BurbulatorWeaponOwned && !m_VacuumWeaponOwned)
			m_BurbulatorWeaponMode = true;
	}
	else if(W == WEAPON_NINJA && NinjaMode < 0)
	{
		if(m_GorgoneWeaponOwned && m_Core.m_Ninja.m_ActivationTick == 0)
			m_GorgoneWeaponMode = true;
		else if(!m_GorgoneWeaponOwned)
			m_GorgoneWeaponMode = false;
	}
	else if(W == WEAPON_GUN && GunMode < 0)
	{
		if(m_TelekinesisWeaponOwned && !m_GunWeaponOwned)
			m_TelekinesisWeaponMode = true;
		else if(!m_TelekinesisWeaponOwned)
			m_TelekinesisWeaponMode = false;
	}

	m_LastWeapon = m_Core.m_ActiveWeapon;
	m_QueuedWeapon = -1;

	if(W != WEAPON_GRENADE || !m_VacuumWeaponMode)
	{
		ReleaseVacuumVictim(false);
		ReleaseVacuumPullEffects();
		m_VacuumCaptureStartTick = -1;
		m_VacuumParticleCount = 0;
		ClearVacuumParticles();
	}
	else
	{
		m_VacuumVictimId = -1;
		m_VacuumCaptureStartTick = -1;
		m_VacuumParticleCount = 0;
	}
	if(W != WEAPON_GUN || !m_TelekinesisWeaponMode)
		ReleaseTelekinesisVictim();

	m_Core.m_ActiveWeapon = W;
	GameServer()->CreateSound(m_Pos, SOUND_WEAPON_SWITCH, TeamMask());

	if(W == WEAPON_GRENADE && m_VacuumWeaponMode)
		GameServer()->SendBroadcast("пылесос                                                                                                                                                                        ", m_pPlayer->GetCid());
	else if(W == WEAPON_GRENADE && m_BurbulatorWeaponMode)
		GameServer()->SendBroadcast("Burbulator                                                                                                                                                                    ", m_pPlayer->GetCid());
	else if(W == WEAPON_NINJA && m_GorgoneWeaponMode)
		GameServer()->SendBroadcast("Горгона медуза                                                                                                                                                                 ", m_pPlayer->GetCid());

	else if(W == WEAPON_HAMMER && m_SwapHammerWeaponMode)
		GameServer()->SendBroadcast("swap hammer                                                                                                                                                                    ", m_pPlayer->GetCid());
	else if(W == WEAPON_GUN && m_TelekinesisWeaponMode)
		GameServer()->SendBroadcast("Telekinesis                                                                                                                                                                    ", m_pPlayer->GetCid());

	int NewCustomBroadcastState = 0;
	if(W == WEAPON_GRENADE && m_VacuumWeaponMode)
		NewCustomBroadcastState = 1;
	else if(W == WEAPON_NINJA && m_GorgoneWeaponMode)
		NewCustomBroadcastState = 2;
	else if(W == WEAPON_HAMMER && m_SwapHammerWeaponMode)
		NewCustomBroadcastState = 3;
	else if(W == WEAPON_GUN && m_TelekinesisWeaponMode)
		NewCustomBroadcastState = 4;
	else if(W == WEAPON_GRENADE && m_BurbulatorWeaponMode)
		NewCustomBroadcastState = 5;
	if(NewCustomBroadcastState != 0)
		m_CustomWeaponBroadcastState = NewCustomBroadcastState;
	else if(m_CustomWeaponBroadcastState != 0)
	{
		GameServer()->SendBroadcast(" ", m_pPlayer->GetCid());
		m_CustomWeaponBroadcastState = 0;
	}

	if(m_Core.m_ActiveWeapon < 0 || m_Core.m_ActiveWeapon >= NUM_WEAPONS)
		m_Core.m_ActiveWeapon = 0;
}

void CCharacter::SetJetpack(bool Active)
{
	m_Core.m_Jetpack = Active;
}

void CCharacter::SetEndlessJump(bool Active)
{
	m_Core.m_EndlessJump = Active;
}

void CCharacter::SetJumps(int Jumps)
{
	m_Core.m_Jumps = Jumps;
}

void CCharacter::SetSolo(bool Solo)
{
	m_Core.m_Solo = Solo;
	Teams()->m_Core.SetSolo(m_pPlayer->GetCid(), Solo);
}

void CCharacter::SetSuper(bool Super)
{
	// Disable invincible mode before activating super mode. Both modes active at the same time wouldn't necessarily break anything but it's not useful.
	if(Super)
		SetInvincible(false);

	bool WasSuper = m_Core.m_Super;
	m_Core.m_Super = Super;
	if(Super && !WasSuper)
	{
		m_TeamBeforeSuper = Team();
		char aError[512];
		if(!Teams()->SetCharacterTeam(GetPlayer()->GetCid(), TEAM_SUPER, aError, sizeof(aError)))
			log_error("character", "failed to set super: %s", aError);
		m_DDRaceState = ERaceState::CHEATED;
	}
	else if(!Super && WasSuper)
	{
		Teams()->SetForceCharacterTeam(GetPlayer()->GetCid(), m_TeamBeforeSuper);
	}
}

void CCharacter::SetInvincible(bool Invincible)
{
	// Disable super mode before activating invincible mode. Both modes active at the same time wouldn't necessarily break anything but it's not useful.
	if(Invincible)
		SetSuper(false);

	m_Core.m_Invincible = Invincible;
	if(Invincible)
		Unfreeze();

	SetEndlessJump(Invincible);
}

void CCharacter::SetCollisionDisabled(bool CollisionDisabled)
{
	m_Core.m_CollisionDisabled = CollisionDisabled;
}

void CCharacter::SetHookHitDisabled(bool HookHitDisabled)
{
	m_Core.m_HookHitDisabled = HookHitDisabled;
}

void CCharacter::SetLiveFrozen(bool Active)
{
	m_Core.m_LiveFrozen = Active;
}

void CCharacter::SetDeepFrozen(bool Active)
{
	m_Core.m_DeepFrozen = Active;
}

bool CCharacter::IsGrounded()
{
	if(Collision()->IsOnGround(m_Pos, GetProximityRadius()))
		return true;

	int MoveRestrictionsBelow = Collision()->GetMoveRestrictions(m_Pos + vec2(0, GetProximityRadius() / 2 + 4), 0.0f);
	return (MoveRestrictionsBelow & CANTMOVE_DOWN) != 0;
}

void CCharacter::HandleJetpack()
{
	if(m_Core.m_ActiveWeapon < 0)
		return;

	vec2 Direction = normalize(vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY));

	bool FullAuto = false;
	if((m_Core.m_ActiveWeapon == WEAPON_GRENADE && !IsVacuumActive()) || m_Core.m_ActiveWeapon == WEAPON_SHOTGUN || m_Core.m_ActiveWeapon == WEAPON_LASER)
		FullAuto = true;
	if(m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN)
		FullAuto = true;

	// check if we gonna fire
	bool WillFire = false;
	if(CountInput(m_LatestPrevInput.m_Fire, m_LatestInput.m_Fire).m_Presses)
		WillFire = true;

	if(FullAuto && (m_LatestInput.m_Fire & 1) && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		WillFire = true;

	if(!WillFire)
		return;

	// check for ammo
	if(!m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo || m_FreezeTime)
	{
		return;
	}

	switch(m_Core.m_ActiveWeapon)
	{
	case WEAPON_GUN:
	{
		if(m_Core.m_Jetpack)
		{
			float Strength = GetTuning(m_TuneZone)->m_JetpackStrength;
			TakeDamage(Direction * -1.0f * (Strength / 100.0f / 6.11f), 0, m_pPlayer->GetCid(), m_Core.m_ActiveWeapon);
		}
	}
	}
}

void CCharacter::HandleNinja()
{
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA)
		return;

	const bool RealNinjaActive = m_Core.m_aWeapons[WEAPON_NINJA].m_Got && m_Core.m_Ninja.m_ActivationTick != 0;
	if(!RealNinjaActive)
	{
		if(m_GorgoneWeaponOwned && m_GorgoneWeaponMode)
		{
			const int CooldownTicks = std::max(0, m_GorgoneCooldownUntilTick - Server()->Tick());
			GameServer()->m_pController->SetArmorProgress(this, CooldownTicks);
			SetWeapon(WEAPON_NINJA, -1, 1);
		}
		return;
	}

	if((Server()->Tick() - m_Core.m_Ninja.m_ActivationTick) > (g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000))
	{
		// time's up, return
		RemoveNinja();
		return;
	}

	int NinjaTime = m_Core.m_Ninja.m_ActivationTick + (g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000) - Server()->Tick();

	if(NinjaTime % Server()->TickSpeed() == 0 && NinjaTime / Server()->TickSpeed() <= 5)
	{
		GameServer()->CreateDamageInd(m_Pos, 0, NinjaTime / Server()->TickSpeed(), TeamMask() & GameServer()->ClientsMaskExcludeClientVersionAndHigher(VERSION_DDNET_NEW_HUD));
	}

	GameServer()->m_pController->SetArmorProgress(this, NinjaTime);

	// force ninja Weapon
	SetWeapon(WEAPON_NINJA, -1, 0);

	m_Core.m_Ninja.m_CurrentMoveTime--;

	if(m_Core.m_Ninja.m_CurrentMoveTime == 0)
	{
		// reset velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * m_Core.m_Ninja.m_OldVelAmount;
	}

	if(m_Core.m_Ninja.m_CurrentMoveTime > 0)
	{
		// Set velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * g_pData->m_Weapons.m_Ninja.m_Velocity;
		vec2 OldPos = m_Pos;
		vec2 GroundElasticity = vec2(
			GetTuning(m_TuneZone)->m_GroundElasticityX,
			GetTuning(m_TuneZone)->m_GroundElasticityY);

		Collision()->MoveBox(&m_Core.m_Pos, &m_Core.m_Vel, vec2(GetProximityRadius(), GetProximityRadius()), GroundElasticity);

		// reset velocity so the client doesn't predict stuff
		ResetVelocity();

		// check if we Hit anything along the way
		{
			CEntity *apEnts[MAX_CLIENTS];
			float Radius = GetProximityRadius() * 2.0f;
			int Num = GameServer()->m_World.FindEntities(OldPos, Radius, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);

			// check that we're not in solo part
			if(Teams()->m_Core.GetSolo(m_pPlayer->GetCid()))
				return;

			for(int i = 0; i < Num; ++i)
			{
				auto *pChr = static_cast<CCharacter *>(apEnts[i]);
				if(pChr == this)
					continue;

				// Don't hit players in other teams
				if(Team() != pChr->Team())
					continue;

				const int ClientId = pChr->m_pPlayer->GetCid();

				// Don't hit players in solo parts
				if(Teams()->m_Core.GetSolo(ClientId))
					continue;

				// make sure we haven't Hit this object before
				bool AlreadyHit = false;
				for(int j = 0; j < m_NumObjectsHit; j++)
				{
					if(m_aHitObjects[j] == ClientId)
						AlreadyHit = true;
				}
				if(AlreadyHit)
					continue;

				// check so we are sufficiently close
				if(distance(pChr->m_Pos, m_Pos) > Radius)
					continue;

				// Hit a player, give them damage and stuffs...
				GameServer()->CreateSound(pChr->m_Pos, SOUND_NINJA_HIT, TeamMask());
				// set their velocity to fast upward (for now)
				dbg_assert(m_NumObjectsHit < MAX_CLIENTS, "m_aHitObjects overflow");
				m_aHitObjects[m_NumObjectsHit++] = ClientId;

				pChr->TakeDamage(vec2(0, -10.0f), g_pData->m_Weapons.m_Ninja.m_pBase->m_Damage, m_pPlayer->GetCid(), WEAPON_NINJA);
			}
		}

		return;
	}
}

void CCharacter::DoWeaponSwitch()
{
	// make sure we can switch
	if(m_ReloadTimer != 0 || m_QueuedWeapon == -1)
		return;
	const bool RealNinjaActive = m_Core.m_aWeapons[WEAPON_NINJA].m_Got && m_Core.m_Ninja.m_ActivationTick != 0;
	if(RealNinjaActive)
		return;

	if(m_QueuedWeapon == WEAPON_GRENADE)
	{
		if(m_QueuedVacuumMode && !m_VacuumWeaponOwned)
			return;
		if(!m_QueuedVacuumMode && !m_GrenadeWeaponOwned)
		{
			if(!m_QueuedBurbulatorMode || !m_BurbulatorWeaponOwned)
				return;
		}
	}
	else if(m_QueuedWeapon == WEAPON_HAMMER)
	{
		if(m_QueuedHammerMode && !m_SwapHammerWeaponOwned)
			return;
	}
	else if(m_QueuedWeapon == WEAPON_NINJA)
	{
		if(m_QueuedNinjaMode && !m_GorgoneWeaponOwned)
			return;
	}
	else if(m_QueuedWeapon == WEAPON_GUN)
	{
		if(m_QueuedGunMode && !m_TelekinesisWeaponOwned)
			return;
		if(!m_QueuedGunMode && !m_GunWeaponOwned)
			return;
	}
	else if(!m_Core.m_aWeapons[m_QueuedWeapon].m_Got)
		return;

	const int HammerMode = m_QueuedWeapon == WEAPON_HAMMER ? (m_QueuedHammerMode ? 1 : 0) : -1;
	const int LaserMode = m_QueuedWeapon == WEAPON_GRENADE ? (m_QueuedBurbulatorMode ? 2 : (m_QueuedVacuumMode ? 1 : 0)) : -1;
	const int NinjaMode = m_QueuedWeapon == WEAPON_NINJA ? (m_QueuedNinjaMode ? 1 : 0) : -1;
	const int GunMode = m_QueuedWeapon == WEAPON_GUN ? (m_QueuedGunMode ? 1 : 0) : -1;
	SetWeapon(m_QueuedWeapon, LaserMode, NinjaMode, HammerMode, GunMode);
}

void CCharacter::HandleWeaponSwitch()
{
	static constexpr int MAX_OWNED_WEAPON_SLOTS = NUM_WEAPONS + 4;
	int aOwnedWeapons[MAX_OWNED_WEAPON_SLOTS];
	bool aOwnedHammerMode[MAX_OWNED_WEAPON_SLOTS];
	bool aOwnedVacuumMode[MAX_OWNED_WEAPON_SLOTS];
	bool aOwnedBurbulatorMode[MAX_OWNED_WEAPON_SLOTS];
	bool aOwnedNinjaMode[MAX_OWNED_WEAPON_SLOTS];
	bool aOwnedGunMode[MAX_OWNED_WEAPON_SLOTS];
	int NumOwned = 0;

	for(int i = 0; i < NUM_WEAPONS; i++)
	{
		if(i == WEAPON_HAMMER)
		{
			if(m_Core.m_aWeapons[i].m_Got)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = i;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedBurbulatorMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = false;
			}
			if(m_SwapHammerWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = WEAPON_HAMMER;
				aOwnedHammerMode[NumOwned] = true;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = false;
			}
		}
		else if(i == WEAPON_GUN)
		{
			if(m_GunWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = WEAPON_GUN;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = false;
			}
			if(m_TelekinesisWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = WEAPON_GUN;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = true;
			}
		}
		else if(i == WEAPON_GRENADE)
		{
			if(m_GrenadeWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = WEAPON_GRENADE;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = false;
			}
			if(m_VacuumWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = WEAPON_GRENADE;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = true;
				aOwnedBurbulatorMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = false;
			}
			if(m_BurbulatorWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS) break;
				aOwnedWeapons[NumOwned] = WEAPON_GRENADE;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedBurbulatorMode[NumOwned] = true;
				aOwnedNinjaMode[NumOwned] = false;
				aOwnedGunMode[NumOwned++] = false;
			}
		}
		else if(i == WEAPON_NINJA)
		{
			if(m_GorgoneWeaponOwned)
			{
				if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
					break;
				aOwnedWeapons[NumOwned] = WEAPON_NINJA;
				aOwnedHammerMode[NumOwned] = false;
				aOwnedVacuumMode[NumOwned] = false;
				aOwnedNinjaMode[NumOwned] = true;
				aOwnedGunMode[NumOwned++] = false;
			}
		}
		else if(m_Core.m_aWeapons[i].m_Got)
		{
			if(NumOwned >= MAX_OWNED_WEAPON_SLOTS)
				break;
			aOwnedWeapons[NumOwned] = i;
			aOwnedHammerMode[NumOwned] = false;
			aOwnedVacuumMode[NumOwned] = false;
			aOwnedNinjaMode[NumOwned] = false;
			aOwnedGunMode[NumOwned++] = false;
		}
	}

	if(NumOwned == 0)
		return;

	int WantedWeapon = m_QueuedWeapon != -1 ? m_QueuedWeapon : m_Core.m_ActiveWeapon;
	bool WantedHammerMode = m_QueuedWeapon != -1 ? m_QueuedHammerMode : m_SwapHammerWeaponMode;
	bool WantedVacuumMode = m_QueuedWeapon != -1 ? m_QueuedVacuumMode : m_VacuumWeaponMode;
	bool WantedBurbulatorMode = m_QueuedWeapon != -1 ? m_QueuedBurbulatorMode : m_BurbulatorWeaponMode;
	bool WantedNinjaMode = m_QueuedWeapon != -1 ? m_QueuedNinjaMode : m_GorgoneWeaponMode;
	bool WantedGunMode = m_QueuedWeapon != -1 ? m_QueuedGunMode : m_TelekinesisWeaponMode;

	int CurrentIdx = 0;
	for(int i = 0; i < NumOwned; i++)
	{
		if(aOwnedWeapons[i] == WantedWeapon &&
			(aOwnedWeapons[i] != WEAPON_HAMMER || aOwnedHammerMode[i] == WantedHammerMode) &&
			(aOwnedWeapons[i] != WEAPON_GRENADE || aOwnedVacuumMode[i] == WantedVacuumMode) &&
			(aOwnedWeapons[i] != WEAPON_GRENADE || aOwnedBurbulatorMode[i] == WantedBurbulatorMode) &&
			(aOwnedWeapons[i] != WEAPON_NINJA || aOwnedNinjaMode[i] == WantedNinjaMode) &&
			(aOwnedWeapons[i] != WEAPON_GUN || aOwnedGunMode[i] == WantedGunMode))
		{
			CurrentIdx = i;
			break;
		}
	}

	const int NextPresses = CountInput(m_LatestPrevInput.m_NextWeapon, m_LatestInput.m_NextWeapon).m_Presses;
	const int PrevPresses = CountInput(m_LatestPrevInput.m_PrevWeapon, m_LatestInput.m_PrevWeapon).m_Presses;

	if(NextPresses < 128)
	{
		for(int i = 0; i < NextPresses; i++)
			CurrentIdx = (CurrentIdx + 1) % NumOwned;
	}

	if(PrevPresses < 128)
	{
		for(int i = 0; i < PrevPresses; i++)
			CurrentIdx = (CurrentIdx - 1 + NumOwned) % NumOwned;
	}

	if(m_LatestInput.m_WantedWeapon)
	{
		WantedWeapon = m_Input.m_WantedWeapon - 1;
		if(WantedWeapon == WEAPON_HAMMER)
			WantedHammerMode = false;
		if(WantedWeapon == WEAPON_GUN)
		{
			if(m_GunWeaponOwned)
				WantedGunMode = false;
			else if(m_TelekinesisWeaponOwned)
				WantedGunMode = true;
		}
		if(WantedWeapon == WEAPON_GRENADE)
		{
			if(m_GrenadeWeaponOwned)
				WantedVacuumMode = false, WantedBurbulatorMode = false;
			else if(m_VacuumWeaponOwned)
				WantedVacuumMode = true, WantedBurbulatorMode = false;
			else if(m_BurbulatorWeaponOwned)
				WantedVacuumMode = false, WantedBurbulatorMode = true;
		}
		if(WantedWeapon == WEAPON_NINJA && m_GorgoneWeaponOwned)
			WantedNinjaMode = true;
	}
	else if((NextPresses > 0 && NextPresses < 128) || (PrevPresses > 0 && PrevPresses < 128))
	{
		WantedWeapon = aOwnedWeapons[CurrentIdx];
		WantedHammerMode = aOwnedHammerMode[CurrentIdx];
		WantedVacuumMode = aOwnedVacuumMode[CurrentIdx];
		WantedBurbulatorMode = aOwnedBurbulatorMode[CurrentIdx];
		WantedNinjaMode = aOwnedNinjaMode[CurrentIdx];
		WantedGunMode = aOwnedGunMode[CurrentIdx];
	}

	const bool SameHammerMode = WantedWeapon != WEAPON_HAMMER || WantedHammerMode == m_SwapHammerWeaponMode;
	const bool SameLaserMode = WantedWeapon != WEAPON_GRENADE || (WantedVacuumMode == m_VacuumWeaponMode && WantedBurbulatorMode == m_BurbulatorWeaponMode);
	const bool SameNinjaMode = WantedWeapon != WEAPON_NINJA || WantedNinjaMode == m_GorgoneWeaponMode;
	const bool SameGunMode = WantedWeapon != WEAPON_GUN || WantedGunMode == m_TelekinesisWeaponMode;
	const bool CanSelect = WantedWeapon >= 0 && WantedWeapon < NUM_WEAPONS &&
		(WantedWeapon == WEAPON_HAMMER ? (!WantedHammerMode || m_SwapHammerWeaponOwned) :
			WantedWeapon == WEAPON_GUN ? (WantedGunMode ? m_TelekinesisWeaponOwned : m_GunWeaponOwned) :
			WantedWeapon == WEAPON_GRENADE ? (WantedBurbulatorMode ? m_BurbulatorWeaponOwned : (WantedVacuumMode ? m_VacuumWeaponOwned : m_GrenadeWeaponOwned)) :
			WantedWeapon == WEAPON_NINJA ? WantedNinjaMode && m_GorgoneWeaponOwned :
			m_Core.m_aWeapons[WantedWeapon].m_Got);
	if(CanSelect && (WantedWeapon != m_Core.m_ActiveWeapon || !SameHammerMode || !SameLaserMode || !SameNinjaMode || !SameGunMode))
	{
		m_QueuedWeapon = WantedWeapon;
		m_QueuedHammerMode = WantedHammerMode;
		m_QueuedVacuumMode = WantedVacuumMode;
		m_QueuedBurbulatorMode = WantedBurbulatorMode;
		m_QueuedNinjaMode = WantedNinjaMode;
		m_QueuedGunMode = WantedGunMode;
	}

	DoWeaponSwitch();
}

CCharacter *CCharacter::FindSwapHammerTarget(vec2 Direction, bool RequireCastRange)
{
	(void)RequireCastRange;
	if(!IsSwapHammerActive())
		return nullptr;

	CEntity *apEnts[MAX_CLIENTS];
	const int Num = GameServer()->m_World.FindEntities(m_Pos, SwapHammerWeapon::RANGE, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);

	CCharacter *pBestTarget = nullptr;
	float BestAimScore = -2.0f;
	float BestDistance = 0.0f;

	for(int i = 0; i < Num; ++i)
	{
		auto *pTarget = static_cast<CCharacter *>(apEnts[i]);
		if(!pTarget || pTarget == this || !pTarget->IsAlive())
			continue;
		const NETADDR *pSelfAddr = Server()->ClientAddr(m_pPlayer->GetCid());
		const NETADDR *pTargetAddr = Server()->ClientAddr(pTarget->GetPlayer()->GetCid());
		if(pSelfAddr && pTargetAddr && net_addr_comp_noport(pSelfAddr, pTargetAddr) == 0)
			continue;
		if(GameServer()->StealTeeManager()->JailUntil(pTarget->GetPlayer()->GetCid()) > 0)
			continue;
		if(!CanCollide(pTarget->GetPlayer()->GetCid()))
			continue;

		const vec2 ToTarget = pTarget->m_Pos - m_Pos;
		const float Dist = length(ToTarget);
		if(Dist < 0.001f || Dist > SwapHammerWeapon::RANGE)
			continue;

		const float AimScore = dot(normalize(ToTarget), Direction);
		if(AimScore < 0.15f)
			continue;

		if(!pBestTarget || AimScore > BestAimScore + 0.0001f ||
			(std::abs(AimScore - BestAimScore) <= 0.0001f && Dist < BestDistance))
		{
			pBestTarget = pTarget;
			BestAimScore = AimScore;
			BestDistance = Dist;
		}
	}

	return pBestTarget;
}

void CCharacter::SnapSwapHammerMarker(int SnappingClient)
{
	if(!IsSwapHammerActive())
		return;

	const vec2 Direction = normalize(vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY));
	CCharacter *pTarget = FindSwapHammerTarget(Direction, false);
	if(!pTarget)
		return;

	const float AngleStep = pi * 2.0f / (float)SWAP_HAMMER_MARKER_POINTS;
	for(int i = 0; i < SWAP_HAMMER_MARKER_POINTS; i++)
	{
		if(!m_aSwapHammerMarkerSnapIds[i].has_value())
			continue;

		const float Angle = AngleStep * i;
		const vec2 Pos = pTarget->m_Pos + vec2(std::cos(Angle), std::sin(Angle)) * SwapHammerWeapon::MARKER_RADIUS;
		SnapVacuumParticle(SnappingClient, m_aSwapHammerMarkerSnapIds[i].value(), Pos);
	}
}

CCharacter *CCharacter::FindTelekinesisTarget(vec2 CursorPos)
{
	if(GameServer()->StealTeeManager()->Accounts()->IsVanished(m_pPlayer->GetCid()))
		return nullptr;

	CEntity *apEnts[MAX_CLIENTS];
	const int Num = GameWorld()->FindEntities(CursorPos, 80.0f, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
	CCharacter *pBest = nullptr;
	float BestDistance = 80.0f;
	for(int i = 0; i < Num; i++)
	{
		auto *pTarget = static_cast<CCharacter *>(apEnts[i]);
		if(!pTarget || !pTarget->IsAlive() || pTarget == this)
			continue;
		if(pTarget->m_Core.m_Super || pTarget->m_Core.m_Invincible)
			continue;

		const float Dist = distance(pTarget->m_Pos, CursorPos);
		if(Dist < BestDistance)
		{
			BestDistance = Dist;
			pBest = pTarget;
		}
	}
	return pBest;
}

void CCharacter::ReleaseTelekinesisVictim()
{
	if(m_TelekinesisVictimId < 0)
		return;

	CCharacter *pVictim = GameServer()->GetPlayerChar(m_TelekinesisVictimId);
	if(pVictim)
	{
		GameServer()->CreateSound(pVictim->m_Pos, SOUND_WEAPON_SPAWN, pVictim->TeamMask());
	}
	m_TelekinesisVictimId = -1;
	m_TelekinesisHasCursorPos = false;
}

void CCharacter::HandleTelekinesisWeapon()
{
	if(GameServer()->StealTeeManager()->Accounts()->IsVanished(m_pPlayer->GetCid()))
	{
		ReleaseTelekinesisVictim();
		return;
	}

	if(!IsTelekinesisActive())
	{
		ReleaseTelekinesisVictim();
		return;
	}
	if(m_TelekinesisVictimId < 0)
		return;

	CCharacter *pVictim = GameServer()->GetPlayerChar(m_TelekinesisVictimId);
	if(!pVictim || !pVictim->IsAlive() || pVictim == this)
	{
		m_TelekinesisVictimId = -1;
		m_TelekinesisHasCursorPos = false;
		return;
	}

	const vec2 CursorPos = m_pPlayer->m_CameraInfo.ConvertTargetToWorld(m_Pos, vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY));
	m_TelekinesisLastCursorPos = CursorPos;
	m_TelekinesisHasCursorPos = true;

	pVictim->ReleaseHook();
	pVictim->Unfreeze();
	pVictim->SetPosition(CursorPos);
	pVictim->ResetVelocity();
}

void CCharacter::FireWeapon()
{
	const bool IsVanished = GameServer()->StealTeeManager()->Accounts()->IsVanished(m_pPlayer->GetCid());

	if(m_ReloadTimer != 0)
	{
		if(m_LatestInput.m_Fire & 1)
		{
			Antibot()->OnHammerFireReloading(m_pPlayer->GetCid());
		}
		return;
	}

	DoWeaponSwitch();
	vec2 MouseTarget = vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY);
	vec2 Direction = normalize(MouseTarget);
	vec2 CursorWorld = m_pPlayer->m_CameraInfo.ConvertTargetToWorld(m_Pos, MouseTarget);

	bool FullAuto = false;
	if((m_Core.m_ActiveWeapon == WEAPON_GRENADE && !IsVacuumActive()) || m_Core.m_ActiveWeapon == WEAPON_SHOTGUN || m_Core.m_ActiveWeapon == WEAPON_LASER)
		FullAuto = true;
	if(m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN)
		FullAuto = true;
	// allow firing directly after coming out of freeze or being unfrozen
	// by something
	if(m_FrozenLastTick)
		FullAuto = true;

	// don't fire hammer when player is deep and sv_deepfly is disabled
	if(!g_Config.m_SvDeepfly && m_Core.m_ActiveWeapon == WEAPON_HAMMER && m_Core.m_DeepFrozen)
		return;

	// check if we gonna fire
	bool WillFire = false;
	if(CountInput(m_LatestPrevInput.m_Fire, m_LatestInput.m_Fire).m_Presses)
		WillFire = true;

	if(FullAuto && (m_LatestInput.m_Fire & 1) && m_Core.m_ActiveWeapon >= 0 && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		WillFire = true;

	if(!WillFire)
		return;

	if(m_FreezeTime)
	{
		// Timer stuff to avoid shrieking orchestra caused by unfreeze-plasma
		if(m_PainSoundTimer <= 0 && !(m_LatestPrevInput.m_Fire & 1))
		{
			m_PainSoundTimer = 1 * Server()->TickSpeed();
			GameServer()->CreateSound(m_Pos, SOUND_PLAYER_PAIN_LONG, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
		}
		return;
	}

	// check for ammo
	if(m_Core.m_ActiveWeapon < 0 || !m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		return;

	if(IsVacuumActive())
		return;

	vec2 ProjStartPos = m_Pos + Direction * GetProximityRadius() * 0.75f;

	switch(m_Core.m_ActiveWeapon)
	{
	case WEAPON_HAMMER:
	{
		GameServer()->CreateSound(m_Pos, SOUND_HAMMER_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)

		Antibot()->OnHammerFire(m_pPlayer->GetCid());

		if(m_Core.m_HammerHitDisabled)
			break;

		if(IsSwapHammerActive())
		{
			if(IsSwapHammerOnCooldown())
			{
				const int TickSpeed = Server()->TickSpeed();
				if(m_SwapHammerCooldownNoticeTick < 0 || Server()->Tick() - m_SwapHammerCooldownNoticeTick >= TickSpeed)
				{
					const int SecondsLeft = std::max(1, (m_SwapHammerCooldownUntilTick - Server()->Tick() + TickSpeed - 1) / TickSpeed);
					char aBuf[96];
					str_format(aBuf, sizeof(aBuf), "Swap hammer cooldown: %d sec", SecondsLeft);
					GameServer()->SendBroadcast(aBuf, m_pPlayer->GetCid());
					m_SwapHammerCooldownNoticeTick = Server()->Tick();
				}
				m_ReloadTimer = std::max(1, TickSpeed / 5);
				break;
			}

			CCharacter *pBestTarget = FindSwapHammerTarget(Direction, true);
			if(pBestTarget)
			{
				const vec2 SelfPos = m_Pos;
				const vec2 SelfPrevPos = m_PrevPos;
				const vec2 SelfCorePos = m_Core.m_Pos;
				const vec2 SelfSendCorePos = m_SendCore.m_Pos;
				const vec2 SelfReckoningCorePos = m_ReckoningCore.m_Pos;

				ReleaseHook();
				pBestTarget->ReleaseHook();

				SetPosition(pBestTarget->m_Pos);
				m_PrevPos = pBestTarget->m_PrevPos;
				m_Core.m_Pos = pBestTarget->m_Core.m_Pos;
				m_SendCore.m_Pos = pBestTarget->m_SendCore.m_Pos;
				m_ReckoningCore.m_Pos = pBestTarget->m_ReckoningCore.m_Pos;

				pBestTarget->SetPosition(SelfPos);
				pBestTarget->m_PrevPos = SelfPrevPos;
				pBestTarget->m_Core.m_Pos = SelfCorePos;
				pBestTarget->m_SendCore.m_Pos = SelfSendCorePos;
				pBestTarget->m_ReckoningCore.m_Pos = SelfReckoningCorePos;

				GameServer()->StealTeeManager()->RefreshBaseEffects(m_pPlayer->GetCid());
				GameServer()->StealTeeManager()->RefreshBaseEffects(pBestTarget->GetPlayer()->GetCid());

				GameServer()->CreateFinishEffect(m_Pos, TeamMask());
				GameServer()->CreateFinishEffect(pBestTarget->m_Pos, pBestTarget->TeamMask());
				StartSwapHammerCooldown();
				m_SwapHammerCooldownNoticeTick = -1;
				m_ReloadTimer = GetTuning(m_TuneZone)->m_HammerHitFireDelay * Server()->TickSpeed() / 1000;
			}

			break;
		}

		CEntity *apEnts[MAX_CLIENTS];
		int Hits = 0;
		if(GameServer()->StealTeeManager()->OnRouletteHammerFire(this, CursorWorld))
			Hits++;
		else if(GameServer()->StealTeeManager()->TryDropMountedStealTee(this))
			Hits++;
		int Num = GameServer()->m_World.FindEntities(ProjStartPos, GetProximityRadius() * 0.5f, apEnts,
			MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);

		for(int i = 0; i < Num; ++i)
		{
			auto *pTarget = static_cast<CCharacter *>(apEnts[i]);

			if((pTarget == this || (pTarget->IsAlive() && !CanCollide(pTarget->GetPlayer()->GetCid()))))
				continue;

			vec2 Dir;
			if(length(pTarget->m_Pos - m_Pos) > 0.0f)
				Dir = normalize(pTarget->m_Pos - m_Pos);
			else
				Dir = vec2(0.f, -1.f);

			bool Critical = false;
			float Strength = GetTuning(m_TuneZone)->m_HammerStrength *
				GameServer()->StealTeeManager()->HammerHitMultiplier(m_pPlayer->GetCid(), &Critical);

			vec2 HitPos = ProjStartPos;
			if(length(pTarget->m_Pos - ProjStartPos) > 0.0f)
				HitPos = pTarget->m_Pos - normalize(pTarget->m_Pos - ProjStartPos) * GetProximityRadius() * 0.5f;
			if(!IsVanished && Critical)
			{
				GameServer()->CreateExplosionVisual(HitPos, TeamMask());
				GameServer()->CreateSound(HitPos, SOUND_GRENADE_EXPLODE, TeamMask());
			}
			else if(!IsVanished)
				GameServer()->CreateHammerHit(HitPos, TeamMask());

			vec2 Temp = pTarget->m_Core.m_Vel + normalize(Dir + vec2(0.f, -1.1f)) * 10.0f;
			Temp = ClampVel(pTarget->m_MoveRestrictions, Temp);
			Temp -= pTarget->m_Core.m_Vel;
			pTarget->TakeDamage((vec2(0.f, -1.0f) + Temp) * Strength, g_pData->m_Weapons.m_Hammer.m_pBase->m_Damage,
				m_pPlayer->GetCid(), m_Core.m_ActiveWeapon);
			pTarget->Unfreeze();

			Antibot()->OnHammerHit(m_pPlayer->GetCid(), pTarget->GetPlayer()->GetCid());

			Hits++;
		}

		CEntity *apStealTees[MAX_CLIENTS];
		CEntity *apFound[MAX_CLIENTS];
		int StealTeeNum = 0;
		const float SearchRadius = GetProximityRadius() * 1.5f;

		auto AddUniqueStealTee = [&](CEntity *pEntity) {
			if(!pEntity || StealTeeNum >= MAX_CLIENTS)
				return;
			for(int j = 0; j < StealTeeNum; j++)
			{
				if(apStealTees[j] == pEntity)
					return;
			}
			apStealTees[StealTeeNum++] = pEntity;
		};

		int Found = GameServer()->m_World.FindEntities(m_Pos, SearchRadius, apFound, MAX_CLIENTS, CGameWorld::ENTTYPE_STEALTEE);
		for(int i = 0; i < Found; i++)
			AddUniqueStealTee(apFound[i]);
		Found = GameServer()->m_World.FindEntities(ProjStartPos, SearchRadius, apFound, MAX_CLIENTS, CGameWorld::ENTTYPE_STEALTEE);
		for(int i = 0; i < Found; i++)
			AddUniqueStealTee(apFound[i]);

		for(int i = 0; i < StealTeeNum; ++i)
		{
			auto *pStealTee = static_cast<CStealTeeEntity *>(apStealTees[i]);
			if(!pStealTee->CanBeHitBy(m_pPlayer->GetCid()))
				continue;

			const bool Based = pStealTee->State() == CStealTeeEntity::EState::BASED;
			const float MaxReach = Based ? GetProximityRadius() * 2.75f : GetProximityRadius() * 1.35f;
			if(distance(pStealTee->m_Pos, m_Pos) > MaxReach && distance(pStealTee->m_Pos, ProjStartPos) > MaxReach)
				continue;

			vec2 Dir;
			if(length(pStealTee->m_Pos - m_Pos) > 0.0f)
				Dir = normalize(pStealTee->m_Pos - m_Pos);
			else
				Dir = vec2(0.f, -1.f);

			bool Critical = false;
			const float Strength = GetTuning(m_TuneZone)->m_HammerStrength *
				GameServer()->StealTeeManager()->HammerHitMultiplier(m_pPlayer->GetCid(), &Critical);
			vec2 HitPos = ProjStartPos;
			if(length(pStealTee->m_Pos - ProjStartPos) > 0.0f)
				HitPos = pStealTee->m_Pos - normalize(pStealTee->m_Pos - ProjStartPos) * GetProximityRadius() * 0.5f;
			if(!IsVanished && Critical)
			{
				GameServer()->CreateExplosionVisual(HitPos, TeamMask());
				GameServer()->CreateSound(HitPos, SOUND_GRENADE_EXPLODE, TeamMask());
			}
			else if(!IsVanished)
				GameServer()->CreateHammerHit(HitPos, TeamMask());

			const bool CanHammerMove = pStealTee->State() == CStealTeeEntity::EState::FREE ||
				pStealTee->State() == CStealTeeEntity::EState::ABANDONED ||
				(pStealTee->State() == CStealTeeEntity::EState::CLAIMED &&
					pStealTee->CarrierClientId() == m_pPlayer->GetCid());
			if(CanHammerMove)
			{
				vec2 Temp = pStealTee->Core().m_Vel + normalize(Dir + vec2(0.f, -1.1f)) * 10.0f;
				const vec2 Force = (vec2(0.f, -1.0f) + Temp - pStealTee->Core().m_Vel) * Strength;
				pStealTee->Core().m_Vel += Force;
			}

			GameServer()->StealTeeManager()->OnPlayerHammerHit(this, pStealTee);
			Hits++;
		}

		CStealTeeBaseManager *pBases = GameServer()->StealTeeManager()->Bases();
		int ButtonBaseId = pBases->FindBaseIdAtButton(ProjStartPos);
		if(ButtonBaseId < 0)
			ButtonBaseId = pBases->FindBaseIdAtButton(m_Pos);
		if(ButtonBaseId >= 0)
			GameServer()->StealTeeManager()->OnButtonHammerHit(this, ButtonBaseId);
		else
		{
			int DoorBaseId = pBases->FindBaseIdAtDoor(ProjStartPos);
			if(DoorBaseId < 0)
				DoorBaseId = pBases->FindBaseIdAtDoor(m_Pos);
			if(DoorBaseId >= 0)
				GameServer()->StealTeeManager()->OnDoorHammerHit(this, DoorBaseId);
		}

		// if we Hit anything, we have to wait for the reload
		if(Hits)
		{
			float FireDelay = GetTuning(m_TuneZone)->m_HammerHitFireDelay;
			m_ReloadTimer = FireDelay * Server()->TickSpeed() / 1000;
		}
	}
	break;

	case WEAPON_GUN:
	{
		if(IsTelekinesisActive())
		{
			if(m_TelekinesisVictimId >= 0)
			{
				ReleaseTelekinesisVictim();
			}
			else if(CCharacter *pTarget = FindTelekinesisTarget(CursorWorld))
			{
				m_TelekinesisVictimId = pTarget->GetPlayer()->GetCid();
				m_TelekinesisLastCursorPos = CursorWorld;
				m_TelekinesisHasCursorPos = true;
				GameServer()->CreateSound(pTarget->m_Pos, SOUND_WEAPON_SPAWN, pTarget->TeamMask());
			}
			GameServer()->CreateSound(m_Pos, SOUND_GUN_FIRE, TeamMask());
			m_ReloadTimer = std::max(1, Server()->TickSpeed() / 8);
			break;
		}

		if(!m_Core.m_Jetpack || !m_pPlayer->m_NinjaJetpack || m_Core.m_HasTelegunGun)
		{
			int Lifetime = (int)(Server()->TickSpeed() * GetTuning(m_TuneZone)->m_GunLifetime);

			new CProjectile(
				GameWorld(),
				WEAPON_GUN, //Type
				m_pPlayer->GetCid(), //Owner
				ProjStartPos, //Pos
				Direction, //Dir
				Lifetime, //Span
				false, //Freeze
				false, //Explosive
				-1, //SoundImpact
				MouseTarget //InitDir
			);

			GameServer()->CreateSound(m_Pos, SOUND_GUN_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
		}
	}
	break;

	case WEAPON_SHOTGUN:
	{
		float LaserReach = GetTuning(m_TuneZone)->m_LaserReach;

		new CLaser(&GameServer()->m_World, m_Pos, Direction, LaserReach, m_pPlayer->GetCid(), WEAPON_SHOTGUN);
		GameServer()->CreateSound(m_Pos, SOUND_SHOTGUN_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;

	case WEAPON_GRENADE:
	{
		if(IsBurbulatorActive())
		{
			const int CooldownTicks = BurbulatorWeapon::COOLDOWN_SECONDS * Server()->TickSpeed();
			if(m_BurbulatorCooldownUntilTick >= 0 && Server()->Tick() < m_BurbulatorCooldownUntilTick)
			{
				const int Left = std::max(1, (m_BurbulatorCooldownUntilTick - Server()->Tick() + Server()->TickSpeed() - 1) / Server()->TickSpeed());
				if(m_BurbulatorCooldownNoticeTick < 0) { char aBuf[256]; str_format(aBuf, sizeof(aBuf), "Burbulator cooldown: %d sec                                                                                                                                                 ", Left); GameServer()->SendBroadcast(aBuf, m_pPlayer->GetCid()); m_BurbulatorCooldownNoticeTick = Server()->Tick(); }
				m_ReloadTimer = std::max(1, Server()->TickSpeed() / 5); break;
			}
			vec2 ColPos, BeforePos;
			if(CBurbulatorBall::PositionBlocked(GameServer(), ProjStartPos) || GameServer()->Collision()->IntersectLine(m_Pos, ProjStartPos, &ColPos, &BeforePos))
			{
				GameServer()->SendBroadcast("Burbulator: move away from the wall", m_pPlayer->GetCid());
				m_ReloadTimer = std::max(1, Server()->TickSpeed() / 5);
				break;
			}
			new CBurbulatorBall(GameWorld(), ProjStartPos, Direction, m_pPlayer->GetCid());
			GameServer()->CreateSound(m_Pos, SOUND_GRENADE_FIRE, TeamMask());
			m_BurbulatorCooldownUntilTick = Server()->Tick() + CooldownTicks;
			m_BurbulatorCooldownNoticeTick = -1;
			m_ReloadTimer = std::max(1, Server()->TickSpeed() / 5);
			break;
		}
		int Lifetime = (int)(Server()->TickSpeed() * GetTuning(m_TuneZone)->m_GrenadeLifetime);

		new CProjectile(
			GameWorld(),
			WEAPON_GRENADE,
			m_pPlayer->GetCid(),
			ProjStartPos,
			Direction,
			Lifetime,
			false,
			true,
			SOUND_GRENADE_EXPLODE,
			MouseTarget);

		GameServer()->CreateSound(m_Pos, SOUND_GRENADE_FIRE, TeamMask());
	}
	break;

	case WEAPON_LASER:
	{
		float LaserReach = GetTuning(m_TuneZone)->m_LaserReach;

		new CLaser(GameWorld(), m_Pos, Direction, LaserReach, m_pPlayer->GetCid(), WEAPON_LASER);
		GameServer()->CreateSound(m_Pos, SOUND_LASER_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;

	case WEAPON_NINJA:
	{
		if(IsGorgoneActive())
		{
			if(IsGorgoneOnCooldown())
			{
				const int TickSpeed = Server()->TickSpeed();
				if(m_GorgoneCooldownNoticeTick < 0 || Server()->Tick() - m_GorgoneCooldownNoticeTick >= TickSpeed)
				{
					const int SecondsLeft = std::max(1, (m_GorgoneCooldownUntilTick - Server()->Tick() + TickSpeed - 1) / TickSpeed);
					char aBuf[96];
					str_format(aBuf, sizeof(aBuf), "Gorgone cooldown: %d sec", SecondsLeft);
					GameServer()->SendBroadcast(aBuf, m_pPlayer->GetCid());
					m_GorgoneCooldownNoticeTick = Server()->Tick();
				}
				m_ReloadTimer = std::max(1, TickSpeed / 5);
				break;
			}

			new CGorgoneWave(&GameServer()->m_World, m_Pos, m_pPlayer->GetCid());
			GameServer()->CreateSound(m_Pos, SOUND_NINJA_FIRE, TeamMask());
			GameServer()->CreateExplosionVisual(m_Pos, TeamMask());
			StartGorgoneCooldown();
			m_GorgoneCooldownNoticeTick = -1;
			m_ReloadTimer = std::max(1, Server()->TickSpeed() / 2);
			break;
		}

		// reset Hit objects
		m_NumObjectsHit = 0;

		m_Core.m_Ninja.m_ActivationDir = Direction;
		m_Core.m_Ninja.m_CurrentMoveTime = g_pData->m_Weapons.m_Ninja.m_Movetime * Server()->TickSpeed() / 1000;

		// clamp to prevent massive MoveBox calculation lag with SG bug
		m_Core.m_Ninja.m_OldVelAmount = std::clamp(length(m_Core.m_Vel), 0.0f, 6000.0f);

		GameServer()->CreateSound(m_Pos, SOUND_NINJA_FIRE, TeamMask()); // NOLINT(clang-analyzer-unix.Malloc)
	}
	break;
	}

	m_AttackTick = Server()->Tick();

	// -1 is no weapon, handled here so pain sound still plays when firing in freeze
	if(!m_ReloadTimer && m_Core.m_ActiveWeapon != -1)
	{
		m_ReloadTimer = GetTuning(m_TuneZone)->GetWeaponFireDelay(m_Core.m_ActiveWeapon) * Server()->TickSpeed();
	}
}

void CCharacter::HandleWeapons()
{
	//ninja
	HandleNinja();
	HandleJetpack();
	HandleVacuumWeapon();
	HandleTelekinesisWeapon();
	if(IsVacuumActive())
		return;

	if(m_PainSoundTimer > 0)
		m_PainSoundTimer--;

	// check reload timer
	if(m_ReloadTimer)
	{
		m_ReloadTimer--;
		return;
	}

	// fire Weapon, if wanted
	FireWeapon();
}

void CCharacter::GiveNinja()
{
	m_Core.m_Ninja.m_ActivationTick = Server()->Tick();
	SyncNinjaWeaponGot();
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA)
		m_LastWeapon = m_Core.m_ActiveWeapon;
	m_GorgoneWeaponMode = false;
	m_Core.m_ActiveWeapon = WEAPON_NINJA;

	// not used on ddrace
	// GameServer()->CreateSound(m_Pos, SOUND_PICKUP_NINJA, TeamMask());
}

void CCharacter::RemoveNinja()
{
	m_Core.m_Ninja.m_ActivationDir = vec2(0, 0);
	m_Core.m_Ninja.m_ActivationTick = 0;
	m_Core.m_Ninja.m_CurrentMoveTime = 0;
	m_Core.m_Ninja.m_OldVelAmount = 0;
	SyncNinjaWeaponGot();
	m_Core.m_ActiveWeapon = m_GorgoneWeaponOwned ? WEAPON_NINJA : m_LastWeapon;

	SetWeapon(m_Core.m_ActiveWeapon, -1, m_GorgoneWeaponOwned ? 1 : -1);
}

void CCharacter::GiveGorgoneWeapon(bool Remove)
{
	if(Remove)
	{
		m_GorgoneWeaponOwned = false;
		m_GorgoneWeaponMode = false;
		m_GorgoneCooldownUntilTick = -1;
		m_GorgoneCooldownNoticeTick = -1;
		SyncNinjaWeaponGot();
		if(GetActiveWeapon() == WEAPON_NINJA && m_Core.m_Ninja.m_ActivationTick == 0)
			SetWeapon(WEAPON_GUN);
		return;
	}

	m_GorgoneWeaponOwned = true;
	m_GorgoneWeaponMode = true;
	SyncNinjaWeaponGot();
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA || !m_GorgoneWeaponMode || m_Core.m_Ninja.m_ActivationTick != 0)
		SetWeapon(WEAPON_NINJA, -1, 1);
}

void CCharacter::GiveTelekinesisWeapon(bool Remove)
{
	if(Remove)
	{
		m_TelekinesisWeaponOwned = false;
		m_TelekinesisWeaponMode = false;
		m_TelekinesisCooldownUntilTick = -1;
		m_TelekinesisCooldownNoticeTick = -1;
		ReleaseTelekinesisVictim();
		SyncGunWeaponGot();
		if(GetActiveWeapon() == WEAPON_GUN)
		{
			if(m_GunWeaponOwned)
				SetWeapon(WEAPON_GUN, -1, -1, -1, 0);
			else
				SetWeapon(WEAPON_HAMMER);
		}
		return;
	}

	m_TelekinesisWeaponOwned = true;
	m_TelekinesisWeaponMode = true;
	m_TelekinesisCooldownNoticeTick = -1;
	SyncGunWeaponGot();
	SetWeapon(WEAPON_GUN, -1, -1, -1, 1);
}

void CCharacter::GiveSwapHammerWeapon(bool Remove)
{
	if(Remove)
	{
		m_SwapHammerWeaponOwned = false;
		m_SwapHammerWeaponMode = false;
		m_SwapHammerCooldownUntilTick = -1;
		m_SwapHammerCooldownNoticeTick = -1;
		if(GetActiveWeapon() == WEAPON_HAMMER)
			SetWeapon(WEAPON_HAMMER, -1, -1, 0);
		return;
	}

	m_SwapHammerWeaponOwned = true;
	m_SwapHammerWeaponMode = true;
	m_SwapHammerCooldownNoticeTick = -1;
	if(m_Core.m_ActiveWeapon != WEAPON_HAMMER || !m_SwapHammerWeaponMode)
		SetWeapon(WEAPON_HAMMER, -1, -1, 1);
}

void CCharacter::GiveBurbulatorWeapon(bool Remove)
{
	if(Remove)
	{
		m_BurbulatorWeaponOwned = false;
		m_BurbulatorWeaponMode = false;
		m_BurbulatorCooldownUntilTick = -1;
		m_BurbulatorCooldownNoticeTick = -1;
		SyncGrenadeWeaponGot();
		if(GetActiveWeapon() == WEAPON_GRENADE)
			SetWeapon(m_GrenadeWeaponOwned ? WEAPON_GRENADE : WEAPON_GUN);
		return;
	}
	m_BurbulatorWeaponOwned = true;
	m_BurbulatorWeaponMode = true;
	m_VacuumWeaponMode = false;
	m_BurbulatorCooldownNoticeTick = -1;
	SyncGrenadeWeaponGot();
	SetWeapon(WEAPON_GRENADE, 0);
}

void CCharacter::SetEmote(int Emote, int Tick)
{
	m_EmoteType = Emote;
	m_EmoteStop = Tick;
}

int CCharacter::DetermineEyeEmote()
{
	const bool IsFrozen = m_Core.m_DeepFrozen || m_FreezeTime > 0 || m_Core.m_LiveFrozen;
	const bool HasNinjajetpack = m_pPlayer->m_NinjaJetpack && m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN;

	if(GetPlayer()->IsAfk() || GetPlayer()->IsPaused())
		return (m_Core.m_DeepFrozen || m_FreezeTime > 0) ? EMOTE_NORMAL : EMOTE_BLINK;
	if(m_EmoteType != EMOTE_NORMAL) // user manually set an eye emote using /emote
		return m_EmoteType;
	if(IsFrozen)
		return (m_Core.m_DeepFrozen || m_Core.m_LiveFrozen) ? EMOTE_PAIN : EMOTE_BLINK;
	if(HasNinjajetpack && !m_Core.m_DeepFrozen && m_FreezeTime == 0 && !m_Core.m_HasTelegunGun)
		return EMOTE_HAPPY;
	if(5 * Server()->TickSpeed() - ((Server()->Tick() - m_LastAction) % (5 * Server()->TickSpeed())) < 5)
		return EMOTE_BLINK;
	return EMOTE_NORMAL;
}

void CCharacter::OnPredictedInput(const CNetObj_PlayerInput *pNewInput)
{
	// check for changes
	if(mem_comp(&m_SavedInput, pNewInput, sizeof(CNetObj_PlayerInput)) != 0)
		m_LastAction = Server()->Tick();

	// copy new input
	mem_copy(&m_Input, pNewInput, sizeof(m_Input));

	// it is not allowed to aim in the center
	if(m_Input.m_TargetX == 0 && m_Input.m_TargetY == 0)
		m_Input.m_TargetY = -1;

	mem_copy(&m_SavedInput, &m_Input, sizeof(m_SavedInput));
}

void CCharacter::OnDirectInput(const CNetObj_PlayerInput *pNewInput)
{
	mem_copy(&m_LatestPrevInput, &m_LatestInput, sizeof(m_LatestInput));
	mem_copy(&m_LatestInput, pNewInput, sizeof(m_LatestInput));
	m_NumInputs++;

	// it is not allowed to aim in the center
	if(m_LatestInput.m_TargetX == 0 && m_LatestInput.m_TargetY == 0)
		m_LatestInput.m_TargetY = -1;

	Antibot()->OnDirectInput(m_pPlayer->GetCid());

	if(m_NumInputs > 1 && m_pPlayer->GetTeam() != TEAM_SPECTATORS)
	{
		HandleWeaponSwitch();
		FireWeapon();
	}

	mem_copy(&m_LatestPrevPrevInput, &m_LatestPrevInput, sizeof(m_LatestInput));
	mem_copy(&m_LatestPrevInput, &m_LatestInput, sizeof(m_LatestInput));
}

void CCharacter::ReleaseHook()
{
	m_Core.SetHookedPlayer(-1);
	m_Core.m_HookState = HOOK_RETRACTED;
	m_Core.m_TriggeredEvents |= COREEVENT_HOOK_RETRACT;
}

void CCharacter::ResetHook()
{
	ReleaseHook();
	m_Core.m_HookPos = m_Core.m_Pos;
}

void CCharacter::ResetInput()
{
	m_Input.m_Direction = 0;
	// simulate releasing the fire button
	if((m_Input.m_Fire & 1) != 0)
		m_Input.m_Fire++;
	m_Input.m_Fire &= INPUT_STATE_MASK;
	m_Input.m_Jump = 0;
	m_LatestPrevInput = m_LatestInput = m_Input;
}

void CCharacter::PreTick()
{
	if(m_StartTime > Server()->Tick())
	{
		// Prevent the player from getting a negative time
		// The main reason why this can happen is because of time penalty tiles
		// However, other reasons are hereby also excluded
		GameServer()->SendChatTarget(m_pPlayer->GetCid(), "You died of old age");
		Die(m_pPlayer->GetCid(), WEAPON_WORLD);
	}

	if(m_Paused)
		return;

	// set emote
	if(m_EmoteStop < Server()->Tick())
	{
		SetEmote(m_pPlayer->GetDefaultEmote(), -1);
	}

	DDRaceTick();

	Antibot()->OnCharacterTick(m_pPlayer->GetCid());

	m_Core.m_Input = m_Input;
	m_Core.Tick(true, !g_Config.m_SvNoWeakHook);
}

void CCharacter::Tick()
{
	if(g_Config.m_SvNoWeakHook)
	{
		if(m_Paused)
			return;

		m_Core.TickDeferred();
	}
	else
	{
		PreTick();
	}

	if(!m_PrevInput.m_Hook && m_Input.m_Hook && !(m_Core.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_PLAYER))
	{
		Antibot()->OnHookAttach(m_pPlayer->GetCid(), false);
	}

	// handle Weapons
	HandleWeapons();

	DDRacePostCoreTick();

	if(m_Core.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_PLAYER)
	{
		const int HookedPlayer = m_Core.HookedPlayer();
		if(HookedPlayer != -1)
		{
			if(CStealTeeManager::IsVirtualClientId(HookedPlayer))
			{
				GameServer()->StealTeeManager()->OnPlayerHooked(m_pPlayer->GetCid(), HookedPlayer);
			}
			else if(GameServer()->m_apPlayers[HookedPlayer] && GameServer()->m_apPlayers[HookedPlayer]->GetTeam() != TEAM_SPECTATORS)
			{
				Antibot()->OnHookAttach(m_pPlayer->GetCid(), true);
			}
		}
	}

	// Previnput
	m_PrevInput = m_Input;

	m_PrevPos = m_Core.m_Pos;
}

void CCharacter::TickDeferred()
{
	// advance the dummy
	{
		CWorldCore TempWorld;
		m_ReckoningCore.Init(&TempWorld, Collision(), &Teams()->m_Core);
		m_ReckoningCore.m_Id = m_pPlayer->GetCid();
		m_ReckoningCore.m_Tuning = CTuningParams();
		m_ReckoningCore.Tick(false);
		m_ReckoningCore.Move();
		m_ReckoningCore.Quantize();
	}

	//lastsentcore
	vec2 StartPos = m_Core.m_Pos;
	vec2 StartVel = m_Core.m_Vel;
	bool StuckBefore = Collision()->TestBox(m_Core.m_Pos, CCharacterCore::PhysicalSizeVec2());

	m_Core.m_Id = m_pPlayer->GetCid();
	if(m_VacuumHolderId >= 0)
	{
		CCharacter *pHolder = GameServer()->GetPlayerChar(m_VacuumHolderId);
		if(pHolder && pHolder->IsAlive() && pHolder->m_VacuumVictimId == m_pPlayer->GetCid())
			pHolder->HoldVacuumVictim(pHolder->GetVacuumDirection(false));
		else
			ResetVacuumHeldState(nullptr, false);
	}
	if(m_VacuumPulledById >= 0 && !m_VacuumLaunched)
	{
		CCharacter *pPuller = GameServer()->GetPlayerChar(m_VacuumPulledById);
		if(!pPuller || !pPuller->IsAlive() || !pPuller->IsVacuumActive())
			StopVacuumPull();
	}
	const bool VacuumControlled = m_VacuumHolderId >= 0 || (m_VacuumPulledById >= 0 && !m_VacuumLaunched);
	if(VacuumControlled)
		m_Core.m_Vel = vec2(0.0f, 0.0f);
	else
	{
		m_Core.Move();
		ClipMovementAtClosedBaseDoor(StartPos, &m_Core.m_Pos, &m_Core.m_Vel);
	}
	bool StuckAfterMove = Collision()->TestBox(m_Core.m_Pos, CCharacterCore::PhysicalSizeVec2());
	m_Core.Quantize();
	bool StuckAfterQuant = Collision()->TestBox(m_Core.m_Pos, CCharacterCore::PhysicalSizeVec2());
	m_Pos = m_Core.m_Pos;
	HandleVacuumLaunchCollision();

	if(m_VacuumVictimId >= 0 && IsVacuumActive())
		SyncVacuumHoldPosition();

	if(!StuckBefore && (StuckAfterMove || StuckAfterQuant))
	{
		// Hackish solution to get rid of strict-aliasing warning
		union
		{
			float f;
			unsigned u;
		} StartPosX, StartPosY, StartVelX, StartVelY;

		StartPosX.f = StartPos.x;
		StartPosY.f = StartPos.y;
		StartVelX.f = StartVel.x;
		StartVelY.f = StartVel.y;

		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "STUCK!!! %d %d %d %f %f %f %f %x %x %x %x",
			StuckBefore,
			StuckAfterMove,
			StuckAfterQuant,
			StartPos.x, StartPos.y,
			StartVel.x, StartVel.y,
			StartPosX.u, StartPosY.u,
			StartVelX.u, StartVelY.u);
		GameServer()->Console()->Print(IConsole::OUTPUT_LEVEL_DEBUG, "game", aBuf);
	}

	{
		int Events = m_Core.m_TriggeredEvents;
		int CID = m_pPlayer->GetCid();

		// Some sounds are triggered client-side for the acting player (or for all players on Sixup)
		// so we need to avoid duplicating them
		CClientMask TeamMaskExceptSelfAndSixup = Teams()->TeamMask(Team(), CID, CID, CGameContext::FLAG_SIX);
		// Some are triggered client-side but only on Sixup
		CClientMask TeamMaskExceptSixup = Teams()->TeamMask(Team(), -1, CID, CGameContext::FLAG_SIX);

		if(Events & COREEVENT_GROUND_JUMP)
			GameServer()->CreateSound(m_Pos, SOUND_PLAYER_JUMP, TeamMaskExceptSelfAndSixup);

		if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_ATTACH_PLAYER, TeamMaskExceptSixup);

		if(Events & COREEVENT_HOOK_ATTACH_GROUND)
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_ATTACH_GROUND, TeamMaskExceptSelfAndSixup);

		if(Events & COREEVENT_HOOK_HIT_NOHOOK)
			GameServer()->CreateSound(m_Pos, SOUND_HOOK_NOATTACH, TeamMaskExceptSelfAndSixup);

		if(Events & COREEVENT_GROUND_JUMP)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_GROUND_JUMP;
		if(Events & COREEVENT_AIR_JUMP)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_AIR_JUMP;
		if(Events & COREEVENT_HOOK_ATTACH_PLAYER)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_HOOK_ATTACH_PLAYER;
		if(Events & COREEVENT_HOOK_ATTACH_GROUND)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_HOOK_ATTACH_GROUND;
		if(Events & COREEVENT_HOOK_HIT_NOHOOK)
			m_TriggeredEvents7 |= protocol7::COREEVENTFLAG_HOOK_HIT_NOHOOK;
	}

	if(m_pPlayer->GetTeam() == TEAM_SPECTATORS)
	{
		m_Pos.x = m_Input.m_TargetX;
		m_Pos.y = m_Input.m_TargetY;
	}

	// update the m_SendCore if needed
	{
		CNetObj_Character Predicted;
		CNetObj_Character Current;
		mem_zero(&Predicted, sizeof(Predicted));
		mem_zero(&Current, sizeof(Current));
		m_ReckoningCore.Write(&Predicted);
		m_Core.Write(&Current);

		// only allow dead reckoning for a top of 3 seconds
		if(m_Core.m_Reset || m_ReckoningTick + Server()->TickSpeed() * 3 < Server()->Tick() || mem_comp(&Predicted, &Current, sizeof(CNetObj_Character)) != 0)
		{
			m_ReckoningTick = Server()->Tick();
			m_SendCore = m_Core;
			m_ReckoningCore = m_Core;
			m_Core.m_Reset = false;
		}
	}
}

void CCharacter::TickPaused()
{
	++m_AttackTick;
	++m_DamageTakenTick;
	++m_Core.m_Ninja.m_ActivationTick;
	++m_ReckoningTick;
	if(m_LastAction != -1)
		++m_LastAction;
	if(m_Core.m_ActiveWeapon >= 0 && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_AmmoRegenStart > -1)
		++m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_AmmoRegenStart;
	if(m_EmoteStop > -1)
		++m_EmoteStop;
}

bool CCharacter::IncreaseHealth(int Amount)
{
	if(m_Health >= 10)
		return false;
	m_Health = std::clamp(m_Health + Amount, 0, 10);
	return true;
}

bool CCharacter::IncreaseArmor(int Amount)
{
	if(m_Armor >= 10)
		return false;
	m_Armor = std::clamp(m_Armor + Amount, 0, 10);
	return true;
}

void CCharacter::StopRecording()
{
	if(Server()->IsRecording(m_pPlayer->GetCid()))
	{
		CPlayerData *pData = GameServer()->Score()->PlayerData(m_pPlayer->GetCid());

		if(pData->m_RecordStopTick - Server()->Tick() <= Server()->TickSpeed() && pData->m_RecordStopTick != -1)
			Server()->SaveDemo(m_pPlayer->GetCid(), pData->m_RecordFinishTime);
		else
			Server()->StopRecord(m_pPlayer->GetCid());

		pData->m_RecordStopTick = -1;
	}
}

void CCharacter::Die(int Killer, int Weapon, bool SendKillMsg)
{
	ReleaseVacuumVictim(false);
	ReleaseVacuumPullEffects();

	m_pPlayer->m_VacuumCooldownUntilTick = m_VacuumCooldownUntilTick;
	m_pPlayer->m_GorgoneCooldownUntilTick = m_GorgoneCooldownUntilTick;
	m_pPlayer->m_TelekinesisCooldownUntilTick = m_TelekinesisCooldownUntilTick;
	m_pPlayer->m_SwapHammerCooldownUntilTick = m_SwapHammerCooldownUntilTick;
	m_pPlayer->m_BurbulatorCooldownUntilTick = m_BurbulatorCooldownUntilTick;

	if(Killer != WEAPON_GAME && m_SetSavePos[RESCUEMODE_AUTO])
		GetPlayer()->m_LastDeath = m_RescueTee[RESCUEMODE_AUTO];
	StopRecording();
	int ModeSpecial = GameServer()->m_pController->OnCharacterDeath(this, GameServer()->m_apPlayers[Killer], Weapon);

	log_info("game", "kill killer='%d:%s' victim='%d:%s' weapon=%d special=%d",
		Killer, Server()->ClientName(Killer),
		m_pPlayer->GetCid(), Server()->ClientName(m_pPlayer->GetCid()), Weapon, ModeSpecial);

	if(SendKillMsg)
	{
		SendDeathMessageIfNotInLockedTeam(Killer, Weapon, ModeSpecial);
	}

	// a nice sound, and bursting tee death effect
	GameServer()->CreateSound(m_Pos, SOUND_PLAYER_DIE, TeamMask());
	GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), TeamMask());

	// this is to rate limit respawning to 3 secs
	m_pPlayer->m_PreviousDieTick = m_pPlayer->m_DieTick;
	m_pPlayer->m_DieTick = Server()->Tick();

	m_Alive = false;
	SetSolo(false);

	GameServer()->StealTeeManager()->OnPlayerDeath(m_pPlayer->GetCid());

	GameServer()->m_World.RemoveEntity(this);
	GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = nullptr;
	Teams()->OnCharacterDeath(GetPlayer()->GetCid(), Weapon);
	CancelSwapRequests();
}

bool CCharacter::TakeDamage(vec2 Force, int Dmg, int From, int Weapon)
{
	if(GameServer()->StealTeeManager()->Accounts()->IsVanished(m_pPlayer->GetCid()) ||
		(From >= 0 && From < SERVER_MAX_CLIENTS && GameServer()->StealTeeManager()->Accounts()->IsVanished(From)))
		return false;

	if(Dmg)
	{
		SetEmote(EMOTE_PAIN, Server()->Tick() + 500 * Server()->TickSpeed() / 1000);
	}

	vec2 Temp = m_Core.m_Vel + Force;
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, Temp);

	return true;
}

void CCharacter::SendDeathMessageIfNotInLockedTeam(int Killer, int Weapon, int ModeSpecial)
{
	if((Team() == TEAM_FLOCK || Teams()->TeamFlock(Team()) || Teams()->TeamSize(Team()) == 1 || Teams()->GetTeamState(Team()) == ETeamState::OPEN || !Teams()->TeamLocked(Team())))
	{
		CNetMsg_Sv_KillMsg Msg;
		Msg.m_Killer = Killer;
		Msg.m_Victim = m_pPlayer->GetCid();
		Msg.m_Weapon = Weapon;
		Msg.m_ModeSpecial = ModeSpecial;
		Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, -1);
	}
}

void CCharacter::CancelSwapRequests()
{
	for(auto &pPlayer : GameServer()->m_apPlayers)
	{
		if(pPlayer && pPlayer->m_SwapTargetsClientId == GetPlayer()->GetCid())
			pPlayer->m_SwapTargetsClientId = -1;
	}
	GetPlayer()->m_SwapTargetsClientId = -1;
}

void CCharacter::SnapCharacter(int SnappingClient, int Id)
{
	int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	CCharacterCore *pCore;
	int Weapon = m_Core.m_ActiveWeapon, AmmoCount = 0,
	    Health = 0, Armor = 0;
	int Emote = DetermineEyeEmote();
	int Tick;
	if(!m_ReckoningTick || GameServer()->m_pController->IsGamePaused())
	{
		Tick = 0;
		pCore = &m_Core;
	}
	else
	{
		Tick = m_ReckoningTick;
		pCore = &m_SendCore;
	}

	// use ninja graphic for old clients if player is frozen
	if((m_Core.m_DeepFrozen || m_FreezeTime > 0) && SnappingClientVersion < VERSION_DDNET_NEW_HUD)
		Weapon = WEAPON_NINJA;

	// solo, collision, jetpack and ninjajetpack prediction
	if(m_pPlayer->GetCid() == SnappingClient)
	{
		int Faketuning = 0;
		if(m_pPlayer->GetClientVersion() < VERSION_DDNET_NEW_HUD)
		{
			if(m_Core.m_Jetpack && Weapon != WEAPON_NINJA)
				Faketuning |= FAKETUNE_JETPACK;
			if(m_Core.m_Solo)
				Faketuning |= FAKETUNE_SOLO;
			if(m_Core.m_HammerHitDisabled)
				Faketuning |= FAKETUNE_NOHAMMER;
			if(m_Core.m_CollisionDisabled)
				Faketuning |= FAKETUNE_NOCOLL;
			if(m_Core.m_HookHitDisabled)
				Faketuning |= FAKETUNE_NOHOOK;
			if(!m_Core.m_EndlessJump && m_Core.m_Jumps == 0)
				Faketuning |= FAKETUNE_NOJUMP;
		}
		if(Faketuning != m_NeededFaketuning)
		{
			m_NeededFaketuning = Faketuning;
			GameServer()->SendTuningParams(m_pPlayer->GetCid(), m_TuneZone); // update tunings
		}
	}

	// use ninja graphic and set ammo count if player has ninjajetpack
	if(m_pPlayer->m_NinjaJetpack && m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN && !m_Core.m_DeepFrozen && m_FreezeTime == 0 && !m_Core.m_HasTelegunGun)
	{
		Weapon = WEAPON_NINJA;
		AmmoCount = 10;
	}

	if(m_pPlayer->GetCid() == SnappingClient || SnappingClient == SERVER_DEMO_CLIENT ||
		(!g_Config.m_SvStrictSpectateMode && GameServer()->m_apPlayers[SnappingClient] &&
			m_pPlayer->GetCid() == GameServer()->m_apPlayers[SnappingClient]->SpectatorId()))
	{
		Health = m_Health;
		Armor = m_Armor;
		AmmoCount = (m_FreezeTime == 0 && m_Core.m_ActiveWeapon >= 0) ? m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo : 0;
	}

	if(!Server()->IsSixup(SnappingClient))
	{
		CNetObj_Character Character = {};

		pCore->Write(&Character);

		Character.m_Tick = Tick;
		Character.m_Emote = Emote;

		if(Character.m_HookedPlayer != -1)
		{
			if(!Server()->Translate(Character.m_HookedPlayer, SnappingClient))
				Character.m_HookedPlayer = -1;
		}

		Character.m_AttackTick = m_AttackTick;
		Character.m_Direction = m_Input.m_Direction;
		Character.m_Weapon = Weapon;
		Character.m_AmmoCount = AmmoCount;
		Character.m_Health = Health;
		Character.m_Armor = Armor;
		Character.m_PlayerFlags = GetPlayer()->m_PlayerFlags;

		Server()->SnapNewItem(Id, Character);
	}
	else
	{
		protocol7::CNetObj_Character Character = {};

		pCore->Write(reinterpret_cast<CNetObj_CharacterCore *>(static_cast<protocol7::CNetObj_CharacterCore *>(&Character)));
		if(Character.m_Angle > (int)(pi * 256.0f))
		{
			Character.m_Angle -= (int)(2.0f * pi * 256.0f);
		}

		// m_HookTick can be negative when using the hook_duration tune, which 0.7 clients
		// will consider invalid. https://github.com/ddnet/ddnet/issues/3915
		Character.m_HookTick = std::max(0, Character.m_HookTick);

		Character.m_Tick = Tick;
		Character.m_Emote = Emote;
		Character.m_AttackTick = m_AttackTick;
		Character.m_Direction = m_Input.m_Direction;
		Character.m_Weapon = Weapon;
		Character.m_AmmoCount = AmmoCount;

		if(m_FreezeTime > 0 || m_Core.m_DeepFrozen)
			Character.m_AmmoCount = m_Core.m_FreezeStart + g_Config.m_SvFreezeDelay * Server()->TickSpeed();
		else if(Weapon == WEAPON_NINJA)
			Character.m_AmmoCount = m_Core.m_Ninja.m_ActivationTick + g_pData->m_Weapons.m_Ninja.m_Duration * Server()->TickSpeed() / 1000;

		Character.m_Health = Health;
		Character.m_Armor = Armor;
		Character.m_TriggeredEvents = m_TriggeredEvents7;

		Server()->SnapNewItem(Id, Character);
	}
}

bool CCharacter::CanSnapCharacter(int SnappingClient)
{
	if(SnappingClient == SERVER_DEMO_CLIENT)
		return true;

	CCharacter *pSnapChar = GameServer()->GetPlayerChar(SnappingClient);
	CPlayer *pSnapPlayer = GameServer()->m_apPlayers[SnappingClient];
	if(!pSnapPlayer)
		return false;
	if(GameServer()->StealTeeManager()->Accounts()->IsVanished(SnappingClient))
		return true;

	if(pSnapPlayer->GetTeam() == TEAM_SPECTATORS || pSnapPlayer->IsPaused())
	{
		if(pSnapPlayer->SpectatorId() != SPEC_FREEVIEW && !CanCollide(pSnapPlayer->SpectatorId()) && (pSnapPlayer->m_ShowOthers == SHOW_OTHERS_OFF || (pSnapPlayer->m_ShowOthers == SHOW_OTHERS_ONLY_TEAM && !SameTeam(pSnapPlayer->SpectatorId()))))
			return false;
		else if(pSnapPlayer->SpectatorId() == SPEC_FREEVIEW && !CanCollide(SnappingClient) && pSnapPlayer->m_SpecTeam && !SameTeam(SnappingClient))
			return false;
	}
	else if(pSnapChar && !pSnapChar->m_Core.m_Super && !CanCollide(SnappingClient) && (pSnapPlayer->m_ShowOthers == SHOW_OTHERS_OFF || (pSnapPlayer->m_ShowOthers == SHOW_OTHERS_ONLY_TEAM && !SameTeam(SnappingClient))))
		return false;

	return true;
}

bool CCharacter::IsSnappingCharacterInView(int SnappingClientId)
{
	int Id = m_pPlayer->GetCid();

	// A player may not be clipped away if their hook or a hook attached to them is in the field of view
	bool PlayerAndHookNotInView = NetworkClippedLine(SnappingClientId, m_Pos, m_Core.m_HookPos);
	bool AttachedHookInView = false;
	if(PlayerAndHookNotInView)
	{
		for(const auto &AttachedPlayerId : m_Core.m_AttachedPlayers)
		{
			const CCharacter *pOtherPlayer = GameServer()->GetPlayerChar(AttachedPlayerId);
			if(pOtherPlayer && pOtherPlayer->m_Core.HookedPlayer() == Id)
			{
				if(!NetworkClippedLine(SnappingClientId, m_Pos, pOtherPlayer->m_Pos))
				{
					AttachedHookInView = true;
					break;
				}
			}
		}
	}
	if(PlayerAndHookNotInView && !AttachedHookInView)
	{
		return false;
	}
	return true;
}

void CCharacter::Snap(int SnappingClient)
{
	if(m_pPlayer->GetCid() != SnappingClient && GameServer()->StealTeeManager()->Accounts()->IsVanished(m_pPlayer->GetCid()))
	{
		const SStealTeeAccount *pViewerAcc = SnappingClient >= 0 ? GameServer()->StealTeeManager()->Accounts()->GetByClient(SnappingClient) : nullptr;
		const bool ViewerIsStaff = SnappingClient >= 0 && (Server()->IsRconAuthed(SnappingClient) ||
			(pViewerAcc && pViewerAcc->m_RconRole != EStealTeeAccountRole::NONE));
		if(!ViewerIsStaff)
			return;
	}

	int Id = m_pPlayer->GetCid();

	if(!Server()->Translate(Id, SnappingClient))
		return;

	if(!CanSnapCharacter(SnappingClient))
	{
		return;
	}

	// always snap the snapping client, even if it is not in view
	if(!IsSnappingCharacterInView(SnappingClient) && Id != SnappingClient)
		return;

	SnapCharacter(SnappingClient, Id);

	CNetObj_DDNetCharacter DDNetCharacter = {};

	DDNetCharacter.m_Flags = 0;
	if(m_Core.m_Solo)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SOLO;
	if(m_Core.m_Super)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SUPER;
	if(m_Core.m_Invincible)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_INVINCIBLE;
	if(m_Core.m_EndlessHook)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_ENDLESS_HOOK;
	if(m_Core.m_CollisionDisabled || !GetTuning(m_TuneZone)->m_PlayerCollision)
	{
		if(!VacuumPassThroughHidden())
			DDNetCharacter.m_Flags |= CHARACTERFLAG_COLLISION_DISABLED;
	}
	if(m_Core.m_HookHitDisabled || !GetTuning(m_TuneZone)->m_PlayerHooking)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HOOK_HIT_DISABLED;
	if(m_Core.m_EndlessJump)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_ENDLESS_JUMP;
	if(m_Core.m_Jetpack)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_JETPACK;
	if(m_Core.m_HammerHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_HAMMER_HIT_DISABLED;
	if(m_Core.m_ShotgunHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_SHOTGUN_HIT_DISABLED;
	if(m_Core.m_GrenadeHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_GRENADE_HIT_DISABLED;
	if(m_Core.m_LaserHitDisabled)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_LASER_HIT_DISABLED;
	if(m_Core.m_HasTelegunGun)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TELEGUN_GUN;
	if(m_Core.m_HasTelegunGrenade)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TELEGUN_GRENADE;
	if(m_Core.m_HasTelegunLaser)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TELEGUN_LASER;
	if(m_Core.m_aWeapons[WEAPON_HAMMER].m_Got)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_WEAPON_HAMMER;
	if(m_Core.m_aWeapons[WEAPON_GUN].m_Got)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_WEAPON_GUN;
	if(m_Core.m_aWeapons[WEAPON_SHOTGUN].m_Got)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_WEAPON_SHOTGUN;
	if(m_Core.m_aWeapons[WEAPON_GRENADE].m_Got)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_WEAPON_GRENADE;
	if(m_Core.m_aWeapons[WEAPON_LASER].m_Got)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_WEAPON_LASER;
	if(m_Core.m_ActiveWeapon == WEAPON_NINJA)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_WEAPON_NINJA;
	if(m_Core.m_LiveFrozen)
		DDNetCharacter.m_Flags |= CHARACTERFLAG_MOVEMENTS_DISABLED;

	if(SnappingClient == m_pPlayer->GetCid())
		SnapSwapHammerMarker(SnappingClient);

	DDNetCharacter.m_FreezeEnd = m_Core.m_DeepFrozen ? -1 : (m_FreezeTime == 0 ? 0 : Server()->Tick() + m_FreezeTime);
	DDNetCharacter.m_Jumps = m_Core.m_Jumps;
	DDNetCharacter.m_TeleCheckpoint = m_TeleCheckpoint;
	DDNetCharacter.m_StrongWeakId = m_StrongWeakId;

	// Display Information
	DDNetCharacter.m_JumpedTotal = m_Core.m_JumpedTotal;
	DDNetCharacter.m_NinjaActivationTick = m_Core.m_Ninja.m_ActivationTick;
	DDNetCharacter.m_FreezeStart = m_Core.m_FreezeStart;
	if(m_Core.m_IsInFreeze)
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_IN_FREEZE;
	}
	if(Teams()->IsPractice(Team()))
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_PRACTICE_MODE;
	}
	if(Teams()->TeamLocked(Team()))
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_LOCK_MODE;
	}
	if(Teams()->TeamFlock(Team()))
	{
		DDNetCharacter.m_Flags |= CHARACTERFLAG_TEAM0_MODE;
	}
	DDNetCharacter.m_TargetX = m_Core.m_Input.m_TargetX;
	DDNetCharacter.m_TargetY = m_Core.m_Input.m_TargetY;

	// OVERRIDE_NONE is the default value, the object is zeroed, so it would incorrectly become 0
	DDNetCharacter.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;

	Server()->SnapNewItem(Id, DDNetCharacter);

	for(int i = 0; i < m_VacuumParticleCount; i++)
	{
		if(!m_aVacuumParticleSnapIds[i].has_value())
			continue;
		const vec2 Pos = m_aVacuumParticles[i].m_Pos;
		if(NetworkClipped(SnappingClient, Pos))
			continue;
		SnapVacuumParticle(SnappingClient, m_aVacuumParticleSnapIds[i].value(), Pos);
	}
}

void CCharacter::PostGlobalSnap()
{
	m_TriggeredEvents7 = 0;
}

// DDRace

bool CCharacter::CanCollide(int ClientId)
{
	return Teams()->m_Core.CanCollide(GetPlayer()->GetCid(), ClientId);
}
bool CCharacter::SameTeam(int ClientId)
{
	return Teams()->m_Core.SameTeam(GetPlayer()->GetCid(), ClientId);
}

int CCharacter::Team()
{
	return Teams()->m_Core.Team(m_pPlayer->GetCid());
}

void CCharacter::FillAntibot(CAntibotCharacterData *pData)
{
	pData->m_Pos = m_Pos;
	pData->m_Vel = m_Core.m_Vel;
	pData->m_Angle = m_Core.m_Angle;
	pData->m_HookedPlayer = m_Core.HookedPlayer();
	pData->m_SpawnTick = m_SpawnTick;
	pData->m_WeaponChangeTick = m_WeaponChangeTick;

	// 0
	pData->m_aLatestInputs[0].m_Direction = m_LatestInput.m_Direction;
	pData->m_aLatestInputs[0].m_TargetX = m_LatestInput.m_TargetX;
	pData->m_aLatestInputs[0].m_TargetY = m_LatestInput.m_TargetY;
	pData->m_aLatestInputs[0].m_Jump = m_LatestInput.m_Jump;
	pData->m_aLatestInputs[0].m_Fire = m_LatestInput.m_Fire;
	pData->m_aLatestInputs[0].m_Hook = m_LatestInput.m_Hook;
	pData->m_aLatestInputs[0].m_PlayerFlags = m_LatestInput.m_PlayerFlags;
	pData->m_aLatestInputs[0].m_WantedWeapon = m_LatestInput.m_WantedWeapon;
	pData->m_aLatestInputs[0].m_NextWeapon = m_LatestInput.m_NextWeapon;
	pData->m_aLatestInputs[0].m_PrevWeapon = m_LatestInput.m_PrevWeapon;

	// 1
	pData->m_aLatestInputs[1].m_Direction = m_LatestPrevInput.m_Direction;
	pData->m_aLatestInputs[1].m_TargetX = m_LatestPrevInput.m_TargetX;
	pData->m_aLatestInputs[1].m_TargetY = m_LatestPrevInput.m_TargetY;
	pData->m_aLatestInputs[1].m_Jump = m_LatestPrevInput.m_Jump;
	pData->m_aLatestInputs[1].m_Fire = m_LatestPrevInput.m_Fire;
	pData->m_aLatestInputs[1].m_Hook = m_LatestPrevInput.m_Hook;
	pData->m_aLatestInputs[1].m_PlayerFlags = m_LatestPrevInput.m_PlayerFlags;
	pData->m_aLatestInputs[1].m_WantedWeapon = m_LatestPrevInput.m_WantedWeapon;
	pData->m_aLatestInputs[1].m_NextWeapon = m_LatestPrevInput.m_NextWeapon;
	pData->m_aLatestInputs[1].m_PrevWeapon = m_LatestPrevInput.m_PrevWeapon;

	// 2
	pData->m_aLatestInputs[2].m_Direction = m_LatestPrevPrevInput.m_Direction;
	pData->m_aLatestInputs[2].m_TargetX = m_LatestPrevPrevInput.m_TargetX;
	pData->m_aLatestInputs[2].m_TargetY = m_LatestPrevPrevInput.m_TargetY;
	pData->m_aLatestInputs[2].m_Jump = m_LatestPrevPrevInput.m_Jump;
	pData->m_aLatestInputs[2].m_Fire = m_LatestPrevPrevInput.m_Fire;
	pData->m_aLatestInputs[2].m_Hook = m_LatestPrevPrevInput.m_Hook;
	pData->m_aLatestInputs[2].m_PlayerFlags = m_LatestPrevPrevInput.m_PlayerFlags;
	pData->m_aLatestInputs[2].m_WantedWeapon = m_LatestPrevPrevInput.m_WantedWeapon;
	pData->m_aLatestInputs[2].m_NextWeapon = m_LatestPrevPrevInput.m_NextWeapon;
	pData->m_aLatestInputs[2].m_PrevWeapon = m_LatestPrevPrevInput.m_PrevWeapon;
}

void CCharacter::HandleBroadcast()
{
	CPlayerData *pData = GameServer()->Score()->PlayerData(m_pPlayer->GetCid());

	if(m_DDRaceState == ERaceState::STARTED && m_pPlayer->GetClientVersion() == VERSION_VANILLA && !Server()->IsSixup(m_pPlayer->GetCid()) &&
		m_LastTimeCpBroadcasted != m_LastTimeCp && m_LastTimeCp > -1 &&
		m_TimeCpBroadcastEndTick > Server()->Tick() && pData->m_BestTime && pData->m_aBestTimeCp[m_LastTimeCp] != 0)
	{
		char aBroadcast[128];
		float Diff = m_aCurrentTimeCp[m_LastTimeCp] - pData->m_aBestTimeCp[m_LastTimeCp];
		str_format(aBroadcast, sizeof(aBroadcast), "Checkpoint | Diff : %+5.2f", Diff);
		GameServer()->SendBroadcast(aBroadcast, m_pPlayer->GetCid());
		m_LastTimeCpBroadcasted = m_LastTimeCp;
		m_LastBroadcast = Server()->Tick();
	}
	else if((m_pPlayer->m_TimerType == CPlayer::TIMERTYPE_BROADCAST || m_pPlayer->m_TimerType == CPlayer::TIMERTYPE_GAMETIMER_AND_BROADCAST) && m_DDRaceState == ERaceState::STARTED && m_LastBroadcast + Server()->TickSpeed() * g_Config.m_SvTimeInBroadcastInterval <= Server()->Tick())
	{
		char aBuf[32];
		int Time = (int64_t)100 * ((float)(Server()->Tick() - m_StartTime) / ((float)Server()->TickSpeed()));
		str_time(Time, ETimeFormat::HOURS, aBuf, sizeof(aBuf));
		GameServer()->SendBroadcast(aBuf, m_pPlayer->GetCid(), false);
		m_LastTimeCpBroadcasted = m_LastTimeCp;
		m_LastBroadcast = Server()->Tick();
	}
}

void CCharacter::HandleSkippableTiles(int Index)
{
	// handle death-tiles and leaving gamelayer
	if((Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
		   Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH) &&
		!m_Core.m_Super && !m_Core.m_Invincible && !(Team() && Teams()->TeeFinished(m_pPlayer->GetCid())))
	{
		if(Teams()->IsPractice(Team()))
		{
			Freeze();
			// Rate limit death effects to once per second
			if(Server()->Tick() - m_pPlayer->m_DieTick >= Server()->TickSpeed())
			{
				m_pPlayer->m_DieTick = Server()->Tick();
				GameServer()->CreateSound(m_Pos, SOUND_PLAYER_DIE, TeamMask());
				GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), TeamMask());
			}
		}
		else
		{
			Die(m_pPlayer->GetCid(), WEAPON_WORLD);
			return;
		}
	}

	if(GameLayerClipped(m_Pos))
	{
		Die(m_pPlayer->GetCid(), WEAPON_WORLD);
		return;
	}

	if(Index < 0)
		return;

	// handle speedup tiles
	if(Collision()->IsSpeedup(Index))
	{
		vec2 Direction, TempVel = m_Core.m_Vel;
		int Force, Type, MaxSpeed = 0;
		Collision()->GetSpeedup(Index, &Direction, &Force, &MaxSpeed, &Type);

		if(Type == TILE_SPEED_BOOST_OLD)
		{
			float TeeAngle, SpeederAngle, DiffAngle, SpeedLeft, TeeSpeed;
			if(Force == 255 && MaxSpeed)
			{
				m_Core.m_Vel = Direction * (MaxSpeed / 5);
			}
			else
			{
				if(MaxSpeed > 0 && MaxSpeed < 5)
					MaxSpeed = 5;
				if(MaxSpeed > 0)
				{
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

					TeeSpeed = std::sqrt(std::pow(TempVel.x, 2) + std::pow(TempVel.y, 2));

					DiffAngle = SpeederAngle - TeeAngle;
					SpeedLeft = MaxSpeed / 5.0f - std::cos(DiffAngle) * TeeSpeed;
					if(absolute((int)SpeedLeft) > Force && SpeedLeft > 0.0000001f)
						TempVel += Direction * Force;
					else if(absolute((int)SpeedLeft) > Force)
						TempVel += Direction * -Force;
					else
						TempVel += Direction * SpeedLeft;
				}
				else
					TempVel += Direction * Force;

				m_Core.m_Vel = ClampVel(m_MoveRestrictions, TempVel);
			}
		}
		else if(Type == TILE_SPEED_BOOST)
		{
			constexpr float MaxSpeedScale = 5.0f;
			if(MaxSpeed == 0)
			{
				float MaxRampSpeed = GetTuning(m_TuneZone)->m_VelrampRange / (50 * log(std::max((float)GetTuning(m_TuneZone)->m_VelrampCurvature, 1.01f)));
				MaxSpeed = std::max(MaxRampSpeed, GetTuning(m_TuneZone)->m_VelrampStart / 50) * MaxSpeedScale;
			}

			// (signed) length of projection
			float CurrentDirectionalSpeed = dot(Direction, m_Core.m_Vel);
			float TempMaxSpeed = MaxSpeed / MaxSpeedScale;
			if(CurrentDirectionalSpeed + Force > TempMaxSpeed)
				TempVel += Direction * (TempMaxSpeed - CurrentDirectionalSpeed);
			else
				TempVel += Direction * Force;

			m_Core.m_Vel = ClampVel(m_MoveRestrictions, TempVel);
		}
	}
}

bool CCharacter::IsSwitchActiveCb(unsigned char Number, void *pUser)
{
	CCharacter *pThis = (CCharacter *)pUser;
	auto &aSwitchers = pThis->Switchers();
	const bool InBounds = (size_t)Number < aSwitchers.size();
	bool DefaultActive = InBounds && pThis->Team() != TEAM_SUPER && aSwitchers[Number].m_aStatus[pThis->Team()];

	if(FStealTeeDoorSwitchFilter pfn = GetStealTeeDoorSwitchFilter())
	{
		if(pThis->GetPlayer())
			return pfn(Number, pThis->GetPlayer()->GetCid(), DefaultActive);
	}
	return DefaultActive;
}

void CCharacter::SetTimeCheckpoint(int TimeCheckpoint)
{
	if(TimeCheckpoint > -1 && m_DDRaceState == ERaceState::STARTED && m_aCurrentTimeCp[TimeCheckpoint] == 0.0f && m_Time != 0.0f)
	{
		m_LastTimeCp = TimeCheckpoint;
		m_aCurrentTimeCp[m_LastTimeCp] = m_Time;
		m_TimeCpBroadcastEndTick = Server()->Tick() + Server()->TickSpeed() * 2;
		if(m_pPlayer->GetClientVersion() >= VERSION_DDRACE || Server()->IsSixup(m_pPlayer->GetCid()))
		{
			CPlayerData *pData = GameServer()->Score()->PlayerData(m_pPlayer->GetCid());
			if(pData->m_aBestTimeCp[m_LastTimeCp] != 0.0f)
			{
				if(Server()->IsSixup(m_pPlayer->GetCid()))
				{
					protocol7::CNetMsg_Sv_Checkpoint Msg;
					float Diff = (m_aCurrentTimeCp[m_LastTimeCp] - pData->m_aBestTimeCp[m_LastTimeCp]) * 1000;
					Msg.m_Diff = (int)Diff;
					Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, m_pPlayer->GetCid());
				}
				else
				{
					CNetMsg_Sv_DDRaceTime Msg;
					Msg.m_Time = (int)(m_Time * 100.0f);
					Msg.m_Finish = 0;
					float Diff = (m_aCurrentTimeCp[m_LastTimeCp] - pData->m_aBestTimeCp[m_LastTimeCp]) * 100;
					Msg.m_Check = (int)Diff;
					Server()->SendPackMsg(&Msg, MSGFLAG_VITAL, m_pPlayer->GetCid());
				}
			}
		}
	}
}

void CCharacter::HandleTiles(int Index)
{
	int MapIndex = Index;
	m_TileIndex = Collision()->GetTileIndex(MapIndex);
	m_TileFIndex = Collision()->GetFrontTileIndex(MapIndex);
	m_MoveRestrictions = Collision()->GetMoveRestrictions(IsSwitchActiveCb, this, m_Pos, 18.0f, MapIndex);
	if(Index < 0)
	{
		m_LastRefillJumps = false;
		m_LastPenalty = false;
		m_LastBonus = false;
		return;
	}
	SetTimeCheckpoint(Collision()->IsTimeCheckpoint(MapIndex));
	SetTimeCheckpoint(Collision()->IsFrontTimeCheckpoint(MapIndex));
	int TeleCheckpoint = Collision()->IsTeleCheckpoint(MapIndex);
	if(TeleCheckpoint)
		m_TeleCheckpoint = TeleCheckpoint;

	GameServer()->m_pController->HandleCharacterTiles(this, Index);
	if(!m_Alive)
		return;

	// freeze
	if(((m_TileIndex == TILE_FREEZE) || (m_TileFIndex == TILE_FREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible && !m_Core.m_DeepFrozen)
	{
		Freeze();
	}
	else if(((m_TileIndex == TILE_UNFREEZE) || (m_TileFIndex == TILE_UNFREEZE)) && !m_Core.m_DeepFrozen)
		Unfreeze();

	// deep freeze
	if(((m_TileIndex == TILE_DFREEZE) || (m_TileFIndex == TILE_DFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible && !m_Core.m_DeepFrozen)
		SetDeepFrozen(true);
	else if(((m_TileIndex == TILE_DUNFREEZE) || (m_TileFIndex == TILE_DUNFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible && m_Core.m_DeepFrozen)
		m_Core.m_DeepFrozen = false;

	// live freeze
	if(((m_TileIndex == TILE_LFREEZE) || (m_TileFIndex == TILE_LFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		SetLiveFrozen(true);
	}
	else if(((m_TileIndex == TILE_LUNFREEZE) || (m_TileFIndex == TILE_LUNFREEZE)) && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Core.m_LiveFrozen = false;
	}

	// endless hook
	if(((m_TileIndex == TILE_EHOOK_ENABLE) || (m_TileFIndex == TILE_EHOOK_ENABLE)))
	{
		SetEndlessHook(true);
	}
	else if(((m_TileIndex == TILE_EHOOK_DISABLE) || (m_TileFIndex == TILE_EHOOK_DISABLE)))
	{
		SetEndlessHook(false);
	}

	// hit others
	if(((m_TileIndex == TILE_HIT_DISABLE) || (m_TileFIndex == TILE_HIT_DISABLE)) && (!m_Core.m_HammerHitDisabled || !m_Core.m_ShotgunHitDisabled || !m_Core.m_GrenadeHitDisabled || !m_Core.m_LaserHitDisabled))
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't hit others");
		m_Core.m_HammerHitDisabled = true;
		m_Core.m_ShotgunHitDisabled = true;
		m_Core.m_GrenadeHitDisabled = true;
		m_Core.m_LaserHitDisabled = true;
	}
	else if(((m_TileIndex == TILE_HIT_ENABLE) || (m_TileFIndex == TILE_HIT_ENABLE)) && (m_Core.m_HammerHitDisabled || m_Core.m_ShotgunHitDisabled || m_Core.m_GrenadeHitDisabled || m_Core.m_LaserHitDisabled))
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can hit others");
		m_Core.m_ShotgunHitDisabled = false;
		m_Core.m_GrenadeHitDisabled = false;
		m_Core.m_HammerHitDisabled = false;
		m_Core.m_LaserHitDisabled = false;
	}

	// collide with others
	if(((m_TileIndex == TILE_NPC_DISABLE) || (m_TileFIndex == TILE_NPC_DISABLE)) && !m_Core.m_CollisionDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't collide with others");
		m_Core.m_CollisionDisabled = true;
	}
	else if(((m_TileIndex == TILE_NPC_ENABLE) || (m_TileFIndex == TILE_NPC_ENABLE)) && m_Core.m_CollisionDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can collide with others");
		m_Core.m_CollisionDisabled = false;
	}

	// hook others
	if(((m_TileIndex == TILE_NPH_DISABLE) || (m_TileFIndex == TILE_NPH_DISABLE)) && !m_Core.m_HookHitDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't hook others");
		m_Core.m_HookHitDisabled = true;
	}
	else if(((m_TileIndex == TILE_NPH_ENABLE) || (m_TileFIndex == TILE_NPH_ENABLE)) && m_Core.m_HookHitDisabled)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can hook others");
		m_Core.m_HookHitDisabled = false;
	}

	// unlimited air jumps
	if(((m_TileIndex == TILE_UNLIMITED_JUMPS_ENABLE) || (m_TileFIndex == TILE_UNLIMITED_JUMPS_ENABLE)) && !m_Core.m_EndlessJump)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You have unlimited air jumps");
		m_Core.m_EndlessJump = true;
	}
	else if(((m_TileIndex == TILE_UNLIMITED_JUMPS_DISABLE) || (m_TileFIndex == TILE_UNLIMITED_JUMPS_DISABLE)) && m_Core.m_EndlessJump)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You don't have unlimited air jumps");
		m_Core.m_EndlessJump = false;
	}

	// walljump
	if((m_TileIndex == TILE_WALLJUMP) || (m_TileFIndex == TILE_WALLJUMP))
	{
		if(m_Core.m_Vel.y > 0 && m_Core.m_Colliding && m_Core.m_LeftWall)
		{
			m_Core.m_LeftWall = false;
			m_Core.m_JumpedTotal = m_Core.m_Jumps >= 2 ? m_Core.m_Jumps - 2 : 0;
			m_Core.m_Jumped = 1;
		}
	}

	// jetpack gun
	if(((m_TileIndex == TILE_JETPACK_ENABLE) || (m_TileFIndex == TILE_JETPACK_ENABLE)) && !m_Core.m_Jetpack)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You have a jetpack gun");
		m_Core.m_Jetpack = true;
	}
	else if(((m_TileIndex == TILE_JETPACK_DISABLE) || (m_TileFIndex == TILE_JETPACK_DISABLE)) && m_Core.m_Jetpack)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You lost your jetpack gun");
		m_Core.m_Jetpack = false;
	}

	// refill jumps
	if(((m_TileIndex == TILE_REFILL_JUMPS) || (m_TileFIndex == TILE_REFILL_JUMPS)) && !m_LastRefillJumps)
	{
		m_Core.m_JumpedTotal = 0;
		m_Core.m_Jumped = 0;
		m_LastRefillJumps = true;
	}
	if((m_TileIndex != TILE_REFILL_JUMPS) && (m_TileFIndex != TILE_REFILL_JUMPS))
	{
		m_LastRefillJumps = false;
	}

	// Teleport gun
	if(((m_TileIndex == TILE_TELE_GUN_ENABLE) || (m_TileFIndex == TILE_TELE_GUN_ENABLE)) && !m_Core.m_HasTelegunGun)
	{
		m_Core.m_HasTelegunGun = true;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport gun enabled");
	}
	else if(((m_TileIndex == TILE_TELE_GUN_DISABLE) || (m_TileFIndex == TILE_TELE_GUN_DISABLE)) && m_Core.m_HasTelegunGun)
	{
		m_Core.m_HasTelegunGun = false;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport gun disabled");
	}

	if(((m_TileIndex == TILE_TELE_GRENADE_ENABLE) || (m_TileFIndex == TILE_TELE_GRENADE_ENABLE)) && !m_Core.m_HasTelegunGrenade)
	{
		m_Core.m_HasTelegunGrenade = true;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport grenade enabled");
	}
	else if(((m_TileIndex == TILE_TELE_GRENADE_DISABLE) || (m_TileFIndex == TILE_TELE_GRENADE_DISABLE)) && m_Core.m_HasTelegunGrenade)
	{
		m_Core.m_HasTelegunGrenade = false;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport grenade disabled");
	}

	if(((m_TileIndex == TILE_TELE_LASER_ENABLE) || (m_TileFIndex == TILE_TELE_LASER_ENABLE)) && !m_Core.m_HasTelegunLaser)
	{
		m_Core.m_HasTelegunLaser = true;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport laser enabled");
	}
	else if(((m_TileIndex == TILE_TELE_LASER_DISABLE) || (m_TileFIndex == TILE_TELE_LASER_DISABLE)) && m_Core.m_HasTelegunLaser)
	{
		m_Core.m_HasTelegunLaser = false;

		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "Teleport laser disabled");
	}

	// stopper
	if(m_Core.m_Vel.y > 0 && (m_MoveRestrictions & CANTMOVE_DOWN))
	{
		m_Core.m_Jumped = 0;
		m_Core.m_JumpedTotal = 0;
	}
	ApplyMoveRestrictions();

	// handle switch tiles
	const int SwitchType = Collision()->GetSwitchType(MapIndex);
	const int SwitchNumber = Collision()->GetSwitchNumber(MapIndex);
	const int SwitchDelay = Collision()->GetSwitchDelay(MapIndex);
	if(SwitchType == TILE_SWITCHOPEN && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = true;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = 0;
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHOPEN;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_SWITCHTIMEDOPEN && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = true;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = Server()->Tick() + 1 + SwitchDelay * Server()->TickSpeed();
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHTIMEDOPEN;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_SWITCHTIMEDCLOSE && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = false;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = Server()->Tick() + 1 + SwitchDelay * Server()->TickSpeed();
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHTIMEDCLOSE;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_SWITCHCLOSE && Team() != TEAM_SUPER && SwitchNumber > 0)
	{
		Switchers()[SwitchNumber].m_aStatus[Team()] = false;
		Switchers()[SwitchNumber].m_aEndTick[Team()] = 0;
		Switchers()[SwitchNumber].m_aType[Team()] = TILE_SWITCHCLOSE;
		Switchers()[SwitchNumber].m_aLastUpdateTick[Team()] = Server()->Tick();
	}
	else if(SwitchType == TILE_FREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
		{
			Freeze(SwitchDelay);
		}
	}
	else if(SwitchType == TILE_DFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
			SetDeepFrozen(true);
	}
	else if(SwitchType == TILE_DUNFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
			m_Core.m_DeepFrozen = false;
	}
	else if(SwitchType == TILE_LFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
		{
			SetLiveFrozen(true);
		}
	}
	else if(SwitchType == TILE_LUNFREEZE && Team() != TEAM_SUPER && !m_Core.m_Invincible)
	{
		if(SwitchNumber == 0 || Switchers()[SwitchNumber].m_aStatus[Team()])
		{
			m_Core.m_LiveFrozen = false;
		}
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_HammerHitDisabled && SwitchDelay == WEAPON_HAMMER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can hammer hit others");
		m_Core.m_HammerHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_HammerHitDisabled) && SwitchDelay == WEAPON_HAMMER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't hammer hit others");
		m_Core.m_HammerHitDisabled = true;
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_ShotgunHitDisabled && SwitchDelay == WEAPON_SHOTGUN)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can shoot others with shotgun");
		m_Core.m_ShotgunHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_ShotgunHitDisabled) && SwitchDelay == WEAPON_SHOTGUN)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't shoot others with shotgun");
		m_Core.m_ShotgunHitDisabled = true;
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_GrenadeHitDisabled && SwitchDelay == WEAPON_GRENADE)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can shoot others with grenade");
		m_Core.m_GrenadeHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_GrenadeHitDisabled) && SwitchDelay == WEAPON_GRENADE)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't shoot others with grenade");
		m_Core.m_GrenadeHitDisabled = true;
	}
	else if(SwitchType == TILE_HIT_ENABLE && m_Core.m_LaserHitDisabled && SwitchDelay == WEAPON_LASER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can shoot others with laser");
		m_Core.m_LaserHitDisabled = false;
	}
	else if(SwitchType == TILE_HIT_DISABLE && !(m_Core.m_LaserHitDisabled) && SwitchDelay == WEAPON_LASER)
	{
		GameServer()->SendChatTarget(GetPlayer()->GetCid(), "You can't shoot others with laser");
		m_Core.m_LaserHitDisabled = true;
	}
	else if(SwitchType == TILE_JUMP)
	{
		int NewJumps = SwitchDelay;
		if(NewJumps == 255)
		{
			NewJumps = -1;
		}

		if(NewJumps != m_Core.m_Jumps)
		{
			char aBuf[256];
			if(NewJumps == -1)
				str_copy(aBuf, "You only have your ground jump now");
			else if(NewJumps == 1)
				str_format(aBuf, sizeof(aBuf), "You can jump %d time", NewJumps);
			else
				str_format(aBuf, sizeof(aBuf), "You can jump %d times", NewJumps);
			GameServer()->SendChatTarget(GetPlayer()->GetCid(), aBuf);
			m_Core.m_Jumps = NewJumps;
		}
	}
	else if(SwitchType == TILE_ADD_TIME && !m_LastPenalty)
	{
		const int Minutes = SwitchDelay;
		const int Seconds = SwitchNumber;
		int Team = Teams()->m_Core.Team(m_Core.m_Id);

		m_StartTime -= (Minutes * 60 + Seconds) * Server()->TickSpeed();

		if((g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || (Team != TEAM_FLOCK && !Teams()->TeamFlock(Team))) && Team != TEAM_SUPER)
		{
			for(int i = 0; i < MAX_CLIENTS; i++)
			{
				if(Teams()->m_Core.Team(i) == Team && i != m_Core.m_Id && GameServer()->m_apPlayers[i])
				{
					CCharacter *pChar = GameServer()->m_apPlayers[i]->GetCharacter();

					if(pChar)
						pChar->m_StartTime = m_StartTime;
				}
			}
		}

		m_LastPenalty = true;
	}
	else if(SwitchType == TILE_SUBTRACT_TIME && !m_LastBonus)
	{
		const int Minutes = SwitchDelay;
		const int Seconds = SwitchNumber;
		int Team = Teams()->m_Core.Team(m_Core.m_Id);

		m_StartTime += (Minutes * 60 + Seconds) * Server()->TickSpeed();
		if(m_StartTime > Server()->Tick())
			m_StartTime = Server()->Tick();

		if((g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || (Team != TEAM_FLOCK && !Teams()->TeamFlock(Team))) && Team != TEAM_SUPER)
		{
			for(int i = 0; i < MAX_CLIENTS; i++)
			{
				if(Teams()->m_Core.Team(i) == Team && i != m_Core.m_Id && GameServer()->m_apPlayers[i])
				{
					CCharacter *pChar = GameServer()->m_apPlayers[i]->GetCharacter();

					if(pChar)
						pChar->m_StartTime = m_StartTime;
				}
			}
		}

		m_LastBonus = true;
	}

	if(SwitchType != TILE_ADD_TIME)
	{
		m_LastPenalty = false;
	}

	if(SwitchType != TILE_SUBTRACT_TIME)
	{
		m_LastBonus = false;
	}

	int z = Collision()->IsTeleport(MapIndex);
	if(!g_Config.m_SvOldTeleportHook && !g_Config.m_SvOldTeleportWeapons && z && !Collision()->TeleOuts(z - 1).empty())
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleOuts(z - 1).size());
		m_Core.m_Pos = Collision()->TeleOuts(z - 1)[TeleOut];
		if(!g_Config.m_SvTeleportHoldHook)
		{
			ResetHook();
		}
		if(g_Config.m_SvTeleportLoseWeapons)
			ResetPickups();
		return;
	}
	const int EvilTeleport = Collision()->IsEvilTeleport(MapIndex);
	if(EvilTeleport && !Collision()->TeleOuts(EvilTeleport - 1).empty())
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleOuts(EvilTeleport - 1).size());
		m_Core.m_Pos = Collision()->TeleOuts(EvilTeleport - 1)[TeleOut];
		if(!g_Config.m_SvOldTeleportHook && !g_Config.m_SvOldTeleportWeapons)
		{
			m_Core.m_Vel = vec2(0, 0);

			if(!g_Config.m_SvTeleportHoldHook)
			{
				ResetHook();
				GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
			}
			if(g_Config.m_SvTeleportLoseWeapons)
			{
				ResetPickups();
			}
		}
		return;
	}
	if(Collision()->IsCheckEvilTeleport(MapIndex))
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		// first check if there is a TeleCheckOut for the current recorded checkpoint, if not check previous checkpoints
		for(int k = m_TeleCheckpoint - 1; k >= 0; k--)
		{
			if(!Collision()->TeleCheckOuts(k).empty())
			{
				int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleCheckOuts(k).size());
				m_Core.m_Pos = Collision()->TeleCheckOuts(k)[TeleOut];
				m_Core.m_Vel = vec2(0, 0);

				if(!g_Config.m_SvTeleportHoldHook)
				{
					ResetHook();
					GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
				}

				return;
			}
		}
		// if no checkpointout have been found (or if there no recorded checkpoint), teleport to start
		vec2 SpawnPos;
		if(GameServer()->m_pController->CanSpawn(m_pPlayer->GetTeam(), &SpawnPos, GetPlayer()->GetCid()))
		{
			m_Core.m_Pos = SpawnPos;
			m_Core.m_Vel = vec2(0, 0);

			if(!g_Config.m_SvTeleportHoldHook)
			{
				ResetHook();
				GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
			}
		}
		return;
	}
	if(Collision()->IsCheckTeleport(MapIndex))
	{
		if(m_Core.m_Super || m_Core.m_Invincible)
			return;
		// first check if there is a TeleCheckOut for the current recorded checkpoint, if not check previous checkpoints
		for(int k = m_TeleCheckpoint - 1; k >= 0; k--)
		{
			if(!Collision()->TeleCheckOuts(k).empty())
			{
				int TeleOut = GameWorld()->m_Core.RandomOr0(Collision()->TeleCheckOuts(k).size());
				m_Core.m_Pos = Collision()->TeleCheckOuts(k)[TeleOut];

				if(!g_Config.m_SvTeleportHoldHook)
				{
					ResetHook();
				}

				return;
			}
		}
		// if no checkpointout have been found (or if there no recorded checkpoint), teleport to start
		vec2 SpawnPos;
		if(GameServer()->m_pController->CanSpawn(m_pPlayer->GetTeam(), &SpawnPos, GetPlayer()->GetCid()))
		{
			m_Core.m_Pos = SpawnPos;

			if(!g_Config.m_SvTeleportHoldHook)
			{
				ResetHook();
			}
		}
		return;
	}
}

void CCharacter::HandleTuneLayer()
{
	m_TuneZoneOld = m_TuneZone;
	int CurrentIndex = Collision()->GetMapIndex(m_Pos);
	m_TuneZone = Collision()->IsTune(CurrentIndex);
	m_Core.m_Tuning = TuningList()[m_TuneZone]; // throw tunings from specific zone into gamecore

	if(m_TuneZone != m_TuneZoneOld) // don't send tunigs all the time
	{
		// send zone msgs
		SendZoneMsgs();
	}
}

void CCharacter::SendZoneMsgs()
{
	// send zone leave msg
	// (m_TuneZoneOld >= 0: avoid zone leave msgs on spawn)
	if(m_TuneZoneOld >= 0 && GameServer()->m_aaZoneLeaveMsg[m_TuneZoneOld][0])
	{
		const char *pCur = GameServer()->m_aaZoneLeaveMsg[m_TuneZoneOld];
		const char *pPos;
		while((pPos = str_find(pCur, "\\n")))
		{
			char aBuf[256];
			str_copy(aBuf, pCur, pPos - pCur + 1);
			aBuf[pPos - pCur + 1] = '\0';
			pCur = pPos + 2;
			GameServer()->SendChatTarget(m_pPlayer->GetCid(), aBuf);
		}
		GameServer()->SendChatTarget(m_pPlayer->GetCid(), pCur);
	}
	// send zone enter msg
	if(GameServer()->m_aaZoneEnterMsg[m_TuneZone][0])
	{
		const char *pCur = GameServer()->m_aaZoneEnterMsg[m_TuneZone];
		const char *pPos;
		while((pPos = str_find(pCur, "\\n")))
		{
			char aBuf[256];
			str_copy(aBuf, pCur, pPos - pCur + 1);
			aBuf[pPos - pCur + 1] = '\0';
			pCur = pPos + 2;
			GameServer()->SendChatTarget(m_pPlayer->GetCid(), aBuf);
		}
		GameServer()->SendChatTarget(m_pPlayer->GetCid(), pCur);
	}
}

IAntibot *CCharacter::Antibot()
{
	return GameServer()->Antibot();
}

void CCharacter::SetTeams(CGameTeams *pTeams)
{
	m_pTeams = pTeams;
	m_Core.SetTeamsCore(&m_pTeams->m_Core);
}

bool CCharacter::TrySetRescue(int RescueMode)
{
	bool Set = false;
	if(g_Config.m_SvRescue || ((g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || Team() > TEAM_FLOCK) && Teams()->IsValidTeamNumber(Team())))
	{
		// check for nearby health pickups (also freeze)
		bool InHealthPickup = false;
		if(!m_Core.m_IsInFreeze)
		{
			CEntity *apEnts[9];
			int Num = GameWorld()->FindEntities(m_Pos, GetProximityRadius() + CPickup::ms_CollisionExtraSize, apEnts, std::size(apEnts), CGameWorld::ENTTYPE_PICKUP);
			for(int i = 0; i < Num; ++i)
			{
				CPickup *pPickup = static_cast<CPickup *>(apEnts[i]);
				if(pPickup->Type() == POWERUP_HEALTH)
				{
					// This uses a separate variable InHealthPickup instead of setting m_Core.m_IsInFreeze
					// as the latter causes freezebars to flicker when standing in the freeze range of a
					// health pickup. When the same code for client prediction is added, the freezebars
					// still flicker, but only when standing at the edge of the health pickup's freeze range.
					InHealthPickup = true;
					break;
				}
			}
		}

		if(!m_Core.m_IsInFreeze && IsGrounded() && !m_Core.m_DeepFrozen && !InHealthPickup)
		{
			ForceSetRescue(RescueMode);
			Set = true;
		}
	}

	return Set;
}

void CCharacter::ForceSetRescue(int RescueMode)
{
	m_RescueTee[RescueMode].Save(this);
	m_SetSavePos[RescueMode] = true;
}

void CCharacter::DDRaceTick()
{
	mem_copy(&m_Input, &m_SavedInput, sizeof(m_Input));
	GameServer()->m_pController->SetArmorProgress(this, m_FreezeTime);
	if(m_Input.m_Direction != 0 || m_Input.m_Jump != 0)
		m_LastMove = Server()->Tick();

	if(m_Core.m_LiveFrozen && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		// Hook is possible in live freeze
	}
	if(m_VacuumHolderId >= 0 && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		m_Input.m_Hook = 0;
	}
	if(m_FreezeTime > 0)
	{
		if(m_FreezeTime % Server()->TickSpeed() == Server()->TickSpeed() - 1)
		{
			GameServer()->CreateDamageInd(m_Pos, 0, (m_FreezeTime + 1) / Server()->TickSpeed(), TeamMask() & GameServer()->ClientsMaskExcludeClientVersionAndHigher(VERSION_DDNET_NEW_HUD));
		}
		m_FreezeTime--;
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		m_Input.m_Hook = 0;
		if(m_FreezeTime == 1)
			Unfreeze();
	}
	if(IsSlowed() && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Core.m_Vel *= 0.78f;
		if(m_Input.m_Direction != 0 && Server()->Tick() % 16 == 0)
			GameServer()->CreateDamageInd(m_Pos, 0, 1, TeamMask() & GameServer()->ClientsMaskExcludeClientVersionAndHigher(VERSION_DDNET_NEW_HUD));
	}

	HandleTuneLayer(); // need this before coretick

	// check if the tee is in any type of freeze
	int Index = Collision()->GetPureMapIndex(m_Pos);
	const int aTiles[] = {
		Collision()->GetTileIndex(Index),
		Collision()->GetFrontTileIndex(Index),
		Collision()->GetSwitchType(Index)};
	m_Core.m_IsInFreeze = false;
	for(const int Tile : aTiles)
	{
		if(Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE || Tile == TILE_DEATH)
		{
			m_Core.m_IsInFreeze = true;
			break;
		}
	}
	m_Core.m_IsInFreeze |= (Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x + GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y - GetProximityRadius() / 3.f) == TILE_DEATH ||
				Collision()->GetFrontCollisionAt(m_Pos.x - GetProximityRadius() / 3.f, m_Pos.y + GetProximityRadius() / 3.f) == TILE_DEATH);

	// look for save position for rescue feature
	// always update auto rescue
	TrySetRescue(RESCUEMODE_AUTO);

	m_Core.m_Id = GetPlayer()->GetCid();
}

void CCharacter::DDRacePostCoreTick()
{
	m_Time = (float)(Server()->Tick() - m_StartTime) / ((float)Server()->TickSpeed());

	if(m_Core.m_EndlessHook || (m_Core.m_Super && g_Config.m_SvEndlessSuperHook))
		m_Core.m_HookTick = 0;

	m_FrozenLastTick = false;

	if(m_Core.m_DeepFrozen && !m_Core.m_Super && !m_Core.m_Invincible)
		Freeze();

	// following jump rules can be overridden by tiles, like Refill Jumps, Stopper and Wall Jump
	if(m_Core.m_Jumps == -1)
	{
		// The player has only one ground jump, so their feet are always dark
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_Jumps == 0)
	{
		// The player has no jumps at all, so their feet are always dark
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_Jumps == 1 && m_Core.m_Jumped > 0)
	{
		// If the player has only one jump, each jump is the last one
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_JumpedTotal < m_Core.m_Jumps - 1 && m_Core.m_Jumped > 1)
	{
		// The player has not yet used up all their jumps, so their feet remain light
		m_Core.m_Jumped = 1;
	}

	if((m_Core.m_Super || m_Core.m_EndlessJump) && m_Core.m_Jumped > 1)
	{
		// Super players and players with infinite jumps always have light feet
		m_Core.m_Jumped = 1;
	}

	int CurrentIndex = Collision()->GetMapIndex(m_Pos);
	HandleSkippableTiles(CurrentIndex);
	if(!m_Alive)
		return;

	// handle Anti-Skip tiles
	std::vector<int> vIndices = Collision()->GetMapIndices(m_PrevPos, m_Pos);
	if(!vIndices.empty())
	{
		for(int &Index : vIndices)
		{
			HandleTiles(Index);
			if(!m_Alive)
				return;
		}
	}
	else
	{
		HandleTiles(CurrentIndex);
		if(!m_Alive)
			return;
	}

	// teleport gun
	if(m_TeleGunTeleport)
	{
		GameServer()->CreateDeath(m_Pos, m_pPlayer->GetCid(), TeamMask());
		m_Core.m_Pos = m_TeleGunPos;
		if(!m_IsBlueTeleGunTeleport)
			m_Core.m_Vel = vec2(0, 0);
		GameServer()->CreateDeath(m_TeleGunPos, m_pPlayer->GetCid(), TeamMask());
		GameServer()->CreateSound(m_TeleGunPos, SOUND_WEAPON_SPAWN, TeamMask());
		m_TeleGunTeleport = false;
		m_IsBlueTeleGunTeleport = false;
	}

	HandleBroadcast();
}

bool CCharacter::Freeze(int Seconds)
{
	if(Seconds <= 0 || m_Core.m_Super || m_Core.m_Invincible || m_FreezeTime > Seconds * Server()->TickSpeed())
		return false;
	if(m_FreezeTime == 0 || m_Core.m_FreezeStart < Server()->Tick() - Server()->TickSpeed())
	{
		m_Armor = 0;
		m_FreezeTime = Seconds * Server()->TickSpeed();
		m_Core.m_FreezeStart = Server()->Tick();
		return true;
	}
	return false;
}

bool CCharacter::Freeze()
{
	return Freeze(g_Config.m_SvFreezeDelay);
}

bool CCharacter::Unfreeze()
{
	if(m_FreezeTime > 0)
	{
		m_Armor = 10;
		if(m_Core.m_ActiveWeapon >= 0 && !m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Got)
			m_Core.m_ActiveWeapon = WEAPON_GUN;
		m_FreezeTime = 0;
		m_Core.m_FreezeStart = 0;
		m_FrozenLastTick = true;
		return true;
	}
	return false;
}

void CCharacter::ApplySlowEffect(int Seconds)
{
	if(Seconds <= 0 || m_Core.m_Super || m_Core.m_Invincible)
		return;
	m_SlowEffectUntilTick = std::max(m_SlowEffectUntilTick, Server()->Tick() + Seconds * Server()->TickSpeed());
}

bool CCharacter::IsSlowed() const
{
	return m_SlowEffectUntilTick >= 0 && const_cast<CCharacter *>(this)->Server()->Tick() < m_SlowEffectUntilTick;
}

void CCharacter::ResetJumps()
{
	m_Core.m_JumpedTotal = 0;
	m_Core.m_Jumped = 0;
}

void CCharacter::GiveWeapon(int Weapon, bool Remove)
{
	if(Weapon == WEAPON_NINJA)
	{
		if(Remove)
			RemoveNinja();
		else
			GiveNinja();
		return;
	}

	if(Weapon == WEAPON_LASER)
	{
		if(Remove)
		{
			m_LaserWeaponOwned = false;
			SyncLaserWeaponGot();
			if(GetActiveWeapon() == WEAPON_LASER && !m_VacuumWeaponMode)
				SetActiveWeapon(WEAPON_GUN);
			else if(GetActiveWeapon() == WEAPON_LASER && !m_VacuumWeaponOwned)
				SetActiveWeapon(WEAPON_GUN);
			if(!m_VacuumWeaponOwned)
			{
				m_Core.m_aWeapons[WEAPON_LASER].m_Ammo = 0;
			}
		}
		else
		{
			m_LaserWeaponOwned = true;
			m_Core.m_aWeapons[WEAPON_LASER].m_Ammo = -1;
			SyncLaserWeaponGot();
		}
		return;
	}
	if(Weapon == WEAPON_GUN)
	{
		if(Remove)
		{
			if(GetActiveWeapon() == WEAPON_GUN && !m_TelekinesisWeaponMode)
				SetActiveWeapon(WEAPON_HAMMER);
		}
		else
		{
			m_GunWeaponOwned = true;
			SyncGunWeaponGot();
		}
		return;
	}
	if(Weapon == WEAPON_GRENADE)
	{
		if(Remove)
		{
			m_GrenadeWeaponOwned = false;
			SyncGrenadeWeaponGot();
			if(GetActiveWeapon() == WEAPON_GRENADE && !m_VacuumWeaponMode)
				SetActiveWeapon(WEAPON_GUN);
			else if(GetActiveWeapon() == WEAPON_GRENADE && !m_VacuumWeaponOwned)
				SetActiveWeapon(WEAPON_GUN);
			if(!m_VacuumWeaponOwned)
				m_Core.m_aWeapons[WEAPON_GRENADE].m_Ammo = 0;
		}
		else
		{
			m_GrenadeWeaponOwned = true;
			m_Core.m_aWeapons[WEAPON_GRENADE].m_Ammo = -1;
			SyncGrenadeWeaponGot();
		}
		return;
	}

	if(Remove)
	{
		if(GetActiveWeapon() == Weapon)
			SetActiveWeapon(WEAPON_GUN);
	}
	else
	{
		m_Core.m_aWeapons[Weapon].m_Ammo = -1;
	}

	m_Core.m_aWeapons[Weapon].m_Got = !Remove;
}

void CCharacter::GiveAllWeapons()
{
	for(int i = WEAPON_GUN; i < NUM_WEAPONS - 1; i++)
	{
		GiveWeapon(i);
	}
}

void CCharacter::ResetPickups()
{
	m_SwapHammerWeaponOwned = false;
	m_SwapHammerWeaponMode = false;
	m_BurbulatorWeaponOwned = false;
	m_BurbulatorWeaponMode = false;
	m_VacuumWeaponOwned = false;
	m_GunWeaponOwned = true;
	m_GrenadeWeaponOwned = false;
	m_LaserWeaponOwned = false;
	m_GorgoneWeaponOwned = false;
	m_TelekinesisWeaponOwned = false;
	m_TelekinesisWeaponMode = false;
	m_TelekinesisVictimId = -1;
	m_GorgoneWeaponMode = false;
	m_GorgoneCooldownUntilTick = -1;
	m_GorgoneCooldownNoticeTick = -1;
	m_SwapHammerCooldownUntilTick = -1;
	m_SwapHammerCooldownNoticeTick = -1;
	m_BurbulatorCooldownUntilTick = -1;
	m_BurbulatorCooldownNoticeTick = -1;
	mem_zero(m_aBaseAutoWeapons, sizeof(m_aBaseAutoWeapons));
	m_VacuumWeaponMode = false;
	for(int i = WEAPON_SHOTGUN; i < NUM_WEAPONS - 1; i++)
	{
		m_Core.m_aWeapons[i].m_Got = false;
		if(m_Core.m_ActiveWeapon == i)
			m_Core.m_ActiveWeapon = WEAPON_GUN;
	}
	SyncGunWeaponGot();
	SyncNinjaWeaponGot();
}

void CCharacter::SetEndlessHook(bool Enable)
{
	if(m_Core.m_EndlessHook == Enable)
	{
		return;
	}
	GameServer()->SendChatTarget(GetPlayer()->GetCid(), Enable ? "Endless hook has been activated" : "Endless hook has been deactivated");

	m_Core.m_EndlessHook = Enable;
}

void CCharacter::Pause(bool Pause)
{
	m_Paused = Pause;
	if(Pause)
	{
		GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = nullptr;
		GameServer()->m_World.RemoveEntity(this);

		if(m_Core.HookedPlayer() != -1) // Keeping hook would allow cheats
		{
			ResetHook();
			GameWorld()->ReleaseHooked(GetPlayer()->GetCid());
		}
		m_PausedTick = Server()->Tick();
	}
	else
	{
		m_Core.m_Vel = vec2(0, 0);
		GameServer()->m_World.m_Core.m_apCharacters[m_pPlayer->GetCid()] = &m_Core;
		GameServer()->m_World.InsertEntity(this);
		if(m_Core.m_FreezeStart > 0 && m_PausedTick >= 0)
		{
			m_Core.m_FreezeStart += Server()->Tick() - m_PausedTick;
		}
	}
}

void CCharacter::DDRaceInit()
{
	m_Paused = false;
	m_DDRaceState = ERaceState::NONE;
	m_PrevPos = m_Pos;
	for(bool &Set : m_SetSavePos)
		Set = false;
	m_LastBroadcast = 0;
	m_TeamBeforeSuper = 0;
	m_Core.m_Id = GetPlayer()->GetCid();
	m_TeleCheckpoint = 0;
	m_Core.m_EndlessHook = g_Config.m_SvEndlessDrag;
	if(g_Config.m_SvHit)
	{
		m_Core.m_HammerHitDisabled = false;
		m_Core.m_ShotgunHitDisabled = false;
		m_Core.m_GrenadeHitDisabled = false;
		m_Core.m_LaserHitDisabled = false;
	}
	else
	{
		m_Core.m_HammerHitDisabled = true;
		m_Core.m_ShotgunHitDisabled = true;
		m_Core.m_GrenadeHitDisabled = true;
		m_Core.m_LaserHitDisabled = true;
	}
	m_Core.m_Jumps = 2;

	int Team = Teams()->m_Core.Team(m_Core.m_Id);

	if(Teams()->TeamLocked(Team) && !Teams()->TeamFlock(Team))
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(Teams()->m_Core.Team(i) == Team && i != m_Core.m_Id && GameServer()->m_apPlayers[i])
			{
				CCharacter *pChar = GameServer()->m_apPlayers[i]->GetCharacter();

				if(pChar)
				{
					m_DDRaceState = pChar->m_DDRaceState;
					m_StartTime = pChar->m_StartTime;
				}
			}
		}
	}

	if(g_Config.m_SvTeam == SV_TEAM_MANDATORY && Team == TEAM_FLOCK)
	{
		GameServer()->SendStartWarning(GetPlayer()->GetCid(), "Please join a team before you start");
	}
}

void CCharacter::Rescue()
{
	if(m_SetSavePos[GetPlayer()->m_RescueMode] && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		if(m_LastRescue + (int64_t)g_Config.m_SvRescueDelay * Server()->TickSpeed() > Server()->Tick() && !Teams()->IsPractice(Team()))
		{
			char aBuf[256];
			str_format(aBuf, sizeof(aBuf), "You have to wait %d seconds until you can rescue yourself", (int)((m_LastRescue + (int64_t)g_Config.m_SvRescueDelay * Server()->TickSpeed() - Server()->Tick()) / Server()->TickSpeed()));
			GameServer()->SendChatTarget(GetPlayer()->GetCid(), aBuf);
			return;
		}

		m_LastRescue = Server()->Tick();
		int StartTime = m_StartTime;
		m_RescueTee[GetPlayer()->m_RescueMode].Load(this);
		// Don't load these from saved tee:
		m_Core.m_Vel = vec2(0, 0);
		m_Core.m_HookState = HOOK_IDLE;
		m_StartTime = StartTime;
		m_SavedInput.m_Direction = 0;
		m_SavedInput.m_Jump = 0;
		// simulate releasing the fire button
		if((m_SavedInput.m_Fire & 1) != 0)
			m_SavedInput.m_Fire++;
		m_SavedInput.m_Fire &= INPUT_STATE_MASK;
		m_SavedInput.m_Hook = 0;
		m_pPlayer->Pause(CPlayer::PAUSE_NONE, true);
	}
}

CClientMask CCharacter::TeamMask()
{
	return Teams()->TeamMask(Team(), -1, GetPlayer()->GetCid());
}

void CCharacter::SetPosition(const vec2 &Position)
{
	m_Core.m_Pos = Position;
	m_Pos = Position;
}

void CCharacter::Move(vec2 RelPos)
{
	m_Core.m_Pos += RelPos;
}

void CCharacter::ResetVelocity()
{
	m_Core.m_Vel = vec2(0, 0);
}

void CCharacter::ClearVacuumParticles()
{
	m_VacuumParticleCount = 0;
}

vec2 CCharacter::GetVacuumDirection(bool UsePreviousInput)
{
	const CNetObj_PlayerInput &Primary = UsePreviousInput ? m_LatestPrevInput : m_LatestInput;
	const CNetObj_PlayerInput &Fallback = UsePreviousInput ? m_LatestInput : m_LatestPrevInput;

	auto NormalizedAim = [](const CNetObj_PlayerInput &Input) {
		return normalize(vec2(Input.m_TargetX, Input.m_TargetY));
	};

	vec2 Direction = NormalizedAim(Primary);
	if(length(Direction) < 0.001f)
		Direction = NormalizedAim(Fallback);
	if(length(Direction) < 0.001f)
		Direction = m_VacuumAimDirection;
	if(length(Direction) < 0.001f)
		Direction = vec2(1.0f, 0.0f);

	m_VacuumAimDirection = Direction;
	return Direction;
}

void CCharacter::SpawnVacuumParticle(vec2 Direction)
{
	int ParticleIndex = m_VacuumParticleCount;
	if(m_VacuumParticleCount >= VacuumWeapon::MAX_PARTICLES)
	{
		ParticleIndex = -1;
		int ReplaceAgeTicks = round_to_int(Server()->TickSpeed() * VacuumWeapon::PARTICLE_REPLACE_SECONDS);
		if(ReplaceAgeTicks < 1)
			ReplaceAgeTicks = 1;
		for(int i = 0; i < m_VacuumParticleCount; i++)
		{
			if(Server()->Tick() - m_aVacuumParticles[i].m_SpawnTick >= ReplaceAgeTicks)
			{
				ParticleIndex = i;
				break;
			}
		}
		if(ParticleIndex < 0)
			return;
	}
	else
		m_VacuumParticleCount++;

	const int Seed = Server()->Tick() + ParticleIndex * 31;
	SVacuumParticle &Particle = m_aVacuumParticles[ParticleIndex];
	Particle.m_Pos = VacuumWeapon::RandomFovEdgePos(m_Pos, Direction, Seed);
	Particle.m_SpawnTick = Server()->Tick();
}

void CCharacter::SnapVacuumParticle(int SnappingClient, int SnapId, const vec2 &Pos)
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

void CCharacter::UpdateVacuumParticles(vec2 Direction, vec2 Mouth)
{
	for(int i = 0; i < VacuumWeapon::PARTICLES_PER_TICK; i++)
		SpawnVacuumParticle(Direction);

	for(int i = 0; i < m_VacuumParticleCount; i++)
	{
		SVacuumParticle &Particle = m_aVacuumParticles[i];
		vec2 &Pos = Particle.m_Pos;
		vec2 ToMouth = Mouth - Pos;
		const float Dist = length(ToMouth);
		const bool TooOld = Server()->Tick() - Particle.m_SpawnTick > Server()->TickSpeed() * VacuumWeapon::PARTICLE_MAX_LIFETIME_SECONDS;
		if(Dist < 8.0f || TooOld)
		{
			m_aVacuumParticles[i] = m_aVacuumParticles[m_VacuumParticleCount - 1];
			m_VacuumParticleCount--;
			i--;
			continue;
		}

		Pos += normalize(ToMouth) * std::min(VacuumWeapon::PARTICLE_SPEED, Dist);
	}
}

void CCharacter::ProcessVacuumSuction(vec2 Direction)
{
	ReleaseVacuumPullEffects();

	const vec2 Mouth = VacuumWeapon::MouthPos(m_Pos, Direction, GetProximityRadius());
	UpdateVacuumParticles(Direction, Mouth);

	const float CaptureDist = GetProximityRadius() * VacuumWeapon::CAPTURE_DIST_FACTOR;

	CEntity *apEnts[MAX_CLIENTS];
	const int Num = GameServer()->m_World.FindEntities(m_Pos, VacuumWeapon::RANGE, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
	for(int i = 0; i < Num; i++)
	{
		auto *pTarget = static_cast<CCharacter *>(apEnts[i]);
		if(!pTarget || pTarget == this || !pTarget->IsAlive())
			continue;
		if(!CanCollide(pTarget->GetPlayer()->GetCid()))
			continue;
		if(pTarget->m_Core.m_Super || pTarget->m_Core.m_Invincible)
			continue;
		if(pTarget->m_VacuumLaunched)
			continue;
		if(pTarget->m_VacuumHolderId >= 0)
			continue;
		if(!VacuumWeapon::InFov(m_Pos, Direction, pTarget->m_Pos))
			continue;
		if(Collision()->IntersectLine(m_Pos, pTarget->m_Pos, nullptr, nullptr))
			continue;

		vec2 ToMouth = Mouth - pTarget->m_Pos;
		const float Dist = length(ToMouth);
		if(Dist <= CaptureDist)
		{
			if(!IsVacuumPathClear(m_Pos, Mouth) || !IsVacuumPosFree(Mouth) || !IsVacuumPathClear(pTarget->m_Pos, Mouth) ||
				!pTarget->IsVacuumStepAllowed(pTarget->m_Pos, Mouth))
				continue;

			m_VacuumVictimId = pTarget->GetPlayer()->GetCid();
			m_VacuumCaptureStartTick = Server()->Tick();
			ClearVacuumParticles();
			pTarget->ReleaseHook();
			HoldVacuumVictim(Direction);
			return;
		}

		if(Dist < 0.001f)
			continue;

		if(!pTarget->IsVacuumPathClear(pTarget->m_Pos, Mouth))
			continue;

		const vec2 PullStep = pTarget->m_Pos + normalize(ToMouth) * std::min(VacuumWeapon::PULL_SPEED, Dist);
		if(!pTarget->IsVacuumStepAllowed(pTarget->m_Pos, PullStep))
			continue;

		pTarget->EnableVacuumPassThrough();
		if(!pTarget->VacuumMoveTowards(Mouth, VacuumWeapon::PULL_SPEED))
			continue;

		pTarget->m_VacuumPulledById = m_pPlayer->GetCid();
		pTarget->SetVelocity(vec2(0.0f, 0.0f));
	}
}

void CCharacter::ResetVacuumHeldState(CCharacter *pHolder, bool NudgeAway)
{
	Unfreeze();
	ReleaseHook();
	m_VacuumHolderId = -1;
	m_VacuumPulledById = -1;
	ClearVacuumPassThrough();
	FixVacuumTileStuck();

	if(NudgeAway && pHolder)
	{
		SetVelocity(vec2(0.0f, 0.0f));
		vec2 Away = normalize(m_Pos - pHolder->m_Pos);
		if(length(Away) < 0.001f)
			Away = vec2(0.0f, -1.0f);
		const vec2 NudgePos = m_Pos + Away * (pHolder->GetProximityRadius() * 0.75f);
		if(!TryVacuumPlace(NudgePos))
		{
			m_Pos = m_Core.m_Pos;
		}
	}
}

void CCharacter::EnableVacuumPassThrough()
{
	if(m_VacuumCollisionDisabledByHold)
		return;
	m_VacuumCollisionDisabledByHold = true;
	if(!m_Core.m_CollisionDisabled)
	{
		SetCollisionDisabled(true);
		m_VacuumChangedCollision = true;
	}
}

void CCharacter::ClearVacuumPassThrough()
{
	if(!m_VacuumCollisionDisabledByHold)
		return;
	m_VacuumCollisionDisabledByHold = false;
	if(m_VacuumChangedCollision)
		SetCollisionDisabled(false);
	m_VacuumChangedCollision = false;
}

void CCharacter::StopVacuumPull()
{
	m_VacuumPulledById = -1;
	ClearVacuumPassThrough();
	FixVacuumTileStuck();
}

bool CCharacter::IsVacuumPosFree(vec2 Pos)
{
	return !Collision()->TestBox(Pos, CCharacterCore::PhysicalSizeVec2());
}

bool CCharacter::IsVacuumPathClear(vec2 From, vec2 To)
{
	return !Collision()->IntersectLine(From, To, nullptr, nullptr);
}

bool CCharacter::IsVacuumRestrictedPos(vec2 Pos)
{
	CStealTeeManager *pManager = GameServer()->StealTeeManager();
	if(!pManager || !pManager->Bases())
		return false;

	CStealTeeBaseManager *pBases = pManager->Bases();
	if(pBases->FindBaseIdAtSell(Pos) >= 0)
		return true;

	const int DoorBaseId = pBases->FindBaseIdAtDoor(Pos);
	if(DoorBaseId < 0 || !pBases->IsDoorClosed(DoorBaseId))
		return false;

	const SStealTeeAccount *pAccount = pManager->Accounts()->GetByClient(m_pPlayer->GetCid());
	return !pAccount || !pBases->CanUseBase(DoorBaseId, pAccount->m_aLogin);
}

bool CCharacter::IsVacuumStepAllowed(vec2 From, vec2 To)
{
	if(Collision()->IntersectLine(From, To, nullptr, nullptr))
		return false;

	const float Dist = distance(From, To);
	const int Steps = std::max(1, (int)std::ceil(Dist / 4.0f));
	for(int Step = 1; Step <= Steps; Step++)
	{
		const vec2 CheckPos = mix(From, To, Step / (float)Steps);
		if(Collision()->TestBox(CheckPos, CCharacterCore::PhysicalSizeVec2()) || IsVacuumRestrictedPos(CheckPos))
			return false;
	}
	return true;
}

bool CCharacter::ClipMovementAtClosedBaseDoor(vec2 From, vec2 *pTo, vec2 *pVel)
{
	if(!pTo || !pVel || absolute(pTo->x - From.x) < 0.001f || m_Core.m_Super || Team() == TEAM_SUPER)
		return false;

	CStealTeeManager *pManager = GameServer()->StealTeeManager();
	if(!pManager || !pManager->Bases() || !pManager->Accounts())
		return false;
	if(pManager->Accounts()->IsVanished(m_pPlayer->GetCid()))
		return false;

	CStealTeeBaseManager *pBases = pManager->Bases();
	const SStealTeeAccount *pAccount = pManager->Accounts()->GetByClient(m_pPlayer->GetCid());
	const char *pLogin = pAccount ? pAccount->m_aLogin : nullptr;
	const vec2 CharacterSize = CCharacterCore::PhysicalSizeVec2();
	const float HalfWidth = CharacterSize.x * 0.5f;
	const float HalfHeight = CharacterSize.y * 0.5f;
	const float DeltaX = pTo->x - From.x;
	const float DeltaY = pTo->y - From.y;

	float BestTime = 2.0f;
	float BestBoundaryX = 0.0f;
	for(int BaseId = 0; BaseId < pBases->NumBases(); BaseId++)
	{
		const SStealTeeBase *pBase = pBases->GetBase(BaseId);
		if(!pBase || !pBase->m_HasDoor || !pBases->IsDoorClosed(BaseId))
			continue;
		if(pLogin && pBases->CanUseBase(BaseId, pLogin))
			continue;

		const float DoorX = pBase->m_DoorColumnX * 32.0f + 16.0f;
		float BoundaryX;
		float HitTime;
		if(DeltaX > 0.0f)
		{
			if(From.x >= DoorX)
				continue;
			BoundaryX = DoorX - HalfWidth;
			if(pTo->x <= BoundaryX)
				continue;
			HitTime = From.x < BoundaryX ? (BoundaryX - From.x) / DeltaX : 0.0f;
		}
		else
		{
			if(From.x <= DoorX)
				continue;
			BoundaryX = DoorX + HalfWidth;
			if(pTo->x >= BoundaryX)
				continue;
			HitTime = From.x > BoundaryX ? (BoundaryX - From.x) / DeltaX : 0.0f;
		}

		HitTime = std::clamp(HitTime, 0.0f, 1.0f);
		const float HitY = From.y + DeltaY * HitTime;
		if(HitY + HalfHeight < pBase->m_DoorBlockMinY || HitY - HalfHeight > pBase->m_DoorBlockMaxY)
			continue;
		if(HitTime < BestTime)
		{
			BestTime = HitTime;
			BestBoundaryX = BoundaryX;
		}
	}

	if(BestTime > 1.0f)
		return false;

	pTo->x = BestBoundaryX;
	pVel->x = 0.0f;
	m_Core.m_Colliding = DeltaX > 0.0f ? 1 : 2;
	return true;
}

bool CCharacter::VacuumMoveTowards(vec2 Target, float MaxStep)
{
	vec2 ToTarget = Target - m_Pos;
	const float Dist = length(ToTarget);
	if(Dist < 0.001f)
		return IsVacuumPosFree(m_Pos);

	vec2 Vel = normalize(ToTarget) * std::min(MaxStep, Dist);
	vec2 NewPos = m_Pos;
	bool Grounded = false;
	const CTuningParams *pTuning = GetTuning(m_TuneZone);
	Collision()->MoveBox(&NewPos, &Vel, CCharacterCore::PhysicalSizeVec2(),
		vec2(pTuning->m_GroundElasticityX, pTuning->m_GroundElasticityY), &Grounded);

	if(!IsVacuumPosFree(NewPos) || !IsVacuumStepAllowed(m_Pos, NewPos))
		return false;

	m_Pos = NewPos;
	m_Core.m_Pos = NewPos;
	return true;
}

void CCharacter::FixVacuumTileStuck()
{
	const vec2 Size = CCharacterCore::PhysicalSizeVec2();
	if(!Collision()->TestBox(m_Pos, Size))
		return;

	const CTuningParams *pTuning = GetTuning(m_TuneZone);
	const vec2 aAttempts[] = {
		vec2(0.0f, -VacuumWeapon::PULL_SPEED),
		vec2(0.0f, VacuumWeapon::PULL_SPEED),
		vec2(-VacuumWeapon::PULL_SPEED, 0.0f),
		vec2(VacuumWeapon::PULL_SPEED, 0.0f),
	};

	for(vec2 AttemptVel : aAttempts)
	{
		vec2 NewPos = m_Pos;
		vec2 Vel = AttemptVel;
		bool Grounded = false;
		Collision()->MoveBox(&NewPos, &Vel, Size,
			vec2(pTuning->m_GroundElasticityX, pTuning->m_GroundElasticityY), &Grounded);
		if(!Collision()->TestBox(NewPos, Size))
		{
			m_Pos = NewPos;
			m_Core.m_Pos = NewPos;
			return;
		}
	}
}

bool CCharacter::TryVacuumPlace(vec2 NewPos)
{
	if(!IsVacuumPosFree(NewPos) || !IsVacuumPathClear(m_Pos, NewPos))
		return false;
	m_Pos = NewPos;
	m_Core.m_Pos = NewPos;
	return true;
}

void CCharacter::ReleaseVacuumPullEffects()
{
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		CCharacter *pChr = GameServer()->GetPlayerChar(i);
		if(!pChr || pChr->m_VacuumPulledById != m_pPlayer->GetCid())
			continue;
		if(pChr->m_VacuumHolderId >= 0)
			continue;
		pChr->StopVacuumPull();
	}
}

bool CCharacter::VacuumPassThroughHidden() const
{
	return m_VacuumCollisionDisabledByHold;
}

bool CCharacter::IsVacuumCaptureExpired()
{
	if(m_VacuumCaptureStartTick < 0)
		return false;
	return Server()->Tick() - m_VacuumCaptureStartTick >= Server()->TickSpeed() * VacuumWeapon::CAPTURE_SECONDS;
}

bool CCharacter::IsVacuumOnCooldown()
{
	return m_VacuumCooldownUntilTick >= 0 && Server()->Tick() < m_VacuumCooldownUntilTick;
}

void CCharacter::StartVacuumCooldown()
{
	m_VacuumCooldownUntilTick = Server()->Tick() + Server()->TickSpeed() * VacuumWeapon::COOLDOWN_SECONDS;
}

void CCharacter::ResetCustomWeaponCooldowns()
{
	m_VacuumCooldownUntilTick = -1;
	m_GorgoneCooldownUntilTick = -1;
	m_GorgoneCooldownNoticeTick = -1;
	m_TelekinesisCooldownUntilTick = -1;
	m_TelekinesisCooldownNoticeTick = -1;
	m_SwapHammerCooldownUntilTick = -1;
	m_SwapHammerCooldownNoticeTick = -1;
	m_BurbulatorCooldownUntilTick = -1;
	m_BurbulatorCooldownNoticeTick = -1;
}

void CCharacter::ResetVacuumLaunchState()
{
	m_VacuumLaunched = false;
	m_VacuumLauncherId = -1;
	m_VacuumLaunchStartTick = -1;
	m_VacuumLaunchGraceUntilTick = -1;
	ClearVacuumPassThrough();
}

void CCharacter::HoldVacuumVictim(vec2 Direction)
{
	CCharacter *pVictim = GameServer()->GetPlayerChar(m_VacuumVictimId);
	if(!pVictim || !pVictim->IsAlive())
	{
		m_VacuumVictimId = -1;
		m_VacuumCaptureStartTick = -1;
		return;
	}

	if(IsVacuumCaptureExpired())
	{
		ReleaseVacuumVictim(false);
		return;
	}

	if(!PlaceVacuumHoldVictim(pVictim, Direction))
		ReleaseVacuumVictim(false);
}

void CCharacter::SyncVacuumHoldPosition()
{
	if(m_VacuumVictimId < 0)
		return;
	if(IsVacuumCaptureExpired())
	{
		ReleaseVacuumVictim(false);
		return;
	}
	HoldVacuumVictim(GetVacuumDirection(false));
}

bool CCharacter::PlaceVacuumHoldVictim(CCharacter *pVictim, vec2 Direction)
{
	if(!pVictim || !pVictim->IsAlive())
		return false;

	const vec2 HoldPos = VacuumWeapon::MouthPos(m_Pos, Direction, GetProximityRadius());
	if(!IsVacuumPathClear(m_Pos, HoldPos) || !IsVacuumPosFree(HoldPos) || !IsVacuumPathClear(pVictim->m_Pos, HoldPos) ||
		!pVictim->IsVacuumStepAllowed(pVictim->m_Pos, HoldPos))
		return false;

	pVictim->ReleaseHook();
	pVictim->m_VacuumPulledById = -1;
	pVictim->EnableVacuumPassThrough();
	pVictim->SetVelocity(vec2(0.0f, 0.0f));
	if(!pVictim->TryVacuumPlace(HoldPos))
		return false;
	if(!IsVacuumPathClear(m_Pos, pVictim->m_Pos))
		return false;

	pVictim->m_VacuumHolderId = m_pPlayer->GetCid();
	m_AttackTick = Server()->Tick();
	return true;
}

void CCharacter::LaunchVacuumVictim(vec2 Direction)
{
	CCharacter *pVictim = GameServer()->GetPlayerChar(m_VacuumVictimId);
	const int VictimId = m_VacuumVictimId;
	m_VacuumVictimId = -1;
	m_VacuumCaptureStartTick = -1;

	if(!pVictim || !pVictim->IsAlive())
		return;

	pVictim->ResetVacuumHeldState(this, false);

	const vec2 SpawnPos = VacuumWeapon::LaunchPos(m_Pos, Direction, GetProximityRadius());
	if(!pVictim->IsVacuumStepAllowed(pVictim->m_Pos, SpawnPos))
	{
		StartVacuumCooldown();
		return;
	}
	pVictim->m_Pos = SpawnPos;
	pVictim->m_Core.m_Pos = SpawnPos;
	pVictim->m_PrevPos = SpawnPos;

	pVictim->m_VacuumLaunched = true;
	pVictim->m_VacuumLauncherId = m_pPlayer->GetCid();
	pVictim->m_VacuumLaunchStartTick = Server()->Tick();
	pVictim->m_VacuumLaunchGraceUntilTick = Server()->Tick() + VacuumWeapon::LaunchGraceTicks(Server()->TickSpeed());
	pVictim->EnableVacuumPassThrough();
	pVictim->SetVelocity(Direction * GetTuning(m_TuneZone)->m_GrenadeSpeed * VacuumWeapon::LAUNCH_SPEED_FACTOR);
	m_AttackTick = Server()->Tick();

	Antibot()->OnHammerHit(m_pPlayer->GetCid(), VictimId);
	StartVacuumCooldown();
}

void CCharacter::HandleVacuumLaunchCollision()
{
	if(!m_VacuumLaunched)
		return;

	if(m_VacuumCollisionDisabledByHold && Server()->Tick() >= m_VacuumLaunchGraceUntilTick)
		ClearVacuumPassThrough();

	const int FlightTicks = m_VacuumLaunchStartTick >= 0 ? Server()->Tick() - m_VacuumLaunchStartTick : 0;
	const float Speed = length(m_Core.m_Vel);
	if(FlightTicks > Server()->TickSpeed() * 4 || Speed < 80.0f)
	{
		ResetVacuumLaunchState();
		return;
	}

	vec2 ColPos = vec2(0.0f, 0.0f);
	vec2 Before = vec2(0.0f, 0.0f);
	bool Hit = false;

	if(Collision()->IntersectLine(m_PrevPos, m_Pos, &ColPos, &Before))
		Hit = true;

	if(Server()->Tick() >= m_VacuumLaunchGraceUntilTick)
	{
		vec2 CharHitPos = vec2(0.0f, 0.0f);
		CCharacter *pHitChar = GameServer()->m_World.IntersectCharacter(m_PrevPos, m_Pos, CCharacterCore::PhysicalSize() * 0.5f, CharHitPos, this, m_pPlayer->GetCid());
		if(pHitChar && pHitChar->GetPlayer()->GetCid() != m_VacuumLauncherId)
		{
			Hit = true;
			ColPos = CharHitPos;
		}
	}

	if(!Hit)
		return;

	const int LauncherId = m_VacuumLauncherId;
	ResetVacuumLaunchState();
	SetVelocity(vec2(0.0f, 0.0f));

	CClientMask Mask = CClientMask().set();
	if(LauncherId >= 0)
	{
		CCharacter *pLauncher = GameServer()->GetPlayerChar(LauncherId);
		if(pLauncher)
			Mask = pLauncher->TeamMask();
	}

	GameServer()->CreateExplosion(ColPos, LauncherId, WEAPON_GRENADE, false, -1, Mask);
}

void CCharacter::ReleaseVacuumVictim(bool Launch)
{
	if(m_VacuumVictimId < 0)
		return;

	CCharacter *pVictim = GameServer()->GetPlayerChar(m_VacuumVictimId);
	if(pVictim)
		pVictim->ResetVacuumHeldState(this, !Launch);

	if(Launch)
	{
		LaunchVacuumVictim(GetVacuumDirection(true));
		return;
	}

	m_VacuumVictimId = -1;
	m_VacuumCaptureStartTick = -1;
	StartVacuumCooldown();
}

void CCharacter::HandleVacuumWeapon()
{
	if(GameServer()->StealTeeManager()->Accounts()->IsVanished(m_pPlayer->GetCid()))
	{
		if(m_VacuumVictimId >= 0)
			ReleaseVacuumVictim(false);
		ReleaseVacuumPullEffects();
		ClearVacuumParticles();
		return;
	}

	if(!IsVacuumActive())
	{
		if(m_VacuumVictimId >= 0)
			ReleaseVacuumVictim(false);
		ReleaseVacuumPullEffects();
		ClearVacuumParticles();
		return;
	}

	const bool FireHeld = (m_LatestInput.m_Fire & 1) != 0;
	const bool LaunchingVictim = m_VacuumVictimId >= 0 && !FireHeld;
	vec2 Direction = GetVacuumDirection(LaunchingVictim);

	if(IsVacuumOnCooldown())
	{
		if(m_VacuumVictimId >= 0)
			ReleaseVacuumVictim(false);
		ReleaseVacuumPullEffects();
		ClearVacuumParticles();
		return;
	}

	if(m_VacuumVictimId >= 0)
	{
		if(IsVacuumCaptureExpired())
		{
			ReleaseVacuumVictim(false);
			return;
		}
		if(FireHeld)
			HoldVacuumVictim(Direction);
		else
			LaunchVacuumVictim(Direction);
		return;
	}

	if(!FireHeld || m_FreezeTime)
	{
		ReleaseVacuumPullEffects();
		ClearVacuumParticles();
		return;
	}

	ProcessVacuumSuction(Direction);
	m_AttackTick = Server()->Tick();
}

void CCharacter::GiveVacuumWeapon(bool Remove)
{
	if(Remove)
	{
		m_VacuumWeaponOwned = false;
		ReleaseVacuumVictim(false);
		ReleaseVacuumPullEffects();
		ClearVacuumParticles();
		if(GetActiveWeapon() == WEAPON_GRENADE && m_VacuumWeaponMode)
		{
			if(m_GrenadeWeaponOwned)
				SetWeapon(WEAPON_GRENADE, 0);
			else
				SetActiveWeapon(WEAPON_GUN);
		}
		SyncGrenadeWeaponGot();
		if(!m_GrenadeWeaponOwned)
		{
			m_Core.m_aWeapons[WEAPON_GRENADE].m_Ammo = 0;
		}
		return;
	}

	m_VacuumWeaponOwned = true;
	m_VacuumWeaponMode = true;
	m_BurbulatorWeaponMode = false;
	SyncGrenadeWeaponGot();
	m_Core.m_aWeapons[WEAPON_GRENADE].m_Ammo = -1;
	if(m_Core.m_ActiveWeapon != WEAPON_GRENADE || !m_VacuumWeaponMode)
		SetWeapon(WEAPON_GRENADE, 1);
	else
		GameServer()->SendBroadcast("пылесос                                                                                                                                                                        ", m_pPlayer->GetCid());
}

void CCharacter::SetVelocity(vec2 NewVelocity)
{
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, NewVelocity);
}

// The method is needed only to reproduce 'shotgun bug' ddnet#5258
// Use SetVelocity() instead.
void CCharacter::SetRawVelocity(vec2 NewVelocity)
{
	m_Core.m_Vel = NewVelocity;
}

void CCharacter::AddVelocity(vec2 Addition)
{
	SetVelocity(m_Core.m_Vel + Addition);
}

void CCharacter::ApplyMoveRestrictions()
{
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, m_Core.m_Vel);
}

void CCharacter::SwapClients(int Client1, int Client2)
{
	const int HookedPlayer = m_Core.HookedPlayer();
	m_Core.SetHookedPlayer(HookedPlayer == Client1 ? Client2 : (HookedPlayer == Client2 ? Client1 : HookedPlayer));
}
