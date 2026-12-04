#include "telemetry/telemetry.h"
#include "main/main_internal.h"


/* Boot is fully async (App_RunOnce pumps it; App_Render shows a loading
 * bar). The headless harness/debug paths below inspect the freshly built
 * tree synchronously, so pump the boot to completion for them; the plain
 * interactive run skips this and renders the loading state instead. */
static void
probe_boot_wait(struct MainHost* host)
{
    assert(host);
    if( host->args.write_bmp || host->cfg.viewer.preview_bmp || ToriTelemetry_DebugEnv("TORIRS_WORLD_NODE_DEBUG") ||
        getenv("TORIRS_SIM_CLICK") || getenv("TORIRS_SIM_KEYS") || getenv("TORIRS_SIM_WORLD_KEY") ||
        getenv("TORIRS_SIM_MOUSE_CLICK") || ToriTelemetry_DumpEnv("TORIRS_DUMP_EMIT") ||
        ToriTelemetry_DumpEnv("TORIRS_DUMP_TREE") || getenv("TORIRS_WORLD_BMP") || ToriTelemetry_DumpEnv("TORIRS_DUMP_ROLES") ||
        ToriTelemetry_DumpEnv("TORIRS_DUMP_CLIENTCODES") || getenv("TORIRS_CMD_REPLAY") )
        App_BootWait(&host->app);
}

/* TORIRS_WORLD_NODE_DEBUG=1: world viewport node state + root sibling
 * chain (the emit walk draws the chain in order). idx=-1 means the opened
 * interface has no viewport, so the world is intentionally not loaded;
 * client_code=1337 confirms a cache CONTENT_WORLD layer was the source. */
static void
probe_world_node(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DebugEnv("TORIRS_WORLD_NODE_DEBUG") )
    {
        int32_t widx = App_WorldNodeIndex(&host->app);
        TORIRS_LOG("world node idx=%d\n", widx);
        if( widx >= 0 )
        {
            TORIRS_LOG(
                "world node: com=0x%08x client_code=%d type=%d hide=%d trans=%d freed=%d "
                "parent=%d next_sib=%d\n",
                UITree_CompComponentId(host->app.tree, widx),
                UITree_CompClientCode(host->app.tree, widx),
                (int)UITree_CompType(host->app.tree, widx),
                (int)UITree_CompHide(host->app.tree, widx),
                (int)UITree_CompTrans(host->app.tree, widx),
                (int)UITree_CompFreed(host->app.tree, widx),
                UITree_CompParent(host->app.tree, widx),
                UITree_CompNextSibling(host->app.tree, widx));
        }
        TORIRS_LOG("root chain:");
        for( int32_t r = host->app.tree->root_index; r >= 0; r = UITree_CompNextSibling(host->app.tree, r) )
            TORIRS_LOG(" 0x%08x", UITree_CompComponentId(host->app.tree, r));
        TORIRS_LOG("\n");
    }
}

/*
 * TORIRS_PICK_SWEEP="x0,y0,x1,y1[,step]": the world analogue of
 * TORIRS_HOVER_PROBE below. That one measures UI hitboxes; this moves the
 * pointer over a grid and renders once per point so the raster reports what
 * world geometry actually covers each pixel (pair with TORIRS_PICK_DEBUG).
 *
 * This is the only way to ask "is this loc drawn over its own tile" without
 * eyeballing a screenshot: every other diagnostic reports what the BUILD
 * decided, and a loc placed correctly but drawn wrong is indistinguishable
 * from one placed wrong until you compare a loc's pick region against the
 * terrain picks at the same pixels.
 *
 * One render per point, so a 50x40 grid is 2000 frames — start coarse.
 */
static void
probe_pick_sweep(struct MainHost* host)
{
    assert(host);
    if( getenv("TORIRS_PICK_SWEEP") )
    {
        char* ps_sep = NULL;
        char const* ps = getenv("TORIRS_PICK_SWEEP");
        int px0 = (int)strtol(ps, &ps_sep, 0);
        int py0 = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : 0;
        int px1 = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : px0;
        int py1 = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : py0;
        int pstep = ps_sep && *ps_sep == ',' ? (int)strtol(ps_sep + 1, &ps_sep, 0) : 8;
        struct LibToriRS_Input ps_storage;
        struct LibToriRS_Input* ps_input = LibToriRS_Input_Init(&ps_storage, 0);
        uint64_t ps_ms = 1;

        if( pstep < 1 )
            pstep = 1;
        for( int py = py0; py <= py1; py += pstep )
        {
            for( int pxi = px0; pxi <= px1; pxi += pstep )
            {
                TORIRS_LOG("pick_sweep: %d,%d\n", pxi, py);
                LibToriRS_Input_Begin(ps_input, ps_ms);
                LibToriRS_Input_PushMouseMove(ps_input, pxi, py);
                LibToriRS_Input_End(ps_input);
                App_RunOnce(&host->app, ps_ms, ps_input);
                MainSim_RenderFrame(host, &host->app);
                ps_ms += 20;
            }
        }
    }
}

/* TORIRS_HOVER_PROBE="x0,y0,x1,y1[,step]": sweep the rect and print the
 * component id the hover walk resolves at each point (the IF1 overlayer
 * redirect included). Pair with TORIRS_SIM_MOUSE_CLICK to open the tab
 * first — this is how you measure a hitbox instead of eyeballing it. */
static void
probe_hover(struct MainHost* host)
{
    assert(host);
    if( getenv("TORIRS_HOVER_PROBE") && host->app.tree )
    {
        char* hp_sep = NULL;
        char const* hp = getenv("TORIRS_HOVER_PROBE");
        int hx0 = (int)strtol(hp, &hp_sep, 0);
        int hy0 = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : 0;
        int hx1 = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : hx0;
        int hy1 = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : hy0;
        int hstep = hp_sep && *hp_sep == ',' ? (int)strtol(hp_sep + 1, &hp_sep, 0) : 1;
        if( hstep < 1 )
            hstep = 1;
        for( int hy = hy0; hy <= hy1; hy += hstep )
        {
            TORIRS_LOG("hover_probe y=%3d:", hy);
            for( int hx = hx0; hx <= hx1; hx += hstep )
                TORIRS_LOG(
                    " %d",
                    UITree_FindHoveredComponentIdForRegion(
                        host->app.tree,
                        &host->app.ui_host,
                        -1,
                        hx,
                        hy,
                        0,
                        0,
                        UITREE_LAYOUT_ROOT_W,
                        UITREE_LAYOUT_ROOT_H));
            TORIRS_LOG("\n");
        }
    }
}

/* TORIRS_DUMP_OPKEYS=1: print every op-key binding CS2 installed, so a
 * keyboard shortcut that does not fire can be traced to either a missing
 * binding or a missing match. */
static void
probe_dump_opkeys(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_OPKEYS") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t ki = 0; ki < host->app.tree->component_count; ki++ )
        {
            if( UITree_CompFreed(host->app.tree, ki) || !UITree_HasOpKeys(host->app.tree, ki) )
                continue;
            for( int slot = 0; slot < UITREE_OPKEY_SLOTS; slot++ )
            {
                struct UITreeOpKeyBinding binding;
                struct UITreeOpKeyBinding const* b = &binding;
                if( !UITree_OpKeySlot(host->app.tree, ki, slot, &binding) || !b->bound )
                    continue;
                TORIRS_LOG(
                    "OPKEYDUMP com=0x%08x op=%d pairs=%d key0=(mods=%d,code=%d) "
                    "rate=%d/%d ignore_held=%d on_op=%d\n",
                    UITree_CompComponentId(host->app.tree, ki),
                    slot + 1,
                    b->pair_count,
                    b->key_mods[0],
                    b->key_codes[0],
                    b->rate,
                    b->rate_enabled,
                    b->ignore_held,
                    UITree_Hook(host->app.tree, ki, UITREE_HOOK_ON_OP).script_id);
            }
        }
    }
}

/* TORIRS_DUMP_OPS=1: print every node carrying menu option/op strings —
 * verifies cache-config option threading onto the tree. */
static void
probe_dump_ops(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_OPS") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t oi = 0; oi < host->app.tree->component_count; oi++ )
        {
            struct UITreeMenuView view;
            struct UITreeMenuView const* mo = &view;
            if( UITree_CompFreed(host->app.tree, oi) || !UITree_MenuHasOpText(host->app.tree, oi) )
                continue;
            UITree_MenuOptionsView(host->app.tree, oi, &view);
            TORIRS_LOG(
                "OPSDUMP com=0x%08x option=\"%s\" ops=[\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"]\n",
                UITree_CompComponentId(host->app.tree, oi),
                mo->option.text,
                mo->ops[0].text,
                mo->ops[1].text,
                mo->ops[2].text,
                mo->ops[3].text,
                mo->ops[4].text);
        }
    }
}

/*
 * TORIRS_DUMP_ROLES=1: what every declared semantic role resolves to.
 *
 * The one question a screenshot cannot answer about a role: a plugin
 * that offers no verb may be looking at a lane whose profile never named
 * the element, or at a binding that names the wrong node. "declared but
 * unresolved" and "not declared at all" print differently here, because
 * they are different bugs with the same symptom.
 *
 * Also the survey instrument. A role bound on a lane it has not been
 * measured on prints its node and its box, which is how the binding gets
 * checked against what is actually on screen rather than against memory.
 */
static void
probe_dump_roles(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_ROLES") && host->app.tree )
    {
        /*
         * Which interface groups are actually mounted, before the roles
         * themselves.
         *
         * MainDump_Tree walks from the root interface and so shows only what hangs
         * under it; a role bound to `iface(<name>)` resolves against the whole
         * component array. When a binding does not resolve, "that group is not
         * mounted on this lane" and "that group is mounted and the child is
         * wrong" are the two answers, and this is what tells them apart.
         */
        {
            int groups[64];
            int group_count = 0;
            /* tree-walk-exempt: startup option, before the frame loop */
            for( uint32_t gi = 0; gi < host->app.tree->component_count; gi++ )
            {
                int id = UITree_CompComponentId(host->app.tree, gi);
                int group;
                int seen = 0;
                if( UITree_CompFreed(host->app.tree, gi) || id < 0 )
                    continue;
                group = (id >> 16) & 0xffff;
                for( int k = 0; k < group_count; k++ )
                    seen |= groups[k] == group;
                if( !seen && group_count < (int)(sizeof(groups) / sizeof(groups[0])) )
                    groups[group_count++] = group;
            }
            TORIRS_LOG("mounted groups (%d):", group_count);
            for( int k = 0; k < group_count; k++ )
                TORIRS_LOG(" %d", groups[k]);
            TORIRS_LOG("\n");
        }

        TORIRS_LOG("roles: %d declared\n", host->app.ui_roles.count);
        for( int ri = 0; ri < host->app.ui_roles.count; ri++ )
        {
            struct UITreeRoleEntry const* entry = &host->app.ui_roles.entries[ri];
            int32_t node = UITree_RoleNode(host->app.tree, &host->app.ui_roles, (uint16_t)(ri + 1));

            if( node < 0 )
            {
                TORIRS_LOG(
                    "  %-24s UNRESOLVED (%s%d match rungs)\n",
                    entry->name,
                    entry->authored ? "authored + " : "",
                    entry->matcher_count);
                continue;
            }
            int c = node;
            TORIRS_LOG(
                "  %-24s node=%d com=0x%08x type=%d%s%s box=%d,%d %dx%d\n",
                entry->name,
                (int)node,
                UITree_CompComponentId(host->app.tree, c),
                (int)UITree_CompType(host->app.tree, c),
                UITree_CompDynamic(host->app.tree, c) ? " dynamic" : "",
                UITree_CompHide(host->app.tree, c) ? " hidden" : "",
                UITree_CompAbsX(host->app.tree, c),
                UITree_CompAbsY(host->app.tree, c),
                UITree_CompAbsW(host->app.tree, c),
                UITree_CompAbsH(host->app.tree, c));
        }
    }
}

/*
 * TORIRS_DUMP_CLIENTCODES=1: every live node carrying a clientCode.
 *
 * The cache's own semantic tagging, which is where a `clientcode()` rung
 * gets its number from. Reading it off the tree is the point: the code
 * tables in rs_clientcode.h are the CS1 era's, and which of them a given
 * dat2 gameframe actually ships is a fact about that cache.
 */
static void
probe_dump_clientcodes(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_CLIENTCODES") && host->app.tree )
    {
        TORIRS_LOG("clientcodes: %d live\n", host->app.tree->client_code.count);
        for( int32_t si = 0; si < host->app.tree->client_code.count; si++ )
        {
            int32_t idx = host->app.tree->client_code.slots[si];
            int c;
            if( idx < 0 || (uint32_t)idx >= host->app.tree->component_count )
                continue;
            c = idx;
            if( UITree_CompFreed(host->app.tree, c) )
                continue;
            TORIRS_LOG(
                "  code=%-5d node=%d com=0x%08x type=%d box=%d,%d %dx%d\n",
                UITree_CompClientCode(host->app.tree, c),
                (int)idx,
                UITree_CompComponentId(host->app.tree, c),
                (int)UITree_CompType(host->app.tree, c),
                UITree_CompAbsX(host->app.tree, c),
                UITree_CompAbsY(host->app.tree, c),
                UITree_CompAbsW(host->app.tree, c),
                UITree_CompAbsH(host->app.tree, c));
        }
    }
}

/* TORIRS_EMIT_SKIP=<component_id>: drop that component's draw commands from
 * the frame before rasterizing — diffing the two BMPs shows exactly which
 * pixels it owns (or that it is fully overdrawn). */
static void
probe_emit_skip(struct MainHost* host)
{
    assert(host);
    if( getenv("TORIRS_EMIT_SKIP") )
    {
        int skip_com = (int)strtol(getenv("TORIRS_EMIT_SKIP"), NULL, 0);
        int kept = 0;
        for( int i = 0; i < host->app.emit.count; i++ )
        {
            if( host->app.emit.cmds[i].component_id == skip_com )
                continue;
            host->app.emit.cmds[kept++] = host->app.emit.cmds[i];
        }
        TORIRS_LOG("emit_skip: com=0x%x dropped %d cmds\n", skip_com, host->app.emit.count - kept);
        host->app.emit.count = kept;
    }
}

/* TORIRS_PREVIEW_BMP=path: render one deterministic interface frame through
 * the production App/UITree/Soft3D pipeline and exit before creating a
 * platform window. Unlike TORIRS_WORLD_BMP this accepts an output path and,
 * with the size restoration above, can represent a real 512x334 host slot. */
static int
probe_preview_bmp(struct MainHost* host)
{
    assert(host);
    if( host->cfg.viewer.preview_bmp )
    {
        char const* path = host->cfg.viewer.preview_bmp;
        int* pixels;
        FILE* probe;
        if( !path[0] )
        {
            TORIRS_LOG("TORIRS_PREVIEW_BMP requires a non-empty path\n");
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
        assert(pixels);
        App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        if( getenv("TORIRS_PREVIEW_TREE") )
        {
            char const* tree_path = getenv("TORIRS_PREVIEW_TREE");
            if( !tree_path[0] || UITreeSnapshot_WriteJson(
                                     host->app.tree,
                                     &host->app.emit,
                                     tree_path,
                                     host->cfg.viewer.interface_id,
                                     UITREE_LAYOUT_ROOT_W,
                                     UITREE_LAYOUT_ROOT_H) != 0 )
            {
                TORIRS_ERR("failed to write native preview tree %s\n", tree_path);
                ToriMem_Free(ToriMem_Process(), pixels);
                MainTeardown_Shutdown(host, &host->app);
                return 1;
            }
        }
        bmp_write_file(path, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        ToriMem_Free(ToriMem_Process(), pixels);
        probe = fopen(path, "rb");
        if( !probe )
        {
            TORIRS_ERR("failed to write native preview %s\n", path);
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        fclose(probe);
        TORIRS_LOG(
            "wrote %s (%dx%d, %d emit cmds)\n",
            path,
            UITREE_LAYOUT_ROOT_W,
            UITREE_LAYOUT_ROOT_H,
            host->app.emit.count);
        MainTeardown_Shutdown(host, &host->app);
        return 0;
    }
    return MAIN_CONTINUE;
}

static int
probe_write_bmp(struct MainHost* host)
{
    assert(host);
    if( host->args.write_bmp )
    {
        char path[256];
        /* A RevConfig run has no single interface id to name the file after. */
        if( host->cfg.revconfig_ui_ini )
            snprintf(path, sizeof(path), "build/revconfig.bmp");
        else
            snprintf(path, sizeof(path), "build/interface_%d.bmp", host->cfg.viewer.interface_id);
        if( App_WriteBmp(&host->app, path, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H) == 0 )
            TORIRS_LOG("wrote %s (%d cmds)\n", path, host->app.emit.count);
        else
            TORIRS_ERR("failed to write %s\n", path);
    }
    return MAIN_CONTINUE;
}

/* TORIRS_DUMP_LAYOUT=1: raw layout inputs + resolved box per component.
 * Neither our MainDump_Tree nor the reference widgetTreeDump prints abs= for
 * layers, so this is the only way to see where a container's resolved box
 * (and therefore every mode-!=0 child under it) goes wrong. Deliberately a
 * separate format so MainDump_Tree stays byte-comparable with the reference. */
static void
probe_dump_layout(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_LAYOUT") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t li = 0; li < host->app.tree->component_count; li++ )
        {
            int c = li;
            struct UITreeElemPosition const* pos = UITree_CompPosition(host->app.tree, c);
            int parent_w = UITREE_LAYOUT_ROOT_W;
            int parent_h = UITREE_LAYOUT_ROOT_H;
            int parent_id = -1;
            if( UITree_CompFreed(host->app.tree, c) )
                continue;
            if( UITree_CompParent(host->app.tree, c) >= 0 && (uint32_t)UITree_CompParent(host->app.tree, c) < host->app.tree->component_count )
            {
                parent_id = UITree_CompComponentId(host->app.tree, UITree_CompParent(host->app.tree, c));
                parent_w = UITree_CompAbsW(host->app.tree, UITree_CompParent(host->app.tree, c));
                parent_h = UITree_CompAbsH(host->app.tree, UITree_CompParent(host->app.tree, c));
                /* Same scroll-content substitution UITree_LayoutResolve applies. */
                if( UITree_CompType(host->app.tree, UITree_CompParent(host->app.tree, c)) == UIELEM_RS_LAYER )
                {
                    if( UITree_CompRsLayer(host->app.tree, UITree_CompParent(host->app.tree, c))->scroll_width > 0 )
                        parent_w = UITree_CompRsLayer(host->app.tree, UITree_CompParent(host->app.tree, c))->scroll_width;
                    if( UITree_CompRsLayer(host->app.tree, UITree_CompParent(host->app.tree, c))->scroll_height > 0 )
                        parent_h = UITree_CompRsLayer(host->app.tree, UITree_CompParent(host->app.tree, c))->scroll_height;
                }
            }
            TORIRS_LOG(
                "LAYOUT com=0x%08x type=%d if3=%d parent=0x%08x pwh=%dx%d "
                "raw=%d,%d %dx%d modes=x%d,y%d,w%d,h%d abs=%d,%d %dx%d\n",
                UITree_CompComponentId(host->app.tree, c),
                (int)UITree_CompType(host->app.tree, c),
                (int)UITree_CompIf3(host->app.tree, c),
                parent_id,
                parent_w,
                parent_h,
                pos->x,
                pos->y,
                pos->width,
                pos->height,
                (int)pos->x_mode,
                (int)pos->y_mode,
                (int)pos->width_mode,
                (int)pos->height_mode,
                pos->abs_x,
                pos->abs_y,
                pos->abs_w,
                pos->abs_h);
        }
    }
}

/* TORIRS_DUMP_ORDER=1: walk every parent's child list in LINK order (which is
 * what emit/draw uses) and flag where dynamic_child_index goes backwards —
 * those are the places creation order and OSRS childIndex order disagree. */
static void
probe_dump_order(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_ORDER") && host->app.tree )
    {
        /* tree-walk-exempt: startup option, before the frame loop */
        for( uint32_t p = 0; p < host->app.tree->component_count; p++ )
        {
            int parent = p;
            int32_t child;
            int prev_sub = -1;
            int inverted = 0;
            if( UITree_CompFreed(host->app.tree, parent) || UITree_CompFirstChild(host->app.tree, parent) < 0 )
                continue;
            for( child = UITree_CompFirstChild(host->app.tree, parent); child >= 0;
                 child = UITree_CompNextSibling(host->app.tree, child) )
            {
                if( !UITree_CompDynamic(host->app.tree, child) )
                    continue;
                if( UITree_CompDynamicChildIndex(host->app.tree, child) < prev_sub )
                    inverted = 1;
                prev_sub = UITree_CompDynamicChildIndex(host->app.tree, child);
            }
            if( !inverted )
                continue;
            TORIRS_LOG("ORDER parent=0x%08x link order:", UITree_CompComponentId(host->app.tree, parent));
            for( child = UITree_CompFirstChild(host->app.tree, parent); child >= 0;
                 child = UITree_CompNextSibling(host->app.tree, child) )
            {
                TORIRS_LOG(
                    " %s(0x%08x,sub=%d)",
                    UITree_CompDynamic(host->app.tree, child) ? "dyn" : "sta",
                    UITree_CompComponentId(host->app.tree, child),
                    UITree_CompDynamic(host->app.tree, child) ? UITree_CompDynamicChildIndex(host->app.tree, child) : -1);
            }
            TORIRS_LOG("\n");
        }
    }
}

static void
probe_dump_emit(struct MainHost* host)
{
    assert(host);
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_EMIT") )
    {
        for( int i = 0; i < host->app.emit.count; i++ )
        {
            struct UITreeEmitDesc* d = &host->app.emit.cmds[i];
            TORIRS_LOG(
                "EMIT[%d] kind=%d com=0x%08x x=%d y=%d w=%d h=%d scene=%d color=0x%06x "
                "filled=%d trans=%d tiled=%d clip=%d,%d %dx%d\n",
                i,
                (int)d->kind,
                d->component_id,
                d->x,
                d->y,
                d->w,
                d->h,
                d->scene_id,
                d->color,
                d->filled,
                d->trans,
                d->tiled,
                d->clip.x,
                d->clip.y,
                d->clip.w,
                d->clip.h);
        }
    }
}

/* TORIRS_WORLD_BMP=1: full App_Render frame (App_WriteBmp is 2D-only, so
 * the 3D world pass never reaches it) to build/world.bmp, then exit —
 * headless end-to-end check of the world load + render pipeline. */
static int
probe_world_bmp(struct MainHost* host)
{
    assert(host);
    if( getenv("TORIRS_WORLD_BMP") )
    {
        int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
        assert(pixels);
        /* TORIRS_TEX_AUDIT=1: after the boot settles, sweep every live scene
         * element for face texture ids the scene texture map still lacks — the
         * ground truth for "this face renders untextured". */
        if( getenv("TORIRS_TEX_AUDIT") )
        {
            int ids[512];
            int n = UITreeSceneBridge_CollectMissingTextures(&host->app.bridge, ids, 512);
            TORIRS_ERR("TEX_AUDIT: %d missing scene textures:", n);
            for( int i = 0; i < n; i++ )
                TORIRS_LOG(" %d", ids[i]);
            TORIRS_LOG("\n");
            TORIRS_ERR("TEX_AUDIT: failed:");
            for( int i = 0; i < 2048; i++ )
                if( Assets_State(host->app.assets, AssetKey_Make(ASSET_KIND_TEXTURE, i, 0)) ==
                    ASSET_STATE_FAILED )
                    TORIRS_LOG(" %d", i);
            TORIRS_LOG("\n");
        }
        /* TORIRS_TEST_LOCCHANGE=1: exercise the runtime loc-change path offline
         * (debugging the door segfault) by re-applying a change to the first
         * existing scenery loc in the scene. */
        if( getenv("TORIRS_TEST_LOCCHANGE") && host->app.world_builder && host->app.world )
        {
            struct World_EntityPool* pool = &host->app.world->entities.scenery;
            int applied = 0, walls = 0;
            /* Snapshot every existing loc first (ApplyLocChange mutates the pool
             * as we go), then re-apply a change to each shape to exercise the
             * whole scenery_add path — walls (doors) included. */
            struct
            {
                int x, z, l, id, shape, angle;
            } locs[4096];
            int nlocs = 0;
            for( int it = World_EntityPoolHead(pool); it != WORLD_ENTITY_NIL && nlocs < 4096;
                 it = World_EntityPoolNext(pool, it) )
            {
                struct WorldEntity_Scenery* sc = World_EntityPoolGet(pool, it);
                if( !sc )
                    continue;
                locs[nlocs].x = sc->grid_position.x;
                locs[nlocs].z = sc->grid_position.z;
                locs[nlocs].l = sc->grid_position.level;
                locs[nlocs].id = sc->loc_id;
                locs[nlocs].shape = sc->shape;
                locs[nlocs].angle = sc->angle;
                nlocs++;
            }
            for( int k = 0; k < nlocs; k++ )
            {
                if( locs[k].shape <= 3 )
                    walls++;
                WorldBuilder_ApplyLocChange(
                    host->app.world_builder,
                    locs[k].x,
                    locs[k].z,
                    locs[k].l,
                    locs[k].id,
                    locs[k].shape,
                    locs[k].angle);
                applied++;
            }
            TORIRS_LOG("TEST_LOCCHANGE: applied %d loc changes (%d walls) ok\n", applied, walls);
        }
        App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        bmp_write_file("build/world.bmp", pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
        TORIRS_LOG("wrote build/world.bmp (%d emit cmds)\n", host->app.emit.count);
        ToriMem_Free(ToriMem_Process(), pixels);
        MainTeardown_Shutdown(host, &host->app);
        return 0;
    }
    return MAIN_CONTINUE;
}

/* The headless boot probes and boot-time injectors, in the order they have
 * always run: each is named by an environment variable and does nothing
 * when it is unset. The one-shot runs (a preview, --bmp, TORIRS_WORLD_BMP)
 * end the process here. MAIN_CONTINUE, or the exit code. */
int
MainProbe_Boot(struct MainHost* host)
{
    int rc;

    assert(host);
    probe_boot_wait(host);

    if( host->cfg.viewer.preview_bmp && ToriRSPreviewState_OutcomeFailed(&host->app.boot.preview) )
    {
        MainTeardown_Shutdown(host, &host->app);
        return 1;
    }

    probe_world_node(host);
    MainSim_BootClick(host);
    MainSim_BootMouseClick(host);
    probe_pick_sweep(host);
    probe_hover(host);
    MainSim_BootKeys(host);
    MainSim_BootWorldKey(host);
    MainSim_BootCameraYaw(host);
    probe_dump_opkeys(host);
    probe_dump_ops(host);

    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_TREE") && host->app.tree )
        MainDump_Tree(&host->app, host->cfg.viewer.interface_id);

    probe_dump_roles(host);
    probe_dump_clientcodes(host);

    /* TEMP DEBUG: dump runtime hook script ids (TORIRS_DUMP_HOOKS=1) */
    if( ToriTelemetry_DumpEnv("TORIRS_DUMP_HOOKS") && host->app.tree )
        MainDump_Hooks(&host->app);

    probe_emit_skip(host);

    if( (rc = probe_preview_bmp(host)) != MAIN_CONTINUE )
        return rc;

    if( (rc = probe_write_bmp(host)) != MAIN_CONTINUE )
        return rc;

    probe_dump_layout(host);
    probe_dump_order(host);
    probe_dump_emit(host);

    if( (rc = probe_world_bmp(host)) != MAIN_CONTINUE )
        return rc;

    return MAIN_CONTINUE;
}
