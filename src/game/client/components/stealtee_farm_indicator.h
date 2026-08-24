#ifndef GAME_CLIENT_COMPONENTS_STEALTEE_FARM_INDICATOR_H
#define GAME_CLIENT_COMPONENTS_STEALTEE_FARM_INDICATOR_H

#include <game/client/component.h>

class CStealTeeFarmIndicator : public CComponent
{
	static constexpr int FARM_COINS_PER_DOT = 10;
	static constexpr int MAX_FARM_DOTS = 20;

	static bool IsStealTeeClient(int ClientId);
	static vec2 FarmDotPos(vec2 TeePos, int Index);

public:
	int Sizeof() const override { return sizeof(*this); }
	void OnRender() override;
};

#endif
