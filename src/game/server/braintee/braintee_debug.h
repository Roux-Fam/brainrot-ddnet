#ifndef GAME_SERVER_BRAINTEE_BRAINTEE_DEBUG_H
#define GAME_SERVER_BRAINTEE_BRAINTEE_DEBUG_H

// Verbose BrainTee tracing. Keep disabled by default; enable locally only while
// chasing a crash, otherwise it floods the server console.
#define BrainTeeDbg(...) do {} while(false)

class CGameContext;
void BrainTeeRepairWorldSwitchers(CGameContext *pGameContext);
void BrainTeeActivateDoorSwitchFilter(CGameContext *pGameContext);
void BrainTeeDeactivateDoorSwitchFilter();

#endif
