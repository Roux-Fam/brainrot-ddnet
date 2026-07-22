#ifndef GAME_SERVER_VACUUM_WEAPON_H
#define GAME_SERVER_VACUUM_WEAPON_H

#include <base/vmath.h>

namespace VacuumWeapon
{
static constexpr float FOV_DEGREES = 40.0f;
static constexpr float RANGE = 420.0f;
static constexpr float PULL_SPEED = 4.5f;
static constexpr float PARTICLE_SPEED = 11.0f;
static constexpr float LAUNCH_SPEED_FACTOR = 0.05f;
static constexpr float CAPTURE_DIST_FACTOR = 1.55f;
static constexpr int CAPTURE_SECONDS = 3;
static constexpr int COOLDOWN_SECONDS = 5;
static constexpr int MAX_PARTICLES = 20;
static constexpr int PARTICLES_PER_TICK = 3;
static constexpr float PARTICLE_REPLACE_SECONDS = 0.5f;
static constexpr int PARTICLE_MAX_LIFETIME_SECONDS = 2;

inline int LaunchGraceTicks(int TickSpeed)
{
	return TickSpeed / 3 > 0 ? TickSpeed / 3 : 1;
}

inline vec2 LaunchPos(vec2 HolderPos, vec2 Direction, float ProximityRadius)
{
	return HolderPos + Direction * ProximityRadius * 1.75f;
}

inline bool InFov(vec2 From, vec2 Dir, vec2 Target, float Range = RANGE, float HalfFovDegrees = FOV_DEGREES * 0.5f)
{
	vec2 ToTarget = Target - From;
	const float Dist = length(ToTarget);
	if(Dist < 1.0f || Dist > Range)
		return false;

	const vec2 NormDir = normalize(Dir);
	const vec2 NormToTarget = normalize(ToTarget);
	const float Dot = dot(NormDir, NormToTarget);
	const float CosHalfFov = std::cos(HalfFovDegrees * pi / 180.0f);
	return Dot >= CosHalfFov;
}

inline vec2 MouthPos(vec2 Pos, vec2 Dir, float ProximityRadius)
{
	return Pos + Dir * ProximityRadius * 1.1f;
}

inline vec2 RandomFovEdgePos(vec2 Pos, vec2 Dir, int Seed, float Range = RANGE, float HalfFovDegrees = FOV_DEGREES * 0.5f)
{
	const float t = ((Seed * 17 + 3) % 100) / 100.0f;
	const float AngleOffset = -HalfFovDegrees + t * FOV_DEGREES;
	const vec2 EdgeDir = rotate(Dir, AngleOffset);
	return Pos + EdgeDir * Range;
}
} // namespace VacuumWeapon

#endif
