/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#include "door.h"

#include "character.h"

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/mapitems.h>
#include <game/server/braintee/braintee_tiles.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/teamscore.h>

CDoor::CDoor(CGameWorld *pGameWorld, vec2 Pos, float Rotation, int Length,
	int Number) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_LASER, true)
{
	m_Number = Number;
	m_Pos = Pos;
	m_Length = Length;
	m_Direction = vec2(std::sin(Rotation), std::cos(Rotation));
	vec2 To = Pos + normalize(m_Direction) * m_Length;

	GameServer()->Collision()->IntersectNoLaser(Pos, To, &this->m_To, nullptr);
	ResetCollision();
	GameWorld()->InsertEntity(this);
}

void CDoor::SetLaserEndpoint(vec2 To)
{
	m_To = To;
}

void CDoor::SetLaserClosed(bool Closed)
{
	m_LaserClosed = Closed;
	m_UseLaserClosedState = true;
}

void CDoor::ResetCollision()
{
	if(GameServer()->Collision()->GetTile(m_Pos.x, m_Pos.y) || GameServer()->Collision()->GetFrontTile(m_Pos.x, m_Pos.y))
		return;

	for(int i = 0; i < m_Length - 1; i++)
	{
		vec2 CurrentPos = m_Pos + m_Direction * i;
		if(GameServer()->Collision()->CheckPoint(CurrentPos))
			break;
		GameServer()->Collision()->SetDoorCollisionAt(CurrentPos.x, CurrentPos.y, TILE_STOPA, 0, m_Number);
	}
}

void CDoor::ClearCollision()
{
	for(int i = 0; i < m_Length - 1; i++)
	{
		vec2 CurrentPos = m_Pos + m_Direction * i;
		if(GameServer()->Collision()->CheckPoint(CurrentPos))
			break;
		GameServer()->Collision()->SetDoorCollisionAt(CurrentPos.x, CurrentPos.y, TILE_AIR, 0, 0);
	}
}

void CDoor::UpdateCollisionState(bool Closed)
{
	if(Closed)
		ResetCollision();
	else
		ClearCollision();
}

void CDoor::Reset()
{
	ClearCollision();
	m_MarkedForDestroy = true;
}

static bool DoorLaserClosed(CGameContext *pGameServer, int SnappingClient, int SwitchNumber)
{
	if(!pGameServer || SwitchNumber <= 0 || pGameServer->Switchers().empty())
		return false;

	CCharacter *pChr = pGameServer->GetPlayerChar(SnappingClient);
	if(SnappingClient != SERVER_DEMO_CLIENT && pGameServer->m_apPlayers[SnappingClient] &&
		(pGameServer->m_apPlayers[SnappingClient]->GetTeam() == TEAM_SPECTATORS || pGameServer->m_apPlayers[SnappingClient]->IsPaused()) &&
		pGameServer->m_apPlayers[SnappingClient]->SpectatorId() != SPEC_FREEVIEW)
	{
		pChr = pGameServer->GetPlayerChar(pGameServer->m_apPlayers[SnappingClient]->SpectatorId());
	}

	if(!pChr || !pChr->IsAlive() || pChr->Team() == TEAM_SUPER)
		return false;

	auto &vSwitchers = pGameServer->Switchers();
	if((size_t)SwitchNumber >= vSwitchers.size())
		return false;

	return vSwitchers[SwitchNumber].m_aStatus[pChr->Team()];
}

void CDoor::Snap(int SnappingClient)
{
	vec2 BeamEnd = m_To;
	if(distance(BeamEnd, m_Pos) < 16.0f)
		BeamEnd = m_Pos + m_Direction * std::max(1.0f, (float)m_Length - 1.0f);

	if((NetworkClipped(SnappingClient, m_Pos) && NetworkClipped(SnappingClient, BeamEnd)) || !GetId().has_value())
		return;

	if(distance(BeamEnd, m_Pos) < 8.0f)
		return;

	const int SnappingClientVersion = GameServer()->GetClientVersion(SnappingClient);
	const bool Closed = m_UseLaserClosedState ? m_LaserClosed : DoorLaserClosed(GameServer(), SnappingClient, m_Number);
	const int Subtype = m_UseLaserClosedState ? (Closed ? BrainTeeTiles::DOOR_SUBTYPE_CLOSED : BrainTeeTiles::DOOR_SUBTYPE_OPEN) : 0;

	vec2 From;
	int StartTick;
	if(Closed)
	{
		From = BeamEnd;
		StartTick = Server()->Tick();
	}
	else
	{
		From = m_Pos;
		StartTick = -1;
	}

	GameServer()->SnapLaserObject(CSnapContext(SnappingClientVersion, Server()->IsSixup(SnappingClient), SnappingClient), GetId().value(),
		m_Pos, From, StartTick, -1, LASERTYPE_DOOR, Subtype, m_Number);
}
