/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_SERVER_ENTITIES_HELI_ROCKET_H
#define GAME_SERVER_ENTITIES_HELI_ROCKET_H

#include <game/server/entity.h>

#include <array>
#include <optional>

class CCharacter;

class CHeliRocket : public CEntity
{
public:
	CHeliRocket(CGameWorld *pGameWorld, int OwnerId, int TargetId, int TargetSpawnTick, vec2 Pos, vec2 InitialVelocity);
	~CHeliRocket() override;

	void Reset() override;
	void Tick() override;
	void TickPaused() override;
	void Snap(int SnappingClient) override;
	int GetOwnerId() const override { return m_OwnerId; }

private:
	static constexpr int TRAIL_HISTORY_POINTS = 12;
	static constexpr int TRAIL_SNAP_POINTS = 32;
	static constexpr int ROCKET_LASER_SEGMENTS = 8;

	int m_OwnerId = -1;
	int m_TargetId = -1;
	int m_TargetSpawnTick = -1;
	vec2 m_Vel = vec2(0.0f, 0.0f);
	float m_DistanceTravelled = 0.0f;
	float m_WobblePhase = 0.0f;
	int m_LoopTicksRemaining = 0;
	int m_LoopDirection = 1;
	std::array<vec2, TRAIL_HISTORY_POINTS> m_aTrailPositions{};
	std::array<std::optional<int>, TRAIL_SNAP_POINTS> m_aTrailSnapIds{};
	std::array<std::optional<int>, ROCKET_LASER_SEGMENTS> m_aRocketLaserSnapIds{};
	int m_TrailCount = 0;
	int m_TrailHead = 0;

	CCharacter *OwnerChar();
	CCharacter *TargetChar();
	void Explode(CCharacter *pHit, vec2 Pos);
	void PushTrailPoint(vec2 Pos);
	void SnapTrailPoint(int SnappingClient, int SnapId, const vec2 &Pos);
	void SnapLaserSegment(int SnappingClient, int SnapId, vec2 From, vec2 To);
};

#endif
