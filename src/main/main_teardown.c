#include "main/main_internal.h"

/** Every exit from main goes through here: the app frees what it owns, then
 *  ToriMem ends every group still live and reports what was not freed. */
void
MainTeardown_Shutdown(struct MainHost* host, struct App* a)
{
    assert(host);
    App_Shutdown(a);
#if MAIN_LAUNCH_SERVICE
    /* Before the exit walk: its atexit twin ran after ToriMem_Shutdown. */
    MainLaunch_Free();
#endif
    ToriRSInkwell_Shutdown();
#if defined(TORIRS_CHROME_EXEC_BROWSER_AVAILABLE)
    ToriRSChromeExec_BrowserShutdown();
#endif
#if defined(TORIRS_CHROME_SURFACE_SDL)
    ToriRSChromeExec_SdlSurfaceShutdown();
#endif
    ToriDraw_NormalsPoolDrain();
    ToriMem_Free(ToriMem_Process(), host->harness.sim_pixels);
    host->harness.sim_pixels = NULL;
    host->harness.sim_pixel_count = 0;
    ToriMem_Shutdown();
}

/** Everything after the loop: final dumps, then release the platform. */
void
MainTeardown_FrameLoop(struct MainHost* host)
{
    assert(host);
    MainTrace_LoopFlush(host, 1);
    /* The agent control server goes first: its connections are told nothing
     * more, and its port file stops naming a port nobody listens on. */
    AgentServer_Stop(host->agent_server, &host->bus);
    host->agent_server = NULL;

    /* TORIRS_EXIT_BMP=path: dump the final frame on exit (live-server
     * smoke runs under TORIRS_MAX_FRAMES + SDL dummy driver). */
    if( getenv("TORIRS_EXIT_BMP") )
    {
        /* TORIRS_SIM_HOVER=x,y: park the pointer there for a few real
         * interact frames FIRST, so both the dumps below and the BMP capture
         * hover-dependent chrome (IF1 overlayer tooltips, over-colour swaps,
         * CS2 onmouserepeat tooltip layers) instead of whatever the last
         * main-loop event left behind. */
        if( getenv("TORIRS_SIM_HOVER") )
        {
            struct LibToriRS_Input hov_storage;
            struct LibToriRS_Input* hov_input = LibToriRS_Input_Init(&hov_storage, 0);
            char* hov_sep = NULL;
            int hov_x = (int)strtol(getenv("TORIRS_SIM_HOVER"), &hov_sep, 0);
            int hov_y = hov_sep && *hov_sep == ',' ? (int)strtol(hov_sep + 1, NULL, 0) : 0;
            /*
             * These frames CONTINUE the loop's clock; they do not restart it.
             *
             * `now_ms` is the clock the session is judged against, and it is
             * the one App_RunOnce hands NetLinkWatch_Step. The four frames
             * used to be stamped 20/40/60/80 -- absolute, from zero -- so
             * after a run of any length the clock jumped BACKWARDS by the
             * whole session, `now_ms - last_recv_ms` wrapped unsigned, and
             * the watch read the wrap as fifteen silent seconds. It then tore
             * the session down: "Connection lost / Please wait - attempting
             * to reestablish" across the viewport, and with it the local
             * player, every npc and every minimap dot. Four frames of parked
             * pointer are not supposed to cost a session, and every shot that
             * asked for a hover paid for one -- which is what left the tile
             * indicator's own headline photograph with no player to mark.
             */
            uint64_t const hov_base_ms = FrameClockSerial_LastFrameMs(&host->app.frame_clock.serial);
            for( int t = 0; t < 4; t++ )
            {
                uint64_t const hov_ms = hov_base_ms + (uint64_t)(t + 1) * 20;
                LibToriRS_Input_Begin(hov_input, hov_ms);
                LibToriRS_Input_PushMouseMove(hov_input, hov_x, hov_y);
                LibToriRS_Input_End(hov_input);
                (void)App_RunOnce(&host->app, hov_ms, hov_input);
                /*
                 * Unconditionally, and not on App_RunOnce's redraw answer:
                 * the world PICK is armed inside App_Render, so the parked
                 * pointer only reaches the pickset and world_hover_tile_x/z
                 * by rendering. Without this the pointer moved and nothing
                 * re-picked, and hover-tile consumers kept answering the tile
                 * the last main-loop event left -- on the CS1 lane that was
                 * the login click, a tile the ~varrock teleport had since put
                 * under a roof. A frame that reports no redraw has still
                 * moved the pointer, so the redraw flag is the wrong question
                 * for these four.
                 */

                /*
                 * Why rendering is the fix and not a nicety: App_RunOnce only
                 * latches the mouse point. The scene pick runs inside
                 * App_Render -- a hittest as each visible model projects -- and
                 * app_world_pick_finish writes world_hover_tile from it, so the
                 * hover tile any overlay reads is the LAST RENDER'S. Four
                 * logic-only frames moved the pointer and left the pick where
                 * the main loop's final frame had put it: on CS2 the mouse had
                 * never been in the viewport, so hover_tile() answered nothing
                 * and the indicator drew no marker; on the live CS1 lane the
                 * pointer had last been at the login click, so the marker sat
                 * on a roof a hundred pixels from where the drive asked. Both
                 * pictures read as a plugin that draws in the wrong place
                 * rather than a drive that never delivered the hover.
                 */
                MainSim_RenderFrame(host, &host->app);
            }
            TORIRS_LOG(
                "sim_hover: parked at %d,%d hover_com_id=%d\n", hov_x, hov_y, host->app.interact.published_hover_com_id);
        }
        /* Post-mount snapshot: unlike the boot-time TORIRS_DUMP_TREE (which
         * runs before any server IF_OPENSUB lands), this dumps after the
         * frame loop so server-driven interface mounts are visible. */
        if( getenv("TORIRS_TRACE_NATIVE_UI") && host->app.plugins )
            for( int i = 0; i < PluginHost_Count(host->app.plugins); ++i )
                TORIRS_REPORT(
                    "PLUGIN_STATE id=%s enabled=%d running=%d error=%d\n",
                    PluginHost_Name(host->app.plugins, i),
                    PluginHost_IsEnabled(host->app.plugins, i),
                    PluginHost_IsRunning(host->app.plugins, i),
                    PluginHost_Error(host->app.plugins, i) != NULL);
        /* The local player's whole tiles and the plugin world-object counts,
         * for the tile-marker and loot-beam rules: a marker or a beam is
         * judged against what the engine holds, not only against its pixels. */
        if( getenv("TORIRS_TRACE_NATIVE_UI") )
        {
            int true_x, true_z, level, dest_x, dest_z, flag_x, flag_z, draw_x, draw_z;
            int in_use, active, built;
            if( App_LocalPlayerTiles(
                    &host->app,
                    &true_x,
                    &true_z,
                    &level,
                    &dest_x,
                    &dest_z,
                    &flag_x,
                    &flag_z,
                    &draw_x,
                    &draw_z) )
                TORIRS_REPORT(
                    "NATIVE_PLAYER true=%d,%d,%d dest=%d,%d flag=%d,%d draw=%d,%d\n",
                    true_x,
                    true_z,
                    level,
                    dest_x,
                    dest_z,
                    flag_x,
                    flag_z,
                    draw_x,
                    draw_z);
            App_PluginObjectCounts(&host->app, &in_use, &active, &built);
            TORIRS_REPORT(
                "PLUGIN_SCENE_OBJECTS in_use=%d active=%d built=%d\n", in_use, active, built);
            App_TraceWorldEntities(&host->app);
        }
        if( getenv("TORIRS_DUMP_TREE_EXIT") && host->app.tree )
            MainDump_Tree(&host->app, host->cfg.viewer.interface_id);
        if( getenv("TORIRS_DUMP_ROOTS") && host->app.tree )
            MainDump_Roots(&host->app);
        if( getenv("TORIRS_DUMP_HOOKS_EXIT") && host->app.tree )
            MainDump_Hooks(&host->app);
        /* Post-network emit dump: the actual draw list for the last frame,
         * to find what paints over the world viewport (0,0..723,503). */
        /* TORIRS_DUMP_BOUNDS=<group>: post-net resolved geometry for one
         * interface. MainDump_Tree deliberately prints no box for RS_LAYERs (it
         * stays byte-comparable with the reference widgetTreeDump), and
         * TORIRS_DUMP_LAYOUT runs at boot before anything is mounted — so
         * this is the only view of a mounted container's resolved box, its
         * size modes, and its scroll extents. A layer whose box is taller
         * than the cache says is why its children escape the clip. */
        if( getenv("TORIRS_DUMP_BOUNDS") && host->app.tree )
        {
            if( getenv("TORIRS_TRACE_NATIVE_UI") )
                TORIRS_REPORT("NATIVE_ROOT id=%d\n", RS_BootState_InterfaceId(&host->app.boot));
            char const* filter = getenv("TORIRS_DUMP_BOUNDS");
            int want = strcmp(filter, "all") == 0 ? -1 : (int)strtol(filter, NULL, 0);
            /* tree-walk-exempt: teardown */
            for( uint32_t i = 0; i < host->app.tree->component_count; i++ )
            {
                struct UITreeComponent const* c = &host->app.tree->components[i];
                if( c->freed || (want >= 0 && ((c->component_id >> 16) & 0xFFFF) != want) )
                    continue;
                /* TORIRS_REPORT, not TORIRS_LOG: the lever is the env var,
                 * and the optimised build is the one the geometry question is
                 * asked of. */
                TORIRS_REPORT(
                    "BOUNDS com=0x%08x (%d|%d) type=%d graphic=%d hidden=%d "
                    "abs=%d,%d %dx%d "
                    "wh=%d,%d modes=w%d,h%d,x%d,y%d scroll=%dx%d off=%d,%d\n",
                    (unsigned)c->component_id,
                    (c->component_id >> 16) & 0xFFFF,
                    c->component_id & 0xFFFF,
                    (int)c->type,
                    /* Which sprite a graphic node resolved to. A settings
                     * slider bobble is 2860 when green and 4894 when grey, and
                     * that pair is the only way to tell the two apart from
                     * outside the renderer. */
                    c->type == UIELEM_RS_GRAPHIC ? UITreeSceneBridge_SpriteCacheIdForScene(
                                                       &host->app.bridge, c->u.rs_graphic.scene_id)
                                                 : -1,
                    MainDump_NodeHidden(host->app.tree, (int32_t)i),
                    c->position.abs_x,
                    c->position.abs_y,
                    c->position.abs_w,
                    c->position.abs_h,
                    c->position.width,
                    c->position.height,
                    (int)c->position.width_mode,
                    (int)c->position.height_mode,
                    (int)c->position.x_mode,
                    (int)c->position.y_mode,
                    c->type == UIELEM_RS_LAYER ? c->u.rs_layer.scroll_width : -1,
                    c->type == UIELEM_RS_LAYER ? c->u.rs_layer.scroll_height : -1,
                    c->scroll_x,
                    c->scroll_y);
                /* The plugin anchor this node carries, so a capture rule can
                 * assert "the camera REPLACES the report button" instead of
                 * inferring it from paint bits. 0:-1 when none. */
                int32_t anchor_target = -1;
                enum UITreeWidgetRelation const anchor_relation =
                    UITree_WidgetAnchorAt(host->app.tree, (int32_t)i, &anchor_target);
                if( getenv("TORIRS_TRACE_NATIVE_UI") )
                    TORIRS_REPORT(
                        "NATIVE_UI node=%u incarnation=%" PRIu64 " parent=%d com=%d "
                        "type=%s hidden=%d native_paint=%d native_input=%d native_hide=%u slot=%u "
                        "member=%u role=%u "
                        "box=%d,%d,%d,%d cs1_scripts=%d active=%d anchor=%d:%d plugin_hidden=%d\n",
                        i,
                        c->incarnation,
                        c->parent,
                        c->component_id,
                        UITree_ComponentTypeStr(c->type),
                        MainDump_NodeHidden(host->app.tree, (int32_t)i),
                        UITree_NodeNativeVisible(
                            host->app.tree, &host->app.ui_host, (int32_t)i, host->app.interact.published_hover_com_id),
                        UITree_NodeNativeInputPresent(host->app.tree, &host->app.ui_host, (int32_t)i),
                        c->native_hide,
                        c->slot_tag,
                        c->frame_member_plus1,
                        c->role_id,
                        c->position.abs_x,
                        c->position.abs_y,
                        c->position.abs_w,
                        c->position.abs_h,
                        c->behavior.scripts_count,
                        c->cs1_active,
                        (int)anchor_relation,
                        anchor_target,
                        (int)c->widget_hidden);
                /* Every widget a plugin OWNS, by the key it created it under:
                 * a text's length and hash, so a caption's content can be
                 * checked; an image's scene id, so its draw command can be
                 * found in the EMIT_EXIT list; and whether it is hidden, so a
                 * plate the plugin put away is not read as one it drew. */
                if( getenv("TORIRS_TRACE_NATIVE_UI") && c->plugin_owner &&
                    c->type == UIELEM_RS_TEXT )
                {
                    char const* text = c->u.rs_text.text ? c->u.rs_text.text : "";
                    uint64_t hash = UITree_NodeTextHash(host->app.tree, (int32_t)i);
                    TORIRS_REPORT(
                        "OWNED_WIDGET owner=%" PRIu64
                        " key=%s node=%u box=%d,%d,%d,%d len=%zu hash=%016" PRIx64 " hidden=%d\n",
                        c->plugin_owner,
                        c->plugin_key ? c->plugin_key : "",
                        i,
                        c->position.abs_x,
                        c->position.abs_y,
                        c->position.abs_w,
                        c->position.abs_h,
                        strlen(text),
                        hash,
                        MainDump_NodeHidden(host->app.tree, (int32_t)i));
                }
                else if( getenv("TORIRS_TRACE_NATIVE_UI") && c->plugin_owner )
                {
                    TORIRS_REPORT(
                        "OWNED_WIDGET owner=%" PRIu64
                        " key=%s node=%u box=%d,%d,%d,%d type=%s scene=%d hidden=%d\n",
                        c->plugin_owner,
                        c->plugin_key ? c->plugin_key : "",
                        i,
                        c->position.abs_x,
                        c->position.abs_y,
                        c->position.abs_w,
                        c->position.abs_h,
                        UITree_ComponentTypeStr(c->type),
                        c->type == UIELEM_RS_GRAPHIC ? c->u.rs_graphic.scene_id : -1,
                        MainDump_NodeHidden(host->app.tree, (int32_t)i));
                }
                if( getenv("TORIRS_TRACE_NATIVE_UI") && c->type == UIELEM_RS_TEXT &&
                    c->u.rs_text.input )
                {
                    char const* text = c->u.rs_text.text ? c->u.rs_text.text : "";
                    uint64_t hash = UITree_NodeTextHash(host->app.tree, (int32_t)i);
                    TORIRS_REPORT(
                        "NATIVE_INPUT parent=%d com=%d focused=%d len=%zu hash=%016" PRIx64 "\n",
                        c->parent >= 0 ? host->app.tree->components[c->parent].component_id : -1,
                        c->component_id,
                        UITree_InputFocusId(host->app.tree) == c->component_id,
                        strlen(text),
                        hash);
                }
            }
            /* Every semantic role that resolves, and the box of the node it
             * resolves to: the lane's own surface a plugin dressed by role
             * (the chat backing, the chat bar) is found the way the plugin
             * found it, not by a cache id that differs per toplevel. */
            for( int ri = 0; getenv("TORIRS_TRACE_NATIVE_UI") && ri < host->app.ui_roles.count; ri++ )
            {
                int32_t const node = UITree_RoleNode(host->app.tree, &host->app.ui_roles, (uint16_t)(ri + 1));
                struct UITreeComponent const* c;
                if( node < 0 )
                    continue;
                c = &host->app.tree->components[node];
                TORIRS_REPORT(
                    "ROLE_WIDGET role=%s node=%d com=0x%08x box=%d,%d,%d,%d hidden=%d\n",
                    host->app.ui_roles.entries[ri].name,
                    (int)node,
                    (unsigned)c->component_id,
                    c->position.abs_x,
                    c->position.abs_y,
                    c->position.abs_w,
                    c->position.abs_h,
                    MainDump_NodeHidden(host->app.tree, node));
            }
        }

        if( getenv("TORIRS_TRACE_NATIVE_UI") )
            TORIRS_REPORT(
                "NATIVE_CHAT_MODES public=%d private=%d trade=%d\n",
                host->app.slots.chat_filter_mode[RS_UI_CHAT_FILTER_PUBLIC],
                host->app.slots.chat_filter_mode[RS_UI_CHAT_FILTER_PRIVATE],
                host->app.slots.chat_filter_mode[RS_UI_CHAT_FILTER_TRADE]);

        /* The cache's highlight groups as the engine recorded them: one line
         * per live group (colour set and flags non-zero) with the members the
         * scripts named for it. Independent of what any plugin then drew. */
        if( getenv("TORIRS_TRACE_NATIVE_UI") )
        {
            struct RS_HighlightState const* hl = &host->app.host.highlight;
            for( int kind = 0; kind < RS_HIGHLIGHT_KIND_COUNT; kind++ )
                for( int group = 0; group < RS_HIGHLIGHT_GROUP_MAX; group++ )
                {
                    struct RS_HighlightStyle const* style = &hl->style[kind][group];
                    int members = 0;
                    if( style->colour < 0 || style->flags == 0 )
                        continue;
                    for( int i = 0; i < hl->member_count[kind]; i++ )
                        members += hl->member[kind][i].group == group;
                    for( int i = 0; i < hl->named_count; i++ )
                        members += hl->named[i].kind == kind && hl->named[i].group == group;
                    TORIRS_REPORT(
                        "NATIVE_HIGHLIGHT kind=%d group=%d colour=%06x outline=%d opacity=%d "
                        "flags=%d members=%d\n",
                        kind,
                        group,
                        style->colour & 0xffffff,
                        style->outline_width,
                        style->opacity,
                        style->flags,
                        members);
                }
        }

        /* The plugin window's active page as the host holds it: which plugin
         * and face is up, and every model widget with its current selection.
         * Independent of the chrome executor that painted it. Beside it, the
         * two device options the Client Settings page writes, read from the
         * CS2 host's option table rather than from the page. */
        if( getenv("TORIRS_TRACE_NATIVE_UI") && host->app.plugins )
        {
            int const active = PluginHost_PanelActive(host->app.plugins);
            uint32_t const generation = PluginHost_PanelSelectionGeneration(host->app.plugins);
            int const count =
                active >= 0 ? PluginHost_PanelWidgetCount(host->app.plugins, generation) : 0;
            TORIRS_REPORT(
                "PLUGIN_PANEL visible=%d plugin=%s view=%d generation=%u widgets=%d\n",
                host->app.plugin_win->visible,
                active >= 0 ? PluginHost_Name(host->app.plugins, active) : "-",
                PluginHost_PanelView(host->app.plugins),
                generation,
                count);
            for( int i = 0; i < count; i++ )
            {
                struct ToriRS_PanelWidget const* w =
                    PluginHost_PanelWidgetAt(host->app.plugins, generation, i);
                if( !w )
                    continue;
                TORIRS_REPORT(
                    "PLUGIN_PANEL_WIDGET index=%d kind=%d id=%s label=%s selected=%d value=%s "
                    "text=%s\n",
                    i,
                    w->kind,
                    w->id,
                    w->label,
                    w->selected,
                    w->structured_select ? w->selected_value : "",
                    w->text);
            }
            /* Custom rows draw through the plugin's own on_ui_draw into a
             * region the executor allotted; the region is the only native
             * record of where that painting landed. */
            for( int i = 0; i < host->app.plugin_win->row_count; i++ )
            {
                struct PluginPanelRow const* row = &host->app.plugin_win->rows[i];
                if( row->widget_kind != TORIRS_PANEL_WIDGET_CUSTOM || !row->custom_layout_valid )
                    continue;
                TORIRS_REPORT(
                    "PLUGIN_PANEL_CUSTOM id=%s region=%d,%d,%d,%d\n",
                    row->widget_id,
                    row->custom_region.x,
                    row->custom_region.y,
                    row->custom_region.w,
                    row->custom_region.h);
            }
            /* The client's own stat table, as the server has stated it: a
             * skill with last_seen 0 has no reading yet (the plugin API says
             * so too), which is what separates the login burst from a gain. */
            for( int i = 0; i < RS_PLAYER_STATS_SKILL_COUNT; i++ )
                TORIRS_REPORT(
                    "NATIVE_SKILL index=%d base=%d current=%d xp=%d stated=%d\n",
                    i,
                    host->app.stats.base_level[i],
                    host->app.stats.current_level[i],
                    host->app.stats.xp[i],
                    host->app.stats.last_seen_level[i]);
            TORIRS_REPORT(
                "NATIVE_DEVICE_OPTION ui_scale=%d ui_scale_mode=%d\n",
                RS_CS2Host_GetOption(&host->app.host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE),
                RS_CS2Host_GetOption(
                    &host->app.host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE_MODE));
        }

        /* TORIRS_DUMP_EMIT_EXIT: post-net draw list (the boot-time
         * TORIRS_DUMP_EMIT fires before any server interface has mounted, so
         * it never shows sub-interface content). Value selects the filter:
         *   "cover"        -> only viewport-covering rects (the original
         *                     use: finding an interface painted over the world)
         *   <group id>     -> only that interface group's components
         *   anything else  -> every command
         * The clip is included because a drawable overflowing its container is
         * a clip bug, and the clip is the only way to tell which. */
        {
            char const* emit_filter = getenv("TORIRS_DUMP_EMIT_EXIT");
            int filter_group = -1;
            int cover_only = 0;
            if( emit_filter )
            {
                if( strcmp(emit_filter, "cover") == 0 )
                    cover_only = 1;
                else if( emit_filter[0] >= '1' && emit_filter[0] <= '9' )
                    filter_group = (int)strtol(emit_filter, NULL, 0);
            }
            for( int i = 0; emit_filter && i < host->app.emit.count; i++ )
            {
                struct UITreeEmitDesc* d = &host->app.emit.cmds[i];
                int group = (d->component_id >> 16) & 0xFFFF;
                if( cover_only && !(d->w >= 300 && d->h >= 200 && d->x < 480) )
                    continue;
                if( filter_group >= 0 && group != filter_group )
                    continue;
                /* The model pose rides at the END of the line: the parity
                 * parser (cs2dom's emit_parity.js) matches an unanchored
                 * prefix, so trailing fields are additive. A pixel diff on a
                 * model widget is unexplainable without the angles. */
                TORIRS_REPORT(
                    "EMIT_EXIT[%d] kind=%d com=0x%08x (%d|%d) x=%d y=%d w=%d h=%d scene=%d "
                    "model=%d "
                    "color=0x%06x filled=%d trans=%d tiled=%d clip=%d,%d %dx%d "
                    "mzoom=%d mxan=%d myan=%d mzan=%d mox=%d moy=%d\n",
                    i,
                    (int)d->kind,
                    d->component_id,
                    group,
                    d->component_id & 0xFFFF,
                    d->x,
                    d->y,
                    d->w,
                    d->h,
                    d->scene_id,
                    d->model_id,
                    d->color,
                    d->filled,
                    d->trans,
                    d->tiled,
                    d->clip.x,
                    d->clip.y,
                    d->clip.w,
                    d->clip.h,
                    d->model_zoom,
                    d->model_xan,
                    d->model_yan,
                    d->model_zan,
                    d->model_x_offset,
                    d->model_y_offset);
            }
        }
        if( torirs_env_net_debug() && host->app.tree )
        {
            for( int t = 0; t < 14; t++ )
                TORIRS_LOG(
                    "exit: tab %d overlay=%d owner=%d\n",
                    t,
                    host->app.slots.side_overlay_id[t],
                    host->app.slots.side_owner_index[t]);
            /* tree-walk-exempt: teardown */
            for( uint32_t i = 0; i < host->app.tree->component_count; i++ )
            {
                struct UITreeComponent const* c = &host->app.tree->components[i];
                if( c->type == UIELEM_BUILTIN_TAB_ICONS )
                    TORIRS_LOG(
                        "exit: tab_icon idx=%u tab=%d freed=%d hide=%d scene=%d x=%d y=%d\n",
                        i,
                        c->u.tab_icon.tabno,
                        (int)c->freed,
                        (int)c->behavior.hide,
                        c->u.tab_icon.scene_id,
                        c->position.abs_x,
                        c->position.abs_y);
            }
            for( int t = 0; t < 14; t++ )
                TORIRS_LOG(
                    "exit: tabgate %d enabled=%d flash_hidden=%d flash_tab=%d\n",
                    t,
                    RS_UISlots_TabEnabled(&host->app.slots, t),
                    RS_UISlots_TabFlashHidden(
                        &host->app.slots, t, FrameClockSerial_LogicCycle(&host->app.frame_clock.serial)),
                    host->app.slots.flash_tab);
            for( int f = 0; f < 6; f++ )
                TORIRS_LOG(
                    "exit: scene_font %d has=%d\n", f, (int)ToriDraw_SceneFontHas(host->app.scene, f));
            TORIRS_LOG("exit: hover_com_id=%d\n", host->app.interact.published_hover_com_id);
            TORIRS_LOG(
                "exit: minimap_view valid=%d box=%d,%d %dx%d yaw=%d\n",
                (int)host->app.minimap.valid,
                host->app.minimap.x,
                host->app.minimap.y,
                host->app.minimap.w,
                host->app.minimap.h,
                MinimapView_Yaw(&host->app.minimap));
            /* TORIRS_DUMP_COM=id: dump every live node carrying that
             * component id (duplicate-id / ApplyText-target debugging). */
            if( getenv("TORIRS_DUMP_COM") )
            {
                int want = atoi(getenv("TORIRS_DUMP_COM"));
                /* tree-walk-exempt: teardown */
                for( uint32_t i = 0; i < host->app.tree->component_count; i++ )
                {
                    struct UITreeComponent const* c = &host->app.tree->components[i];
                    if( c->component_id != want )
                        continue;
                    TORIRS_LOG(
                        "exit: com=%d idx=%u type=%d freed=%d hide=%d text='%s' "
                        "abs=%d,%d wh=%dx%d font=%d color=0x%x "
                        "textalign=%d,%d lineheight=%d parent=%d\n",
                        want,
                        i,
                        (int)c->type,
                        (int)c->freed,
                        (int)c->behavior.hide,
                        c->type == UIELEM_RS_TEXT && c->u.rs_text.text ? c->u.rs_text.text : "",
                        c->position.abs_x,
                        c->position.abs_y,
                        c->position.abs_w,
                        c->position.abs_h,
                        c->type == UIELEM_RS_TEXT ? c->u.rs_text.font_id : -1,
                        c->type == UIELEM_RS_TEXT ? c->u.rs_text.color : 0,
                        c->type == UIELEM_RS_TEXT ? c->u.rs_text.center : -1,
                        c->type == UIELEM_RS_TEXT ? c->u.rs_text.y_align : -1,
                        c->type == UIELEM_RS_TEXT ? c->u.rs_text.line_height : -1,
                        c->parent);
                }
            }
        }
        int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
        assert(pixels);
        App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        if( getenv("TORIRS_TRACE_NATIVE_UI") && host->app.tree )
            for( int i = 0; i < RS_OVERLAY_MAX; ++i )
            {
                struct RS_Overlay const* overlay = RS_OverlayGet(&host->app.host.overlay, i);
                if( !overlay || overlay->anchor != RS_OVERLAY_ANCHOR_STATIC ||
                    overlay->static_type != RS_OVERLAY_TYPE_COORD || overlay->slot != 0 )
                    continue;
                int root = UITree_FindByComponentId(host->app.tree, overlay->component_id);
                if( root < 0 )
                    continue;
                int emitted = 0;
                for( int j = 0; j < host->app.emit.count; ++j )
                {
                    int node = host->app.emit.cmds[j].node_index, guard = 0;
                    while( node >= 0 && (uint32_t)node < host->app.tree->component_count &&
                           guard++ < (int)host->app.tree->component_count )
                    {
                        if( node == root )
                        {
                            ++emitted;
                            break;
                        }
                        node = host->app.tree->components[node].parent;
                    }
                }
                struct UITreeComponent const* c = &host->app.tree->components[root];
                int captions = 0, hidden_captions = 0, caption_emits = 0, buttons = 0,
                    live_buttons = 0;
                for( int child = c->first_child; child >= 0;
                     child = host->app.tree->components[child].next_sibling )
                {
                    struct UITreeComponent const* item = &host->app.tree->components[child];
                    if( item->type == UIELEM_RS_TEXT && item->position.width_mode == 1 &&
                        item->position.width == 108 )
                    {
                        ++captions;
                        hidden_captions += item->widget_hidden != 0;
                        int painted = 0;
                        for( int j = 0; j < host->app.emit.count; ++j )
                            if( host->app.emit.cmds[j].node_index == child )
                            {
                                ++caption_emits;
                                ++painted;
                            }
                        char const* text = item->u.rs_text.text ? item->u.rs_text.text : "";
                        uint64_t hash = UINT64_C(14695981039346656037);
                        for( unsigned char const* p = (unsigned char const*)text; *p; ++p )
                            hash = (hash ^ *p) * UINT64_C(1099511628211);
                        TORIRS_REPORT(
                            "NATIVE_GROUND_CAPTION root=%d node=%d painted=%d box=%d,%d,%d,%d "
                            "color=%06x len=%zu hash=%016" PRIx64 "\n",
                            root,
                            child,
                            painted,
                            item->position.abs_x,
                            item->position.abs_y,
                            item->position.abs_w,
                            item->position.abs_h,
                            item->u.rs_text.color & 0xffffffu,
                            strlen(text),
                            hash);
                    }
                    bool has_op = false;
                    if( item->menu_options )
                        for( int op = 0; op < UITREE_MENU_OPTION_SLOTS; ++op )
                            has_op |= item->menu_options->ops[op].len != 0;
                    if( has_op )
                    {
                        ++buttons;
                        bool live = UITree_NodeNativeInputPresent(host->app.tree, &host->app.ui_host, child);
                        live_buttons += live;
                        TORIRS_REPORT(
                            "NATIVE_GROUND_CONTROL root=%d node=%d live=%d box=%d,%d,%d,%d\n",
                            root,
                            child,
                            live,
                            item->position.abs_x,
                            item->position.abs_y,
                            item->position.abs_w,
                            item->position.abs_h);
                    }
                }
                TORIRS_REPORT(
                    "NATIVE_GROUND_OVERLAY root=%d widget_hide=%d native_hide=%d emitted=%d "
                    "coord=%d captions=%d hidden_captions=%d caption_emits=%d buttons=%d "
                    "live_buttons=%d\n",
                    root,
                    c->widget_hidden,
                    c->native_hide,
                    emitted,
                    overlay->coord,
                    captions,
                    hidden_captions,
                    caption_emits,
                    buttons,
                    live_buttons);
            }
        if( getenv("TORIRS_TRACE_NATIVE_UI") )
            for( int i = 0; i < host->app.overlays.world_count; ++i )
            {
                struct UITreeEntityOverlay const* entry = &host->app.overlays.world[i];
                if( entry->kind != UITREE_ENTITY_OVERLAY_TEXT )
                    continue;
                uint64_t hash = UINT64_C(14695981039346656037);
                for( unsigned char const* p = (unsigned char const*)entry->text; *p; ++p )
                    hash = (hash ^ *p) * UINT64_C(1099511628211);
                TORIRS_REPORT(
                    "OVERLAY_TEXT x=%d y=%d color=%06x len=%zu hash=%016" PRIx64 "\n",
                    entry->x,
                    entry->y,
                    entry->color & 0xffffffu,
                    strlen(entry->text),
                    hash);
            }
        /*
         * WHO OWNS THE CHAT REGION IN THE PICTURE THAT WAS JUST TAKEN.
         *
         * Unconditional, and beside the BMP write rather than behind a trace
         * flag, because it answers a question every capture of a chat-speaking
         * plugin depends on and no capture could answer: the message log --
         * and therefore every `Porcelain_Notify` line, every `mes`, every
         * game message a plugin can produce -- is SUPPRESSED whenever an
         * interface is mounted in the chat region. Not covered: not drawn at
         * all. @see RS_UISlots_ChatRegionIface, and drawChat's `if
         * (chatInterfaceId !== -1) ... else if (tutComId !== -1)` that it
         * mirrors.
         *
         * Without this line a plugin that said nothing and a plugin whose line
         * had nowhere to go are the SAME PICTURE, and that is not a theory:
         * thirty-seven of the forty-seven live captures taken on this
         * lane's own 2004 frame were photographed with a server modal owning
         * the region, and nothing in the harness could say so -- the state was
         * found by a person cropping one of them by hand. A log line costs
         * nothing and every capture already keeps its log.
         *
         * `iface` is what the region shows: the IF_OPENCHAT dialogue if one is
         * mounted, otherwise the tutorial-progress component, otherwise -1 for
         * the message log itself. The two ids are printed alongside so the
         * reader knows WHICH of the two owns it without a table.
         */
        TORIRS_REPORT(
            "CHAT_REGION iface=%d chat_com=%d tut_com=%d log_visible=%d\n",
            RS_UISlots_ChatRegionIface(&host->app.slots),
            host->app.slots.chat_com_id,
            host->app.slots.tut_com_id,
            RS_UISlots_ChatRegionIface(&host->app.slots) == -1);
        bmp_write_file(
            getenv("TORIRS_EXIT_BMP"), pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        TORIRS_LOG("wrote %s\n", getenv("TORIRS_EXIT_BMP"));
        ToriMem_Free(ToriMem_Process(), pixels);
    }

    if( host->cmd_replay )
    {
        fclose(host->cmd_replay);
        /* TORIRS_REPLAY_BMP=path: dump the final replayed frame for golden
         * comparison against the recorded session. */
        if( getenv("TORIRS_REPLAY_BMP") )
        {
            int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
            assert(pixels);
            App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            bmp_write_file(
                getenv("TORIRS_REPLAY_BMP"), pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            TORIRS_LOG("wrote %s\n", getenv("TORIRS_REPLAY_BMP"));
            ToriMem_Free(ToriMem_Process(), pixels);
        }
    }
    CmdBus_RecordClose(&host->bus);

    /* Where a replay stood at exit: what --replay-at under TORIRS_MAX_FRAMES
     * is read for. */
    if( host->sock && NetTransport_IsReplay(host->sock) )
    {
        struct NetTransportReplayStatus st;

        NetTransport_ReplayGetStatus(host->sock, &st);
        TORIRS_REPORT("replay: at exit %s, tick %d of %d, clock %.1f s, held %d, seeking %d, "
                      "%llu server ticks executed\n",
                      st.phase, st.tick, st.tick_count, (double)st.clock_ms / 1000.0, st.held,
                      st.seeking, (unsigned long long)RS_ServerTick_Serial(&host->app.server_tick));
    }
    NetTransport_Free(host->sock);
    ReplayNpcTypes_Free(host->rsprox_replay.npc_types);
    host->rsprox_replay.npc_types = NULL;
    /*
     * The audio ledger, and the leak check the retained API makes possible.
     *
     * `assets_live` at exit is how many clips the backend still holds. A
     * session that played sounds ends with a few, because the scene keeps them
     * until it is torn down and that happens after this line -- so what this
     * catches is not "> 0" but a count that keeps *climbing* across a run, which
     * is the signature of ids being reloaded rather than reused. Everything else
     * here is the one place to see whether the mixer was starved, saturated or
     * muted.
     */
    if( ToriRS_AudioTraceEnabled() )
    {
        struct PlatformAudioStats stats = PlatformAudio_Stats(host->audio);
        TORIRS_ERR(
            "audio: %d commands, %d voices started (%d stolen, %d rejected), "
            "%d frames played, stream %d dropped / %d starved, %d assets still live\n",
            stats.commands,
            stats.voices_started,
            stats.voices_stolen,
            stats.voices_rejected,
            stats.frames_played,
            stats.stream_dropped_frames,
            stats.stream_starved_frames,
            stats.assets_live);
        TORIRS_LOG(
            "audio: bus gains effects/music/area %d/%d/%d\n",
            stats.bus_volume[TORIRS_AUDIO_BUS_EFFECTS],
            stats.bus_volume[TORIRS_AUDIO_BUS_MUSIC],
            stats.bus_volume[TORIRS_AUDIO_BUS_AREA]);
        /* "callbacks" is wrong on a lane whose schedule is fed from the frame
         * loop, where the count is Updates. The device period is the tell:
         * only a callback lane has one. */
        TORIRS_LOG(
            "audio: %d %s, %d underruns, period %.2f ms, "
            "interval %.2f/%.2f/%.2f ms, jitter peak %.2f ms, render peak %.2f ms\n",
            stats.updates,
            stats.callback_period_ms > 0.0 ? "callbacks" : "updates",
            stats.underruns,
            stats.callback_period_ms,
            stats.update_interval_min_ms,
            stats.update_interval_mean_ms,
            stats.update_interval_max_ms,
            stats.callback_jitter_max_ms,
            stats.render_max_ms);
        TORIRS_LOG(
            "audio: %s %d/%.1f/%d frames (now %d), capture dropped %d frames\n",
            stats.callback_period_ms > 0.0 ? "stream ring" : "schedule depth",
            stats.queue_min_frames,
            stats.queue_mean_frames,
            stats.queue_max_frames,
            stats.queue_current_frames,
            stats.capture_dropped_frames);
    }
    PlatformAudio_Free(host->audio);
    /*
     * The music player still holds the exclusion the backend handed it -- a
     * pointer into the backend just freed, mutex and all -- and App_Shutdown
     * (MainTeardown_Shutdown, after this) frees the player under it. With the device
     * closed there is no callback thread left to exclude, so the empty
     * exclusion (a no-op, torirs_audio.h) is the true one now. Locking the
     * destroyed mutex instead waited forever on Android's libc: every exit
     * hung in ToriRS_Music_Free, and a renderer restart's nativeStop with it
     * (an ANR on the phone, 2026-11-17).
     */
    {
        struct ToriRS_AudioExclusion const none = { 0 };
        ToriRS_Music_SetExclusion(&host->app.audio.music, none);
    }
    host->audio = NULL;
    MainRenderer_Stop(host);
    PlatformWindow_Free(host->platform);
}

