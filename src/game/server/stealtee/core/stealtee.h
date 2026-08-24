#ifndef GAME_SERVER_STEALTEE_CORE_STEALTEE_H
#define GAME_SERVER_STEALTEE_CORE_STEALTEE_H

#include <game/server/stealtee/accounts/account.h>
#include <game/server/stealtee/gameplay/base.h>
#include <game/server/stealtee/gameplay/mount.h>
#include <game/server/stealtee/core/registry.h>
#include <game/server/stealtee/gameplay/roulette.h>
#include <game/server/stealtee/gameplay/spawner.h>
#include <game/server/stealtee/gameplay/tiles.h>

#include <engine/shared/protocol.h>

#include <base/hash.h>
#include <base/vmath.h>

#include <string>
#include <array>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class CGameContext;
class CCharacter;
class CStealTeeEntity;

class CStealTeeManager
{
	friend class CStealTeeRoulette;

	static constexpr int VIRTUAL_CLIENT_ID_FIRST = SERVER_MAX_CLIENTS;
	static constexpr int VIRTUAL_CLIENT_ID_COUNT = MAX_CLIENTS - SERVER_MAX_CLIENTS;
	static constexpr int SPAWN_INTERVAL_SECONDS = 5;
	static constexpr int HARD_SPAWN_INTERVAL_SECONDS = 60;
	static constexpr int HARD_SPAWN_ROLL_DENOMINATOR = 2500;
	static constexpr int GUARANTEED_GOD_SPAWN_SECONDS = 60 * 60;
	static constexpr int FREE_DESPAWN_SECONDS = 60;
	static constexpr int LOGOUT_DELAY_SECONDS = 10;
	static constexpr int TUTORIAL_GUIDE_CLIENT_ID = MAX_CLIENTS - 1;
	static constexpr int TUTORIAL_LINE_MAX_POINTS = 48;

	struct SSpawnPoint
	{
		vec2 m_Pos;
		StealTeeTiles::ESpawnerType m_Type;
		int m_LastSpawnTick;
		bool m_SpawnedOnce = false;
	};

	struct SJailRecord
	{
		int64_t m_Until = 0;
		char m_aLogin[64] = "";
		char m_aIp[48] = "";
		char m_aTimeoutHash[SHA256_MAXSTRSIZE] = "";
		char m_aNameHash[SHA256_MAXSTRSIZE] = "";
		char m_aReason[128] = "Причина не указана";
	};

	CGameContext *m_pGameContext = nullptr;
	CStealTeeRegistry m_Registry;
	CStealTeeSpawner m_Spawner;
	CStealTeeAccountManager m_Accounts;
	CStealTeeBaseManager m_Bases;
	CStealTeeMount m_Mount;
	CStealTeeRoulette m_Roulette;
	std::vector<CStealTeeEntity *> m_vpEntities;
	std::vector<SSpawnPoint> m_vSpawnPoints;
	std::vector<vec2> m_vJailSpawns;
	std::vector<SJailRecord> m_vJails;
	int m_aClientJailRecord[SERVER_MAX_CLIENTS] = {};
	bool m_aClientJailApplied[SERVER_MAX_CLIENTS] = {};
	int m_LastJailBroadcastTick = 0;
	bool m_PreparingMapShutdown = false;
	std::unordered_map<int, int> m_MapTiles;
	std::unordered_map<int, int> m_BaseOwnerVirtualIds;
	int m_MapTileWidth = 0;
	int m_MapTileHeight = 0;
	bool m_aVirtualClientIdsUsed[VIRTUAL_CLIENT_ID_COUNT] = {};
	int m_LastIncomeTick = 0;
	int m_LastGlobalHardRollTick = 0;
	int m_LastGuaranteedGodSpawnTick = 0;
	int m_LastPersistTick = 0;
	int m_LastDupeDetectionTick = 0;
	std::unordered_map<std::string, int> m_DupeLogUntilTick;
	std::unordered_set<std::string> m_CompleteBaseInventories;
	int m_LuckMultiplier = 1;
	int64_t m_LuckUntil = 0;
	int m_LastGlobalLuckPollTick = 0;
	int64_t m_LastGlobalLuckUntil = 0;
	vec2 m_aVanishReturnPos[SERVER_MAX_CLIENTS] = {};
	bool m_aVanishReturnValid[SERVER_MAX_CLIENTS] = {};
	bool m_aVanishPreviousSuper[SERVER_MAX_CLIENTS] = {};
	bool m_aVanishPreviousSolo[SERVER_MAX_CLIENTS] = {};
	bool m_aVanishPreviousInvincible[SERVER_MAX_CLIENTS] = {};
	bool m_aVanishPreviousCollisionDisabled[SERVER_MAX_CLIENTS] = {};
	bool m_aVanishPreviousHookHitDisabled[SERVER_MAX_CLIENTS] = {};
	bool m_aBaseInvincibleApplied[SERVER_MAX_CLIENTS] = {};
	bool m_aBaseInvinciblePreviousInvincible[SERVER_MAX_CLIENTS] = {};
	bool m_aBaseInvinciblePreviousSuper[SERVER_MAX_CLIENTS] = {};
	bool m_aBaseInvinciblePreviousEndlessJump[SERVER_MAX_CLIENTS] = {};
	bool m_aAdminAllCustomWeapons[SERVER_MAX_CLIENTS] = {};
	unsigned char m_aAdminCustomWeaponMask[SERVER_MAX_CLIENTS] = {};
	bool m_aAdminCustomWeaponCooldownDisabled[SERVER_MAX_CLIENTS] = {};
	std::unordered_set<std::string> m_TutorialSeenIps;
	std::vector<std::string> m_avTutorialMessages[SERVER_MAX_CLIENTS];
	int m_aTutorialNextMessageTick[SERVER_MAX_CLIENTS] = {};
	bool m_aTutorialGuideVisible[SERVER_MAX_CLIENTS] = {};
	bool m_aTutorialWaitingForBase[SERVER_MAX_CLIENTS] = {};
	int m_aTutorialTargetBase[SERVER_MAX_CLIENTS] = {};
	std::array<std::optional<int>, TUTORIAL_LINE_MAX_POINTS> m_aaTutorialLineSnapIds[SERVER_MAX_CLIENTS];
	CStealTeeEntity *m_apHoverTarget[SERVER_MAX_CLIENTS] = {};
	int m_aLogoutEndTick[SERVER_MAX_CLIENTS] = {};
	int m_aLogoutLastSeconds[SERVER_MAX_CLIENTS] = {};

	std::vector<SStealTeeSavedSlot> CollectBaseStealTees(int BaseId, const char *pOwnerLogin) const;
	bool PersistBaseInventory(const char *pOwnerLogin);
	void ClearRuntimeBase(int BaseId, const char *pOwnerLogin);
	bool LoadBaseStealTees(const char *pOwnerLogin, int BaseId);
	bool SpawnSavedStealTee(const SStealTeeSavedSlot &Slot, int BaseId, const char *pOwnerLogin);
	void ProcessPeriodicPersist();
	void ProcessDupeDetection();
	void ProcessLogouts();
	void ProcessServerLuck();
	void ProcessVanish();
	void LoadJails(bool Log = true);
	bool SaveJails() const;
	int ResolveJailForClient(int ClientId, bool UpdateIdentity);
	void ProcessJails();
	void ReleaseBaseForJail(int ClientId);
	void LoadTutorialIps();
	bool SaveTutorialIps() const;
	void QueueGuideMessage(int ClientId, const char *pMessage);
	void ProcessTutorials();
	void ProcessBaseAfk();
	void ProcessOrphanedBases();
	void ReleaseTutorialLineIds(int ClientId);
	void AdvanceTutorialAfterBase(int ClientId);
	void AdvanceTutorialAfterPurchase(int ClientId);
	void AdvanceTutorialAfterPlacement(int ClientId);

	int FindDefinitionIndex(const SStealTeeDefinition &Def) const;
	int AllocateVirtualClientId();
	bool MountOwnsVirtualId(int VirtualClientId) const;
	void ReconcileVirtualClientIds();
	bool HasSpawnAt(vec2 Pos) const;
	void RegisterSpawnPoint(StealTeeTiles::ESpawnerType Type, vec2 Pos);
	void ScanMapTiles();
	void RegisterMapSpawns();
	void ProcessSpawns();
	void ProcessGlobalServerLuck();
	void ProcessGlobalHardSpawn();
	void ProcessGuaranteedGodSpawn();

	CStealTeeEntity *FindByVirtualClientId(int VirtualClientId) const;
	CStealTeeEntity *FindBasedAt(int BaseId, int SlotIndex) const;
	bool HasFreeBaseSlot(int BaseId) const;
	bool PlayerCarriesStealTee(int ClientId) const;
	bool PlayerOwnsClaimedStealTee(int ClientId) const;
	bool IsOnRichHookTile(vec2 Pos) const;
	void ProcessHookDenials();
	void ProcessBaseClaims();
	void ProcessIncome();
	void ApplyVipOfflineIncome(int ClientId, const char *pLogin);
	void ProcessSellTiles();
	void ProcessUnpinPlacement();
	void ProcessSessionIntegrity();
	void ProcessBaseWeaponLoadouts();
	void UpdateBaseWeaponLoadout(int ClientId);
	void RemoveBaseInvincibleEffect(int ClientId);
	void CollectMoneyOnHit(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	void ProcessCarryDrop(int ClientId);
	void ProcessStolenReturns();
	void RewardInterruptedStealOnDisconnect(int OwnerClientId);
	void ProcessHoverInfo();
	void ProcessClaimedRelease();
	void ProcessClaimedPlacement();
	void TryBuyAndClaim(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	void ReleaseClaim(CStealTeeEntity *pEntity);
	void ReleaseClaimByOwner(int ClientId);
	void TryStealFromBase(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	void TryOwnerUnpin(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	void TryOwnerDropClaim(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	void TryCollectFarm(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	bool ReturnCarriedStealTee(int ClientId);
	bool DropCarriedStealTeeOnDeath(int ClientId);
	bool SpawnCarriedStealTee(const SStealTeeMountState &Mount, int BaseId, int SlotIndex, int CarrierClientId, bool TransferOwnershipToCarrier = false);
	void SellStealTee(CStealTeeEntity *pEntity, const char *pBaseOwnerLogin, int NotifyClientId = -1);
	bool SpawnDefinitionAt(const SStealTeeDefinition &Def, vec2 Pos, EStealTeeMutation Mutation, bool Broadcast);

public:
	void Init(CGameContext *pGameContext);
	bool ReloadConfig();
	void Reset();
	void PrepareMapShutdown();
	void BuildBases();
	CStealTeeEntity *HoverTarget(int ClientId) const;

	void OnSpawnTile(int EntityIndex, vec2 Pos);
	void OnGameTile(int TileIndex, vec2 Pos);
	void SpawnAt(StealTeeTiles::ESpawnerType Type, vec2 Pos);
	bool SpawnById(const char *pId, vec2 Pos, bool Broadcast = false);
	bool SpawnHard(vec2 Pos);
	bool GiveMoney(int ClientId, int Amount);
	int MaxUpgradeLevel() const;
	int MaxHammerUpgradeLevel() const;
	int BaseTimerUpgradeLevel(int ClientId) const;
	int HammerStrengthUpgradeLevel(int ClientId) const;
	int HammerCritChanceUpgradeLevel(int ClientId) const;
	int HammerCritPowerUpgradeLevel(int ClientId) const;
	int BaseTimerUpgradeCostForLevel(int Level) const;
	int HammerStrengthUpgradeCostForLevel(int Level) const;
	int HammerCritChanceUpgradeCostForLevel(int Level) const;
	int HammerCritPowerUpgradeCostForLevel(int Level) const;
	int BaseDoorCloseSecondsForLevel(int Level) const;
	int HammerStrengthPercentForLevel(int Level) const;
	int HammerCritChancePercentForLevel(int Level) const;
	int HammerCritPowerPercentForLevel(int Level) const;
	bool HasBaseShotgun(int ClientId) const;
	bool HasBaseGrenade(int ClientId) const;
	bool HasBaseLaser(int ClientId) const;
	bool HasBaseInvisible(int ClientId) const;
	bool IsBaseInvisible(int ClientId) const;
	bool BaseShotgunEnabled(int ClientId) const;
	bool BaseGrenadeEnabled(int ClientId) const;
	bool BaseLaserEnabled(int ClientId) const;
	int BaseShotgunUses(int ClientId) const;
	int BaseGrenadeUses(int ClientId) const;
	int BaseLaserUses(int ClientId) const;
	int64_t BaseShotgunUntil(int ClientId) const;
	int64_t BaseGrenadeUntil(int ClientId) const;
	int64_t BaseLaserUntil(int ClientId) const;
	int64_t StealTeeTransferUntil(int ClientId) const;
	int BaseShotgunCost() const;
	int BaseGrenadeCost() const;
	int BaseLaserCost() const;
	int BaseInvisibleCost() const;
	int StealTeeTransferCost() const;
	bool HasStealTeeTransfer(int ClientId) const;
	int CustomWeaponCost(const char *pWeapon) const;
	bool HasCustomWeapon(int ClientId, const char *pWeapon) const;
	bool CustomWeaponEnabled(int ClientId, const char *pWeapon) const;
	int64_t CustomWeaponUntil(int ClientId, const char *pWeapon) const;
	int64_t HammerStrengthUntil(int ClientId) const;
	int64_t HammerCritChanceUntil(int ClientId) const;
	int64_t HammerCritPowerUntil(int ClientId) const;
	int HammerMode(int ClientId) const;
	int HammerStrengthPurchaseCost() const;
	int HammerCritPurchaseCost() const;
	int BaseDoorCloseSecondsForLogin(const char *pOwnerLogin) const;
	int RebirthCount(int ClientId) const;
	int MaxRebirths() const;
	int RebirthCost(int ClientId) const;
	float RebirthIncomeMultiplier(int ClientId) const;
	float HammerStrengthMultiplier(int ClientId) const;
	float HammerHitMultiplier(int ClientId, bool *pCritical = nullptr) const;
	bool BuyBaseTimerUpgrade(int ClientId, std::string &ErrorOut);
	bool BuyRebirth(int ClientId, std::string &ErrorOut);
	bool BuyHammerStrengthUpgrade(int ClientId, std::string &ErrorOut);
	bool BuyHammerCrit(int ClientId, std::string &ErrorOut);
	bool BuyHammerCritChanceUpgrade(int ClientId, std::string &ErrorOut);
	bool BuyHammerCritPowerUpgrade(int ClientId, std::string &ErrorOut);
	bool RenewHammerStrength(int ClientId, std::string &ErrorOut);
	bool RenewHammerCrit(int ClientId, std::string &ErrorOut);
	bool ToggleHammerMode(int ClientId, int Mode, std::string &ErrorOut);
	bool ToggleVanish(int ClientId, std::string &ErrorOut);
	bool BuyBaseShotgun(int ClientId, std::string &ErrorOut);
	bool BuyBaseGrenade(int ClientId, std::string &ErrorOut);
	bool BuyBaseLaser(int ClientId, std::string &ErrorOut);
	bool BuyBaseInvisible(int ClientId, std::string &ErrorOut);
	bool BuyStealTeeTransfer(int ClientId, std::string &ErrorOut);
	bool BuyCustomWeapon(int ClientId, const char *pWeapon, std::string &ErrorOut);
	bool BuyModeratorWithRubles(int ClientId, std::string &ErrorOut);
	bool BuyDoorTokenWithRubles(int ClientId, std::string &ErrorOut);
	bool BuyVipWithRubles(int ClientId, std::string &ErrorOut);
	bool BuyServerLuckWithRubles(int ClientId, int Multiplier, std::string &ErrorOut);
	bool BuyUnjailWithRubles(int ClientId, std::string &ErrorOut);
	bool ActivateServerLuck(int Multiplier, int Minutes);
	bool ActivateGlobalServerLuck(int Multiplier, int Minutes);
	bool JailPlayer(int ClientId, int Hours, const char *pReason, std::string &ErrorOut);
	bool UnjailPlayer(int ClientId, std::string &ErrorOut);
	bool JailSpawnForClient(int ClientId, vec2 &SpawnPos);
	int64_t JailUntil(int ClientId);
	int ServerLuckMultiplier() const;
	int64_t ServerLuckUntil() const;
	int GuaranteedGodSpawnSecondsLeft() const;
	int ServerLuckRublesCost(int Multiplier) const;
	bool ToggleBaseShotgunEnabled(int ClientId, std::string &ErrorOut);
	bool ToggleBaseGrenadeEnabled(int ClientId, std::string &ErrorOut);
	bool ToggleBaseLaserEnabled(int ClientId, std::string &ErrorOut);
	bool ToggleCustomWeaponEnabled(int ClientId, const char *pWeapon, std::string &ErrorOut);
	bool GiveAllCustomWeapons(int ClientId);
	bool ToggleAdminCustomWeapon(int ClientId, const char *pWeapon, bool &Enabled);
	bool AdminCustomWeaponCooldownDisabled(int ClientId) const;
	bool ToggleAdminCustomWeaponCooldown(int ClientId, std::string &ErrorOut);
	bool SetBaseForClient(int ClientId, int BaseId);
	bool ClearBaseForAccount(const char *pLogin);
	bool GiveStealTeeOnBase(const char *pLogin, const char *pDefinitionId, EStealTeeMutation Mutation, std::string &ErrorOut);
	bool PlaceCarriedAt(int ClientId, int BaseId, int SlotIndex);
	void ReleaseVirtualClientId(int ClientId);

	void SyncTeamToBase(const char *pOwnerLogin);
	void OnBaseClaimed(const char *pOwnerLogin, int BaseId);

	void Tick();
	void OnPlayerDeath(int ClientId);
	bool RequestLogout(int ClientId, std::string &ErrorOut);
	bool StartRouletteSelection(int ClientId, std::string &ErrorOut);
	bool OnRouletteHammerFire(CCharacter *pPlayer, vec2 TargetPos);
	std::string RouletteStatus() const;
	bool CancelRoulette(std::string &MessageOut);
	bool ForceRouletteResult(int Result, std::string &MessageOut);
	void OnPlayerLogout(int ClientId);
	void OnPlayerDisconnect(int ClientId);
	void OnTimeoutCode(int ClientId, const char *pTimeoutCode);
	void OnPlayerLoggedIn(int ClientId, const char *pLogin);
	void OnPlayerEnter(int ClientId);
	void SnapTutorial(int ClientId);
	void SnapMutationEffects(int SnappingClient);
	void SnapRoulette(int SnappingClient);
	void OnEntityDestroyed(CStealTeeEntity *pEntity);
	void SnapBaseOwners(int SnappingClient);
	void OnPlayerHooked(int ClientId, int HookedId);
	void RefreshBaseEffects(int ClientId);
	bool TryDropMountedStealTee(CCharacter *pPlayer);
	void OnPlayerHammerHit(CCharacter *pPlayer, CStealTeeEntity *pEntity);
	void OnButtonHammerHit(CCharacter *pPlayer, int BaseId);
	void OnDoorHammerHit(CCharacter *pPlayer, int BaseId);

	static bool IsVirtualClientId(int ClientId) { return ClientId >= VIRTUAL_CLIENT_ID_FIRST && ClientId < MAX_CLIENTS; }

	CGameContext *GameServer() const { return m_pGameContext; }
	const CStealTeeRegistry &Registry() const { return m_Registry; }
	CStealTeeAccountManager *Accounts() { return &m_Accounts; }
	const CStealTeeAccountManager *Accounts() const { return &m_Accounts; }
	CStealTeeBaseManager *Bases() { return &m_Bases; }
	const CStealTeeBaseManager *Bases() const { return &m_Bases; }
	CStealTeeMount *Mount() { return &m_Mount; }
	int ClearLooseWorldStealTees();
	int NumEntities() const { return (int)m_vpEntities.size(); }
	void CreateRconParticles(int Effect);
	int MapTileWidth() const { return m_MapTileWidth; }
	int MapTileAt(int TileX, int TileY) const;
};

#endif
