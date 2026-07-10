#include "braintee_entity.h"

#include <game/server/gamecontext.h>

#include <generated/protocol.h>

#include <algorithm>

CBrainTeeEntity::CBrainTeeEntity(CGameWorld *pGameWorld, vec2 Pos, const SBrainTeeDefinition &Definition, int DefinitionIndex) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_BRAINTEE, true, Pos, CCharacterCore::PhysicalSize())
{
	m_Definition = Definition;
	m_DefinitionIndex = DefinitionIndex;
	m_Mounted = false;
	m_CarrierClientId = -1;

	m_Core.Reset();
	m_Core.m_Pos = Pos;
	m_Core.m_Vel = vec2(0.0f, 0.0f);
	m_Core.m_ActiveWeapon = WEAPON_HAMMER;
	m_Core.m_CollisionDisabled = true;
	m_Core.m_Solo = true;

	SettleOnGround();
	GameWorld()->InsertEntity(this);
}

void CBrainTeeEntity::SettleOnGround()
{
	vec2 Pos = m_Pos;
	vec2 Vel = vec2(0.0f, 0.0f);
	for(int i = 0; i < 5; i++)
		Collision()->MoveBox(&Pos, &Vel, CCharacterCore::PhysicalSizeVec2(), 0.0f);
	m_Pos = Pos;
	m_Core.m_Pos = Pos;
	m_Core.m_Vel = vec2(0.0f, 0.0f);
}

void CBrainTeeEntity::SetMounted(int CarrierClientId, vec2 Pos)
{
	m_Mounted = true;
	m_CarrierClientId = CarrierClientId;
	m_Pos = Pos;
	m_Core.m_Pos = Pos;
	m_Core.m_Vel = vec2(0.0f, 0.0f);
}

void CBrainTeeEntity::ClearMount()
{
	m_Mounted = false;
	m_CarrierClientId = -1;
}

void CBrainTeeEntity::Reset()
{
	Destroy();
}

void CBrainTeeEntity::Tick()
{
	if(m_Mounted)
		return;

	m_Core.m_Vel.y += GameServer()->GlobalTuning()->m_Gravity;
	m_Core.m_Vel.x *= 0.98f;
	vec2 Pos = m_Pos;
	Collision()->MoveBox(&Pos, &m_Core.m_Vel, CCharacterCore::PhysicalSizeVec2(), 0.0f);
	m_Pos = Pos;
	m_Core.m_Pos = Pos;
}

void CBrainTeeEntity::Snap(int SnappingClient)
{
	if(!m_Id.has_value() || NetworkClipped(SnappingClient))
		return;

	const int SnapId = m_Id.value();

	CNetObj_ClientInfo ClientInfo = {};
	StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), m_Definition.m_aName);
	StrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), m_Definition.m_aClan);
	ClientInfo.m_Country = 0;
	StrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), m_Definition.m_aSkin);
	ClientInfo.m_UseCustomColor = m_Definition.m_UseCustomColor;
	ClientInfo.m_ColorBody = m_Definition.m_ColorBody;
	ClientInfo.m_ColorFeet = m_Definition.m_ColorFeet;
	Server()->SnapNewItem(SnapId, ClientInfo);

	CNetObj_PlayerInfo PlayerInfo = {};
	PlayerInfo.m_ClientId = SnapId;
	PlayerInfo.m_Team = TEAM_RED;
	PlayerInfo.m_Score = 0;
	PlayerInfo.m_Latency = 0;
	PlayerInfo.m_Local = 0;
	Server()->SnapNewItem(SnapId, PlayerInfo);

	CNetObj_Character Character = {};
	m_Core.Write(&Character);
	Character.m_Tick = 0;
	Character.m_Emote = EMOTE_NORMAL;
	Character.m_AttackTick = 0;
	Character.m_Direction = 0;
	Character.m_Weapon = WEAPON_HAMMER;
	Character.m_AmmoCount = 0;
	Character.m_Health = 10;
	Character.m_Armor = 0;
	Character.m_PlayerFlags = 0;
	Server()->SnapNewItem(SnapId, Character);
}
