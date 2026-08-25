#include <game/server/stealtee/ui/lobby.h>

#include <engine/shared/config.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/masterserver.h>
#include <generated/protocol.h>
#include <game/server/entities/character.h>
#include <game/server/gamecontext.h>
#include <game/server/player.h>
#include <game/teamscore.h>

#include <base/math.h>
#include <base/str.h>
#include <base/log.h>

#include <algorithm>

static void LobbySnapStrToInts(int *pInts, size_t NumInts, const char *pString)
{
        char aBuf[256];
        str_copy(aBuf, pString);
        StrToInts(pInts, NumInts, aBuf);
}

static bool LobbyGetString(const unsigned char *pData, int DataSize, int &Offset, char *pOut, int OutSize)
{
        if(Offset >= DataSize)
                return false;
        const char *pStart = reinterpret_cast<const char *>(pData + Offset);
        int Len = 0;
        while(Offset + Len < DataSize && pStart[Len] != '\0')
                Len++;
        if(Offset + Len >= DataSize)
                return false;
        str_copy(pOut, pStart, OutSize);
        Offset += Len + 1;
        return true;
}

static bool LobbyGetInt(const unsigned char *pData, int DataSize, int &Offset, int &Value)
{
        char aBuf[64];
        if(!LobbyGetString(pData, DataSize, Offset, aBuf, sizeof(aBuf)))
                return false;
        Value = str_toint(aBuf);
        return true;
}

CStealTeeLobby::~CStealTeeLobby()
{
        CloseSocket();
}

void CStealTeeLobby::CloseSocket()
{
        if(m_NetOpened)
        {
                m_NetClient.Close();
                m_NetOpened = false;
        }
}

bool CStealTeeLobby::EnsureSocket()
{
        if(m_NetOpened)
                return true;
        NETADDR BindAddr = {};
        BindAddr.type = NETTYPE_IPV4;
        if(!m_NetClient.Open(BindAddr))
                return false;
        m_NetOpened = true;
        return true;
}

void CStealTeeLobby::Init(CGameContext *pGameContext)
{
        m_pGameContext = pGameContext;
        Reset();
}

void CStealTeeLobby::Reset()
{
        m_vServers.clear();
        m_vServerTiles.clear();
        m_AutoTile.reset();
        m_AutoSnapId = -1;
        std::fill(std::begin(m_SelectedServer), std::end(m_SelectedServer), -2);
        std::fill(std::begin(m_LastFire), std::end(m_LastFire), 0);
        m_LastQueryTick = 0;
        m_LastPublishedPlayerCount = -1;
        m_LastPublishedMaxPlayers = -1;
        m_LastPublishedClientCount = -1;
        m_LastPublishedMaxClients = -1;
        ParseServersConfig();
        if(m_pGameContext)
                m_pGameContext->Server()->ExpireServerInfo();
}

bool CStealTeeLobby::Enabled() const
{
        return g_Config.m_SvStealTeeLobby != 0;
}

void CStealTeeLobby::ParseServersConfig()
{
        if(!Enabled())
                return;
        auto ParseList = [&](const char *pConfig, bool RedirectTarget) {
                char aConfig[512];
                str_copy(aConfig, pConfig);
                char *pEntry = aConfig;
                while(pEntry)
                {
                        char *pNext = strchr(pEntry, ',');
                        if(pNext)
                        {
                                *pNext = '\0';
                                pNext++;
                        }
                        char *pCurrent = pEntry;
                        pEntry = pNext;
                        while(*pCurrent == ' ')
                                pCurrent++;
                        char *pLastColon = strrchr(pCurrent, ':');
                        if(!pLastColon)
                                continue;
                        *pLastColon = '\0';
                        const int Port = str_toint(pLastColon + 1);
                        char *pMidColon = strrchr(pCurrent, ':');
                        if(!pMidColon || Port <= 0)
                                continue;
                        *pMidColon = '\0';

                        auto Existing = std::find_if(m_vServers.begin(), m_vServers.end(), [Port](const SServer &Server) {
                                return Server.m_Port == Port;
                        });
                        if(Existing != m_vServers.end())
                        {
                                Existing->m_RedirectTarget = Existing->m_RedirectTarget || RedirectTarget;
                                continue;
                        }

                        SServer Server;
                        Server.m_Name = pCurrent;
                        Server.m_Host = pMidColon + 1;
                        Server.m_Port = Port;
                        Server.m_RedirectTarget = RedirectTarget;
                        m_vServers.push_back(Server);
                        log_info("braintee_lobby", "ParseServersConfig: server='%s' host='%s' port=%d redirect=%d",
                                Server.m_Name.c_str(), Server.m_Host.c_str(), Server.m_Port, (int)Server.m_RedirectTarget);
                }
        };

        ParseList(g_Config.m_SvStealTeeLobbyServers, true);
        ParseList(g_Config.m_SvStealTeeLobbyOnlineServers, false);
}

void CStealTeeLobby::OnGameTile(int TileIndex, vec2 Pos)
{
        if(!Enabled())
                return;
        auto HasPos = [&](const std::vector<vec2> &v) {
                return std::any_of(v.begin(), v.end(), [&](const vec2 &Other) { return Other.x == Pos.x && Other.y == Pos.y; });
        };
        if(TileIndex == LOBBY_SERVER_TILE)
        {
                if(!HasPos(m_vServerTiles))
                        m_vServerTiles.push_back(Pos);
        }
        else if(TileIndex == LOBBY_AUTO_TILE && !m_AutoTile.has_value())
                m_AutoTile = Pos;
}

void CStealTeeLobby::FinalizeMapTiles()
{
        if(!Enabled())
                return;
        log_info("braintee_lobby", "FinalizeMapTiles: servers=%zu server_tiles=%zu auto_tile=%d", m_vServers.size(), m_vServerTiles.size(), (int)m_AutoTile.has_value());
        AssignTiles();
        log_info("braintee_lobby", "FinalizeMapTiles: assigned_auto=%d", m_AutoSnapId);
        for(size_t i = 0; i < m_vServers.size(); i++)
        {
                if(m_vServers[i].m_HasTile)
                        log_info("braintee_lobby", "FinalizeMapTiles: server[%zu]='%s' snap=%d pos=(%.0f,%.0f)", i, m_vServers[i].m_Name.c_str(), m_vServers[i].m_SnapId, m_vServers[i].m_Pos.x, m_vServers[i].m_Pos.y);
        }
}

void CStealTeeLobby::AssignTiles()
{
        std::sort(m_vServerTiles.begin(), m_vServerTiles.end(), [](const vec2 &A, const vec2 &B) {
                if(A.y == B.y)
                        return A.x < B.x;
                return A.y < B.y;
        });
        const int MaxVirtual = MAX_CLIENTS - SERVER_MAX_CLIENTS - 1;
        int Used = 0;
        for(auto &Server : m_vServers)
        {
                if(!Server.m_RedirectTarget)
                        continue;
                if(Used >= (int)m_vServerTiles.size() || Used >= MaxVirtual)
                        break;
                Server.m_Pos = m_vServerTiles[Used];
                Server.m_HasTile = true;
                Server.m_SnapId = SERVER_MAX_CLIENTS + Used;
                Used++;
        }
        if(m_AutoTile.has_value() && Used < MaxVirtual)
                m_AutoSnapId = SERVER_MAX_CLIENTS + Used;
}

void CStealTeeLobby::QueryServers()
{
        if(!EnsureSocket())
                return;
        unsigned char aBuffer[sizeof(SERVERBROWSE_GETINFO) + 1];
        mem_copy(aBuffer, SERVERBROWSE_GETINFO, sizeof(SERVERBROWSE_GETINFO));
        aBuffer[sizeof(SERVERBROWSE_GETINFO)] = 0;
        for(const auto &Server : m_vServers)
        {
                NETADDR Addr = {};
                if(net_host_lookup(Server.m_Host.c_str(), &Addr, NETTYPE_IPV4))
                        continue;
                Addr.port = Server.m_Port;

                CNetChunk Packet = {};
                Packet.m_ClientId = -1;
                Packet.m_Address = Addr;
                Packet.m_Flags = NETSENDFLAG_CONNLESS | NETSENDFLAG_EXTENDED;
                Packet.m_DataSize = sizeof(aBuffer);
                Packet.m_pData = aBuffer;
                Packet.m_aExtraData[0] = 0;
                Packet.m_aExtraData[1] = 0;
                m_NetClient.Send(&Packet);
        }
}

void CStealTeeLobby::ReadResponses()
{
        if(!m_NetOpened)
                return;
        m_NetClient.Update();
        CNetChunk Packet;
        SECURITY_TOKEN ResponseToken;
        for(int i = 0; i < 32 && m_NetClient.Recv(&Packet, &ResponseToken, false); i++)
        {
                log_info("braintee_lobby", "ReadResponses: got packet port=%d size=%d", Packet.m_Address.port, Packet.m_DataSize);
                ParseServerInfo((const unsigned char *)Packet.m_pData, Packet.m_DataSize, Packet.m_Address.port);
        }
}

bool CStealTeeLobby::ParseServerInfo(const unsigned char *pData, int DataSize, int Port)
{
        if(DataSize < (int)sizeof(SERVERBROWSE_INFO_EXTENDED) || mem_comp(pData, SERVERBROWSE_INFO_EXTENDED, sizeof(SERVERBROWSE_INFO_EXTENDED)) != 0)
                return false;
        SServer *pServer = nullptr;
        for(auto &Server : m_vServers)
        {
                if(Server.m_Port == Port)
                {
                        pServer = &Server;
                        break;
                }
        }
        if(!pServer)
                return false;

        int Offset = sizeof(SERVERBROWSE_INFO_EXTENDED);
        int Tmp = 0;
        char aTmp[256];
        if(!LobbyGetInt(pData, DataSize, Offset, Tmp)) return false; // token
        if(!LobbyGetString(pData, DataSize, Offset, aTmp, sizeof(aTmp))) return false; // version
        if(!LobbyGetString(pData, DataSize, Offset, aTmp, sizeof(aTmp))) return false; // server name
        if(!LobbyGetString(pData, DataSize, Offset, aTmp, sizeof(aTmp))) return false; // map
        if(!LobbyGetInt(pData, DataSize, Offset, Tmp)) return false; // crc
        if(!LobbyGetInt(pData, DataSize, Offset, Tmp)) return false; // size
        if(!LobbyGetString(pData, DataSize, Offset, aTmp, sizeof(aTmp))) return false; // gametype
        if(!LobbyGetInt(pData, DataSize, Offset, Tmp)) return false; // flags
        if(!LobbyGetInt(pData, DataSize, Offset, pServer->m_PlayerCount)) return false;
        if(!LobbyGetInt(pData, DataSize, Offset, pServer->m_MaxPlayers)) return false;
        if(!LobbyGetInt(pData, DataSize, Offset, pServer->m_ClientCount)) return false;
        if(!LobbyGetInt(pData, DataSize, Offset, pServer->m_MaxClients)) return false;
        if(!LobbyGetString(pData, DataSize, Offset, aTmp, sizeof(aTmp))) return false; // extra

        pServer->m_vClients.clear();
        while(Offset < DataSize && (int)pServer->m_vClients.size() < MAX_CLIENTS)
        {
                SStealTeeLobbyClient Client;
                int IsPlayer = 0;
                if(!LobbyGetString(pData, DataSize, Offset, Client.m_aName, sizeof(Client.m_aName))) break;
                if(!LobbyGetString(pData, DataSize, Offset, Client.m_aClan, sizeof(Client.m_aClan))) break;
                if(!LobbyGetInt(pData, DataSize, Offset, Client.m_Country)) break;
                if(!LobbyGetInt(pData, DataSize, Offset, Client.m_Score)) break;
                if(!LobbyGetInt(pData, DataSize, Offset, IsPlayer)) break;
                if(!LobbyGetString(pData, DataSize, Offset, aTmp, sizeof(aTmp))) break;
                Client.m_Player = IsPlayer != 0;
                pServer->m_vClients.push_back(Client);
        }
        pServer->m_LastInfoTick = m_pGameContext->Server()->Tick();
        log_info("braintee_lobby", "ParseServerInfo: port=%d players=%d/%d clients=%d/%d names=%zu", Port, pServer->m_PlayerCount, pServer->m_MaxPlayers, pServer->m_ClientCount, pServer->m_MaxClients, pServer->m_vClients.size());
        ExpireServerInfoIfChanged();
        return true;
}

void CStealTeeLobby::ExpireServerInfoIfChanged()
{
        int PlayerCount = 0;
        int MaxPlayers = 0;
        int ClientCount = 0;
        int MaxClients = 0;
        GetExternalServerInfoCounts(&PlayerCount, &MaxPlayers, &ClientCount, &MaxClients);
        if(PlayerCount == m_LastPublishedPlayerCount && MaxPlayers == m_LastPublishedMaxPlayers && ClientCount == m_LastPublishedClientCount && MaxClients == m_LastPublishedMaxClients)
                return;
        m_LastPublishedPlayerCount = PlayerCount;
        m_LastPublishedMaxPlayers = MaxPlayers;
        m_LastPublishedClientCount = ClientCount;
        m_LastPublishedMaxClients = MaxClients;
        log_info("braintee_lobby", "serverinfo changed: players=%d/%d clients=%d/%d", PlayerCount, MaxPlayers, ClientCount, MaxClients);
        m_pGameContext->Server()->ExpireServerInfo();
}

void CStealTeeLobby::Tick()
{
        if(!Enabled())
                return;
        ReadResponses();
        const int Tick = m_pGameContext->Server()->Tick();
        if(m_LastQueryTick == 0 || Tick - m_LastQueryTick >= m_pGameContext->Server()->TickSpeed() * 3)
        {
                QueryServers();
                m_LastQueryTick = Tick;
        }
        for(int ClientId = 0; ClientId < SERVER_MAX_CLIENTS; ClientId++)
        {
                if(!m_pGameContext->m_apPlayers[ClientId])
                        continue;
                int Selected = SelectServer(ClientId);
                m_SelectedServer[ClientId] = Selected;
                SendSelectionBroadcast(ClientId, Selected);
        }
}

int CStealTeeLobby::SelectServer(int ClientId) const
{
        const CCharacter *pChr = m_pGameContext->GetPlayerChar(ClientId);
        if(!pChr)
                return -2;
        CNetObj_PlayerInput Input = m_pGameContext->GetLastPlayerInput(ClientId);
        vec2 Aim = vec2(Input.m_TargetX, Input.m_TargetY);
        if(length(Aim) < 0.001f)
                return -2;
        Aim = normalize(Aim);
        const vec2 From = pChr->m_Pos;
        float BestScore = 0.985f;
        int Best = -2;
        auto Check = [&](vec2 Pos, int Index) {
                vec2 To = Pos - From;
                float Dist = length(To);
                if(Dist < 1.0f || Dist > 1600.0f)
                        return;
                float Score = dot(normalize(To), Aim);
                if(Score > BestScore)
                {
                        BestScore = Score;
                        Best = Index;
                }
        };
        for(size_t i = 0; i < m_vServers.size(); i++)
        {
                if(m_vServers[i].m_HasTile)
                        Check(m_vServers[i].m_Pos, (int)i);
        }
        if(m_AutoTile.has_value())
                Check(m_AutoTile.value(), -1);
        return Best;
}

int CStealTeeLobby::AutoServer() const
{
        std::vector<int> vCandidates;
        for(size_t i = 0; i < m_vServers.size(); i++)
        {
                const auto &Server = m_vServers[i];
                if(!Server.m_RedirectTarget)
                        continue;
                if(Server.m_MaxPlayers <= 0 || Server.m_PlayerCount < Server.m_MaxPlayers)
                        vCandidates.push_back((int)i);
        }
        if(vCandidates.empty())
                return -1;
        int Index = m_pGameContext->Server()->Tick() % vCandidates.size();
        return vCandidates[Index];
}

void CStealTeeLobby::OnClientDirectInput(int ClientId, const CNetObj_PlayerInput *pInput)
{
        if(!Enabled() || !pInput)
                return;
        const bool Pressed = (pInput->m_Fire & 1) && !(m_LastFire[ClientId] & 1);
        m_LastFire[ClientId] = pInput->m_Fire;
        if(!Pressed)
                return;
        int Selected = m_SelectedServer[ClientId];
        if(Selected == -1)
                Selected = g_Config.m_SvStealTeeLobbyAutoPort > 0 ? -1 : AutoServer();
        if(Selected == -1 && g_Config.m_SvStealTeeLobbyAutoPort > 0)
        {
                m_pGameContext->Server()->RedirectClient(ClientId, g_Config.m_SvStealTeeLobbyAutoPort);
                return;
        }
        if(Selected >= 0 && Selected < (int)m_vServers.size())
                m_pGameContext->Server()->RedirectClient(ClientId, m_vServers[Selected].m_Port);
}

void CStealTeeLobby::SendSelectionBroadcast(int ClientId, int ServerIndex) const
{
        if(ServerIndex < -1)
                return;
        log_info("braintee_lobby", "Snap broadcast client=%d server_index=%d", ClientId, ServerIndex);
        char aBuf[512];
        if(ServerIndex == -1)
        {
                str_copy(aBuf, "auto\n0/0\nClick to join\nКликни, чтобы присоединиться                                                                                                                        ");
        }
        else
        {
                const auto &Server = m_vServers[ServerIndex];
                str_format(aBuf, sizeof(aBuf), "%s\n%d/%d\nClick to join\nКликни, чтобы присоединиться                                                                                                                        ", Server.m_Name.c_str(), Server.m_PlayerCount, Server.m_MaxPlayers);
        }
        m_pGameContext->SendBroadcast(aBuf, ClientId, false);
}

void CStealTeeLobby::SnapServerTee(int SnappingClient, int SnapId, const vec2 &Pos, const char *pName, const char *pClan, const char *pSkin) const
{
        if(SnapId < 0 || SnapId >= MAX_CLIENTS || !m_pGameContext->Server()->ClientSlotEmpty(SnapId))
        {
                log_info("braintee_lobby", "SnapServerTee: skip snap_id=%d empty=%d", SnapId, (int)(SnapId >= 0 && SnapId < MAX_CLIENTS && m_pGameContext->Server()->ClientSlotEmpty(SnapId)));
                return;
        }
        CNetObj_ClientInfo ClientInfo = {};
        LobbySnapStrToInts(ClientInfo.m_aName, std::size(ClientInfo.m_aName), pName);
        LobbySnapStrToInts(ClientInfo.m_aClan, std::size(ClientInfo.m_aClan), pClan);
        LobbySnapStrToInts(ClientInfo.m_aSkin, std::size(ClientInfo.m_aSkin), pSkin);
        ClientInfo.m_Country = 0;
        ClientInfo.m_UseCustomColor = 1;
        ClientInfo.m_ColorBody = 5332305;
        ClientInfo.m_ColorFeet = 4740123;
        m_pGameContext->Server()->SnapNewItem(SnapId, ClientInfo);

        CNetObj_PlayerInfo PlayerInfo = {};
        PlayerInfo.m_ClientId = SnapId;
        PlayerInfo.m_Team = TEAM_RED;
        PlayerInfo.m_Score = -1;
        m_pGameContext->Server()->SnapNewItem(SnapId, PlayerInfo);

        CNetObj_Character Character = {};
        Character.m_X = round_to_int(Pos.x);
        Character.m_Y = round_to_int(Pos.y);
        Character.m_VelX = 0;
        Character.m_VelY = 0;
        Character.m_Angle = 0;
        Character.m_Direction = 0;
        Character.m_Jumped = 0;
        Character.m_HookedPlayer = -1;
        Character.m_HookState = HOOK_IDLE;
        Character.m_HookTick = 0;
        Character.m_HookX = Character.m_X;
        Character.m_HookY = Character.m_Y;
        Character.m_Weapon = -1;
        Character.m_Health = 10;
        Character.m_Armor = 0;
        m_pGameContext->Server()->SnapNewItem(SnapId, Character);

        CNetObj_DDNetCharacter DDNetCharacter = {};
        DDNetCharacter.m_Flags = CHARACTERFLAG_SOLO | CHARACTERFLAG_COLLISION_DISABLED;
        DDNetCharacter.m_FreezeEnd = 0;
        DDNetCharacter.m_Jumps = 0;
        DDNetCharacter.m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;
        m_pGameContext->Server()->SnapNewItem(SnapId, DDNetCharacter);

        if(SnappingClient >= 0 && SnappingClient < SERVER_MAX_CLIENTS && m_SelectedServer[SnappingClient] >= -1)
        {
                const CCharacter *pChr = m_pGameContext->GetPlayerChar(SnappingClient);
                if(pChr && ((m_SelectedServer[SnappingClient] == -1 && SnapId == m_AutoSnapId) || (m_SelectedServer[SnappingClient] >= 0 && m_vServers[m_SelectedServer[SnappingClient]].m_SnapId == SnapId)))
                {
                        m_pGameContext->SnapLaserObject(CSnapContext(m_pGameContext->GetClientVersion(SnappingClient), m_pGameContext->Server()->IsSixup(SnappingClient), SnappingClient), SnapId, Pos, pChr->m_Pos, m_pGameContext->Server()->Tick(), SnappingClient, LASERTYPE_GUN, 0, -1);
                }
        }
}

void CStealTeeLobby::Snap(int SnappingClient) const
{
        if(!Enabled())
                return;
        static const char *s_apSkins[] = {"twintri", "toptri", "warpaint", "pinky", "redstripe"};
        for(size_t i = 0; i < m_vServers.size(); i++)
        {
                const auto &Server = m_vServers[i];
                if(!Server.m_HasTile)
                        continue;
                char aClan[MAX_CLAN_LENGTH];
                str_format(aClan, sizeof(aClan), "%d/%d", Server.m_PlayerCount, Server.m_MaxPlayers);
                SnapServerTee(SnappingClient, Server.m_SnapId, Server.m_Pos, Server.m_Name.c_str(), aClan, s_apSkins[i % std::size(s_apSkins)]);
        }
        if(m_AutoTile.has_value() && m_AutoSnapId >= 0)
                SnapServerTee(SnappingClient, m_AutoSnapId, m_AutoTile.value(), "auto", "", "twintri");
}

bool CStealTeeLobby::GetExternalServerInfoCounts(int *pPlayerCount, int *pMaxPlayers, int *pClientCount, int *pMaxClients) const
{
        if(!Enabled())
                return false;
        int PlayerCount = 0;
        int MaxPlayers = 0;
        int ClientCount = 0;
        int MaxClients = 0;
        for(const auto &Server : m_vServers)
        {
                PlayerCount += Server.m_PlayerCount;
                MaxPlayers += Server.m_MaxPlayers > 0 ? Server.m_MaxPlayers : SERVER_MAX_CLIENTS;
                ClientCount += Server.m_ClientCount;
                MaxClients += Server.m_MaxClients > 0 ? Server.m_MaxClients : SERVER_MAX_CLIENTS;
        }
        *pPlayerCount = PlayerCount;
        *pMaxPlayers = std::max(MaxPlayers, PlayerCount);
        *pClientCount = ClientCount;
        *pMaxClients = std::max(MaxClients, ClientCount);
        return true;
}

bool CStealTeeLobby::WriteExternalServerInfo(CJsonWriter *pJsonWriter) const
{
        if(!Enabled())
                return false;
        log_info("braintee_lobby", "QueryServers: %zu servers", m_vServers.size());
        for(const auto &Server : m_vServers)
        {
                for(const auto &Client : Server.m_vClients)
                {
                        pJsonWriter->BeginObject();
                        pJsonWriter->WriteAttribute("name");
                        pJsonWriter->WriteStrValue(Client.m_aName);
                        pJsonWriter->WriteAttribute("clan");
                        pJsonWriter->WriteStrValue(Client.m_aClan);
                        pJsonWriter->WriteAttribute("country");
                        pJsonWriter->WriteIntValue(Client.m_Country);
                        pJsonWriter->WriteAttribute("score");
                        pJsonWriter->WriteIntValue(Client.m_Score);
                        pJsonWriter->WriteAttribute("is_player");
                        pJsonWriter->WriteBoolValue(Client.m_Player);
                        pJsonWriter->EndObject();
                }
        }
        return true;
}
