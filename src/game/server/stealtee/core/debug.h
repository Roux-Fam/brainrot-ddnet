#ifndef GAME_SERVER_STEALTEE_CORE_DEBUG_H
#define GAME_SERVER_STEALTEE_CORE_DEBUG_H

// Verbose StealTee tracing. Keep disabled by default; enable locally only while
// chasing a crash, otherwise it floods the server console.
#define StealTeeDbg(...) do {} while(false)

class CGameContext;
void StealTeeRepairWorldSwitchers(CGameContext *pGameContext);
void StealTeeActivateDoorSwitchFilter(CGameContext *pGameContext);
void StealTeeDeactivateDoorSwitchFilter();

#endif
