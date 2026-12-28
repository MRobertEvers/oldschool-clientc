/*
 * The frame's publication (app_run_once_body, app/app_frame.c): the emit list
 * built, or retained, from a settled tree.
 *
 * One translation unit of the App layer; see app/app_frame_phases.h.
 */

#include "app/app_internal.h"
#include "app/app_frame_phases.h"
#include "mem/torirs_mem.h"
#include "perf/memcpy_profile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The server's interface state (IF_SETTEXT, IF_SETHIDE, IF_SETCOLOUR) outlives
 * the nodes it landed on: a mount or bake bumps tree->generation, and each
 * kind is re-applied onto the fresh nodes once per generation (reference:
 * IF_SETTEXT persists on IfType.list).
 */
static void
app_if_state_reapply(struct App* app)
{
    assert(app);
    if( app->if_texts.count > 0 &&
        app->tree->generation != app->if_texts.applied_generation )
    {
        app->if_texts.applied_generation = app->tree->generation;
        for( int i = 0; i < app->if_texts.count; i++ )
        {
            bool ok = UITree_ApplyText(
                app->tree, app->if_texts.entries[i].com_id, app->if_texts.entries[i].text);
            if( !ok && torirs_env_net_debug() )
                TORIRS_LOG(
                    "if_settext: reapply com=%d gen=%u missed\n",
                    app->if_texts.entries[i].com_id,
                    app->tree->generation);
        }
    }
    if( app->if_hides.count > 0 &&
        app->tree->generation != app->if_hides.applied_generation )
    {
        app->if_hides.applied_generation = app->tree->generation;
        for( int i = 0; i < app->if_hides.count; i++ )
        {
            int32_t const idx = UITree_FindByComponentId(app->tree, app->if_hides.entries[i].com_id);
            bool ok;
            /* U4: an unhide resumes the hooks deferred while hidden. */
            if( idx >= 0 && UITree_CompHide(app->tree, idx) &&
                !app->if_hides.entries[i].value )
                app->host.widgets_loaded_dirty = 1;
            ok = UITree_ApplyHide(
                app->tree, app->if_hides.entries[i].com_id, app->if_hides.entries[i].value);
            if( !ok && torirs_env_net_debug() )
                TORIRS_LOG(
                    "if_sethide: reapply com=%d gen=%u missed\n",
                    app->if_hides.entries[i].com_id,
                    app->tree->generation);
        }
    }
    if( app->if_colours.count > 0 &&
        app->tree->generation != app->if_colours.applied_generation )
    {
        app->if_colours.applied_generation = app->tree->generation;
        for( int i = 0; i < app->if_colours.count; i++ )
        {
            bool ok = UITree_ApplyColour(
                app->tree, app->if_colours.entries[i].com_id, app->if_colours.entries[i].value);
            if( !ok && torirs_env_net_debug() )
                TORIRS_LOG(
                    "if_setcolour: reapply com=%d gen=%u missed\n",
                    app->if_colours.entries[i].com_id,
                    app->tree->generation);
        }
    }
}

/*
 * The emit retention gate's verdict for this frame: nothing the walk reads
 * has moved since the list in the buffer was built (the tree's dirty
 * generation, the layout's resolve sequence, the hover, the host's inputs).
 */
static int
app_emit_gate_quiet(struct App* app)
{
    int gate_quiet;

    assert(app);
    /* Three terms, not two. `dirty_gen` covers writes that claim to
     * change what a node draws; it does NOT cover layout re-resolving,
     * which moves resolved boxes (and therefore emitted clips) off
     * `layout_stale` / `layout_force_full` / a changed root box without
     * raising anyone's `is_dirty`. That is the one hole the unsound
     * counter found: emit #5 of a 2,000-frame run, clip.w 765 -> 807 on
     * the group-548 root, gate quiet, list changed. */
    /* A pending invalidation precedes the resolver sequence bump.  It
     * is therefore part of the identity itself: comparing only the
     * last completed sequence can otherwise retain stale geometry in
     * the frame between UITree_LayoutInvalidate and EmitWalk's
     * UITree_EnsureLayout. */
    gate_quiet = UITree_EmitRetainGateQuiet(
        app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id, &app->emit_gate);
    /*
     * A running touch marker is never a quiet frame.
     *
     * The gate's two terms are the TREE's dirty generation and the
     * HOST's published dependency stamp, and the marker is in neither:
     * its whole state (position, colour, which of the eight frames) is
     * app-side, reached through UITREE_HOST_GET_INKWELL at walk time,
     * and it advances every frame without any node claiming to be
     * dirty. So the gate calls the frame quiet, the retained list --
     * the one already on screen -- is reused, and the marker is frozen
     * on whichever frame the last full walk happened to build.
     *
     * Measured on the phone: a tap produced two full walks, both
     * emitting frame 0, then eighteen more animation ticks with no walk
     * at all. On screen that is a blob that appears, does not animate,
     * and stays until something unrelated forces a rebuild -- which is
     * why it reads as "doesn't animate, often doesn't render".
     *
     * Stated here rather than by dirtying a node because the marker
     * does not belong to a node: it is host state that a component
     * renders, and the honest way to say that is that the frame is not
     * quiet while it is running. It costs a full walk only for the
     * ~400 ms a marker is alive, and only on a lane that declares one.
     */
    if( UIInk_IsActive(&app->ink) )
        gate_quiet = 0;

#if defined(TORIRS_UI_RETAIN_TRACE)
    /* Correctness/dependency census only, never a timing run. Count
     * failed retention inputs after startup; no per-node timer. */
    {
        static unsigned frames, quiet, dirty, layout, topology, hover, host, unrefreshable,
            ink, domains[UITREE_HOST_INPUT_DOMAIN_COUNT];
        extern unsigned g_ui_retain_trace_mutations;
        if( frames == 600u )
            g_ui_retain_trace_mutations = 48u;
        if( ++frames > 600u && frames <= 1800u )
        {
            quiet += gate_quiet != 0;
            dirty += app->tree->dirty_gen != app->emit_gate.dirty_gen;
            layout += app->tree->layout_stale || app->tree->layout_force_full ||
                      app->tree->layout_resolve_seq != app->emit_gate.layout_resolve_seq;
            topology += app->tree->generation != app->emit_gate.tree_generation;
            hover += app->interact.published_hover_com_id != app->emit_gate.hovered_component_id;
            host += !UITree_EmitBufferHostInputsCurrent(&app->emit, &app->ui_host);
            unrefreshable += app->emit.volatile_unrefreshable != 0;
            ink += UIInk_IsActive(&app->ink) != 0;
            for( int d = 0; d < UITREE_HOST_INPUT_DOMAIN_COUNT; d++ )
                domains[d] +=
                    (app->emit.host_input_stamp.dependencies & UITREE_HOST_INPUT_BIT(d)) &&
                    app->emit.host_input_stamp.epoch[d] != app->ui_host.input_epoch[d];
            if( frames == 1800u )
            {
                TORIRS_REPORT(
                    "ui-retain-trace: frames=1200 quiet=%u dirty=%u layout=%u topology=%u "
                    "hover=%u host=%u unrefreshable=%u ink=%u\n",
                    quiet,
                    dirty,
                    layout,
                    topology,
                    hover,
                    host,
                    unrefreshable,
                    ink);
                for( int d = 0; d < UITREE_HOST_INPUT_DOMAIN_COUNT; d++ )
                    TORIRS_REPORT(
                        "ui-retain-trace: host_domain=%d changed=%u\n", d, domains[d]);
            }
        }
    }
#endif

    return gate_quiet;
}

/*
 * Build this frame's emit list: refresh the moving overlays in place, reuse
 * the retained list when the gate is quiet (re-issuing its volatile
 * descs), or run the full walk. Returns 1 when the overlay-motion refresh
 * served the frame (the PMU's reuse flag).
 */
static int
app_emit_build(
    struct App* app,
    int gate_quiet,
    int overlay_motion_ready,
    struct UITreeEmitRetainGate* overlay_motion_gate)
{
    int reused = 0;

    assert(app);
    assert(overlay_motion_gate);
    static int verify = -1;
    int retain;

    if( verify < 0 )
        verify = getenv("TORIRS_EMIT_VERIFY") ? 1 : 0;

    retain =
        gate_quiet && !verify && app->emit.count > 0 && !app->emit.volatile_unrefreshable;

    if( overlay_motion_ready && !verify &&
        UITree_EmitOverlayMotionRefresh(
            app->tree,
            &app->ui_host,
            &app->emit,
            &app->interact.published_hover_com_id,
            overlay_motion_gate) )
    {
        reused = 1;
        /* Moving overlays repaint; keep the retained flag false so
         * damage presentation never treats their pixels as stable. */
#if defined(TORIRS_OVERLAY_RETAIN_VERIFY)
        struct UITreeEmitBuffer reference;
        UITree_EmitBufferInit(&reference);
        UITree_EmitWalk(app->tree, &app->ui_host, &reference, app->interact.published_hover_com_id);
        if( reference.count != app->emit.count ||
            memcmp(
                reference.cmds,
                app->emit.cmds,
                (size_t)reference.count * sizeof(*reference.cmds)) )
        {
            TORIRS_REPORT(
                "overlay-retain verification FAILED: reference=%d partial=%d\n",
                reference.count,
                app->emit.count);
            abort();
        }
        UITree_EmitBufferFree(&reference);
        static unsigned matched;
        if( (++matched % 100u) == 0u )
            TORIRS_REPORT(
                "overlay-retain verification: %u full command lists matched\n", matched);
#endif
    }
    else if( retain )
    {
        int reusable = UITree_EmitRetainGateRefreshVolatile(
            app->tree, &app->ui_host, &app->emit, &app->interact.published_hover_com_id, &app->emit_gate);
        if( reusable )
        {
            /* The command list is the one already on screen, so the
             * chrome pixels are unchanged and only the live regions
             * need presenting. See App_PresentDamage. */
            UITree_EmitRetainGateSetRetained(&app->emit_gate, 1);
        }
        else
        {
            /* Defensive fallback for a volatile source that could not
             * be refreshed safely. Rebuild once and retain normally
             * again next frame. */
            app->emit.count = 0;
            UITree_EmitWalk(app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id);
        }
    }
    else
    {
        app->emit.count = 0;
        UITree_EmitWalk(app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id);
    }
    return reused;
}

/*
 * Publish the frame: re-apply the server's interface state to a rebuilt
 * tree, rebind the persistent models, and build (or retain) the emit list.
 * Returns what App_RunOnce returns: 1 for a committed frame, 0 for none.
 */
int
app_frame_publish(struct App* app)
{
    assert(app);

    MemcpyProfile_Frame();
    HelperProfile_Frame();
    if( RedrawRequest_Pending(&app->redraw_request) )
    {
        /* The emit walk builds what is PRESENTED: its overlays, compass,
         * minimap and menu read the presented view (the watcher's while a
         * script is attached; the only view otherwise). */
        app->world_views.frame = App_PresentedView(app);
        /* Mounts/bakes bump tree->generation; server texts that landed while
         * the target interface was unmounted re-apply onto the fresh nodes
         * (reference: IF_SETTEXT persists on IfType.list). */
        app_if_state_reapply(app);
        /* Rebind persistent models onto their (possibly newly mounted) nodes. */
        app_if_head_poll(app);
        app_if_player_model_poll(app);
        app_chat_build_view(app);
        app_chat_lock_paint(app);
        /* TORIRS_FORCE_SHOW_SLOT=<component_id> (debug): clear the hide flag on one
         * mounted node each frame so a panel the gameframe keeps hidden can still be
         * rendered for inspection — the sidebar tab-reveal CS2 is still a follow-on,
         * so e.g. the magic tab (161|82 = 0x00a10052) is otherwise never visible.
         * Only this node's own flag is forced; the subtree's own hide state stands. */
        {
            char const* force_show = torirs_env_force_show_slot();
            if( force_show )
            {
                int want = (int)strtol(force_show, NULL, 0);
                int32_t idx = UITree_FindByComponentId(app->tree, want);
                if( idx >= 0 )
                    (void)UITree_SetHideAt(app->tree, idx, 0);
            }
        }
        /* Interaction hooks and the persistent-state rebinds above can run a
         * second CS2/topology transaction. This is the publication fence: the
         * standing semantic declaration must name the exact incarnations the
         * emit walk is about to commit, never the tree from frame start. */
        app_frame_reconcile(app, App_RunnerView(app), App_PresentedView(app));
        /* Publication invariant: an emit list is a frame commit, not a view of
         * whatever intermediate state the cooperative schedulers reached. */
        assert(App_FrameSettled(app));
        /* What the canvas floor answers until the next settled frame. */
        app->client_scale.strip_published = UITree_MeasureRightChromeStripWidth(app->tree);
        /* A replay seek holds the screen (App_RenderSkipHold): no frame it
         * runs is drawn, so the overlay layout and the emit walk that build
         * one wait, the redraw request still raised, for the frame that releases it. */
        if( RenderSkip_Held(&app->render_skip) )
        {
            app->world_views.frame = App_RunnerView(app);
            return app_frame_withheld(app, SETTLE_GATE_WITHHOLD_REPLAY_SEEK);
        }
#if defined(TORIRS_UI_EMIT_PMU)
        ui_emit_pmu_begin();
#endif
        struct UITreeEmitRetainGate overlay_motion_gate;
        int overlay_motion_ready = 0;
        if( !app->plugins && !UIInk_IsActive(&app->ink) )
            (void)UITree_EmitOverlayMotionBegin(
                app->tree, &app->ui_host, &app->emit, app->interact.published_hover_com_id, &app->emit_gate);
        app_entity_overlay_layout(app);
        overlay_motion_ready =
            UITree_EmitOverlayMotionEnd(app->tree, &app->emit_gate, &overlay_motion_gate);
        /* Resolve before evaluating retention. Frame reconciliation and the
         * projected entity-overlay pass can both invalidate boxes without
         * changing an already-pruned node's filtered dirty mark; resolving here
         * advances layout_resolve_seq and makes the gate observe that change. */
        UITree_EnsureLayout(app->tree);
        app_ui_host_publish_inputs(app);
        /* Opt 11 retention, SHADOW MODE: work out whether this walk could have
         * been skipped, but always run it anyway, and check the verdict against
         * the byte compare below. `emit_gen_unsound` counts frames the gate
         * called quiet whose list nevertheless changed — i.e. skips that would
         * have served a stale list. It is the safety proof for turning the skip
         * on, and it must be 0 over a full replay.
         *
         * The tree half is `dirty_gen`; the host half is the dependency stamp
         * captured by the previous full walk and published immediately above. */
        int gate_quiet = 0;

        /* Per-frame, and cleared here rather than after the render: everything
         * downstream reads it as "THIS frame retained", and a flag that only
         * ever latches true would make every later frame claim a retention it
         * did not get. */
        UITree_EmitRetainGateSetRetained(&app->emit_gate, 0);
        gate_quiet = app_emit_gate_quiet(app);
        /* Opt 11/12/14, emit half: nothing the walk reads has moved, so the list
         * it would produce is the one already in the buffer. Reuse it in place —
         * no copy, no compare, the buffer simply is not touched.
         *
         * Two guards, both necessary:
         *
         *  - Descs holding a host-owned pointer with same-frame lifetime are
         *    byte-identical frame to frame while the buffer behind them changes
         *    completely, so a plain skip would freeze a live minimap or health
         *    bar. Every quiet frame in this scene has at least one (the entity
         *    overlay), so a whole-list skip is worth exactly zero — measured, not
         *    assumed. `UITree_EmitRefreshVolatile` re-issues just those host
         *    requests in place, which is a few calls against a whole-tree DFS.
         *    Where a volatile desc cannot be re-issued from itself, the buffer
         *    says so and the full walk runs.
         *  - TORIRS_EMIT_VERIFY=1 forces the walk to run anyway, which keeps the
         *    `[emit-unsound]` detector below live over a full replay. That
         *    detector is the soundness proof for this skip; leaving it with no
         *    way to run once the skip exists would retire the proof along with
         *    the problem it proved.
         */
        int const overlay_motion_reused =
            app_emit_build(app, gate_quiet, overlay_motion_ready, &overlay_motion_gate);
#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
        /* No plugin window, no handle: one test of a pointer. */
        if( app->plugin_win )
            app_chrome_handle_blocked(app, !UITree_EmitRetainGateRetained(&app->emit_gate));
#endif
        /* Publish the identity after either the retained volatile refresh or
         * the full walk. A host callback or EnsureLayout inside those paths may
         * advance an input/tree epoch; capturing before publication would make
         * the next frame conservatively rebuild despite a settled result. */
        UITree_EmitRetainGateCapture(app->tree, &app->emit, app->interact.published_hover_com_id, &app->emit_gate);
#if defined(TORIRS_UI_EMIT_PMU)
        ui_emit_pmu_end(overlay_motion_reused, (unsigned)app->emit.count);
#else
        (void)overlay_motion_reused;
#endif
        /* Keep painting while a server-driven rebuild is in flight so the
         * loading overlay refreshes (and picks up p12 once FontLoad lands). */
        if( app_world_blanking(app) )
            RedrawRequest_Raise(&app->redraw_request);
        else
            RedrawRequest_Clear(&app->redraw_request);
        app->world_views.frame = App_RunnerView(app);
        RenderSkip_NoteEmit(&app->render_skip, app->tree ? app->tree->dirty_gen : 0u);
        TaskRunner_CheckPublishedAtStandstill(&app->frame_runner, "the game frame");
        app_viewport_prepare_draw(app);
        return 1;
    }
    return 0;
}
