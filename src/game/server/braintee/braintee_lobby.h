#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_LOBBY_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_LOBBY_H

#include <base/vmath.h>
#include <engine/shared/network.h>
#include <engine/shared/protocol.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class CGameContext;
class CJsonWriter;
struct CNetObj_PlayerInput;

struct SBrainTeeLobbyClient
{
        char m_aName[MAX_NAME_LENGTH] = "";
        char m_aClan[MAX_CLAN_LENGTH] = "";
        int m_Country = 0;
        int m_Score = 0;
        bool m_Player = true;
};

class CBrainTeeLobby
{
        static constexpr int LOBBY_SERVER_TILE = 180;
        static constexpr int LOBBY_AUTO_TILE = 181;
        struct SServer
        {
                std::string m_Name;
                std::string m_Host;
                int m_Port = 0;
                bool m_RedirectTarget = true;
                vec2 m_Pos = vec2(0, 0);
                bool m_HasTile = false;
                int m_SnapId = -1;
                int m_PlayerCount = 0;
                int m_MaxPlayers = 0;
                int m_ClientCount = 0;
                int m_MaxClients = 0;
                int64_t m_LastInfoTick = 0;
                std::vector<SBrainTeeLobbyClient> m_vClients;
        };

        CGameContext *m_pGameContext = nullptr;
        std::vector<SServer> m_vServers;
        std::vector<vec2> m_vServerTiles;
        std::optional<vec2> m_AutoTile;
        int m_AutoSnapId = -1;
        int m_SelectedServer[MAX_CLIENTS] = {};
        int m_LastFire[MAX_CLIENTS] = {};
        CNetClient m_NetClient;
        bool m_NetOpened = false;
        int64_t m_LastQueryTick = 0;
        int m_LastPublishedPlayerCount = -1;
        int m_LastPublishedMaxPlayers = -1;
        int m_LastPublishedClientCount = -1;
        int m_LastPublishedMaxClients = -1;

        void CloseSocket();
        bool EnsureSocket();
        void ParseServersConfig();
        void AssignTiles();
        void QueryServers();
        void ReadResponses();
        bool ParseServerInfo(const unsigned char *pData, int DataSize, int Port);
        void ExpireServerInfoIfChanged();
        int SelectServer(int ClientId) const;
        int AutoServer() const;
        void SendSelectionBroadcast(int ClientId, int ServerIndex) const;
        void SnapServerTee(int SnappingClient, int SnapId, const vec2 &Pos, const char *pName, const char *pClan, const char *pSkin) const;

public:
        ~CBrainTeeLobby();
        void Init(CGameContext *pGameContext);
        void Reset();
        bool Enabled() const;
        void OnGameTile(int TileIndex, vec2 Pos);
        void FinalizeMapTiles();
        void Tick();
        void Snap(int SnappingClient) const;
        void OnClientDirectInput(int ClientId, const CNetObj_PlayerInput *pInput);
        bool GetExternalServerInfoCounts(int *pPlayerCount, int *pMaxPlayers, int *pClientCount, int *pMaxClients) const;
        bool WriteExternalServerInfo(CJsonWriter *pJsonWriter) const;
};

#endif
