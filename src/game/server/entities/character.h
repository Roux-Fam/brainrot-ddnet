/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_SERVER_ENTITIES_CHARACTER_H
#define GAME_SERVER_ENTITIES_CHARACTER_H

#include <game/race_state.h>
#include <game/server/entity.h>
#include <game/server/save.h>
#include <game/server/vacuum_weapon.h>

#include <array>
#include <optional>

static constexpr int SWAP_HAMMER_MARKER_POINTS = 14;

class CPlayer;
class CGameTeams;
class CGameWorld;
class IAntibot;
class CSpiderCompanion;
struct CAntibotCharacterData;

enum
{
	FAKETUNE_FREEZE = 1 << 0,
	FAKETUNE_SOLO = 1 << 1,
	FAKETUNE_NOJUMP = 1 << 2,
	FAKETUNE_NOCOLL = 1 << 3,
	FAKETUNE_NOHOOK = 1 << 4,
	FAKETUNE_JETPACK = 1 << 5,
	FAKETUNE_NOHAMMER = 1 << 6,
};

class CCharacter : public CEntity
{
	MACRO_ALLOC_POOL_ID()

	// need to use core
	friend class CSaveTee;
	friend class CSaveHotReloadTee;

public:
	CCharacter(CGameWorld *pWorld, CNetObj_PlayerInput LastInput);
	~CCharacter() override;

	void Reset() override;
	void Destroy() override;
	void PreTick();
	void Tick() override;
	void TickDeferred() override;
	void TickPaused() override;
	void Snap(int SnappingClient) override;
	void SwapClients(int Client1, int Client2) override;

	void PostGlobalSnap();

	bool CanSnapCharacter(int SnappingClient);
	bool IsSnappingCharacterInView(int SnappingClientId);

	bool IsGrounded();

	void SetWeapon(int W, int LaserMode = -1, int NinjaMode = -1, int HammerMode = -1, int GunMode = -1);
	void SyncLaserWeaponGot();
	void SyncGunWeaponGot();
	void SetJetpack(bool Active);
	void SetEndlessJump(bool Active);
	void SetJumps(int Jumps);
	void SetSolo(bool Solo);
	void SetSuper(bool Super);
	void SetInvincible(bool Invincible);
	void SetCollisionDisabled(bool CollisionDisabled);
	void SetHookHitDisabled(bool HookHitDisabled);
	void SetLiveFrozen(bool Active);
	void SetDeepFrozen(bool Active);
	void HandleWeaponSwitch();
	void DoWeaponSwitch();

	void HandleWeapons();
	void HandleNinja();
	void HandleJetpack();
	void HandleVacuumWeapon();
	void HandleTelekinesisWeapon();

	void OnPredictedInput(const CNetObj_PlayerInput *pNewInput);
	void OnDirectInput(const CNetObj_PlayerInput *pNewInput);
	void ReleaseHook();
	void ResetHook();
	void ResetInput();
	void FireWeapon();

	void Die(int Killer, int Weapon, bool SendKillMsg = true);
	bool TakeDamage(vec2 Force, int Dmg, int From, int Weapon);
	void SendDeathMessageIfNotInLockedTeam(int Killer, int Weapon, int ModeSpecial);
	void CancelSwapRequests();

	bool Spawn(class CPlayer *pPlayer, vec2 Pos);
	bool Remove();

	bool IncreaseHealth(int Amount);
	bool IncreaseArmor(int Amount);

	void GiveWeapon(int Weapon, bool Remove = false);
	void GiveVacuumWeapon(bool Remove = false);
	void GiveGorgoneWeapon(bool Remove = false);
	void GiveTelekinesisWeapon(bool Remove = false);
	void GiveSwapHammerWeapon(bool Remove = false);
	void GiveBurbulatorWeapon(bool Remove = false);
	void EnsureHeliCompanion();
	void RemoveHeliCompanion();
	void ResetCustomWeaponCooldowns();
	bool HasLaserWeapon() const { return m_LaserWeaponOwned; }
	bool HasVacuumWeapon() const { return m_VacuumWeaponOwned; }
	bool IsVacuumActive() const { return m_VacuumWeaponOwned && m_Core.m_ActiveWeapon == WEAPON_GRENADE && m_VacuumWeaponMode; }
	bool HasGorgoneWeapon() const { return m_GorgoneWeaponOwned; }
	bool IsGorgoneActive() const { return m_GorgoneWeaponOwned && m_Core.m_ActiveWeapon == WEAPON_NINJA && m_GorgoneWeaponMode && m_Core.m_Ninja.m_ActivationTick == 0; }
	bool HasTelekinesisWeapon() const { return m_TelekinesisWeaponOwned; }
	bool IsTelekinesisActive() const { return m_TelekinesisWeaponOwned && m_Core.m_ActiveWeapon == WEAPON_GUN && m_TelekinesisWeaponMode; }
	bool HasSwapHammerWeapon() const { return m_SwapHammerWeaponOwned; }
	bool IsSwapHammerActive() const { return m_SwapHammerWeaponOwned && m_Core.m_ActiveWeapon == WEAPON_HAMMER && m_SwapHammerWeaponMode; }
	bool HasBurbulatorWeapon() const { return m_BurbulatorWeaponOwned; }
	bool IsBurbulatorActive() const { return m_BurbulatorWeaponOwned && m_Core.m_ActiveWeapon == WEAPON_GRENADE && m_BurbulatorWeaponMode; }
	void GiveNinja();
	void RemoveNinja();
	void SetEndlessHook(bool Enable);

	void SetEmote(int Emote, int Tick);
	int DetermineEyeEmote();

	void Rescue();

	int NeededFaketuning() const { return m_NeededFaketuning; }
	bool IsAlive() const { return m_Alive; }
	bool IsPaused() const { return m_Paused; }
	CPlayer *GetPlayer() { return m_pPlayer; }
	const CPlayer *GetPlayer() const { return m_pPlayer; }
	CClientMask TeamMask();

	void SetPosition(const vec2 &Position);
	void Move(vec2 RelPos);

	void ResetVelocity();
	void SetVelocity(vec2 NewVelocity);
	void SetRawVelocity(vec2 NewVelocity);
	void AddVelocity(vec2 Addition);
	void ApplyMoveRestrictions();

private:
	// player controlling this character
	class CPlayer *m_pPlayer;
	CSpiderCompanion *m_pSpiderCompanion = nullptr;

	bool m_Alive;
	bool m_Paused;
	int m_PausedTick;
	int m_NeededFaketuning;

	// weapon info
	int m_aHitObjects[MAX_CLIENTS];
	int m_NumObjectsHit;

	int m_LastWeapon;
	int m_QueuedWeapon;
	bool m_QueuedHammerMode = false;
	bool m_QueuedVacuumMode = false;
	bool m_QueuedBurbulatorMode = false;
	bool m_QueuedNinjaMode = false;
	bool m_QueuedGunMode = false;

	int m_ReloadTimer;
	int m_AttackTick;

	int m_MoveRestrictions;

	int m_DamageTaken;

	int m_EmoteType;
	int m_EmoteStop;

	// last tick that the player took any action ie some input
	int m_LastAction;

	// these are non-heldback inputs
	CNetObj_PlayerInput m_LatestPrevPrevInput;
	CNetObj_PlayerInput m_LatestPrevInput;
	CNetObj_PlayerInput m_LatestInput;

	// input
	CNetObj_PlayerInput m_PrevInput;
	CNetObj_PlayerInput m_Input;
	CNetObj_PlayerInput m_SavedInput;
	int m_NumInputs;

	int m_DamageTakenTick;

	int m_Health;
	int m_Armor;
	int m_TriggeredEvents7;

	// the player core for the physics
	CCharacterCore m_Core;
	CGameTeams *m_pTeams = nullptr;

	// info for dead reckoning
	int m_ReckoningTick; // tick that we are performing dead reckoning From
	CCharacterCore m_SendCore; // core that we should send
	CCharacterCore m_ReckoningCore; // the dead reckoning core

	// DDRace

	void SnapCharacter(int SnappingClient, int Id);
	static bool IsSwitchActiveCb(unsigned char Number, void *pUser);
	void SetTimeCheckpoint(int TimeCheckpoint);
	void HandleTiles(int Index);
	float m_Time;
	int m_LastBroadcast;
	void DDRaceInit();
	void HandleSkippableTiles(int Index);
	void ForceSetRescue(int RescueMode);
	void DDRaceTick();
	void DDRacePostCoreTick();
	void HandleBroadcast();
	void HandleTuneLayer();
	void SendZoneMsgs();
	IAntibot *Antibot();

	bool m_SetSavePos[NUM_RESCUEMODES];
	CSaveTee m_RescueTee[NUM_RESCUEMODES];

public:
	CGameTeams *Teams() { return m_pTeams; }
	void SetTeams(CGameTeams *pTeams);
	bool TrySetRescue(int RescueMode);

	void FillAntibot(CAntibotCharacterData *pData);
	void Pause(bool Pause);
	bool Freeze(int Seconds);
	bool Freeze();
	bool Unfreeze();
	void ApplySlowEffect(int Seconds);
	bool IsSlowed() const;
	void GiveAllWeapons();
	void ResetPickups();
	void ResetJumps();
	ERaceState m_DDRaceState;
	int Team();
	bool CanCollide(int ClientId) override;
	bool SameTeam(int ClientId);
	void StopRecording();
	bool m_NinjaJetpack;
	int m_TeamBeforeSuper;
	int m_FreezeTime;
	bool m_FrozenLastTick;
	int m_TuneZone;
	int m_TuneZoneOld;
	int m_PainSoundTimer;
	int m_LastMove;
	int m_StartTime;
	vec2 m_PrevPos;
	int m_TeleCheckpoint;

	int m_TimeCpBroadcastEndTick;
	int m_LastTimeCp;
	int m_LastTimeCpBroadcasted;
	float m_aCurrentTimeCp[MAX_CHECKPOINTS];

	int m_TileIndex;
	int m_TileFIndex;

	int64_t m_LastStartWarning;
	int64_t m_LastRescue;
	bool m_LastRefillJumps;
	bool m_LastPenalty;
	bool m_LastBonus;
	vec2 m_TeleGunPos;
	bool m_TeleGunTeleport;
	bool m_IsBlueTeleGunTeleport;
	int m_StrongWeakId;

	int m_SpawnTick;
	int m_WeaponChangeTick;

	bool m_VacuumWeaponOwned = false;
	bool m_GunWeaponOwned = false;
	bool m_GrenadeWeaponOwned = false;
	bool m_LaserWeaponOwned = false;
	bool m_GorgoneWeaponOwned = false;
	bool m_TelekinesisWeaponOwned = false;
	bool m_SwapHammerWeaponOwned = false;
	bool m_BurbulatorWeaponOwned = false;
	bool m_aBaseAutoWeapons[NUM_WEAPONS] = {};
	bool m_SwapHammerWeaponMode = false;
	bool m_VacuumWeaponMode = false;
	bool m_GorgoneWeaponMode = false;
	bool m_TelekinesisWeaponMode = false;
	bool m_BurbulatorWeaponMode = false;
	bool m_VacuumLaunched = false;
	int m_VacuumLauncherId = -1;
	int m_VacuumLaunchStartTick = -1;
	int m_VacuumLaunchGraceUntilTick = -1;
	int m_VacuumHolderId = -1;
	int m_VacuumPulledById = -1;
	bool m_VacuumCollisionDisabledByHold = false;
	bool m_VacuumChangedCollision = false;
	int m_VacuumVictimId = -1;
	int m_VacuumCaptureStartTick = -1;
	int m_VacuumCooldownUntilTick = -1;
	int m_VacuumLastParticleTick = 0;
	int m_VacuumParticleCount = 0;
	vec2 m_VacuumAimDirection = vec2(1.0f, 0.0f);
	int m_GorgoneCooldownUntilTick = -1;
	int m_GorgoneCooldownNoticeTick = -1;
	int m_TelekinesisCooldownUntilTick = -1;
	int m_TelekinesisCooldownNoticeTick = -1;
	int m_TelekinesisVictimId = -1;
	vec2 m_TelekinesisLastCursorPos = vec2(0.0f, 0.0f);
	bool m_TelekinesisHasCursorPos = false;
	int m_SwapHammerCooldownUntilTick = -1;
	int m_SwapHammerCooldownNoticeTick = -1;
	int m_BurbulatorCooldownUntilTick = -1;
	int m_BurbulatorCooldownNoticeTick = -1;
	int m_SlowEffectUntilTick = -1;
	int m_CustomWeaponBroadcastState = 0;

	struct SVacuumParticle
	{
		vec2 m_Pos;
		int m_SpawnTick = 0;
	};
	SVacuumParticle m_aVacuumParticles[VacuumWeapon::MAX_PARTICLES];
	std::array<std::optional<int>, VacuumWeapon::MAX_PARTICLES> m_aVacuumParticleSnapIds{};
	std::array<std::optional<int>, SWAP_HAMMER_MARKER_POINTS> m_aSwapHammerMarkerSnapIds{};

	void ReleaseCustomSnapIds();
	void ProcessVacuumSuction(vec2 Direction);
	CCharacter *FindTelekinesisTarget(vec2 CursorPos);
	void ReleaseTelekinesisVictim();
	CCharacter *FindSwapHammerTarget(vec2 Direction, bool RequireCastRange);
	void SnapSwapHammerMarker(int SnappingClient);
	void ResetVacuumHeldState(CCharacter *pHolder, bool NudgeAway);
	void ResetVacuumLaunchState();
	void EnableVacuumPassThrough();
	void ClearVacuumPassThrough();
	void ReleaseVacuumPullEffects();
	void StopVacuumPull();
	bool IsVacuumPosFree(vec2 Pos);
	bool IsVacuumPathClear(vec2 From, vec2 To);
	bool IsVacuumRestrictedPos(vec2 Pos);
	bool IsVacuumStepAllowed(vec2 From, vec2 To);
	bool ClipMovementAtClosedBaseDoor(vec2 From, vec2 *pTo, vec2 *pVel);
	bool VacuumMoveTowards(vec2 Target, float MaxStep);
	void FixVacuumTileStuck();
	bool TryVacuumPlace(vec2 NewPos);
	bool VacuumPassThroughHidden() const;
	bool IsVacuumCaptureExpired();
	bool IsVacuumOnCooldown();
	void StartVacuumCooldown();
	void SyncVacuumHoldPosition();
	bool PlaceVacuumHoldVictim(CCharacter *pVictim, vec2 Direction);
	void HoldVacuumVictim(vec2 Direction);
	void LaunchVacuumVictim(vec2 Direction);
	void ReleaseVacuumVictim(bool Launch);
	void HandleVacuumLaunchCollision();
	void UpdateVacuumParticles(vec2 Direction, vec2 Mouth);
	void SpawnVacuumParticle(vec2 Direction);
	void ClearVacuumParticles();
	void SnapVacuumParticle(int SnappingClient, int SnapId, const vec2 &Pos);
	vec2 GetVacuumDirection(bool UsePreviousInput);
	void SyncGrenadeWeaponGot();
	void SyncNinjaWeaponGot();
	bool IsGorgoneOnCooldown() const;
	void StartGorgoneCooldown();
	bool IsSwapHammerOnCooldown() const;
	void StartSwapHammerCooldown();

	// Setters/Getters because i don't want to modify vanilla vars access modifiers
	int GetLastWeapon() const { return m_LastWeapon; }
	void SetLastWeapon(int LastWeap) { m_LastWeapon = LastWeap; }
	int GetActiveWeapon() const { return m_Core.m_ActiveWeapon; }
	void SetActiveWeapon(int ActiveWeap) { m_Core.m_ActiveWeapon = ActiveWeap; }
	void SetLastAction(int LastAction) { m_LastAction = LastAction; }
	int GetArmor() const { return m_Armor; }
	void SetArmor(int Armor) { m_Armor = Armor; }
	CCharacterCore GetCore() { return m_Core; }
	void SetCore(const CCharacterCore &Core) { m_Core = Core; }
	const CCharacterCore *Core() const { return &m_Core; }
	bool GetWeaponGot(int Type) { return m_Core.m_aWeapons[Type].m_Got; }
	void SetWeaponGot(int Type, bool Value) { m_Core.m_aWeapons[Type].m_Got = Value; }
	int GetWeaponAmmo(int Type) { return m_Core.m_aWeapons[Type].m_Ammo; }
	void SetWeaponAmmo(int Type, int Value) { m_Core.m_aWeapons[Type].m_Ammo = Value; }
	bool HasBaseAutoWeapon(int Type) const { return Type >= 0 && Type < NUM_WEAPONS ? m_aBaseAutoWeapons[Type] : false; }
	void SetBaseAutoWeapon(int Type, bool Value) { if(Type >= 0 && Type < NUM_WEAPONS) m_aBaseAutoWeapons[Type] = Value; }
	void SetNinjaActivationDir(vec2 ActivationDir) { m_Core.m_Ninja.m_ActivationDir = ActivationDir; }
	void SetNinjaActivationTick(int ActivationTick) { m_Core.m_Ninja.m_ActivationTick = ActivationTick; }
	void SetNinjaCurrentMoveTime(int CurrentMoveTime) { m_Core.m_Ninja.m_CurrentMoveTime = CurrentMoveTime; }

	int GetLastAction() const { return m_LastAction; }

	bool HasTelegunGun() const { return m_Core.m_HasTelegunGun; }
	bool HasTelegunGrenade() const { return m_Core.m_HasTelegunGrenade; }
	bool HasTelegunLaser() const { return m_Core.m_HasTelegunLaser; }

	bool HammerHitDisabled() const { return m_Core.m_HammerHitDisabled; }
	bool ShotgunHitDisabled() const { return m_Core.m_ShotgunHitDisabled; }
	bool LaserHitDisabled() const { return m_Core.m_LaserHitDisabled; }
	bool GrenadeHitDisabled() const { return m_Core.m_GrenadeHitDisabled; }

	void SetHammerHitDisabled(bool HammerHitDisabled) { m_Core.m_HammerHitDisabled = HammerHitDisabled; }
	void SetShotgunHitDisabled(bool ShotgunHitDisabled) { m_Core.m_ShotgunHitDisabled = ShotgunHitDisabled; }
	void SetGrenadeHitDisabled(bool GrenadeHitDisabled) { m_Core.m_GrenadeHitDisabled = GrenadeHitDisabled; }
	void SetLaserHitDisabled(bool LaserHitDisabled) { m_Core.m_LaserHitDisabled = LaserHitDisabled; }

	bool IsSuper() const { return m_Core.m_Super; }

	CSaveTee &GetLastRescueTeeRef(int Mode = RESCUEMODE_AUTO) { return m_RescueTee[Mode]; }
	CTuningParams *GetTuning(int Zone) { return &TuningList()[Zone]; }
};

#endif
