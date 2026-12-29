#ifndef SRC_GAME_RS_CS2_DISPATCH_H
#define SRC_GAME_RS_CS2_DISPATCH_H

#include <stddef.h>

#include "game/rs_cs2_host.h"
#include "input/torirs_input.h"
#include "task/task_runner.h"
#include "ui/uitree.h"

/*
 * The game layer's way to run a component's script hooks: each is RAISED
 * (game/cs2_call.h), with the event the caller set just before, and runs in its
 * turn when the App drains the main queue (App_MainQueueDrain, from the script
 * settle, the packet pump and the boot). UI code returns intents; the
 * application layer applies event context and calls this.
 */

/** Raise one hook. No-op if hook is NULL or unset. */
void
RS_CS2_DispatchHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook);

/** RS_CS2_DispatchHook for kind `kind` of node `node` of `tree`: the hook is
 *  read now. No-op when the node has no hook of that kind. */
void
RS_CS2_DispatchNodeHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITree const* tree,
    int32_t node,
    enum UITreeHookKind kind);

/** Is there a script to run: `hook` is not NULL, names a script, and the
 *  component id is real. The existence test RS_CS2_DispatchHook makes; a
 *  caller that must know whether a hook was raised makes it too. */
int
RS_CS2_HookIsSet(
    int component_id,
    struct UITreeRuntimeScriptHook const* hook);

/** Raise a clientscript named by id (RUNCLIENTSCRIPT, a role of the cache), with
 *  no component context: nothing in the tree triggered it, so `.cc_*` opcodes
 *  inside it have nothing to resolve against, as in the reference. str_mask bit
 *  i marks position i as the next of str_args. No-op for an id of 0 or less. */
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
 *  npc or loc): the host's active one when the script starts. */
void
RS_CS2_RunScriptAsSubject(
    struct RS_CS2Host* host,
    int script_id,
    struct RS_ClientOpContext const* subject);

/** RS_CS2_RunScript for a RUNCLIENTSCRIPT: long_mask bit i marks position i as
 *  the int64 long_args[i], and `*join` (may be NULL) counts the script until it
 *  has ended -- the quest driver's tick fence waits for the tick's own. */
void
RS_CS2_RunScriptLong(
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

/** Raise the on-resize listeners the scripts asked for (if_callonresize), in
 *  the order they asked. Returns how many. The caller has made the layout. */
int
RS_CS2_RaiseResizes(struct RS_CS2Host* host);

/** Raise the listeners of everything reported changed since the last time
 *  (game/cs2_transmit.h) and owe a settle. Free when nothing was. */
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
