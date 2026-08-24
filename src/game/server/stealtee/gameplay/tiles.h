#ifndef GAME_SERVER_STEALTEE_GAMEPLAY_TILES_H
#define GAME_SERVER_STEALTEE_GAMEPLAY_TILES_H

namespace StealTeeTiles
{
constexpr int DOOR_SUBTYPE_CLOSED = 1;
constexpr int DOOR_SUBTYPE_OPEN = 2;

constexpr int MAX_DOOR_TILES = 7;

enum ESpawnerType
{
	SPAWNER_NONE = 0,
	SPAWNER_TIER_1,
	SPAWNER_TIER_2,
	SPAWNER_TIER_3,
};

enum ETileRole
{
	TILE_ROLE_NONE = 0,
	TILE_ROLE_BASE,
	TILE_ROLE_SLOT,
	TILE_ROLE_DOOR_TOP,
	TILE_ROLE_DOOR_BOTTOM,
	TILE_ROLE_BUTTON,
	TILE_ROLE_SELL,
	TILE_ROLE_RICH_HOOK,
	TILE_ROLE_BLOCKER,
	TILE_ROLE_SPAWNER_TIER_1,
	TILE_ROLE_SPAWNER_TIER_2,
	TILE_ROLE_SPAWNER_TIER_3,
};

bool IsBaseTile(int TileIndex);
bool IsSlotTile(int TileIndex);
bool IsDoorTopTile(int TileIndex);
bool IsDoorBottomTile(int TileIndex);
bool IsButtonTile(int TileIndex);
bool IsSellTile(int TileIndex);
bool IsRichHookTile(int TileIndex);
bool IsBlockerTile(int TileIndex);
bool IsJailTile(int TileIndex);
bool IsRouletteTile(int TileIndex);
bool IsRouletteBetTile(int TileIndex);
bool IsStealTeeTile(int TileIndex);
bool IsBaseRelatedTile(int TileIndex);

bool IsSpawnEntity(int EntityIndex);
bool IsSpawnGameTile(int TileIndex);
ESpawnerType SpawnerTypeFromEntity(int EntityIndex);
ESpawnerType SpawnerTypeFromGameTile(int TileIndex);
ETileRole TileRoleFromIndex(int TileIndex);
}

#endif
