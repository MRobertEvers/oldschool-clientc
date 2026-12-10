#ifndef SRC_APP_APP_SCRIPT_DEBUG_H
#define SRC_APP_APP_SCRIPT_DEBUG_H

/*
 * The script debugger's "Debug-" menu rows (docs/SCRIPT_DEBUGGER.md §6).
 *
 * A server running the debugger tells a player who may use it what is halted
 * around them (TORIRS_CONTROL_DEBUG_STATE, net/torirs_control.h). From the
 * first such frame the opened menu (never the hover line, never a left
 * click's default) carries rows to pause and resume the zone under the
 * cursor, its instance or the world, and to break in the next script that
 * runs for an npc, a player or a loc. Each row sends one DEBUG_REQ; the
 * server decides, and answers with a game message.
 */

#include <stdint.h>

#include "net/torirs_control.h"

struct App;
struct TorirsControlFrame;
struct UIMinimenu;
struct UIMinimenuOption;

struct AppScriptDebug
{
    /** TORIRS_CONTROL_DEBUG_* flags; 0 until a server sends a state. */
    uint32_t flags;
    int zone_count;
    uint32_t zones[TORIRS_CONTROL_DEBUG_ZONES_MAX];
};

/** The session ended: no server has said anything yet, so no rows. */
void
App_ScriptDebugReset(struct App* app);

/** DEBUG_STATE from the server. */
void
App_ScriptDebugState(
    struct App* app,
    struct TorirsControlFrame const* frame);

/** 1 when the server said the zone of this tile is halted. */
int
App_ScriptDebugHalted(
    struct App const* app,
    int x,
    int z,
    int level);

/** Add the "Debug-" rows to an opened menu, one set per kind of pick. */
void
App_ScriptDebugMenuBuild(
    struct App* app,
    struct UIMinimenu* menu);

/** Run one (RS_MINIMENU_ACTION_SCRIPT_DEBUG). Returns 0: nothing to show. */
int
App_ScriptDebugRun(
    struct App* app,
    struct UIMinimenuOption const* opt);

#endif
