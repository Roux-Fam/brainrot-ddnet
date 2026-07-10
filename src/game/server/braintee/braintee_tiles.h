#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_TILES_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_TILES_H

namespace BrainTeeTiles
{
enum
{
	TUNE_SPAWN_TIER1 = 201,
	TUNE_SPAWN_TIER2 = 202,
	TUNE_SPAWN_TIER3 = 203,
};

bool IsSpawnEntity(int EntityIndex);
bool IsSpawnGameTile(int TileIndex);
bool IsSpawnTuneNumber(int TuneNumber);

int TierFromEntity(int EntityIndex);
int TierFromGameTile(int TileIndex);
int TierFromTuneNumber(int TuneNumber);
}

#endif
