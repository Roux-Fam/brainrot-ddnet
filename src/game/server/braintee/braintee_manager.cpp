#include "braintee_manager.h"

#include "braintee_entity.h"
#include "braintee_tiles.h"

#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/gameworld.h>

#include <algorithm>
#include <cmath>

void CBrainTeeManager::Init(CGameContext *pGameContext)
{
	m_pGameContext = pGameContext;
	ReloadConfig();
	m_Spawner.Init(&m_Registry, &m_pGameContext->m_Prng);
}

bool CBrainTeeManager::ReloadConfig()
{
	if(!m_pGameContext)
		return false;
	return m_Registry.Load(m_pGameContext->Storage(), g_Config.m_SvBrainTeeFile);
}

void CBrainTeeManager::Reset()
{
	m_vpEntities.clear();
	m_Mount = CBrainTeeMount();
}

int CBrainTeeManager::FindDefinitionIndex(const SBrainTeeDefinition &Def) const
{
	const auto &Defs = m_Registry.Definitions();
	for(int i = 0; i < (int)Defs.size(); i++)
	{
		if(str_comp(Defs[i].m_aName, Def.m_aName) == 0)
			return i;
	}
	return -1;
}

void CBrainTeeManager::SpawnAt(int Tier, vec2 Pos)
{
	if(!m_Registry.IsLoaded())
		return;

	SBrainTeeDefinition Def;
	if(!m_Spawner.PickDefinition(Tier, Def))
		return;

	const int DefIndex = FindDefinitionIndex(Def);
	CBrainTeeEntity *pEntity = new CBrainTeeEntity(&m_pGameContext->m_World, Pos, Def, DefIndex);
	m_vpEntities.push_back(pEntity);
}

void CBrainTeeManager::OnSpawnTile(int EntityIndex, vec2 Pos)
{
	const int Tier = BrainTeeTiles::TierFromEntity(EntityIndex);
	if(Tier > 0)
		SpawnAt(Tier, Pos);
}

void CBrainTeeManager::OnGameTile(int TileIndex, vec2 Pos)
{
	const int Tier = BrainTeeTiles::TierFromGameTile(TileIndex);
	if(Tier > 0)
		SpawnAt(Tier, Pos);
}

void CBrainTeeManager::OnTuneTile(int TuneNumber, vec2 Pos)
{
	const int Tier = BrainTeeTiles::TierFromTuneNumber(TuneNumber);
	if(Tier > 0)
		SpawnAt(Tier, Pos);
}

void CBrainTeeManager::Tick()
{
	m_Mount.Tick(*this);

	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(!pEntity || pEntity->m_MarkedForDestroy)
			continue;

		if(pEntity->IsMounted())
		{
			CCharacter *pCarrier = m_pGameContext->GetPlayerChar(pEntity->CarrierClientId());
			if(!pCarrier)
			{
				pEntity->ClearMount();
				continue;
			}
			pEntity->SetMounted(pEntity->CarrierClientId(), pCarrier->m_Pos + CBrainTeeMount::HeadOffset());
		}
	}

	m_vpEntities.erase(std::remove_if(m_vpEntities.begin(), m_vpEntities.end(),
					    [](CBrainTeeEntity *pEntity) {
						    return !pEntity || pEntity->m_MarkedForDestroy;
					    }),
		m_vpEntities.end());
}

void CBrainTeeManager::OnPlayerHammer(CCharacter *pPlayer, vec2 HammerPos)
{
	if(!pPlayer || !m_Registry.IsLoaded())
		return;

	if(m_Mount.Get(pPlayer->GetPlayer()->GetCid()))
		return;

	CEntity *apEnts[16];
	const int Num = m_pGameContext->m_World.FindEntities(HammerPos, CCharacterCore::PhysicalSize() * 0.75f, apEnts, 16, CGameWorld::ENTTYPE_BRAINTEE);
	for(int i = 0; i < Num; i++)
	{
		auto *pBrainTee = static_cast<CBrainTeeEntity *>(apEnts[i]);
		if(pBrainTee->IsMounted())
			continue;

		if(distance(pBrainTee->m_Pos, HammerPos) <= CCharacterCore::PhysicalSize())
		{
			m_Mount.TryMount(pPlayer, pBrainTee);
			break;
		}
	}
}

void CBrainTeeManager::UpdateMountedPosition(int ClientId, vec2 Pos)
{
	for(CBrainTeeEntity *pEntity : m_vpEntities)
	{
		if(pEntity && pEntity->IsMounted() && pEntity->CarrierClientId() == ClientId)
			pEntity->SetMounted(ClientId, Pos);
	}
}
