#include "stealtee_farm_indicator.h"

#include "effects.h"

#include <engine/graphics.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>

#include <algorithm>

bool CStealTeeFarmIndicator::IsStealTeeClient(int ClientId)
{
	return ClientId >= SERVER_MAX_CLIENTS && ClientId < MAX_CLIENTS;
}

vec2 CStealTeeFarmIndicator::FarmDotPos(vec2 TeePos, int Index)
{
	const int Col = Index % 5;
	const int Row = Index / 5;
	return TeePos + vec2((Col - 2) * 6.0f, -38.0f - Row * 6.0f);
}

void CStealTeeFarmIndicator::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	for(int ClientId = SERVER_MAX_CLIENTS; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(!IsStealTeeClient(ClientId))
			continue;
		if(!GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
			continue;

		const CNetObj_PlayerInfo *pInfo = GameClient()->m_Snap.m_apPlayerInfos[ClientId];
		if(!pInfo)
			continue;

		const int StoredBalance = pInfo->m_Score;
		if(StoredBalance <= 0)
			continue;

		const vec2 TeePos = GameClient()->m_aClients[ClientId].m_RenderPos;
		const float Alpha = GameClient()->IsOtherTeam(ClientId) ? g_Config.m_ClShowOthersAlpha / 100.0f : 1.0f;

		const int DotCount = std::min(StoredBalance / FARM_COINS_PER_DOT + 1, MAX_FARM_DOTS);
		for(int i = 0; i < DotCount; i++)
			GameClient()->m_Effects.BulletTrail(FarmDotPos(TeePos, i), Alpha, 0.01f);

		char aAmount[32];
		str_format(aAmount, sizeof(aAmount), "%d", StoredBalance);

		const float FontSize = 10.0f;
		const vec2 TextPos = TeePos + vec2(0.0f, -56.0f);
		const float TextWidth = TextRender()->TextWidth(FontSize, aAmount, -1, -1.0f);

		TextRender()->TextColor(1.0f, 0.85f, 0.2f, Alpha);
		TextRender()->Text(TextPos.x - TextWidth / 2.0f, TextPos.y, FontSize, aAmount, -1.0f);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
	}
}
