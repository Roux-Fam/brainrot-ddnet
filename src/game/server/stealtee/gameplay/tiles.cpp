#include <game/server/stealtee/gameplay/tiles.h>

#include <game/mapitems.h>

namespace StealTeeTiles
{
bool IsBaseTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_BASE;
}

bool IsSlotTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_SLOT;
}

bool IsDoorTopTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_DOOR_TOP;
}

bool IsDoorBottomTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_DOOR_BOTTOM;
}

bool IsButtonTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_BUTTON;
}

bool IsSellTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_SELL;
}

bool IsRichHookTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_RICH_HOOK;
}

bool IsBlockerTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_BLOCKER;
}

bool IsJailTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_JAIL;
}

bool IsRouletteTile(int TileIndex)
{
	return TileIndex >= TILE_STEALTEE_ROULETTE_ZONE && TileIndex <= TILE_STEALTEE_ROULETTE_EVEN;
}

bool IsRouletteBetTile(int TileIndex)
{
	return TileIndex >= TILE_STEALTEE_ROULETTE_1_12 && TileIndex <= TILE_STEALTEE_ROULETTE_EVEN;
}

bool IsStealTeeTile(int TileIndex)
{
	return IsBaseTile(TileIndex) || IsSlotTile(TileIndex) || IsDoorTopTile(TileIndex) ||
	       IsDoorBottomTile(TileIndex) || IsButtonTile(TileIndex) || IsSellTile(TileIndex) ||
	       IsRichHookTile(TileIndex) || IsBlockerTile(TileIndex) || IsJailTile(TileIndex) || IsRouletteTile(TileIndex) ||
	       TileIndex == TILE_STEALTEE_SPAWNER_TIER_1 || TileIndex == TILE_STEALTEE_SPAWNER_TIER_2 ||
	       TileIndex == TILE_STEALTEE_SPAWNER_TIER_3;
}

bool IsBaseRelatedTile(int TileIndex)
{
	return IsBaseTile(TileIndex) || IsSlotTile(TileIndex) || IsDoorTopTile(TileIndex) ||
	       IsDoorBottomTile(TileIndex) || IsButtonTile(TileIndex) || IsSellTile(TileIndex) ||
	       IsBlockerTile(TileIndex);
}

bool IsSpawnEntity(int EntityIndex)
{
	return EntityIndex >= ENTITY_STEALTEE_SPAWNER && EntityIndex <= ENTITY_STEALTEE_ADMIN_SPAWNER;
}

bool IsSpawnGameTile(int TileIndex)
{
	return TileIndex == TILE_STEALTEE_SPAWNER_TIER_1 || TileIndex == TILE_STEALTEE_SPAWNER_TIER_2 ||
	       TileIndex == TILE_STEALTEE_SPAWNER_TIER_3;
}

ESpawnerType SpawnerTypeFromEntity(int EntityIndex)
{
	if(EntityIndex == ENTITY_STEALTEE_SPAWNER)
		return SPAWNER_TIER_1;
	if(EntityIndex == ENTITY_STEALTEE_HARD_SPAWNER)
		return SPAWNER_TIER_2;
	if(EntityIndex == ENTITY_STEALTEE_ADMIN_SPAWNER)
		return SPAWNER_TIER_3;
	return SPAWNER_NONE;
}

ESpawnerType SpawnerTypeFromGameTile(int TileIndex)
{
	if(TileIndex == TILE_STEALTEE_SPAWNER_TIER_1)
		return SPAWNER_TIER_1;
	if(TileIndex == TILE_STEALTEE_SPAWNER_TIER_2)
		return SPAWNER_TIER_2;
	if(TileIndex == TILE_STEALTEE_SPAWNER_TIER_3)
		return SPAWNER_TIER_3;
	return SPAWNER_NONE;
}

ETileRole TileRoleFromIndex(int TileIndex)
{
	if(IsBaseTile(TileIndex))
		return TILE_ROLE_BASE;
	if(IsSlotTile(TileIndex))
		return TILE_ROLE_SLOT;
	if(IsDoorTopTile(TileIndex))
		return TILE_ROLE_DOOR_TOP;
	if(IsDoorBottomTile(TileIndex))
		return TILE_ROLE_DOOR_BOTTOM;
	if(IsButtonTile(TileIndex))
		return TILE_ROLE_BUTTON;
	if(IsSellTile(TileIndex))
		return TILE_ROLE_SELL;
	if(IsRichHookTile(TileIndex))
		return TILE_ROLE_RICH_HOOK;
	if(IsBlockerTile(TileIndex))
		return TILE_ROLE_BLOCKER;
	if(TileIndex == TILE_STEALTEE_SPAWNER_TIER_1)
		return TILE_ROLE_SPAWNER_TIER_1;
	if(TileIndex == TILE_STEALTEE_SPAWNER_TIER_2)
		return TILE_ROLE_SPAWNER_TIER_2;
	if(TileIndex == TILE_STEALTEE_SPAWNER_TIER_3)
		return TILE_ROLE_SPAWNER_TIER_3;
	return TILE_ROLE_NONE;
}
}
