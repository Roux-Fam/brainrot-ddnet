#include "braintee_tiles.h"

#include <game/mapitems.h>

namespace BrainTeeTiles
{
bool IsSpawnEntity(int EntityIndex)
{
	return EntityIndex >= ENTITY_BRAINTEE_SPAWN_TIER1 && EntityIndex <= ENTITY_BRAINTEE_SPAWN_TIER3;
}

bool IsSpawnGameTile(int TileIndex)
{
	return TileIndex == TILE_BRAINTEE_SPAWN_TIER1 || TileIndex == TILE_BRAINTEE_SPAWN_TIER2 || TileIndex == TILE_BRAINTEE_SPAWN_TIER3;
}

bool IsSpawnTuneNumber(int TuneNumber)
{
	return TuneNumber == TUNE_SPAWN_TIER1 || TuneNumber == TUNE_SPAWN_TIER2 || TuneNumber == TUNE_SPAWN_TIER3;
}

int TierFromEntity(int EntityIndex)
{
	if(EntityIndex == ENTITY_BRAINTEE_SPAWN_TIER1)
		return 1;
	if(EntityIndex == ENTITY_BRAINTEE_SPAWN_TIER2)
		return 2;
	if(EntityIndex == ENTITY_BRAINTEE_SPAWN_TIER3)
		return 3;
	return 0;
}

int TierFromGameTile(int TileIndex)
{
	if(TileIndex == TILE_BRAINTEE_SPAWN_TIER1)
		return 1;
	if(TileIndex == TILE_BRAINTEE_SPAWN_TIER2)
		return 2;
	if(TileIndex == TILE_BRAINTEE_SPAWN_TIER3)
		return 3;
	return 0;
}

int TierFromTuneNumber(int TuneNumber)
{
	if(TuneNumber == TUNE_SPAWN_TIER1)
		return 1;
	if(TuneNumber == TUNE_SPAWN_TIER2)
		return 2;
	if(TuneNumber == TUNE_SPAWN_TIER3)
		return 3;
	return 0;
}
}
