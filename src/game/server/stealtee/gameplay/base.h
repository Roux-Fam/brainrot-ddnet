#ifndef GAME_SERVER_STEALTEE_GAMEPLAY_BASE_H
#define GAME_SERVER_STEALTEE_GAMEPLAY_BASE_H

#include <base/vmath.h>

#include <string>
#include <unordered_map>
#include <vector>

class CGameContext;
class CCollision;
class CStealTeeAccountManager;
class CEntity;

class CDoor;

struct SStealTeeBase
{
	int m_BaseId = -1;
	vec2 m_AnchorPos = vec2(0, 0);
	std::vector<vec2> m_vBaseTiles;
	std::vector<vec2> m_vSlots;
	vec2 m_DoorTop = vec2(0, 0);
	vec2 m_DoorBottom = vec2(0, 0);
	bool m_HasDoor = false;
	int m_DoorColumnX = -1;
	int m_DoorTopTileY = -1;
	int m_DoorBottomTileY = -1;
	float m_DoorBlockMinY = 0.0f;
	float m_DoorBlockMaxY = 0.0f;
	vec2 m_ButtonPos = vec2(0, 0);
	bool m_HasButton = false;
	vec2 m_SellPos = vec2(0, 0);
	bool m_HasSell = false;
	std::vector<vec2> m_vBlockers;
	char m_aOwnerLogin[64] = "";
	std::vector<std::string> m_Members;
	bool m_DoorClosed = false;
	int m_DoorCloseUntilTick = 0;
	CDoor *m_pDoor = nullptr;
	CEntity *m_pDoorTimer = nullptr;
	int m_DoorSwitchNumber = 0;
};

class CStealTeeBaseManager
{
	CGameContext *m_pGameServer = nullptr;
	std::vector<SStealTeeBase> m_vBases;
	std::unordered_map<int, int> m_TileToBase;
	int m_NextDoorSwitchNumber = 1;

	void EnsureSwitchCapacity(int SwitchNumber);
	void SyncDoorSwitch(const SStealTeeBase &Base);
	void SyncDoorTiles(SStealTeeBase &Base);
	int BaseIdForDoorSwitch(int SwitchNumber) const;

	int FindBaseAtTile(int TileX, int TileY) const;
	void AssignTile(int TileX, int TileY, int BaseId);
	void FloodFillBase(int StartX, int StartY, int BaseId, std::vector<vec2> &vTiles);

public:
	void Init(CGameContext *pGameServer);
	void BuildFromMap();
	void RestoreOwnership(const CStealTeeAccountManager &Accounts);
	void SetupDoorSwitchesAndCollision();
	void Tick();

	int BaseIdAt(vec2 Pos) const;
	int BaseIdAtTile(int TileX, int TileY) const;
	const SStealTeeBase *GetBase(int BaseId) const;
	SStealTeeBase *GetBase(int BaseId);
	int NumBases() const { return (int)m_vBases.size(); }
	int SlotIndexAt(int BaseId, vec2 Pos) const;
	int FindBaseIdAtButton(vec2 Pos) const;
	int FindBaseIdAtDoor(vec2 Pos) const;
	int FindBaseIdAtSell(vec2 Pos) const;
	int FindNearestBaseId(int TileX, int TileY, int MaxDist) const;
	void AssignOrphanBaseTiles();
	bool TryClaimBase(int ClientId, int BaseId);
	void ReleaseBase(int BaseId);
	bool IsOwner(int BaseId, const char *pLogin) const;
	bool CanUseBase(int BaseId, const char *pLogin) const;
	bool CanAccess(int BaseId, const char *pLogin) const;
	int BaseIdForOwner(const char *pLogin) const;
	int NearestFreeBaseId(vec2 Pos) const;
	void OnButtonHit(int BaseId, int CloseSeconds);
	void SetDoorClosed(int BaseId, bool Closed);
	void SpawnDoorEntities();
	bool IsDoorClosed(int BaseId) const;
	vec2 DoorCenter(int BaseId) const;
	vec2 HomeSpawnPos(int BaseId) const;
	bool FilterDoorSwitch(unsigned char SwitchNumber, int ClientId, bool DefaultActive) const;
};

bool StealTeeDoorSwitchFilter(unsigned char SwitchNumber, int ClientId, bool DefaultActive);

#endif
