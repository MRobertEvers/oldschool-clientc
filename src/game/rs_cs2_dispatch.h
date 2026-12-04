#ifndef SRC_GAME_RS_CS2_DISPATCH_H
#define SRC_GAME_RS_CS2_DISPATCH_H

#include <stddef.h>

#include "game/rs_cs2_host.h"
#include "input/torirs_input.h"
#include "task_runner.h"
#include "ui/uitree.h"

/*
 * The game layer's single entry point for executing component script hooks.
 * Owns the "how CS2 hooks run" policy: build the script task and POST it on
 * the main queue (host->main_queue, TaskRunner_Post), behind every packet and
 * script posted before it, and owe the frame a script settle
 * (frame_settle_pending). No caller names a queue. Nothing here runs a script:
 * the App's drain of the main queue does (App_DrainMain, from the script
 * settle, the packet pump and the boot). UI code returns intents; the
 * application layer applies event context and calls this. Widget-loaded
 * transmit traversal is coalesced into RS_CS2_PumpTransmits, run once per
 * logic tick.
 */

/** Post one hook on the main queue. A drain of the main queue runs it; this
 *  does not run the script. No-op if hook is NULL or unset. */
void
RS_CS2_DispatchHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook);

/** RS_CS2_DispatchHook for kind `kind` of node `node` of `tree`: the hook is
 *  read now and its arguments copied into the posted task. No-op when the node
 *  has no hook of that kind. */
void
RS_CS2_DispatchNodeHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITree const* tree,
    int32_t node,
    enum UITreeHookKind kind);

/** Is there a script to run: `hook` is not NULL, names a script, and the
 *  component id is real. The existence test RS_CS2_DispatchHook makes; a
 *  caller that must know whether a hook was posted makes it too. */
int
RS_CS2_HookIsSet(
    int component_id,
    struct UITreeRuntimeScriptHook const* hook);

/** Enqueue one onTimer fire for the node at `node_index`, reading its hook when
 *  the fire runs rather than now. For a timer pass that runs while earlier
 *  tasks -- a held RUNCLIENTSCRIPT released at the tick fence -- are still
 *  queued ahead of it and may replace the hook. A node reclaimed or a hook
 *  cleared in between fires nothing. One pending fire per component: while
 *  an earlier fire for the same node is queued and has not started, nothing
 *  is posted (RS_CS2Host::timer_fires_pending). */
void
RS_CS2_DispatchTimer(
    struct RS_CS2Host* host,
    int32_t node_index);

/** Process-wide counts of RS_CS2_DispatchTimer: fires posted, and fires not
 *  posted because the component's last one was still pending. */
void
RS_CS2_TimerFireCounts(
    uint64_t* posted,
    uint64_t* coalesced);

/** Run a clientscript the server named (RUNCLIENTSCRIPT), with no component
 *  context — nothing in the tree triggered it, so `.cc_*` opcodes inside it
 *  have nothing to resolve against, exactly as in the reference. Argument
 *  encoding matches the hook path: str_mask bit i marks position i as the
 *  string in str_args[i]. */
void
RS_CS2_RunScript(
    struct RS_CS2Host* host,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count);

/** RS_CS2_RunScript with no arguments, run for `subject` (a client trigger's
 *  npc or loc): the script writes it to the client-op register at its first
 *  step (Task_CS2Run_SetSubject), so the subject travels with the script it
 *  belongs to through every IO yield the script takes. */
void
RS_CS2_RunScriptAsSubject(
    struct RS_CS2Host* host,
    int script_id,
    struct RS_ClientOpContext const* subject);

/** RS_CS2_RunScript with int64 long arguments: long_mask bit i marks position
 *  i as the int64 long_args[i] (NULL when the mask is 0). A held
 *  RUNCLIENTSCRIPT with no quest driver to count it (plugins=none,
 *  App_FlushPendingClientScripts). */
void
RS_CS2_RunScriptLong(
    struct RS_CS2Host* host,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count,
    uint64_t long_mask,
    int64_t const* long_args);

/** RS_CS2_RunScript, with the task counted in `*join` until it ends -- however
 *  it ends (asyncio.h ToriRS_Task.join). For a caller that must know when the
 *  scripts it dispatched have finished: the quest driver's tick fence waits
 *  for the tick's held RUNCLIENTSCRIPTs (App_FlushPendingClientScripts).
 *  long_mask bit i marks position i as the int64 long_args[i] (positional,
 *  like int_args; NULL when the mask is 0). */
void
RS_CS2_RunScriptJoined(
    struct RS_CS2Host* host,
    int* join,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count,
    uint64_t long_mask,
    int64_t const* long_args);

/** Once per logic tick: if any widget was unhidden since the last pump, run the
 *  inv/var transmit traversals (per-hook serial gating makes quiet passes free).
 *  TS parity: processWidgetTransmits gated by widgetsLoadedDirty. */
void
RS_CS2_PumpTransmits(struct RS_CS2Host* host);

/** Nonzero when RS_CS2_PumpTransmits has work — i.e. when any dirty flag the
 *  pump consumes is set. This IS the pump's early-return guard, exported so a
 *  test can drive it one flag at a time; see rs_cs2_dispatch.c's flag table for
 *  why the guard had to stop being a hand-written condition list. */
int
RS_CS2_TransmitsPending(struct RS_CS2Host* host);

/** How many dirty flags the pump consumes. Pinned by test-cs2-transmit-pump so
 *  that adding a flag forces the one-flag-at-a-time case to be added with it. */
size_t
RS_CS2_TransmitDirtyFlagCount(void);

/** Set the script-visible event mouse coordinates. */
void
RS_CS2_SetEventMouse(struct RS_CS2Host* host, int x, int y);

/** Set the script-visible drag target as parent component + dynamic child index. */
void
RS_CS2_SetEventDragTarget(
    struct RS_CS2Host* host,
    struct UITree const* tree,
    int target_id);

/** Set the script-visible key event. See struct LibToriRS_KeyEvent for why
 *  key_typed carries the key CODE and key_pressed the CHARACTER. */
void
RS_CS2_SetEventKey(struct RS_CS2Host* host, int key_typed, int key_pressed);

/** Set the script-visible op index (1..10) for the next hook dispatch. Pass
 *  op_index 1 to restore the primary left-click default. */
void
RS_CS2_SetEventOp(struct RS_CS2Host* host, int op_index, int op_subindex);

/** Refresh the KEYHELD / KEYPRESSED snapshot from this frame's input. Call once
 *  per App_RunOnce, before any hook is dispatched. */
void
RS_CS2_SyncKeyState(
    struct RS_CS2Host* host,
    struct LibToriRS_Input const* input);

/** Refresh the MOUSE_GETX / MOUSE_GETY position from this frame's input. Call
 *  once per App_RunOnce, before any hook is dispatched: the hover chrome
 *  (tooltips) places itself at the pointer from inside an onmouserepeat hook. */
void
RS_CS2_SyncMouseState(
    struct RS_CS2Host* host,
    struct LibToriRS_Input const* input);

#endif
