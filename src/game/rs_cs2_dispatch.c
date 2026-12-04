#include "rs_cs2_dispatch.h"
#include "mem/torirs_mem.h"

#include "game/task_cs2_run.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
RS_CS2_SetEventMouse(
    struct RS_CS2Host* host,
    int x,
    int y)
{
    assert(host);
    host->event_mouse_x = x;
    host->event_mouse_y = y;
}

void
RS_CS2_SetEventKey(
    struct RS_CS2Host* host,
    int key_typed,
    int key_pressed)
{
    assert(host);
    host->event_key_typed = key_typed;
    host->event_key_pressed = key_pressed;
}

void
RS_CS2_SetEventOp(
    struct RS_CS2Host* host,
    int op_index,
    int op_subindex)
{
    assert(host);
    host->event_op_index = op_index;
    host->event_op_subindex = op_subindex;
}

void
RS_CS2_SyncKeyState(
    struct RS_CS2Host* host,
    struct LibToriRS_Input const* input)
{
    assert(host);
    assert(input);
    memcpy(host->osrs_key_held, input->osrs_key_held, sizeof(host->osrs_key_held));
    memcpy(host->osrs_key_pressed, input->osrs_key_pressed, sizeof(host->osrs_key_pressed));
}

void
RS_CS2_SyncMouseState(
    struct RS_CS2Host* host,
    struct LibToriRS_Input const* input)
{
    int mx;
    int my;

    assert(host);
    assert(input);
    mx = input->curr.mouse_x;
    my = input->curr.mouse_y;
    /* Off-canvas reads as (-1,-1): scripts test mouse_getx() = -1 to decide the
     * pointer left the client and tear their hover chrome down. */
    if( mx < 0 || my < 0 || mx >= UITREE_LAYOUT_ROOT_W || my >= UITREE_LAYOUT_ROOT_H )
    {
        mx = -1;
        my = -1;
    }
    host->mouse_x = mx;
    host->mouse_y = my;
}

void
RS_CS2_SetEventDragTarget(
    struct RS_CS2Host* host,
    struct UITree const* tree,
    int target_id)
{
    assert(host);
    assert(tree);
    host->event_drag_target_id = target_id;
    host->event_drag_target_child_index = -1;
    if( target_id >= 0 )
    {
        int32_t tidx = UITree_FindByComponentId(tree, target_id);
        if( tidx >= 0 && UITree_CompDynamic(tree, tidx) )
        {
            int32_t const parent = UITree_CompParent(tree, tidx);
            host->event_drag_target_child_index = UITree_CompDynamicChildIndex(tree, tidx);
            /* A runtime child has no independent gamepack component address:
             * event_drop is its owner's packed component id and
             * event_dropsubid is the dynamic index, exactly like event_com /
             * event_comsubid in Task_CS2Run.  The C-only allocated node id must
             * never leak into CS2 or same-container reorder hooks return early. */
            if( parent >= 0 && (uint32_t)parent < tree->component_count )
                host->event_drag_target_id = UITree_CompComponentId(tree, parent);
        }
    }
}

/*
 * THE ONE WAY A CLIENT SCRIPT IS POSTED: at the tail of the main queue
 * (TaskRunner_Post), behind every packet and script posted before it, and the
 * frame owes a script settle until it and its follow-ups have run
 * (frame_settle_pending, cleared by app_settle_cs2_frame). Only the main
 * queue's head runs, so scripts run one at a time, to their end, in the order
 * they were raised, across every read one of them stops for.
 */
static void
rs_cs2_post(
    struct RS_CS2Host* host,
    struct ToriRS_Task* task)
{
    assert(host);
    assert(host->main_queue);
    assert(task);
    TaskRunner_Post(host->main_queue, task);
    host->main_queue->frame_settle_pending = 1;
}

void
RS_CS2_DispatchNodeHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITree const* tree,
    int32_t node,
    enum UITreeHookKind kind)
{
    struct UITreeRuntimeScriptHook hook;

    assert(host);
    assert(tree);
    hook = UITree_Hook(tree, node, kind);
    RS_CS2_DispatchHook(host, component_id, &hook);
}

int
RS_CS2_HookIsSet(
    int component_id,
    struct UITreeRuntimeScriptHook const* hook)
{
    return hook && hook->script_id > 0 && component_id >= 0;
}

/* The task RS_CS2_DispatchHook posts. Built only to be posted: a hook never
 * runs on a queue of its own. The task copies the arguments, so a view into
 * the tree's run arena is enough here. */
static struct ToriRS_Task*
rs_cs2_hook_task(
    struct RS_CS2Host* host,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook)
{
    char const* strp[UITREE_HOOK_STR_ARG_MAX];
    int argv[UITREE_HOOK_ARG_MAX];
    int argc;

    assert(host);
    /* Whether there is a hook to run is the caller's test (RS_CS2_HookIsSet). */
    assert(hook);
    assert(hook->script_id > 0);
    assert(component_id >= 0);
    UITree_HookStrArgv(hook, strp, (int)(sizeof(strp) / sizeof(strp[0])));
    argc = UITree_HookArgsCopy(hook, argv, UITREE_HOOK_ARG_MAX);
    return CreateTask_CS2RunMixed(
        host,
        hook->script_id,
        component_id,
        component_id,
        argc > 0 ? argv : NULL,
        argc,
        hook->str_mask,
        strp,
        hook->str_argc);
}

void
RS_CS2_DispatchHook(
    struct RS_CS2Host* host,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook)
{
    struct ToriRS_Task* task;

    assert(host);
    /* An unset hook (NULL, or no script) is the dozens of dispatch sites'
     * common case: tested once here, never in rs_cs2_hook_task. */
    if( !RS_CS2_HookIsSet(component_id, hook) )
        return;
    task = rs_cs2_hook_task(host, component_id, hook);
    /* Posted only -- a drain of the main queue runs it, in the order it was
     * raised, across every IO yield. */
    rs_cs2_post(host, task);
}

/*
 * One onTimer fire, bound to the hook the component holds when the fire RUNS
 * rather than when the timer pass queued it.
 *
 * The reference handles the tick's packets inline -- a RUNCLIENTSCRIPT has
 * finished before processWidgetTimers reads `onTimer` -- so a script that
 * replaces a timer hook is always seen by the very next timer pass. This client
 * holds RUNCLIENTSCRIPT to the server's tick fence and the fence only ENQUEUES
 * it on the main queue; the timer pass of the same logic tick then read the old
 * hook and queued it behind the script. The stale fire ran second and, being a
 * timer chain, re-armed itself over the hook the script had just installed.
 *
 * Seen as the collection log's second popup never opening: interface 660's
 * closing chain (`notification_end`, phase 5) re-arms forever, clientscript 3343
 * replaces it with `notification_start`, and the queued phase-5 fire put the old
 * chain straight back -- a box shrinking to nothing, every cycle.
 *
 * Resolved through a node ref, not an index: the group may be reclaimed while
 * this waits in the queue, and a recycled slot must not fire somebody else's
 * timer.
 */
struct Task_CS2TimerFire
{
    struct ToriRS_Task task;
    struct pt pt;
    struct RS_CS2Host* host;
    struct UITreeNodeRef ref;
    /* On RS_CS2Host::timer_fires_pending from its post until it starts to
     * run (or is freed unrun): the fire a later timer pass finds and does not
     * post a second of. */
    struct Task_CS2TimerFire* pending_next;
    int pending;
};

/*
 * ONE PENDING FIRE PER COMPONENT.
 *
 * The logic ticks do not pause for a parked main-queue head. A timer pass
 * that ran under one would post behind it, every cycle, a fire for every
 * timer component. The reference queues a component's onTimer once a cycle
 * and runs the queue inside the same cycle, so it never holds two; and a
 * fire binds to the hook the component holds when it RUNS, so a second fire
 * queued behind the first would only run the same hook again, once per cycle
 * the head was parked -- the flood this rule stops. A fire that has STARTED is
 * no longer pending: the next pass posts a new one, as the reference's next
 * cycle would.
 *
 * Today the tick holds its hooks, the timer pass included, while the main
 * queue has work (app_logic_tick), so a pass never finds one of its own fires
 * still pending (0 in every deferred-read run, logs/taskq/never_pause). The
 * rule is what keeps that so if the hold is ever narrowed.
 *
 * RS_CS2_TIMER_ONE_PENDING=0 (a compile-time -D) posts every fire, for
 * measuring the rule against the flood it stops.
 */
#ifndef RS_CS2_TIMER_ONE_PENDING
#define RS_CS2_TIMER_ONE_PENDING 1
#endif

static uint64_t s_timer_fires_posted;
static uint64_t s_timer_fires_coalesced;

#if RS_CS2_TIMER_ONE_PENDING
static int
cs2_timer_ref_same(
    struct UITreeNodeRef const* a,
    struct UITreeNodeRef const* b)
{
    return a->tree_instance == b->tree_instance && a->incarnation == b->incarnation && a->index == b->index;
}
#endif

/* Off the pending list: the fire started, or is freed without running. */
static void
cs2_timer_fire_unpend(struct Task_CS2TimerFire* self)
{
    struct Task_CS2TimerFire** link;

    if( !self->pending )
        return;
    for( link = &self->host->timer_fires_pending; *link != self; link = &(*link)->pending_next )
        assert(*link);
    *link = self->pending_next;
    self->pending_next = NULL;
    self->pending = 0;
}

static struct ToriRS_Task*
cs2_timer_fire_task(struct Task_CS2TimerFire* self)
{
    struct UITree* tree = self->host->tree;
    struct UITreeRuntimeScriptHook hook;
    char const* strp[UITREE_HOOK_STR_ARG_MAX];
    int argv[UITREE_HOOK_ARG_MAX];
    int argc;
    int32_t idx;
    int component_id;

    assert(tree);
    idx = UITree_ResolveRef(tree, self->ref);
    if( idx < 0 )
        return NULL;
    component_id = UITree_CompComponentId(tree, idx);
    hook = UITree_Hook(tree, idx, UITREE_HOOK_ON_TIMER);
    /* Cleared since the pass (`if_setontimer(null)`): the reference would not
     * have fired it either. */
    if( component_id < 0 || hook.script_id <= 0 )
        return NULL;
    UITree_HookStrArgv(&hook, strp, (int)(sizeof(strp) / sizeof(strp[0])));
    argc = UITree_HookArgsCopy(&hook, argv, UITREE_HOOK_ARG_MAX);
    return CreateTask_CS2RunMixed(
        self->host,
        hook.script_id,
        component_id,
        component_id,
        argc > 0 ? argv : NULL,
        argc,
        hook.str_mask,
        strp,
        hook.str_argc);
}

static int
Task_CS2TimerFire_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_CS2TimerFire* self = (struct Task_CS2TimerFire*)base;

    PT_BEGIN(&self->pt);
    /* Running: the next timer pass may post this component's next fire. */
    cs2_timer_fire_unpend(self);
    PT_TASK_AWAITSELF_IF(cs2_timer_fire_task(self));
    PT_END(&self->pt);
}

static void
Task_CS2TimerFire_Free(struct ToriRS_Task* base)
{
    struct Task_CS2TimerFire* self = (struct Task_CS2TimerFire*)base;
    cs2_timer_fire_unpend(self);
    RS_CS2TaskPool_Release(&self->host->timer_task_pool, self);
}

static struct ToriRS_TaskVTable Task_CS2TimerFire_VTable = {
    .run = Task_CS2TimerFire_Run,
    .free = Task_CS2TimerFire_Free,
};

void
RS_CS2_DispatchTimer(
    struct RS_CS2Host* host,
    int32_t node_index)
{
    struct Task_CS2TimerFire* task;
    struct UITreeNodeRef ref;

    assert(host);
    assert(host->tree);
    ref = UITree_RefAt(host->tree, node_index);
#if RS_CS2_TIMER_ONE_PENDING
    for( struct Task_CS2TimerFire const* p = host->timer_fires_pending; p; p = p->pending_next )
    {
        if( cs2_timer_ref_same(&p->ref, &ref) )
        {
            s_timer_fires_coalesced++;
            return;
        }
    }
#endif
    task = RS_CS2TaskPool_New(&host->timer_task_pool, sizeof(*task));
    task->task.vtable = &Task_CS2TimerFire_VTable;
    strncpy(task->task.name, "CS2TimerFire", sizeof(task->task.name) - 1);
    task->host = host;
    task->ref = ref;
    task->pending_next = host->timer_fires_pending;
    task->pending = 1;
    host->timer_fires_pending = task;
    PT_INIT(&task->pt);
    s_timer_fires_posted++;
    rs_cs2_post(host, &task->task);
}

void
RS_CS2_TimerFireCounts(
    uint64_t* posted,
    uint64_t* coalesced)
{
    assert(posted);
    assert(coalesced);
    *posted = s_timer_fires_posted;
    *coalesced = s_timer_fires_coalesced;
}

static void
rs_cs2_run_script(
    struct RS_CS2Host* host,
    int* join,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count,
    uint64_t long_mask,
    int64_t const* long_args,
    struct RS_ClientOpContext const* subject)
{
    struct ToriRS_Task* task;

    assert(host);
    if( script_id <= 0 )
        return;

    task = CreateTask_CS2RunMixed(
        host,
        script_id,
        -1,
        -1,
        arg_count > 0 ? int_args : NULL,
        arg_count,
        str_mask,
        str_args,
        str_arg_count);
    if( !task )
        return;
    if( long_mask )
        Task_CS2Run_SetLongArgs(task, long_mask, long_args);
    if( subject )
        Task_CS2Run_SetSubject(task, subject);
    if( join )
    {
        /* Counted before it is queued: the queue decrements on removal
         * (ToriRS_TaskQueue_Remove), and the task cannot end before that. */
        task->join = join;
        (*join)++;
    }
    rs_cs2_post(host, task);
}

void
RS_CS2_RunScript(
    struct RS_CS2Host* host,
    int script_id,
    int const* int_args,
    int arg_count,
    uint64_t str_mask,
    char const* const* str_args,
    int str_arg_count)
{
    rs_cs2_run_script(
        host, NULL, script_id, int_args, arg_count, str_mask, str_args, str_arg_count, 0, NULL, NULL);
}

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
    int64_t const* long_args)
{
    rs_cs2_run_script(
        host, NULL, script_id, int_args, arg_count, str_mask, str_args, str_arg_count, long_mask, long_args,
        NULL);
}

void
RS_CS2_RunScriptAsSubject(
    struct RS_CS2Host* host,
    int script_id,
    struct RS_ClientOpContext const* subject)
{
    assert(subject);
    rs_cs2_run_script(host, NULL, script_id, NULL, 0, 0, NULL, 0, 0, NULL, subject);
}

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
    int64_t const* long_args)
{
    assert(join);
    rs_cs2_run_script(
        host,
        join,
        script_id,
        int_args,
        arg_count,
        str_mask,
        str_args,
        str_arg_count,
        long_mask,
        long_args,
        NULL);
}

/*
 * Every dirty flag RS_CS2_PumpTransmits consumes, in ONE place.
 *
 * There used to be two enumerations of these — the early-return guard at the
 * top of the pump, and the clear-down at the bottom — and they drifted. The
 * clear-down listed `stat_transmit_dirty`; the guard did not. Its branch landed
 * after the guard was written, and the two flags added later (misc, friend)
 * were each appended to the guard while stat stayed missing.
 *
 * What that cost: a stat-only tick — UPDATE_STAT with no varp, no container and
 * no run-energy change, which is exactly what an xp gain is — took the early
 * return. The dispatch never ran AND the flag was never cleared (the clear-down
 * is past the return), so it sat set until some unrelated change happened to
 * open the guard, and then fired once for everything piled up behind it.
 * Measured before the fix: 447 consecutive ticks held on one `::setlevel`, and
 * two stat changes delivered as a single dispatch. For the XP-drop panel that
 * is not a late drop, it is a merged one, and interface 122 drew nothing at all
 * — which read for a long time as a CS2 VM bug in script 1004 rather than as
 * four missing characters here.
 *
 * So the guard is no longer a hand-written condition list. It is this table,
 * and a flag added here is a guard key automatically. The pump also asserts the
 * table is empty on the way out, which catches the dual defect: a flag that
 * gains a guard key but not a clear-down re-dispatches on every tick forever.
 */
#define RS_CS2_DIRTY_FLAG_CAP 16

static size_t
rs_cs2_dirty_flags(
    struct RS_CS2Host* host,
    int** out)
{
    size_t n = 0;

    out[n++] = &host->widgets_loaded_dirty;
    out[n++] = &host->var_transmit_dirty;
    out[n++] = &host->inv_transmit_dirty;
    out[n++] = &host->stat_transmit_dirty;
    out[n++] = &host->misc_transmit_dirty;
    out[n++] = &host->friend_transmit_dirty;
    out[n++] = &host->chat_transmit_dirty;
    out[n++] = &host->clan_transmit_dirty;
    out[n++] = &host->stock_transmit_dirty;
    out[n++] = &host->active_offers_transmit_dirty;
    out[n++] = &host->clan_settings_transmit_dirty;
    out[n++] = &host->clan_channel_transmit_dirty;
    assert(n <= RS_CS2_DIRTY_FLAG_CAP);
    return n;
}

size_t
RS_CS2_TransmitDirtyFlagCount(void)
{
    int* flags[RS_CS2_DIRTY_FLAG_CAP];
    struct RS_CS2Host probe;

    /* Only the count is wanted, and rs_cs2_dirty_flags takes addresses rather
     * than dereferencing, so nothing here is read. A real (zeroed) host rather
     * than a NULL one because member offsets off NULL are UB by the letter. */
    memset(&probe, 0, sizeof(probe));
    return rs_cs2_dirty_flags(&probe, flags);
}

int
RS_CS2_TransmitsPending(struct RS_CS2Host* host)
{
    int* flags[RS_CS2_DIRTY_FLAG_CAP];
    size_t count;
    size_t i;

    assert(host);
    count = rs_cs2_dirty_flags(host, flags);
    for( i = 0; i < count; i++ )
    {
        if( *flags[i] )
            return 1;
    }
    return 0;
}

void
RS_CS2_PumpTransmits(struct RS_CS2Host* host)
{
    struct ToriRS_Task* task;

    assert(host);
    assert(host->main_queue);

    /* Once per logic tick (TS processWidgetTransmits parity): re-dispatch the
     * transmit hooks when a widget was unhidden (widgets_loaded_dirty), a
     * varp/varc value changed (var_transmit_dirty), or a container changed
     * (inv_transmit_dirty). The per-hook last_seen_serial gate inside the
     * dispatch tasks keeps up-to-date hooks from re-firing, so a quiet tick
     * runs zero scripts.
     *
     * The guard is the dirty-flag table above, not a hand-written list of
     * conditions. See that comment for what the hand-written list cost. */
    if( !RS_CS2_TransmitsPending(host) )
        return;

    /* A script settle is owed from here, as it always was once the guard
     * opened: the handlers posted below run in it, and so do their own
     * follow-ups. */
    host->main_queue->frame_settle_pending = 1;

    /* Inv hooks re-run on a container change. If a matching change reached a
     * hidden hook, the hook records that fact and the unhide pass below resumes
     * precisely that deferred work. The container filter
     * mirrors the var one: a plain UPDATE_INV only re-runs the hooks that list
     * that container as a trigger. Dispatching only on unhide was the
     * bug that left a server-driven inventory permanently blank — the paint
     * script ran once at build time against an empty container and nothing
     * ever asked it to run again. */
    if( host->inv_transmit_dirty )
    {
        int container = -1;
        if( !host->inv_changed_all && host->inv_changed_count == 1 )
            container = host->inv_changed_ids[0];
        task = CreateTask_CS2InvTransmitDispatch(host, container);
        assert(task);
        rs_cs2_post(host, task);
    }
    if( host->widgets_loaded_dirty )
    {
        task = CreateTask_CS2InvTransmitUnhideDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    /* An unhide resumes hooks that recorded a relevant update while hidden. A
     * plain value change only re-runs the hooks that listed one of the changed
     * vars as a trigger — otherwise
     * rev230's per-tick clock varc drags every hook's script along with it.
     *
     * The value-change branch must also be gated on its actual cause. The dispatch
     * used to be unconditional once *any* dirty flag opened the pump. On a
     * stat-only update, var_changed_count is zero, and zero deliberately means
     * "all hooks" for an unhide. Consequently a stat-only XP update could run
     * every visible var-transmit listener despite changing no var at all. */
    if( host->var_transmit_dirty )
    {
        int const* ids = host->var_changed_ids;
        int count = host->var_changed_count;
        if( host->var_changed_all )
        {
            ids = NULL;
            count = 0;
        }
        task = CreateTask_CS2VarTransmitDispatchSet(host, ids, count);
        assert(task);
        rs_cs2_post(host, task);
    }
    if( host->widgets_loaded_dirty )
    {
        task = CreateTask_CS2VarTransmitUnhideDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    /*
     * Stat transmits. Filtered by the changed skills the same way the var
     * dispatch filters on changed varps.
     *
     * The XP-drop hook does NOT list the skills as triggers — an earlier version
     * of this comment said it did. Decompiled, `script1003`'s
     * `if_setonstattransmit` carries no `{...}` trigger list at all, so
     * `trigger_count == 0` and it matches any stat change; the twenty-four
     * `stat_xp(stat_N)` terms in the hook string are ARGUMENTS, the xp baselines
     * captured at arm time. `script1004` diffs against those and re-arms itself,
     * which is why a *delayed* dispatch does not lose a drop — it merges it into
     * the next one, at the wrong moment and at the summed value. See
     * torirs_server_player_systems.md §5.4.
     *
     * `TORIRS_STAT_DEBUG=1` prints each hook this fires, which is how the
     * XP-drop panel's listener was confirmed to be reached at all.
     */
    if( host->stat_transmit_dirty )
    {
        int const* ids = host->stat_changed_ids;
        int count = host->stat_changed_count;

        if( host->stat_changed_all )
        {
            ids = NULL;
            count = 0;
        }
        task = CreateTask_CS2StatTransmitDispatchSet(host, ids, count);
        assert(task);
        rs_cs2_post(host, task);
    }
    if( host->widgets_loaded_dirty )
    {
        task = CreateTask_CS2StatTransmitUnhideDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    /* Misc transmits (run energy, run weight). No trigger set to filter on —
     * the hooks carry none — so this re-runs every registered misc hook, which
     * is why it is gated on a real value change rather than on the unhide flag
     * as well. There are only a couple of these hooks in the gameframe. */
    if( host->misc_transmit_dirty )
    {
        task = CreateTask_CS2MiscTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    /* Friend transmits (the friends and ignore side panels). Like misc there is
     * no trigger set — IF_SETONFRIENDTRANSMIT registers none — so every hook
     * re-runs, and like misc it is gated on a real change rather than on the
     * unhide flag: the hooks it fires cc_deleteall and rebuild a whole list.
     * Without this branch the panels paint once at mount, against whatever the
     * store held at that instant, and never again. */
    if( host->friend_transmit_dirty )
    {
        task = CreateTask_CS2FriendTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    /* Chat transmits (the chatbox scrollback). No trigger set either, and no
     * server repaint behind it: a message goes in the client's own store and
     * this dispatch is what tells the cache's chatbox scripts to redraw from
     * it. Gated on a real message rather than on the unhide flag because the
     * hook rebuilds every visible line. */
    if( host->chat_transmit_dirty )
    {
        task = CreateTask_CS2ChatTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    /* The server-driven transmits with no trigger list: the friends chat, the
     * offer slots, the trading post, the clan settings and the clan channel.
     * Each re-runs every hook registered for it. */
    if( host->clan_transmit_dirty )
    {
        task = CreateTask_CS2ClanTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    if( host->stock_transmit_dirty )
    {
        task = CreateTask_CS2StockTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    if( host->active_offers_transmit_dirty )
    {
        task = CreateTask_CS2ActiveOffersTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    if( host->clan_settings_transmit_dirty )
    {
        task = CreateTask_CS2ClanSettingsTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    if( host->clan_channel_transmit_dirty )
    {
        task = CreateTask_CS2ClanChannelTransmitDispatch(host);
        assert(task);
        rs_cs2_post(host, task);
    }

    host->widgets_loaded_dirty = 0;
    host->var_transmit_dirty = 0;
    host->var_changed_count = 0;
    host->var_changed_all = 0;
    host->inv_transmit_dirty = 0;
    host->inv_changed_count = 0;
    host->inv_changed_all = 0;
    host->stat_transmit_dirty = 0;
    host->stat_changed_count = 0;
    host->stat_changed_all = 0;
    host->misc_transmit_dirty = 0;
    host->friend_transmit_dirty = 0;
    host->chat_transmit_dirty = 0;
    host->clan_transmit_dirty = 0;
    host->stock_transmit_dirty = 0;
    host->active_offers_transmit_dirty = 0;
    host->clan_settings_transmit_dirty = 0;
    host->clan_channel_transmit_dirty = 0;

    /* The clear-down has to cover the whole table. A flag that is a guard key
     * but is not cleared here re-opens the guard on the very next tick and
     * re-dispatches forever — the dual of the bug the table was introduced for,
     * and the reason both ends now read from the same list. */
    assert(!RS_CS2_TransmitsPending(host));
}
