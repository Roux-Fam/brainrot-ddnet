#ifndef GAME_SERVER_STEALTEE_GAMEPLAY_ENTITY_H
#define GAME_SERVER_STEALTEE_GAMEPLAY_ENTITY_H

#include <game/server/stealtee/core/definition.h>

#include <game/gamecore.h>
#include <game/server/entity.h>

#include <array>
#include <optional>

static constexpr int STEALTEE_MUTATION_PARTICLE_POINTS = 10;

class CStealTeeEntity : public CEntity
{
public:
	enum class EState
	{
		FREE,
		BASED,
		CLAIMED,
		CARRIED,
		ABANDONED,
	};

	enum class EAbandonReason
	{
		FROM_BASE,
		OWNER_REMOVED,
		CLAIM_RELEASED,
	};

	static constexpr int ABANDON_DESPAWN_BASE_SECONDS = 20;
	static constexpr int ABANDON_DESPAWN_OWNER_SECONDS = 180;
	static constexpr int CLAIM_RELEASED_DESPAWN_SECONDS = 120;
	static constexpr int FREE_DESPAWN_SECONDS = 60;
	static constexpr int CLAIM_MAX_DISTANCE = 1000;
	static constexpr int CLAIM_FREEZE_RELEASE_SECONDS = 15;
	static constexpr int STEAL_HAMMER_HITS = 10;
	static constexpr int OWNER_HAMMER_HITS = 3;
	static constexpr int HAMMER_HIT_WINDOW_SECONDS = 5;
	static constexpr int UNPIN_HIT_WINDOW_SECONDS = 4;
	static constexpr int UNPIN_PLACE_SECONDS = 5;

private:
	SStealTeeDefinition m_Definition;
	int m_DefinitionIndex;
	int m_VirtualClientId;
	CCharacterCore m_Core;
	EState m_State;
	EStealTeeMutation m_Mutation;
	bool m_Purchased;
	int m_BaseId;
	int m_SlotIndex;
	char m_aOwnerLogin[64];
	char m_aLastOwnerLogin[64];
	int m_CarrierClientId;
	int m_AbandonStartTick;
	EAbandonReason m_AbandonReason;
	int m_SpawnTick;
	int m_HammerHits;
	int m_HammerClientId;
	int m_LastHammerTick;
	int m_UnpinHammerHits;
	int m_LastUnpinHammerTick;
	int m_UnpinReadyTick;
	bool m_ClaimedSolo;
	int m_ClaimFreezeStartTick;
	int64_t m_StoredBalance;
	int m_IncomeTenthsRemainder = 0;
	int m_SellImmuneUntilTick = -1;
	std::array<std::optional<int>, STEALTEE_MUTATION_PARTICLE_POINTS> m_aMutationSnapIds{};

	void SettleOnGround();
	void ReleaseFromStand();
	void RegisterWorldCore();
	void UpdateTeam();
	void UpdateInteractionFlags();
	void UpdateFromMap();
	void ApplySpeedupTiles(const vec2 &PrevPos);
	void ApplySpeedupTile(int Index);
	void HandleDeathTiles();
	bool IsOnOwnBase() const;
	bool TouchesDeathTile() const;
	bool BlockedByForeignBaseBlocker(vec2 Pos) const;
	int RainbowColor(int HueOffset) const;
	int MutationColor(int HueOffset, bool Feet) const;

	static constexpr float SPEEDUP_FACTOR = 0.2f;

public:
	CStealTeeEntity(CGameWorld *pGameWorld, vec2 Pos, const SStealTeeDefinition &Definition, int DefinitionIndex, int VirtualClientId, EStealTeeMutation Mutation);
	~CStealTeeEntity() override;

	const SStealTeeDefinition &Definition() const { return m_Definition; }
	int DefinitionIndex() const { return m_DefinitionIndex; }
	int64_t EffectiveIncome() const { return m_Definition.EffectiveIncome(m_Mutation); }
	int EffectiveExperience() const { return m_Definition.EffectiveExperience(m_Mutation); }
	int64_t EffectiveCost() const { return m_Definition.EffectiveCost(m_Mutation); }
	int VirtualClientId() const { return m_VirtualClientId; }
	CCharacterCore &Core() { return m_Core; }

	EState State() const { return m_State; }
	bool IsRainbow() const { return m_Mutation == EStealTeeMutation::RAINBOW; }
	EStealTeeMutation Mutation() const { return m_Mutation; }
	bool IsPurchased() const { return m_Purchased; }
	int BaseId() const { return m_BaseId; }
	int SlotIndex() const { return m_SlotIndex; }
	const char *OwnerLogin() const { return m_aOwnerLogin; }
	const char *LastOwnerLogin() const { return m_aLastOwnerLogin; }
	void ClearLastOwnerLogin() { m_aLastOwnerLogin[0] = '\0'; }
	int CarrierClientId() const { return m_CarrierClientId; }
	int AbandonStartTick() const { return m_AbandonStartTick; }
	EAbandonReason AbandonReason() const { return m_AbandonReason; }
	int SpawnTick() const { return m_SpawnTick; }
	int HammerHits() const { return m_HammerHits; }
	int HammerClientId() const { return m_HammerClientId; }
	int UnpinHammerHits() const { return m_UnpinHammerHits; }
	int LastHammerTick() const { return m_LastHammerTick; }
	int UnpinReadyTick() const { return m_UnpinReadyTick; }
	int ClaimFreezeStartTick() const { return m_ClaimFreezeStartTick; }
	int64_t StoredBalance() const { return m_StoredBalance; }
	bool IsMarkedForDestroy() const { return m_MarkedForDestroy; }

	void AddStoredIncome(int64_t Amount);
	void AddStoredIncomeTenths(int64_t AmountTenths);
	int64_t TakeStoredBalance();
	int64_t TakeStoredBalanceAmount(int64_t MaxAmount);

	void ScheduleDestroy() { m_MarkedForDestroy = true; }
	void UnregisterWorldCore();
	bool CanBeHitBy(int ClientId);
	bool CanReceiveWeaponImpulse() const;
	void AddVelocity(vec2 Force);
	void SetRawVelocity(vec2 Vel);
	void ApplyShotgunImpulse(vec2 FromPos, float Strength);
	void RegisterHammerHit(int ClientId, int CurrentTick);
	void RegisterUnpinHit(int CurrentTick);
	void ResetHammerHits();
	void ResetUnpinHits();
	bool CanBeClaimedFromSpawner(int ClientId) const;

	void SetBased(int BaseId, int SlotIndex, const char *pOwnerLogin, bool Purchased);
	void SetClaimed(int CarrierClientId, const char *pOwnerLogin = nullptr, bool FromStand = false);
	void SetClaimedSolo(bool Solo);
	void SetCarried(int CarrierClientId);
	void SetFree();
	void ReleaseToNeutral(int CurrentTick);
	void Abandon(int CurrentTick, EAbandonReason Reason);
	void SetUnpinReady(int CurrentTick);
	void ClearUnpinReady();
	void SetClaimFreezeStartTick(int Tick) { m_ClaimFreezeStartTick = Tick; }
	void SetSellImmuneUntilTick(int Tick) { m_SellImmuneUntilTick = Tick; }
	int SellImmuneUntilTick() const { return m_SellImmuneUntilTick; }
	void SetPurchased(bool Purchased) { m_Purchased = Purchased; }
	void UpgradeTo(const SStealTeeDefinition &Definition, int DefinitionIndex)
	{
		m_Definition = Definition;
		m_DefinitionIndex = DefinitionIndex;
		m_StoredBalance = 0;
	}

	void Reset() override;
	void Tick() override;
	void TickDeferred() override;
	void Snap(int SnappingClient) override;
	void SnapMutationEffect(int SnappingClient) const;
};

#endif
