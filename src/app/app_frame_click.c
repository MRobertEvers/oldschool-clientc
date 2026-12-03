/*
 * The frame's pointer phases (app_run_once_body, app/app_frame.c): the interact
 * walk and the routing of the clicks it found -- menus, the minimap, text
 * fields, a component's default row, and the world.
 *
 * One translation unit of the App layer; see app/app_frame_phases.h.
 */

#include "telemetry/telemetry.h"
#include "app/app_internal.h"
#include "app/app_frame_phases.h"
#include "platform/platform_web_telemetry.h"
#include "perf/frame_stats.h"

#include <stdio.h>
#include <stdlib.h>

/*
 * The web black box's `world_click`: what a left click on the world had to
 * work with. Its menu is built from the pickset the LAST rendered frame
 * hittested (app_world_pick_finish), so a click whose set is empty, or was
 * stamped at another pixel, runs "Walk here" with nowhere to walk and sends
 * nothing. On the iPad (2026-11-16) the first tap after every relogin did that
 * while the swapped-in world was still unbaked; this says which it was.
 *
 *   picks/terrain/scenery/actors  what the set held, by kind
 *   stamp                         1 when the set answers a pixel, and which
 *   in_view, absent               the pointer latch the pick was armed from
 *   fallback                      the off-map ground tile was used
 *   held                          frames a finger's tap waited for its pick
 *                                 (App.world_tap); 0 = ran at once
 */
static void
app_world_click_report(
    struct App const* app,
    int click_x,
    int click_y,
    struct RS_MinimenuBuildCtx const* mctx,
    int held_frames)
{
    struct World_PickSet const* set;
    int terrain = 0;
    int scenery = 0;
    int actors = 0;

    assert(app);
    assert(mctx);
    set = &app->world_views.frame->world_pickset;
    for( int i = 0; i < set->count; i++ )
    {
        if( set->items[i].type == WORLD_PICK_TERRAIN )
            terrain++;
        else if( set->items[i].type == WORLD_PICK_SCENERY )
            scenery++;
        else if( set->items[i].type == WORLD_PICK_NPC || set->items[i].type == WORLD_PICK_PLAYER )
            actors++;
    }
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "world_click",
        "{\"x\":%d,\"y\":%d,\"picks\":%d,\"terrain\":%d,\"scenery\":%d,\"actors\":%d,"
        "\"stamp\":%d,\"sx\":%d,\"sy\":%d,\"in_view\":%d,\"absent\":%d,\"fallback\":%d,"
        "\"held\":%d}",
        click_x,
        click_y,
        set->count,
        terrain,
        scenery,
        actors,
        set->mouse_valid,
        set->mouse_x,
        set->mouse_y,
        app->world_views.frame->world_mouse_in_viewport ? 1 : 0,
        app->world_views.frame->pointer_absent ? 1 : 0,
        mctx->ground_fallback_valid ? 1 : 0,
        held_frames);
}

/*
 * A left click over bare world (no UI component hit): run the default menu
 * entry from world rows only -- Walk here / nearest entity op (reference
 * chooseDefaultMenuEntry over the last rendered frame's pickset). Returns 1
 * when a clientscript ran. `held_frames` is how long a finger's tap waited for
 * the pick (App.world_tap), 0 for every other click.
 */
static int
app_world_left_click(
    struct App* app,
    int x,
    int y,
    int held_frames)
{
    int ran_cs2 = 0;

    assert(app);
    struct RS_MinimenuBuildCtx mctx = {
        .tree = app->tree,
        .ui_host = &app->ui_host,
        .provider = app->provider,
        .assets = app->assets,
        .invs = &app->invs,
        .chat = &app->chat_source,
        .events_for_component = app_minimenu_events_for_component,
        .events_user = app,
        .player_ops = (char const(*)[40])app->player_ops.text,
        .player_ops_primary = app->player_ops.primary,
        .player_attack_option = app->player_ops.player_attack_option,
        .npc_attack_option = app->player_ops.npc_attack_option,
        .attack_option_model = app->features.attack_option_model,
        .world = app->world,
        .world_pickset = &app->world_views.frame->world_pickset,
        .click_in_world = true,
        /* Honour an armed "Use"/spell selection so a left-click on a world
         * target casts/uses (the TGT and USEHELD_ON rows) instead of
         * falling back to the target's default op. Without this a left-click
         * on an NPC with a spell armed built the plain ops and defaulted to
         * Attack (walk-to-melee "run up"), while the right-click menu cast. */
        .selection = app_minimenu_selection(app),
        .plugin_io_down = app_plugin_io_down(app) != 0,
        .wevs = &app->wevs,
        .view_world_fn = app_minimenu_view_world,
        .view_world_user = app,
    };
    struct UIMinimenu scratch;
    int default_idx;

    UIMinimenu_Reset(&scratch);
    scratch.font_id = app->world_views.frame->minimenu->font_id;
    app_minimenu_ctx_ground_fallback(app, &mctx, x, y);
    app_sailing_menu_context(app, &mctx, x, y);
    /* The side-apps' menu flags (the loc editor's locedit_active, the map
     * editor's mapedit_select_active). */
    SideApps_MenuFlags(app->side_apps, &mctx);
    RS_Minimenu_Build(&mctx, x, y, &scratch);
    app_minimenu_apply_modes(app, &scratch, 0);
    app_minimenu_stamp_node_identities(app, &scratch);
    app_plugin_menu_build(app, &scratch, 0);
    default_idx = RS_Minimenu_DefaultOptionIndex(&scratch);
    app_world_click_report(app, x, y, &mctx, held_frames);
    if( default_idx >= 0 )
    {
        struct UIMinimenu saved = *app->world_views.frame->minimenu;
        *app->world_views.frame->minimenu = scratch;
        if( app_minimenu_use_option(
                app, default_idx, x, y) )
            ran_cs2 = 1;
        *app->world_views.frame->minimenu = saved;
    }
    else if( UITargetSelect_Armed(&app->target_select) )
    {
        /* A world click with a use/spell mode armed but no valid target:
         * "Walk here" is suppressed while armed (rs_minimenu_world.c), so
         * the scratch menu is Cancel-only and default_idx < 0 — nothing
         * ran. The reference still runs doAction on that Cancel row, whose
         * tail (Client.ts:9506) clears useMode/targetMode. Without this the
         * selection stays armed forever: Walk here never returns, so every
         * later world click is also inert and the world reads as
         * "unclickable". Drop the armed selection and its white outline. */
        app_selection_clear(app);
    }
    return ran_cs2;
}

/* Has the pickset the menu reads been hittested at exactly this pixel? */
static int
app_world_pick_answers(struct App const* app, int x, int y)
{
    struct World_PickSet const* set;

    assert(app);
    set = &app->world_views.frame->world_pickset;
    return set->mouse_valid && set->mouse_x == x && set->mouse_y == y;
}

/*
 * Take the frame's input: the claims, the key and mouse state the hooks will
 * read, the interact walk (f->out), and the world pointer the next render
 * picks at.
 */
void
app_frame_interact(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;
    uint64_t const now_ms = f->now_ms;

    ToriRS_InputClaimsTakeFrame(&app->input_claims);
    /* The runner camera split: a frame whose game input is the watcher's
     * (Interact on, or the plugin chrome) is handled through the
     * PlayerClient view -- its pickset, its menu -- until the camera keys. */
    if( app->world_views.split.physical_frame )
        App_ViewSplitBindPlayerClient(app, 1);

    /* Per-frame interaction: returns intents; the app applies event context
     * and dispatches each hook through the game layer. */
    app_chat_lock_keys(app, input);
    /* Publish this frame's key state before any hook runs, so KEYHELD and
     * KEYPRESSED answer about the frame the script is reacting to. */
    RS_CS2_SyncKeyState(&app->host, input);
    RS_CS2_SyncMouseState(&app->host, input);

    /* Reference keyHeld[5]: read inside tryMove, so it applies to ground,
     * minimap AND interaction clicks. Latched here because the minimenu action
     * path that runs the last two has no input handle. */
    ToriRS_FrameModifiersLatchCtrl(
        &app->frame_modifiers, LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL));

    /* The cycle the widget timers just ran on. onMouseRepeat has to be paired
     * with them: the cache's mouseover container is torn down and rebuilt by a
     * per-cycle timer, and the repeat is what puts the tooltip back. */
    app->interact.client_cycle = FrameClockSerial_LogicCycle(&app->frame_clock.serial);

    app_rebuild_mark(app, "cs2_settle_plugins");
    uint64_t const t_interact = FrameStats_Now();
    TORIRS_PERF_SCOPE(TORIRS_PERF_STAGE_INTERACT)
    {
        UITree_InteractFrameWithPointerOwner(
            &app->interact,
            app->tree,
            &app->ui_host,
            input,
            now_ms,
            0,
            ToriRS_InputClaimsChromePointer(&app->input_claims),
            &f->out);
    }
    FrameStats_Span(FRAME_STATS_INTERACT, t_interact);
    app_rebuild_mark(app, "interact");

    /* World hover: gate on the mouse being over the world element. The pick
     * itself runs inside App_Render (hittest right after each visible model
     * projects), so here we only latch the mouse point the next render picks
     * at; hover tile and pickset are the last rendered frame's (world frames
     * always raise the redraw request, so at most one frame stale). */
    app_update_world_viewport(app);
    /* A viewport that only appeared now (mounted interface, unhidden layer)
     * pulls the map in on first sight — the map is loaded iff the tree has a
     * world element, never eagerly. Networked boots wait for the server's
     * REBUILD_NORMAL instead (a default region load would race/clobber it). */
    if( app->world_views.emit_valid && !WorldLoadState_Attempted(&app->world_load) && !App_NetEnabled(app) )
        app_world_load_begin(app, NULL, 0);
    /*
     * `mouse_pointer_absent` is the touch host saying the finger that WAS the
     * pointer has lifted (LibToriRS_Input_PushMouseLeave). The position it left
     * behind is still needed -- the popup it opened is anchored there -- but
     * nothing is hovering it any more, so the hover markers and the pick that
     * feeds them go quiet. Without this the tile indicator keeps outlining the
     * tile of the last tap for as long as the client runs, and the world pick
     * keeps re-answering it every frame.
     */
    if( app->world_views.split.attached )
    {
        /* Each view latches ITS pointer: the runner's from its own events,
         * the watcher's from the physical ones; hover text follows whichever
         * moved last. */
        app_view_split_latch_pointers(app);
    }
    else
    {
        /* A held world tap keeps the finger "present" where it landed until a
         * frame has picked there: the lift's leave would otherwise reset the
         * set the tap is waiting on (App.world_tap). */
        int pointer_x;
        int pointer_y;
        int const tap_held = ToriRS_WorldTapPointer(
            &app->world_tap, input->curr.mouse_x, input->curr.mouse_y, &pointer_x, &pointer_y);

        app->world_views.frame->pointer_absent = input->mouse_pointer_absent && !tap_held;
        app->world_views.frame->world_mouse_in_viewport =
            !app->world_views.frame->pointer_absent && app_world_mouse_gate(app, pointer_x, pointer_y);
        app->world_views.frame->world_mouse_x = pointer_x;
        app->world_views.frame->world_mouse_y = pointer_y;
        if( !app->world_views.frame->world_mouse_in_viewport )
        {
            app->world_views.frame->world_hover_tile_x = -1;
            app->world_views.frame->world_hover_tile_z = -1;
            app->world_views.frame->world_hover_view = 0;
            World_PickSetReset(&app->world_views.frame->world_pickset);
        }

        /* Mouseover text before any click handling: the reference recomputes it
         * every cycle from the same menu the click paths build. */
        app_hover_text_update(app, input->curr.mouse_x, input->curr.mouse_y);
    }
}

/* The minimenu did not take this frame's click (closed it, or chose a row). */
static int
app_click_menu_free(struct UIInteractOut const* out)
{
    assert(out);
    return !out->minimenu_closed && out->minimenu_select < 0;
}

/* Nothing took this frame's click: not the minimenu, not an inventory drag. */
static int
app_click_free(
    struct App* app,
    struct UIInteractOut const* out)
{
    assert(app);
    return app->inv_drag.component_id < 0 && app_click_menu_free(out);
}

/* The world would take a click at (x, y): the pointer is over the world
 * element and the world is drawn. */
static int
app_world_takes_click(
    struct App* app,
    int x,
    int y)
{
    assert(app);
    return app_world_mouse_gate(app, x, y) && app_world_drawable(app);
}

/* The default row ran: the legacy click intents of the component it ran for
 * (and the id-less ones) must not run its hook a second time. */
static int
app_intent_keep_unclicked(
    struct App* app,
    struct UIInteractOut const* out,
    struct UIIntent const* intent)
{
    (void)app;
    return !(intent->is_click && (intent->component_id == out->clicked_com_id || intent->component_id < 0));
}

/* The text-field half of a click; returns 1 when the field took it. */
static int
app_click_text_field(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);

    /*
     * An IF3 text-entry field takes the caret, and any other click gives it up.
     *
     * Ahead of the minimenu because a click on the field IS the whole action:
     * the box carries no op and no hook (`~torirs_cc_search_box` sets nothing
     * but a font, a colour and its input limits), so letting the click continue
     * would build a Cancel-only menu over it and, on a miss, walk the player.
     *
     * The blur half is not an afterthought: it fires the field's
     * `on_input_focus_changed` hook. (The hiscores panel used to search from
     * it, because that slot held the SUBMIT handler -- the two were swapped.
     * The client searches on Enter; a blur runs only its guard script.) Both
     * halves go through the host, which owns the hook dispatch -- see
     * RS_CS2_InputSetFocus.
     */
    int input_took_click = 0;
    if( (f->out.clicked_com_id >= 0 || f->out.clicked_node >= 0 || f->out.left_click_miss) &&
        app_click_menu_free(&f->out) )
    {
        int const field =
            f->out.clicked_com_id >= 0
                ? UITree_InputHitTest(app->tree, &app->ui_host, f->out.clicked_x, f->out.clicked_y)
                : -1;
        int const had_focus = RS_CS2_InputFocusId(&app->host) >= 0;
        if( field >= 0 )
        {
            RS_CS2_InputSetFocus(&app->host, field);
            input_took_click = 1;
            ToriRS_InputClaimsTakeFrame(&app->input_claims);
            RedrawRequest_Raise(&app->redraw_request);
        }
        else if( had_focus )
        {
            RS_CS2_InputSetFocus(&app->host, -1);
            RedrawRequest_Raise(&app->redraw_request);
        }
        if( field >= 0 || had_focus )
            RS_CS2_PumpTransmits(&app->host);
    }
    return input_took_click;
}

/*
 * A click on a component that nothing else took.
 */
static void
app_click_component_default(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);

    /* Left click executes the DEFAULT menu entry (reference
     * chooseDefaultMenuEntry): build the same menu the right click would show
     * and run its top normal-priority row, suppressing the legacy click
     * intent. Components with no menu rows keep the legacy hook path — for
     * them the scratch menu is Cancel-only and default_idx is -1. */
    /* Keyed on the clicked NODE, not only its component id: a plugin-owned
     * control has no component id, and keying on the id alone dropped its click
     * on the floor -- neither a UI click here nor a world click below, because
     * the interactive hit had already closed the world gate. */
    if( app_click_free(app, &f->out) && !f->pressed_filled_obj &&
        (f->out.clicked_com_id >= 0 || f->out.clicked_node >= 0) )
    {
        struct RS_MinimenuBuildCtx mctx = {
            .tree = app->tree,
            .ui_host = &app->ui_host,
            .provider = app->provider,
            .assets = app->assets,
            .invs = &app->invs,
            .chat = &app->chat_source,
            .events_for_component = app_minimenu_events_for_component,
            .events_user = app,
            .player_ops = (char const(*)[40])app->player_ops.text,
            .player_ops_primary = app->player_ops.primary,
            .player_attack_option = app->player_ops.player_attack_option,
            .npc_attack_option = app->player_ops.npc_attack_option,
            .attack_option_model = app->features.attack_option_model,
            .world = app->world,
            .world_pickset = NULL, /* UI hit: mouse was over a component */
            .click_in_world = false,
            /* Honour an armed "Use"/spell selection so the left-click default
             * row matches the right-click menu (reference doAction runs the
             * same chooseDefaultMenuEntry over the useMode/targetMode menu). */
            .selection = app_minimenu_selection(app),
            .plugin_io_down = app_plugin_io_down(app) != 0,
            .wevs = &app->wevs,
            .view_world_fn = app_minimenu_view_world,
            .view_world_user = app,
        };
        struct UIMinimenu scratch;
        int default_idx;

        UIMinimenu_Reset(&scratch);
        scratch.font_id = app->world_views.frame->minimenu->font_id;
        app_sailing_menu_context(app, &mctx, f->out.clicked_x, f->out.clicked_y);
        /* The side-apps' menu flags (the loc editor's locedit_active, the map
         * editor's mapedit_select_active). */
        SideApps_MenuFlags(app->side_apps, &mctx);
        RS_Minimenu_Build(&mctx, f->out.clicked_x, f->out.clicked_y, &scratch);
        app_minimenu_apply_modes(app, &scratch, 0);
        app_minimenu_stamp_node_identities(app, &scratch);
        app_plugin_menu_build(app, &scratch, 0);
        default_idx = RS_Minimenu_DefaultOptionIndex(&scratch);
        /*
         * TORIRS_CLICK_DEBUG=1: what the left click resolved to.
         *
         * A left click runs the *default row of the menu the right click would
         * have shown*, and every step of that is invisible: which rows were
         * built, which one is the default, and which component and op the row
         * points at. When a widget "does nothing", the question is always which
         * of those four went wrong, and the right-click menu looking correct
         * rules out only the first.
         */
        if( ToriTelemetry_DebugEnv("TORIRS_CLICK_DEBUG") )
        {
            TORIRS_LOG(
                "clickdbg: com=0x%x rows=%d default=%d\n",
                f->out.clicked_com_id,
                scratch.option_count,
                default_idx);
            for( int i = 0; i < scratch.option_count; i++ )
                TORIRS_LOG(
                    "  row[%d] '%s' action=%d idx=%d pick=%d id=0x%x\n",
                    i,
                    scratch.options[i].text,
                    scratch.options[i].action,
                    scratch.options[i].action_index,
                    (int)scratch.options[i].pick.kind,
                    scratch.options[i].pick.id);
        }
        if( default_idx >= 0 )
        {
            /* Steal the row set: use_option consumes interact.minimenu. */
            struct UIMinimenu saved = *app->world_views.frame->minimenu;
            *app->world_views.frame->minimenu = scratch;
            if( app_minimenu_use_option(app, default_idx, f->out.clicked_x, f->out.clicked_y) )
                f->ran_cs2 = 1;
            *app->world_views.frame->minimenu = saved;

            /* Drop the legacy click intent so the hook does not run twice;
             * hover/wheel/hold intents pass through untouched. Clicks carry
             * event_mouse too (slider tracks need it), so intent kind rather
             * than event context distinguishes them. */
            app_frame_intents_keep(app, &f->out, app_intent_keep_unclicked);
        }
        else if( UITargetSelect_Armed(&app->target_select) )
        {
            /* The click landed on a component that offers no menu row (an empty
             * inventory slot, sidebar chrome — the general hit test resolves
             * these to the pass-through RS_INV/panel, so clicked_com_id is set
             * but the scratch menu is Cancel-only, default_idx < 0). The
             * reference still runs doAction on that Cancel row and its tail
             * (Client.ts:9506) clears useMode/targetMode; torirs's
             * DefaultOptionIndex returns -1 for a Cancel-only menu, so nothing
             * ran. Drop the armed selection here — clicking off any surface that
             * can't be a "use" target cancels and clears the white outline. */
            app_selection_clear(app);
        }
    }
}

/*
 * A click on the world, or a finger's tap still waiting for its pick.
 */
static void
app_click_world(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    /* Left click over bare world (no UI component hit): run the default menu
     * entry from world rows only — Walk here / nearest entity op (reference
     * chooseDefaultMenuEntry over the last rendered frame's pickset). */
    if( torirs_env_net_debug() && (f->out.left_click_miss || f->out.clicked_com_id >= 0) )
        TORIRS_LOG(
            "click: miss=%d (%d,%d) com=0x%x gate=%d drawable=%d picks=%d\n",
            f->out.left_click_miss,
            f->out.left_click_miss_x,
            f->out.left_click_miss_y,
            f->out.clicked_com_id,
            f->out.left_click_miss
                ? app_world_mouse_gate(app, f->out.left_click_miss_x, f->out.left_click_miss_y)
                : -1,
            app_world_drawable(app),
            app->world_views.frame->world_pickset.count);
    {
        int const world_click =
            f->out.left_click_miss && app_click_free(app, &f->out) &&
            app_world_takes_click(app, f->out.left_click_miss_x, f->out.left_click_miss_y);

        if( world_click )
        {
            /* A new click replaces a held one: the finger has moved on. A
             * finger's tap the pick has not reached yet waits for it
             * (App.world_tap). A mouse never does: it hovered its
             * click's pixel for frames, and the reference clicks on the last
             * frame's set whatever it holds. */
            if( ToriRS_WorldTapClick(
                    &app->world_tap,
                    f->out.left_click_miss_x,
                    f->out.left_click_miss_y,
                    input->last_touch,
                    app_world_pick_answers(app, f->out.left_click_miss_x, f->out.left_click_miss_y)) )
                RedrawRequest_Raise(&app->redraw_request);
            else if( app_world_left_click(app, f->out.left_click_miss_x, f->out.left_click_miss_y, 0) )
                f->ran_cs2 = 1;
        }
        else if( ToriRS_WorldTapHeld(&app->world_tap) )
        {
            int const tap_x = ToriRS_WorldTapX(&app->world_tap);
            int const tap_y = ToriRS_WorldTapY(&app->world_tap);

            if( ToriRS_WorldTapStep(&app->world_tap, app_world_pick_answers(app, tap_x, tap_y)) )
            {
                /* Still a click the world takes: a menu or a drag that began
                 * since, or the viewport gone, drops it as it would a fresh
                 * one. */
                if( app_click_free(app, &f->out) && app_world_takes_click(app, tap_x, tap_y) &&
                    app_world_left_click(app, tap_x, tap_y, ToriRS_WorldTapFrames(&app->world_tap)) )
                    f->ran_cs2 = 1;
            }
            else
                RedrawRequest_Raise(&app->redraw_request);
        }
    }
}

/*
 * Route the frame's clicks: the chat filter, the minimenu's select and open,
 * the minimap, a text field's focus, a component's default row, the world
 * click and a finger's held tap, and the selection a click off everything
 * drops.
 */
void
app_frame_route_clicks(
    struct App* app,
    struct AppFrame* f)
{
    assert(app);
    assert(f);
    struct LibToriRS_Input* const input = f->input;

    /*
     * A chat filter button, if nothing above took the click.
     *
     * Dispatched HERE and not in the interact walk that found it, because a
     * plugin layout may own that rectangle: the modern frames make these
     * buttons open and close the chatbox and leave the filter to the right
     * click, and a walk that cycled on the way past would have changed the
     * setting before the layout ever saw the press.
     */
    if( f->out.chat_button_filter >= 0 )
    {
        struct UITreeHostRequest cycle_req = {
            .kind = UITREE_HOST_CYCLE_CHAT_FILTER_MODE,
            .u.chat_filter.filter = f->out.chat_button_filter,
        };
        UITree_Host(&app->ui_host, &cycle_req);
    }

    /* Minimenu gesture results (see interact_minimenu): option selected on
     * mousedown -> dispatch; right press with no menu open -> build + show. */
    if( f->out.minimenu_select >= 0 )
    {
        /* Before the dispatch hides the popup: the afterimage is cut from the
         * popup's geometry. Only where the pointer is a finger -- a mouse has
         * the hover it watched turn yellow, and the reference shows nothing. */
        if( DeviceCaps_TouchUi(&app->device_caps) )
            UIMinimenu_AfterimageShow(app->world_views.frame->minimenu, f->out.minimenu_select);
        if( app_minimenu_use_option(
                app, f->out.minimenu_select, input->curr.mouse_x, input->curr.mouse_y) )
            f->ran_cs2 = 1;
    }
    if( f->out.right_click )
    {
        /* The menu ctx reads app->world_views.frame->world_pickset — the set the last rendered
         * frame hittested at the hover point (v1-style pickset-during-draw). */
        int click_in_world = app_world_mouse_gate(app, f->out.right_click_x, f->out.right_click_y);
        if( !click_in_world || !app_world_drawable(app) )
            World_PickSetReset(&app->world_views.frame->world_pickset);
        app_minimenu_open(app, f->out.right_click_x, f->out.right_click_y, click_in_world);
    }

    /* Minimap click-to-walk (chrome gesture from interact_click). */
    if( f->out.minimap_click && app_click_menu_free(&f->out) )
    {
        app_minimap_click(
            app,
            f->out.minimap_click_x,
            f->out.minimap_click_y,
            LibToriRS_Input_IsKeyHeld(input, TORIRSK_CTRL));
        /* The minimap is a builtin widget with no component id, so this click
         * reaches neither the component default-row path nor the world/empty
         * space paths below — it is the one left click that bypasses every
         * doAction tail. Clicking it with a "Use"/spell armed is still clicking
         * off the selection, so disarm here. Done unconditionally, not only when
         * the walk was consumed: a click on the minimap frame or compass is just
         * as much a click away from the target. */
        app_selection_clear(app);
    }

    /* A left press over a filled inventory slot is owned by the slot machine
     * (app_inv_drag_tick): the reference freezes mouseLoop while objDragArea
     * is armed, so the release must not ALSO fire the generic default-entry
     * path here — the machine runs the default row itself on a short click. */
    struct UITreeObjCell pressed_cell;
    f->pressed_filled_obj =
        f->out.clicked_com_id >= 0 &&
        app_obj_cell_at(app, f->out.clicked_x, f->out.clicked_y, &pressed_cell);

    if( !app_click_text_field(app, f) )
        app_click_component_default(app, f);
    app_click_world(app, f);

    /* Left click on empty, non-world space — an inventory gap, the sidebar
     * chrome, the chat area — hits no component (RS_INV is pass-through, §21.4)
     * and no world default row runs, so none of the doAction paths above fire.
     * The reference still runs doAction there on a Cancel-only menu, whose tail
     * (Client.ts:9506) clears useMode/targetMode. Mirror just that: a plain left
     * click off anything that can be a "use" target drops the armed selection
     * and its white outline. (A world miss with a default row is consumed above
     * and already cleared; a filled slot is owned by the drag machine.) */
    if( f->out.left_click_miss && app_click_free(app, &f->out) &&
        UITargetSelect_Armed(&app->target_select) &&
        !app_world_takes_click(app, f->out.left_click_miss_x, f->out.left_click_miss_y) )
    {
        app_selection_clear(app);
    }
}
