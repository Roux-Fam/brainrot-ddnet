/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_SERVER_ENTITIES_SPIDER_COMPANION_H
#define GAME_SERVER_ENTITIES_SPIDER_COMPANION_H

#include <game/server/entity.h>

#include <array>
#include <optional>

class CCharacter;

class CSpiderCompanion : public CEntity
{
public:
	CSpiderCompanion(CGameWorld *pGameWorld, int OwnerId, vec2 StartPos);
	~CSpiderCompanion() override;

	void Reset() override;
	void Tick() override;
	void TickPaused() override;
	void Snap(int SnappingClient) override;
	void ResetRocketCooldown();

private:
	struct SSegment
	{
		vec2 m_From;
		vec2 m_To;
	};

	static constexpr int MAX_SEGMENTS = 12;
	static constexpr int TARGET_RADIUS_BLOCKS = 16;

	int m_OwnerId = -1;
	std::array<std::optional<int>, MAX_SEGMENTS> m_aSnapIds{};
	std::optional<int> m_GrenadeSnapId;
	int m_Facing = 1;
	float m_RotorPhase = 0.0f;
	int m_RocketCooldownUntilTick = -1;
	int m_ChargeStartTick = -1;
	int m_TargetId = -1;
	int m_TargetSpawnTick = -1;

	CCharacter *OwnerChar();
	CCharacter *FindAttackTarget(CCharacter *pOwner);
	CCharacter *CurrentTargetChar();
	void ClearAttackTarget();
	void StartCharge(CCharacter *pTarget);
	bool IsRocketOnCooldown() const;
	bool IsChargingRocket() const;
	void UpdatePosition(vec2 HoverTarget);
	void BuildHeliPose(std::array<SSegment, MAX_SEGMENTS> &aSegments, int &NumSegments);
};

#endif
