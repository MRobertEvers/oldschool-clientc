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
     * `f->pressed_filled_obj` is the same statement for a press and its release in
     * ONE frame -- a finger's tap. The machine has not ticked yet when this
     * runs (app_inv_drag_tick is later in this function), so its own field is
     * still -1 and the intent survived. It then ran the cell's on_op with op
     * index 1, which on an inventory slot is the SHIFT-CLICK handler, and that
     * drops: a tap on a rune platebody sent the wear, was refused by the
     * server, and dropped the platebody in the same tick. */
    if( app->inv_drag.component_id >= 0 || f->pressed_filled_obj )
    {
        int kept = 0;
        for( int i = 0; i < f->out.intent_count; i++ )
        {
            struct UIIntent const* intent = &f->out.intents[i];
            if( intent->is_click )
                continue;
            f->out.intents[kept++] = f->out.intents[i];
        }
        f->out.intent_count = kept;
    }

    /* InteractFrame collected these against one tree snapshot, but menu/default
     * actions above may already have run CS2 and hidden or deleted a later
     * target.  Compact before touching any retained hook pointer. */
    {
        int kept = 0;
        for( int i = 0; i < f->out.intent_count; i++ )
        {
            if( !app_intent_targets_live(app, &f->out.intents[i]) )
                continue;
            f->out.intents[kept++] = f->out.intents[i];
        }
        f->out.intent_count = kept;
    }

    /* Snapshot hooks by value before dispatching anything: intent->hook points
     * into tree->components[], and an earlier intent's script can CC_CREATE
     * (realloc) or CC_DELETEALL (reclaim/reuse the slot), dangling the pointer. */
    {
        struct UITreeRuntimeScriptHook hook_copies[UI_INTENT_MAX];
        /* Drag hooks must not sit behind a yielding head on the main FIFO —
         * drag_visual updates the thumb middle every frame while on_drag (caps +
         * if_setscrollpos) would starve. Side-queue + drain matches the
         * reference's synchronous ScriptEvent invoke during drag: the hook's
         * task is built (RS_CS2_HookTask) and run here to its end, never
         * posted on the main queue. */
        struct ToriRS_TaskQueue* drag_queue = NULL;
        struct TaskRunner drag_runner;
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
            int const drag = intent->has_drag_target;
            /* An earlier intent in this same batch can hide/delete this one.
             * Re-resolve at the last possible point before dispatch. */
            if( !app_intent_targets_live(app, intent) )
                continue;
            /* Set the op index explicitly per intent rather than relying on the
             * host default, so one intent's op cannot leak into the next.
             * Unset (0) means the primary left-click op, which is what every
             * mouse-driven dispatch reports; op-key matches carry their own. */
            RS_CS2_SetEventOp(&app->host, intent->op_index > 0 ? intent->op_index : 1, 0);
            if( intent->has_event_mouse )
                RS_CS2_SetEventMouse(&app->host, intent->event_mouse_x, intent->event_mouse_y);
            if( intent->has_drag_target )
            {
                RS_CS2_SetEventDragTarget(&app->host, app->tree, intent->drag_target_id);
                if( !drag_queue )
                {
                    drag_queue = ToriRS_TaskQueue_New();
                    /* Every other field zero, as the two other drag runners'
                     * designated initializers make them: left as the stack
                     * had it, the telemetry's row count walked the row
                     * table off the top of the main thread's stack in the
                     * first drain (SIGBUS in TaskRunner_Step's strcmp,
                     * conformance ui.drag on the jigsaw, 2026-11-22). */
                    drag_runner = (struct TaskRunner){
                        .queue = drag_queue,
                        .io = app->frame_runner.io,
                        .px = app->frame_runner.px,
                    };
                }
            }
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
            if( drag )
            {
                struct UITreeRuntimeScriptHook const* drag_hook = intent->hook ? &hook_copies[i] : NULL;
                if( RS_CS2_HookIsSet(intent->component_id, drag_hook) )
                    ToriRS_TaskQueue_Add(
                        drag_queue, RS_CS2_HookTask(&app->host, intent->component_id, drag_hook));
            }
            else
                RS_CS2_DispatchHook(&app->host, intent->component_id, intent->hook ? &hook_copies[i] : NULL);
            f->ran_cs2 = 1;
        }

        if( drag_queue )
        {
            TaskRunner_Drain(&drag_runner);
            ToriRS_TaskQueue_Free(drag_queue);
        }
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
