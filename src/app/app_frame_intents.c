/*
 * The frame's intent dispatch (app_run_once_body, app/app_frame.c): the hooks
 * the interact walk collected, run against the tree the clicks left.
 *
 * One translation unit of the App layer; see app/app_frame_phases.h.
 */

#include "app/app_internal.h"
#include "app/app_frame_phases.h"

#include <stdio.h>
#include <stdlib.h>

/*
 * Drag hooks must not sit behind a yielding head on the main FIFO --
 * drag_visual updates the thumb middle every frame while on_drag (caps +
 * if_setscrollpos) would starve. Side-queue + drain matches the reference's
 * synchronous ScriptEvent invoke during drag: the hook's task is built
 * (RS_CS2_HookTask) and run here to its end, never posted on the main queue.
 */
struct AppDragQueue
{
    struct ToriRS_TaskQueue* queue;
    struct TaskRunner runner;
};

/* Open the side queue, once: a second open is a no-op. */
static void
app_drag_queue_open(
    struct App* app,
    struct AppDragQueue* dq)
{
    assert(app);
    assert(dq);
    if( dq->queue )
        return;
    dq->queue = ToriRS_TaskQueue_New();
    /* A drag hook's awaited work runs where a main-queue script's does. */
    ToriRS_TaskQueue_SetChildren(dq->queue, app->frame_runner.queue);
    /* Every other field zero, as the designated initializer makes them: left
     * as the stack had it, the telemetry's row count walked the row table off
     * the top of the main thread's stack in the first drain (SIGBUS in
     * TaskRunner_Step's strcmp, conformance ui.drag on the jigsaw,
     * 2026-11-22). */
    dq->runner = (struct TaskRunner){
        .queue = dq->queue,
        .io = app->frame_runner.io,
        .px = app->frame_runner.px,
    };
}

/* Queue the component's hook, when it has one, on the open side queue. */
static void
app_drag_queue_add(
    struct App* app,
    struct AppDragQueue* dq,
    int component_id,
    struct UITreeRuntimeScriptHook const* hook)
{
    assert(app);
    assert(dq);
    assert(dq->queue);
    if( RS_CS2_HookIsSet(component_id, hook) )
        ToriRS_TaskQueue_Add(dq->queue, RS_CS2_HookTask(&app->host, component_id, hook));
}

/* Run what the side queue holds to its end and free it, if it was opened. */
static void
app_drag_queue_close(struct AppDragQueue* dq)
{
    assert(dq);
    if( !dq->queue )
        return;
    TaskRunner_Drain(&dq->runner);
    ToriRS_TaskQueue_Free(dq->queue);
    dq->queue = NULL;
}

/*
 * The event context a hook reads, set explicitly per intent rather than left
 * to the host default, so one intent's op cannot leak into the next. Unset (0)
 * means the primary left-click op, which is what every mouse-driven dispatch
 * reports; op-key matches carry their own.
 */
static void
app_intent_set_event(
    struct App* app,
    struct UIIntent const* intent)
{
    assert(app);
    assert(intent);
    RS_CS2_SetEventOp(&app->host, intent->op_index > 0 ? intent->op_index : 1, 0);
    if( intent->has_event_mouse )
        RS_CS2_SetEventMouse(&app->host, intent->event_mouse_x, intent->event_mouse_y);
    if( intent->has_drag_target )
        RS_CS2_SetEventDragTarget(&app->host, app->tree, intent->drag_target_id);
}

/* Compact `out`'s intents to the ones `keep` answers 1 for, in order. */
void
app_frame_intents_keep(
    struct App* app,
    struct UIInteractOut* out,
    AppIntentKeep keep)
{
    int kept = 0;

    assert(app);
    assert(out);
    assert(keep);
    for( int i = 0; i < out->intent_count; i++ )
    {
        if( !keep(app, out, &out->intents[i]) )
            continue;
        out->intents[kept++] = out->intents[i];
    }
    out->intent_count = kept;
}

static int
app_intent_keep_not_click(
    struct App* app,
    struct UIInteractOut const* out,
    struct UIIntent const* intent)
{
    (void)app;
    (void)out;
    return !intent->is_click;
}

static int
app_intent_keep_live(
    struct App* app,
    struct UIInteractOut const* out,
    struct UIIntent const* intent)
{
    (void)out;
    return app_intent_targets_live(app, intent);
}

/*
 * Dispatch the interact walk's intents: drop the clicks another owner took
 * and the targets a script already removed, run the drag hooks to their end
 * on a side queue, and report widget drops to the server.
 */
void
app_frame_dispatch_intents(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);

    /* Inventory slot machine owns the press (reference freezes mouseLoop while
     * objDragArea != 0). InteractFrame still emits a deferred-click on_op
     * intent for IF3 cells that carry cc_setonop(cc_settrans_temporarily) —
     * which would dim the icon even when the short-click default is "Use"
     * (OPHELDT_START). Client-TS never sets selectedArea for Use. Drop those
     * click intents here; the machine runs the default row itself, and
     * OPHELD1-5 / INV_BUTTON / IF_BUTTON re-fire on_op from inv_action with the
     * op the action actually chose.
     *
     * `pressed_filled_obj` is the same statement for a press and its release in
     * ONE frame -- a finger's tap. The machine has not ticked yet when this
     * runs (app_inv_drag_tick is later in the frame), so its own field is
     * still -1 and the intent survived. It then ran the cell's on_op with op
     * index 1, which on an inventory slot is the SHIFT-CLICK handler, and that
     * drops: a tap on a rune platebody sent the wear, was refused by the
     * server, and dropped the platebody in the same tick. */
    if( app->inv_drag.component_id >= 0 || f->pressed_filled_obj )
        app_frame_intents_keep(app, &f->out, app_intent_keep_not_click);

    /* InteractFrame collected these against one tree snapshot, but menu/default
     * actions above may already have run CS2 and hidden or deleted a later
     * target.  Compact before touching any retained hook pointer. */
    app_frame_intents_keep(app, &f->out, app_intent_keep_live);

    /* Snapshot hooks by value before dispatching anything: intent->hook points
     * into tree->components[], and an earlier intent's script can CC_CREATE
     * (realloc) or CC_DELETEALL (reclaim/reuse the slot), dangling the pointer. */
    {
        struct UITreeRuntimeScriptHook hook_copies[UI_INTENT_MAX];
        struct AppDragQueue drag = { 0 };
        /* A widget dropped on a component the server armed as a drag target
         * (IF_SETEVENTS bit 20) is reported with the dual-endpoint packet,
         * after the source's onDragComplete has run -- the same order the
         * inventory drag keeps (app_minimenu.c, rev-230 "onDragComplete
         * first"). Collected here, sent once the side queue has drained. */
        /* Resolved before the hook runs: onDragComplete commonly redraws the
         * list it was dragged from (the Portal Nexus rows), freeing the
         * dragged child, so its (component, row) must be read first. */
        struct
        {
            int src_com, src_sub, src_obj, dst_com, dst_sub, dst_obj;
        } drops[UI_INTENT_MAX];
        int drop_count = 0;

        for( int i = 0; i < f->out.intent_count; i++ )
            if( f->out.intents[i].hook )
                hook_copies[i] = *f->out.intents[i].hook;

        for( int i = 0; i < f->out.intent_count; i++ )
        {
            struct UIIntent const* intent = &f->out.intents[i];
            struct UITreeRuntimeScriptHook const* hook = intent->hook ? &hook_copies[i] : NULL;
            /* An earlier intent in this same batch can hide/delete this one.
             * Re-resolve at the last possible point before dispatch. */
            if( !app_intent_targets_live(app, intent) )
                continue;
            app_intent_set_event(app, intent);
            if( intent->has_drag_target )
                app_drag_queue_open(app, &drag);
            if( intent->is_drag_complete && intent->drag_target_id >= 0 &&
                intent->drag_target_id != intent->component_id &&
                (App_IfEventsGetEffective(app, intent->drag_target_id) & UITREE_FLAG_DRAG_ON) != 0 )
            {
                int32_t src_idx = UITree_FindByComponentId(app->tree, intent->component_id);
                int32_t dst_idx = UITree_FindByComponentId(app->tree, intent->drag_target_id);

                drops[drop_count].src_obj =
                    src_idx >= 0 ? app->tree->components[src_idx].item_id : UITREE_NO_OBJ;
                drops[drop_count].dst_obj =
                    dst_idx >= 0 ? app->tree->components[dst_idx].item_id : UITREE_NO_OBJ;
                UIIfEventTable_ButtonTarget(app->tree, intent->component_id,
                    &drops[drop_count].src_com, &drops[drop_count].src_sub);
                UIIfEventTable_ButtonTarget(app->tree, intent->drag_target_id,
                    &drops[drop_count].dst_com, &drops[drop_count].dst_sub);
                drop_count++;
            }
            if( intent->has_drag_target )
                app_drag_queue_add(app, &drag, intent->component_id, hook);
            else
                RS_CS2_DispatchHook(&app->host, intent->component_id, hook);
            f->ran_cs2 = 1;
        }

        app_drag_queue_close(&drag);
        for( int i = 0; i < drop_count && app->net; i++ )
        {
            APP_NET_SEND(
                app,
                net_out_inv_buttond(
                    app->net->rev,
                    app->net->random_out,
                    _nsbuf,
                    sizeof(_nsbuf),
                    drops[i].src_com,
                    drops[i].src_obj,
                    drops[i].src_sub,
                    drops[i].dst_com,
                    drops[i].dst_obj,
                    drops[i].dst_sub,
                    0));
        }
    }
}

/*
 * Press-time track onclick -> cc_dragpickup stages a pending pickup during the
 * settle that ran it. Consume it in the same frame, so the thumb jumps under
 * the cursor now and keeps following it while held: its hooks run to their
 * end on a side queue, like the main intent loop's drags.
 */
void
app_frame_drag_pickup(
    struct App* app,
    struct LibToriRS_Input* input)
{
    assert(app);
    assert(input);

    if( app->tree && app->tree->pending_drag_pickup )
    {
        int32_t node = UITree_ResolveRef(app->tree, app->tree->pending_drag_pickup_ref);
        if( node < 0 || app_displayable_component_node(
                            app, app->tree->components[node].component_id) < 0 )
            app->tree->pending_drag_pickup = 0;
    }
    if( app->tree && app->tree->pending_drag_pickup )
    {
        struct UIInteractOut pickup_out;
        int n = UITree_InteractConsumePendingDragPickup(
            &app->interact, app->tree, &app->ui_host, input, &pickup_out);
        if( n > 0 )
        {
            struct UITreeRuntimeScriptHook hook_copies[UI_INTENT_MAX];
            struct AppDragQueue drag = { 0 };

            app_drag_queue_open(app, &drag);
            for( int i = 0; i < pickup_out.intent_count; i++ )
                if( pickup_out.intents[i].hook &&
                    app_intent_targets_live(app, &pickup_out.intents[i]) )
                    hook_copies[i] = *pickup_out.intents[i].hook;
            for( int i = 0; i < pickup_out.intent_count; i++ )
            {
                struct UIIntent const* intent = &pickup_out.intents[i];
                if( !app_intent_targets_live(app, intent) )
                    continue;
                app_intent_set_event(app, intent);
                app_drag_queue_add(app, &drag, intent->component_id, intent->hook ? &hook_copies[i] : NULL);
            }
            app_drag_queue_close(&drag);
            if( pickup_out.need_redraw )
                RedrawRequest_Raise(&app->redraw_request);
        }
    }
}
