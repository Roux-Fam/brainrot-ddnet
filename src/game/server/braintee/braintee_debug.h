#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DEBUG_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DEBUG_H

#include <base/log.h>

// Verbose startup/persistence tracing. All lines use the "braintee-dbg" channel.
#define BrainTeeDbg(fmt, ...) log_info("braintee-dbg", fmt, ##__VA_ARGS__)

class CGameContext;
void BrainTeeRepairWorldSwitchers(CGameContext *pGameContext);
void BrainTeeActivateDoorSwitchFilter(CGameContext *pGameContext);
void BrainTeeDeactivateDoorSwitchFilter();

#endif
