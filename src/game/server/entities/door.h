/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#ifndef GAME_SERVER_ENTITIES_DOOR_H
#define GAME_SERVER_ENTITIES_DOOR_H

#include <game/server/entity.h>

class CGameWorld;

class CDoor : public CEntity
{
	vec2 m_To;
	bool m_LaserClosed = false;
	bool m_UseLaserClosedState = false;
	void ResetCollision();
	void ClearCollision();
	int m_Length;
	vec2 m_Direction;

public:
	CDoor(CGameWorld *pGameWorld, vec2 Pos, float Rotation, int Length,
		int Number);

	void SetLaserEndpoint(vec2 To);
	void SetLaserClosed(bool Closed);
	void UpdateCollisionState(bool Closed);
	void Reset() override;
	void Snap(int SnappingClient) override;
};

#endif // GAME_SERVER_ENTITIES_DOOR_H
