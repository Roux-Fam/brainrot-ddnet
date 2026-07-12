#include "braintee_mount.h"

#include "braintee_entity.h"
#include "braintee_manager.h"
#include "braintee_rarity.h"

#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>

#include <generated/protocol.h>

bool CBrainTeeMount::TryMount(CCharacter *pCarrier, CBrainTeeEntity *pBrainTee, bool Stolen)
{
	if(!pCarrier || !pBrainTee)
		return false;

	const int ClientId = pCarrier->GetPlayer()->GetCid();
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return false;

	if(m_aMounts[ClientId].m_Active)
		return false;

	m_aMounts[ClientId].m_CarrierClientId = ClientId;
	m_aMounts[ClientId].m_DefinitionIndex = pBrainTee->DefinitionIndex();
	m_aMounts[ClientId].m_Definition = pBrainTee->Definition();
	m_aMounts[ClientId].m_IsRainbow = pBrainTee->IsRainbow();
	m_aMounts[ClientId].m_Purchased = pBrainTee->IsPurchased();
	m_aMounts[ClientId].m_VirtualClientId = pBrainTee->VirtualClientId();
	m_aMounts[ClientId].m_IsStolen = Stolen;
	str_copy(m_aMounts[ClientId].m_aBrainTeeOwnerLogin, pBrainTee->OwnerLogin());
	m_aMounts[ClientId].m_OriginalBaseId = pBrainTee->BaseId();
	m_aMounts[ClientId].m_OriginalSlotIndex = pBrainTee->SlotIndex();
	m_aMounts[ClientId].m_StoredBalance = pBrainTee->StoredBalance();
	m_aMounts[ClientId].m_Active = true;
	return true;
}

void CBrainTeeMount::Dismount(CBrainTeeManager &Manager, int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const int VirtualClientId = m_aMounts[ClientId].m_VirtualClientId;
	m_aMounts[ClientId] = {};

	if(VirtualClientId >= 0)
		Manager.ReleaseVirtualClientId(VirtualClientId);
}

void CBrainTeeMount::ClearAll()
{
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		m_aMounts[ClientId] = {};
}

void CBrainTeeMount::Tick(CBrainTeeManager &Manager)
{
	CGameContext *pGameServer = Manager.GameServer();
	if(!pGameServer)
		return;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(!m_aMounts[ClientId].m_Active)
			continue;

		CCharacter *pCarrier = pGameServer->GetPlayerChar(ClientId);
		if(!pCarrier)
			continue;

		const SBrainTeeAccount *pAcc = Manager.Accounts()->GetByClient(ClientId);
		if(!pAcc)
			continue;

		const SBrainTeeMountState &Mount = m_aMounts[ClientId];
		const int BaseAt = Manager.Bases()->BaseIdAt(pCarrier->m_Pos);
		if(BaseAt < 0)
			continue;

		const int CarrierBaseId = Manager.Bases()->BaseIdForOwner(pAcc->m_aLogin);
		if(Mount.m_IsStolen)
		{
			if(CarrierBaseId < 0 || BaseAt != CarrierBaseId)
				continue;
		}
		else
		{
			const int OwnerBaseId = Manager.Bases()->BaseIdForOwner(Mount.m_aBrainTeeOwnerLogin);
			const bool OnCarrierBase = CarrierBaseId >= 0 && BaseAt == CarrierBaseId;
			const bool OnOwnerBase = OwnerBaseId >= 0 && BaseAt == OwnerBaseId &&
				Manager.Accounts()->AreTeammates(Mount.m_aBrainTeeOwnerLogin, pAcc->m_aLogin);
			if(!OnCarrierBase && !OnOwnerBase)
				continue;
		}

		const int SlotIndex = Manager.Bases()->SlotIndexAt(BaseAt, pCarrier->m_Pos);
		if(SlotIndex < 0)
			continue;

		Manager.PlaceCarriedAt(ClientId, BaseAt, SlotIndex);
	}
}

void CBrainTeeMount::Snap(CBrainTeeManager &Manager, int SnappingClient)
{
	CGameContext *pGameServer = Manager.GameServer();
	if(!pGameServer)
		return;

	for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
	{
		if(!m_aMounts[ClientId].m_Active)
			continue;

		const CCharacter *pCarrier = pGameServer->GetPlayerChar(ClientId);
		if(!pCarrier)
			continue;

		const SBrainTeeMountState &Mount = m_aMounts[ClientId];
		const vec2 Pos = pCarrier->m_Pos + vec2(0, -48);
		const int SnapId = Mount.m_VirtualClientId;
		if(SnapId < 0 || SnapId >= MAX_CLIENTS || pGameServer->Server()->ClientIngame(SnapId))
			continue;

		CNetObj_ClientInfo ClientInfo = {};
		char aClan[MAX_CLAN_LENGTH];
		BrainTeeFormatClan(aClan, sizeof(aClan), Mount.m_Definition.m_Rarity,
			Mount.m_Definition.EffectiveCost(Mount.m_IsRainbow),
			Mount.m_Definition.EffectiveIncome(Mount.m_IsRainbow));
		StrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), Mount.m_Definition.m_aName);
		StrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), aClan);
		StrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), Mount.m_IsRainbow ? "rainbow" : Mount.m_Definition.m_aSkin);
		ClientInfo.m_Country = 0;
		ClientInfo.m_UseCustomColor = Mount.m_IsRainbow ? 1 : Mount.m_Definition.m_UseCustomColor;
		if(Mount.m_IsRainbow)
		{
			const int Tick = pGameServer->Server()->Tick();
			ClientInfo.m_ColorBody = BrainTeeRainbowColor(Tick, 0);
			ClientInfo.m_ColorFeet = BrainTeeRainbowColor(Tick, 120);
		}
		else
		{
			ClientInfo.m_ColorBody = Mount.m_Definition.m_ColorBody;
			ClientInfo.m_ColorFeet = Mount.m_Definition.m_ColorFeet;
		}
		pGameServer->Server()->SnapNewItem(SnapId, ClientInfo);

		CNetObj_PlayerInfo PlayerInfo = {};
		PlayerInfo.m_ClientId = SnapId;
		PlayerInfo.m_Team = TEAM_RED;
		PlayerInfo.m_Score = Mount.m_StoredBalance;
		PlayerInfo.m_Latency = 0;
		PlayerInfo.m_Local = 0;
		pGameServer->Server()->SnapNewItem(SnapId, PlayerInfo);

		CNetObj_Character Character = {};
		Character.m_X = (int)Pos.x;
		Character.m_Y = (int)Pos.y;
		Character.m_VelX = 0;
		Character.m_VelY = 0;
		Character.m_Health = 10;
		Character.m_Armor = 0;
		Character.m_AmmoCount = 0;
		Character.m_Weapon = WEAPON_HAMMER;
		Character.m_Emote = EMOTE_NORMAL;
		Character.m_AttackTick = 0;
		Character.m_Direction = 0;
		Character.m_PlayerFlags = 0;
		pGameServer->Server()->SnapNewItem(SnapId, Character);

		CNetObj_DDNetCharacter DDNetCharacter = {};
		DDNetCharacter.m_FreezeEnd = 0;
		DDNetCharacter.m_Jumps = 0;
		DDNetCharacter.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;
		pGameServer->Server()->SnapNewItem(SnapId, DDNetCharacter);
		(void)SnappingClient;
	}
}

SBrainTeeMountState *CBrainTeeMount::Get(int ClientId)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	return &m_aMounts[ClientId];
}

const SBrainTeeMountState *CBrainTeeMount::Get(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return nullptr;
	return &m_aMounts[ClientId];
}
