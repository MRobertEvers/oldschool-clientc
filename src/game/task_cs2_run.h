#ifndef TASK_CS2_RUN_H
#define TASK_CS2_RUN_H

#include "asyncio.h"
#include "engine/asset_requests.h"

#include <stdint.h>

struct RS_CS2Host;
struct RS_CS2VarTransmitHook;
struct CS2VM2_Script;

/**
 * Cooperative CS2 script runner: binds RS_CS2Host_Exec, runs CS2VM2_ThreadRun,
 * and on YIELD queues the wait task the request's plan makes (it awaits what
 * the request needs through the host's assets table), joins it, then
 * re-enters ThreadRun (CS2VM2 restores the opcode site so the host succeeds
 * without PushCallScript).
 */
struct ToriRS_Task*
CreateTask_CS2Run(
    struct RS_CS2Host* host,
    int script_id,
    int active_component_id,
    int dot_component_id,
    int const* int_args,
    int int_arg_count);

/**
 * CS2Run with mixed positional hook args. args/arg_count is the full positional
 * list; str_mask bit i marks position i as a string arg whose value comes from
 * str_args[] (position order, k-th set bit -> str_args[k]). Ints fill the
 * script's int locals in order, strings its string locals in order.
 */
struct ToriRS_Task*
CreateTask_CS2RunMixed(
    struct RS_CS2Host* host,
    int script_id,
    int active_component_id,
    int dot_component_id,
    int const* args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count);

/**
 * Mark positions of a CS2Run task's argument list as longs: bit i set means
 * position i is long_args[i] (positional, the int_args index), filling the
 * script's long locals in order. Only RUNCLIENTSCRIPT sends them (rev 241).
 */
void
Task_CS2Run_SetLongArgs(
    struct ToriRS_Task* task,
    uint64_t long_mask,
    int64_t const* long_args);

struct RS_ClientOpContext;

/**
 * The active subject of kind `subject->kind` this script runs for (a client
 * trigger's npc or loc, app/app_client_trigger.c): written to the host's
 * client-op register (RS_ClientOpActiveSet) at the script's first step, so
 * each of twenty-six npc-add scripts queued in one settle reads its own npc.
 * The subject is the script's own data -- copied here -- not a second task
 * queued in front of it.
 */
void
Task_CS2Run_SetSubject(
    struct ToriRS_Task* task,
    struct RS_ClientOpContext const* subject);

/** Same as CreateTask_CS2Run but starts from an already-loaded script pointer. */
struct ToriRS_Task*
CreateTask_CS2RunScript(
    struct RS_CS2Host* host,
    struct CS2VM2_Script* script,
    int active_component_id,
    int dot_component_id,
    int const* int_args,
    int int_arg_count);

/**
 * Run registered inv-transmit hooks whose triggers match container_id
 * (or all hooks when container_id < 0).
 */
struct ToriRS_Task*
CreateTask_CS2InvTransmitDispatch(
    struct RS_CS2Host* host,
    int container_id);

/** Resume inv hooks that missed a matching change while hidden. */
struct ToriRS_Task*
CreateTask_CS2InvTransmitUnhideDispatch(
    struct RS_CS2Host* host);

/**
 * Run registered var-transmit hooks whose triggers match var_id
 * (or all hooks when var_id < 0).
 */
struct ToriRS_Task*
CreateTask_CS2VarTransmitDispatch(
    struct RS_CS2Host* host,
    int var_id);

/** Whether a transmit listener is due: the reference's per-component rule
 *  (task_cs2_run.c). `serial` is the channel's change count and must be past
 *  `last_seen_serial`; `ring` is that channel's RS_CS2_HOST_CHANGE_RING ids.
 *  `trigger_ids` is sorted ascending (a hook's interned list always is). */
int
RS_CS2_TransmitHookDue(
    int const* trigger_ids,
    int trigger_count,
    uint32_t last_seen_serial,
    uint32_t serial,
    int const* ring);

/**
 * Same, for a whole set of changed var ids (RS_CS2Host::var_changed_ids): a hook
 * runs when any of them is one of its triggers. An empty set means every hook,
 * which is what an unhide needs (the trigger lists say nothing about it).
 */
struct ToriRS_Task*
CreateTask_CS2VarTransmitDispatchSet(
    struct RS_CS2Host* host,
    int const* var_ids,
    int var_count);

/** Resume var hooks that missed a matching change while hidden. */
struct ToriRS_Task*
CreateTask_CS2VarTransmitUnhideDispatch(
    struct RS_CS2Host* host);

/** True when a var-transmit hook's compiled varp trigger set intersects the
 * changed base-varp ids. A zero-sized side is the wildcard form. */
int
RS_CS2_VarTransmitTriggersMatch(
    struct RS_CS2VarTransmitHook const* hook,
    int const* var_ids,
    int var_count);

/**
 * Run every `on_sub_change` hook in the tree.
 *
 * These are the "a sub-interface came or went" scripts, and the gameframe's are
 * what decide whether the sidebar shows the tab strip or whatever replaced it.
 * The mount path already runs them (task_interface_open step 8); the *unmount*
 * path did not, so closing a side panel left the tabs hidden and the sidebar
 * blank. Hooks are snapshotted before the first one runs, because a hook may
 * mutate the tree it was found in.
 */
struct ToriRS_Task*
CreateTask_CS2SubChangeDispatch(struct RS_CS2Host* host);

/*
 * Re-run every IF_SETONMISCTRANSMIT hook: the run-energy and run-weight orbs.
 *
 * Driven once per logic tick from RS_CS2_DispatchTransmits when
 * misc_transmit_dirty is set. Unlike the var and inv dispatches there is no
 * trigger set to filter on — a misc hook registers no ids — so this fires all
 * of them, and the caller gates on a real value change instead. Hooks are
 * snapshotted before the first one runs, because a hook may mutate the tree it
 * was found in.
 */
struct ToriRS_Task*
CreateTask_CS2MiscTransmitDispatch(struct RS_CS2Host* host);

/*
 * Re-run every CC/IF_SETONFRIENDTRANSMIT hook: the friends (429) and ignore (432)
 * side panels.
 *
 * Same contract as the misc dispatch above — no trigger set, so every
 * registered hook fires — driven from RS_CS2_PumpTransmits when
 * friend_transmit_dirty is set. This is the ONLY thing that repaints those two
 * panels: their rows are cc_created from the client's own friend store and the
 * server can address none of them.
 */
struct ToriRS_Task*
CreateTask_CS2FriendTransmitDispatch(struct RS_CS2Host* host);

/* The no-trigger server transmits (friends chat, offer slots, trading post,
 * clan settings, clan channel): same contract as the friend dispatch. */
struct ToriRS_Task*
CreateTask_CS2ClanTransmitDispatch(struct RS_CS2Host* host);
struct ToriRS_Task*
CreateTask_CS2StockTransmitDispatch(struct RS_CS2Host* host);
struct ToriRS_Task*
CreateTask_CS2ActiveOffersTransmitDispatch(struct RS_CS2Host* host);
struct ToriRS_Task*
CreateTask_CS2ClanSettingsTransmitDispatch(struct RS_CS2Host* host);
struct ToriRS_Task*
CreateTask_CS2ClanChannelTransmitDispatch(struct RS_CS2Host* host);


/*
 * Re-run every CC/IF_SETONCHATTRANSMIT hook: the chatbox scrollback.
 *
 * Same contract again — no trigger set — driven from RS_CS2_PumpTransmits when
 * chat_transmit_dirty is set. This is the ONLY thing that draws a chat line at
 * a cache revision: interface 162 ships 500 empty text components and the
 * cache's own scripts fill them from the client's message store.
 */
struct ToriRS_Task*
CreateTask_CS2ChatTransmitDispatch(struct RS_CS2Host* host);

/** Re-run every stat-transmit hook whose trigger list names one of `stat_ids`
 *  (NULL/0 = every hook). The skill half of the var/inv reactive loop; the XP
 *  drop panel is its consumer. */
struct ToriRS_Task*
CreateTask_CS2StatTransmitDispatchSet(
    struct RS_CS2Host* host,
    int const* stat_ids,
    int stat_count);

/** Resume stat hooks that received a matching update while hidden. */
struct ToriRS_Task*
CreateTask_CS2StatTransmitUnhideDispatch(struct RS_CS2Host* host);

/*
 * What a yielded host request is waiting for, for a runner that CANNOT wait
 * (the plugin api's synchronous scripts.run): it abandons the run, awaits the
 * keys on the assets table itself (Assets_Await), and runs the script again on
 * a later frame.
 *
 * keys[0..count) are the records, as Task_CS2Run's own plain wait asks for
 * them. count 0 is a plan that needs no load at all: resume the thread at
 * once, exactly as the task does.
 */
struct CS2VM_HostRequest;
struct CS2RunAwait
{
    struct AssetKey keys[2];
    int count;
};

/*
 * What a debug build does when a script is about to park on `request`: plans
 * it as Task_CS2Run's resume does and aborts -- naming the call chain in
 * `thread` (may be NULL), the op, the plan and the asset key -- unless the plan
 * is on the allowlist of plans that may still wait (task_cs2_run.c,
 * k_task_cs2_may_wait). Returns otherwise. An NDEBUG build checks nothing.
 */
struct CS2VM2_Thread;
void
CS2Run_AssertMayWait(
    struct RS_CS2Host* host,
    struct CS2VM_HostRequest const* request,
    int script_id,
    struct CS2VM2_Thread const* thread);

/** 1 with `out` filled; 0 when only Task_CS2Run's own resume can satisfy the
 *  request (a group baked into the tree, a model set, an obj icon). */
int
CS2Run_RequestAwait(
    struct RS_CS2Host* host,
    struct CS2VM_HostRequest const* request,
    struct CS2RunAwait* out);

#endif /* TASK_CS2_RUN_H */
