#include "telemetry/telemetry.h"
#include "game/rs_cs2_host.h"
#include "features/features.h"
#include "mem/torirs_mem.h"
#include "torirs_env.h"
#include "torirs_viewport_letterbox.h"

#include "game/rs_chat.h"
#include "game/rs_cs2_dispatch.h"
#include "game/rs_loot_store.h"
#include "game/rs_player_stats.h"
#include "game/rs_social.h"
#include "game/rs_ui_slots.h"
#include "game/sailing_settings.h"

#include "cfgstore/cfgstore.h"
#include "cs2vm2/cs2_opcode_meta.h"
#include "cs2vm2/cs2vm2.h"
#include "engine/cache_provider.h"
#include "engine/task_obj_model_load.h"
#include "engine/torirs_db.h"
#include "engine/torirs_component_hook.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "engine/uitree_scene_bridge.h"
#include "engine/uitree_builder/task_group_mount.h"
#include "game/rs_worldmap.h"
#include "inv/inv_manager.h"
#include "input/torirs_keymap.h"
#include "revconfig/revconfig_refs.h"
#include "ui/uitree.h"
#include "ui/uitree_host.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_scroll.h"
#include "toridraw_font.h"
#include "varc/varc_manager.h"
#include "varp/varp_manager.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "log/torirs_log.h"

static int clamp_percent(int value);

#ifndef UITREE_CLICK_DEBUG
#define UITREE_CLICK_DEBUG 0
#endif

static int
torirs_trace_drag(void)
{
    static int cached = -1;
    if( cached < 0 )
    {
        char const* e = ToriTelemetry_DebugEnv("TORIRS_TRACE_DRAG");
        cached = (e && e[0] && e[0] != '0') ? 1 : 0;
    }
    return cached;
}

/* TORIRS_OBJICON_DEBUG, resolved once for the same reason: cc_setobject asks
 * twice a call, and the bank's build script sets all 1,410 of its slots on
 * every run. Unresolved, the two lookups were 1.8 ms of a bank-open frame. */
static int
torirs_objicon_debug(void)
{
    static int cached = -1;
    if( cached < 0 )
        cached = ToriTelemetry_DebugEnv("TORIRS_OBJICON_DEBUG") != NULL;
    return cached;
}

/* Resolved once: getenv locks and scans the whole environment, and this gate sits
 * on cc_create, which a container rebuild issues once per row. */
static int
torirs_cc_debug(void)
{
    static int cached = -1;
    if( cached < 0 )
    {
        char const* e = ToriTelemetry_DebugEnv("TORIRS_CC_DEBUG");
        cached = (e && e[0] && e[0] != '0') ? 1 : 0;
    }
    return cached;
}

/*
 * UIZOOM_RESET / UIZOOM_GETDEFAULT constant.
 *
 * 100, not 1000: the one caller of GETDEFAULT in the cache is script_3334
 * ("Reset interface scaling"), and its whole body is
 * `deviceoption_set(27, uizoom_getdefault)` — it feeds the value straight into
 * the interface-scale option, whose domain script_3054 states as
 * max(~script3333, min(400, v)) with ~script3333 = 100 on desktop. A 1000 here
 * (the value this held while nothing consumed it) made the reset button ask
 * for 1000%, which the clamp then turns into 400%.
 */
#define RS_CS2_UIZOOM_DEFAULT RS_CS2_UI_SCALE_MIN

/* =========================================================================
 * Helpers
 * ========================================================================= */

static struct UITree*
rs_cs2_tree(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->tree);
    return host->tree;
}

/* A newer set on this widget's model: the latest set wins, so whatever the
 * app still holds or is still loading for it is dropped -- a stored request
 * (RS_CS2Host.widget_model_direct) and a visual task still waiting
 * (RS_CS2Host.widget_visual_cancel). */
static void
rs_cs2_model_superseded(
    struct RS_CS2Host* host,
    int component_id)
{
    if( host->widget_model_direct )
        host->widget_model_direct(host->world_user, component_id);
    if( host->widget_visual_cancel )
        host->widget_visual_cancel(host->world_user, component_id);
}

/* Bind a resident model onto a widget, superseding any lazy request the app
 * still holds for it: the latest set wins. */
static bool
rs_cs2_apply_model(
    struct RS_CS2Host* host,
    int component_id,
    int scene_model)
{
    rs_cs2_model_superseded(host, component_id);
    return UITree_ApplyModel(rs_cs2_tree(host), component_id, scene_model);
}

static struct UITreeSceneBridge*
rs_cs2_bridge(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->bridge);
    return host->bridge;
}

static struct VarPManager*
rs_cs2_varps(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->varps);
    return host->varps;
}

static struct CacheProvider*
rs_cs2_provider(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->provider);
    return host->provider;
}

/* The CS2 config store (cfgstore/cfgstore.h): every value an op reads out of
 * a config, resident since the boot. An op that reads one never waits. */
static struct CfgStore const*
rs_cs2_store(struct RS_CS2Host* host)
{
    return CacheProvider_CfgStore(rs_cs2_provider(host));
}

static int32_t
rs_cs2_find_node(
    struct RS_CS2Host* host,
    int component_id)
{
    struct UITree* tree = rs_cs2_tree(host);
    if( component_id < 0 )
        return -1;
    return UITree_FindByComponentId(tree, component_id);
}

/* The node `component_id` names in rs_cs2_tree(host), or -1. */
static int
rs_cs2_node(
    struct RS_CS2Host* host,
    int component_id)
{
    return rs_cs2_find_node(host, component_id);
}

/*
 * `if_gettargetmask` / `cc_gettargetmask` — deob
 * `method7577(method12093(events, widget))`, i.e. the target-type bits of the
 * component's EFFECTIVE event flags: the server's IF_SETEVENTS override where
 * one exists, the cache's decoded flags where it does not.
 *
 * The decoded half is pre-extracted onto the node (behavior.target_mask) so the
 * two cache generations' different storage is settled once, at decode. Only the
 * override arm has to do the shift here, and it does it on the raw events word
 * because that is what IF_SETEVENTS carries.
 */
static int
rs_cs2_target_mask(
    struct RS_CS2Host* host,
    int component_id)
{
    int node;
    int events = 0;

    if( host->events_override_for_component &&
        host->events_override_for_component(host->events_user, component_id, &events) )
        return (events >> TORIRS_TARGET_MASK_IF3_SHIFT) & TORIRS_TARGET_MASK_IF3_BITS;
    node = rs_cs2_node(host, component_id);
    return node >= 0 ? (int)UITree_CompTargetMask(rs_cs2_tree(host), node) : 0;
}

static int
rs_cs2_yield(
    struct RS_CS2Host* host,
    struct CS2VM_HostRequest const* request)
{
    assert(host);
    assert(request);
    host->pending = *request;
    host->has_pending = true;
    return CS2VM_EXECNO_YIELD;
}

/**
 * One opcode, one yield. `rs_cs2_yield_load` parks a request for the task layer
 * and says what this VM thread is waiting for (CS2VM2_AwaitNote);
 * `rs_cs2_await_spent` tells the handler on the retry that this exact wait
 * already happened, so a resource that is still missing is genuinely absent
 * and the handler must complete with a default rather than yield again. The
 * record itself is the VM's (CS2VM2_AwaitSpent, cs2vm2.h): written on the
 * yield, retired when the retried instruction completes.
 *
 * The record must be per thread. The host is shared by every queued
 * Task_CS2Run, so a host-global record is overwritten or cleared whenever a
 * different script executes while this one is parked on IO.
 *
 * `id2` carries the second resource of a two-resource request (obj + param
 * type, struct + param type); pass -1 when there is only one.
 */
static bool
rs_cs2_await_spent(
    struct CS2VM2_Thread* thread,
    enum CS2VM_HostRequestKind kind,
    int id,
    int id2)
{
    return CS2VM2_AwaitSpent(thread, kind, id, id2);
}

static int
rs_cs2_yield_load(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* request,
    int id,
    int id2)
{
    assert(host);
    assert(thread);
    assert(request);
    CS2VM2_AwaitNote(thread, request->kind, id, id2);
    return rs_cs2_yield(host, request);
}

/**
 * Mount the target's interface group NOW when it is not in the tree: decoded
 * from resident interface data and baked inline (GroupMount_Inline), as the
 * reference decodes a group the first time one of its components is named
 * (class340.method7901). A client script never waits for it. The test is the
 * group *root* (`group<<16`), never the exact component: a group is baked
 * whole, so once the root is present a still-missing child does not exist and
 * the caller treats it as not found.
 */
static void
rs_cs2_mount_if_group_missing(
    struct RS_CS2Host* host,
    int component_id)
{
    int group_id;

    assert(host);
    group_id = (component_id >> 16) & 0xffff;
    if( component_id <= 0 || group_id <= 0 )
        return;
    if( rs_cs2_find_node(host, group_id << 16) >= 0 )
        return;
    if( ToriTelemetry_DebugEnv("TORIRS_CS2_MOUNT_DEBUG") )
        TORIRS_LOG("cs2-automount: group %d mounted inline for component 0x%08x\n",
            group_id,
            (unsigned)component_id);
    (void)GroupMount_Inline(host, group_id, component_id);
}

static bool
rs_cs2_sprite_ready(
    struct RS_CS2Host* host,
    int graphic_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);
    /* Negative or absurd ids are not cache sprites — treat as ready (no-op load). */
    if( graphic_id < 0 || graphic_id >= 1000000 )
        return true;
    /* Bound is ready: the bridge fills the scene id when the sprite lands and
     * asks again while it has not, so a script that sets the graphic every
     * run need not yield a load every run (UITreeSceneBridge_BindSprite). */
    assert(host->bridge);
    if( UITreeSceneBridge_SpriteBound(host->bridge, graphic_id) )
        return true;
    return CacheProvider_SpriteHas(provider, graphic_id);
}

static bool
rs_cs2_font_ready(
    struct RS_CS2Host* host,
    int font_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);
    if( font_id < 0 )
        return true;
    return CacheProvider_FontHas(provider, font_id);
}

static bool
rs_cs2_model_ready(
    struct RS_CS2Host* host,
    int model_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);
    if( model_id < 0 )
        return true;
    return CacheProvider_ModelHas(provider, model_id);
}

static bool
rs_cs2_loc_model_ready(struct RS_CS2Host* host, int loc_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);
    struct ToriRS_Location* loc;
    int const* ids;
    int count;
    if( loc_id < 0 )
        return true;
    if( !CacheProvider_LocationHas(provider, loc_id) )
        return false;
    loc = CacheProvider_LocationGet(provider, loc_id);
    count = UITreeSceneBridge_LocModelIds(loc, &ids);
    for( int i = 0; i < count; i++ )
        if( !CacheProvider_ModelHas(provider, ids[i]) )
            return false;
    return true;
}

/* Resolve a resident multiNpc chain under this client's vars. false means a
 * config in the selected chain is still cold; true with -1 means the selected
 * positional entry intentionally hides the NPC. */
static bool
rs_cs2_npc_multi_resolve(
    struct RS_CS2Host* host,
    int npc_id,
    int* out_npc_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);

    assert(out_npc_id);
    *out_npc_id = npc_id;
    for( int depth = 0; depth <= TORIRS_NPC_MULTI_MAX_DEPTH && npc_id >= 0; depth++ )
    {
        struct ToriRS_Npctype* npc;
        int next;

        if( !CacheProvider_NpctypeHas(provider, npc_id) )
            return false;
        npc = CacheProvider_NpctypeGet(provider, npc_id);
        assert(npc);
        if( npc->transform_count <= 0 || !npc->transforms )
        {
            *out_npc_id = npc_id;
            return true;
        }
        next = host->varps
                   ? VarPManager_ResolveTransform(
                         host->varps,
                         npc->transforms,
                         npc->transform_count,
                         npc->transform_varbit,
                         npc->transform_varp)
                   : npc->transforms[npc->transform_count - 1];
        if( next < 0 )
        {
            *out_npc_id = -1;
            return true;
        }
        if( next == npc_id )
        {
            *out_npc_id = npc_id;
            return true;
        }
        if( depth == TORIRS_NPC_MULTI_MAX_DEPTH )
        {
            *out_npc_id = npc_id;
            return true;
        }
        npc_id = next;
    }
    *out_npc_id = npc_id;
    return true;
}

/* True when the selected npctype is resident and every non-negative chathead
 * model id is resident. Empty/missing heads count as ready so we do not yield
 * forever — EnsureNpcHead still returns -1 and the widget stays unchanged. */
static bool
rs_cs2_npc_head_ready(
    struct RS_CS2Host* host,
    int npc_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);
    struct ToriRS_Npctype* npc;
    int resolved_npc_id;
    int i;

    if( npc_id < 0 )
        return true;
    if( !rs_cs2_npc_multi_resolve(host, npc_id, &resolved_npc_id) )
        return false;
    if( resolved_npc_id < 0 )
        return true;
    npc = CacheProvider_NpctypeGet(provider, resolved_npc_id);
    assert(npc);
    if( !npc->heads || npc->heads_count <= 0 )
        return true;
    for( i = 0; i < npc->heads_count; i++ )
    {
        int mid = npc->heads[i];
        if( mid < 0 )
            continue;
        if( !CacheProvider_ModelHas(provider, mid) )
            return false;
    }
    return true;
}

/*
 * The string a script hands a text op, its text templates expanded as the
 * reference expands them inside the op before storing or measuring it
 * (game/cs2_text_template.h; deob Statics.java 4420-4446, method10030):
 * `<int_0=12><int_1=223>Completed: <int_0:spacer>/<int_1:spacer>` is
 * "Completed: 12/223". Text with no tag is handed back as it is; otherwise
 * the answer lives in the host's buffer until the next text op. The pronoun
 * is the reference's with no local appearance (method1936: 2): the client
 * does not keep the local player's pronoun.
 */
static char const*
rs_cs2_expand_text(
    struct RS_CS2Host* host,
    char const* text,
    size_t len,
    size_t* out_len)
{
    assert(host);
    assert(text || len == 0);
    assert(out_len);
    if( !CS2TextTemplate_HasTag(text, len) )
    {
        *out_len = len;
        return text ? text : "";
    }
    *out_len = CS2TextTemplate_Expand(text, len, 2, host->local_player_name, &host->text_template);
    return host->text_template.text;
}

/* CC/IF_SETOP: the op text arrives as the VM's string, length and all, and is
 * stored as a UITree_String -- copied, not measured, not padded. */
static void
rs_cs2_apply_op(
    struct UITree* tree,
    int component_id,
    int index,
    char const* text,
    size_t len)
{
    int32_t idx;
    assert(tree);
    if( index < 1 || index > UITREE_MENU_OPTION_SLOTS )
        return;
    idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 )
        return;
    {
        struct UITreeMenuOptions options;
        UITree_MenuOptionsGet(tree, idx, &options);
        UITree_StringSet(&options.ops[index - 1], text, len);
        UITree_MenuOptionsSet(tree, idx, &options);
    }
    /* TORIRS_OPS_DEBUG=1: which script wrote which verb onto which component.
     * The rev-230 inventory's rows are entirely script-assigned, so a wrong or
     * missing verb there is invisible until the menu is opened. */
    static int ops_debug = -1;
    if( ops_debug < 0 )
        ops_debug = ToriTelemetry_DebugEnv("TORIRS_OPS_DEBUG") != NULL;
    if( ops_debug )
        TORIRS_LOG("cs2 setop com=0x%08x (%d|%d) op%d=\"%s\"\n",
            (unsigned)component_id,
            (component_id >> 16) & 0xFFFF,
            component_id & 0xFFFF,
            index,
            text);
    UITree_MarkNodeDirty(tree, idx);
}

static void
rs_cs2_clear_ops(
    struct UITree* tree,
    int component_id)
{
    int32_t idx;
    int i;
    assert(tree);
    idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 )
        return;
    /* A node with no options and no submenus has nothing to clear: a
     * container rebuild clears the ops of every row it creates, before it
     * knows which rows will be given any. */
    if( !UITree_HasMenuOptions(tree, idx) && !UITree_CompMenuSubmenus(tree, idx) )
    {
        /* Nothing to clear, so nothing changed: the node is not marked
         * dirty either, as every applier that compares first leaves it
         * (UITree_SetHideAt). 4,187 cc_clearops a bank open, on rows that
         * have just been created. */
        return;
    }
    {
        struct UITreeMenuOptions options;
        UITree_MenuOptionsGet(tree, idx, &options);
        for( i = 0; i < UITREE_MENU_OPTION_SLOTS; i++ )
            UITree_StringClear(&options.ops[i]);
        UITree_StringClear(&options.option);
        UITree_MenuOptionsSet(tree, idx, &options);
        UITree_MenuSubmenuClear(tree, idx, 0);
    }
    UITree_MarkNodeDirty(tree, idx);
}

static void
rs_cs2_apply_op_submenu(
    struct UITree* tree,
    int component_id,
    int op_index,
    int sub_index,
    char const* text,
    size_t len)
{
    int32_t idx;
    assert(tree);
    /* Script indices are 1-based (same convention as rs_cs2_apply_op). */
    if( op_index < 1 || op_index > UITREE_SUBMENU_OP_SLOTS )
        return;
    if( sub_index < 1 || sub_index > UITREE_SUBMENU_ENTRY_SLOTS )
        return;
    idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 )
        return;
    UITree_MenuSubmenuSetEntry(
        tree, idx,
        op_index,
        sub_index,
        text,
        len);
    UITree_MarkNodeDirty(tree, idx);
}

static void
rs_cs2_get_text(
    struct UITree* tree,
    int component_id,
    char* buf,
    int buf_len)
{
    int32_t idx;
    char const* text = NULL;
    assert(tree);
    assert(buf);
    assert(buf_len > 0);
    buf[0] = '\0';
    idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 )
        return;
    if( UITree_CompType(tree, idx) == UIELEM_RS_TEXT )
        text = UITree_CompRsText(tree, idx)->text;
    if( !text )
        text = UITree_CompDataText(tree, idx);
    if( text )
    {
        strncpy(buf, text, (size_t)buf_len - 1);
        buf[buf_len - 1] = '\0';
    }
}

static void
rs_cs2_set_cc_target(
    struct CS2VM2_Thread* thread,
    int dot_operand,
    int component_id)
{
    CS2VM2_SetTargetComponentId(thread, dot_operand, component_id);
}

static int
rs_cs2_parent_component_id(
    struct UITree* tree,
    int component_id)
{
    int32_t idx;
    int32_t parent;
    assert(tree);

    idx = UITree_FindByComponentId(tree, component_id);
    if( idx < 0 )
        return -1;
    parent = UITree_CompParent(tree, idx);
    if( parent < 0 || (uint32_t)parent >= tree->component_count )
        return -1;
    return UITree_CompComponentId(tree, parent);
}

/* IfType.layer never crosses an interface-group boundary. Mounted groups are
 * baked into one UITree, so a raw parent walk must explicitly preserve that
 * seam for both IF_GETLAYER and its active-component CC twin. */
static int
rs_cs2_declared_layer_component_id(
    struct UITree* tree,
    int component_id)
{
    assert(tree);
    int parent = rs_cs2_parent_component_id(tree, component_id);
    if( parent >= 0 && ((parent >> 16) & 0xffff) != ((component_id >> 16) & 0xffff) )
        parent = -1;
    return parent;
}

/*
 * CC_GETPARENTLAYER / IF_GETPARENTLAYER (1506 / 2506): the declared layer, and
 * where a component has none -- it is a root of its interface -- the component
 * that interface is mounted into. The client finds that in its open
 * sub-interface table (Statics.java:43283 method8110); here a mounted pack is
 * baked under its mount, so the mount is the raw tree parent across the
 * interface seam. A top-level interface has no parent and answers -1.
 */
static int
rs_cs2_parent_layer_component_id(
    struct UITree* tree,
    int component_id)
{
    assert(tree);
    int const layer = rs_cs2_declared_layer_component_id(tree, component_id);
    if( layer >= 0 )
        return layer;
    return rs_cs2_parent_component_id(tree, component_id);
}

/*
 * PARAWIDTH / PARAHEIGHT: how wide, and how many lines, a string wraps to.
 *
 * Markup is skipped, and that is the whole subtlety. These are measuring what
 * the renderer will DRAW, and the renderer consumes `<col=…>`, `</col>`,
 * `<lt>`, `<gt>` and `@xxx@` without emitting glyphs for them — so a byte walk
 * that counts them measures a string far wider than the one that appears. The
 * grammar comes from the renderer itself (ToriDraw_FontMarkupTokenLength)
 * rather than being restated here, because a second copy is exactly how the two
 * came to disagree.
 *
 * The wrapping rules must match the renderer for the same reason, and the same
 * dodge is not available: `ToriDraw2D_WrapLineCount` / `WrapMaxLineWidth` want a
 * `ToriDraw_Font`, this side holds a `ToriRS_Font`, and the bridge between them
 * is a deep copy — not something to do per measurement. So the walk below is a
 * restatement of `font_wrap_segment_line_count` and `font_line_break_at`
 * (3rd/toridraw/toridraw_font.c) and has to stay one: break at `\n`, CRLF, CR,
 * LF and `<br>`; wrap between WORDS, never inside one.
 *
 * What it cost: the journal's summary panel centres each cell's icon+value pair
 * on `parawidth(value)`. Every value is colour-tagged
 * (`<col=0dc10d>0</col>` — 19 bytes rendering one glyph), so the measurement
 * came back 104 instead of 6, and the icon was placed at
 * `centre - (104 + 18 + 4)/2` — eighteen pixels off the left edge of the panel,
 * with the number stranded at the far left of a 104-wide box.
 */
/*
 * Is there an explicit line break at `p`? The renderer's `font_line_break_at`,
 * restated: literal backslash-n, CRLF, a bare CR or LF, and `<br>`.
 */
static int
rs_cs2_line_break_at(char const* p)
{
    assert(p);
    if( !p[0] )
        return 0;
    if( p[0] == '\\' && p[1] == 'n' )
        return 2;
    if( p[0] == '\r' && p[1] == '\n' )
        return 2;
    if( p[0] == '\n' || p[0] == '\r' )
        return 1;
    if( p[0] == '<' && (p[1] == 'b' || p[1] == 'B') && (p[2] == 'r' || p[2] == 'R') &&
        p[3] == '>' )
        return 4;
    return 0;
}

/* The drawn width of one span, markup consumed the way the renderer consumes it. */
static int
rs_cs2_measure_span(
    int const* draw_width,
    char const* text,
    int len)
{
    int width = 0;

    for( int i = 0; i < len; )
    {
        unsigned char emitted = 0;
        int const token = ToriDraw_FontMarkupTokenLength(text, len, i, &emitted);

        if( token > 0 )
        {
            /* `<img=N>`: the icon's width (deob class671 method14459). */
            width += ToriDraw_FontMarkupIconAdvance(text, len, i);
            i += token;
            if( emitted )
                width += draw_width[emitted];
            continue;
        }
        width += draw_width[(unsigned char)text[i]];
        i++;
    }
    return width;
}

static void
rs_cs2_font_wrap(
    int const* draw_width,
    char const* text,
    int max_width,
    int* out_lines,
    int* out_width)
{
    int lines = 0;
    int best = 0;
    char const* rest;

    assert(draw_width);
    *out_lines = 0;
    *out_width = 0;
    assert(text);
    if( !text[0] )
        return;

    rest = text;
    for( ;; )
    {
        char const* p = rest;
        int brk = 0;
        int span_len;
        int cur_w = 0;
        int word_start = 0;
        int space_adv = draw_width[(unsigned char)' '];

        while( *p && (brk = rs_cs2_line_break_at(p)) == 0 )
            p++;
        span_len = (int)(p - rest);
        lines++;

        /* Word wrapping, one word at a time, breaking BETWEEN words — which is
         * the only rule the renderer knows. Walking character by character
         * instead fits more onto each line and so reports fewer lines than are
         * drawn, and every caller that sizes a box from `paraheight` then clips
         * its own text. That is what cut the Ancient Curses tooltips off
         * mid-word: five drawn lines measured as four. */
        for( int i = 0; i <= span_len; i++ )
        {
            int word_len;
            int word_w;
            int candidate;

            if( i < span_len && rest[i] != ' ' )
                continue;
            word_len = i - word_start;
            if( word_len <= 0 )
            {
                word_start = i + 1;
                continue;
            }
            word_w = rs_cs2_measure_span(draw_width, rest + word_start, word_len);
            candidate = cur_w == 0 ? word_w : cur_w + space_adv + word_w;
            if( cur_w > 0 && max_width > 0 && candidate > max_width )
            {
                lines++;
                if( cur_w > best )
                    best = cur_w;
                cur_w = word_w;
            }
            else
                cur_w = candidate;
            word_start = i + 1;
        }
        if( cur_w > best )
            best = cur_w;

        if( brk == 0 )
            break;
        rest = p + brk;
    }

    if( max_width > 0 && best > max_width )
        best = max_width;
    *out_lines = lines > 0 ? lines : 1;
    *out_width = best;
}

static int
rs_cs2_font_wrap_line_count(
    int const* draw_width,
    char const* text,
    int max_width)
{
    int lines, width;
    assert(text);
    if( !text[0] )
        return 0;
    if( max_width <= 0 )
        return 1;
    rs_cs2_font_wrap(draw_width, text, max_width, &lines, &width);
    return lines;
}

static int
rs_cs2_font_wrap_max_line_width(
    int const* draw_width,
    char const* text,
    int max_width)
{
    int lines, width;
    rs_cs2_font_wrap(draw_width, text, max_width, &lines, &width);
    return width;
}

/* A struct's own param entry in the CS2 config store, for the settings rows'
 * click handlers below: true when the struct states it, with the value as its
 * ParamType says (a string through *out_str, an int through *out_int). */
static bool
rs_cs2_struct_param_lookup(
    struct CfgStore const* store,
    int struct_id,
    int param_id,
    int* out_int,
    char const** out_str)
{
    uint32_t run;
    uint32_t cell;

    assert(store);
    if( out_int )
        *out_int = 0;
    if( out_str )
        *out_str = NULL;
    run = cfgstore_struct_run(store, struct_id);
    if( param_id < 0 || !run || !cfgstore_run_find(store, run, param_id, &cell) )
        return false;
    if( CfgStore_ParamType(store, param_id)->base == CFGSTORE_PARAM_STRING )
    {
        if( out_str )
            *out_str = CfgStore_String(store, cell);
    }
    else if( out_int )
        *out_int = (int32_t)cell;
    return true;
}

/* =========================================================================
 * Init / Tick
 * ========================================================================= */

/*
 * A cache id the profile named, or -1.
 *
 * NULL refs is a table with nothing in it, not a reason to substitute a
 * literal: an embedding with no profile gets a host whose id-driven features
 * are all off, which is the only honest answer when nobody has said what
 * cache this is.
 */
static int
cs2_host_ref(
    struct RevConfigRefs const* refs,
    char const* kind,
    char const* name)
{
    assert(kind);
    assert(name);
    return refs ? RevConfigRefs_Get(refs, kind, name) : -1;
}

void
RS_CS2Host_Init(
    struct RS_CS2Host* host,
    struct UITree* tree,
    struct CacheProvider* provider,
    struct InvManager* invs,
    struct VarPManager* varps,
    struct VarCManager* varcs,
    struct RevConfigRefs const* refs)
{
    assert(host);
    assert(tree);
    assert(provider);
    assert(invs);

    memset(host, 0, sizeof(*host));
    host->world_entity_draw_limit = 30;
    /* The answer a machine with no battery gives, which is what the three
     * device opcodes were literals for before the platform could answer.
     * @see RS_CS2Host_SetDeviceStatus. */
    host->battery_percent = 100;
    host->battery_charging = 1;
    host->network_kind = RS_CS2_NETWORK_WIFI;
    host->renderer_active = -1;
    assert(tree);
    assert(provider);
    assert(invs);
    host->tree = tree;
    host->provider = provider;
    host->invs = invs;
    host->varps = varps;
    host->varcs = varcs;
    host->client_clock = 100;
    host->local_coord = 0;
    host->dest_coord = -1;
    host->hover_coord = -1;
    RS_CS2ClientState_Init(&host->client);
    host->client.last_input_ms = -1;
    host->client.idle_timeout_ms =
        (int64_t)TORIRS_IDLE_LOGOUT_CYCLES_OSRS * TORIRS_IDLE_LOGOUT_CYCLE_MS;
    RS_ClanStore_Init(&host->clan);
    /* The three tile-highlight TRIGGER scripts: trigger_48, trigger_49 and
     * trigger_47 -- see the header for what fires each and why the
     * [clientscript] apply forms beside them are the cache's to run and not
     * this client's. Which ids those are is the profile's answer, because a
     * cache that predates the feature has no such scripts and must not be
     * told to run rev-239's numbers. */
    host->script_highlight_hover_tile = cs2_host_ref(refs, "script", "highlight_hover_tile");
    host->script_highlight_current_tile = cs2_host_ref(refs, "script", "highlight_current_tile");
    host->script_highlight_dest_tile = cs2_host_ref(refs, "script", "highlight_dest_tile");
    host->script_onclick_npc = cs2_host_ref(refs, "script", "onclick_npc");
    host->script_onclick_loc = cs2_host_ref(refs, "script", "onclick_loc");
    host->script_onclick_obj = cs2_host_ref(refs, "script", "onclick_obj");
    host->script_onclick_player = cs2_host_ref(refs, "script", "onclick_player");
    /* -1, not 0: 0 is a real player slot, so a zero here would make
     * LOCALPLAYER_GETUID name whichever player the server put in slot 0 before
     * login. */
    host->local_pid = -1;
    host->top_interface_id = -1;
    host->mouse_x = -1;
    host->mouse_y = -1;
    host->cam_follow_height = 0;
    /* The option store is the authority on the boot volumes -- App_Init pushes
     * these at the audio engine and seeds interface 116's varps from them, so
     * all three agree before the first slider update arrives. */
    for( int id = 0; id < RS_CS2_OPTION_MAX; id++ )
    {
        host->game_options[id] = RS_CS2Host_OptionDefault(RS_CS2_OPTION_GAME, id);
        host->device_options[id] = RS_CS2Host_OptionDefault(RS_CS2_OPTION_DEVICE, id);
    }
    host->volume_music = host->game_options[RS_CS2_GAMEOPTION_MUSIC_VOLUME];
    host->volume_sounds = host->game_options[RS_CS2_GAMEOPTION_SOUND_VOLUME];
    host->volume_area_sounds = host->game_options[RS_CS2_GAMEOPTION_AREA_VOLUME];
    /* Start at the low end of the documented 2..8 range; a settings panel or the
     * server can drive it. Real default is TBD once minimap zoom is rendered. */
    host->minimap_zoom = 2;
    host->logout_requested = false;
    host->close_modal_requested = false;
    host->resume_pausebutton_component_id = -1;
    /* Orbit-distance zoom endpoints (reference client.field780/field747, set at
     * client.java:4264). These are read by the follow camera every cycle, so the
     * defaults have to be the reference's, not the old GETZOOM placeholders —
     * 128/896 would have shrunk the orbit distance by half at a fixed viewport
     * and stretched it 3.5x at a tall one. */
    host->viewport_zoom = 256;
    host->viewport_zoom_max = 320;
    /* Reference default for the interpolation endpoints (class159.method5357
     * and VIEWPORT_GETEFFECTIVESIZE read them before any SETFOV has run). */
    host->viewport_zoom_near = 256;
    host->viewport_zoom_far = 256;
    /* The reference's own "unset" values for the two CLAMPFOV ranges, which is
     * also what `viewport_clampfov(0, 0, 0, 0)` restores. Not zero: zero is
     * outside both ranges and would letterbox the viewport away before any
     * script had asked for a clamp. */
    host->viewport_fov_min = TORIRS_VIEWPORT_CLAMP_FOV_MIN_UNSET;
    host->viewport_fov_max_clamp = TORIRS_VIEWPORT_CLAMP_FOV_MAX_UNSET;
    host->viewport_aspect_min = TORIRS_VIEWPORT_CLAMP_ASPECT_MIN_UNSET;
    host->viewport_aspect_max = TORIRS_VIEWPORT_CLAMP_ASPECT_MAX_UNSET;
    /* The interface scale is device_options[27], already seeded to 100% by the
     * OptionDefault loop above; a boot value is not a player choice, so it must
     * not raise client_scale_dirty. */
    host->client_scale_dirty = false;
    /* Facing north; overwritten every logic tick by RS_CS2Host_SetCameraAngles
     * once a world is up, so this only covers the pre-login window. The pitch
     * default matches the follow camera's own pitch (the reference orbitCameraPitch). */
    host->cam_yaw = 0;
    host->cam_angle_x = 128;
    host->cam_angle_y = 0;
    host->cam_angle_forced = false;
    /* Op 1 is the primary left-click op, which is what every mouse-driven
     * dispatch reports. Must not be left at the memset 0: on_op handlers read
     * this through the CS2VM_SCRIPT_ARG_OP_INDEX sentinel. */
    host->event_op_index = 1;
    /* No key event in flight: a key CODE of -1 means "this is a character
     * event", so 0 (a real code) would be a lie. */
    host->event_key_typed = -1;
    host->viewport_w = 765;
    host->viewport_h = 503;
    /* Boot mode. 161 (toplevel_osrs_stretch) is the root the manifest opens and
     * the resizable-family gameframe, so resizable is what the client is in
     * before any script says otherwise. App_Init republishes the canvas through
     * App_SetCanvasSize immediately after this. */
    host->window_mode = CS2VM_WINDOW_MODE_RESIZABLE;
    host->default_window_mode = CS2VM_WINDOW_MODE_RESIZABLE;
    host->window_mode_dirty = false;
    host->client_layout_mode = 1; /* resizable classic — matches stretch boot */
    host->trace_script_id = -1;
    host->client_layout_dirty = false;
    /* -1 and not 0: zero is Fixed, and a boot that read as "Fixed already
     * asked for" would swallow the first request a plugin frame makes. */
    /* The Display panel's mode/apply pair (decompile names
     * settings_client_mode / settings_client_apply) and the varbit those apply
     * hubs write the pressed setting id into. */
    host->script_settings_client_mode = cs2_host_ref(refs, "script", "settings_client_mode");
    host->script_settings_client_apply = cs2_host_ref(refs, "script", "settings_client_apply");
    host->varbit_settings_last_changed = cs2_host_ref(refs, "varbit", "varb9657_settings_last_changed");
    /* -1, not 0: script 0 is a real id, so zero would mirror every varbit write
     * made by whatever script happens to be id 0 before the panel is ever used. */
    host->settings_mirror_root_script = -1;
    host->settings_mirror_count = 0;
    /* settings_colour_input_click (the swatch's op) and settings_get_colour
     * (the read hub whose varp read names a row's varp). */
    host->script_settings_colour_click = cs2_host_ref(refs, "script", "settings_colour_click");
    host->script_settings_colour_get = cs2_host_ref(refs, "script", "settings_colour_get");
    host->settings_colour_count = 0;
    host->settings_colour_pending = false;
    /* The number-input rows' twin pair. */
    host->script_settings_number_click = cs2_host_ref(refs, "script", "settings_number_click");
    host->script_settings_number_get = cs2_host_ref(refs, "script", "settings_number_get");
    host->settings_number_count = 0;
    host->settings_number_pending = false;
    /* The ground-items overlay, and the two varbits that name its carriers. */
    host->script_ground_items_overlay = cs2_host_ref(refs, "script", "ground_items_overlay");
    host->varbit_ground_items_enabled = cs2_host_ref(refs, "varbit", "varbit_ground_items_enabled");
    host->varbit_ground_items_modifier_key =
        cs2_host_ref(refs, "varbit", "varbit_ground_items_modifier_key");
    memset(&host->active_obj, 0, sizeof(host->active_obj));
    host->active_obj_valid = false;
    host->bridge = NULL;
    /* Serials start at 1 so fresh hooks (last_seen_serial=0) fire once on the
     * first dispatch after registration (widget-loaded parity). */
    host->var_change_serial = 1;
    host->inv_change_serial = 1;
    host->stat_change_serial = 1;
    host->worldmap = RS_WorldMap_New(provider);
}

void
RS_CS2Host_MakeTables(struct RS_CS2Host* host)
{
    assert(host);
    assert(!host->tables);

    /* Zeroed: an empty overlay table and no objunlock bitset are both zero.
     * The other three say their empty state out loud. */
    host->tables = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*host->tables));
    assert(host->tables);
    RS_HighlightReset(&host->tables->highlight);
    RS_ClientOpReset(&host->tables->clientop);
    RS_FriendsChat_Init(&host->tables->friends_chat);
}

void
RS_CS2Host_NotifyVarChanged(
    struct RS_CS2Host* host,
    int var_id)
{
    assert(host);
    /* Advance the serial so already-fired var-transmit hooks re-run, and flag the
     * per-tick pump to re-dispatch (TS parity: value changes bump changedVarpCount,
     * processed once per cycle rather than synchronously mid-script). */
    host->var_change_serial++;
    host->var_changed_ring[host->var_change_serial & (RS_CS2_HOST_CHANGE_RING - 1)] = var_id;
    host->var_transmit_dirty = 1;
    if( torirs_cc_debug() )
        TORIRS_LOG("VAR_CHANGED id=%d serial=%u\n", var_id, host->var_change_serial);

    /* Remember which id changed so the dispatch can skip hooks that do not list
     * it as a trigger. An unknown id (< 0) or a full set means "re-run
     * everything" — never fewer hooks than the wildcard dispatch would run. */
    if( host->var_changed_all )
        return;
    if( var_id < 0 || host->var_changed_count >= RS_CS2_HOST_VAR_CHANGED_MAX )
    {
        host->var_changed_all = 1;
        host->var_changed_count = 0;
        return;
    }
    for( int i = 0; i < host->var_changed_count; i++ )
    {
        if( host->var_changed_ids[i] == var_id )
            return;
    }
    host->var_changed_ids[host->var_changed_count++] = var_id;
}

void
RS_CS2Host_ScriptWriteVarp(
    struct RS_CS2Host* host,
    int varp_id,
    int value)
{
    int before;

    assert(host);
    assert(host->varps);
    before = VarPManager_GetVarp(host->varps, varp_id);
    VarPManager_SetVarpOptimistic(host->varps, varp_id, value);
    if( VarPManager_GetVarp(host->varps, varp_id) != before )
        RS_CS2Host_NotifyVarChanged(host, varp_id);
}

void
RS_CS2Host_ScriptWriteVarpLong(
    struct RS_CS2Host* host,
    int varp_id,
    int64_t value)
{
    int64_t before;

    assert(host);
    assert(host->varps);
    before = VarPManager_GetVarpLong(host->varps, varp_id);
    VarPManager_SetVarpLongOptimistic(host->varps, varp_id, value);
    if( value != before )
        RS_CS2Host_NotifyVarChanged(host, varp_id);
}

void
RS_CS2Host_ScriptWriteVarbit(
    struct RS_CS2Host* host,
    int varbit_id,
    int value)
{
    int base;
    int before;

    assert(host);
    assert(host->varps);
    /* Transmit hooks are keyed by varp, so the base varp is what "changed" as
     * far as a trigger list is concerned — the varbit id matches nothing. */
    base = VarPManager_VarbitBaseVar(host->varps, varbit_id);
    before = base >= 0 ? VarPManager_GetVarp(host->varps, base) : 0;
    VarPManager_SetVarbitOptimistic(host->varps, varbit_id, value);
    if( base >= 0 && VarPManager_GetVarp(host->varps, base) != before )
        RS_CS2Host_NotifyVarChanged(host, base);
}

void
RS_CS2Host_NotifyInvChanged(
    struct RS_CS2Host* host,
    int container_id)
{
    assert(host);
    host->inv_change_serial++;
    host->inv_changed_ring[host->inv_change_serial & (RS_CS2_HOST_CHANGE_RING - 1)] = container_id;
    host->inv_transmit_dirty = 1;
    if( torirs_cc_debug() )
        TORIRS_LOG("INV_CHANGED container=%d serial=%u\n",
            container_id,
            host->inv_change_serial);

    if( host->inv_changed_all )
        return;
    if( container_id < 0 || host->inv_changed_count >= RS_CS2_HOST_VAR_CHANGED_MAX )
    {
        host->inv_changed_all = 1;
        host->inv_changed_count = 0;
        return;
    }
    for( int i = 0; i < host->inv_changed_count; i++ )
    {
        if( host->inv_changed_ids[i] == container_id )
            return;
    }
    host->inv_changed_ids[host->inv_changed_count++] = container_id;
}

void
RS_CS2Host_SetStats(
    struct RS_CS2Host* host,
    struct RS_PlayerStats* stats)
{
    assert(host);
    assert(stats);
    host->stats = stats;
}

void
RS_CS2Host_NotifyStatChanged(
    struct RS_CS2Host* host,
    int stat_id)
{
    assert(host);
    host->stat_change_serial++;
    host->stat_transmit_dirty = 1;

    if( host->stat_changed_all )
        return;
    if( stat_id < 0 || host->stat_changed_count >= RS_CS2_HOST_VAR_CHANGED_MAX )
    {
        host->stat_changed_all = 1;
        host->stat_changed_count = 0;
        return;
    }
    for( int i = 0; i < host->stat_changed_count; i++ )
    {
        if( host->stat_changed_ids[i] == stat_id )
            return;
    }
    host->stat_changed_ids[host->stat_changed_count++] = stat_id;
}

void
RS_CS2Host_NotifyMiscChanged(struct RS_CS2Host* host)
{
    assert(host);
    host->misc_transmit_dirty = 1;
}

void
RS_CS2Host_SetSocial(
    struct RS_CS2Host* host,
    struct RS_Social* social,
    int* filter_modes,
    int world)
{
    assert(host);
    assert(social);
    host->social = social;
    host->chat_filter_mode = filter_modes;
    host->map_world = world;
}

void
RS_CS2Host_NotifyFriendChanged(struct RS_CS2Host* host)
{
    assert(host);
    host->friend_transmit_dirty = 1;
}

void
RS_CS2Host_SetChat(
    struct RS_CS2Host* host,
    struct RS_Chat* chat)
{
    assert(host);
    assert(chat);
    host->chat = chat;
}

void
RS_CS2Host_NotifyChatAdded(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->chat);
    host->chat_transmit_dirty = 1;
}

void
RS_CS2Host_ChatAdd(
    struct RS_CS2Host* host,
    int type,
    char const* name,
    char const* sender,
    char const* text)
{
    assert(host);
    assert(host->chat);
    RS_Chat_AddMessage(host->chat, type, name, sender, text, host->client_clock);
    host->chat_transmit_dirty = 1;
}

static void
rs_cs2_social_send_push(
    struct RS_CS2Host* host,
    struct RS_CS2SocialSend const* send);

/*
 * Whether the GE price commands answer on the long stack. The rev-241 client
 * gates 3905, 3908 and 3925 on `client.field981 >= 10`, which it reads from
 * version.dat (clientscript archive 12, group 0): 10 in cache.osrs241, 9 in
 * cache.osrs239. Our caches carry that file exactly where the profile says 241,
 * so the profile's revision stands in for it. 3932 (native-only, no deob case)
 * follows the same split: every 241 call site stores its price as a long.
 */
bool
RS_CS2Host_GePricesAreLong(struct RS_CS2Host const* host)
{
    assert(host);
    assert(host->provider);
    const struct RSCache* profile = CacheProvider_Profile(host->provider);
    return RSCache_IsOsrs(profile) && profile->revision >= 241;
}

int
RS_CS2Host_VarClanType(
    struct RS_CS2Host const* host,
    int var_id)
{
    assert(host);
    assert(host->provider);
    struct ToriRS_VarClanTypes const* const types = &host->provider->varclan_types;
    if( var_id < 0 || var_id >= types->count )
        return -1;
    return types->base_type[var_id];
}

void
RS_CS2Host_SendPush(
    struct RS_CS2Host* host,
    struct RS_CS2SocialSend const* send)
{
    rs_cs2_social_send_push(host, send);
}

/* Queue an outbound social request for the App to turn into a packet. */
static void
rs_cs2_social_send_push(
    struct RS_CS2Host* host,
    struct RS_CS2SocialSend const* send)
{
    int slot;

    assert(host);
    assert(send);
    if( host->social_send_count >= RS_CS2_HOST_SOCIAL_SEND_MAX )
    {
        /* Dropping the newest keeps the earlier requests of the same tick,
         * which is the order the script issued them in. Say so: a friend add
         * that silently never reached the server reads as a server bug. */
        TORIRS_LOG("cs2: social send queue full (%d), dropped kind=%d\n",
            RS_CS2_HOST_SOCIAL_SEND_MAX,
            send->kind);
        return;
    }
    slot = (host->social_send_head + host->social_send_count) % RS_CS2_HOST_SOCIAL_SEND_MAX;
    host->social_send[slot] = *send;
    host->social_send_count++;
}

bool
RS_CS2Host_TakeSocialSend(
    struct RS_CS2Host* host,
    struct RS_CS2SocialSend* out)
{
    assert(host);
    if( host->social_send_count <= 0 )
        return false;
    assert(out);
    *out = host->social_send[host->social_send_head];
    host->social_send_head = (host->social_send_head + 1) % RS_CS2_HOST_SOCIAL_SEND_MAX;
    host->social_send_count--;
    return true;
}

/* Queue a component whose on-resize listener the App should run this tick. */
static void
rs_cs2_call_on_resize_push(
    struct RS_CS2Host* host,
    int component_id)
{
    int slot;

    assert(host);
    if( host->call_on_resize_count >= RS_CS2_HOST_CALL_ON_RESIZE_MAX )
    {
        /* A dropped one is a panel that never builds itself, and a blank panel
         * has no other symptom — so it says so rather than reading as a missing
         * packet. */
        TORIRS_LOG("cs2: if_callonresize queue full (%d), dropped component 0x%08x\n",
            RS_CS2_HOST_CALL_ON_RESIZE_MAX,
            (unsigned)component_id);
        return;
    }
    slot = (host->call_on_resize_head + host->call_on_resize_count) %
           RS_CS2_HOST_CALL_ON_RESIZE_MAX;
    host->call_on_resize[slot] = UITree_RefAt(host->tree,
        UITree_FindByComponentId(rs_cs2_tree(host), component_id));
    host->call_on_resize_count++;
}

bool
RS_CS2Host_TakeCallOnResize(struct RS_CS2Host* host, int* out_component_id)
{
    assert(host && out_component_id);
    while( host->call_on_resize_count > 0 )
    {
        struct UITreeNodeRef ref = host->call_on_resize[host->call_on_resize_head];
        host->call_on_resize_head = (host->call_on_resize_head + 1) % RS_CS2_HOST_CALL_ON_RESIZE_MAX;
        host->call_on_resize_count--;
        int32_t node = UITree_ResolveRef(host->tree, ref);
        if( node < 0 ) continue;
        *out_component_id = UITree_CompComponentId(host->tree, node);
        return true;
    }
    return false;
}

/* Queue a (component, op index) pair CC_TRIGGEROP asked the App to run. */
static void
rs_cs2_trigger_op_push(
    struct RS_CS2Host* host,
    int component_id,
    int op_index)
{
    int slot;

    assert(host);
    if( host->trigger_op_count >= RS_CS2_HOST_TRIGGER_OP_MAX )
    {
        TORIRS_LOG("cs2: cc_triggerop queue full (%d), dropped component 0x%08x op %d\n",
            RS_CS2_HOST_TRIGGER_OP_MAX,
            (unsigned)component_id,
            op_index);
        return;
    }
    slot = (host->trigger_op_head + host->trigger_op_count) % RS_CS2_HOST_TRIGGER_OP_MAX;
    host->trigger_op[slot].component_id = component_id;
    host->trigger_op[slot].ref = UITree_RefAt(host->tree,
        UITree_FindByComponentId(rs_cs2_tree(host), component_id));
    host->trigger_op[slot].op_index = op_index;
    host->trigger_op_count++;
}

/* Queue a sound one of the four SOUND_* opcodes asked the App to play. */
static void
rs_cs2_sound_push(
    struct RS_CS2Host* host,
    int kind,
    int id,
    int secondary_id,
    int loops,
    int delay,
    int fade_out_delay,
    int fade_out_speed,
    int fade_in_delay,
    int fade_in_speed)
{
    int slot;

    assert(host);
    if( host->sound_count >= RS_CS2_HOST_SOUND_MAX )
    {
        TORIRS_LOG("cs2: sound queue full (%d), dropped kind %d id %d\n",
            RS_CS2_HOST_SOUND_MAX,
            kind,
            id);
        return;
    }
    slot = (host->sound_head + host->sound_count) % RS_CS2_HOST_SOUND_MAX;
    host->sound[slot].kind = kind;
    host->sound[slot].id = id;
    host->sound[slot].secondary_id = secondary_id;
    host->sound[slot].loops = loops;
    host->sound[slot].delay = delay;
    host->sound[slot].fade_out_delay = fade_out_delay;
    host->sound[slot].fade_out_speed = fade_out_speed;
    host->sound[slot].fade_in_delay = fade_in_delay;
    host->sound[slot].fade_in_speed = fade_in_speed;
    host->sound_count++;
}

bool
RS_CS2Host_TakeSettingsAction(
    struct RS_CS2Host* host,
    int* out_setting_id,
    int* out_value)
{
    assert(host);
    if( host->settings_action_count <= 0 )
        return false;
    assert(out_setting_id);
    assert(out_value);
    *out_setting_id = host->settings_action_id[0];
    *out_value = host->settings_action_value[0];
    host->settings_action_count--;
    for( int i = 0; i < host->settings_action_count; i++ )
    {
        host->settings_action_id[i] = host->settings_action_id[i + 1];
        host->settings_action_value[i] = host->settings_action_value[i + 1];
    }
    return true;
}

int
RS_CS2Host_SettingsColourVarp(
    struct RS_CS2Host const* host,
    int setting_id)
{
    assert(host);
    for( int i = 0; i < host->settings_colour_count; i++ )
    {
        if( host->settings_colour_setting[i] == setting_id )
            return host->settings_colour_varp[i];
    }
    return -1;
}

/*
 * The struct behind a settings row whose op script just started, or NULL.
 *
 * The two op scripts this file claims -- the colour swatch's and the number
 * field's -- have the identical signature `(struct, int)`, the identical first
 * statement (`~settings_op_checker`, which is the row's own enabled gate) and
 * the identical reason for being claimed: their whole body is that gate,
 * because the reference opens an editor of its own from here. So the frame
 * check is one function, and the two callers differ only in what they build
 * out of the struct.
 */
static int
rs_cs2_settings_row_struct(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int want_script_id,
    char const* what)
{
    struct CS2VM2_Frame* frame;
    int struct_id;

    assert(host);
    assert(thread);
    assert(what);
    /* An id of 0 is the feature switched off (an undeclared `[script:...]`),
     * and an empty frame stack is a VM that could not push one. */
    if( want_script_id <= 0 || thread->frame_sp <= 0 )
        return -1;
    frame = thread->frames[thread->frame_sp - 1];
    if( !frame || !frame->script )
        return -1;
    if( frame->script->script_id != want_script_id )
        return -1;
    /* A frame with the wrong arity is not this script however its id reads,
     * and int_locals[1] on a one-parameter frame is whatever was left in the
     * slot. */
    if( frame->script->int_argument_count < 2 )
        return -1;
    /* The row's own gate, and the reason the script's first statement is
     * `if (~settings_op_checker($struct, $int) = 0) return`: a row blocked by
     * a requirement has already said so with a chat message, and opening an
     * editor over the top of that would be this client disagreeing with the
     * cache about whether the row can be used. */
    if( frame->int_locals[1] == 0 )
        return -1;

    struct_id = frame->int_locals[0];
    /* The struct's params are the config store's, resident from the boot. */
    if( struct_id < 0 )
    {
        TORIRS_LOG("settings: %s row has no struct\n", what);
        return -1;
    }
    return struct_id;
}

/* The number-input half of RS_CS2Host_ScriptStarted, split out so that neither
 * row kind's build is buried inside the other's. */
static void
rs_cs2_settings_number_started(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int component_id)
{
    int setting;
    struct RS_CS2SettingsNumberRequest* req;
    char const* text = NULL;

    setting = rs_cs2_settings_row_struct(
        host, thread, host->script_settings_number_click, "number");
    if( setting < 0 )
        return;

    req = &host->settings_number_request;
    memset(req, 0, sizeof(*req));
    req->component_id = component_id;
    req->varp_id = -1;
    if( !rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_ID, &req->setting_id, NULL) )
    {
        TORIRS_LOG("settings: number row struct carries no setting id\n");
        return;
    }
    if( rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_LABEL, NULL, &text) &&
        text )
        snprintf(req->label, sizeof(req->label), "%s", text);
    text = NULL;
    if( rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_NUMBER_SUFFIX, NULL, &text) &&
        text )
        snprintf(req->suffix, sizeof(req->suffix), "%s", text);
    text = NULL;
    if( rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_NUMBER_ZERO, NULL, &text) &&
        text )
        snprintf(req->zero_label, sizeof(req->zero_label), "%s", text);

    req->varp_id = RS_CS2Host_SettingsNumberVarp(host, req->setting_id);
    assert(host->varps);
    req->value =
        req->varp_id >= 0 ? VarPManager_GetVarp(host->varps, req->varp_id) : 0;

    if( torirs_cc_debug() )
        TORIRS_LOG("SETTINGS_NUMBER click setting=%d varp=%d value=%d com=%d \"%s\"\n",
            req->setting_id,
            req->varp_id,
            req->value,
            req->component_id,
            req->label);

    host->settings_number_pending = true;
}

void
RS_CS2Host_ScriptStarted(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int component_id)
{
    int setting;
    struct RS_CS2SettingsColourRequest* req;
    char const* label = NULL;
    int value;

    assert(host);
    assert(thread);

    rs_cs2_settings_number_started(host, thread, component_id);

    setting = rs_cs2_settings_row_struct(
        host, thread, host->script_settings_colour_click, "colour");
    if( setting < 0 )
        return;

    req = &host->settings_colour_request;
    memset(req, 0, sizeof(*req));
    req->component_id = component_id;
    if( !rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_ID, &req->setting_id, NULL) )
    {
        TORIRS_LOG("settings: colour row struct carries no setting id\n");
        return;
    }
    (void)rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_COLOUR_DEFAULT, &req->default_colour, NULL);
    (void)rs_cs2_struct_param_lookup(rs_cs2_store(host), setting, RS_CS2_PARAM_SETTING_LABEL, NULL, &label);
    if( label )
    {
        strncpy(req->label, label, sizeof(req->label) - 1);
        req->label[sizeof(req->label) - 1] = '\0';
    }

    req->varp_id = RS_CS2Host_SettingsColourVarp(host, req->setting_id);
    /* The varp stores `colour + 1` so that zero can mean "never chosen", which
     * is what the row's own `~settings_get_colour(id) ! null` test is reading
     * for -- and what makes the panel fall back to param_1230. */
    assert(host->varps);
    value = req->varp_id >= 0 ? VarPManager_GetVarp(host->varps, req->varp_id) : 0;
    req->colour = value > 0 ? value - 1 : req->default_colour;

    if( torirs_cc_debug() )
        TORIRS_LOG("SETTINGS_COLOUR click setting=%d varp=%d colour=%06X default=%06X "
            "com=%d group=%d \"%s\"\n",
            req->setting_id,
            req->varp_id,
            (unsigned)req->colour,
            (unsigned)req->default_colour,
            req->component_id,
            req->component_id >> 16,
            req->label);

    host->settings_colour_pending = true;
}

bool
RS_CS2Host_TakeSettingsColourRequest(
    struct RS_CS2Host* host,
    struct RS_CS2SettingsColourRequest* out)
{
    assert(host);
    if( !host->settings_colour_pending )
        return false;
    assert(out);
    *out = host->settings_colour_request;
    host->settings_colour_pending = false;
    return true;
}

int
RS_CS2Host_SettingsNumberVarp(
    struct RS_CS2Host const* host,
    int setting_id)
{
    assert(host);
    for( int i = 0; i < host->settings_number_count; i++ )
    {
        if( host->settings_number_setting[i] == setting_id )
            return host->settings_number_varp[i];
    }
    return -1;
}

bool
RS_CS2Host_TakeSettingsNumberRequest(
    struct RS_CS2Host* host,
    struct RS_CS2SettingsNumberRequest* out)
{
    assert(host);
    if( !host->settings_number_pending )
        return false;
    assert(out);
    *out = host->settings_number_request;
    host->settings_number_pending = false;
    return true;
}

bool
RS_CS2Host_TakeSound(
    struct RS_CS2Host* host,
    struct RS_CS2Sound* out)
{
    assert(host);
    if( host->sound_count <= 0 )
        return false;
    assert(out);
    *out = host->sound[host->sound_head];
    host->sound_head = (host->sound_head + 1) % RS_CS2_HOST_SOUND_MAX;
    host->sound_count--;
    return true;
}

/*
 * The two option tables, exactly as the reference enumerates them.
 *
 * rev-239 deob: `class64` is the device table and `class67` the game table,
 * each entry a (handler ordinal, option id) pair. Reproduced here as ids
 * because that is all this client needs — which table an id belongs to, and
 * whether the reference keeps it on disk.
 *
 * `persist` is read off `class79`: an option whose handler calls a `class79`
 * setter is written to preferences<N>.dat, one that does not is session state.
 * Only two are not:
 *
 *   device 6  brightness — the handler calls the gamma helper directly.
 *   device 22 the file still carries a byte for it, but the loader reads that
 *             byte and forces the field false, so the stored value cannot
 *             survive a launch. Writing it would be persistence in name only.
 *
 * device 19 (master volume) is the one place this client is deliberately not
 * the reference: the reference's file has a master-volume field, but the live
 * value the mixer reads is a *different* field that the encoder never writes,
 * so a reference master volume does not come back. This client has one master
 * volume and keeps it, which is what that file field was plainly for.
 */
struct OptionSpec
{
    int id;
    bool persist;
};

static const struct OptionSpec device_option_spec[] = {
    { 2, true },   /* hide username on the login screen */
    { 3, true },   /* stored; nothing in rev 239 reads it back */
    { 4, true },   /* title music disabled */
    /* Foreground frame cap, and the background one the same script writes
     * beside it. Persisted: chosen once, wanted at every launch -- and on a
     * phone it is a battery setting, so forgetting it every launch is worse
     * than on a desktop. @see RS_CS2_DEVICEOPTION_FPS_CAP. */
    { RS_CS2_DEVICEOPTION_FPS_CAP, true },
    { RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND, true },
    /* The worker thread switch: chosen once for this device, like the cap. */
    { RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF, true },
    /* The telemetry master: a player who turned it off expects it off. */
    { RS_CS2_DEVICEOPTION_TELEMETRY_OFF, true },
    { 6, false },  /* brightness — applied on the spot, never saved */
    { 14, true },  /* draw distance */
    /* Interface scaling mode (enum_4033: nearest, linear, bicubic). This is
     * device-local and the All Settings scripts read/write it as option 15. */
    { RS_CS2_DEVICEOPTION_UI_SCALE_MODE, true },
    { 19, true },  /* master volume — see above */
    { 22, false }, /* retired: the reference discards it on load */
    /* Interface scaling. Persisted: it is a device preference in exactly the
     * sense the rest of this table means — chosen once, wanted at every
     * launch. Listing it here is also what makes CLIENTOPTION_SET/GET (3209 /
     * 3215, the generic id-keyed spelling) resolve 27 to the device table;
     * before it, RS_CS2Host_ClientOptionKind answered -1 and the write was
     * dropped on the floor. */
    { RS_CS2_DEVICEOPTION_UI_SCALE, true },
    /* Client scaling. Client-owned, persisted for the same reason as 27. */
    { RS_CS2_DEVICEOPTION_CLIENT_FIT, true },
    { RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT, true },
    { RS_CS2_DEVICEOPTION_OUTPUT_FILTER, true },
    { RS_CS2_DEVICEOPTION_HIGH_DPI, true },
    { RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH, true },
    /* The renderer pick. Persisted: it is the renderer a launch with no
     * renderer flag starts with. A flag wins over it -- see
     * RS_CS2Host_RendererRequest. */
    { RS_CS2_DEVICEOPTION_RENDERER, true },
    /* Dual-core: a device preference like the renderer it qualifies. */
    { RS_CS2_DEVICEOPTION_DUAL_CORE, true },
};

static const struct OptionSpec game_option_spec[] = {
    { RS_CS2_GAMEOPTION_HIDE_ROOFS, true },   /* 1 */
    { RS_CS2_GAMEOPTION_MUSIC_VOLUME, true }, /* 7 */
    { RS_CS2_GAMEOPTION_SOUND_VOLUME, true }, /* 8 */
    { RS_CS2_GAMEOPTION_AREA_VOLUME, true },  /* 9 */
};

static const struct OptionSpec*
option_spec(
    int kind,
    int option_id)
{
    const struct OptionSpec* table;
    size_t count;

    if( kind == RS_CS2_OPTION_DEVICE )
    {
        table = device_option_spec;
        count = sizeof(device_option_spec) / sizeof(device_option_spec[0]);
    }
    else if( kind == RS_CS2_OPTION_GAME )
    {
        table = game_option_spec;
        count = sizeof(game_option_spec) / sizeof(game_option_spec[0]);
    }
    else
        return NULL;

    for( size_t i = 0; i < count; i++ )
        if( table[i].id == option_id )
            return &table[i];
    return NULL;
}

int
RS_CS2Host_ClientOptionKind(int option_id)
{
    if( option_spec(RS_CS2_OPTION_DEVICE, option_id) )
        return RS_CS2_OPTION_DEVICE;
    if( option_spec(RS_CS2_OPTION_GAME, option_id) )
        return RS_CS2_OPTION_GAME;
    return -1;
}

int
RS_CS2Host_OptionPersists(
    int kind,
    int option_id)
{
    const struct OptionSpec* spec = option_spec(kind, option_id);

    return spec && spec->persist;
}

/* Whether an option id is one of the four the mixer follows. */
static bool
option_is_volume(
    int kind,
    int option_id)
{
    if( kind == RS_CS2_OPTION_GAME )
        return option_id == RS_CS2_GAMEOPTION_MUSIC_VOLUME ||
               option_id == RS_CS2_GAMEOPTION_SOUND_VOLUME ||
               option_id == RS_CS2_GAMEOPTION_AREA_VOLUME;
    return kind == RS_CS2_OPTION_DEVICE && option_id == RS_CS2_DEVICEOPTION_MASTER_VOLUME;
}

int
RS_CS2Host_OptionDefault(
    int kind,
    int option_id)
{
    /*
     * The client boots muted, and it is the master gain that does it.
     *
     * A deliberate divergence from the reference, which comes up at full
     * volume. Muting at the master rather than zeroing all four is what makes
     * one click on interface 116's master mute icon enough to get the
     * reference's mix back -- the three per-bus volumes below keep their full
     * default, so nothing has to be dragged up afterwards.
     *
     * Nothing here is "the mixer is off": App_Init seeds the backend from this
     * value and the panel seeds its varps from it too, so a muted client looks
     * muted rather than showing full sliders over a silent mixer. The moment
     * the player raises it, game/rs_prefs.c writes the new value out and the
     * next launch is no longer muted.
     */
    if( kind == RS_CS2_OPTION_DEVICE && option_id == RS_CS2_DEVICEOPTION_MASTER_VOLUME )
        return 0;
    /* Unscaled. Zero would be the table's answer otherwise, and this id is a
     * divisor — a canvas computed from a 0% scale is not a smaller canvas, it
     * is a division by zero. */
    if( kind == RS_CS2_OPTION_DEVICE && option_id == RS_CS2_DEVICEOPTION_UI_SCALE )
        return RS_CS2_UI_SCALE_MIN;
    /* Interface scaling mode (option 15) is deliberately NOT special-cased:
     * its default is Nearest, value 0 in enum_4033, which is the zero below.
     * The cache presents Bicubic as the initial selection; this client does
     * not follow it -- scaled pixel art should stay sharp until the player
     * asks for smoothing. */
    /* Full volume for the per-bus ones: an option nothing has written must not
     * read back as silence, or unmuting would restore nothing. Every other
     * option is zero, which is CS2's answer for an option no script has set. */
    return option_is_volume(kind, option_id) ? 100 : 0;
}

static int*
option_table(
    struct RS_CS2Host* host,
    int kind)
{
    switch( kind )
    {
    case RS_CS2_OPTION_GAME:
        return host->game_options;
    case RS_CS2_OPTION_DEVICE:
        return host->device_options;
    default:
        return NULL;
    }
}

int
RS_CS2Host_GetOption(
    struct RS_CS2Host const* host,
    int kind,
    int option_id)
{
    int const* table;

    if( option_id < 0 || option_id >= RS_CS2_OPTION_MAX )
        return 0;
    assert(host);
    table = option_table((struct RS_CS2Host*)host, kind);
    return table ? table[option_id] : 0;
}

void
RS_CS2Host_SetOption(
    struct RS_CS2Host* host,
    int kind,
    int option_id,
    int value)
{
    int* table;

    if( option_id < 0 || option_id >= RS_CS2_OPTION_MAX )
        return;
    assert(host);
    table = option_table(host, kind);
    if( !table )
        return;
    if( option_is_volume(kind, option_id) )
        value = clamp_percent(value);
    /* script_3054 clamps before it writes, so a value out of range here came
     * from somewhere that does not — a hand-edited preferences file, or the
     * generic CLIENTOPTION_SET spelling. Clamp it in the store rather than
     * trust the caller: everything downstream divides by it. */
    if( kind == RS_CS2_OPTION_DEVICE && option_id == RS_CS2_DEVICEOPTION_UI_SCALE )
    {
        if( value < RS_CS2_UI_SCALE_MIN )
            value = RS_CS2_UI_SCALE_MIN;
        if( value > RS_CS2_UI_SCALE_MAX )
            value = RS_CS2_UI_SCALE_MAX;
        if( table[option_id] != value )
            host->client_scale_dirty = true;
    }
    if( kind == RS_CS2_OPTION_DEVICE &&
        (option_id == RS_CS2_DEVICEOPTION_CLIENT_FIT ||
         option_id == RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT ||
         option_id == RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH ||
         option_id == RS_CS2_DEVICEOPTION_OUTPUT_FILTER ||
         option_id == RS_CS2_DEVICEOPTION_HIGH_DPI) )
    {
        int max = RS_CS2_OUTPUT_FILTER_MAX;
        if( option_id == RS_CS2_DEVICEOPTION_CLIENT_FIT )
            max = RS_CS2_CLIENT_FIT_MAX;
        else if( option_id == RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT )
            max = RS_CS2_MAX_PIXEL_HEIGHT_MAX;
        else if( option_id == RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH )
            max = RS_CS2_MAX_PIXEL_WIDTH_MAX;
        else if( option_id == RS_CS2_DEVICEOPTION_HIGH_DPI )
            max = RS_CS2_HIGH_DPI_MAX;
        if( value < 0 )
            value = 0;
        if( value > max )
            value = max;
        /* The limit is "off" or a real size: a limit of 12 rows would be a
         * frame nobody could read, and it is one bad preferences line away. */
        if( option_id == RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT && value > 0 &&
            value < RS_CS2_MAX_PIXEL_HEIGHT_MIN )
            value = RS_CS2_MAX_PIXEL_HEIGHT_MIN;
        if( option_id == RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH && value > 0 &&
            value < RS_CS2_MAX_PIXEL_WIDTH_MIN )
            value = RS_CS2_MAX_PIXEL_WIDTH_MIN;
        /* The filter only changes how the finished frame is sampled, never a
         * size, so it raises nothing. */
        if( option_id != RS_CS2_DEVICEOPTION_OUTPUT_FILTER && table[option_id] != value )
            host->client_scale_dirty = true;
    }
    if( kind == RS_CS2_OPTION_DEVICE &&
        (option_id == RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF || option_id == RS_CS2_DEVICEOPTION_TELEMETRY_OFF) )
        value = value != 0 ? 1 : 0;
    if( kind == RS_CS2_OPTION_DEVICE && option_id == RS_CS2_DEVICEOPTION_RENDERER )
    {
        if( value < RS_CS2_RENDERER_LAUNCH_DEFAULT )
            value = RS_CS2_RENDERER_LAUNCH_DEFAULT;
        /* Not clamped to the last kind: a value past it names some other
         * renderer (a newer build's), and the launch's own is the honest
         * stand-in for that, not whichever renderer happens to be listed last. */
        if( value > RS_CS2_RENDERER_MAX )
            value = RS_CS2_RENDERER_LAUNCH_DEFAULT;
    }
    if( kind == RS_CS2_OPTION_DEVICE && option_id == RS_CS2_DEVICEOPTION_DUAL_CORE )
        value = value != 0 ? 1 : 0;
    if( kind == RS_CS2_OPTION_DEVICE &&
        option_id == RS_CS2_DEVICEOPTION_UI_SCALE_MODE )
    {
        if( value < RS_CS2_UI_SCALE_MODE_NEAREST )
            value = RS_CS2_UI_SCALE_MODE_NEAREST;
        if( value > RS_CS2_UI_SCALE_MODE_BICUBIC )
            value = RS_CS2_UI_SCALE_MODE_BICUBIC;
    }
    table[option_id] = value;
    if( !option_is_volume(kind, option_id) )
        return;
    if( option_id == RS_CS2_GAMEOPTION_MUSIC_VOLUME && kind == RS_CS2_OPTION_GAME )
        host->volume_music = value;
    else if( option_id == RS_CS2_GAMEOPTION_SOUND_VOLUME && kind == RS_CS2_OPTION_GAME )
        host->volume_sounds = value;
    else if( option_id == RS_CS2_GAMEOPTION_AREA_VOLUME && kind == RS_CS2_OPTION_GAME )
        host->volume_area_sounds = value;
    host->audio_settings_dirty = true;
}

int
RS_CS2Host_UiScalePercent(
    struct RS_CS2Host const* host)
{
    int value;

    assert(host);
    value = host->device_options[RS_CS2_DEVICEOPTION_UI_SCALE];
    if( value < RS_CS2_UI_SCALE_MIN )
        return RS_CS2_UI_SCALE_MIN;
    if( value > RS_CS2_UI_SCALE_MAX )
        return RS_CS2_UI_SCALE_MAX;
    return value;
}

void
RS_CS2Host_SetDeviceStatus(
    struct RS_CS2Host* host,
    int battery_percent,
    int battery_charging,
    int network_kind)
{
    assert(host);
    /* -1 is a reading, not an error: the device cannot see its battery. */
    if( battery_percent < -1 )
        battery_percent = -1;
    if( battery_percent > 100 )
        battery_percent = 100;
    if( network_kind < RS_CS2_NETWORK_NONE || network_kind > RS_CS2_NETWORK_CELLULAR )
        network_kind = RS_CS2_NETWORK_NONE;
    host->battery_percent = battery_percent;
    host->battery_charging = battery_charging ? 1 : 0;
    host->network_kind = network_kind;
}

void
RS_CS2Host_SetRendererStatus(
    struct RS_CS2Host* host,
    int active,
    unsigned available,
    int refused,
    int default_kind,
    bool launch_flagged)
{
    assert(host);
    assert(active >= 0);
    assert(available & (1u << (unsigned)active));
    assert(refused >= RS_CS2_RENDERER_LAUNCH_DEFAULT);
    assert(refused <= RS_CS2_RENDERER_MAX);
    assert(default_kind >= 0);
    assert(default_kind < RS_CS2_RENDERER_MAX);
    host->renderer_active = active;
    host->renderer_available = available;
    host->renderer_refused = refused;
    host->renderer_default = default_kind;
    host->renderer_launch_flagged = launch_flagged;
}

int
RS_CS2Host_RendererRequest(struct RS_CS2Host const* host)
{
    assert(host);
    if( host->renderer_page_request )
        return host->renderer_page_request;
    /* The store holds the saved pick from the moment preferences load, but a
     * flagged launch has not been asked for it: only a pick made this session
     * moves the renderer away from the flag's. */
    if( host->renderer_launch_flagged && !host->renderer_picked )
        return RS_CS2_RENDERER_LAUNCH_DEFAULT;
    return host->device_options[RS_CS2_DEVICEOPTION_RENDERER];
}

int
RS_CS2Host_FrameRateCapFps(
    struct RS_CS2Host const* host)
{
    int value;

    assert(host);
    value = host->device_options[RS_CS2_DEVICEOPTION_FPS_CAP];
    /* 0 is the untouched default and 999 is what the Unlimited row writes;
     * both mean "do not pace the screen". A value the dropdown cannot produce
     * is not second-guessed beyond that -- the rows are 15/20/30/60. */
    if( value <= 0 || value >= 250 )
        return 0;
    return value;
}

int
RS_CS2Host_UiScaleMode(
    struct RS_CS2Host const* host)
{
    int value;

    assert(host);
    value = host->device_options[RS_CS2_DEVICEOPTION_UI_SCALE_MODE];
    if( value < RS_CS2_UI_SCALE_MODE_NEAREST )
        return RS_CS2_UI_SCALE_MODE_NEAREST;
    if( value > RS_CS2_UI_SCALE_MODE_BICUBIC )
        return RS_CS2_UI_SCALE_MODE_BICUBIC;
    return value;
}

bool
RS_CS2Host_TakeAudioSettings(
    struct RS_CS2Host* host,
    struct RS_CS2AudioSettings* out)
{
    assert(host);
    if( !host->audio_settings_dirty )
        return false;
    assert(out);
    out->master = host->device_options[RS_CS2_DEVICEOPTION_MASTER_VOLUME];
    out->music = host->game_options[RS_CS2_GAMEOPTION_MUSIC_VOLUME];
    out->sounds = host->game_options[RS_CS2_GAMEOPTION_SOUND_VOLUME];
    out->area_sounds = host->game_options[RS_CS2_GAMEOPTION_AREA_VOLUME];
    host->audio_settings_dirty = false;
    return true;
}

void
RS_CS2Host_SyncAudioVarp(
    struct RS_CS2Host* host,
    int varp_id)
{
    int value;

    assert(host);
    assert(host->varps);
    switch( varp_id )
    {
    case RS_CS2_VARP_MASTER_VOLUME:
        value = clamp_percent(VarPManager_GetVarp(host->varps, varp_id));
        host->device_options[RS_CS2_DEVICEOPTION_MASTER_VOLUME] = value;
        break;
    case RS_CS2_VARP_MUSIC_VOLUME:
        value = clamp_percent(VarPManager_GetVarp(host->varps, varp_id));
        host->game_options[RS_CS2_GAMEOPTION_MUSIC_VOLUME] = value;
        host->volume_music = value;
        break;
    case RS_CS2_VARP_SOUND_VOLUME:
        value = clamp_percent(VarPManager_GetVarp(host->varps, varp_id));
        host->game_options[RS_CS2_GAMEOPTION_SOUND_VOLUME] = value;
        host->volume_sounds = value;
        break;
    case RS_CS2_VARP_AREA_VOLUME:
    case RS_CS2_VARP_AREA_OVERRIDE_ENABLED:
    case RS_CS2_VARP_AREA_OVERRIDE_VOLUME:
        value = VarPManager_GetVarp(host->varps, RS_CS2_VARP_AREA_OVERRIDE_ENABLED) == 1
                    ? VarPManager_GetVarp(host->varps, RS_CS2_VARP_AREA_OVERRIDE_VOLUME)
                    : VarPManager_GetVarp(host->varps, RS_CS2_VARP_AREA_VOLUME);
        value = clamp_percent(value);
        host->game_options[RS_CS2_GAMEOPTION_AREA_VOLUME] = value;
        host->volume_area_sounds = value;
        break;
    default:
        return;
    }
    host->audio_settings_dirty = true;
}

bool
RS_CS2Host_TakeTriggerOp(struct RS_CS2Host* host, struct RS_CS2TriggerOp* out)
{
    assert(host && out);
    while( host->trigger_op_count > 0 )
    {
        struct RS_CS2TriggerOp next = host->trigger_op[host->trigger_op_head];
        host->trigger_op_head = (host->trigger_op_head + 1) % RS_CS2_HOST_TRIGGER_OP_MAX;
        host->trigger_op_count--;
        if( UITree_ResolveRef(host->tree, next.ref) < 0 ) continue;
        *out = next;
        return true;
    }
    return false;
}

static int
rs_cs2_triggeroplocal_push(struct RS_CS2Host* host,
    const struct CS2VM_HostRequest_IF_SCRIPT_TRIGGER* request)
{
    assert(host);
    assert(request);
    if( host->triggeroplocal_count >= RS_CS2_HOST_TRIGGEROPLOCAL_MAX )
        return CS2VM_EXECNO_ERROR;
    if( request->count < 0 || request->count > 16 ) return CS2VM_EXECNO_ERROR;
    for( int i=0; i<request->count; ++i )
        if( request->signature->text[i] != 'i' &&
            (!request->strings[i] || request->strings[i]->len >= 256) )
            return CS2VM_EXECNO_ERROR;
    if( !host->triggeroplocal )
    {
        host->triggeroplocal = ToriMem_Calloc(
            ToriMem_Script(), RS_CS2_HOST_TRIGGEROPLOCAL_MAX, sizeof(*host->triggeroplocal));
        assert(host->triggeroplocal);
    }
    int slot=(host->triggeroplocal_head+host->triggeroplocal_count) % RS_CS2_HOST_TRIGGEROPLOCAL_MAX;
    struct RS_CS2TriggerOpLocal* out=&host->triggeroplocal[slot];
    memset(out,0,sizeof(*out));
    out->component_id=request->component_id;
    out->sub=request->sub;
    out->child=request->child;
    out->crc=request->crc;
    for( int i=0; i<request->count; ++i )
    {
        out->signature[i]=request->signature->text[i];
        out->values[i]=request->values[i];
        if( request->signature->text[i] != 'i' )
            snprintf(out->strings[i],sizeof(out->strings[i]),"%s",request->strings[i]->text);
    }
    {
        int32_t target = UITree_FindByComponentId(rs_cs2_tree(host), request->component_id);
        if( target >= 0 && request->sub >= 0 )
        {
            int32_t child = UITree_FindDynamicChildBySubid(host->tree, target, request->sub);
            if( child >= 0 )
                target = child;
        }
        /* The node the op was raised on, by incarnation: a later remount
         * must not deliver the op to whatever recycled the slot. */
        out->ref = UITree_RefAt(host->tree, target);
    }
    host->triggeroplocal_count++;
    return CS2VM_EXECNO_OK;
}

bool
RS_CS2Host_TakeTriggerOpLocal(struct RS_CS2Host* host, struct RS_CS2TriggerOpLocal* out)
{
    assert(host);
    assert(out);
    while( host->triggeroplocal_count > 0 )
    {
        struct RS_CS2TriggerOpLocal next = host->triggeroplocal[host->triggeroplocal_head];
        host->triggeroplocal_head = (host->triggeroplocal_head + 1) % RS_CS2_HOST_TRIGGEROPLOCAL_MAX;
        host->triggeroplocal_count--;
        if( UITree_ResolveRef(host->tree, next.ref) < 0 ) continue;
        *out = next;
        return true;
    }
    return false;
}

/* =========================================================================
 * IF3 text-entry fields (component type 12)
 *
 * See the header for the split: the node and the caret position live on the
 * tree, the measuring and the hook dispatch live here because only this side
 * holds the font provider and the main queue the hooks are posted on.
 * ========================================================================= */

/* Would `text` still fit the field's line? The cap is the wrapping width the
 * script set (`cc_input_setlinewrappingwidth`), or the node's own resolved
 * width when it set none.
 *
 * Measured with the same markup-aware walk PARAWIDTH uses, and for the same
 * reason: it is the width the renderer will DRAW. A name pasted with a colour
 * tag would otherwise be refused for glyphs that never appear. */
static int
rs_cs2_input_fits(
    struct RS_CS2Host* host,
    struct UITree const* tree,
    int node,
    char const* text)
{
    struct ToriRS_Font* font;
    int limit;

    assert(host);
    assert(node >= 0);
    assert(text);
    font = rs_cs2_provider(host)
               ? CacheProvider_FontGet(rs_cs2_provider(host), UITree_CompRsText(tree, node)->font_id)
               : NULL;
    /* No font yet means no measurement, and a field that refuses every key
     * until its font loads is worse than one that accepts a line slightly too
     * long for a frame. Fonts are resident by the time a panel is clickable. */
    if( !font )
        return 1;
    limit = UITree_CompRsText(tree, node)->input_wrap_width;
    if( limit <= 0 )
        UITree_LayoutGetBounds(tree, node, NULL, NULL, &limit, NULL);
    if( limit <= 0 )
        return 1;
    return rs_cs2_measure_span(font->draw_width, text, (int)strlen(text)) <= limit;
}

/* The focused field when eligible for keyboard input; logical focus is separate. */
static int
rs_cs2_input_focused_node(struct RS_CS2Host* host, struct UITreeHost const* ui_host)
{
    struct UITree* tree = rs_cs2_tree(host);
    int const com_id = UITree_InputFocusId(tree);
    int32_t idx;

    if( com_id < 0 )
        return -1;
    idx = UITree_FindByComponentId(tree, com_id);
    if( idx < 0 || UITree_NodeOrAncestorDisplayHidden(tree, idx) ||
        !UITree_NodeNativeInputPresent(tree, ui_host, idx) )
        return -1;
    return idx;
}

/* Run one of the field's own hooks. A copy first, because the script may
 * rebuild the very component the hook lives in -- the hiscores lookup deletes
 * and re-creates the search box from inside `torirs_hiscores_from_text`. */
static void
rs_cs2_input_dispatch(
    struct RS_CS2Host* host,
    int com_id,
    enum UITreeHookKind kind)
{
    struct UITree* tree = rs_cs2_tree(host);
    int32_t const idx = UITree_FindByComponentId(tree, com_id);
    struct UITreeRuntimeScriptHook hook;
    struct UITreeRuntimeScriptHook copy;

    if( idx < 0 )
        return;
    hook = UITree_Hook(tree, idx, kind);
    if( !UITree_HookIsSet(&hook) )
        return;
    UITree_HookInitCopy(&copy, &hook);
    RS_CS2_DispatchHook(host, com_id, &copy);
    UITree_HookClear(&copy);
}

int
RS_CS2_InputFocusId(struct RS_CS2Host* host)
{
    assert(host);
    return UITree_InputFocusId(rs_cs2_tree(host));
}

void
RS_CS2_InputSetFocus(
    struct RS_CS2Host* host,
    int com_id)
{
    int lost;

    assert(host);
    lost = UITree_InputSetFocusId(rs_cs2_tree(host), com_id);
    if( lost >= 0 )
        rs_cs2_input_dispatch(host, lost, UITREE_HOOK_ON_INPUT_FOCUS_CHANGED);
}

int
RS_CS2_InputKey(
    struct RS_CS2Host* host,
    struct UITreeHost const* ui_host,
    int key_typed,
    int key_pressed)
{
    int node;
    struct UITree* tree;
    char const* text;
    char edited[UITREE_INPUT_TEXT_MAX];
    int caret;
    int next_caret;
    int length;
    int com_id;

    assert(host);
    node = rs_cs2_input_focused_node(host, ui_host);
    if( node < 0 )
        return 0;
    tree = rs_cs2_tree(host);
    com_id = UITree_CompComponentId(tree, node);
    text = UITree_CompRsText(tree, node)->text ? UITree_CompRsText(tree, node)->text : "";
    length = (int)strlen(text);
    caret = UITree_CompRsText(tree, node)->caret;
    if( caret < 0 || caret > length )
        caret = length;
    next_caret = caret;

    /* Enter: submit, THEN release the caret -- the rev-239 input manager's own
     * order (class153, key 84: fire the submit hook, then method5041, which
     * fires the focus-changed hook). The reverse order used to be required
     * here, but only because the two slots were swapped: the lookup lived in the
     * slot blur fires. `torirs_hiscores_from_text` is the submit handler and runs
     * the lookup; `torirs_hiscores_input_guard` is the focus-changed one. */
    if( key_typed == TORIRS_OSRSKEY_ENTER )
    {
        rs_cs2_input_dispatch(host, com_id, UITREE_HOOK_ON_INPUT_SUBMIT);
        RS_CS2_InputSetFocus(host, -1);
        return 1;
    }
    /* Escape abandons the edit. It still counts as a focus change -- the field
     * is no longer being typed into and the panel has to know -- and the cache
     * registers no abort handler anywhere for the "throw the text away"
     * reading to hang off. */
    if( key_typed == TORIRS_OSRSKEY_ESCAPE )
    {
        RS_CS2_InputSetFocus(host, -1);
        return 1;
    }
    if( key_typed == TORIRS_OSRSKEY_LEFT )
    {
        /* The focused node itself, not a lookup by its id: a dynamic input
         * with no id of its own would look up as -1. */
        if( caret > 0 )
            (void)UITree_SetInputCaretAt(tree, (int32_t)((node)), caret - 1);
        UITree_MarkNodeDirty(tree, (int32_t)((node)));
        return 1;
    }
    if( key_typed == TORIRS_OSRSKEY_RIGHT )
    {
        if( caret < length )
            (void)UITree_SetInputCaretAt(tree, (int32_t)((node)), caret + 1);
        UITree_MarkNodeDirty(tree, (int32_t)((node)));
        return 1;
    }

    if( key_typed == TORIRS_OSRSKEY_BACKSPACE || key_typed == TORIRS_OSRSKEY_DELETE )
    {
        int const cut = key_typed == TORIRS_OSRSKEY_BACKSPACE ? caret - 1 : caret;
        if( cut < 0 || cut >= length )
            return 1;
        memcpy(edited, text, (size_t)cut);
        memcpy(edited + cut, text + cut + 1, (size_t)(length - cut - 1));
        edited[length - 1] = '\0';
        next_caret = cut;
    }
    else if( key_typed < 0 && key_pressed >= 32 && key_pressed < 127 )
    {
        if( length + 1 >= (int)sizeof(edited) )
            return 1;
        memcpy(edited, text, (size_t)caret);
        edited[caret] = (char)key_pressed;
        memcpy(edited + caret + 1, text + caret, (size_t)(length - caret));
        edited[length + 1] = '\0';
        if( !rs_cs2_input_fits(host, tree, node, edited) )
            return 1;
        next_caret = caret + 1;
    }
    else
    {
        /* Consumed and ignored: a modifier, an F-key, an arrow this field does
         * not move for. See the header for why "ignored" still means consumed. */
        return 1;
    }

    UITree_SetTextAt(tree, UITree_FindByComponentId(tree, com_id), edited);
    UITree_SetInputCaretAt(tree, UITree_FindByComponentId(tree, com_id), next_caret);
    rs_cs2_input_dispatch(host, com_id, UITREE_HOOK_ON_INPUT_UPDATE);
    return 1;
}

void
RS_CS2Host_ResetSocialForLogin(struct RS_CS2Host* host)
{
    assert(host);
    assert(host->social);
    /* The friend and ignore lists too (deob Statics.method9200 ->
     * class58.method1166): the next session's lists arrive as changes to an
     * empty list, and its first friend list is not a run of world changes. */
    RS_Social_ResetForLogin(host->social);
    /* A CS1 revision has no friends chat to drop. */
    if( host->tables )
        RS_FriendsChat_Init(&host->tables->friends_chat);
    RS_ClanStore_Reset(&host->clan, false);
    memset(host->stockmarket, 0, sizeof(host->stockmarket));
    host->trading_post.present = false;
    host->trading_post.count = 0;
}

static void
rs_cs2_trigger_lists_free(struct RS_CS2TriggerLists* lists);

void
RS_CS2Host_Free(struct RS_CS2Host* host)
{
    assert(host);
    RS_CS2TaskPool_Free(&host->run_task_pool);
    RS_CS2TaskPool_Free(&host->timer_task_pool);
    RS_CS2TaskPool_Free(&host->wait_task_pool);
    RS_CS2ClientState_Free(&host->client);
    RS_ClanStore_Free(&host->clan);
    RS_GroupStore_Free(&host->groups);
    ToriMem_Free(ToriMem_Script(), host->trading_post.offers);
    memset(&host->trading_post, 0, sizeof(host->trading_post));
    ToriMem_Free(ToriMem_Script(), host->triggeroplocal);
    host->triggeroplocal = NULL;
    host->triggeroplocal_count = 0;
    host->triggeroplocal_head = 0;
    CS2TextTemplate_BufFree(&host->text_template);
    RS_WorldMap_Free(host->worldmap);
    host->worldmap = NULL;
    ToriMem_Free(ToriMem_Script(), host->item_search_results);
    host->item_search_results = NULL;
    host->item_search_count = 0;
    host->item_search_cap = 0;
    host->item_search_index = 0;
    ToriMem_Free(ToriMem_Script(), host->db_find_rows);
    host->db_find_rows = NULL;
    host->db_find_count = 0;
    host->db_find_cursor = 0;
    ToriMem_Free(ToriMem_Script(), host->inv_transmit_hooks);
    host->inv_transmit_hooks = NULL;
    host->inv_transmit_hook_count = 0;
    host->inv_transmit_hook_cap = 0;
    ToriMem_Free(ToriMem_Script(), host->var_transmit_hooks);
    host->var_transmit_hooks = NULL;
    host->var_transmit_hook_count = 0;
    host->var_transmit_hook_cap = 0;
    ToriMem_Free(ToriMem_Script(), host->stat_transmit_hooks);
    host->stat_transmit_hooks = NULL;
    host->stat_transmit_hook_count = 0;
    host->stat_transmit_hook_cap = 0;
    /* After the tables that borrow from it. */
    rs_cs2_trigger_lists_free(&host->trigger_lists);
    ToriMem_Free(ToriMem_Script(), host->tables);
    host->tables = NULL;
}

void
RS_CS2Host_SetBridge(
    struct RS_CS2Host* host,
    struct UITreeSceneBridge* bridge)
{
    assert(host);
    assert(bridge);
    host->bridge = bridge;
}

void
RS_CS2Host_SetCameraAngles(
    struct RS_CS2Host* host,
    int angle_x,
    int angle_y)
{
    assert(host);
    /* A snap the app has not picked up yet is the newer value of the two — the
     * script wrote it this tick and the camera it would be mirrored from still
     * holds last tick's angles. Leave it alone until it has been consumed. */
    if( host->cam_angle_forced )
        return;
    host->cam_angle_x = angle_x;
    host->cam_angle_y = angle_y & 0x7ff;
    host->cam_yaw = host->cam_angle_y;
}

bool
RS_CS2Host_TakeCameraForce(
    struct RS_CS2Host* host,
    int* out_angle_x,
    int* out_angle_y)
{
    assert(host);
    if( !host->cam_angle_forced )
        return false;
    host->cam_angle_forced = false;
    if( out_angle_x )
        *out_angle_x = host->cam_angle_x;
    if( out_angle_y )
        *out_angle_y = host->cam_angle_y;
    return true;
}

void
RS_CS2Host_Tick(struct RS_CS2Host* host)
{
    assert(host);
    host->client_clock++;
    /* The friend login/logout notices due by now, every client cycle as the
     * reference prints them (class58.method1165 from the in-game loop). A
     * host with no social store or chatbox (a script harness) has none. */
    if( host->social && host->chat )
    {
        char text[RS_CHAT_TEXT_LEN];

        while( RS_Social_TakeDueNotice(host->social, host->client_clock, text, (int)sizeof(text)) )
            RS_CS2Host_ChatAdd(host, RS_CHAT_TYPE_PRIVATE_SYSTEM, "", NULL, text);
    }
}

/* =========================================================================
 * Inventory
 * ========================================================================= */

static int
exec_inv_size(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int inv_id)
{
    int size;

    assert(host);
    assert(thread);
    if( inv_id < 0 )
        return CS2VM2_PushInt(thread, 0);
    /* INV_SIZE reads the immutable inventory type, not the live container: a
     * script can ask before UPDATE_INV_FULL has created it (the equipment and
     * inventory onLoads both do). */
    size = CfgStore_InvSize(rs_cs2_store(host), inv_id);
    /* 0: the cache has no record for this id. A server with invs of its own
     * -- server-only shops sized with `size=` -- states their
     * size only on the wire, as UPDATE_INV_FULL's capacity, so that container
     * is the one place the client can learn it. Without this,
     * `shop_main_init` built `inv_size($shop)` = 0 cells and the Ardougne
     * silver stall opened empty. */
    if( size <= 0 && host->invs )
        size = InvManager_Size(host->invs, inv_id);
    return CS2VM2_PushInt(thread, size);
}

static int
rs_cs2_inv_get_obj(
    struct RS_CS2Host* host,
    int inv_id,
    int slot)
{
    int obj;
    assert(host);
    assert(host->invs);
    if( inv_id < 0 || slot < 0 )
        return -1;
    obj = InvManager_GetObj(host->invs, inv_id, slot);
    /* Scripts expect -1 for empty (reference INV_GETOBJ pushes -1 when the
     * inv or slot has no item); InvManager's empty sentinel is -1 too, and
     * obj 0 (Dwarf remains) is a real item. */
    if( obj <= INV_MANAGER_EMPTY_OBJ_ID )
        return -1;
    return obj;
}

static int
rs_cs2_inv_get_num(
    struct RS_CS2Host* host,
    int inv_id,
    int slot)
{
    assert(host);
    assert(host->invs);
    if( inv_id < 0 || slot < 0 )
        return 0;
    return InvManager_GetNum(host->invs, inv_id, slot);
}

static int
rs_cs2_inv_total(
    struct RS_CS2Host* host,
    int inv_id,
    int item_id)
{
    assert(host);
    assert(host->invs);
    if( inv_id < 0 || item_id < 0 )
        return 0;
    return InvManager_Total(host->invs, inv_id, item_id);
}

/* =========================================================================
 * Exec handlers
 * ========================================================================= */

static int
exec_push_script(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int script_id)
{
    struct CacheProvider* provider = rs_cs2_provider(host);
    struct CS2VM2_Script* script = NULL;

    (void)exact_request;
    /* Prepared from the LRU, or decoded and prepared now from the resident
     * archive: a gosub never waits (CacheProvider_ClientScriptGet). */
    script = CacheProvider_ClientScriptGet(provider, script_id);
    if( !script )
    {
        /* A script the cache does not have. The reference's gosub
         * dereferences the null Statics.method6974 answers (Statics.java
         * 25999); its interpreter's catch reports the call chain and ends the
         * script (26230). The caller expects return values nobody can make
         * up, so this is the same error. */
        TORIRS_ERR("RS_CS2Host: gosub to script %d, which the cache does not have\n", script_id);
        return CS2VM_EXECNO_ERROR;
    }
    return CS2VM2_PushCallScript(thread, script);
}

/*
 * PARAHEIGHT / PARAWIDTH: text measured with a font, which never waits. The
 * reference measures with the font's metrics, resident from boot (deob
 * Statics.java 54355-54380: archive 13's record, class3); here the loaded
 * font's widths, or, when the font (glyph sprites and all) is not loaded yet,
 * the same widths decoded now from the resident metrics
 * (CacheProvider_FontWidthsResident). A font the cache does not have
 * measures 0.
 */
static int
exec_para_height(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int font_id,
    int max_width,
    char const* request_text,
    int is_width)
{
    int result = 0;
    size_t len = 0;
    /* Measured as the reference measures it: expanded first (Statics.java
     * 54365, 54378). */
    char const* text =
        rs_cs2_expand_text(host, request_text, request_text ? strlen(request_text) : 0, &len);
    if( text[0] != '\0' )
    {
        struct CacheProvider* provider = rs_cs2_provider(host);
        struct ToriRS_Font* font = CacheProvider_FontGet(provider, font_id);
        int widths[256];
        int const* draw_width = NULL;

        if( font )
            draw_width = font->draw_width;
        else if( CacheProvider_FontWidthsResident(provider, font_id, widths) )
            draw_width = widths;
        if( draw_width )
        {
            result = is_width ? rs_cs2_font_wrap_max_line_width(draw_width, text, max_width)
                              : rs_cs2_font_wrap_line_count(draw_width, text, max_width);
            /* TORIRS_PARA_DEBUG=1 prints the measured string with the number
             * that came back. It is the only way to tell a wrap that measured
             * wrong from a string that arrived wrong — the Ancient Curses
             * tooltips looked like the first and were the second, and one line
             * of this said so. Read once: this runs inside interface builds. */
            static int para_debug = -1;
            if( para_debug < 0 )
                para_debug = ToriTelemetry_DebugEnv("TORIRS_PARA_DEBUG") != NULL;
            if( para_debug )
                TORIRS_LOG("para%s: font=%d max_w=%d %s -> %d  \"%s\"\n",
                        is_width ? "width" : "height", font_id, max_width,
                        font ? "loaded" : "metrics", result, text);
        }
    }
    return CS2VM2_PushInt(thread, result);
}

/*
 * Learn which varp a colour row is about, from the read hub reading it.
 *
 * `settings_get_colour` (script_4181) is a switch from setting id to
 * `calc(%var<n> - 1)` and is the ONLY statement of that mapping anywhere --
 * the setting struct does not carry the varp, and the row builder never names
 * it. So the mapping is taken from the hub doing its job: the read that runs
 * inside a frame of that script, with the setting id still sitting in its
 * first local, IS the answer for that id.
 *
 * The timing works out on its own. Clientscript 4182 -- the colour row's own
 * builder -- calls the hub twice while laying the row out, so every row on
 * screen has taught this table before its swatch exists to be clicked.
 *
 * Cheap by construction: a script id compare, and only after the frame is in
 * hand for the common case of an ordinary varp read somewhere else.
 */
static void
rs_cs2_settings_note_colour_varp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int varp_id)
{
    struct CS2VM2_Frame* frame;
    int setting_id;
    int i;

    assert(host);
    assert(vm);
    /* An id of 0 is the feature switched off, and an empty frame stack is a VM
     * that could not push one -- neither is a caller's mistake. */
    if( host->script_settings_colour_get <= 0 || vm->frame_sp <= 0 )
        return;
    frame = vm->frames[vm->frame_sp - 1];
    if( !frame || !frame->script )
        return;
    if( frame->script->script_id != host->script_settings_colour_get )
        return;
    if( frame->script->int_argument_count < 1 )
        return;

    setting_id = frame->int_locals[0];
    for( i = 0; i < host->settings_colour_count; i++ )
    {
        if( host->settings_colour_setting[i] != setting_id )
            continue;
        host->settings_colour_varp[i] = varp_id;
        return;
    }
    if( host->settings_colour_count >= RS_CS2_HOST_SETTINGS_COLOURS_MAX )
    {
        /* Once: the hub is called per row per rebuild, so a full table would
         * otherwise say so several hundred times a panel open. */
        static int reported = 0;
        if( !reported )
        {
            reported = 1;
            TORIRS_ERR("settings: colour-row table full at %d; setting %d cannot be picked\n",
                RS_CS2_HOST_SETTINGS_COLOURS_MAX,
                setting_id);
        }
        return;
    }
    i = host->settings_colour_count++;
    host->settings_colour_setting[i] = setting_id;
    host->settings_colour_varp[i] = varp_id;
}

/* The number-input twin of rs_cs2_settings_note_colour_varp, watching
 * `settings_get_number_input` instead. Kept as its own function rather than a
 * parameterised one: the two tables are different sizes and the shared version
 * would take four arguments to say which, for no reader's benefit. */
static void
rs_cs2_settings_note_number_varp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int varp_id)
{
    struct CS2VM2_Frame* frame;
    int setting_id;
    int i;

    assert(host);
    assert(vm);
    if( host->script_settings_number_get <= 0 || vm->frame_sp <= 0 )
        return;
    frame = vm->frames[vm->frame_sp - 1];
    if( !frame || !frame->script )
        return;
    if( frame->script->script_id != host->script_settings_number_get )
        return;
    if( frame->script->int_argument_count < 1 )
        return;

    setting_id = frame->int_locals[0];
    for( i = 0; i < host->settings_number_count; i++ )
    {
        if( host->settings_number_setting[i] != setting_id )
            continue;
        host->settings_number_varp[i] = varp_id;
        return;
    }
    if( host->settings_number_count >= RS_CS2_HOST_SETTINGS_NUMBERS_MAX )
    {
        static int reported = 0;
        if( !reported )
        {
            reported = 1;
            TORIRS_ERR("settings: number-row table full at %d; setting %d cannot be typed\n",
                RS_CS2_HOST_SETTINGS_NUMBERS_MAX,
                setting_id);
        }
        return;
    }
    i = host->settings_number_count++;
    host->settings_number_setting[i] = setting_id;
    host->settings_number_varp[i] = varp_id;
}

static int
exec_vars_read_varp(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int varp_id)
{
    rs_cs2_settings_note_colour_varp(host, thread, varp_id);
    rs_cs2_settings_note_number_varp(host, thread, varp_id);
    assert(host->varps);
    /* A script naming a varp the cache does not declare is a fault, not a
     * silent 0 (the push still happens: the VM's stack shape is the script's). */
    if( VarPManager_Slot(host->varps, varp_id) < 0 )
        VarPManager_Fault(host->varps, varp_id, "CS2 PUSH_VAR");
    return CS2VM2_PushInt(thread, VarPManager_GetVarp(host->varps, varp_id));
}

static int
exec_vars_read_varbit(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int varbit_id)
{
    assert(host->varps);
    return CS2VM2_PushInt(thread, VarPManager_GetVarbit(host->varps, varbit_id));
}

/* The long an enum cell names (a long-output enum's value is a long ref). */
static int64_t
rs_cs2_store_long(
    struct CfgStore const* store,
    uint32_t ref)
{
    return ((int64_t const*)((uint8_t const*)store + store->longs))[ref];
}

/*
 * ENUM (3408) and ENUM_STRING (3400), as the reference answers them (deob
 * Statics.method10211, Statics.java 50852-50914; class422.java 193-283):
 *
 *   ENUM_STRING looks the key up as a string whatever the enum's types; an
 *   enum whose outputs are not strings and that HAS the key throws (its
 *   string values are null), the script ends; one without the key answers
 *   its default string ("null" unless the enum states one).
 *   ENUM looks up only when the asked input and output types are the
 *   enum's own; otherwise -- and for an enum the cache does not have, whose
 *   default record has types 0 -- it answers the asked output type's
 *   default: "null", 0L or 0.
 *
 * A negative id is an enum the cache does not have (the world map's onload
 * (1707) picks its layout enum through script 900, which answers -1 for a
 * top-level interface it does not know).
 */
static int
exec_enum_lookup(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    bool is_enum_string,
    int input_type,
    int output_type,
    int enum_id,
    int key)
{
    struct CfgStore const* store = rs_cs2_store(host);
    struct CfgStore_Enum const* e = CfgStore_Enum(store, enum_id);

    if( is_enum_string )
    {
        char const* value;
        if( !(e->flags & CFGSTORE_ENUM_STRING_OUT) && CfgStore_EnumHasKey(store, enum_id, key) )
        {
            TORIRS_LOG("cs2: ENUM_STRING: enum %d's values are not strings and it has key %d\n", enum_id, key);
            return CS2VM_EXECNO_ERROR;
        }
        value = CfgStore_EnumString(store, enum_id, key);
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, value ? value : ""));
    }

    if( (input_type & 0xFFFF) == e->input_type && (output_type & 0xFFFF) == e->output_type )
    {
        if( output_type == (int)'s' )
        {
            char const* value = CfgStore_EnumString(store, enum_id, key);
            return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, value ? value : ""));
        }
        if( e->flags & CFGSTORE_ENUM_LONG_OUT )
            return CS2VM2_PushLong(thread, rs_cs2_store_long(store, (uint32_t)CfgStore_EnumInt(store, enum_id, key)));
        return CS2VM2_PushInt(thread, CfgStore_EnumInt(store, enum_id, key));
    }
    if( output_type == (int)'s' )
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, "null"));
    if( output_type == 207 )
        return CS2VM2_PushLong(thread, 0);
    return CS2VM2_PushInt(thread, 0);
}

/* =========================================================================
 * World map (interface 595)
 * ========================================================================= */

/* Pushing two ints for a getter that returns a pair: the script pops them in
 * reverse, so push order is (first, second). */
static int
rs_cs2_push_pair(
    struct CS2VM2_Thread* thread,
    int first,
    int second)
{
    int result = CS2VM2_PushInt(thread, first);
    if( result != CS2VM_EXECNO_OK )
        return result;
    return CS2VM2_PushInt(thread, second);
}

static int
exec_worldmap(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int opcode,
    int arg0,
    int arg1)
{
    struct RS_WorldMapState* map = host->worldmap;
    struct ToriRS_WorldMapArea* area;
    int first = -1;
    int second = -1;

    if( !map )
        return CS2VM_EXECNO_ERROR;

    /*
     * No world map op waits for the map (the reference's never does: its
     * areas are parsed at boot, and the rest loads while the scripts run and
     * its map component draws "Loading..."; class652.method13768). The areas
     * are here from the boot (Task_Dat2WorldMapAreasLoad), so every op that
     * reads one answers now. The composite half -- the surface, the icons, the
     * overview -- is applied here if it is resident, and otherwise asked for:
     * the World Map continuation loads it, detached, and applies it to the
     * map element when it lands (RS_CS2Host.worldmap_continuation). Until
     * then the ops that need it answer as the reference's do while its loader
     * is under 100 (RS_WorldMapState). A host without the hook (the tests,
     * the tools) waits for the whole map as before; if it is still missing
     * on the retry, this cache has no world map and every getter answers
     * "nothing".
     */
    if( !RS_WorldMap_ApplyComposite(map) )
    {
        if( host->worldmap_continuation )
            host->worldmap_continuation(host->world_user);
        else if( !rs_cs2_await_spent(thread, exact_request->kind, -1, -1) )
            return rs_cs2_yield_load(host, thread, exact_request, -1, -1);
    }

    switch( opcode )
    {
    case CS2_OP_WORLDMAP_JUMPTOPLAYER:
    {
        /* rev-239 Statics 6600: take the local player's coord and, when it is
         * valid, jump the map to it (method13022, instant). This was the
         * "open the main area" init under its old name WORLDMAP_INIT, which put
         * the map on the mainland wherever the player stood. The one thing kept
         * from that: this map state can have no area selected at all, which the
         * client's never does, so with no player to jump to it still gets one. */
        int const coord = host->local_coord;
        int const map_id = coord >= 0 ? RS_WorldMap_MapAtCoord(map, coord) : -1;
        if( map_id >= 0 )
            RS_WorldMap_JumpToMap(map, map_id, coord, true);
        else if( !RS_WorldMap_CurrentArea(map) )
            RS_WorldMap_Init(map);
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_WORLDMAP_GETMAPNAME:
        area = RS_WorldMap_Area(map, arg0);
        return CS2VM2_PushStr(
            thread, CS2VM2_StrDup(thread, area && area->external_name ? area->external_name : ""));

    case CS2_OP_WORLDMAP_SETMAP:
        RS_WorldMap_SetCurrentMapId(map, arg0);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_GETZOOM:
        return CS2VM2_PushInt(thread, RS_WorldMap_Zoom(map));

    case CS2_OP_WORLDMAP_SETZOOM:
        RS_WorldMap_SetZoom(map, arg0);
        return CS2VM_EXECNO_OK;

    /*
     * The reference's loader (deob osrs239 class600, read by class597
     * method12717) answers whether the CURRENT AREA's compositemap and
     * compositetexture files are on hand. It is made at boot, with the areas
     * ("Loading world map", Statics.java:32256-32277), and pointed at the main
     * area there, so on a cache that holds the files it is at 100 before any
     * script asks. The decode is a separate step the map draws when it first
     * needs it. Our composite is the whole world decoded (about 20 MB), loaded
     * on the first map op rather than at boot, and the element draws its own
     * loading bar until it is applied (RS_WorldMap_IsLoaded). Answering this op
     * from that decode made it 0 on the first open of a session, and the
     * quest overview's Show on Map (script 3331, sent in the same tick as the
     * map's IF_OPENSUB) gave up without panning. Every op 3331/3332 goes on to
     * use reads the areas, which are here.
     */
    case CS2_OP_WORLDMAP_ISLOADED:
        return CS2VM2_PushInt(thread, RS_WorldMap_CurrentArea(map) ? 1 : 0);

    case CS2_OP_WORLDMAP_JUMPTODISPLAYCOORD:
        RS_WorldMap_JumpToDisplayCoord(map, arg0, false);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_JUMPTODISPLAYCOORD_INSTANT:
        RS_WorldMap_JumpToDisplayCoord(map, arg0, true);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_JUMPTOSOURCECOORD:
        RS_WorldMap_JumpToSourceCoord(map, arg0, false);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_JUMPTOSOURCECOORD_INSTANT:
        RS_WorldMap_JumpToSourceCoord(map, arg0, true);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_GETDISPLAYPOSITION:
        /* -1,-1 with no area (the reference, class652.java:1121-1145). */
        if( RS_WorldMap_CurrentArea(map) )
            RS_WorldMap_DisplayPosition(map, &first, &second);
        return rs_cs2_push_pair(thread, first, second);

    case CS2_OP_WORLDMAP_GETCONFIGORIGIN:
        area = RS_WorldMap_Area(map, arg0);
        return CS2VM2_PushInt(thread, area ? area->origin : 0);

    case CS2_OP_WORLDMAP_GETCONFIGSIZE:
        /* An id no area has: 0,0 (the reference, Statics.java:57830). */
        area = RS_WorldMap_Area(map, arg0);
        if( !area )
            return rs_cs2_push_pair(thread, 0, 0);
        return rs_cs2_push_pair(
            thread, ToriRS_WorldMapArea_WidthTiles(area), ToriRS_WorldMapArea_HeightTiles(area));

    case CS2_OP_WORLDMAP_GETCONFIGBOUNDS:
    {
        int min_x = 0;
        int min_y = 0;
        int max_x = 0;
        int max_y = 0;
        int result;

        /* An id no area has: four 0s (the reference, Statics.java:57847). */
        area = RS_WorldMap_Area(map, arg0);
        if( area )
            ToriRS_WorldMapArea_Bounds(area, &min_x, &min_y, &max_x, &max_y);
        result = rs_cs2_push_pair(thread, min_x, min_y);
        if( result != CS2VM_EXECNO_OK )
            return result;
        return rs_cs2_push_pair(thread, max_x, max_y);
    }

    case CS2_OP_WORLDMAP_GETCONFIGZOOM:
        area = RS_WorldMap_Area(map, arg0);
        return CS2VM2_PushInt(thread, area ? area->zoom : -1);

    case CS2_OP_WORLDMAP_GETSOURCEPOSITION:
        if( !RS_WorldMap_SourcePosition(map, &first, &second) )
        {
            first = -1;
            second = -1;
        }
        return rs_cs2_push_pair(thread, first, second);

    case CS2_OP_WORLDMAP_GETCURRENTMAP:
        return CS2VM2_PushInt(thread, RS_WorldMap_CurrentMapId(map));

    case CS2_OP_WORLDMAP_GETDISPLAYCOORD:
        if( !RS_WorldMap_SourceToDisplay(map, arg0, &first, &second) )
        {
            first = -1;
            second = -1;
        }
        return rs_cs2_push_pair(thread, first, second);

    case CS2_OP_WORLDMAP_GETSOURCECOORD:
        /* Reproduces the rev-239 client, quirk included: with no current map it
         * pushes TWO -1s (the branch is copied from GETDISPLAYCOORD, 6617), and
         * otherwise ONE packed source coord, or -1. The command catalogue
         * declares (int, int); see SIGNATURE_EXCEPTIONS in
         * tools/cs2_gen_opcodes/catalogue.py. No script in
         * cache.osrs239 calls it. */
        if( !map->current_area )
            return rs_cs2_push_pair(thread, -1, -1);
        return CS2VM2_PushInt(thread, RS_WorldMap_DisplayToSource(map, arg0));

    case CS2_OP_WORLDMAP_SETMAP_COORD:
        RS_WorldMap_JumpToMap(map, arg0, arg1, false);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_SETMAP_COORD_OVERRIDE:
        RS_WorldMap_JumpToMap(map, arg0, arg1, true);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_COORDINMAP:
        return CS2VM2_PushInt(
            thread, RS_WorldMap_CoordInMap(map, arg0, arg1) ? 1 : 0);

    case CS2_OP_WORLDMAP_GETSIZE:
        RS_WorldMap_DisplaySize(map, &first, &second);
        return rs_cs2_push_pair(thread, first, second);

    case CS2_OP_WORLDMAP_GETMAP:
        return CS2VM2_PushInt(thread, RS_WorldMap_MapAtCoord(map, arg0));

    case CS2_OP_WORLDMAP_SETFLASHLOOPS:
        RS_WorldMap_SetMaxFlashCount(map, arg0);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_SETFLASHLOOPS_DEFAULT:
        RS_WorldMap_ResetMaxFlashCount(map);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_SETFLASHTICS:
        RS_WorldMap_SetCyclesPerFlash(map, arg0);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_SETFLASHTICS_DEFAULT:
        RS_WorldMap_ResetCyclesPerFlash(map);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_FINDNEARESTELEMENT:
        return CS2VM2_PushInt(thread, RS_WorldMap_NearestIcon(map, arg0, arg1));

    case CS2_OP_WORLDMAP_PERPETUALFLASH:
        RS_WorldMap_SetPerpetualFlash(map, arg0 == 1);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_FLASHELEMENT:
        RS_WorldMap_FlashElement(map, arg0);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_FLASHELEMENTCATEGORY:
        RS_WorldMap_FlashCategory(map, arg0);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_STOPCURRENTFLASHES:
        RS_WorldMap_StopCurrentFlashes(map);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_DISABLEELEMENTS:
        RS_WorldMap_SetElementsEnabled(map, arg0 == 1);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_DISABLEELEMENT:
        RS_WorldMap_SetElementEnabled(map, arg0, arg1 == 1);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_DISABLEELEMENTCATEGORY:
        RS_WorldMap_SetCategoryEnabled(map, arg0, arg1 == 1);
        return CS2VM_EXECNO_OK;

    case CS2_OP_WORLDMAP_GETDISABLEELEMENTS:
        return CS2VM2_PushInt(thread, RS_WorldMap_ElementsEnabled(map) ? 1 : 0);

    case CS2_OP_WORLDMAP_GETDISABLEELEMENT:
        return CS2VM2_PushInt(thread, RS_WorldMap_IsElementEnabled(map, arg0) ? 1 : 0);

    case CS2_OP_WORLDMAP_GETDISABLEELEMENTCATEGORY:
        return CS2VM2_PushInt(thread, RS_WorldMap_IsCategoryEnabled(map, arg0) ? 1 : 0);

    case CS2_OP_WORLDMAP_LISTELEMENT_START:
        if( !RS_WorldMap_IconStart(map, &first, &second) )
        {
            first = -1;
            second = -1;
        }
        return rs_cs2_push_pair(thread, first, second);

    case CS2_OP_WORLDMAP_LISTELEMENT_NEXT:
        if( !RS_WorldMap_IconNext(map, &first, &second) )
        {
            first = -1;
            second = -1;
        }
        return rs_cs2_push_pair(thread, first, second);

    case CS2_OP_MEL_TYPE:
        return CS2VM2_PushInt(thread, map->event_element);

    case CS2_OP_MEL_SOURCECOORD:
        return CS2VM2_PushInt(thread, map->event_coord1);

    case CS2_OP_MEL_DISPLAYCOORD:
        return CS2VM2_PushInt(thread, map->event_coord2);

    default:
        TORIRS_LOG("exec_worldmap: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

static int
exec_mec(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int mec_id)
{
    struct CfgStore const* store = rs_cs2_store(host);
    struct CfgStore_MapElement const* element = CfgStore_MapElement(store, mec_id);

    /* A missing element is the store's default record: no text, size 0,
     * category and sprite -1 (deob class440.java 71-190). */
    switch( opcode )
    {
    case CS2_OP_MEC_TEXT:
    {
        char const* text = CfgStore_MapElementText(store, mec_id);
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, text ? text : ""));
    }
    case CS2_OP_MEC_TEXTSIZE:
        return CS2VM2_PushInt(thread, element->text_size);
    case CS2_OP_MEC_CATEGORY:
        return CS2VM2_PushInt(thread, element->category);
    case CS2_OP_MEC_SPRITE:
        return CS2VM2_PushInt(thread, element->sprite);
    default:
        TORIRS_LOG("exec_mec: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

/*
 * MINIMENU_* (7100..7110): mouseover / right-click-menu queries. The live model
 * lives in the app layer (app->world_views.frame->minimenu, plus the hover-text target)
 * behind the UITree host bus, which the CS2 host cannot reach -- so the App
 * publishes a per-frame snapshot into host->tables->clientop instead, the same one the
 * `_67xx / _68xx / _69xx` target getters read.
 *
 * This is not a tooltip nicety. Clientscript 5350 is the cache's own
 * "Highlight entities on mouse-over" (setting 190): it asks `_7100` what kind
 * of thing the pointer is on, confirms it with the matching FIND op, and puts
 * the subject into a highlight group. While TYPE answered 0 the script
 * returned on its first branch and the setting did nothing at all.
 */
/*
 * One FIND op: latch the acting row's subject into the kind's active register,
 * and report whether there was one of that kind.
 *
 * A miss CLEARS the register rather than leaving it, which is the reference's
 * behaviour too (its setter writes -1 to both halves when the entry does not
 * resolve): a script that asked "is this a player" and was told no must not
 * then be able to read the player it asked about three rows ago.
 */
static int
minimenu_find(struct RS_CS2Host* host, enum RS_ClientOpKind kind, int menu_type)
{
    assert(host);
    assert(host->tables);

    if( host->tables->clientop.mouseover_type != menu_type ||
        host->tables->clientop.mouseover.kind != (int)kind )
    {
        RS_ClientOpActiveSet(&host->tables->clientop, kind, NULL);
        return 0;
    }
    RS_ClientOpActiveSet(&host->tables->clientop, kind, &host->tables->clientop.mouseover);
    if( torirs_env_clientop_debug() )
        TORIRS_REPORT("minimenu_find: %s latched uid=%d type=%d '%s'\n",
            RS_ClientOpKindName(kind),
            host->tables->clientop.mouseover.uid,
            host->tables->clientop.mouseover.type,
            host->tables->clientop.mouseover.name);
    return 1;
}

/*
 * The indexed minimenu ops, about entry `index` of the published menu
 * (RS_ClientOpState::menu_entries). The native client's handlers
 * (ExecuteCommand7400To7499), each of which answers 0 for an index out of
 * range or an entry of another type and leaves the register alone:
 *
 *   7451  the entry's type
 *   7453  type 2 and the npc still exists  -> active npc
 *   7454  type 3                           -> active loc, no existence check
 *   7455  type 4: the stack with the entry's obj AND count -> active obj; a
 *         miss here does overwrite the register, with nothing
 *   7456  type 6                           -> active player, no existence check
 *   7460  the popup row under the pointer, -1 for none
 */
static int
rs_cs2_ground_obj_latch(
    struct RS_CS2Host* host,
    int coord,
    int obj_id,
    int count);

static int
exec_minimenu_at(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int index)
{
    assert(host->tables);
    struct RS_ClientOpState* clientop = &host->tables->clientop;
    bool const in_range = index >= 0 && index < clientop->menu_entry_count;
    int const type = in_range ? clientop->menu_entries[index].type : RS_MINIMENU_TYPE_NONE;
    struct RS_ClientOpContext const* subject = in_range ? &clientop->menu_entries[index].subject : NULL;

    switch( opcode )
    {
    case CS2_OP_MINIMENU_TYPEAT:
        return CS2VM2_PushInt(thread, type);
    case CS2_OP_MINIMENU_HOVERED_INDEX:
        return CS2VM2_PushInt(thread, clientop->menu_hovered_index);
    case CS2_OP_MINIMENU_FINDNPCAT:
    {
        struct RS_ClientOpContext current;
        if( type != RS_MINIMENU_TYPE_NPC || !host->npc_by_uid ||
            !host->npc_by_uid(host->world_user, subject->uid, &current) )
            return CS2VM2_PushInt(thread, 0);
        RS_ClientOpActiveSet(clientop, RS_CLIENTOP_NPC, &current);
        return CS2VM2_PushInt(thread, 1);
    }
    case CS2_OP_MINIMENU_FINDLOCAT:
        if( type != RS_MINIMENU_TYPE_LOC )
            return CS2VM2_PushInt(thread, 0);
        RS_ClientOpActiveSet(clientop, RS_CLIENTOP_LOC, subject);
        return CS2VM2_PushInt(thread, 1);
    case CS2_OP_MINIMENU_FINDOBJAT:
        if( type != RS_MINIMENU_TYPE_OBJ )
            return CS2VM2_PushInt(thread, 0);
        if( rs_cs2_ground_obj_latch(host, subject->coord, subject->type, subject->count) )
            return CS2VM2_PushInt(thread, 1);
        host->active_obj_valid = false;
        RS_ClientOpActiveSet(clientop, RS_CLIENTOP_OBJ, NULL);
        return CS2VM2_PushInt(thread, 0);
    case CS2_OP_MINIMENU_FINDPLAYERAT:
        if( type != RS_MINIMENU_TYPE_PLAYER )
            return CS2VM2_PushInt(thread, 0);
        RS_ClientOpActiveSet(clientop, RS_CLIENTOP_PLAYER, subject);
        return CS2VM2_PushInt(thread, 1);
    default:
        TORIRS_LOG("exec_minimenu_at: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

static int
exec_minimenu(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode)
{
    assert(host->tables);
    switch( opcode )
    {
    case CS2_OP_MINIMENU_ENTRY:
    {
        /* Two strings, option then target (reference push order). */
        int result = CS2VM2_PushStr(
            thread, CS2VM2_StrDup(thread, host->tables->clientop.mouseover_op));
        if( result != CS2VM_EXECNO_OK )
            return result;
        return CS2VM2_PushStr(
            thread, CS2VM2_StrDup(thread, host->tables->clientop.mouseover_target));
    }
    case CS2_OP_MINIMENU_TYPE:
        /*
         * The acting row's type, as app_minimenu_entry_publish stored it: a
         * world pick answers for itself and an interface row is type 7, with
         * or without a component id. See RS_MINIMENU_TYPE_COMPONENT.
         */
        return CS2VM2_PushInt(thread, host->tables->clientop.mouseover_type);
    /*
     * The FIND ops LATCH the acting row's subject, then say whether it was of
     * the kind asked for.
     *
     * Latching is the load-bearing half, and it is the reference's own
     * behaviour: `ScriptRunnerImpl::ExecuteCommand7100To7199` takes the menu's
     * selected entry (or the LAST one -- the default left-click row -- when
     * nothing is selected), sets the active npc / loc / obj / player from it,
     * and pushes whether that worked. Clientscript 5350 depends on the order:
     *
     *     if ($int0 = 2 & _7102 = 1) { ~script5951(nc_param(_6753, ...)); }
     *
     * -- `_6753` is read AFTER `_7102`, and it is the entry `_7102` latched
     * that it is about. Answering without latching left that reading whatever
     * the mouseover fallback happened to hold, which is usually the same
     * subject and silently is not when a row outlives the pick that made it.
     *
     * The acting row here is the mouseover the App publishes each frame, which
     * is this client's spelling of "the entry the menu would act on".
     */
    case CS2_OP_MINIMENU_FINDNPC:
        return CS2VM2_PushInt(
            thread, minimenu_find(host, RS_CLIENTOP_NPC, RS_MINIMENU_TYPE_NPC));
    case CS2_OP_MINIMENU_FINDLOC:
        return CS2VM2_PushInt(
            thread, minimenu_find(host, RS_CLIENTOP_LOC, RS_MINIMENU_TYPE_LOC));
    case CS2_OP_MINIMENU_FINDOBJ:
        return CS2VM2_PushInt(
            thread, minimenu_find(host, RS_CLIENTOP_OBJ, RS_MINIMENU_TYPE_OBJ));
    case CS2_OP_MINIMENU_FINDPLAYER:
        return CS2VM2_PushInt(
            thread, minimenu_find(host, RS_CLIENTOP_PLAYER, RS_MINIMENU_TYPE_PLAYER));
    /*
     * The acting row's TILE (`MINIMENU_COORD`) and its OBJ id (`MINIMENU_OBJTYPE`).
     *
     * The reference reads both off the entry: the coord from the entry's own
     * packed x/z when it has one and from the mouseover ground tile when it
     * does not, and the obj id from the entry field its FINDOBJ matches an obj
     * against. Nothing in this cache calls either -- they are routed because
     * the alternative is the stack stub answering a confident zero, which for
     * a COORD is the corner of the map square.
     */
    case CS2_OP_MINIMENU_COORD:
        return CS2VM2_PushInt(
            thread,
            host->tables->clientop.mouseover.coord >= 0 ? host->tables->clientop.mouseover.coord
                                                : host->hover_coord);
    case CS2_OP_MINIMENU_OBJTYPE:
        return CS2VM2_PushInt(
            thread,
            host->tables->clientop.mouseover_type == RS_MINIMENU_TYPE_OBJ
                ? host->tables->clientop.mouseover.type
                : 0);
    case CS2_OP_MINIMENU_ISOPEN:
        return CS2VM2_PushInt(thread, host->tables->clientop.menu_open ? 1 : 0);
    case CS2_OP_MINIMENU_NUMOPS:
        return CS2VM2_PushInt(thread, host->tables->clientop.mouseover_opcount);
    /*
     * FINDCOMPONENT is the same latch for an INTERFACE row, and what it
     * latches is the VM's active component -- the reference's
     * `ScriptRunnerImpl::SetActiveComponent` from the entry, which is why
     * proc 4728 reads `cc_getlayer` immediately after `_7109 = 1` and expects
     * the hovered widget. It answered a flat 0 here, so the tooltip proc's
     * whole component branch never ran.
     */
    case CS2_OP_MINIMENU_FINDCOMPONENT:
        if( host->tables->clientop.mouseover_component < 0 )
            return CS2VM2_PushInt(thread, 0);
        CS2VM2_SetActiveAndDotComponentId(thread, host->tables->clientop.mouseover_component);
        if( torirs_env_clientop_debug() )
            TORIRS_REPORT("minimenu_find: component latched %d\n",
                host->tables->clientop.mouseover_component);
        return CS2VM2_PushInt(thread, 1);
    default:
        TORIRS_LOG("exec_minimenu: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

static int
clamp_percent(int value)
{
    if( value < 0 )
        return 0;
    if( value > 100 )
        return 100;
    return value;
}

/* Audio volumes (3203..3208) and client/game/device options (3209..3217).
 * Interface 116 writes music/effects/area through game options 7/8/9 and
 * master through device option 19. Store every in-range option for GET
 * round-trips; flag the four audio ids for the App to apply after the script
 * completes, beside the existing deferred sound requests. */
static int
exec_client_option(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int option_id,
    int value)
{
    switch( opcode )
    {
    case CS2_OP_SETVOLUMEMUSIC:
        host->volume_music = clamp_percent(value);
        host->game_options[RS_CS2_GAMEOPTION_MUSIC_VOLUME] = host->volume_music;
        host->audio_settings_dirty = true;
        return CS2VM_EXECNO_OK;
    case CS2_OP_GETVOLUMEMUSIC:
        return CS2VM2_PushInt(thread, host->volume_music);
    case CS2_OP_SETVOLUMESOUNDS:
        host->volume_sounds = clamp_percent(value);
        host->game_options[RS_CS2_GAMEOPTION_SOUND_VOLUME] = host->volume_sounds;
        host->audio_settings_dirty = true;
        return CS2VM_EXECNO_OK;
    case CS2_OP_GETVOLUMESOUNDS:
        return CS2VM2_PushInt(thread, host->volume_sounds);
    case CS2_OP_SETVOLUMEAREASOUNDS:
        host->volume_area_sounds = clamp_percent(value);
        host->game_options[RS_CS2_GAMEOPTION_AREA_VOLUME] = host->volume_area_sounds;
        host->audio_settings_dirty = true;
        return CS2VM_EXECNO_OK;
    case CS2_OP_GETVOLUMEAREASOUNDS:
        return CS2VM2_PushInt(thread, host->volume_area_sounds);

    /* Hide roofs: the named form of game option 1, stored in the same place so
     * the two spellings cannot disagree. "On" means every roof is hidden; off
     * is the selective, tile-flag removal the world render does anyway
     * (reference roofCheck/roofCheck2, both of which return the player's level
     * outright when this is set). */
    case CS2_OP_SETREMOVEROOFS:
        RS_CS2Host_SetOption(
            host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS, value ? 1 : 0);
        return CS2VM_EXECNO_OK;
    case CS2_OP_GETREMOVEROOFS:
        return CS2VM2_PushInt(
            thread,
            RS_CS2Host_GetOption(host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS) ? 1
                                                                                         : 0);

    /* The SET cases are the same store with the same clamp and the same volume
     * mirroring, which is why they go through one function: the preferences
     * restore (game/rs_prefs.c) writes the tables too, and a restored volume
     * that skipped the mirroring would leave GETVOLUMEMUSIC disagreeing with
     * GAMEOPTION_GET on the same setting.
     *
     * CLIENTOPTION is the generic form and names no table: the reference looks
     * the id up in the device table, then the game table. It used to land in a
     * private third array here, which meant a script setting the music volume
     * through 3209 changed nothing audible and read back through 3215 as
     * whatever the slider had left. */
    case CS2_OP_CLIENTOPTION_SET:
        RS_CS2Host_SetOption(
            host, RS_CS2Host_ClientOptionKind(option_id), option_id, value);
        return CS2VM_EXECNO_OK;
    case CS2_OP_GAMEOPTION_SET:
        RS_CS2Host_SetOption(host, RS_CS2_OPTION_GAME, option_id, value);
        return CS2VM_EXECNO_OK;
    case CS2_OP_DEVICEOPTION_SET:
        RS_CS2Host_SetOption(host, RS_CS2_OPTION_DEVICE, option_id, value);
        return CS2VM_EXECNO_OK;
    case CS2_OP_CLIENTOPTION_GET:
        return CS2VM2_PushInt(
            thread,
            RS_CS2Host_GetOption(
                host, RS_CS2Host_ClientOptionKind(option_id), option_id));
    case CS2_OP_GAMEOPTION_GET:
        return CS2VM2_PushInt(
            thread, RS_CS2Host_GetOption(host, RS_CS2_OPTION_GAME, option_id));
    case CS2_OP_DEVICEOPTION_GET:
        return CS2VM2_PushInt(
            thread, RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, option_id));
    case CS2_OP_DEVICEOPTION_GETRANGE:
    {
        /* min then max. Statics.java:47188: 2, 3 and 4 are booleans, 5 (the
         * frame cap) is unbounded, 6 (brightness) and 19 (master volume) are
         * percentages, 14 (draw distance) is 25..90. The client throws for an
         * id it does not have; the ids this client adds to the device table
         * (15, 26, 27) answer the byte range they had before. */
        int min = 0;
        int max;
        switch( option_id )
        {
        case 2:
        case 3:
        case 4:
        case 22:
            max = 1;
            break;
        case 5:
            max = INT32_MAX;
            break;
        case 6:
        case RS_CS2_DEVICEOPTION_MASTER_VOLUME:
            max = 100;
            break;
        case 14:
            min = 25;
            max = 90;
            break;
        case RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF:
        case RS_CS2_DEVICEOPTION_TELEMETRY_OFF:
            max = 1;
            break;
        case RS_CS2_DEVICEOPTION_UI_SCALE_MODE:
        case RS_CS2_DEVICEOPTION_FPS_CAP_BACKGROUND:
        case RS_CS2_DEVICEOPTION_UI_SCALE:
            max = 255;
            break;
        case RS_CS2_DEVICEOPTION_CLIENT_FIT:
            max = RS_CS2_CLIENT_FIT_MAX;
            break;
        case RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT:
            max = RS_CS2_MAX_PIXEL_HEIGHT_MAX;
            break;
        case RS_CS2_DEVICEOPTION_OUTPUT_FILTER:
            max = RS_CS2_OUTPUT_FILTER_MAX;
            break;
        case RS_CS2_DEVICEOPTION_HIGH_DPI:
            max = RS_CS2_HIGH_DPI_MAX;
            break;
        case RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH:
            max = RS_CS2_MAX_PIXEL_WIDTH_MAX;
            break;
        case RS_CS2_DEVICEOPTION_RENDERER:
            max = RS_CS2_RENDERER_MAX;
            break;
        case RS_CS2_DEVICEOPTION_DUAL_CORE:
            max = 1;
            break;
        default:
            TORIRS_LOG("cs2: Unkown device option %d\n", option_id);
            return CS2VM_EXECNO_ERROR;
        }
        int result = CS2VM2_PushInt(thread, min);
        if( result != CS2VM_EXECNO_OK )
            return result;
        return CS2VM2_PushInt(thread, max);
    }
    default:
        TORIRS_LOG("exec_client_option: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

/*
 * Mobile local notifications (3170..3173). A desktop client has no notification
 * centre to schedule into, so the whole family is accepted and dropped. The two
 * answers still matter: SUPPORTED reports 0 so scripts take their "unavailable"
 * branch, and NOTIFICATIONS_SENDLOCAL must still push a handle (0 — nothing to cancel)
 * because its caller stores the result immediately (script 5360).
 */
static int
exec_local_notification(
    struct CS2VM2_Thread* thread,
    int opcode)
{
    switch( opcode )
    {
    case CS2_OP_NOTIFICATIONS_SENDLOCAL:
        return CS2VM2_PushInt(thread, 0);
    case CS2_OP_NOTIFICATIONS_ISLOCALSCHEDULED:
        return CS2VM2_PushInt(thread, 0);
    case CS2_OP_NOTIFICATIONS_SENDGROUPEDLOCAL:
        /* A handle, like SENDLOCAL -- the client pushes 0 here too. */
        return CS2VM2_PushInt(thread, 0);
    case CS2_OP_NOTIFICATIONS_CANCELLOCAL:
        return CS2VM_EXECNO_OK;
    default:
        TORIRS_LOG("exec_local_notification: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

/*
 * Minimap zoom controls (7250..7254). The zoom is host-owned (round-trip: a
 * SETZOOM is read back by GETZOOM), the port having no minimap-zoom render path
 * yet. SETZOOMABLE and SETICONZOOMLIMIT have no backing state — accepted and
 * dropped (value is there for when they gain a render effect).
 */
static int
exec_minimap(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int value)
{
    switch( opcode )
    {
    case CS2_OP_MINIMAP_SETZOOM:
        host->minimap_zoom = value;
        return CS2VM_EXECNO_OK;
    case CS2_OP_MINIMAP_GETZOOM:
        return CS2VM2_PushInt(thread, host->minimap_zoom);
    case CS2_OP_MINIMAP_SETZOOMABLE:
    case CS2_OP_MINIMAP_SETICONZOOMLIMIT:
        return CS2VM_EXECNO_OK;
    default:
        TORIRS_LOG("exec_minimap: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

/*
 * Viewport FOV/zoom (6200..6205). The host owns both value/max pairs — a
 * SETFOV/SETZOOM (or CLAMPFOV) round-trips through the matching GET, unlike
 * before this opcode was host-routed, when GETFOV/GETZOOM answered a hardcoded
 * constant no SET could ever change. CLAMPFOV's exact arg order is inferred
 * (value, min, max, unused) from its established (4,0,0,0) stack signature —
 * there's no reference decompile to confirm it against.
 */

/* Statics.method5659 (rev-239): (int)pow(2, arg/256 + 7), 256 when that is <= 0.
 * The reference feeds SETFOV's args through this before storing them as the
 * near/far endpoints of the viewport-height zoom interpolation. */
static int
rs_cs2_viewport_zoom_decode(int arg)
{
    int zoom = (int)pow(2.0, (double)arg / 256.0 + 7.0);
    return zoom > 0 ? zoom : 256;
}

/* Statics.method9013, the inverse VIEWPORT_GETFOV answers with. Lossy against
 * the decode above, which is the reference's behaviour and not a rounding bug
 * here: 220 decodes to 232 and encodes back to 219. */
static int
rs_cs2_viewport_zoom_encode(int zoom)
{
    if( zoom <= 0 )
        return 0;
    return (int)((log((double)zoom) / log(2.0) - 7.0) * 256.0);
}

/*
 * class159.method5357's rectangle -- the reference's "effective viewport", the
 * one rule the renderer letterboxes the world by (torirs_viewport_letterbox.h).
 * Opcode 6203 passes the viewport widget's box and keeps only the size.
 */
static void
rs_cs2_viewport_effective_size(
    struct RS_CS2Host const* host,
    int width,
    int height,
    int* out_width,
    int* out_height)
{
    struct ToriRS_ViewportClamp const clamp = {
        host->viewport_fov_min,
        host->viewport_fov_max_clamp,
        host->viewport_aspect_min,
        host->viewport_aspect_max,
    };
    struct ToriRS_ViewportLetterbox box;

    ToriRS_ViewportLetterboxCompute(
        0, 0, width, height, host->viewport_zoom_near, host->viewport_zoom_far, &clamp, &box);
    *out_width = box.w;
    *out_height = box.h;
}

static int
exec_viewport(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int const args[CS2VM_VIEWPORT_ARG_MAX])
{
    switch( opcode )
    {
    case CS2_OP_VIEWPORT_SETFOV:
        /* Reference Statics.method6341 case 6200: only the DECODED endpoints are
         * kept (Statics.method5659), each falling back to 256. */
        host->viewport_zoom_near = rs_cs2_viewport_zoom_decode(args[0]);
        host->viewport_zoom_far = rs_cs2_viewport_zoom_decode(args[1]);
        if( torirs_env_wedge_fov_debug() )
            TORIRS_ERR("wedge: VIEWPORT_SETFOV raw=%d,%d decoded near=%d far=%d\n",
                args[0], args[1],
                host->viewport_zoom_near, host->viewport_zoom_far);
        return CS2VM_EXECNO_OK;
    case CS2_OP_VIEWPORT_GETFOV:
    {
        /* Case 6205 re-encodes with Statics.method9013 rather than answering
         * the arguments SETFOV was given — see the field note in the header. */
        int result = CS2VM2_PushInt(thread, rs_cs2_viewport_zoom_encode(host->viewport_zoom_near));
        if( result != CS2VM_EXECNO_OK )
            return result;
        return CS2VM2_PushInt(thread, rs_cs2_viewport_zoom_encode(host->viewport_zoom_far));
    }
    case CS2_OP_VIEWPORT_SETZOOM:
        /* Reference Statics.method6341 case 6201: the two args are the NEAR and
         * FAR endpoints of the follow camera's orbit-distance zoom (field780 /
         * field747), stored raw — no method5659 decode, unlike SETFOV — with
         * distinct <= 0 fallbacks. GETZOOM (6204) pushes them back unchanged. */
        host->viewport_zoom = args[0] > 0 ? args[0] : 256;
        host->viewport_zoom_max = args[1] > 0 ? args[1] : 320;
        return CS2VM_EXECNO_OK;
    case CS2_OP_VIEWPORT_GETZOOM:
    {
        int result = CS2VM2_PushInt(thread, host->viewport_zoom);
        if( result != CS2VM_EXECNO_OK )
            return result;
        return CS2VM2_PushInt(thread, host->viewport_zoom_max);
    }
    case CS2_OP_VIEWPORT_CLAMPFOV:
    {
        /* Reference Statics.method6341 case 6202. Two independent ranges, each
         * argument defaulting when <= 0 and each maximum raised to its own
         * minimum. It deliberately leaves the FOV alone; the old code here read
         * the four as value/min/max, clamped viewport_fov with them and dropped
         * the fourth, which made GETFOV answer the clamp instead of SETFOV and
         * left method5357 with no bounds to letterbox against at all. */
        host->viewport_fov_min = args[0] > 0 ? args[0] : TORIRS_VIEWPORT_CLAMP_FOV_MIN_UNSET;
        host->viewport_fov_max_clamp = args[1] > 0 ? args[1] : TORIRS_VIEWPORT_CLAMP_FOV_MAX_UNSET;
        if( host->viewport_fov_max_clamp < host->viewport_fov_min )
            host->viewport_fov_max_clamp = host->viewport_fov_min;
        host->viewport_aspect_min = args[2] > 0 ? args[2] : TORIRS_VIEWPORT_CLAMP_ASPECT_MIN_UNSET;
        host->viewport_aspect_max = args[3] > 0 ? args[3] : TORIRS_VIEWPORT_CLAMP_ASPECT_MAX_UNSET;
        if( host->viewport_aspect_max < host->viewport_aspect_min )
            host->viewport_aspect_max = host->viewport_aspect_min;
        return CS2VM_EXECNO_OK;
    }
    case CS2_OP_VIEWPORT_GETEFFECTIVESIZE:
    {
        /*
         * Reference Statics.method6341 case 6203: the size of the VIEWPORT
         * WIDGET (client.field6268 — the clientCode-1337 layer, which
         * method3791 latches while it lays the tree out), run through
         * method5357's letterbox. Not the canvas: at rev 239 the resizable
         * gameframe hands the world a container 42px narrower than the window
         * to leave room for the right-hand icon strip, and answering the canvas
         * made toplevel_resize size interface_161:92/94 to the full window and
         * centre them inside that narrower parent — a 21px left shift that
         * every descendant inherited, the modal slot included.
         *
         * -1,-1 when the open interface has no viewport at all, which is the
         * reference's answer and not an error.
         */
        struct UITree* tree = rs_cs2_tree(host);
        int32_t const idx = tree->world_index;
        int width = -1;
        int height = -1;

        if( idx >= 0 && (uint32_t)idx < tree->component_count )
        {
            int c;
            /* The reference reads the widget mid-layout, so its box is current
             * by construction; here a script can ask between a set and the next
             * resolve. */
            UITree_EnsureLayoutFor(tree, idx);
            c = idx;
            rs_cs2_viewport_effective_size(
                host, UITree_CompAbsW(tree, c), UITree_CompAbsH(tree, c), &width, &height);
        }

        int result = CS2VM2_PushInt(thread, width);
        if( result != CS2VM_EXECNO_OK )
            return result;
        return CS2VM2_PushInt(thread, height);
    }
    default:
        TORIRS_LOG("exec_viewport: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

/*
 * UI zoom (6210..6214). GETDEFAULT answers the fixed RS_CS2_UIZOOM_DEFAULT
 * constant; SET/GET/RESET are the interface-scale option under a second name.
 *
 * They share one store for the same reason CLIENTOPTION_SET does above: the
 * cache reaches this setting both ways — script_3054 through
 * `deviceoption_set(27, ...)` and this family directly — and a client that
 * kept two copies would answer whichever one the reader happened to use. The
 * settings row reads deviceoption 27, so a UIZOOM_SET into a private field
 * changed nothing the player could see.
 */
static int
exec_uizoom(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int value)
{
    switch( opcode )
    {
    case CS2_OP_UIZOOM_SET:
        RS_CS2Host_SetOption(
            host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE, value);
        return CS2VM_EXECNO_OK;
    case CS2_OP_UIZOOM_GET:
        return CS2VM2_PushInt(thread, RS_CS2Host_UiScalePercent(host));
    case CS2_OP_UIZOOM_RESET:
        RS_CS2Host_SetOption(
            host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_UI_SCALE,
            RS_CS2_UIZOOM_DEFAULT);
        return CS2VM_EXECNO_OK;
    case CS2_OP_UIZOOM_GETDEFAULT:
        return CS2VM2_PushInt(thread, RS_CS2_UIZOOM_DEFAULT);
    default:
        TORIRS_ERR("exec_uizoom: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

/*
 * Record that the All Settings panel just named a setting.
 *
 * Every one of the panel's four apply hubs opens with
 * `%varbit9657 = <setting id>`, so this write is the panel announcing which
 * row was used, ahead of whatever the hub then does about it -- including the
 * rows it does nothing about, which is every one this client has to implement
 * itself.
 *
 * The chosen value is taken from the hub's own frame rather than guessed. A
 * dropdown/slider hub is `(setting id, value, secondary)` and its second local
 * is the choice; a toggle or button hub takes the id alone and there is no
 * value to report, which is what -1 means here. Reading int_locals[1] off a
 * one-parameter frame would report whatever that script happened to leave in
 * the slot, so the arity is checked and not assumed.
 */
static void
rs_cs2_settings_record_action(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int varbit_id,
    int setting_id)
{
    struct CS2VM2_Frame* frame;
    int value = -1;
    int slot;

    assert(host);
    if( host->varbit_settings_last_changed <= 0 ||
        varbit_id != host->varbit_settings_last_changed )
        return;

    if( vm && vm->frame_sp > 0 )
    {
        frame = vm->frames[vm->frame_sp - 1];
        if( frame && frame->script && frame->script->int_argument_count >= 2 )
            value = frame->int_locals[1];
    }

    if( host->settings_action_count >= RS_CS2_HOST_SETTINGS_ACTIONS_MAX )
    {
        /* Drop the oldest: see the queue's declaration. */
        for( int i = 1; i < host->settings_action_count; i++ )
        {
            host->settings_action_id[i - 1] = host->settings_action_id[i];
            host->settings_action_value[i - 1] = host->settings_action_value[i];
        }
        host->settings_action_count--;
    }
    slot = host->settings_action_count++;
    host->settings_action_id[slot] = setting_id;
    host->settings_action_value[slot] = value;
}

/** The root frame's script id, or -1 when there is no frame. */
static int
rs_cs2_root_script_id(struct CS2VM2_Thread* vm)
{
    assert(vm);
    if( vm->frame_sp <= 0 || !vm->frames[0] || !vm->frames[0]->script )
        return -1;
    return vm->frames[0]->script->script_id;
}

/*
 * Mirror an All Settings var write to the server.
 *
 * Every row the panel applies itself writes account state the server keeps
 * (a varbit on an ordinary server varp, or a whole varp), so without this the
 * row reads whatever the server last set and is undone at the next login. See
 * `settings_mirror_kind` in the header for what Jagex sends instead and why
 * this is a control frame.
 *
 * The hub identifies itself: `%varbit9657 = <setting id>` is the first
 * statement of every apply hub, so the root frame at that moment IS a hub,
 * and every var write under that same root afterwards is this row's own. A
 * list of hub script ids would say the same thing and would have to be kept in
 * step with the cache by hand.
 *
 * 9657 itself is not mirrored. It is the panel telling ITSELF which row is
 * being applied -- `%varbit9657` is read back by nothing on the server, and
 * sending it would spend a frame on a value with no server-side meaning.
 */
static void
rs_cs2_settings_record_mirror(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int kind,
    int id,
    int value)
{
    int root;

    assert(host);
    root = rs_cs2_root_script_id(vm);

    /* This native dropdown has its own apply script instead of announcing
     * itself through settings_last_changed. Mirror only its own enum; other
     * scripts' varbit writes remain outside this additional path. */
    if( kind == RS_CS2_SETTINGS_MIRROR_VARBIT && id == SAILING_CARGO_PRIVACY_VARBIT && vm &&
        vm->frame_sp > 0 )
    {
        struct CS2VM2_Frame* frame = vm->frames[vm->frame_sp - 1];
        if( frame && frame->script && frame->script->script_id == SAILING_CARGO_PRIVACY_SCRIPT )
        {
            if( SailingCargoPrivacy_Valid(value) )
                RS_CS2Host_QueueSettingsMirror(host, kind, id, value);
            return;
        }
    }

    if( kind == RS_CS2_SETTINGS_MIRROR_VARBIT && host->varbit_settings_last_changed > 0 &&
        id == host->varbit_settings_last_changed )
    {
        host->settings_mirror_root_script = root;
        return;
    }

    if( root < 0 || root != host->settings_mirror_root_script )
        return;

    RS_CS2Host_QueueSettingsMirror(host, kind, id, value);
}

void
RS_CS2Host_QueueSettingsMirror(
    struct RS_CS2Host* host,
    int kind,
    int id,
    int value)
{
    int slot;

    assert(host);
    assert(kind == RS_CS2_SETTINGS_MIRROR_VARBIT || kind == RS_CS2_SETTINGS_MIRROR_VARP);
    assert(id >= 0);

    /*
     * Coalesce on the var, rather than appending.
     *
     * A row toggled twice before the queue drains is one value to send, not
     * two, and the LAST one is the answer -- the opposite of the settings
     * ACTION queue beside this, where two presses of a button row are two
     * events and collapsing them would lose one.
     */
    for( slot = 0; slot < host->settings_mirror_count; slot++ )
    {
        if( host->settings_mirror_kind[slot] == kind && host->settings_mirror_id[slot] == id )
        {
            host->settings_mirror_value[slot] = value;
            return;
        }
    }

    if( host->settings_mirror_count >= RS_CS2_HOST_SETTINGS_ACTIONS_MAX )
    {
        /* Drop the oldest, as the action queue does. A dropped mirror is one
         * setting the server keeps its old value for, which the next write of
         * that row corrects; blocking the queue would strand every later one. */
        for( int i = 1; i < host->settings_mirror_count; i++ )
        {
            host->settings_mirror_kind[i - 1] = host->settings_mirror_kind[i];
            host->settings_mirror_id[i - 1] = host->settings_mirror_id[i];
            host->settings_mirror_value[i - 1] = host->settings_mirror_value[i];
        }
        host->settings_mirror_count--;
    }
    slot = host->settings_mirror_count++;
    host->settings_mirror_kind[slot] = kind;
    host->settings_mirror_id[slot] = id;
    host->settings_mirror_value[slot] = value;
}

bool
RS_CS2Host_TakeSettingsMirror(
    struct RS_CS2Host* host,
    int* out_kind,
    int* out_id,
    int* out_value)
{
    assert(host);
    assert(out_kind);
    assert(out_id);
    assert(out_value);

    if( host->settings_mirror_count <= 0 )
        return false;

    *out_kind = host->settings_mirror_kind[0];
    *out_id = host->settings_mirror_id[0];
    *out_value = host->settings_mirror_value[0];
    host->settings_mirror_count--;
    for( int i = 0; i < host->settings_mirror_count; i++ )
    {
        host->settings_mirror_kind[i] = host->settings_mirror_kind[i + 1];
        host->settings_mirror_id[i] = host->settings_mirror_id[i + 1];
        host->settings_mirror_value[i] = host->settings_mirror_value[i + 1];
    }
    return true;
}

/*
 * The All Settings panel's client-side apply hub, script_3967, opens with
 * `%varbit9657 = $int0` and then switches on that same setting id. Setting 12
 * is the client layout, and the switch has no case for it — so a layout picked
 * in All Settings updated the dropdown's own label and nothing else. (The side
 * Display panel's copy of the row works because the *server* arms it and
 * answers with ~gameframe_select_mode; the All Settings copy is armed by
 * nobody, and its enclosing script kind is the one the cache marks
 * client-applied.)
 *
 * The missing case is supplied here, from the one place that can see both
 * halves: the varbit write names the setting, and the writing frame's locals
 * carry the chosen value. The body is script_3998's, which is what the row
 * would have called — window class from the choice, plus the three-way latch
 * WINDOW_STATUS carries so the server remounts the matching gameframe.
 *
 * Returns nothing: a setting id this does not claim simply falls through to
 * the ordinary varbit write, which still has to happen either way.
 */
static void
rs_cs2_settings_apply_client_layout(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int varbit_id,
    int value)
{
    struct CS2VM2_Frame* frame;
    int want_mode;
    int layout;

    assert(host);
    if( host->varbit_settings_last_changed <= 0 ||
        varbit_id != host->varbit_settings_last_changed )
        return;
    if( value != RS_CS2_SETTING_CLIENT_LAYOUT )
        return;
    assert(vm);
    if( vm->frame_sp <= 0 )
        return;
    frame = vm->frames[vm->frame_sp - 1];
    if( !frame || !frame->script ||
        frame->script->script_id != host->script_settings_client_apply )
        return;

    /* script_3967's parameters are (setting id, value, secondary value); the
     * dropdown path fills the second and passes -1 for the third. */
    layout = frame->int_locals[1];
    if( layout < 0 || layout > 2 )
        return;

    want_mode = layout == 0 ? CS2VM_WINDOW_MODE_FIXED : CS2VM_WINDOW_MODE_RESIZABLE;
    /* A locked device (window_mode_locked_fixed) keeps Fixed and its layout. */
    if( want_mode == CS2VM_WINDOW_MODE_RESIZABLE && host->window_mode_locked_fixed )
    {
        host->window_mode_refused = true;
        return;
    }
    if( host->window_mode != want_mode )
    {
        host->window_mode = want_mode;
        host->window_mode_dirty = true;
    }
    /* script_3998 writes the default too, and it is a player choice by the same
     * argument SETDEFAULTWINDOWMODE's handler makes — so it persists. */
    if( host->default_window_mode != want_mode )
    {
        host->default_window_mode = want_mode;
        host->default_window_mode_from_script = true;
    }
    host->client_layout_mode = layout;
    host->client_layout_dirty = true;
}

/* The shipped cache's dropdown hub can update its label without invoking
 * the server-applied cargo callback. Complete that one named setting from
 * the hub's actual (setting, choice, secondary) arguments. If a cache also
 * invokes8830, the existing mirror coalesces the identical choice. */
static void
rs_cs2_settings_apply_cargo_privacy(
    struct RS_CS2Host* host, struct CS2VM2_Thread* vm, int varbit_id, int setting)
{
    assert(host);
    assert(vm);
    if( varbit_id != host->varbit_settings_last_changed ||
        setting != SAILING_CARGO_PRIVACY_SETTING ||
        vm->frame_sp <= 0 ) return;
    struct CS2VM2_Frame* frame = vm->frames[vm->frame_sp - 1];
    if( !frame || !frame->script || frame->script->script_id != host->script_settings_client_apply ||
        frame->script->int_argument_count < 2 ) return;
    int value = frame->int_locals[1];
    if( !SailingCargoPrivacy_Valid(value) ) return;
    RS_CS2Host_ScriptWriteVarbit(host, SAILING_CARGO_PRIVACY_VARBIT, value);
    RS_CS2Host_QueueSettingsMirror(
        host, RS_CS2_SETTINGS_MIRROR_VARBIT, SAILING_CARGO_PRIVACY_VARBIT, value);
}

/*
 * Read one integer local without assuming the buffer reaches that far.
 *
 * A frame's locals are grown to what its occupant has actually written, and
 * everything at or above `int_locals_dirty` is zero by that buffer's own
 * invariant -- including the slots the allocation does not even cover. One
 * compare answers both, which is what makes reading local13 of a frame safe
 * to attempt before knowing the frame is the one being looked for.
 */
static int
rs_cs2_frame_int_local(struct CS2VM2_Frame const* frame, int index)
{
    assert(frame);
    assert(index >= 0);
    return index < frame->int_locals_dirty ? frame->int_locals[index] : 0;
}

/*
 * Finish the cargo-privacy row from the dropdown ENTRY script, script3852.
 *
 * This is the path the shipped cache actually takes. 3852 rewrites the row's
 * label with `cc_settext` and then calls `~settings_set_dropdown` (3967) only
 * when `$int12 == 0`; struct6372 carries `param1085=1`, so for cargo privacy
 * the apply hub is never entered, neither8830 nor3967 runs, and every mirror
 * that hangs off those two scripts stays silent. The label moved and the
 * varbit did not -- client and server both read0 whichever choice was clicked.
 *
 * The seam is the label write itself rather than "some host request happened
 * under3852": the text application is the point at which the choice has
 * demonstrably landed on a real component, and it is one boundary rather than
 * every opcode the script issues. See sailing_settings.h for why each of the
 * five locals is checked; the identification has to be this narrow because a
 * settings dropdown row is a shared script and every other row in the panel
 * runs the same code.
 *
 * Deliberately not a general varp/varbit bridge. It applies one named varbit
 * for one named row and queues the mirror that already exists -- the
 * CLIENT_CHEAT `setting VARBIT VALUE` the App flushes at the settled CS2
 * boundary, which the server validates against0..2 before storing.
 */
static void
rs_cs2_settings_apply_cargo_privacy_dropdown(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm)
{
    struct CS2VM2_Frame* frame;
    int choice;

    assert(host);
    assert(vm);
    if( vm->frame_sp <= 0 )
        return;
    frame = vm->frames[vm->frame_sp - 1];
    if( !frame || !frame->script )
        return;
    if( frame->script->script_id != SAILING_CARGO_PRIVACY_DROPDOWN_SCRIPT )
        return;
    /* Arity before locals: a different cache's3852 with a shorter signature
     * would have different parameters in these positions, not missing ones. */
    if( frame->script->int_argument_count < SAILING_CARGO_PRIVACY_DROPDOWN_ARG_COUNT )
        return;
    if( rs_cs2_frame_int_local(frame, SAILING_CARGO_PRIVACY_LOCAL_KIND) !=
        SAILING_CARGO_PRIVACY_DROPDOWN_KIND )
        return;
    if( rs_cs2_frame_int_local(frame, SAILING_CARGO_PRIVACY_LOCAL_SETTING) !=
        SAILING_CARGO_PRIVACY_SETTING )
        return;
    if( rs_cs2_frame_int_local(frame, SAILING_CARGO_PRIVACY_LOCAL_STRUCT) !=
        SAILING_CARGO_PRIVACY_STRUCT )
        return;
    /* The other branch DOES call the apply hub; leave that one to the hub. */
    if( rs_cs2_frame_int_local(frame, SAILING_CARGO_PRIVACY_LOCAL_SERVER_APPLIED) == 0 )
        return;
    choice = rs_cs2_frame_int_local(frame, SAILING_CARGO_PRIVACY_LOCAL_CHOICE);
    if( !SailingCargoPrivacy_Valid(choice) )
        return;
    RS_CS2Host_ScriptWriteVarbit(host, SAILING_CARGO_PRIVACY_VARBIT, choice);
    RS_CS2Host_QueueSettingsMirror(
        host, RS_CS2_SETTINGS_MIRROR_VARBIT, SAILING_CARGO_PRIVACY_VARBIT, choice);
}

/* Safe-area bounds (6220..6223, 6231): the canvas less the device's notch,
 * rounded corners and home bar (TORIRS_CMD_SAFE_AREA). The canvas is drawn
 * edge to edge; the mobile toplevel's dodger (script 4731) reads these to keep
 * its `safezone` and the 2D UI inside them. A desktop has no safe area: min
 * corners 0, max corners the live canvas (same source as GETCANVASSIZE).
 * GETMAXY_ALT (6231) is the same value as GETMAXY per the "alternative opcode
 * used in some contexts" note. */
static int
safearea_canvas_inset(
    int px,
    int window,
    int canvas)
{
    if( px <= 0 || window <= 0 )
        return 0;
    /* Rounded up: an inset a fraction of a canvas pixel short leaves the edge
     * of a button under the notch. */
    return (int)(((long long)px * canvas + window - 1) / window);
}

static int
exec_safearea(
    struct RS_CS2Host const* host,
    struct CS2VM2_Thread* thread,
    int opcode)
{
    int const* px = host->safe_area_px;
    int const ww = host->safe_area_window_w;
    int const wh = host->safe_area_window_h;

    switch( opcode )
    {
    case CS2_OP_SAFEAREA_GETMINX:
        return CS2VM2_PushInt(thread, safearea_canvas_inset(px[0], ww, thread->canvas_w));
    case CS2_OP_SAFEAREA_GETMINY:
        return CS2VM2_PushInt(thread, safearea_canvas_inset(px[1], wh, thread->canvas_h));
    case CS2_OP_SAFEAREA_GETMAXX:
        return CS2VM2_PushInt(
            thread, thread->canvas_w - safearea_canvas_inset(px[2], ww, thread->canvas_w));
    case CS2_OP_SAFEAREA_GETMAXY:
        return CS2VM2_PushInt(
            thread, thread->canvas_h - safearea_canvas_inset(px[3], wh, thread->canvas_h));
    case CS2_OP_SIDEBAR_SETWIDTH:
        return CS2VM2_PushInt(thread, thread->canvas_h);
    default:
        TORIRS_LOG("exec_safearea: unhandled opcode %s\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
}

static int
exec_enum_output_count(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int enum_id)
{
    /* A missing enum (a negative id too) has no outputs. */
    return CS2VM2_PushInt(thread, CfgStore_EnumCount(rs_cs2_store(host), enum_id));
}

/*
 * ENUM_GETINPUTS (8020): the enum's keys, as an int array, in the enum's own
 * order. The reference throws when the enum's input type is not exactly the
 * one asked for (deob Statics.java 59728-59737; a missing enum's is 0), and
 * dereferences a null key array for an enum with no entries; both abort the
 * script here. The client hands back one cached
 * read-only array; this VM has no read-only arrays, so each call gets a copy.
 */
static int
exec_enum_get_inputs(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request)
{
    int const enum_id = exact_request->u.ENUM_GETINPUTS.enum_id;
    int const input_type = exact_request->u.ENUM_GETINPUTS.input_type;
    struct CfgStore const* store = rs_cs2_store(host);
    int const count = CfgStore_EnumCount(store, enum_id);
    int const enum_input = CfgStore_EnumInputType(store, enum_id);
    struct CS2VM2_Array* array;
    int32_t* keys;

    if( enum_input != (input_type & 0xFFFF) )
    {
        TORIRS_LOG("cs2: ENUM_GETINPUTS: enum %d has input type '%c', asked for '%c'\n",
            enum_id,
            (char)enum_input,
            (char)input_type);
        return CS2VM_EXECNO_ERROR;
    }
    if( count <= 0 )
    {
        /* A missing enum is the default record, which has none either. */
        TORIRS_LOG("cs2: ENUM_GETINPUTS: enum %d has no entries\n", enum_id);
        return CS2VM_EXECNO_ERROR;
    }
    keys = ToriMem_Alloc(ToriMem_Script(), (size_t)count * sizeof(*keys));
    assert(keys);
    (void)CfgStore_EnumKeys(store, enum_id, keys, count);
    array = CS2VM2_ArrayNewInts(thread, keys, count);
    ToriMem_Free(ToriMem_Script(), keys);
    if( !array )
    {
        TORIRS_LOG("cs2: ENUM_GETINPUTS: array pool exhausted\n");
        return CS2VM_EXECNO_ERROR;
    }
    return CS2VM2_PushArray(thread, array);
}

static int
exec_struct_param(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int struct_id,
    int param_id)
{
    struct CfgStore const* store = rs_cs2_store(host);

    /* The ParamType decides the stack and supplies the default a struct
     * omits; struct -1 ("no struct", what a missed enum lookup pushes) is the
     * store's empty record and answers that default (deob class433.java
     * 19-36, Statics.java 57608-57626). */
    if( CfgStore_ParamType(store, param_id)->base == CFGSTORE_PARAM_STRING )
    {
        char const* value = CfgStore_StructParamString(store, struct_id, param_id);
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, value ? value : ""));
    }
    return CS2VM2_PushInt(thread, CfgStore_StructParamInt(store, struct_id, param_id));
}

/*
 * CC_PARAM (1703): read a component's runtime param table.
 *
 * A miss is the common case, not an error — the table starts empty and only
 * CC_SETPARAM fills it — and it answers with the ParamType's own
 * default, which is what the scripts' `= -1` guards are testing for, read from
 * the config store. Unlike STRUCT_PARAM this
 * never pushes a string: the opcode's arity is int-out, so a string-typed param
 * (which no read site in cache.osrs239 asks for) answers with 0 rather than
 * unbalancing the caller's stack.
 */
static int
exec_cc_getcomponentparam(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int component_id,
    int param_id)
{
    struct UITree* tree = rs_cs2_tree(host);
    struct CfgStore_ParamType const* param;
    int value = 0;
    if( UITree_ComponentParamGet(tree, component_id, param_id, &value) )
        return CS2VM2_PushInt(thread, value);

    param = CfgStore_ParamType(rs_cs2_store(host), param_id);
    return CS2VM2_PushInt(thread, param->base != CFGSTORE_PARAM_STRING ? param->default_int : 0);
}

/*
 * IF_PARAM (2703): the same table, for a component named by
 * argument, with the caller's own answer for a miss.
 *
 * Unlike CC_PARAM this never consults the ParamType's default and
 * so never yields: the script supplied the value it wants back, which is the
 * whole point of the third argument. `value` carries it.
 */
static int
exec_if_getcomponentparam(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int component_id,
    int param_id,
    int default_value)
{
    struct UITree* tree = rs_cs2_tree(host);
    int value = 0;

    if( UITree_ComponentParamGet(tree, component_id, param_id, &value) )
        return CS2VM2_PushInt(thread, value);
    return CS2VM2_PushInt(thread, default_value);
}

/*
 * A members obj seen from a free world. The reference rebuilds such an obj
 * when it decodes it on a world without the members flag (deob
 * class411.java 797-825; its obj cache is cleared on a world change,
 * Statics.java 44895-44906): the name gains " (Members)" unless it is a
 * note, bought form or placeholder; the examine text says to log in to a
 * members' server; the ground ops are only "Take" (op 3); every inventory op
 * but the fifth goes, with its sub-ops; the shift-click op falls back to the
 * "Drop" rule; it is neither tradeable nor buyable; and every param whose
 * ParamType says autodisable goes. The config store keeps the obj as the
 * cache states it; the ops apply the rule. The world's members flag is bit 0
 * of WORLDFLAGS (RS_CS2ClientState::world_flags).
 */
static bool
rs_cs2_obj_members_on_free_world(
    struct RS_CS2Host* host,
    struct CfgStore const* store,
    int item_id)
{
    return (host->client.world_flags & 1) == 0 && CfgStore_ObjMembers(store, item_id);
}

#define RS_CS2_OBJ_FREE_WORLD_SUFFIX " (Members)"
#define RS_CS2_OBJ_FREE_WORLD_DESC "Login to a members' server to use this object."

static int
exec_oc_param(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int param_id,
    int item_id)
{
    struct CfgStore const* store = rs_cs2_store(host);

    struct CfgStore_ParamType const* type = CfgStore_ParamType(store, param_id);
    /* An autodisable param is gone from a members obj on a free world: the
     * ParamType default answers, as for an obj without it. */
    int const id = type->autodisable && rs_cs2_obj_members_on_free_world(host, store, item_id) ? -1 : item_id;

    /* item -1 (an empty slot) is the store's default obj and answers the
     * ParamType default. */
    if( type->base == CFGSTORE_PARAM_STRING )
    {
        char const* value = CfgStore_ObjParamString(store, id, param_id);
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, value ? value : ""));
    }
    return CS2VM2_PushInt(thread, CfgStore_ObjParamInt(store, id, param_id));
}

/* NC_PARAM / LC_PARAM: the same answer as exec_oc_param, over an npc or a loc. */
static int
exec_type_param(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int param_id,
    int type_id,
    bool is_npc)
{
    struct CfgStore const* store = rs_cs2_store(host);

    /* A type id below zero (an empty target) is the store's empty record and
     * answers the ParamType default. Neither op transforms a multinpc or a
     * multiloc (deob Statics.java 57564-57585, 58598-58634). */
    if( CfgStore_ParamType(store, param_id)->base == CFGSTORE_PARAM_STRING )
    {
        char const* value = is_npc ? CfgStore_NpcParamString(store, type_id, param_id)
                                   : CfgStore_LocParamString(store, type_id, param_id);
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, value ? value : ""));
    }
    return CS2VM2_PushInt(
        thread,
        is_npc ? CfgStore_NpcParamInt(store, type_id, param_id) : CfgStore_LocParamInt(store, type_id, param_id));
}

/*
 * OC_CERT / OC_UNCERT are answered in RS_CS2Host_Exec: the noted form of an
 * unnoted obj (a cert link with no cert template), the unnoted form of a
 * note (link and template both stated), else the id itself (deob
 * Statics.java 55049-55068, 55069-55080).
 *
 * OC_COST / OC_STACKABLE / OC_MEMBERS, read from the
 * config store, where a note, a bought form and a placeholder already carry
 * the fields they take from their link and their template (deob
 * class411.java 716-796). OC_STACKABLE answers 1 only for a stackable of 1
 * (Statics.java 55031-55048).
 */
static int
exec_oc_int_param(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id,
    enum CS2VM_OC_IntField field)
{
    struct CfgStore const* store = rs_cs2_store(host);
    int value = 0;

    if( item_id < 0 )
        return CS2VM2_PushInt(thread, 0);

    switch( field )
    {
    case CS2VM_OC_INT_COST:
        value = CfgStore_ObjCost(store, item_id);
        break;
    case CS2VM_OC_INT_STACKABLE:
        value = CfgStore_ObjStackable(store, item_id) == 1;
        break;
    case CS2VM_OC_INT_MEMBERS:
        value = CfgStore_ObjMembers(store, item_id);
        break;
    case CS2VM_OC_INT_ID:
        value = item_id;
        break;
    }
    return CS2VM2_PushInt(thread, value);
}

static int
exec_oc_name(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id)
{
    struct CfgStore const* store = rs_cs2_store(host);
    char const* name = CfgStore_ObjName(store, item_id);

    /* A missing obj (an empty slot's -1 too) is the default type, named
     * "null" (deob Statics.java 24438). */
    if( !name )
        name = "null";
    if( rs_cs2_obj_members_on_free_world(host, store, item_id) &&
        !(CfgStore_ObjHot(store, item_id)->flags &
          (CFGSTORE_OBJ_CERT_TEMPLATE | CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE | CFGSTORE_OBJ_BOUGHT_TEMPLATE)) )
    {
        char named[256];
        snprintf(named, sizeof(named), "%s%s", name, RS_CS2_OBJ_FREE_WORLD_SUFFIX);
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, named));
    }
    return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, name));
}

static int
exec_nc_name(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int npc_id)
{
    char const* name = CfgStore_NpcName(rs_cs2_store(host), npc_id);

    /* A missing npc (a negative id too) is the default record, named "null". */
    if( !name || name[0] == '\0' )
        name = "null";
    return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, name));
}

/*
 * OC_PLACEHOLDER / OC_UNPLACEHOLDER: the bank-placeholder form of an obj and
 * back, read off the cache's 148/149 linkage exactly the way the note pair
 * (97/98) is read — an *item* states `placeholder_link` and no template, a
 * *placeholder* states both and its link is the item.
 *
 * Either direction answers the input id when there is no other form, which is
 * what makes `oc_unplaceholder($obj) ! $obj` the client's "is this slot a
 * placeholder" test (script 278 `bankmain_drawitem`); the server's
 * SS_OP_OC_PLACEHOLDER answers the same way from the same two fields.
 */
static int
exec_oc_placeholder_pair(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int item_id)
{
    struct CfgStore const* store = rs_cs2_store(host);

    /* item -1 (empty slot) passes straight through. */
    if( item_id < 0 )
        return CS2VM2_PushInt(thread, item_id);
    if( exact_request->kind == CS2VM_HOST_REQUEST_OC_PLACEHOLDER )
        return CS2VM2_PushInt(thread, CfgStore_ObjPlaceholder(store, item_id));
    return CS2VM2_PushInt(thread, CfgStore_ObjUnplaceholder(store, item_id));
}

static int
exec_oc_unplaceholder(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int item_id)
{
    return exec_oc_placeholder_pair(host, thread, exact_request, item_id);
}

/* OC_OP/OC_IOP: ground/inventory right-click action string at a menu slot
 * (op_index 0..4). Real data, following the exact OC_NAME yield-on-miss shape. */
static int
exec_oc_op(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int opcode,
    int item_id,
    int op_index)
{
    struct CfgStore const* store = rs_cs2_store(host);
    char const* action;

    if( item_id < 0 )
        return CS2VM2_PushStr(thread, CS2VM2_StrEmpty(thread));
    /* op_index is the script's 1..5 less one; out of range answers "" (deob
     * Statics.java 54923-54970). A bought form's and a placeholder's iops are
     * the ones their link and template give them (class411.java 716-796). */
    if( rs_cs2_obj_members_on_free_world(host, store, item_id) )
    {
        /* Ground ops: only "Take"; inventory ops: only the fifth. */
        if( opcode == CS2_OP_OC_IOP )
            action = op_index == 4 ? CfgStore_ObjIop(store, item_id, 4) : NULL;
        else
            action = op_index == 2 ? "Take" : NULL;
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, action ? action : ""));
    }
    action = opcode == CS2_OP_OC_IOP ? CfgStore_ObjIop(store, item_id, op_index)
                                     : CfgStore_ObjOp(store, item_id, op_index);
    return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, action ? action : ""));
}

/* OC_DESC: the examine text, a note's synthesised from its link's. */
static int
exec_oc_examine(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id)
{
    char const* desc;

    if( item_id < 0 )
        return CS2VM2_PushStr(thread, CS2VM2_StrEmpty(thread));
    if( rs_cs2_obj_members_on_free_world(host, rs_cs2_store(host), item_id) )
        return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, RS_CS2_OBJ_FREE_WORLD_DESC));
    desc = CfgStore_ObjDesc(rs_cs2_store(host), item_id);
    return CS2VM2_PushStr(thread, CS2VM2_StrDup(thread, desc ? desc : ""));
}

static int
exec_oc_placeholder(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int item_id)
{
    return exec_oc_placeholder_pair(host, thread, exact_request, item_id);
}

/*
 * STOCKMARKET_SELLABLE (3931) / STOCKMARKET_BUYABLE (3939): the obj config's
 * opcode-65 Grand Exchange flag, which the reference keeps twice (ObjType
 * field5058 / field5059) because the two forms part company:
 *
 *   - a placeholder or a bought variant is neither;
 *   - on a world without the members flag a members item cannot be bought,
 *     but it can still be sold.
 *
 * An id with no config builds the reference's default type, which is neither.
 */
static int
exec_stockmarket_obj_flag(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request)
{
    struct CS2VM_HostSignatureArgs const* const args =
        (struct CS2VM_HostSignatureArgs const*)&exact_request->u;
    int const item_id = args->ints[0];
    struct CfgStore const* store = rs_cs2_store(host);
    bool flag;
    if( item_id < 0 )
        return CS2VM2_PushInt(thread, 0);
    /* field5058 / field5107 in the store: a placeholder's and a bought
     * form's are clear already. */
    if( exact_request->kind == CS2VM_HOST_REQUEST_STOCKMARKET_SELLABLE )
        return CS2VM2_PushInt(thread, CfgStore_ObjGeSellable(store, item_id));
    flag = CfgStore_ObjGeBuyable(store, item_id) != 0;
    if( CfgStore_ObjMembers(store, item_id) && (host->client.world_flags & 1) == 0 )
        flag = false;
    return CS2VM2_PushInt(thread, flag ? 1 : 0);
}

/*
 * STOCKMARKET_VALUE (3932): (status, price). The Java client has no such
 * command; the native client answers from its downloaded price database, with
 * status READY (2 -- the one value the scripts test, torirs_gi_price) and the
 * price when the obj has a row. This client has no price database, so every
 * obj answers not-ready with price -1, and the scripts take their oc_cost
 * fallback.
 */
#define RS_CS2_STOCKMARKET_VALUE_NOT_READY 0
static int
exec_stockmarket_value(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread)
{
    if( CS2VM2_PushInt(thread, RS_CS2_STOCKMARKET_VALUE_NOT_READY) != CS2VM_EXECNO_OK )
        return CS2VM_EXECNO_ERROR;
    if( RS_CS2Host_GePricesAreLong(host) )
        return CS2VM2_PushLong(thread, -1);
    return CS2VM2_PushInt(thread, -1);
}

/* OC_BYID (4224): an id in 0..(the obj group's file count - 1), else -1
 * (deob Statics.java 55250-55262). */
static int
exec_oc_byid(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id)
{
    return CS2VM2_PushInt(thread, CfgStore_ObjById(rs_cs2_store(host), item_id));
}

static void
rs_cs2_item_search_clear(struct RS_CS2Host* host)
{
    ToriMem_Free(ToriMem_Script(), host->item_search_results);
    host->item_search_results = NULL;
    host->item_search_count = 0;
    host->item_search_cap = 0;
    host->item_search_index = 0;
}

/* The most ids a plugin's answer to the GE search may give (RuneLite caps its
 * own at 250). */
#define RS_CS2_ITEM_SEARCH_HOOK_MAX 256

/* A CP-1252 byte as the Java char the reference compares names by (String
 * compareTo): the same code unit for every byte but 0x80..0x9F, which
 * windows-1252 maps above 0xFF. */
static int
rs_cs2_cp1252_char(unsigned char c)
{
    static unsigned short const k_c1[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
    };
    return c >= 0x80 && c < 0xA0 ? k_c1[c - 0x80] : c;
}

/* Java's String.compareTo over two CP-1252 names. */
static int
rs_cs2_name_compare(
    char const* a,
    char const* b)
{
    for( ; *a && *b; a++, b++ )
    {
        int const d = rs_cs2_cp1252_char((unsigned char)*a) - rs_cs2_cp1252_char((unsigned char)*b);
        if( d )
            return d;
    }
    return (int)strlen(a) - (int)strlen(b);
}

/* The reference's sort of a search's results by name, as it is (deob
 * Statics.method8442, Statics.java 1699-1739): a quicksort on the middle
 * element whose comparison alternates between < and <= by position, so names
 * that tie land where it puts them. The names are the ones the search read
 * (CfgStore_ObjSearchName: a free world's " (Members)" included). */
static void
rs_cs2_item_search_sort(
    struct CfgStore const* store,
    int free_world,
    int* ids,
    int lo,
    int hi)
{
    int mid, at, pivot_id;
    char const* pivot;
    char pivot_buf[512];
    char name_buf[512];

    if( lo >= hi )
        return;
    mid = (lo + hi) / 2;
    pivot_id = ids[mid];
    ids[mid] = ids[hi];
    ids[hi] = pivot_id;
    pivot = CfgStore_ObjSearchName(store, pivot_id, free_world, pivot_buf, sizeof(pivot_buf));
    at = lo;
    for( int i = lo; i < hi; i++ )
    {
        int const tmp = ids[i];
        char const* const name = CfgStore_ObjSearchName(store, ids[i], free_world, name_buf, sizeof(name_buf));
        if( rs_cs2_name_compare(name, pivot) >= (i & 1) )
            continue;
        ids[i] = ids[at];
        ids[at++] = tmp;
    }
    ids[hi] = ids[at];
    ids[at] = pivot_id;
    rs_cs2_item_search_sort(store, free_world, ids, lo, at - 1);
    rs_cs2_item_search_sort(store, free_world, ids, at + 1, hi);
}

/* The most matches a search keeps; one more and it answers -1 with none
 * (deob Statics.java 36503-36578). */
#define RS_CS2_ITEM_SEARCH_MAX 250

/*
 * OC_FIND/OC_FINDNEXT/OC_FINDRESET: the stateful item-name search, as the
 * reference makes it (Statics.method6541): every obj id in the group, notes
 * and placeholders skipped, GE-buyable ones only when asked, whose name
 * contains the lowercased query; more than 250 is a count of -1 and no
 * results; the results sorted by name. FINDNEXT walks them, -1 past the end;
 * FINDRESET puts the cursor back to the start.
 */
static int
exec_oc_find(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int opcode,
    char const* query)
{
    struct CfgStore const* store = rs_cs2_store(host);
    bool const ge_tradeable_only =
        opcode == CS2_OP_OC_FIND && exact_request->u.OC_FIND.ge_tradeable_only;
    int const free_world = (host->client.world_flags & 1) == 0;
    char lower[256];
    size_t qidx = 0;
    int ids[RS_CS2_ITEM_SEARCH_MAX];
    int n;

    if( opcode == CS2_OP_OC_FINDRESET )
    {
        host->item_search_index = 0;
        return CS2VM_EXECNO_OK;
    }

    if( opcode == CS2_OP_OC_FINDNEXT )
    {
        int next_id = -1;
        if( host->item_search_index < host->item_search_count )
            next_id = host->item_search_results[host->item_search_index++];
        return CS2VM2_PushInt(thread, next_id);
    }

    /* OC_FIND: start a fresh search, discarding any previous results. */
    rs_cs2_item_search_clear(host);
    if( !query )
        query = "";

    /* The GE search, offered to the plugins first (RuneLite's
     * GrandExchangeSearched, which the reference posts before its scan): an
     * answer replaces the scan. */
    if( ge_tradeable_only && host->item_search && query[0] != '\0' )
    {
        int hook_ids[RS_CS2_ITEM_SEARCH_HOOK_MAX];
        int const hn = host->item_search(
            host->item_search_user, query, true, hook_ids, RS_CS2_ITEM_SEARCH_HOOK_MAX);
        if( hn >= 0 )
        {
            if( hn > 0 )
            {
                host->item_search_results = ToriMem_Calloc(ToriMem_Script(), (size_t)hn, sizeof(int));
                assert(host->item_search_results);
                memcpy(host->item_search_results, hook_ids, sizeof(int) * (size_t)hn);
            }
            host->item_search_count = hn;
            host->item_search_cap = hn;
            host->item_search_index = 0;
            return CS2VM2_PushInt(thread, hn);
        }
    }

    /* The reference lowercases the query (String.toLowerCase); the store
     * lowercases names the same way as it scans. */
    for( ; query[qidx] != '\0' && qidx + 1 < sizeof(lower); qidx++ )
    {
        char ch = query[qidx];
        if( ch >= 'A' && ch <= 'Z' )
            ch = (char)(ch - 'A' + 'a');
        lower[qidx] = ch;
    }
    lower[qidx] = '\0';

    /* On a free world the scan meets each obj as the reference decodes it
     * there -- a members obj not buyable, its name with " (Members)" -- before
     * the 250 cap counts it (CfgStore_ObjFind). */
    n = CfgStore_ObjFind(store, lower, ge_tradeable_only, free_world, ids, RS_CS2_ITEM_SEARCH_MAX);
    if( n < 0 )
    {
        host->item_search_count = -1;
        return CS2VM2_PushInt(thread, -1);
    }
    rs_cs2_item_search_sort(store, free_world, ids, 0, n - 1);
    if( n > 0 )
    {
        host->item_search_results = ToriMem_Calloc(ToriMem_Script(), (size_t)n, sizeof(int));
        assert(host->item_search_results);
        memcpy(host->item_search_results, ids, sizeof(int) * (size_t)n);
    }
    host->item_search_count = n;
    host->item_search_cap = n;
    host->item_search_index = 0;
    return CS2VM2_PushInt(thread, n);
}

/*
 * OC_SHIFTCLICKIOP: which inventory op shift-clicking an obj should run.
 *
 * Reference Statics.method9053 (opcode 4213's handler), on ObjType:
 *
 *     if( shiftClickDropIndex >= 0 )  op = inv_actions[i] ? i : -1;
 *     else if( shiftClickDropIndex == -1 )  op = -1;          // opted out
 *     else                                                    // -2, unstated
 *         op = "Drop".equalsIgnoreCase(inv_actions[4]) ? 4 : -1;
 *
 * and the opcode pushes `op + 1` — a 1-based op number, matching CC_GETOP /
 * CC_SETOP — or -1. Both halves matter: script6012 tests the result against
 * -1 and then feeds it to CC_GETOP through enum_4303, so returning the 0-based
 * index would promote the op one slot too early.
 *
 * The -2 fallback is what actually drives shift-drop, since almost no obj
 * states opcode 42: "Drop" being the 5th inventory op is the rule, and the
 * cache field only exists to override it (e.g. shiftclickdrop=2 on items whose
 * 5th op is something else).
 */
static int
exec_oc_shiftclickiop(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id)
{
    int index;

    if( item_id < 0 )
        return CS2VM2_PushInt(thread, -1);
    if( rs_cs2_obj_members_on_free_world(host, rs_cs2_store(host), item_id) )
    {
        /* Stated as -2 on a free world: "Drop" as the fifth op, or none. */
        char const* drop = CfgStore_ObjIop(rs_cs2_store(host), item_id, 4);
        index = drop && strcasecmp(drop, "Drop") == 0 ? 4 : -1;
    }
    else
        index = CfgStore_ObjShiftClickIop(rs_cs2_store(host), item_id);
    return CS2VM2_PushInt(thread, index < 0 ? -1 : index + 1);
}

/* OC_WEARPOS / WEARPOS2 / WEARPOS3 (4214-4216): the obj's equip slots
 * (field5118, field5085, field5098), -1 where it states none; OC_WEIGHT
 * (4217): its weight (field5103). Deob Statics.java 55184-55212. */
static int
exec_oc_wearpos(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id,
    int which)
{
    assert(which >= 0);
    assert(which < 3);
    return CS2VM2_PushInt(thread, CfgStore_ObjCold(rs_cs2_store(host), item_id)->wearpos[which]);
}

static int
exec_oc_weight(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id)
{
    return CS2VM2_PushInt(thread, CfgStore_ObjCold(rs_cs2_store(host), item_id)->weight);
}

/*
 * OC_ISUBOP (4222): obj, inventory op 1..5, sub-op 1..n -> the sub-op's text,
 * "" when the op, the obj's sub-ops or that sub-op is absent (deob
 * Statics.java 54971-55030). The bank's item draw asks it for every op of
 * every item it draws.
 */
static int
exec_oc_isubop(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    int item_id,
    int op,
    int sub)
{
    struct CfgStore const* store = rs_cs2_store(host);
    char const* text = NULL;

    if( rs_cs2_obj_members_on_free_world(host, store, item_id) && op != 5 )
        return CS2VM2_PushStr(thread, CS2VM2_StrEmpty(thread));
    if( op >= 1 && op <= 5 && sub >= 1 && CfgStore_ObjIop(store, item_id, op - 1) )
        text = CfgStore_ObjIopSubop(store, item_id, op - 1, sub - 1);
    return CS2VM2_PushStr(thread, text ? CS2VM2_StrDup(thread, text) : CS2VM2_StrEmpty(thread));
}

static int
exec_set_graphic(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int graphic_id)
{
    struct UITree* tree = rs_cs2_tree(host);
    (void)thread;

    if( torirs_objicon_debug() )
        TORIRS_LOG("GFXDBG: com=0x%08x gfx=%d\n",
            (unsigned)component_id,
            graphic_id);

    (void)exact_request;
    if( graphic_id >= 0 && !rs_cs2_sprite_ready(host, graphic_id) )
    {
        /* Not resident: a sprite only puts something on screen, so the op
         * never waits for one. The node is bound to a scene id now and drawn
         * without the picture until Task_SpriteFillContinuation fills that id
         * (UITreeSceneBridge_BindSprite) -- a few frames late on a slow read,
         * as the reference's draw skips a graphic that has not arrived. An id
         * the table does not list binds to -1, which clears it. */
        (void)UITree_ApplyGraphic(
            tree,
            component_id,
            graphic_id < 1000000
                ? UITreeSceneBridge_BindSprite(rs_cs2_bridge(host), graphic_id)
                : -1,
            0);
        return CS2VM_EXECNO_OK;
    }

    /* Upload to scene then store scene element id on the node. */
    {
        int scene_id = graphic_id;
        if( graphic_id >= 0 && graphic_id < 1000000 )
            scene_id = UITreeSceneBridge_EnsureSprite(rs_cs2_bridge(host), graphic_id);
#if UITREE_CLICK_DEBUG
        TORIRS_LOG("uitree_click: SETGRAPHIC component_id=%d graphic_id=%d scene_id=%d\n",
            component_id,
            graphic_id,
            scene_id);
#endif
        (void)UITree_ApplyGraphic(tree, component_id, scene_id, 0);
    }
    return CS2VM_EXECNO_OK;
}

/*
 * setfeedbacksprite(sprite, fade) -- Jagex Minimenu::SetFeedbackSprite (desktop
 * 216; Android 241 FUN_0068fa50). Bound the way cc_setgraphic binds a graphic:
 * never a wait; a sprite that is not resident is drawn once
 * Task_SpriteFillContinuation fills the bound scene id.
 */
static int
exec_set_feedback_sprite(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* request)
{
    struct CS2VM_HostSignatureArgs const* args = &request->u.SETFEEDBACKSPRITE.args;
    struct RS_CS2ClientState* state = &host->client;
    int const sprite = args->ints[0];

    (void)thread;
    state->feedback_sprite = sprite;
    state->feedback_fade = args->ints[1] == 1;
    state->feedback_scene = -1;
    if( sprite >= 0 && sprite < 1000000 )
        state->feedback_scene = UITreeSceneBridge_BindSprite(rs_cs2_bridge(host), sprite);
    return CS2VM_EXECNO_OK;
}

/*
 * cc_setobject's pose on a MODEL widget: the objtype's own 2D presentation,
 * or the cell shows a close-up of one face rather than an item.
 *
 * CC_CREATE leaves a MODEL node at zoom 100, and 100 in these units is a
 * camera roughly twenty times too close: `zoom2d` is what the icon rasteriser
 * uses (default 2000, see bridge_rasterize_obj_icon) and it is the same scale
 * the widget draw wants. The angles come from the same three fields for the
 * same reason -- an item drawn at its model's own orientation is not the
 * shape players recognise. xof2d/yof2d are the other half of the same
 * composition and are not optional: `arrow_shaft` carries yof2d -29, and
 * without it the shaft projects clean out of its cell. The reference stores
 * both (field4089/field4090); the widget transform adds `model_x_offset` to
 * camera X as a translation on every backend.
 *
 * This is the CS2 twin of the IF_SETOBJECT packet path (app_if_obj_pose).
 * The two differ only in where the divisor comes from: the packet carries a
 * wire zoom, the opcode's second argument is a COUNT, so there is nothing to
 * divide by here.
 *
 * The reference writes the pose INSIDE the opcode (Statics.java, CC_SETOBJECT:
 * modelAngleX/Y/Z, offsets and modelZoom from the objtype before it returns),
 * so a cc_setmodelangle the script makes after it wins, and cc_getmodelzoom
 * reads it at once. So the pose is written when the set runs, never when the
 * model lands: the welcome screen's loading circle (loading_icon_orbit_build)
 * sets each rune's obj and then its own staggered zoom, and a pose written
 * when the models landed put all thirteen back on zoom2d, so the circle
 * pulsed all at once instead of turning.
 */
static void
rs_cs2_pose_obj_model(
    struct RS_CS2Host* host,
    int component_id,
    int render_obj)
{
    struct UITree* tree = rs_cs2_tree(host);
    /* The objtype's 2D pose, from the config store: written inside the op, as
     * the reference writes it (deob Statics.java 42794-42800), whatever of
     * the model has arrived -- all six, the z angle (zan2d) included: the
     * component's modelAngleZ (field4445) is what the draw rolls the model by
     * (class212.java 772-774), and cc_getmodelangle_z reads it back. */
    struct CfgStore_ObjCold const* pose = CfgStore_ObjCold(rs_cs2_store(host), render_obj);

    (void)UITree_SetModelPoseAt(
        tree,
        UITree_FindByComponentId(tree, component_id),
        pose->offset_x2d,
        pose->offset_y2d,
        pose->xan2d,
        pose->yan2d,
        pose->zan2d,
        pose->zoom2d > 0 ? pose->zoom2d : 2000);
}

/* cc_setobject's model, once the obj's model is here (or will never be): on a
 * MODEL widget the obj's 3D interface model, answering the objtype it drew
 * (the stack variant's when there is one), else (or with no model) the obj's
 * icon, answering -1 with the icon's scene id (or -1) in *out_icon. Writes no
 * pose. */
static int
rs_cs2_bind_object_model(
    struct RS_CS2Host* host,
    int component_id,
    int obj_id,
    int count,
    int num_mode,
    int* out_icon)
{
    struct UITree* tree = rs_cs2_tree(host);
    struct CacheProvider* provider = rs_cs2_provider(host);
    int scene_id = -1;
    int atlas_index = 0;

    assert(out_icon);
    *out_icon = -1;

    /*
     * A type-6 (MODEL) widget draws the obj in 3D, not as its 2D icon.
     *
     * The reference's `IfType.getModel` prefers `objectId` over `modelId` and
     * builds the ObjType's interface model from it; only the type-5 GRAPHIC
     * path uses the baked 32x32 sprite. Handing a MODEL node the sprite id
     * left `rs_model.gamecache_model_id` at the -1 CC_CREATE gives it, and the
     * emit arm reads exactly that field — so the node described as "nothing to
     * draw" and the cell rendered as an empty button.
     *
     * Found on `skillmulti` (the make-menu), whose eighteen product cells are
     * `cc_create(^iftype_model)` + `cc_setobject_nonum` — every cell drew its
     * beige button, its keyboard hint and its tooltip, and no item.
     *
     * `EnsureObjModel` takes no count: it is the base inventory model, so a
     * stackable's cell shows one of the thing rather than the pile variant
     * `count` would select. The panel never draws a number on these cells
     * (num_mode 2), so the pile is decoration the reference happens to have
     * and this does not.
     */
    int32_t model_idx = UITree_FindByComponentId(tree, component_id);

    if( model_idx >= 0 && UITree_CompType(tree, model_idx) == UIELEM_RS_MODEL )
    {
        /* The stack variant, when the obj has one. Baking the BASE model
         * for a stackable asks for a model the loader never fetched — the
         * make-menu's `arrow_shaft` cell drew nothing while the bows
         * beside it drew fine, because `count` is ^max_32bit_int and the
         * loader had resolved the "many" variant. */
        int render_obj = ObjModelLoad_RenderObjId(provider, obj_id, count);
        int obj_model = UITreeSceneBridge_EnsureObjModel(rs_cs2_bridge(host), render_obj);

        if( obj_model > 0 )
        {
            /* Both: the obj is what the minimenu and the tooltip read, the
             * model is what the emit walk draws. */
            (void)UITree_ApplyObject(tree, component_id, obj_id, count, -1, 0, num_mode);
            (void)rs_cs2_apply_model(host, component_id, obj_model);
            return render_obj;
        }
        /* No model for this obj — fall through to the icon, which is at
         * least something the player can identify. */
    }

    scene_id = UITreeSceneBridge_EnsureObjIcon(rs_cs2_bridge(host), obj_id, count);

#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SETOBJECT component_id=%d obj_id=%d count=%d scene_id=%d\n",
        component_id,
        obj_id,
        count,
        scene_id);
#endif
    if( torirs_objicon_debug() )
    {
        int32_t dbg = UITree_FindByComponentId(tree, component_id);
        TORIRS_LOG("OBJICON: apply com=0x%08x obj=%d scene=%d idx=%d type=%d\n",
            (unsigned)component_id,
            obj_id,
            scene_id,
            (int)dbg,
            dbg >= 0 ? (int)UITree_CompType(tree, dbg) : -1);
    }
    (void)UITree_ApplyObject(tree, component_id, obj_id, count, scene_id, atlas_index, num_mode);
    *out_icon = scene_id;
    return -1;
}

/* cc_setobject with everything resident: the model and its pose, or the
 * icon. Answers the icon's scene id when the cell took the icon, else -1. */
static int
rs_cs2_set_object_resident(
    struct RS_CS2Host* host,
    int component_id,
    int obj_id,
    int count,
    int num_mode)
{
    int icon = -1;
    int const render_obj =
        rs_cs2_bind_object_model(host, component_id, obj_id, count, num_mode, &icon);

    /* Posed from the obj itself, not the stack variant its count draws as:
     * the reference reads the pose off the obj the op names (deob
     * Statics.java 42794-42800). */
    if( render_obj >= 0 )
        rs_cs2_pose_obj_model(host, component_id, obj_id);
    return icon;
}

void
RS_CS2Host_SetObjectModelLanded(
    struct RS_CS2Host* host,
    int component_id,
    int obj_id,
    int count,
    int num_mode)
{
    int icon = -1;
    assert(host);
    (void)rs_cs2_bind_object_model(host, component_id, obj_id, count, num_mode, &icon);
}


static int
exec_set_object(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int obj_id,
    int count,
    int num_mode)
{
    struct UITree* tree = rs_cs2_tree(host);
    struct CacheProvider* provider = rs_cs2_provider(host);
    (void)thread;
    if( torirs_objicon_debug() )
        TORIRS_LOG("OBJICON: enter com=0x%08x obj=%d count=%d needs=%d\n",
            (unsigned)component_id,
            obj_id,
            count,
            ObjModelLoad_NeedsWork(provider, obj_id, count));

    if( obj_id < 0 )
    {
#if UITREE_CLICK_DEBUG
        TORIRS_LOG("uitree_click: SETOBJECT component_id=%d obj_id=%d count=%d (clear)\n",
            component_id,
            obj_id,
            count);
#endif
        (void)UITree_ApplyObject(tree, component_id, UITREE_NO_OBJ, 0, -1, 0, 0);
        return CS2VM_EXECNO_OK;
    }

    /* An icon cell whose item was ready before and has lost nothing since
     * (engine/obj_icon_memo.h): the answer the full test below would give,
     * read back. A MODEL widget takes the full path -- it draws the obj's
     * model and poses it, which the memo does not cover. */
    {
        int const remembered =
            UITreeSceneBridge_ObjIconRemembered(rs_cs2_bridge(host), obj_id, count);
        if( remembered > 0 && !torirs_objicon_debug() )
        {
            int32_t const cell = UITree_FindByComponentId(tree, component_id);
            if( cell < 0 || UITree_CompType(tree, cell) != UIELEM_RS_MODEL )
            {
                (void)UITree_ApplyObject(
                    tree, component_id, obj_id, count, remembered, 0, num_mode);
                return CS2VM_EXECNO_OK;
            }
        }
    }

    /* Read before the test, so a drop during it leaves what is remembered
     * below stale rather than wrong. */
    uint64_t const drop_revision = CacheProvider_AssetDropRevision(provider);
    /* The icon needs the objtype, its count variant, the inventory model and
     * that model's textures. Task_ObjModelLoad fetches all of them, so ask it
     * once whether anything is missing rather than yielding per piece. */
    bool const ready = !ObjModelLoad_NeedsWork(provider, obj_id, count);
    if( !ready )
    {
        /*
         * An ICON cell does not wait. Store the obj on the node now — the
         * row's ops, tooltip and stack number all read it, and only the
         * picture is missing — and let the app bake and bind the icon off the
         * script's back (see RS_CS2Host.widget_obj_icon_continuation).
         *
         * A MODEL widget draws the obj in 3D: the set poses it now
         * (rs_cs2_pose_obj_model) and its task binds the model once it is
         * here (widget_obj_model_continuation, just below). A host with neither hook
         * yields as before.
         */
        int32_t const pending_idx =
            UITree_FindByComponentId(tree, component_id);
        bool const draws_model =
            pending_idx >= 0 && UITree_CompType(tree, pending_idx) == UIELEM_RS_MODEL;

        if( !draws_model && host->widget_obj_icon_continuation )
        {
            (void)UITree_ApplyObject(tree, component_id, obj_id, count, -1, 0, num_mode);
            host->widget_obj_icon_continuation(host->world_user, component_id, obj_id, count);
            return CS2VM_EXECNO_OK;
        }
        /* A MODEL widget's model is visual too (task_cs2_run.c, the yield
         * table): the obj is on the node now, its model draws nothing until
         * it is here, and the app binds it when it is
         * (RS_CS2Host_SetObjectModelLanded). Its pose is not visual -- the
         * reference writes it in the opcode, and the script's next
         * cc_setmodelangle must land on top of it -- so it is written now,
         * from the config store's record of the obj the op names (not its
         * stack variant: deob Statics.java 42794-42800). */
        if( draws_model && host->widget_obj_model_continuation )
        {
            (void)UITree_ApplyObject(tree, component_id, obj_id, count, -1, 0, num_mode);
            (void)rs_cs2_apply_model(host, component_id, -1);
            rs_cs2_pose_obj_model(host, component_id, obj_id);
            host->widget_obj_model_continuation(host->world_user, component_id, obj_id, count, num_mode);
            return CS2VM_EXECNO_OK;
        }
        /* A host without the hooks (a test, a tool) waits for the obj's
         * model, as every set did before the continuations. */
        if( !rs_cs2_await_spent(thread, exact_request->kind, obj_id, count) )
            return rs_cs2_yield_load(host, thread, exact_request, obj_id, count);
        /* Still incomplete after the load — a texture that failed, say. Build
         * the icon from what did arrive; the raster skips missing faces. */
    }

    int const icon = rs_cs2_set_object_resident(host, component_id, obj_id, count, num_mode);
    /* Only a complete item is remembered: one built from a partial load is
     * asked again next time, as before. */
    if( ready && icon > 0 )
        UITreeSceneBridge_ObjIconRemember(rs_cs2_bridge(host), obj_id, count, drop_revision, icon);
    return CS2VM_EXECNO_OK;
}

static int
exec_set_text_font(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int requested_font_id)
{
    (void)thread;
    (void)exact_request;

    if( requested_font_id >= 0 && !rs_cs2_font_ready(host, requested_font_id) )
    {
        /* Not resident: the node takes the font's id now -- a scene font id
         * IS the cache font id -- and its text draws once the host's
         * continuation has the font and uploads it. The op never waits: the
         * font only changes what is drawn (paraheight/parawidth, which
         * measure with it, are the font's value-returning half). */
        (void)UITree_ApplyTextFont(rs_cs2_tree(host), component_id, requested_font_id);
        if( host->font_fill_continuation )
            host->font_fill_continuation(host->world_user, requested_font_id);
        return CS2VM_EXECNO_OK;
    }

    {
        int font_id = requested_font_id;
        if( font_id >= 0 )
            font_id = UITreeSceneBridge_EnsureFont(rs_cs2_bridge(host), font_id);
        (void)UITree_ApplyTextFont(rs_cs2_tree(host), component_id, font_id);
    }
    return CS2VM_EXECNO_OK;
}

static bool rs_cs2_copy_transmit_hooks(struct RS_CS2Host* host, int source_id, int target_id);

/* CC_COPY clones an existing dynamic child into another slot. The bank tab
 * strip (script 505) builds tab 0 with CC_CREATE then copies it into slots
 * 1..9; without this the whole strip collapses onto the one created tab. */
static int
exec_cc_copy(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int parent_id,
    int src_sub_id,
    int dst_sub_id,
    int dot_operand)
{
    (void)exact_request;
    struct UITree* tree = rs_cs2_tree(host);
    int32_t parent_idx;
    int32_t child_idx;
    rs_cs2_mount_if_group_missing(host, parent_id);

    assert(tree);

    /* Group is mounted; a parent that still isn't there cannot be loaded in. */
    parent_idx = UITree_FindByComponentId(tree, parent_id);
    if( parent_idx < 0 )
        return CS2VM_EXECNO_OK;

    child_idx = UITree_CcCopy(tree, parent_idx, parent_id, src_sub_id, dst_sub_id);
    if( child_idx < 0 )
        return CS2VM_EXECNO_ERROR;

    int32_t source = UITree_FindDynamicChildBySubid(tree, parent_idx, src_sub_id);
    if( source < 0 || !rs_cs2_copy_transmit_hooks(host, UITree_CompComponentId(tree, source),
                                               UITree_CompComponentId(tree, child_idx)) )
    {
        UITree_CcDelete(tree, child_idx);
        return CS2VM_EXECNO_ERROR;
    }
    rs_cs2_set_cc_target(vm, dot_operand, UITree_CompComponentId(tree, child_idx));
    return CS2VM_EXECNO_OK;
}

/*
 * ---------------------------------------------------------------------------
 * Scripted entity overlays (game/rs_entity_overlay.h).
 * ---------------------------------------------------------------------------
 *
 * An overlay is a UITree LAYER parented to the `entity_overlay` builtin, plus a
 * record saying what in the world it hangs off. The CS2 ops address it by
 * INDEX; everything that decorates it (`_103` create, `_104` deleteall, `_203`
 * find) turns the index into that layer's component id and then does exactly
 * what the panel-facing op of the same name does.
 *
 * Where it goes on screen is not decided here: the App projects the anchor and
 * writes the layer's box each frame, because the answer depends on the camera.
 */

/** Which subject the overlay ops for `kind` are about — the same resolution the
 *  `_67xx/_68xx/_69xx` getters use, so an op and the getters beside it in a
 *  script cannot disagree about what "the active loc" is. */
static struct RS_ClientOpContext const*
rs_cs2_overlay_subject(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    enum RS_ClientOpKind kind)
{
    int running = -1;

    assert(host);
    assert(host->tables);

    if( vm && vm->frame_sp > 0 && vm->frames[0] && vm->frames[0]->script )
        running = vm->frames[0]->script->script_id;
    return RS_ClientOpSubject(&host->tables->clientop, kind, running);
}

/** The layer's component id for an overlay index, or -1. */
static int
rs_cs2_overlay_component_id(struct RS_CS2Host* host, int index)
{
    struct RS_Overlay const* item;

    assert(host);
    assert(host->tables);

    item = RS_OverlayGet(&host->tables->overlay, index);
    return item ? item->component_id : -1;
}

/** Drop an overlay and the layer it owns together. Splitting the two is what
 *  would leave a node drawing for an overlay nothing points at any more. */
static void
rs_cs2_overlay_free(struct RS_CS2Host* host, int index)
{
    struct UITree* tree = rs_cs2_tree(host);
    int component_id;

    assert(host);
    assert(host->tables);

    component_id = rs_cs2_overlay_component_id(host, index);
    if( component_id >= 0 )
    {
        int32_t const node = UITree_FindByComponentId(tree, component_id);
        if( node >= 0 )
            UITree_CcDelete(tree, node);
    }
    RS_OverlayDestroy(&host->tables->overlay, index);
}

/** Give a freshly-taken overlay its layer. Returns the index, or -1 (having
 *  released the record) when the tree cannot hold one. */
static int
rs_cs2_overlay_attach_layer(struct RS_CS2Host* host, int index)
{
    struct UITree* tree = rs_cs2_tree(host);
    struct RS_Overlay* item;
    int32_t node;

    assert(host);
    assert(host->tables);

    item = RS_OverlayGetMut(&host->tables->overlay, index);
    if( !item )
        return -1;
    node = UITree_EntityOverlayCreateLayer(tree, index, item->width, item->height);
    if( node < 0 )
    {
        RS_OverlayDestroy(&host->tables->overlay, index);
        return -1;
    }
    item->component_id = UITree_CompComponentId(tree, node);
    return index;
}

void
RS_CS2Host_OverlayReap(struct RS_CS2Host* host, int index)
{
    assert(host);
    rs_cs2_overlay_free(host, index);
}

static int
exec_entity_overlay(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int const args[CS2VM_OVERLAY_ARG_MAX],
    int arg_count,
    int dot_operand)
{
    struct UITree* tree = rs_cs2_tree(host);
    int const* a = args;
    struct RS_ClientOpContext const* subject;
    int index = -1;

    assert(host);
    assert(host->tables);

    if( torirs_env_overlay_script_debug() )
    {
        TORIRS_LOG("overlay: op %s args", CS2_OpCode_String(opcode));
        for( int i = 0; i < arg_count; i++ )
            TORIRS_LOG(" %d", a[i]);
        TORIRS_LOG("\n");
    }

    switch( opcode )
    {
    /* ---- create ------------------------------------------------------- */
    case CS2_OP_ENTITYOVERLAY_CREATE_NPC:
    case CS2_OP_ENTITYOVERLAY_CREATE_PLAYER:
    {
        bool const is_npc = opcode == CS2_OP_ENTITYOVERLAY_CREATE_NPC;
        subject = rs_cs2_overlay_subject(
            host, vm, is_npc ? RS_CLIENTOP_NPC : RS_CLIENTOP_PLAYER);
        if( subject )
            index = RS_OverlayCreateEntity(
                &host->tables->overlay,
                is_npc ? RS_OVERLAY_ANCHOR_NPC : RS_OVERLAY_ANCHOR_PLAYER,
                subject->uid,
                a[0],
                a[1],
                a[2],
                a[3]);
        index = index >= 0 ? rs_cs2_overlay_attach_layer(host, index) : -1;
        return CS2VM2_PushInt(vm, index);
    }
    case CS2_OP_ENTITYOVERLAY_CREATE_LOC:
    {
        subject = rs_cs2_overlay_subject(host, vm, RS_CLIENTOP_LOC);
        /* The loc's LAYER, not its type, is what makes two locs on one tile
         * separable — the reference keys its static store on (coord, LocLayer)
         * and OverlayTypeFromLocLayer is the identity. */
        if( subject && RS_OverlayTypeValid(subject->layer) )
            index = RS_OverlayCreateStatic(
                &host->tables->overlay, subject->coord, subject->layer, a[0], a[1], a[2], a[3]);
        /* The footprint, once, here: the subject names the loc TYPE and the
         * record keeps only (coord, layer), and the layout pass that needs it
         * runs every frame. The coord is the SW tile, so a 2x2 tree's respawn
         * pie (clientscript 5473) sat on its corner without it. */
        if( index >= 0 && host->loc_at_coord )
        {
            struct RS_Overlay* item = RS_OverlayGetMut(&host->tables->overlay, index);
            int layer;
            char name[RS_CLIENTOP_NAME_MAX];
            assert(item);
            (void)host->loc_at_coord(
                host->world_user,
                subject->coord,
                subject->type,
                &layer,
                name,
                (int)sizeof(name),
                &item->footprint_x,
                &item->footprint_z);
        }
        index = index >= 0 ? rs_cs2_overlay_attach_layer(host, index) : -1;
        return CS2VM2_PushInt(vm, index);
    }
    case CS2_OP_ENTITYOVERLAY_CREATE_COORD:
        index = RS_OverlayCreateStatic(
            &host->tables->overlay, a[0], RS_OVERLAY_TYPE_COORD, a[1], a[2], a[3], a[4]);
        index = index >= 0 ? rs_cs2_overlay_attach_layer(host, index) : -1;
        return CS2VM2_PushInt(vm, index);

    /* ---- look up ------------------------------------------------------ */
    case CS2_OP_ENTITYOVERLAY_GET_NPC:
    case CS2_OP_ENTITYOVERLAY_GET_PLAYER:
    {
        bool const is_npc = opcode == CS2_OP_ENTITYOVERLAY_GET_NPC;
        subject = rs_cs2_overlay_subject(
            host, vm, is_npc ? RS_CLIENTOP_NPC : RS_CLIENTOP_PLAYER);
        if( subject )
            index = RS_OverlayFindEntity(
                &host->tables->overlay,
                is_npc ? RS_OVERLAY_ANCHOR_NPC : RS_OVERLAY_ANCHOR_PLAYER,
                subject->uid,
                a[0]);
        return CS2VM2_PushInt(vm, index);
    }
    case CS2_OP_ENTITYOVERLAY_GET_LOC:
        subject = rs_cs2_overlay_subject(host, vm, RS_CLIENTOP_LOC);
        if( subject )
            index =
                RS_OverlayFindStatic(&host->tables->overlay, subject->coord, subject->layer, a[0]);
        return CS2VM2_PushInt(vm, index);
    case CS2_OP_ENTITYOVERLAY_GET_COORD:
        index = RS_OverlayFindStatic(&host->tables->overlay, a[0], RS_OVERLAY_TYPE_COORD, a[1]);
        return CS2VM2_PushInt(vm, index);

    /* ---- destroy ------------------------------------------------------ */
    case CS2_OP_ENTITYOVERLAY_DELETE_NPC:
    case CS2_OP_ENTITYOVERLAY_DELETE_PLAYER:
    {
        bool const is_npc = opcode == CS2_OP_ENTITYOVERLAY_DELETE_NPC;
        subject = rs_cs2_overlay_subject(
            host, vm, is_npc ? RS_CLIENTOP_NPC : RS_CLIENTOP_PLAYER);
        if( subject )
            rs_cs2_overlay_free(
                host,
                RS_OverlayFindEntity(
                    &host->tables->overlay,
                    is_npc ? RS_OVERLAY_ANCHOR_NPC : RS_OVERLAY_ANCHOR_PLAYER,
                    subject->uid,
                    a[0]));
        return CS2VM_EXECNO_OK;
    }
    case CS2_OP_ENTITYOVERLAY_DELETE_LOC:
        subject = rs_cs2_overlay_subject(host, vm, RS_CLIENTOP_LOC);
        if( subject )
            rs_cs2_overlay_free(
                host,
                RS_OverlayFindStatic(&host->tables->overlay, subject->coord, subject->layer, a[0]));
        return CS2VM_EXECNO_OK;
    case CS2_OP_ENTITYOVERLAY_DELETE_COORD:
        rs_cs2_overlay_free(
            host, RS_OverlayFindStatic(&host->tables->overlay, a[0], RS_OVERLAY_TYPE_COORD, a[1]));
        return CS2VM_EXECNO_OK;

    /* ---- decorate ------------------------------------------------------ */
    case CS2_OP_IF_FIND_ENTITYOVERLAY:
    {
        int const component_id = rs_cs2_overlay_component_id(host, a[0]);
        int found = 0;
        if( component_id >= 0 && UITree_FindByComponentId(tree, component_id) >= 0 )
        {
            rs_cs2_set_cc_target(vm, dot_operand, component_id);
            found = 1;
        }
        return CS2VM2_PushInt(vm, found);
    }
    case CS2_OP_CC_FIND_ENTITYOVERLAY:
    {
        int const component_id = rs_cs2_overlay_component_id(host, a[0]);
        int32_t parent = component_id >= 0
                             ? UITree_FindByComponentId(tree, component_id)
                             : -1;
        int32_t child =
            parent >= 0 ? UITree_FindDynamicChildBySubid(tree, parent, a[1]) : -1;
        if( child >= 0 )
            rs_cs2_set_cc_target(vm, dot_operand, UITree_CompComponentId(tree, child));
        return CS2VM2_PushInt(vm, child >= 0 ? 1 : 0);
    }
    case CS2_OP_CC_CREATE_ENTITYOVERLAY:
    {
        int const component_id = rs_cs2_overlay_component_id(host, a[0]);
        int32_t parent = component_id >= 0
                             ? UITree_FindByComponentId(tree, component_id)
                             : -1;
        int32_t child;
        /* "Dynamic layers aren't allowed" — the reference aborts on type 0
         * here, because a layer inside an overlay would need an overlay of its
         * own to be positioned. No script in this cache asks for one. */
        assert(a[1] != 0);
        if( parent < 0 )
            return CS2VM_EXECNO_OK;
        child = UITree_CcCreate(tree, parent, component_id, a[1], a[2]);
        if( child < 0 )
            return CS2VM_EXECNO_ERROR;
        rs_cs2_set_cc_target(vm, dot_operand, UITree_CompComponentId(tree, child));
        return CS2VM_EXECNO_OK;
    }
    case CS2_OP_CC_DELETEALL_ENTITYOVERLAY:
    {
        int const component_id = rs_cs2_overlay_component_id(host, a[0]);
        int32_t parent = component_id >= 0
                             ? UITree_FindByComponentId(tree, component_id)
                             : -1;
        if( parent >= 0 )
            UITree_CcDeleteAll(tree, parent);
        return CS2VM_EXECNO_OK;
    }
    default:
        break;
    }

    TORIRS_LOG("cs2: opcode %s is not a scripted-entity-overlay op\n", CS2_OpCode_String(opcode));
    return CS2VM_EXECNO_ERROR;
}

/* LOC_FIND (6803) and TILE_FIND (6951). Both need the SCENE, which this
 * host has no pointer to — the App answers through the callbacks below for the
 * same reason it answers events_override_for_component. */
static int
exec_subject_find(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int coord,
    int loc_type)
{
    assert(host);
    assert(host->tables);

    if( opcode == CS2_OP_TILE_FIND )
    {
        int const inside =
            host->coord_in_scene ? host->coord_in_scene(host->world_user, coord) : 0;
        return CS2VM2_PushInt(vm, inside ? 1 : 0);
    }

    assert(opcode == CS2_OP_LOC_FIND);
    {
        struct RS_ClientOpContext found;
        int layer = -1;
        int size_x;
        int size_z;
        char name[RS_CLIENTOP_NAME_MAX] = { 0 };
        int const hit = host->loc_at_coord ? host->loc_at_coord(
                                                 host->world_user,
                                                 coord,
                                                 loc_type,
                                                 &layer,
                                                 name,
                                                 (int)sizeof(name),
                                                 &size_x,
                                                 &size_z)
                                           : 0;
        if( !hit )
        {
            /*
             * Clear the register rather than leaving the last loc in it.
             *
             * The scripts that call this call it in a loop over candidate
             * tiles; a stale answer would put the next tile's overlay on the
             * previous tile's loc, which is exactly the class of silent wrong
             * answer the register exists to avoid.
             */
            RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_LOC, NULL);
            return CS2VM2_PushInt(vm, 0);
        }
        memset(&found, 0, sizeof(found));
        found.kind = RS_CLIENTOP_LOC;
        found.uid = -1;
        found.type = loc_type;
        found.coord = coord;
        found.layer = layer;
        snprintf(found.name, sizeof(found.name), "%s", name);
        RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_LOC, &found);
        return CS2VM2_PushInt(vm, 1);
    }
}

static int
exec_cc_create(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int requested_parent_id,
    int component_type,
    int child_index,
    int dot_operand,
    int parent_is_sibling)
{
    (void)exact_request;
    struct UITree* tree = rs_cs2_tree(host);
    int parent_id = requested_parent_id;
    int32_t parent_idx;
    int32_t child_idx;
    rs_cs2_mount_if_group_missing(host, parent_id);

    assert(tree);

    if( parent_is_sibling )
    {
        parent_id = rs_cs2_parent_component_id(tree, parent_id);
        if( parent_id < 0 )
            return CS2VM_EXECNO_ERROR;
    }

    /* Group is mounted; a parent that still isn't there cannot be loaded in. */
    parent_idx = UITree_FindByComponentId(tree, parent_id);
    if( parent_idx < 0 )
        return CS2VM_EXECNO_OK;

    child_idx =
        UITree_CcCreate(tree, parent_idx, parent_id, component_type, child_index);
    if( child_idx < 0 )
        return CS2VM_EXECNO_ERROR;

    /* Leave size 0; scripts call CC_SETSIZE when needed. Soft3D uses native
     * sprite size when layout w/h are 0 — do not stretch 32x32 icons to the
     * parent slot (that thickens obj-icon outlines). */

    if( torirs_cc_debug() )
        TORIRS_LOG("CC_CREATE parent=%d|%d sub=%d -> com=0x%08x script=%d\n",
            (parent_id >> 16) & 0xffff,
            parent_id & 0xffff,
            child_index,
            (unsigned)UITree_CompComponentId(tree, child_idx),
            vm && vm->frame_sp > 0 && CS2VM_FRAME(vm)->script
                ? CS2VM_FRAME(vm)->script->script_id
                : -1);

#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: CC_CREATE parent_id=%d child_id=%d type=%d idx=%d size=%dx%d\n",
        parent_id,
        UITree_CompComponentId(tree, child_idx),
        component_type,
        (int)child_idx,
        UITree_CompWidth(tree, child_idx),
        UITree_CompHeight(tree, child_idx));
#endif

    rs_cs2_set_cc_target(vm, dot_operand, UITree_CompComponentId(tree, child_idx));
    return CS2VM_EXECNO_OK;
}

static int
exec_cc_find(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int parent_id,
    int sub_id,
    int dot_operand)
{
    (void)exact_request;
    struct UITree* tree = rs_cs2_tree(host);
    int found = 0;
    int32_t parent_idx;

    /* The parent the last cc_find resolved, when no id has moved since
     * (RS_CS2Host::find_parent_id): its group was mounted then and still is. */
    if( parent_id == host->find_parent_id && tree->instance_id == host->find_tree_instance &&
        tree->id_generation == host->find_id_generation )
        parent_idx = host->find_parent_idx;
    else
    {
        rs_cs2_mount_if_group_missing(host, parent_id);
        parent_idx = UITree_FindByComponentId(tree, parent_id);
        if( parent_idx >= 0 )
        {
            host->find_tree_instance = tree->instance_id;
            host->find_parent_id = parent_id;
            host->find_parent_idx = parent_idx;
            host->find_id_generation = tree->id_generation;
        }
    }
    if( parent_idx >= 0 )
    {
        /* cc_find sees only cc_create children (UITree_FindDynamicChildBySubid). */
        int32_t child_idx = UITree_FindDynamicChildBySubid(tree, parent_idx, sub_id);
        if( child_idx >= 0 )
        {
            rs_cs2_set_cc_target(
                vm, dot_operand, UITree_CompComponentId(tree, child_idx));
            /* The script sets this child's properties next, by id. */
            UITree_NoteDynamicChild(tree, child_idx);
            found = 1;
        }
    }
    /* Group is mounted; an absent parent means not-found, not another load. */

    return CS2VM2_PushInt(vm, found);
}

static int
exec_if_find(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int dot_operand)
{
    (void)exact_request;
    int found = 0;
    rs_cs2_mount_if_group_missing(host, component_id);

    /* Group is mounted; an absent component means not-found, not another load. */
    if( rs_cs2_find_node(host, component_id) >= 0 )
    {
        rs_cs2_set_cc_target(vm, dot_operand, component_id);
        found = 1;
    }

    return CS2VM2_PushInt(vm, found);
}

/*
 * CC_FIND_PARENT / CC_FIND_LAYER / CC_FIND_NEXT_SIBLING (204..206): make a
 * component related to the active one the target, and push whether one exists.
 * A miss pushes 0 and leaves the target alone, as the client does.
 *
 *   parent   the tree parent. A layer never crosses an interface-group seam
 *            (rs_cs2_declared_layer_component_id), so a group's root has none.
 *   layer    the nearest STATIC ancestor: the client resolves a component's
 *            layer uid, and a dynamic component's layer is the static component
 *            its whole dynamic subtree hangs off, however deep it is nested.
 *   sibling  a dynamic component's next sibling under the same parent, in
 *            sub-id order after its own; a static component has none.
 */
static int
exec_cc_find_relative(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    enum CS2VM_HostRequestKind kind,
    int component_id,
    int dot_operand)
{
    struct UITree* tree = rs_cs2_tree(host);
    int32_t idx = UITree_FindByComponentId(tree, component_id);
    int found_id = -1;

    if( idx >= 0 )
    {
        switch( kind )
        {
        case CS2VM_HOST_REQUEST_CC_FIND_PARENT:
            found_id = rs_cs2_declared_layer_component_id(tree, component_id);
            break;
        case CS2VM_HOST_REQUEST_CC_FIND_LAYER:
        {
            int layer = rs_cs2_declared_layer_component_id(tree, component_id);
            while( layer >= 0 )
            {
                int32_t layer_idx = UITree_FindByComponentId(tree, layer);
                if( layer_idx < 0 || !UITree_CompDynamic(tree, layer_idx) )
                    break;
                layer = rs_cs2_declared_layer_component_id(tree, layer);
            }
            found_id = layer;
            break;
        }
        case CS2VM_HOST_REQUEST_CC_FIND_NEXT_SIBLING:
        {
            if( !UITree_CompDynamic(tree, idx) || UITree_CompParent(tree, idx) < 0 )
                break;
            int best_sub = -1;
            for( int32_t child = UITree_CompFirstChild(tree, UITree_CompParent(tree, idx)); child >= 0;
                 child = UITree_CompNextSibling(tree, child) )
            {
                if( !UITree_CompDynamic(tree, child) || UITree_CompDynamicChildIndex(tree, child) <= UITree_CompDynamicChildIndex(tree, idx) )
                    continue;
                if( best_sub < 0 || UITree_CompDynamicChildIndex(tree, child) < best_sub )
                {
                    best_sub = UITree_CompDynamicChildIndex(tree, child);
                    found_id = UITree_CompComponentId(tree, child);
                }
            }
            break;
        }
        default:
            assert(0 && "unexpected cc-find-relative request");
            return CS2VM_EXECNO_ERROR;
        }
    }

    if( found_id < 0 )
        return CS2VM2_PushInt(vm, 0);
    rs_cs2_set_cc_target(vm, dot_operand, found_id);
    return CS2VM2_PushInt(vm, 1);
}

/*
 * IF_QUERY / CC_QUERY (211 / 212): fill the children iterator. Neither moves
 * the active or dot component -- rev-239 Statics 211 and 212 only call
 * method7242 and push the count; 213 is the one that targets (method2627).
 *
 * This used to make IF_QUERY's parent the active component. The cache's
 * ui_highlight scripts call `torirs_if_unused_ids(layer)` (an if_query on the
 * highlight layer) between creating a box and creating its outline with
 * cc_create_child, so the outline was built under the LAYER instead of under
 * the box: deleting the box left its outline drawn, and Tutorial Island's
 * flashing-tab outline stayed on every tab it had ever pointed at.
 */
static int
exec_children_find(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int parent_id,
    int start_index)
{
    (void)exact_request;
    struct UITree* tree = rs_cs2_tree(host);
    rs_cs2_mount_if_group_missing(host, parent_id);

    /* Group is mounted; an absent parent simply has no children to iterate. */
    CS2VM2_ResetChildrenIter(vm);
    vm->children_iter_parent = parent_id;
    vm->children_iter_count = UITree_CollectDynamicChildIndices(
        tree, parent_id, start_index, vm->children_iter_indices, CS2VM2_CHILDREN_ITER_MAX);
    return CS2VM_EXECNO_OK;
}

/*
 * IF_QUERY_REFINE (216): filter the children iterator in place by one param.
 *
 * class332.method7945: each entry's component value is its own param entry, or
 * the ParamType default when it has none, and the entry stays when that equals
 * the script's value -- `value == v || (v != null && v.equals(value))`. So an
 * Integer never equals a String, and a null value (base type -1) equals only a
 * null, which is a string param with no entry and no default. An entry whose
 * component is gone is dropped. Survivors keep their order; the cursor is left
 * where it was.
 *
 * The ParamType is loaded BEFORE the list is touched: a yield replays the
 * opcode, and a replay over a half-filtered list would filter it twice.
 */
static int
exec_if_query_refine(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request)
{
    int const param_id = exact_request->u.IF_QUERY_REFINE.param_id;
    int const value_type = exact_request->u.IF_QUERY_REFINE.value_type;
    int const value = exact_request->u.IF_QUERY_REFINE.value;
    char const* const str_value = CS2VM2_StrCStr(exact_request->u.IF_QUERY_REFINE.str_value);
    struct CfgStore const* store = rs_cs2_store(host);
    struct CfgStore_ParamType const* param = CfgStore_ParamType(store, param_id);

    struct UITree* tree = rs_cs2_tree(host);
    int const parent_id = vm->children_iter_parent;
    int32_t const parent_idx = parent_id >= 0 ? UITree_FindByComponentId(tree, parent_id) : -1;
    int kept = 0;
    for( int i = 0; i < vm->children_iter_count; i++ )
    {
        int const sub_id = vm->children_iter_indices[i];
        int32_t const child_idx =
            parent_idx >= 0 ? UITree_FindDynamicChildBySubid(tree, parent_idx, sub_id) : -1;
        if( child_idx < 0 )
            continue;
        int const component_id = UITree_CompComponentId(tree, child_idx);

        /* The component's value, as the client would hold it: a string, an
         * int, or null. */
        char const* component_str = UITree_ComponentParamGetStr(tree, component_id, param_id);
        int component_int = 0;
        bool component_is_int = false;
        if( !component_str )
        {
            if( UITree_ComponentParamGet(tree, component_id, param_id, &component_int) )
                component_is_int = true;
            else if( param->base == CFGSTORE_PARAM_STRING )
                component_str = CfgStore_String(store, param->default_ref);
            else
            {
                component_int = param->default_int;
                component_is_int = true;
            }
        }

        bool match;
        if( value_type == 0 )
            match = component_is_int && component_int == value;
        else if( value_type == 2 )
            match = component_str && str_value && strcmp(component_str, str_value) == 0;
        else
            match = !component_is_int && !component_str;
        if( match )
            vm->children_iter_indices[kept++] = sub_id;
    }
    vm->children_iter_count = kept;
    return CS2VM2_PushInt(vm, kept);
}

/*
 * Does `component_id`'s `param_id` equal the script's value? The component's
 * value is its own entry, else the ParamType default -- the same reading
 * IF_QUERY_REFINE makes (class332.method7945) -- and the comparison is the
 * client's `.equals`: an int never equals a string, and a null value (type -1)
 * equals nothing, because the client calls equals ON the component's value.
 */
static bool
rs_cs2_component_param_equals(
    struct UITree const* tree,
    struct CfgStore const* store,
    int component_id,
    int param_id,
    int value_type,
    int value,
    char const* str_value)
{
    assert(tree);
    struct CfgStore_ParamType const* param = CfgStore_ParamType(store, param_id);
    char const* component_str = UITree_ComponentParamGetStr(tree, component_id, param_id);
    int component_int = 0;
    bool component_is_int = false;
    if( !component_str )
    {
        if( UITree_ComponentParamGet(tree, component_id, param_id, &component_int) )
            component_is_int = true;
        else if( param->base == CFGSTORE_PARAM_STRING )
            component_str = CfgStore_String(store, param->default_ref);
        else
        {
            component_int = param->default_int;
            component_is_int = true;
        }
    }
    if( value_type == 0 )
        return component_is_int && component_int == value;
    if( value_type == 2 )
        return component_str && str_value && strcmp(component_str, str_value) == 0;
    return false;
}

/*
 * CC_FIND_PARAM (210): rev-239 Statics.java opcode 210. Walk the layer's
 * dynamic children in sub-id order (the client's `field4180` array) and target
 * the first whose param1 equals value1 and param2 equals value2; a param id
 * below 0 is not compared. A miss pushes 0 and leaves the target alone
 * (method2627). An absent layer is a miss, as method7196 returning null is.
 *
 * Both ParamTypes' defaults are part of the answer for a child with no entry
 * of its own; they are the config store's.
 */
static int
exec_cc_find_param(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request)
{
    int const layer_id = exact_request->u.CC_FIND_PARAM.layer_id;
    int const param1 = exact_request->u.CC_FIND_PARAM.param1;
    int const param2 = exact_request->u.CC_FIND_PARAM.param2;
    struct CfgStore const* store = rs_cs2_store(host);

    struct UITree* tree = rs_cs2_tree(host);
    int32_t const layer_idx = layer_id >= 0 ? UITree_FindByComponentId(tree, layer_id) : -1;
    if( layer_idx < 0 )
        return CS2VM2_PushInt(vm, 0);

    int best_sub = -1;
    int found_id = -1;
    for( int32_t child = UITree_CompFirstChild(tree, layer_idx); child >= 0;
         child = UITree_CompNextSibling(tree, child) )
    {
        if( !UITree_CompDynamic(tree, child) )
            continue;
        if( best_sub >= 0 && UITree_CompDynamicChildIndex(tree, child) >= best_sub )
            continue;
        if( param1 >= 0 &&
            !rs_cs2_component_param_equals(
                tree, store, UITree_CompComponentId(tree, child), param1,
                exact_request->u.CC_FIND_PARAM.type1,
                exact_request->u.CC_FIND_PARAM.value1,
                CS2VM2_StrCStr(exact_request->u.CC_FIND_PARAM.str_value1)) )
            continue;
        if( param2 >= 0 &&
            !rs_cs2_component_param_equals(
                tree, store, UITree_CompComponentId(tree, child), param2,
                exact_request->u.CC_FIND_PARAM.type2,
                exact_request->u.CC_FIND_PARAM.value2,
                CS2VM2_StrCStr(exact_request->u.CC_FIND_PARAM.str_value2)) )
            continue;
        best_sub = UITree_CompDynamicChildIndex(tree, child);
        found_id = UITree_CompComponentId(tree, child);
    }
    if( found_id < 0 )
        return CS2VM2_PushInt(vm, 0);
    rs_cs2_set_cc_target(vm, exact_request->u.CC_FIND_PARAM.dot_operand, found_id);
    return CS2VM2_PushInt(vm, 1);
}

static int
exec_widget_set_model(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int model_id)
{
    if( model_id >= 0 && !rs_cs2_model_ready(host, model_id) )
    {
        /* Not resident: the app loads and binds it off the script's back and
         * the script continues -- see RS_CS2Host.widget_model_continuation. */
        if( host->widget_model_continuation )
        {
            if( host->widget_visual_cancel )
                host->widget_visual_cancel(host->world_user, component_id);
            host->widget_model_continuation(host->world_user, component_id, model_id);
            return CS2VM_EXECNO_OK;
        }
        if( !rs_cs2_await_spent(vm, exact_request->kind, model_id, -1) )
            return rs_cs2_yield_load(host, vm, exact_request, model_id, -1);
        /* Model still missing after its load: leave the widget as it was. */
        return CS2VM_EXECNO_OK;
    }
    {
        int scene_model = model_id;
        if( scene_model >= 0 )
            scene_model = UITreeSceneBridge_EnsureModel(rs_cs2_bridge(host), scene_model);
        (void)rs_cs2_apply_model(host, component_id, scene_model);
    }
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_model_kind(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    enum CS2VM_ModelKind model_kind,
    int model_id)
{
#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SET_MODEL_KIND component_id=%d kind=%d model_id=%d\n",
        component_id,
        (int)model_kind,
        model_id);
#endif
    if( model_kind == CS2VM_MODEL_KIND_PLAIN && model_id >= 0 &&
        !rs_cs2_model_ready(host, model_id) )
    {
        /* Not resident: the app loads and binds it off the script's back and
         * the script continues -- see RS_CS2Host.widget_model_continuation. */
        if( host->widget_model_continuation )
        {
            if( host->widget_visual_cancel )
                host->widget_visual_cancel(host->world_user, component_id);
            host->widget_model_continuation(host->world_user, component_id, model_id);
            return CS2VM_EXECNO_OK;
        }
        if( !rs_cs2_await_spent(vm, exact_request->kind, model_id, -1) )
            return rs_cs2_yield_load(host, vm, exact_request, model_id, -1);
        /* Model still missing after its load: leave the widget as it was. */
        return CS2VM_EXECNO_OK;
    }
    if( model_kind == CS2VM_MODEL_KIND_PLAIN )
    {
        int scene_model = model_id;
        if( scene_model >= 0 )
            scene_model = UITreeSceneBridge_EnsureModel(rs_cs2_bridge(host), scene_model);
        (void)rs_cs2_apply_model(host, component_id, scene_model);
    }
    else if( model_kind == CS2VM_MODEL_KIND_LOC )
    {
        if( !rs_cs2_loc_model_ready(host, model_id) )
        {
            /* Visual (task_cs2_run.c, the yield table): the widget's model is
             * now the loc's, which draws nothing until its config and models
             * are here -- the reference's IfType.getModel answers null and
             * the draw skips it -- and the app binds it when they are. */
            if( host->widget_loc_model_continuation )
            {
                (void)rs_cs2_apply_model(host, component_id, -1);
                host->widget_loc_model_continuation(host->world_user, component_id, model_id);
                return CS2VM_EXECNO_OK;
            }
            if( !rs_cs2_await_spent(vm, exact_request->kind, model_id, -1) )
                return rs_cs2_yield_load(host, vm, exact_request, model_id, -1);
            return CS2VM_EXECNO_OK;
        }
        (void)rs_cs2_apply_model(
            host, component_id,
            UITreeSceneBridge_EnsureLocModel(host->bridge, model_id));
    }
    /* NPC head (kind 2): model_id is the npc id. Composite the chathead
     * (reference IfType.getModel type 2 / NpcType.getHead / deob method3601).
     * Yield until npctype + head models are resident (IF1 Task_AppIfHead parity);
     * EnsureNpcHead returns -1 (widget unchanged) if composition still fails. */
    else if(
        model_kind == CS2VM_MODEL_KIND_NPC_HEAD && model_id >= 0 )
    {
        if( !rs_cs2_npc_head_ready(host, model_id) )
        {
            if( host->widget_npc_head_continuation )
            {
                if( host->widget_visual_cancel )
                    host->widget_visual_cancel(host->world_user, component_id);
                host->widget_npc_head_continuation(host->world_user, component_id, model_id);
                return CS2VM_EXECNO_OK;
            }
            if( !rs_cs2_await_spent(vm, exact_request->kind, model_id, -1) )
                return rs_cs2_yield_load(
                    host, vm, exact_request, model_id, -1);
            /* Npctype/heads still missing after load: leave the widget as it was. */
            return CS2VM_EXECNO_OK;
        }
        {
            int resolved_npc_id = model_id;
            int scene_model;
            bool applied = false;
            (void)rs_cs2_npc_multi_resolve(
                host, model_id, &resolved_npc_id);
            scene_model = resolved_npc_id < 0
                              ? -1
                              : UITreeSceneBridge_EnsureNpcHead(
                                    host->bridge, resolved_npc_id);
            if( scene_model >= 0 )
                applied = rs_cs2_apply_model(
                    host, component_id, scene_model);
            if( ToriTelemetry_DebugEnv("TORIRS_NPC_HEAD_DEBUG") )
                TORIRS_LOG("npc_head: npc=%d resolved=%d component=0x%08x scene=%d applied=%d\n",
                    model_id,
                    resolved_npc_id,
                    (unsigned)component_id,
                    scene_model,
                    (int)applied);
        }
    }
    /* Player head/self/chathead (kinds 3/5/6): composite the local appearance
     * head (reference IfType.getModel type 3 / ClientPlayer.getHeadModel). */
    else if(
        (model_kind == CS2VM_MODEL_KIND_PLAYER_HEAD ||
         model_kind == CS2VM_MODEL_KIND_PLAYER_SELF ||
         model_kind == CS2VM_MODEL_KIND_PLAYER_CHATHEAD) )
    {
        /* The CS2 host has no world handle, so it can only bind an already
         * composited player head (cache hit). The IF1 IF_SETPLAYERHEAD path
         * (App-driven) is what composites it from the real appearance. */
        int scene_model = UITreeSceneBridge_EnsurePlayerHead(host->bridge, NULL, NULL, 0);
        if( scene_model >= 0 )
            (void)rs_cs2_apply_model(host, component_id, scene_model);
    }
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_int(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    enum CS2VM_WidgetIntField field,
    int value)
{
    int node = rs_cs2_node(host, component_id);
    int32_t idx;
    (void)vm;
    (void)exact_request;
    if( node < 0 )
    {
        /* Scripts set properties on other groups (e.g. interface 100's search
         * button targets chatbox 162:36). Mount the group now; once it is
         * baked, a still-missing child is a no-op (reference tolerates sets on
         * absent widgets). */
        rs_cs2_mount_if_group_missing(host, component_id);
        node = rs_cs2_node(host, component_id);
        if( node < 0 )
            return CS2VM_EXECNO_OK;
    }

    idx = rs_cs2_find_node(host, component_id);

    switch( field )
    {
    case CS2VM_WIDGET_INT_HFLIP:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_HFLIP, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_VFLIP:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_VFLIP, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_LINE_WIDTH:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_LINE_WIDTH, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_LINE_DIRECTION:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_LINE_DIRECTION, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_NO_CLICK_THROUGH:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_NO_CLICK_THROUGH, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_DRAG_DEAD_ZONE:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_DRAG_DEAD_ZONE, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_DRAG_DEAD_TIME:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_DRAG_DEAD_TIME, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_MODEL_ORTHOG:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_MODEL_ORTHOG, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_TRANS_BOT:
        (void)UITree_SetNativeIntAt(rs_cs2_tree(host), idx, UITREE_NATIVE_TRANS_BOTTOM, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_FILL_COLOUR:
        (void)UITree_ApplyFillColour(rs_cs2_tree(host), component_id, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_CLICKMASK:
        (void)UITree_ApplyClickMask(rs_cs2_tree(host), component_id, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_FORCE_LEFT_CLICK:
        (void)UITree_ApplyForceLeftClick(rs_cs2_tree(host), component_id, value == 1);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_MODEL_TRANSPARENT:
        (void)UITree_ApplyModelTransparent(rs_cs2_tree(host), component_id, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_MODEL_ANIM:
        (void)UITree_ApplyModelAnim(rs_cs2_tree(host), component_id, value);
        return CS2VM_EXECNO_OK;
    case CS2VM_WIDGET_INT_ANGLE_2D:
        (void)UITree_ApplyGraphic2DAngle(rs_cs2_tree(host), component_id, value);
        return CS2VM_EXECNO_OK;
    default:
        /* Unimplemented native properties remain explicit no-ops. */
        return CS2VM_EXECNO_OK;
    }
}

/* CC/IF_SETARC. The two angles are the whole shape of a type-10 widget: with
 * start == end it is a zero-width sector and draws nothing, which is how the
 * countdown pie's wedge starts and how it ends.
 *
 * A set on a component that is not an arc is dropped rather than asserted --
 * the reference writes IfType +0x9c/+0xa0 on whatever the active component is,
 * and every other CC setter here tolerates the same mismatch. */
static int
exec_widget_set_arc(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int arc_start,
    int arc_end)
{
    struct UITree* tree = rs_cs2_tree(host);
    int32_t idx;
    (void)vm;
    (void)exact_request;
    idx = UITree_FindByComponentId(tree, component_id);
    /* Not mounted yet: mount the group now, as exec_widget_set_int does. */
    if( idx < 0 )
    {
        rs_cs2_mount_if_group_missing(host, component_id);
        idx = UITree_FindByComponentId(tree, component_id);
        if( idx < 0 )
            return CS2VM_EXECNO_OK;
    }
    if( UITree_CompType(tree, idx) != UIELEM_RS_ARC )
        return CS2VM_EXECNO_OK;
    (void)UITree_SetArcAnglesAt(tree, idx, arc_start, arc_end);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_model_angle(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int component_id,
    int offset_x,
    int offset_y,
    int angle_x,
    int angle_y,
    int angle_z,
    int zoom)
{
    struct UITree* tree = rs_cs2_tree(host);
    int32_t idx;
    idx = UITree_FindByComponentId(tree, component_id);
    /*
     * Not mounted yet: mount the group now, as exec_widget_set_int does. The
     * reference writes the IfType whether or not its interface is open, and
     * the pose stays for when it opens. Jagex's motw_setmodel (233) poses
     * welcome_screen:model1 BEFORE IF_OPENSUB opens the screen; dropping the
     * pose here while IF_SETMODEL (lazy bind) and IF_SETMODELANIM (sub-mount)
     * both landed drew the model at the .if's own zoom with no pitch and no
     * offsetY -- its feet on the box centre, high and small.
     *
     * One more piece keeps the pose: the IF_OPENTOP between the script and
     * the IF_OPENSUB must keep the unopened group
     * (UITree_ClearKeepingUnopenedGroups). Verified on RSProx index 4310.
     */
    (void)vm;
    (void)exact_request;
    if( idx < 0 )
    {
        rs_cs2_mount_if_group_missing(host, component_id);
        idx = UITree_FindByComponentId(tree, component_id);
        if( idx < 0 )
            return CS2VM_EXECNO_OK;
    }
    if( UITree_CompType(tree, idx) != UIELEM_RS_MODEL )
        return CS2VM_EXECNO_OK;
    (void)UITree_SetModelPoseAt(
        tree,
        idx,
        offset_x,
        offset_y,
        angle_x,
        angle_y,
        angle_z,
        zoom);
    return CS2VM_EXECNO_OK;
}

/* Admits one more entry to a dense transmit-hook array, moving the base if it
 * has to grow. The caller has already refused the ceiling, so this cannot run
 * out of room; max is here only to keep the last doubling from overshooting it.
 * Geometric from 8, so a session's handful of hooks costs one allocation and
 * the pathological 512 costs seven. */
static void
rs_cs2_grow_transmit_hooks(
    void** hooks,
    int* cap,
    int count,
    size_t elem,
    int max)
{
    int next;
    void* grown;

    assert(hooks);
    assert(cap);
    assert(count < max);
    if( count < *cap )
        return;

    /* 3/2 rather than doubling: the array is never released, so the overshoot
     * of the last growth is held for the session. */
    next = *cap ? *cap + *cap / 2 : 8;
    if( next > max )
        next = max;
    grown = ToriMem_Realloc(ToriMem_Script(), *hooks, (size_t)next * elem);
    assert(grown);
    *hooks = grown;
    *cap = next;
}

/* Acquire the inv-transmit hook slot for component_id. Re-registration for the
 * same component reuses its entry (the new script supersedes the old) while
 * preserving its dispatch state — a transmit script re-registering itself must not
 * re-arm and re-fire every pump (TS parity: reassigning node.onInvTransmit does
 * not reset lastChangedInvCount).
 *
 * Dead entries (component reclaimed by CC_CREATE/CC_DELETEALL) are compacted
 * before appending: an interface reopen re-runs onload, which often
 * deleteall+create with fresh dynamic uids and re-registers — without compacting
 * on every grow the array climbed until MAX and only then purged. */
static void
rs_cs2_compact_inv_transmit_hooks(struct RS_CS2Host* host, struct UITree* tree)
{
    int w = 0;
    for( int i = 0; i < host->inv_transmit_hook_count; i++ )
    {
        if( UITree_ResolveRef(tree, host->inv_transmit_hooks[i].ref) < 0 )
            continue;
        if( w != i )
            host->inv_transmit_hooks[w] = host->inv_transmit_hooks[i];
        w++;
    }
    host->inv_transmit_hook_count = w;
}

static struct RS_CS2InvTransmitHook*
rs_cs2_acquire_inv_transmit_hook(
    struct RS_CS2Host* host,
    struct UITree* tree,
    int component_id,
    int create)
{
    assert(tree);
    int i;
    struct UITreeNodeRef ref = UITree_RefAt(tree,
        UITree_FindByComponentId(tree, component_id));
    struct RS_CS2InvTransmitHook* hook;

    for( i = 0; i < host->inv_transmit_hook_count; i++ )
    {
        hook = &host->inv_transmit_hooks[i];
        if( hook->component_id == component_id )
        {
            uint32_t const last_seen = UITree_ResolveRef(tree, hook->ref) >= 0 ? hook->last_seen_serial : 0;
            uint8_t const pending_unhide = create && UITree_ResolveRef(tree, hook->ref) >= 0 ? hook->pending_unhide : 0;
            memset(hook, 0, sizeof(*hook));
            hook->ref = ref;
            hook->last_seen_serial = last_seen;
            hook->pending_unhide = pending_unhide;
            return hook;
        }
    }

    /* A null registration (`if_setoninvtransmit(null, com)`) disarms. It must
     * not mint a slot for a component that never had one — a script that
     * disarms unconditionally would fill the registry with dead entries. */
    if( !create )
        return NULL;

    rs_cs2_compact_inv_transmit_hooks(host, tree);

    if( host->inv_transmit_hook_count >= RS_CS2_HOST_INV_TRANSMIT_HOOK_MAX )
    {
        /* Say so, once. A dropped registration is invisible at the drop:
         * the script that asked carries on, the panel draws, and the bug
         * only shows up later as a panel that never updates. */
        static int warned;
        if( !warned )
        {
            warned = 1;
            TORIRS_LOG("cs2 host: inv-transmit hooks full (%d); component 0x%08x will "
                    "never update\n",
                    RS_CS2_HOST_INV_TRANSMIT_HOOK_MAX, (unsigned)component_id);
        }
        return NULL;
    }

    rs_cs2_grow_transmit_hooks(
        (void**)&host->inv_transmit_hooks,
        &host->inv_transmit_hook_cap,
        host->inv_transmit_hook_count,
        sizeof(*host->inv_transmit_hooks),
        RS_CS2_HOST_INV_TRANSMIT_HOOK_MAX);
    hook = &host->inv_transmit_hooks[host->inv_transmit_hook_count++];
    memset(hook, 0, sizeof(*hook));
    hook->ref = ref;
    return hook;
}

/* Var-transmit counterpart of rs_cs2_acquire_inv_transmit_hook. */
static void
rs_cs2_compact_var_transmit_hooks(struct RS_CS2Host* host, struct UITree* tree)
{
    int w = 0;
    for( int i = 0; i < host->var_transmit_hook_count; i++ )
    {
        if( UITree_ResolveRef(tree, host->var_transmit_hooks[i].ref) < 0 )
            continue;
        if( w != i )
            host->var_transmit_hooks[w] = host->var_transmit_hooks[i];
        w++;
    }
    host->var_transmit_hook_count = w;
}

static struct RS_CS2VarTransmitHook*
rs_cs2_acquire_var_transmit_hook(
    struct RS_CS2Host* host,
    struct UITree* tree,
    int component_id,
    int create)
{
    assert(tree);
    int i;
    struct UITreeNodeRef ref = UITree_RefAt(tree,
        UITree_FindByComponentId(tree, component_id));
    struct RS_CS2VarTransmitHook* hook;

    for( i = 0; i < host->var_transmit_hook_count; i++ )
    {
        hook = &host->var_transmit_hooks[i];
        if( hook->component_id == component_id )
        {
            uint32_t const last_seen = UITree_ResolveRef(tree, hook->ref) >= 0 ? hook->last_seen_serial : 0;
            uint8_t const pending_unhide = create && UITree_ResolveRef(tree, hook->ref) >= 0 ? hook->pending_unhide : 0;
            memset(hook, 0, sizeof(*hook));
            hook->ref = ref;
            hook->last_seen_serial = last_seen;
            hook->pending_unhide = pending_unhide;
            return hook;
        }
    }

    /* A null registration (`if_setonvartransmit(null, com)`) disarms. It must
     * not mint a slot for a component that never had one — a script that
     * disarms unconditionally would fill the registry with dead entries. */
    if( !create )
        return NULL;

    rs_cs2_compact_var_transmit_hooks(host, tree);

    if( host->var_transmit_hook_count >= RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX )
    {
        static int warned;
        if( !warned )
        {
            warned = 1;
            TORIRS_LOG("cs2 host: var-transmit hooks full (%d); component 0x%08x will "
                    "never update\n",
                    RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX, (unsigned)component_id);
        }
        return NULL;
    }

    rs_cs2_grow_transmit_hooks(
        (void**)&host->var_transmit_hooks,
        &host->var_transmit_hook_cap,
        host->var_transmit_hook_count,
        sizeof(*host->var_transmit_hooks),
        RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX);
    hook = &host->var_transmit_hooks[host->var_transmit_hook_count++];
    memset(hook, 0, sizeof(*hook));
    hook->ref = ref;
    return hook;
}

static void
rs_cs2_copy_hook_str_args(
    uint64_t* out_mask,
    int* out_count,
    char out_args[CS2VM_SETON_STR_ARG_MAX][CS2VM_SETON_STR_ARG_LEN],
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    *out_mask = str_arg_mask;
    *out_count = str_arg_count;
    if( *out_count > CS2VM_SETON_STR_ARG_MAX )
        *out_count = CS2VM_SETON_STR_ARG_MAX;
    if( *out_count < 0 )
        *out_count = 0;
    /* The entries below the count are the request's pointers into the VM's
     * strings; a stored hook keeps its own copy, cut to the row as it always
     * was. strncpy pads the row with NULs and the rows past the count are
     * zeroed, so a stored hook is the same bytes whatever the row held
     * before -- the checkpoint compares these entries bytewise. */
    for( int i = 0; i < CS2VM_SETON_STR_ARG_MAX; i++ )
    {
        if( i < *out_count )
        {
            strncpy(out_args[i], CS2VM2_StrText(str_args[i]), CS2VM_SETON_STR_ARG_LEN - 1);
            out_args[i][CS2VM_SETON_STR_ARG_LEN - 1] = '\0';
        }
        else
            memset(out_args[i], 0, CS2VM_SETON_STR_ARG_LEN);
    }
}

/*
 * A cache-authored hook's arguments, in the shape the transmit tables want.
 *
 * `ToriRS_ScriptHook::argv[0]` is the script id and the rest are the script's
 * arguments — the same split the onload dispatch makes (task_uitree_build.c
 * step 4), including `str_mask >> 1`: position 0 is the script id and is always
 * an int, so the mask that describes the *arguments* is the record's mask with
 * that position shifted off. Getting this wrong does not fail loudly; it feeds
 * a string into an int local.
 */
static void
rs_cs2_cache_hook_args(
    int* int_args,
    int* int_arg_count,
    uint64_t* str_arg_mask,
    int* str_arg_count,
    char str_args[][CS2VM_SETON_STR_ARG_LEN],
    struct ToriRS_ScriptHook const* src)
{
    int argc;

    assert(int_args);
    assert(int_arg_count);
    assert(str_arg_mask);
    assert(str_arg_count);
    assert(str_args);
    assert(src);

    argc = src->argc > 0 ? src->argc - 1 : 0;

    if( argc > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
        argc = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
    if( argc > 0 )
        memcpy(int_args, src->argv + 1, (size_t)argc * sizeof(int));
    *int_arg_count = argc;

    *str_arg_mask = src->str_mask >> 1;
    /*
     * Two different bounds meet here and they are not the same number: the
     * destination holds CS2VM_SETON_STR_ARG_MAX rows (16), the source holds
     * TORIRS_COMPONENT_HOOK_STR_MAX (4). Clamping the count to the
     * destination's bound, and running the copy loop to it while indexing the
     * *source* with it, meant twelve of every sixteen iterations read past the
     * end of `src->strv` and handed whatever followed the struct to "%s".
     * strlen then ran from there until it met a zero byte or an unmapped page.
     *
     * That is the crash the XP box died of in strlen inside snprintf, roughly
     * one launch in three, from
     * RS_CS2_RegisterCacheTransmitHooks <- Task_InterfaceOpen_Run: whether it
     * faulted was decided by what happened to sit after the hook record, so it
     * tracked heap layout -- a console being attached was enough to change the
     * odds -- and not anything about the frame it died on.
     *
     * The source array is the bound for reading it, and slots past the count
     * are cleared rather than left to whatever the destination held, so every
     * row the transmit tables go on to read is a defined string.
     */
    *str_arg_count = src->str_argc > TORIRS_COMPONENT_HOOK_STR_MAX
                         ? TORIRS_COMPONENT_HOOK_STR_MAX
                         : src->str_argc;
    for( int i = 0; i < CS2VM_SETON_STR_ARG_MAX; i++ )
    {
        if( i < *str_arg_count )
            snprintf(str_args[i], CS2VM_SETON_STR_ARG_LEN, "%s", src->strv[i]);
        else
            str_args[i][0] = '\0';
    }
}

/* ---- Interned trigger lists (struct RS_CS2TriggerLists) ----------------- */

static int
rs_cs2_trigger_id_cmp(
    void const* a,
    void const* b)
{
    int const x = *(int const*)a;
    int const y = *(int const*)b;

    return (x > y) - (x < y);
}

static uint32_t
rs_cs2_trigger_list_hash(
    int const* ids,
    int count)
{
    uint32_t h = 2166136261u;

    for( int i = 0; i < count; i++ )
    {
        h ^= (uint32_t)ids[i];
        h *= 16777619u;
    }
    return h;
}

static void
rs_cs2_trigger_lists_grow(struct RS_CS2TriggerLists* lists)
{
    int const old_cap = lists->slot_cap;
    struct RS_CS2TriggerList* const old = lists->slots;
    int const cap = old_cap ? old_cap * 2 : 256;

    lists->slots = ToriMem_Calloc(ToriMem_Script(), (size_t)cap, sizeof(*lists->slots));
    lists->slot_cap = cap;
    for( int i = 0; i < old_cap; i++ )
    {
        int at;

        if( !old[i].ids )
            continue;
        at = (int)(old[i].hash & (uint32_t)(cap - 1));
        while( lists->slots[at].ids )
            at = (at + 1) & (cap - 1);
        lists->slots[at] = old[i];
    }
    ToriMem_Free(ToriMem_Script(), old);
}

/*
 * The interned copy of `ids` (any order, repeats allowed): sorted, without
 * duplicates, stable until RS_CS2Host_Free. `*out_count` is its length. An
 * empty list is NULL with count 0, the "any change" hook.
 *
 * Registration runs thousands of times in a container rebuild, so a list
 * already interned costs a sort on the stack and a probe, no allocation.
 */
static int const*
rs_cs2_trigger_list_intern(
    struct RS_CS2TriggerLists* lists,
    int const* ids,
    int count,
    int* out_count)
{
    int stack[64];
    int* work;
    int n;
    uint32_t hash;
    int at;
    int const* found = NULL;

    assert(lists);
    assert(out_count);
    assert(count >= 0);
    *out_count = 0;
    if( count == 0 )
        return NULL;
    assert(ids);

    work = count <= (int)(sizeof(stack) / sizeof(stack[0]))
               ? stack
               : ToriMem_Alloc(ToriMem_Script(), (size_t)count * sizeof(*work));
    memcpy(work, ids, (size_t)count * sizeof(*work));
    qsort(work, (size_t)count, sizeof(*work), rs_cs2_trigger_id_cmp);
    n = 1;
    for( int i = 1; i < count; i++ )
        if( work[i] != work[n - 1] )
            work[n++] = work[i];
    hash = rs_cs2_trigger_list_hash(work, n);

    /* Load stays under a half, so a probe always reaches an empty slot. */
    if( (lists->count + 1) * 2 > lists->slot_cap )
        rs_cs2_trigger_lists_grow(lists);
    at = (int)(hash & (uint32_t)(lists->slot_cap - 1));
    while( lists->slots[at].ids )
    {
        struct RS_CS2TriggerList const* slot = &lists->slots[at];

        if( slot->hash == hash && slot->count == n &&
            memcmp(slot->ids, work, (size_t)n * sizeof(*work)) == 0 )
        {
            found = slot->ids;
            break;
        }
        at = (at + 1) & (lists->slot_cap - 1);
    }
    if( !found )
    {
        struct RS_CS2TriggerList* slot = &lists->slots[at];

        slot->ids = ToriMem_Memdup(ToriMem_Script(), work, (size_t)n * sizeof(*work));
        slot->count = n;
        slot->hash = hash;
        lists->count++;
        found = slot->ids;
    }
    if( work != stack )
        ToriMem_Free(ToriMem_Script(), work);
    *out_count = n;
    return found;
}

static void
rs_cs2_trigger_lists_free(struct RS_CS2TriggerLists* lists)
{
    assert(lists);
    for( int i = 0; i < lists->slot_cap; i++ )
        ToriMem_Free(ToriMem_Script(), lists->slots[i].ids);
    ToriMem_Free(ToriMem_Script(), lists->slots);
    memset(lists, 0, sizeof(*lists));
}

/*
 * Point a hook at the interned copy of its trigger list, all of it.
 *
 * The count and the ids are ONE fact, and the assert is the point of the
 * function. A request carrying a count with no ids is not "a hook with no
 * triggers": that is exactly what an uninitialised `trigger_count` in
 * `cs2vm2_op_if_set_on_transmit` did: the XP-drop listener matched stat 0
 * (attack) and nothing else, so combat drew drops and cooking, prayer and the
 * rest silently drew none. Left as a tolerated NULL, it took a session to
 * find; asserted, it stops at the frame that caused it.
 */
static void
rs_cs2_hook_set_triggers(
    struct RS_CS2Host* host,
    int const** out_ids,
    int* out_count,
    int const* trigger_ids,
    int trigger_count)
{
    assert(host);
    assert(out_ids);
    assert(out_count);
    assert(trigger_count >= 0);
    assert(trigger_count == 0 || trigger_ids);

    *out_ids = rs_cs2_trigger_list_intern(&host->trigger_lists, trigger_ids, trigger_count, out_count);
}

/* Defined below, beside the var and inv twins it is a copy of. */
static struct RS_CS2StatTransmitHook*
rs_cs2_acquire_stat_transmit_hook(
    struct RS_CS2Host* host,
    struct UITree* tree,
    int component_id,
    int create);

/*
 * Register the transmit hooks a component record declares in the CACHE.
 *
 * `onVarpTransmit` + `varpTriggers` (and the inv and stat pairs) are the record's own
 * form of `if_setonvartransmit` — the same script, the same captured arguments,
 * the same trigger list — and the decoder has always copied both onto
 * `ToriRS_Component`. Nothing read them, so only a CS2 script could arm a
 * transmit hook: a widget whose handler lives in the cache painted once from
 * its onload and then never again, however many times its varp changed.
 *
 * The combat tab's auto-retaliate button is the visible case. 593:32 declares
 * `onload=i:325`, `onvarptransmit=i:325`, `varptriggers=172`; clicking it sent
 * IF_BUTTON1 593:32, the server flipped `option_nodef` and transmitted varp 172
 * — and the button went on saying "Auto Retaliate (On)", because script 325 had
 * run exactly once, at mount. Every end of that chain was working and the
 * feature still read as broken.
 *
 * Called from both bake paths (boot builder and IF_OPENSUB) before their
 * initial transmit dispatch, so a mount paints from the cache hook on the same
 * pass a CS2-registered one would.
 */
void
RS_CS2_RegisterCacheTransmitHooks(
    struct RS_CS2Host* host,
    struct UITree* tree,
    struct ToriRS_Component const* src)
{
    /* The three channels are one shape, so they are one loop: which cache hook
     * feeds which host table, and which trigger list goes with it. */
    static struct
    {
        enum ToriRS_ComponentHookKind kind;
        int channel; /* 0 varp, 1 inv, 2 stat */
    } const k_channels[] = {
        { TORIRS_COMPONENT_HOOK_VARP_TRANSMIT, 0 },
        { TORIRS_COMPONENT_HOOK_INV_TRANSMIT, 1 },
        { TORIRS_COMPONENT_HOOK_STAT_TRANSMIT, 2 },
    };

    assert(host);
    assert(tree);
    assert(src);

    for( size_t i = 0; i < sizeof(k_channels) / sizeof(k_channels[0]); i++ )
    {
        struct ToriRS_ScriptHook const* cache_hook =
            ToriRS_ComponentHookPeek(src, k_channels[i].kind);
        int const** trigger_ids;
        int* trigger_count;
        int const* src_triggers;
        int src_trigger_count;
        int* int_args;
        int* int_arg_count;
        uint64_t* str_arg_mask;
        int* str_arg_count;
        char (*str_args)[CS2VM_SETON_STR_ARG_LEN];
        int* component_id;
        int* script_id;
        struct UITreeNodeRef* ref;
        uint32_t* last_seen;
        uint8_t* pending_unhide;

        if( !cache_hook || cache_hook->argc <= 0 || cache_hook->argv[0] <= 0 )
            continue;

        if( k_channels[i].channel == 0 )
        {
            struct RS_CS2VarTransmitHook* hook = rs_cs2_acquire_var_transmit_hook(host, tree, src->id, 1);
            if( !hook )
                continue;
            component_id = &hook->component_id;
            ref = &hook->ref;
            last_seen = &hook->last_seen_serial;
            pending_unhide = &hook->pending_unhide;
            script_id = &hook->script_id;
            int_args = hook->int_args;
            int_arg_count = &hook->int_arg_count;
            str_arg_mask = &hook->str_arg_mask;
            str_arg_count = &hook->str_arg_count;
            str_args = hook->str_args;
            trigger_ids = &hook->trigger_ids;
            trigger_count = &hook->trigger_count;
            src_triggers = src->varp_triggers;
            src_trigger_count = src->varp_triggers_count;
        }
        else if( k_channels[i].channel == 1 )
        {
            struct RS_CS2InvTransmitHook* hook = rs_cs2_acquire_inv_transmit_hook(host, tree, src->id, 1);
            if( !hook )
                continue;
            component_id = &hook->component_id;
            ref = &hook->ref;
            last_seen = &hook->last_seen_serial;
            pending_unhide = &hook->pending_unhide;
            script_id = &hook->script_id;
            int_args = hook->int_args;
            int_arg_count = &hook->int_arg_count;
            str_arg_mask = &hook->str_arg_mask;
            str_arg_count = &hook->str_arg_count;
            str_args = hook->str_args;
            trigger_ids = &hook->trigger_ids;
            trigger_count = &hook->trigger_count;
            src_triggers = src->inventory_triggers;
            src_trigger_count = src->inventory_triggers_count;
        }
        else
        {
            struct RS_CS2StatTransmitHook* hook = rs_cs2_acquire_stat_transmit_hook(host, tree, src->id, 1);
            if( !hook )
                continue;
            component_id = &hook->component_id;
            ref = &hook->ref;
            last_seen = &hook->last_seen_serial;
            pending_unhide = &hook->pending_unhide;
            script_id = &hook->script_id;
            int_args = hook->int_args;
            int_arg_count = &hook->int_arg_count;
            str_arg_mask = &hook->str_arg_mask;
            str_arg_count = &hook->str_arg_count;
            str_args = hook->str_args;
            trigger_ids = &hook->trigger_ids;
            trigger_count = &hook->trigger_count;
            src_triggers = src->stat_triggers;
            src_trigger_count = src->stat_triggers_count;
        }

        if( UITree_ResolveRef(tree, *ref) < 0 )
        {
            *last_seen = 0;
            *pending_unhide = 0;
        }
        *ref = UITree_RefAt(tree, UITree_FindByComponentId(tree, src->id));
        *component_id = src->id;
        *script_id = cache_hook->argv[0];
        rs_cs2_cache_hook_args(
            int_args, int_arg_count, str_arg_mask, str_arg_count, str_args, cache_hook);
        rs_cs2_hook_set_triggers(host, trigger_ids, trigger_count, src_triggers, src_trigger_count);
    }
}

static int
exec_set_on_inv_transmit(
    struct RS_CS2Host* host,
    int component_id,
    int script_id,
    int const* trigger_ids,
    int trigger_count,
    int const int_args[CS2VM_SETON_INT_ARG_MAX],
    int int_arg_count,
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    struct RS_CS2InvTransmitHook* hook;
    assert(host);
    hook = rs_cs2_acquire_inv_transmit_hook(host, host->tree, component_id, script_id > 0);
    if( !hook )
    {
        /* Two ways to get here now, and only one is a defect: the registry is
         * full, or this was a disarm of a component that had no hook. */
        if( script_id > 0 )
            TORIRS_LOG("rs_cs2_host: inv_transmit_hooks full (%d), dropping script_id=%d "
                "component_id=%d\n",
                RS_CS2_HOST_INV_TRANSMIT_HOOK_MAX,
                script_id,
                component_id);
        return CS2VM_EXECNO_OK;
    }
    hook->component_id = component_id;
    hook->script_id = script_id;
    hook->int_arg_count = int_arg_count;
    if( hook->int_arg_count > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
        hook->int_arg_count = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
    memcpy(hook->int_args, int_args, (size_t)hook->int_arg_count * sizeof(hook->int_args[0]));
    rs_cs2_copy_hook_str_args(
        &hook->str_arg_mask,
        &hook->str_arg_count,
        hook->str_args,
        str_arg_mask,
        str_arg_count,
        str_args);
    rs_cs2_hook_set_triggers(host, &hook->trigger_ids, &hook->trigger_count, trigger_ids, trigger_count);
#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SETON IF_SETONINVTRANSMIT component_id=%d script_id=%d argc=%d "
        "triggers=%d",
        component_id,
        script_id,
        int_arg_count,
        trigger_count);
    {
        int ti;
        for( ti = 0; ti < hook->trigger_count; ti++ )
            TORIRS_LOG("%s%d", ti == 0 ? " [" : ",", hook->trigger_ids[ti]);
        if( hook->trigger_count > 0 )
            TORIRS_LOG("]");
    }
    TORIRS_LOG("\n");
#endif
    return CS2VM_EXECNO_OK;
}

/*
 * The stat-transmit registry's acquire, mirroring the var one exactly.
 *
 * Same one-hook-per-component rule and same `last_seen_serial` carry-over: a
 * re-registration must not make a hook fire again for a serial it has already
 * seen, or the XP-drop script would replay its whole queue every time the
 * gameframe re-armed it.
 */
static void
rs_cs2_compact_stat_transmit_hooks(struct RS_CS2Host* host, struct UITree* tree)
{
    int w = 0;
    for( int i = 0; i < host->stat_transmit_hook_count; i++ )
    {
        if( UITree_ResolveRef(tree, host->stat_transmit_hooks[i].ref) < 0 )
            continue;
        if( w != i )
            host->stat_transmit_hooks[w] = host->stat_transmit_hooks[i];
        w++;
    }
    host->stat_transmit_hook_count = w;
}

static struct RS_CS2StatTransmitHook*
rs_cs2_acquire_stat_transmit_hook(
    struct RS_CS2Host* host,
    struct UITree* tree,
    int component_id,
    int create)
{
    assert(tree);
    int i;
    struct UITreeNodeRef ref = UITree_RefAt(tree,
        UITree_FindByComponentId(tree, component_id));
    struct RS_CS2StatTransmitHook* hook;

    for( i = 0; i < host->stat_transmit_hook_count; i++ )
    {
        hook = &host->stat_transmit_hooks[i];
        if( hook->component_id == component_id )
        {
            uint32_t const last_seen = UITree_ResolveRef(tree, hook->ref) >= 0 ? hook->last_seen_serial : 0;
            uint8_t const pending_unhide = create && UITree_ResolveRef(tree, hook->ref) >= 0 ? hook->pending_unhide : 0;
            memset(hook, 0, sizeof(*hook));
            hook->ref = ref;
            hook->last_seen_serial = last_seen;
            hook->pending_unhide = pending_unhide;
            return hook;
        }
    }

    /* A null registration (`if_setonstattransmit(null, com)`) disarms. It must
     * not mint a slot for a component that never had one — a script that
     * disarms unconditionally would fill the registry with dead entries. */
    if( !create )
        return NULL;

    /* Compact dead entries (closed/rebuilt interface left hooks behind) before
     * appending — same as inv/var acquire. */
    rs_cs2_compact_stat_transmit_hooks(host, tree);

    if( host->stat_transmit_hook_count >= RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX )
    {
        static int warned;
        if( !warned )
        {
            warned = 1;
            TORIRS_LOG("cs2 host: stat-transmit hooks full (%d); component 0x%08x will "
                    "never update\n",
                    RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX, (unsigned)component_id);
        }
        return NULL;
    }

    rs_cs2_grow_transmit_hooks(
        (void**)&host->stat_transmit_hooks,
        &host->stat_transmit_hook_cap,
        host->stat_transmit_hook_count,
        sizeof(*host->stat_transmit_hooks),
        RS_CS2_HOST_VAR_TRANSMIT_HOOK_MAX);
    hook = &host->stat_transmit_hooks[host->stat_transmit_hook_count++];
    memset(hook, 0, sizeof(*hook));
    hook->ref = ref;
    return hook;
}

/* The tree owns ordinary hooks; these three native channels retain trigger
 * arrays in the host. Copy both halves of native widget behavior together. */
static bool
rs_cs2_copy_transmit_hooks(struct RS_CS2Host* host, int source_id, int target_id)
{
    struct UITree* tree = host->tree;
    struct UITreeNodeRef target = UITree_RefAt(tree, UITree_FindByComponentId(tree, target_id));
    if( !target.incarnation ) return false;
#define COPY_TRANSMIT(channel, HookType) do { \
    for( int i = 0; i < host->channel##_transmit_hook_count; ++i ) { \
        struct HookType const* source = &host->channel##_transmit_hooks[i]; \
        if( source->component_id != source_id || source->script_id <= 0 || \
            UITree_ResolveRef(tree, source->ref) < 0 ) continue; \
        struct HookType copy = *source; \
        struct HookType* dst = rs_cs2_acquire_##channel##_transmit_hook(host, tree, target_id, 1); \
        if( !dst ) return false; \
        copy.component_id = target_id; \
        copy.ref = target; \
        copy.last_seen_serial = 0; \
        copy.pending_unhide = 0; \
        *dst = copy; \
        break; \
    } \
} while( 0 )
    COPY_TRANSMIT(inv, RS_CS2InvTransmitHook);
    COPY_TRANSMIT(var, RS_CS2VarTransmitHook);
    COPY_TRANSMIT(stat, RS_CS2StatTransmitHook);
#undef COPY_TRANSMIT
    return true;
}

/* True when `idx` is part of interface `group_id`: its own packed id matches,
 * or an ancestor's does (dynamic cc_create children use 0x8000|n uids). */
static int
rs_cs2_component_in_interface_group(
    struct UITree const* tree,
    int32_t idx,
    int group_id)
{
    while( idx >= 0 && (uint32_t)idx < tree->component_count )
    {
        int c = idx;
        if( !UITree_CompFreed(tree, c) && UITree_CompComponentId(tree, c) >= 0 &&
            ((UITree_CompComponentId(tree, c) >> 16) & 0xffff) == group_id )
            return 1;
        idx = UITree_CompParent(tree, c);
    }
    return 0;
}

/*
 * The kinds the clear below deliberately keeps: is any of them left?
 *
 * These must survive IF_CLOSE on a reused bake — the compass `on_op` is
 * installed once by the gameframe onload and is not re-registered when a
 * sidebar pack remounts.
 *
 * It has to name *every* surviving hook, not just the click-shaped ones, and
 * that is the whole of a bug this cost: the clear carefully preserves
 * mouse-over/leave/repeat and scroll-wheel — there is a comment saying so — and
 * then handed the block to `UITree_FreeHooksAt` because none of them counted
 * here. A node whose only hooks are hover hooks is exactly the case, and
 * interface 182's two labels are exactly that node: "Click here to logout" and
 * "World Switcher" carry `onmouseover`/`onmouseleave` and nothing else, so the
 * text stopped changing colour under the pointer the first time the sidebar
 * group was cleared. The preserved set and the retention test are one decision
 * written twice; keep them together.
 */
#define RS_CS2_HOOKS_SURVIVE_CLEAR                                                                 \
    (UITREE_HOOK_BIT(UITREE_HOOK_ON_OP) | UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK) |                  \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_HOLD) | UITREE_HOOK_BIT(UITREE_HOOK_ON_CLICK_REPEAT) |         \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_RELEASE) | UITREE_HOOK_BIT(UITREE_HOOK_ON_TARGET_ENTER) |      \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_TARGET_LEAVE) | UITREE_HOOK_BIT(UITREE_HOOK_ON_DRAG) |         \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_DRAG_COMPLETE) | UITREE_HOOK_BIT(UITREE_HOOK_ON_MOUSE_OVER) |  \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_MOUSE_LEAVE) | UITREE_HOOK_BIT(UITREE_HOOK_ON_MOUSE_REPEAT) |  \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_SCROLL_WHEEL))

/* The reactive listeners a clear drops: timers, keys, every transmit, the
 * dialog abort, resize and sub-change. */
#define RS_CS2_HOOKS_REACTIVE                                                                      \
    (UITREE_HOOK_BIT(UITREE_HOOK_ON_TIMER) | UITREE_HOOK_BIT(UITREE_HOOK_ON_KEY) |                 \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_KEY_DOWN) | UITREE_HOOK_BIT(UITREE_HOOK_ON_KEY_UP) |           \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_VAR_TRANSMIT) | UITREE_HOOK_BIT(UITREE_HOOK_ON_INV_TRANSMIT) | \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_MISC_TRANSMIT) |                                               \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_FRIEND_TRANSMIT) |                                             \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_CHAT_TRANSMIT) |                                               \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_CLAN_TRANSMIT) |                                               \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_STOCK_TRANSMIT) |                                              \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT) |                                      \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT) |                                      \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT) |                                       \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_DIALOG_ABORT) | UITREE_HOOK_BIT(UITREE_HOOK_ON_RESIZE) |       \
     UITREE_HOOK_BIT(UITREE_HOOK_ON_SUB_CHANGE))

/* Drop reactive listeners on one node. Interaction hooks stay; if nothing
 * interactive remains the node's whole run is released. */
static void
rs_cs2_clear_reactive_hooks_at(
    struct UITree* tree,
    int32_t idx)
{
    assert(tree);
    assert(idx >= 0);
    assert((uint32_t)idx < tree->component_count);
    if( UITree_HookMask(tree, idx) == 0 )
        return;

    UITree_HooksClearKinds(tree, idx, RS_CS2_HOOKS_REACTIVE);
    /* Mouse-over/leave/repeat and scroll-wheel are not interaction clicks but
     * are also not the transmit/timer/resize set ClearHooks is for; leave them.
     * They are cache-authored as often as script-authored, and a remount does
     * NOT put them back — `task_interface_open` reuses an already-baked group
     * rather than re-baking it — so dropping one here loses it for the session.
     * RS_CS2_HOOKS_SURVIVE_CLEAR counts them for that reason. */

    if( !(UITree_HookMask(tree, idx) & RS_CS2_HOOKS_SURVIVE_CLEAR) )
        UITree_FreeHooksAt(tree, idx);
    else
        UITree_SyncHookMembership(tree, idx);
}

/* Clear reactive hooks on `root` and same-group descendants. Uses a heap-grown
 * stack because interface trees are shallow but can be very wide (bank). */
static void
rs_cs2_clear_hooks_subtree(
    struct UITree* tree,
    int32_t root,
    int group_id)
{
    int32_t* stack = NULL;
    int sp = 0;
    int cap = 0;

    assert(tree);
    assert(root >= 0);
    assert((uint32_t)root < tree->component_count);

    stack = (int32_t*)ToriMem_Alloc(ToriMem_Script(), 64 * sizeof(int32_t));
    assert(stack);
    cap = 64;
    stack[sp++] = root;

    while( sp > 0 )
    {
        int32_t cur = stack[--sp];
        int32_t child;
        int cid = UITree_CompComponentId(tree, cur);
        /* Do not walk into / clear foreign-group descendants under a closed
         * root (nested mounts, or a live gameframe child that somehow nested). */
        if( cid >= 0 && ((cid >> 16) & 0xffff) == group_id &&
            UITree_CompHooks(tree, cur) != 0 )
            rs_cs2_clear_reactive_hooks_at(tree, cur);
        for( child = UITree_CompFirstChild(tree, cur); child >= 0;
             child = UITree_CompNextSibling(tree, child) )
        {
            int child_cid = UITree_CompComponentId(tree, child);
            /* Plugin-owned controls sit at id -1 under cache nodes; the
             * group filter below would walk into them and clear hooks they
             * never had. They are the plugin's to remove, not the group's. */
            if( UITree_CompPluginOwner(tree, child) )
                continue;
            if( child_cid >= 0 && ((child_cid >> 16) & 0xffff) != group_id )
                continue;
            if( sp >= cap )
            {
                int ncap = cap * 2;
                int32_t* nstack =
                    (int32_t*)ToriMem_Realloc(ToriMem_Script(), stack, (size_t)ncap * sizeof(int32_t));
                assert(nstack);
                stack = nstack;
                cap = ncap;
            }
            stack[sp++] = child;
        }
    }
    ToriMem_Free(ToriMem_Script(), stack);
}

void
RS_CS2Host_ClearHooksForInterfaceGroup(
    struct RS_CS2Host* host,
    int group_id)
{
    struct UITree* tree;
    int w;
    int i;

    assert(host);
    if( group_id <= 0 )
        return;
    tree = host->tree;
    assert(tree);

    w = 0;
    for( i = 0; i < host->inv_transmit_hook_count; i++ )
    {
        int32_t idx =
            UITree_FindByComponentId(tree, host->inv_transmit_hooks[i].component_id);
        if( idx < 0 || rs_cs2_component_in_interface_group(tree, idx, group_id) )
            continue;
        if( w != i )
            host->inv_transmit_hooks[w] = host->inv_transmit_hooks[i];
        w++;
    }
    host->inv_transmit_hook_count = w;

    w = 0;
    for( i = 0; i < host->var_transmit_hook_count; i++ )
    {
        int32_t idx =
            UITree_FindByComponentId(tree, host->var_transmit_hooks[i].component_id);
        if( idx < 0 || rs_cs2_component_in_interface_group(tree, idx, group_id) )
            continue;
        if( w != i )
            host->var_transmit_hooks[w] = host->var_transmit_hooks[i];
        w++;
    }
    host->var_transmit_hook_count = w;

    w = 0;
    for( i = 0; i < host->stat_transmit_hook_count; i++ )
    {
        int32_t idx =
            UITree_FindByComponentId(tree, host->stat_transmit_hooks[i].component_id);
        if( idx < 0 || rs_cs2_component_in_interface_group(tree, idx, group_id) )
            continue;
        if( w != i )
            host->stat_transmit_hooks[w] = host->stat_transmit_hooks[i];
        w++;
    }
    host->stat_transmit_hook_count = w;

    /* Drop component-local *reactive* listeners for the group. Interaction
     * hooks (click/op/drag) stay so a reused bake still responds to input —
     * the compass on_op is installed once by toplevel_init and is not rebuilt
     * when a sidebar pack closes. Purely reactive blocks are still freed.
     *
     * Walk the group's live set (plus same-group descendants under each group
     * root) instead of scanning every component with an ancestor walk. */
    {
        struct UITreeNodeSet const* gset = UITree_GroupNodes(tree, group_id);
        int gi;
        if( gset )
        {
            for( gi = 0; gi < gset->count; gi++ )
            {
                int32_t idx = gset->slots[gi];
                int32_t parent;
                assert(idx >= 0);
                assert((uint32_t)idx < tree->component_count);
                /* Only start a subtree walk from group roots relative to this
                 * group — children that are also in the set are visited from
                 * their ancestor, avoiding double clears. */
                parent = UITree_CompParent(tree, idx);
                if( parent >= 0 &&
                    !UITree_CompFreed(tree, parent) &&
                    UITree_CompComponentId(tree, parent) >= 0 &&
                    ((UITree_CompComponentId(tree, parent) >> 16) & 0xffff) ==
                        group_id )
                    continue;
                rs_cs2_clear_hooks_subtree(tree, idx, group_id);
            }
        }
    }
}

/*
 * `if_setonstattransmit(script, args, component)` — the XP drops' listener.
 *
 * It used to be in the VM's discard group: parsed for its operands (which it has
 * to be, or the stack unwinds wrong) and then thrown away. The registry, the
 * `stat_change_serial` and `RS_CS2Host_NotifyStatChanged` all already existed —
 * UPDATE_STAT has been calling the notifier all along — so half the reactive
 * loop was built and the half that registers a listener was not. Nothing fires,
 * and there is no error: the XP drop panel simply never draws.
 *
 * The trigger list is the *stat ids* the hook cares about, the same way a var
 * hook lists varps. The XP drops list all 24, which is why they want a filter at
 * all — without one every skill change would re-run every registered hook.
 */
static int
exec_set_on_stat_transmit(
    struct RS_CS2Host* host,
    int component_id,
    int script_id,
    int const* trigger_ids,
    int trigger_count,
    int const int_args[CS2VM_SETON_INT_ARG_MAX],
    int int_arg_count,
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    struct RS_CS2StatTransmitHook* hook;

    assert(host);
    hook = rs_cs2_acquire_stat_transmit_hook(host, host->tree, component_id, script_id > 0);
    if( !hook )
        return CS2VM_EXECNO_OK;
    hook->component_id = component_id;
    hook->script_id = script_id;
    hook->int_arg_count = int_arg_count;
    if( hook->int_arg_count > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
        hook->int_arg_count = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
    memcpy(hook->int_args, int_args, (size_t)hook->int_arg_count * sizeof(hook->int_args[0]));
    rs_cs2_copy_hook_str_args(
        &hook->str_arg_mask,
        &hook->str_arg_count,
        hook->str_args,
        str_arg_mask,
        str_arg_count,
        str_args);
    rs_cs2_hook_set_triggers(
        host, &hook->trigger_ids, &hook->trigger_count, trigger_ids, trigger_count);
    return CS2VM_EXECNO_OK;
}

static int
exec_set_on_var_transmit(
    struct RS_CS2Host* host,
    int component_id,
    int script_id,
    int const* trigger_ids,
    int trigger_count,
    int const int_args[CS2VM_SETON_INT_ARG_MAX],
    int int_arg_count,
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    struct RS_CS2VarTransmitHook* hook;
    assert(host);
    /* TORIRS_VAR_HOOK_DEBUG=1: what the VM actually asked for. A hook that is
     * never registered and a hook that is registered and then reclaimed look
     * the same in the dispatch trace; this is the other end of that pair. */
    if( torirs_env_var_hook_debug() )
    {
        int t;
        TORIRS_LOG("VARHOOKSET com=0x%08x script=%d triggers=%d[",
            (unsigned)component_id,
            script_id,
            trigger_count);
        for( t = 0; t < trigger_count; t++ )
            TORIRS_LOG("%s%d", t ? "," : "", trigger_ids[t]);
        TORIRS_LOG("]\n");
    }
    hook = rs_cs2_acquire_var_transmit_hook(host, host->tree, component_id, script_id > 0);
    if( !hook )
        return CS2VM_EXECNO_OK;
    hook->component_id = component_id;
    hook->script_id = script_id;
    hook->int_arg_count = int_arg_count;
    if( hook->int_arg_count > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
        hook->int_arg_count = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
    memcpy(hook->int_args, int_args, (size_t)hook->int_arg_count * sizeof(hook->int_args[0]));
    rs_cs2_copy_hook_str_args(
        &hook->str_arg_mask,
        &hook->str_arg_count,
        hook->str_args,
        str_arg_mask,
        str_arg_count,
        str_args);
    rs_cs2_hook_set_triggers(
        host, &hook->trigger_ids, &hook->trigger_count, trigger_ids, trigger_count);
    return CS2VM_EXECNO_OK;
}

/* CC-level transmit hooks: same registration as the IF-level ones, but the
 * component is the VM's active child and the CC opcodes provide the hook
 * arguments and triggers. Previously these opcodes were silently discarded, so
 * dynamically-built lists never refreshed on inv/var changes. */
static int
exec_set_on_cc_transmit(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    enum CS2VM_HostRequestKind kind,
    int component_id,
    int script_id,
    int const* trigger_ids,
    int trigger_count,
    int const int_args[CS2VM_SETON_INT_ARG_MAX],
    int int_arg_count,
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    (void)vm;
    assert(host);
    assert(vm);

    /* Dot vs active register — resolved at op time in the VM (see
     * exec_set_on_cc_event). */
    if( component_id < 0 )
        return CS2VM_EXECNO_OK;

    if( kind == CS2VM_HOST_REQUEST_CC_SETONINVTRANSMIT )
    {
        struct RS_CS2InvTransmitHook* hook;
        hook = rs_cs2_acquire_inv_transmit_hook(host, host->tree, component_id, script_id > 0);
        if( !hook )
        {
            /* Full, or a disarm of a component that had no hook — see
             * exec_set_on_inv_transmit. */
            if( script_id > 0 )
                TORIRS_LOG("rs_cs2_host: inv_transmit_hooks full (%d), dropping cc script_id=%d "
                    "component_id=%d\n",
                    RS_CS2_HOST_INV_TRANSMIT_HOOK_MAX,
                    script_id,
                    component_id);
            return CS2VM_EXECNO_OK;
        }
        hook->component_id = component_id;
        hook->script_id = script_id;
        hook->int_arg_count = int_arg_count;
        if( hook->int_arg_count > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
            hook->int_arg_count = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
        memcpy(hook->int_args, int_args, (size_t)hook->int_arg_count * sizeof(hook->int_args[0]));
        rs_cs2_copy_hook_str_args(
            &hook->str_arg_mask,
            &hook->str_arg_count,
            hook->str_args,
            str_arg_mask,
            str_arg_count,
            str_args);
        rs_cs2_hook_set_triggers(
            host, &hook->trigger_ids, &hook->trigger_count, trigger_ids, trigger_count);
        return CS2VM_EXECNO_OK;
    }

    if( kind == CS2VM_HOST_REQUEST_CC_SETONVARTRANSMIT )
    {
        struct RS_CS2VarTransmitHook* hook;
        hook = rs_cs2_acquire_var_transmit_hook(host, host->tree, component_id, script_id > 0);
        if( !hook )
            return CS2VM_EXECNO_OK;
        hook->component_id = component_id;
        hook->script_id = script_id;
        hook->int_arg_count = int_arg_count;
        if( hook->int_arg_count > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
            hook->int_arg_count = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
        memcpy(hook->int_args, int_args, (size_t)hook->int_arg_count * sizeof(hook->int_args[0]));
        rs_cs2_copy_hook_str_args(
            &hook->str_arg_mask,
            &hook->str_arg_count,
            hook->str_args,
            str_arg_mask,
            str_arg_count,
            str_args);
        rs_cs2_hook_set_triggers(
            host, &hook->trigger_ids, &hook->trigger_count, trigger_ids, trigger_count);
        return CS2VM_EXECNO_OK;
    }

    if( kind == CS2VM_HOST_REQUEST_CC_SETONSTATTRANSMIT )
    {
        struct RS_CS2StatTransmitHook* hook;
        hook = rs_cs2_acquire_stat_transmit_hook(host, host->tree, component_id, script_id > 0);
        if( !hook )
            return CS2VM_EXECNO_OK;
        hook->component_id = component_id;
        hook->script_id = script_id;
        hook->int_arg_count = int_arg_count;
        if( hook->int_arg_count > RS_CS2_HOST_TRANSMIT_INT_ARG_MAX )
            hook->int_arg_count = RS_CS2_HOST_TRANSMIT_INT_ARG_MAX;
        memcpy(hook->int_args, int_args, (size_t)hook->int_arg_count * sizeof(hook->int_args[0]));
        rs_cs2_copy_hook_str_args(
            &hook->str_arg_mask,
            &hook->str_arg_count,
            hook->str_args,
            str_arg_mask,
            str_arg_count,
            str_args);
        rs_cs2_hook_set_triggers(
            host, &hook->trigger_ids, &hook->trigger_count, trigger_ids, trigger_count);
        return CS2VM_EXECNO_OK;
    }

    return CS2VM_EXECNO_OK;
}

/* The hook kind a CC/IF_SETON* request binds, or UITREE_HOOK_NONE. */
static enum UITreeHookKind
rs_cs2_runtime_hook_kind(enum CS2VM_HostRequestKind kind)
{
    switch( kind )
    {
    case CS2VM_HOST_REQUEST_CC_SETONCLICK:
        return UITREE_HOOK_ON_CLICK;
    case CS2VM_HOST_REQUEST_CC_SETONHOLD:
        return UITREE_HOOK_ON_HOLD;
    case CS2VM_HOST_REQUEST_CC_SETONRELEASE:
        return UITREE_HOOK_ON_RELEASE;
    case CS2VM_HOST_REQUEST_CC_SETONMOUSEOVER:
        return UITREE_HOOK_ON_MOUSE_OVER;
    case CS2VM_HOST_REQUEST_CC_SETONMOUSELEAVE:
        return UITREE_HOOK_ON_MOUSE_LEAVE;
    case CS2VM_HOST_REQUEST_CC_SETONDRAG:
        return UITREE_HOOK_ON_DRAG;
    case CS2VM_HOST_REQUEST_CC_SETONTARGETLEAVE:
        return UITREE_HOOK_ON_TARGET_LEAVE;
    case CS2VM_HOST_REQUEST_CC_SETONTIMER:
        return UITREE_HOOK_ON_TIMER;
    case CS2VM_HOST_REQUEST_CC_SETONOP:
        return UITREE_HOOK_ON_OP;
    case CS2VM_HOST_REQUEST_CC_SETONDRAGCOMPLETE:
        return UITREE_HOOK_ON_DRAG_COMPLETE;
    case CS2VM_HOST_REQUEST_CC_SETONCLICKREPEAT:
        return UITREE_HOOK_ON_CLICK_REPEAT;
    case CS2VM_HOST_REQUEST_CC_SETONMOUSEREPEAT:
        return UITREE_HOOK_ON_MOUSE_REPEAT;
    case CS2VM_HOST_REQUEST_CC_SETONTARGETENTER:
        return UITREE_HOOK_ON_TARGET_ENTER;
    case CS2VM_HOST_REQUEST_CC_SETONSCROLLWHEEL:
        return UITREE_HOOK_ON_SCROLL_WHEEL;
    case CS2VM_HOST_REQUEST_CC_SETONCHATTRANSMIT:
        return UITREE_HOOK_ON_CHAT_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONKEY:
        return UITREE_HOOK_ON_KEY;
    case CS2VM_HOST_REQUEST_CC_SETONFRIENDTRANSMIT:
        return UITREE_HOOK_ON_FRIEND_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONMISCTRANSMIT:
        return UITREE_HOOK_ON_MISC_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONCLANTRANSMIT:
        return UITREE_HOOK_ON_CLAN_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONSTOCKTRANSMIT:
        return UITREE_HOOK_ON_STOCK_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONACTIVEOFFERSTRANSMIT:
        return UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONCLANSETTINGSTRANSMIT:
        return UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONCLANCHANNELTRANSMIT:
        return UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT;
    case CS2VM_HOST_REQUEST_CC_SETONDIALOGABORT:
        return UITREE_HOOK_ON_DIALOG_ABORT;
    case CS2VM_HOST_REQUEST_CC_SETONSUBCHANGE:
        return UITREE_HOOK_ON_SUB_CHANGE;
    case CS2VM_HOST_REQUEST_CC_SETONRESIZE:
        return UITREE_HOOK_ON_RESIZE;
    case CS2VM_HOST_REQUEST_CC_SETONKEYDOWN:
        return UITREE_HOOK_ON_KEY_DOWN;
    case CS2VM_HOST_REQUEST_CC_SETONKEYUP:
        return UITREE_HOOK_ON_KEY_UP;
    /* rev-239 Statics stores 1436 in the field the input manager fires from
     * focus/blur (class153 method5040/5041) and 1438 in the one it fires on the
     * Enter key (key 84). These two were swapped, under swapped names, so a
     * field's blur handler ran on Enter and its submit handler ran on blur --
     * clicking out of the hiscores box ran a lookup. */
    case CS2VM_HOST_REQUEST_CC_INPUT_SETONFOCUSCHANGED:
        return UITREE_HOOK_ON_INPUT_FOCUS_CHANGED;
    case CS2VM_HOST_REQUEST_CC_INPUT_SETONCHANGE:
        return UITREE_HOOK_ON_INPUT_UPDATE;
    case CS2VM_HOST_REQUEST_CC_INPUT_SETONSUBMIT:
        return UITREE_HOOK_ON_INPUT_SUBMIT;
    case CS2VM_HOST_REQUEST_IF_SETONCLICK:
        return UITREE_HOOK_ON_CLICK;
    case CS2VM_HOST_REQUEST_IF_SETONHOLD:
        return UITREE_HOOK_ON_HOLD;
    case CS2VM_HOST_REQUEST_IF_SETONRELEASE:
        return UITREE_HOOK_ON_RELEASE;
    case CS2VM_HOST_REQUEST_IF_SETONMOUSEOVER:
        return UITREE_HOOK_ON_MOUSE_OVER;
    case CS2VM_HOST_REQUEST_IF_SETONMOUSELEAVE:
        return UITREE_HOOK_ON_MOUSE_LEAVE;
    case CS2VM_HOST_REQUEST_IF_SETONDRAG:
        return UITREE_HOOK_ON_DRAG;
    case CS2VM_HOST_REQUEST_IF_SETONTARGETLEAVE:
        return UITREE_HOOK_ON_TARGET_LEAVE;
    case CS2VM_HOST_REQUEST_IF_SETONTIMER:
        return UITREE_HOOK_ON_TIMER;
    case CS2VM_HOST_REQUEST_IF_SETONOP:
        return UITREE_HOOK_ON_OP;
    case CS2VM_HOST_REQUEST_IF_SETONDRAGCOMPLETE:
        return UITREE_HOOK_ON_DRAG_COMPLETE;
    case CS2VM_HOST_REQUEST_IF_SETONCLICKREPEAT:
        return UITREE_HOOK_ON_CLICK_REPEAT;
    case CS2VM_HOST_REQUEST_IF_SETONMOUSEREPEAT:
        return UITREE_HOOK_ON_MOUSE_REPEAT;
    case CS2VM_HOST_REQUEST_IF_SETONTARGETENTER:
        return UITREE_HOOK_ON_TARGET_ENTER;
    case CS2VM_HOST_REQUEST_IF_SETONSCROLLWHEEL:
        return UITREE_HOOK_ON_SCROLL_WHEEL;
    case CS2VM_HOST_REQUEST_IF_SETONCHATTRANSMIT:
        return UITREE_HOOK_ON_CHAT_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONKEY:
        return UITREE_HOOK_ON_KEY;
    case CS2VM_HOST_REQUEST_IF_SETONFRIENDTRANSMIT:
        return UITREE_HOOK_ON_FRIEND_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONCLANTRANSMIT:
        return UITREE_HOOK_ON_CLAN_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONSTOCKTRANSMIT:
        return UITREE_HOOK_ON_STOCK_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONACTIVEOFFERSTRANSMIT:
        return UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONCLANSETTINGSTRANSMIT:
        return UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONCLANCHANNELTRANSMIT:
        return UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONMISCTRANSMIT:
        /* The "misc" transmits are the ones with no registry of their own:
         * run energy and run weight at this revision. The field existed but
         * nothing resolved to it, so every registration was discarded and the
         * run orb never repainted on its own. */
        return UITREE_HOOK_ON_MISC_TRANSMIT;
    case CS2VM_HOST_REQUEST_IF_SETONDIALOGABORT:
        return UITREE_HOOK_ON_DIALOG_ABORT;
    case CS2VM_HOST_REQUEST_IF_SETONSUBCHANGE:
        return UITREE_HOOK_ON_SUB_CHANGE;
    case CS2VM_HOST_REQUEST_IF_SETONRESIZE:
        return UITREE_HOOK_ON_RESIZE;
    case CS2VM_HOST_REQUEST_IF_SETONKEYDOWN:
        return UITREE_HOOK_ON_KEY_DOWN;
    case CS2VM_HOST_REQUEST_IF_SETONKEYUP:
        return UITREE_HOOK_ON_KEY_UP;
    default:
        return UITREE_HOOK_NONE;
    }
}

#if UITREE_CLICK_DEBUG
static char const*
rs_cs2_seton_kind_str(enum CS2VM_HostRequestKind kind)
{
    switch( kind )
    {
    case CS2VM_HOST_REQUEST_CC_SETONCLICK:
        return "CC_SETONCLICK";
    case CS2VM_HOST_REQUEST_CC_SETONRELEASE:
        return "CC_SETONRELEASE";
    case CS2VM_HOST_REQUEST_CC_SETONMOUSEOVER:
        return "CC_SETONMOUSEOVER";
    case CS2VM_HOST_REQUEST_CC_SETONMOUSELEAVE:
        return "CC_SETONMOUSELEAVE";
    case CS2VM_HOST_REQUEST_CC_SETONDRAG:
        return "CC_SETONDRAG";
    case CS2VM_HOST_REQUEST_CC_SETONTARGETLEAVE:
        return "CC_SETONTARGETLEAVE";
    case CS2VM_HOST_REQUEST_CC_SETONOP:
        return "CC_SETONOP";
    case CS2VM_HOST_REQUEST_CC_SETONDRAGCOMPLETE:
        return "CC_SETONDRAGCOMPLETE";
    case CS2VM_HOST_REQUEST_CC_SETONCLICKREPEAT:
        return "CC_SETONCLICKREPEAT";
    case CS2VM_HOST_REQUEST_CC_SETONTARGETENTER:
        return "CC_SETONTARGETENTER";
    case CS2VM_HOST_REQUEST_CC_SETONKEY:
        return "CC_SETONKEY";
    case CS2VM_HOST_REQUEST_CC_SETONDIALOGABORT:
        return "CC_SETONDIALOGABORT";
    case CS2VM_HOST_REQUEST_CC_SETONSUBCHANGE:
        return "CC_SETONSUBCHANGE";
    case CS2VM_HOST_REQUEST_CC_SETONRESIZE:
        return "CC_SETONRESIZE";
    case CS2VM_HOST_REQUEST_CC_SETONKEYDOWN:
        return "CC_SETONKEYDOWN";
    case CS2VM_HOST_REQUEST_CC_SETONKEYUP:
        return "CC_SETONKEYUP";
    case CS2VM_HOST_REQUEST_IF_SETONCLICK:
        return "IF_SETONCLICK";
    case CS2VM_HOST_REQUEST_IF_SETONRELEASE:
        return "IF_SETONRELEASE";
    case CS2VM_HOST_REQUEST_IF_SETONMOUSEOVER:
        return "IF_SETONMOUSEOVER";
    case CS2VM_HOST_REQUEST_IF_SETONMOUSELEAVE:
        return "IF_SETONMOUSELEAVE";
    case CS2VM_HOST_REQUEST_IF_SETONDRAG:
        return "IF_SETONDRAG";
    case CS2VM_HOST_REQUEST_IF_SETONTARGETLEAVE:
        return "IF_SETONTARGETLEAVE";
    case CS2VM_HOST_REQUEST_IF_SETONOP:
        return "IF_SETONOP";
    case CS2VM_HOST_REQUEST_IF_SETONDRAGCOMPLETE:
        return "IF_SETONDRAGCOMPLETE";
    case CS2VM_HOST_REQUEST_IF_SETONCLICKREPEAT:
        return "IF_SETONCLICKREPEAT";
    case CS2VM_HOST_REQUEST_IF_SETONTARGETENTER:
        return "IF_SETONTARGETENTER";
    case CS2VM_HOST_REQUEST_IF_SETONKEY:
        return "IF_SETONKEY";
    case CS2VM_HOST_REQUEST_IF_SETONDIALOGABORT:
        return "IF_SETONDIALOGABORT";
    case CS2VM_HOST_REQUEST_IF_SETONSUBCHANGE:
        return "IF_SETONSUBCHANGE";
    case CS2VM_HOST_REQUEST_IF_SETONRESIZE:
        return "IF_SETONRESIZE";
    case CS2VM_HOST_REQUEST_IF_SETONKEYDOWN:
        return "IF_SETONKEYDOWN";
    case CS2VM_HOST_REQUEST_IF_SETONKEYUP:
        return "IF_SETONKEYUP";
    default:
        return "SETON?";
    }
}
#endif

static int
exec_set_on_if_event(
    struct RS_CS2Host* host,
    enum CS2VM_HostRequestKind kind,
    int component_id,
    int script_id,
    int const int_args[CS2VM_SETON_INT_ARG_MAX],
    int int_arg_count,
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    struct UITree* tree;
    int node;
    enum UITreeHookKind hook_kind;

    assert(host);
    tree = rs_cs2_tree(host);

    node = rs_cs2_node(host, component_id);
    if( node < 0 )
        return CS2VM_EXECNO_OK;
    hook_kind = rs_cs2_runtime_hook_kind(kind);
    if( hook_kind == UITREE_HOOK_NONE )
        return CS2VM_EXECNO_OK;
    /* Disarming a kind the node does not have: there is nothing to clear. The
     * bank disarms two kinds on each of its 1,410 cells every time it builds. */
    if( script_id <= 0 && !UITree_HasHook(tree, node, hook_kind) )
        return CS2VM_EXECNO_OK;

#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SETON %s component_id=%d script_id=%d argc=%d\n",
        rs_cs2_seton_kind_str(kind),
        component_id,
        script_id,
        int_arg_count);
#endif

    {
        char const* strp[CS2VM_SETON_STR_ARG_MAX];
        for( int i = 0; i < CS2VM_SETON_STR_ARG_MAX; i++ )
            strp[i] = i < str_arg_count ? CS2VM2_StrCStr(str_args[i]) : NULL;
        (void)UITree_ApplyRuntimeHook(
            tree,
            component_id,
            hook_kind,
            script_id,
            int_arg_count > 0 ? int_args : NULL,
            int_arg_count,
            str_arg_mask,
            strp,
            str_arg_count);
    }
    return CS2VM_EXECNO_OK;
}

static int
exec_set_on_cc_event(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    enum CS2VM_HostRequestKind kind,
    int component_id,
    int script_id,
    int const int_args[CS2VM_SETON_INT_ARG_MAX],
    int int_arg_count,
    uint64_t str_arg_mask,
    int str_arg_count,
    struct CS2VM2_Str* const str_args[CS2VM_SETON_STR_ARG_MAX])
{
    (void)vm;
    struct UITree* tree;
    int node;
    enum UITreeHookKind hook_kind;

    assert(host);
    assert(vm);
    tree = rs_cs2_tree(host);

    /* Target resolved at op time in the VM (dot vs active register — the
     * scrollbar/dropdown procs attach handlers to several dot children in a
     * row, so re-reading the active register here binds the wrong child). */
    node = rs_cs2_node(host, component_id);
    if( node < 0 )
        return CS2VM_EXECNO_OK;
    hook_kind = rs_cs2_runtime_hook_kind(kind);
    if( hook_kind == UITREE_HOOK_NONE )
        return CS2VM_EXECNO_OK;
    /* Disarming a kind the node does not have: there is nothing to clear. The
     * bank disarms two kinds on each of its 1,410 cells every time it builds. */
    if( script_id <= 0 && !UITree_HasHook(tree, node, hook_kind) )
        return CS2VM_EXECNO_OK;

#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SETON %s component_id=%d script_id=%d argc=%d\n",
        rs_cs2_seton_kind_str(kind),
        component_id,
        script_id,
        int_arg_count);
#endif

    {
        char const* strp[CS2VM_SETON_STR_ARG_MAX];
        for( int i = 0; i < CS2VM_SETON_STR_ARG_MAX; i++ )
            strp[i] = i < str_arg_count ? CS2VM2_StrCStr(str_args[i]) : NULL;
        (void)UITree_ApplyRuntimeHook(
            tree,
            component_id,
            hook_kind,
            script_id,
            int_arg_count > 0 ? int_args : NULL,
            int_arg_count,
            str_arg_mask,
            strp,
            str_arg_count);
    }
    return CS2VM_EXECNO_OK;
}

/* =========================================================================
 * Client database (DB_* opcodes 7500..7510)
 *
 * DB_GETFIELD/DB_GETFIELDCOUNT/DB_GETROWTABLE read a DBROW (config kind 38) and
 * its table's defaults (39); the find family reads a table's inverted index
 * (cache table 21) to build the host find-iterator, which DB_FINDNEXT then
 * walks one row at a time. All of it from the CS2 config store, resident since
 * the boot: no db op waits.
 *
 * A dbcolumn operand packs (tableId, columnId, tupleIndex). The bit layout
 * below is the widely-referenced OSRS convention. `tupleIndex == 0xF` is the
 * "whole tuple / all fields" sentinel.
 *
 * Stack convention (the VM pops them, CS2VM2_Op_Db, into the request's arm):
 * arguments are popped in reverse push order, so the LAST source argument is
 * popped first. This was previously guessed the other way
 * round for the find family and it was wrong twice over — see below.
 *
 *   db_find*(dbcolumn, value, type_tag)  pops type_tag, value, dbcolumn
 *   db_getfield(row, dbcolumn, index)    pops index, dbcolumn, row
 *   db_getfieldcount(row, dbcolumn)      pops dbcolumn, row
 *   db_getrow(query_index)               pops query_index
 *
 * `type_tag` is how the script says which stack the search value is on: 2 means
 * the string stack, anything else the int stack. Every call site in
 * cache.osrs239 passes a literal, so the type is static — the client never has
 * to consult the index to know where to pop from, which is what the old
 * comment here assumed it did.
 *
 * Getting this wrong is not a quiet failure. `db_find_with_count` takes three
 * arguments and the old code popped two, so the extra one stayed on the stack
 * and every value the rest of the script read was shifted by one; the combat
 * tab asked the weapon-style table for category `0` (the type tag), got no
 * rows, and hid all four attack-style buttons.
 * ========================================================================= */

/*
 * The low nibble selects a field of the column's tuple and it is ONE-based:
 * 0 means the whole tuple, N means field N-1. The corpus settles it — table
 * 166 column 32 is a 4-tuple, and `db_getfield(row, 0xA6200, i)` (nibble 0)
 * assigns four values while `db_getfield(row, 0xA6204, i)` (nibble 4) assigns
 * one. Reading it zero-based gets both ends wrong: the common nibble-0 case
 * pushes one value where the script pops four, and the highest field reads as
 * out-of-range and pushes the whole tuple. So the field is `(column & 0xF) - 1`,
 * -1 for the whole tuple.
 */

static void
db_set_iterator(
    struct RS_CS2Host* host,
    int const* rows,
    int count)
{
    ToriMem_Free(ToriMem_Script(), host->db_find_rows);
    host->db_find_rows = NULL;
    host->db_find_count = 0;
    host->db_find_cursor = 0;
    if( count <= 0 )
        return;
    assert(rows);
    host->db_find_rows = ToriMem_Alloc(ToriMem_Script(), (size_t)count * sizeof(int));
    assert(host->db_find_rows);
    memcpy(host->db_find_rows, rows, (size_t)count * sizeof(int));
    host->db_find_count = count;
}

/*
 * Push the "no value" value for a field type onto that type's stack.
 *
 * -1, not 0. Measured, because it is the difference between an icon and a blank
 * row: across the 9,368 decompiled clientscripts, every guard on a db_getfield
 * of a column that carries no table default compares against -1 — 44 for
 * `dbrow`, 18 for `obj`, 7 each for `stat` and `loc`, 6 each for `graphic` and
 * plain `int`, and so on down. Zero appears only as `> 0` / `!= 0` guards, which
 * a real value satisfies too and so discriminate nothing.
 *
 * Strings keep the empty string: the tables that declare a string default all
 * declare it empty (`defaults=2:0:` on skill_features' `text`).
 */
static int
db_push_default(
    struct CS2VM2_Thread* vm,
    int type)
{
    if( RSCache_DbTypeIsString(type) )
        return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));
    return CS2VM2_PushInt(vm, -1);
}

/*
 * Answer a DB_GETFIELD whose row / column / index resolved to no value.
 *
 * The opcode always yields a value, so returning without pushing pops the
 * caller's three arguments and underflows whatever runs next — the failure then
 * surfaces at an unrelated opcode (script 4029 read dbcolumn 48 off a row absent
 * from our partial cache and died on the following BRANCH_EQUALS).
 *
 * The *arity* matters just as much as the value: a whole-tuple read pushes one
 * value per field, so a 5-field column answered with one integer shifts every
 * local the assignment writes. Only the DBTABLE lists the fields of a column
 * its rows omit, which is why the types come from the table
 * (CfgStore_DbColumnTypes) when the row has none.
 */
static int
db_push_missing(
    struct CS2VM2_Thread* vm,
    int32_t const* types,
    int type_count,
    int tuple)
{
    if( type_count <= 0 )
        return CS2VM2_PushInt(vm, -1);
    assert(types);

    if( tuple >= 0 && tuple < type_count )
        return db_push_default(vm, types[tuple]);

    for( int i = 0; i < type_count; i++ )
    {
        int rc = db_push_default(vm, types[i]);
        if( rc != CS2VM_EXECNO_OK )
            return rc;
    }
    return CS2VM_EXECNO_OK;
}

/* Push one field value onto its type's stack. */
static int
db_push_value(
    struct CS2VM2_Thread* vm,
    struct CfgStore const* store,
    int type,
    uint32_t cell)
{
    if( RSCache_DbTypeIsString(type) )
    {
        char const* text = CfgStore_String(store, cell);
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, text ? text : ""));
    }
    return CS2VM2_PushInt(vm, (int32_t)cell);
}

/* The rows a find named, as the iterator holds them (ints). */
static void
db_set_iterator_rows(
    struct RS_CS2Host* host,
    uint32_t const* rows,
    int count)
{
    int* ints;

    if( count <= 0 )
    {
        db_set_iterator(host, NULL, 0);
        return;
    }
    ints = ToriMem_Alloc(ToriMem_Script(), (size_t)count * sizeof(int));
    assert(ints);
    for( int i = 0; i < count; i++ )
        ints[i] = rows[i];
    db_set_iterator(host, ints, count);
    ToriMem_Free(ToriMem_Script(), ints);
}

/* DB_FIND's value lookup: the column index's entry for `value` (int or
 * string), its row ids into the iterator, an empty iterator when nothing
 * matches. The column ref names one field of the tuple, and a whole-tuple
 * ref (nibble 0) names field 0 -- not any field: the reference looks the
 * value up in field (ref & 0xF) - 1, a field below 0 taken as 0 (deob
 * Statics.java 58710-58717, method1978; class692.java 96-102), which is what
 * the store's find answers for the ref as it is. */
static void
db_find_value(
    struct RS_CS2Host* host,
    int column,
    bool value_is_string,
    int value_int,
    char const* value_str)
{
    struct CfgStore const* store = rs_cs2_store(host);
    uint32_t const* rows = NULL;
    int n;

    db_set_iterator(host, NULL, 0);
    /* A null string (a VM value, not a missing argument) is in no index. */
    if( value_is_string )
        n = value_str ? CfgStore_DbFindString(store, column, value_str, &rows) : 0;
    else
        n = CfgStore_DbFindInt(store, column, value_int, &rows);
    if( n > 0 )
        db_set_iterator_rows(host, rows, n);
}

/* Handles the full DB_* opcode family. The VM popped the arguments into the
 * request's arm (CS2VM2_Op_Db) and puts them back if this answers "not
 * ready", as for every request. */
static int
exec_db(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* exact_request,
    int opcode)
{
    switch( opcode )
    {
    case CS2_OP_DB_FINDNEXT:
    {
        int row = -1;
        if( host->db_find_cursor < host->db_find_count )
            row = host->db_find_rows[host->db_find_cursor++];
        return CS2VM2_PushInt(vm, row);
    }

    case CS2_OP_DB_FIND_GET:
    {
        /* Random access into the current find result — the indexed twin of
         * DB_FINDNEXT, not a row lookup: scripts call it as
         * `while ($i < $count) { $row = db_getrow($i); ... }`, so the argument
         * is a position in the query and the result is a row id (-1 past the
         * end). It used to be read as a row id and push nothing at all, which
         * left the assignment reading whatever was under it. */
        int const index = exact_request->u.DB_FIND_GET.index;
        if( index < 0 || index >= host->db_find_count || !host->db_find_rows )
            return CS2VM2_PushInt(vm, -1);
        return CS2VM2_PushInt(vm, host->db_find_rows[index]);
    }

    case CS2_OP_DB_GETROWTABLE:
        return CS2VM2_PushInt(vm, CfgStore_DbRowTable(rs_cs2_store(host), exact_request->u.DB_GETROWTABLE.row_id));

    case CS2_OP_DB_GETFIELDCOUNT:
    {
        int const column = exact_request->u.DB_GETFIELDCOUNT.column;
        int const row_id = exact_request->u.DB_GETFIELDCOUNT.row_id;
        struct CfgStore const* store = rs_cs2_store(host);
        struct CfgStore_DbField field;
        /* A row the cache does not have counts no tuples. One that lacks the
         * column: the table's default block stands in for it, tuples and all
         * -- script 9343 walks `skill` this way and guards the first field
         * against 0, which is exactly that column's default. */
        if( cfgstore_dbrow_meta(store, row_id) == CFGSTORE_DBROW_NONE )
            return CS2VM2_PushInt(vm, 0);
        return CS2VM2_PushInt(vm, CfgStore_DbFieldOf(store, row_id, column, &field) ? field.tuple_count : 0);
    }

    case CS2_OP_DB_GETFIELD:
    {
        int const index = exact_request->u.DB_GETFIELD.index;
        int const column = exact_request->u.DB_GETFIELD.column;
        int const row_id = exact_request->u.DB_GETFIELD.row_id;
        int const tuple = (column & 0xF) - 1;
        struct CfgStore const* store = rs_cs2_store(host);
        struct CfgStore_DbField field;
        int base;

        /* A DBROW lists only the columns it sets, so a column it omits falls
         * back to the DBTABLE: its default value block if it declares one, and
         * its field types either way -- the only record that knows how many
         * values this read owes the stack. A row the cache does not have, or
         * a column neither declares, has no arity to answer with: a single
         * -1. */
        if( cfgstore_dbrow_meta(store, row_id) == CFGSTORE_DBROW_NONE )
            return CS2VM2_PushInt(vm, -1);
        if( !CfgStore_DbFieldOf(store, row_id, column, &field) )
        {
            int32_t type_count = 0;
            int32_t const* types = CfgStore_DbColumnTypes(store, column, &type_count);
            if( !types )
                return CS2VM2_PushInt(vm, -1);
            return db_push_missing(vm, types, type_count, tuple);
        }
        if( index < 0 || index >= field.tuple_count || field.type_count <= 0 )
            return db_push_missing(vm, field.types, field.type_count, tuple);
        base = index * field.type_count;
        if( tuple >= 0 && tuple < field.type_count )
            return db_push_value(vm, store, field.types[tuple], field.values[base + tuple]);
        /* Sentinel / whole tuple: push every component in field order. */
        for( int i = 0; i < field.type_count; i++ )
        {
            int rc = db_push_value(vm, store, field.types[i], field.values[base + i]);
            if( rc != CS2VM_EXECNO_OK )
                return rc;
        }
        return CS2VM_EXECNO_OK;
    }

    /* The pre-228 ids (7508..7510) are the no-count forms of find, refine and
     * list-all; rev 228 moved each name to its with-count id and the old ids
     * are absent from the rev-239 dispatch. 7509 and 7510 used to sit in each
     * other's branch -- list-all popped a find's three arguments and refine
     * popped a table id. */
    case CS2_OP_DB_LISTALL_PRE228:
    case CS2_OP_DB_LISTALL:
    {
        bool const with_count = (opcode == CS2_OP_DB_LISTALL);
        int const table_id = with_count ? exact_request->u.DB_LISTALL.table_id
                                        : exact_request->u.DB_LISTALL_PRE228.table_id;
        uint32_t const* rows = NULL;
        int const n = CfgStore_DbListAll(rs_cs2_store(host), table_id, &rows);
        db_set_iterator_rows(host, rows, n);
        if( with_count )
            return CS2VM2_PushInt(vm, host->db_find_count);
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_DB_FIND_PRE228:
    case CS2_OP_DB_FIND:
    case CS2_OP_DB_FIND_REFINE_PRE228:
    case CS2_OP_DB_FIND_REFINE:
    {
        int column, type_tag;
        bool with_count =
            (opcode == CS2_OP_DB_FIND || opcode == CS2_OP_DB_FIND_REFINE);
        /* A "filter" narrows the query already in flight rather than starting a
         * new one — that is how a script queries two columns at once
         * (`db_find(catcol, cat, 0); db_find_refine(subcol, sub, 0);
         * db_findnext`). */
        bool is_filter =
            (opcode == CS2_OP_DB_FIND_REFINE_PRE228 || opcode == CS2_OP_DB_FIND_REFINE);
        bool value_is_string;
        int value_int;
        struct CS2VM2_Str* value_str;
        int* prior_rows = NULL;
        int prior_count = 0;

        /* The four share one shape: dbcolumn, the value, and the type tag that
         * named the stack the VM popped the value from (CS2VM2_Op_Db). */
        switch( exact_request->kind )
        {
#define RS_CS2_DB_FIND_ARGS(name)                           \
    case CS2VM_HOST_REQUEST_##name:                         \
        column = exact_request->u.name.column;              \
        type_tag = exact_request->u.name.type_tag;          \
        value_int = exact_request->u.name.value_int;        \
        value_str = exact_request->u.name.value_str;        \
        break
            RS_CS2_DB_FIND_ARGS(DB_FIND);
            RS_CS2_DB_FIND_ARGS(DB_FIND_REFINE);
            RS_CS2_DB_FIND_ARGS(DB_FIND_PRE228);
            RS_CS2_DB_FIND_ARGS(DB_FIND_REFINE_PRE228);
#undef RS_CS2_DB_FIND_ARGS
        default:
            assert(0 && "exec_db: a find opcode with a non-find request");
            return CS2VM_EXECNO_ERROR;
        }
        value_is_string = (type_tag == 2);

        /* Hold the query being narrowed: db_find_value overwrites the iterator,
         * so a filter has to intersect against a copy taken beforehand. */
        if( is_filter && host->db_find_count > 0 && host->db_find_rows )
        {
            prior_count = host->db_find_count;
            prior_rows = ToriMem_Alloc(ToriMem_Script(), (size_t)prior_count * sizeof(int));
            assert(prior_rows);
            memcpy(prior_rows, host->db_find_rows, (size_t)prior_count * sizeof(int));
        }

        db_find_value(host, column, value_is_string, value_int, value_is_string ? CS2VM2_StrCStr(value_str) : NULL);

        if( is_filter )
        {
            int kept = 0;
            for( int i = 0; i < prior_count; i++ )
            {
                for( int j = 0; j < host->db_find_count; j++ )
                {
                    if( host->db_find_rows[j] != prior_rows[i] )
                        continue;
                    prior_rows[kept++] = prior_rows[i];
                    break;
                }
            }
            db_set_iterator(host, prior_rows, kept);
            ToriMem_Free(ToriMem_Script(), prior_rows);
        }

        if( with_count )
            return CS2VM2_PushInt(vm, host->db_find_count);
        return CS2VM_EXECNO_OK;
    }

    default:
        assert(0 && "exec_db: unexpected opcode");
        return CS2VM_EXECNO_OK;
    }
}

/* =========================================================================
 * Friends / ignore / private chat
 *
 * Everything the friends panel (429) and the ignore panel (432) draw comes
 * through here. Their rows are cc_created by clientscripts 125 and 129 off
 * these accessors — the server addresses none of them and cannot if_settext a
 * single one — so with no handlers the panels drew a correct-looking empty
 * state no matter what the store held.
 *
 * The four mutators do BOTH halves, matching the reference client
 * (Client.ts addFriend/delFriend/addIgnore/delIgnore): the local store is
 * updated immediately and a packet is queued. Neither half is redundant. The
 * server echoes UPDATE_FRIENDLIST for an add, but it sends *nothing at all* for
 * a delete or an ignore-add, so a client that waited for the server would show
 * a deleted friend forever.
 *
 * Nothing here writes a message to the player on a failure path — not a full
 * list, not a duplicate, not a delete of someone who is not there. That is the
 * reference's behaviour on the server side (FriendServerRepository returns
 * bare) and it is also the rule this tree is under: those sentences are
 * game-facing strings, so they are content's, and inventing them in C is the
 * violation. The 2004 client did emit them; at rev 230 that surface belongs to
 * a content proc that does not exist yet. Recorded in
 * docs/FRIENDS_PRIVATE_CHAT.md, not worked around here.
 * ========================================================================= */

static void
social_queue(
    struct RS_CS2Host* host,
    enum RS_CS2SocialSendKind kind,
    char const* name)
{
    struct RS_CS2SocialSend send;

    memset(&send, 0, sizeof(send));
    send.kind = (int)kind;
    if( name )
        snprintf(send.name, sizeof(send.name), "%s", name);
    rs_cs2_social_send_push(host, &send);
}

/* =========================================================================
 * Ground items -- the pile on a tile, and the entry a script selected in it
 * ========================================================================= */

/*
 * A deadline in client-clock units, as the GAME ticks a cache script counts in.
 *
 * The reference is `max(0, obj->cycle - client->cycle)` over a counter that is
 * already in game ticks. This client's clock runs at the LOGIC rate, so the
 * conversion happens here rather than being spread over the ops -- and -1,
 * "the server never said", is not a deadline that has passed: it is a duration
 * there is no answer for, and zero is the only honest answer for that.
 */
static int
rs_cs2_ground_obj_ticks_left(struct RS_CS2Host const* host, int deadline_clock)
{
    int left;

    assert(host);
    if( deadline_clock < 0 )
        return 0;
    left = deadline_clock - host->client_clock;
    if( left <= 0 )
        return 0;
    return left / RS_CS2_HOST_CLOCKS_PER_TICK;
}

/* The pile on `coord`, or an empty one when this host has no world. The
 * callback's own contract is the reference's: the return is the entry count
 * however the index reads, and `*out` is touched only for an index inside it. */
static int
rs_cs2_ground_objs_on_coord(
    struct RS_CS2Host* host,
    int coord,
    int index,
    struct RS_CS2GroundObj* out)
{
    assert(host);
    assert(out);
    memset(out, 0, sizeof(*out));
    out->obj_id = -1;
    out->public_clock = -1;
    out->despawn_clock = -1;
    if( !host->objs_on_coord )
        return 0;
    return host->objs_on_coord(host->world_user, coord, index, out);
}

/*
 * Make the first ground stack of `obj_id` on `coord` the active obj -- both the
 * ground-item register the timer getters read (6860..6863) and the obj subject
 * OBJ_NAME/COORD/TYPE/COUNT read -- and say whether there was one. `count` -1
 * matches any count (OBJ_FIND ignores it); otherwise the count must match too,
 * the second half of a stack's identity (MINIMENU_FINDOBJAT). A miss changes
 * nothing; the caller decides whether a miss clears.
 */
static int
rs_cs2_ground_obj_latch(
    struct RS_CS2Host* host,
    int coord,
    int obj_id,
    int count)
{
    assert(host->tables);
    struct RS_CS2GroundObj entry;
    int const total = rs_cs2_ground_objs_on_coord(host, coord, -1, &entry);
    for( int i = 0; i < total; i++ )
    {
        if( rs_cs2_ground_objs_on_coord(host, coord, i, &entry) <= i )
            break;
        if( entry.obj_id != obj_id || (count >= 0 && entry.count != count) )
            continue;
        host->active_obj = entry;
        host->active_obj_valid = true;

        struct RS_ClientOpContext subject;
        memset(&subject, 0, sizeof(subject));
        subject.kind = RS_CLIENTOP_OBJ;
        subject.script_id = -1;
        subject.uid = -1;
        subject.type = obj_id;
        subject.count = entry.count;
        subject.layer = -1;
        subject.coord = coord;
        struct CacheProvider* provider = rs_cs2_provider(host);
        struct ToriRS_Objtype* objtype = CacheProvider_ObjtypeGet(provider, obj_id);
        snprintf(subject.name, sizeof(subject.name), "%s", objtype ? objtype->name : "");
        RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_OBJ, &subject);
        return 1;
    }
    return 0;
}

static int
exec_ground_obj(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int coord,
    int index)
{
    struct RS_CS2GroundObj entry;
    int count;

    assert(host);
    assert(vm);

    switch( opcode )
    {
    case CS2_OP_OBJSTACK_SIZE:
        return CS2VM2_PushInt(vm, rs_cs2_ground_objs_on_coord(host, coord, -1, &entry));

    /* -1 for an index off the end, which is the reference's own answer and is
     * what the overlay script's `if ($int12 ! null)` reads for. */
    case CS2_OP_OBJSTACK_OBJ:
        count = rs_cs2_ground_objs_on_coord(host, coord, index, &entry);
        return CS2VM2_PushInt(vm, index >= 0 && index < count ? entry.obj_id : -1);

    case CS2_OP_OBJSTACK_COUNT:
        count = rs_cs2_ground_objs_on_coord(host, coord, index, &entry);
        return CS2VM2_PushInt(vm, index >= 0 && index < count ? entry.count : -1);

    /* The selector. A hit makes the entry active for the four getters below
     * and answers 1; a miss leaves the previous selection alone -- the
     * reference does the same, and every caller tests the answer before
     * reading anything. */
    case CS2_OP_OBJ_FINDBYINDEX:
        count = rs_cs2_ground_objs_on_coord(host, coord, index, &entry);
        if( index < 0 || index >= count )
            return CS2VM2_PushInt(vm, 0);
        host->active_obj = entry;
        host->active_obj_valid = true;
        return CS2VM2_PushInt(vm, 1);

    case CS2_OP_OBJ_DESPAWNTIME:
        if( !host->active_obj_valid )
            return CS2VM2_PushInt(vm, -1);
        return CS2VM2_PushInt(
            vm, rs_cs2_ground_obj_ticks_left(host, host->active_obj.despawn_clock));

    case CS2_OP_OBJ_REVEALTIME:
        if( !host->active_obj_valid )
            return CS2VM2_PushInt(vm, -1);
        return CS2VM2_PushInt(
            vm, rs_cs2_ground_obj_ticks_left(host, host->active_obj.public_clock));

    /* "Everyone can see this now." A pile flagged neverBecomesPublic answers no
     * however far its clock has run -- that flag is the whole of what it says. */
    case CS2_OP_OBJ_REVEALED:
        if( !host->active_obj_valid )
            return CS2VM2_PushInt(vm, -1);
        if( host->active_obj.never_becomes_public )
            return CS2VM2_PushInt(vm, 0);
        return CS2VM2_PushInt(
            vm, rs_cs2_ground_obj_ticks_left(host, host->active_obj.public_clock) <= 0 ? 1 : 0);

    case CS2_OP_OBJ_OWNER:
        return CS2VM2_PushInt(vm, host->active_obj_valid ? host->active_obj.owner : -1);

    default:
        assert(0 && "unexpected ground-obj opcode");
        return CS2VM_EXECNO_ERROR;
    }
}

/* =========================================================================
 * Loot tracker
 * ========================================================================= */

static int
exec_loot(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    char const* request_name,
    int const int_args[4])
{
    struct LootStore* loot = host->loot;
    assert(loot && "host->loot must be non-NULL when loot ops are reached");

    switch( opcode )
    {
    case CS2_OP_LOOTTRACKER_SOURCENAMECOUNT:
        return CS2VM2_PushInt(vm, LootStore_SourceCount(loot));

    case CS2_OP_LOOTTRACKER_SOURCENAME:
    case CS2_OP_LOOTTRACKER_SOURCEDROPNAME:
    {
        const char* name = LootStore_SourceName(loot, int_args[0]);
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));
    }

    case CS2_OP_LOOTTRACKER_SOURCEID:
        /* The source's id, -1 when unrecorded. This answered the source's ITEM
         * COUNT, which script 7160 then used as an id to fetch rows by. */
        return CS2VM2_PushInt(vm, LootStore_SourceIdByName(loot, request_name));

    case CS2_OP_LOOTTRACKER_SOURCECOUNT:
        return CS2VM2_PushInt(vm, LootStore_SourceKillCount(loot, request_name));

    case CS2_OP_LOOTTRACKER_SOURCEQUERY_NEW:
        return CS2VM2_PushInt(vm, LootStore_BeginQuery(
            loot, int_args[0], int_args[1], int_args[2]));

    case CS2_OP_LOOTTRACKER_SOURCEQUERY_GET:
        return CS2VM2_PushInt(vm, LootStore_QueryId(loot, int_args[0]));

    case CS2_OP_LOOTTRACKER_GETDROPLIMIT:
        return CS2VM2_PushInt(vm, LootStore_DropLimit(loot));

    case CS2_OP_LOOTTRACKER_LOOTCOUNT_BYNAME:
        return CS2VM2_PushInt(vm, LootStore_RowCountByName(loot, request_name));

    case CS2_OP_LOOTTRACKER_LOOTCOUNT_BYID:
        return CS2VM2_PushInt(vm, LootStore_RowCountById(loot, int_args[0]));

    case CS2_OP_LOOTTRACKER_LOOTGET_BYNAME:
    {
        int obj_id = 0, qty = 0;
        LootStore_RowByName(loot, request_name, int_args[0], &obj_id, &qty);
        if( CS2VM2_PushInt(vm, obj_id) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        return CS2VM2_PushInt(vm, qty);
    }

    case CS2_OP_LOOTTRACKER_LOOTGET_BYID:
    {
        int obj_id = 0, qty = 0;
        LootStore_RowById(loot, int_args[0], int_args[1], &obj_id, &qty);
        if( CS2VM2_PushInt(vm, obj_id) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        return CS2VM2_PushInt(vm, qty);
    }

    case CS2_OP_LOOTTRACKER_CLEAR:
        LootStore_ClearAll(loot);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_LOOTDEL_BYNAME:
        LootStore_ClearSourceByName(loot, request_name ? request_name : "");
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_LOOTDEL_BYID:
        LootStore_RemoveById(loot, int_args[0]);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORELOOTADD:
        LootStore_ItemIgnoreAdd(loot, request_name ? request_name : "");
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORELOOTDEL:
        LootStore_ItemIgnoreRemove(loot, request_name ? request_name : "");
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORELOOTCLEAR:
        LootStore_ItemIgnoreClear(loot);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORESOURCEADD:
        LootStore_SourceIgnoreAdd(loot, request_name ? request_name : "");
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORESOURCEDEL:
        LootStore_SourceIgnoreRemove(loot, request_name ? request_name : "");
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORELOOTCOUNT:
        return CS2VM2_PushInt(vm, LootStore_ItemIgnoreCount(loot));

    case CS2_OP_LOOTTRACKER_IGNORELOOTGET:
    {
        const char* name = LootStore_ItemIgnoreName(loot, int_args[0]);
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));
    }

    case CS2_OP_LOOTTRACKER_IGNORESOURCECOUNT:
        return CS2VM2_PushInt(vm, LootStore_SourceIgnoreCount(loot));

    case CS2_OP_LOOTTRACKER_IGNORESOURCEGET:
    {
        const char* name = LootStore_SourceIgnoreName(loot, int_args[0]);
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));
    }

    /* String vectors (7400..7409): jag::oldscape::rs2lib::StringVector, by
     * client-variable id. An unknown id is a script error, as it is in the
     * client (GetVeccValue returns null and the op returns 2). */
    case CS2_OP_STRINGVECTOR_ADD:
    case CS2_OP_STRINGVECTOR_ADDUNIQUE:
    case CS2_OP_STRINGVECTOR_INSERT:
    case CS2_OP_STRINGVECTOR_SET:
    case CS2_OP_STRINGVECTOR_REMOVE:
    case CS2_OP_STRINGVECTOR_REMOVEAT:
    case CS2_OP_STRINGVECTOR_GET:
    case CS2_OP_STRINGVECTOR_SIZE:
    case CS2_OP_STRINGVECTOR_CONTAINS:
    case CS2_OP_STRINGVECTOR_CLEAR:
    {
        int const vector = int_args[0];
        char const* str = request_name ? request_name : "";
        if( !LootStore_VectorValid(vector) )
        {
            TORIRS_LOG("stringvector op %s: no string vector %d\n", CS2_OpCode_String(opcode), vector);
            return CS2VM_EXECNO_ERROR;
        }
        switch( opcode )
        {
        case CS2_OP_STRINGVECTOR_ADD:
            LootStore_VectorAppend(loot, vector, str);
            return CS2VM_EXECNO_OK;
        case CS2_OP_STRINGVECTOR_ADDUNIQUE: /* (vector, string, case_sensitive) */
            LootStore_VectorAppendUnique(loot, vector, str, int_args[1] != 0);
            return CS2VM_EXECNO_OK;
        case CS2_OP_STRINGVECTOR_INSERT: /* (vector, index, string) */
            LootStore_VectorInsert(loot, vector, int_args[1], str);
            return CS2VM_EXECNO_OK;
        case CS2_OP_STRINGVECTOR_SET: /* (vector, index, string) */
            LootStore_VectorSet(loot, vector, int_args[1], str);
            return CS2VM_EXECNO_OK;
        case CS2_OP_STRINGVECTOR_REMOVE: /* (vector, string, case_sensitive) */
            LootStore_VectorErase(loot, vector, str, int_args[1] != 0);
            return CS2VM_EXECNO_OK;
        case CS2_OP_STRINGVECTOR_REMOVEAT: /* (vector, index) */
            LootStore_VectorEraseAt(loot, vector, int_args[1]);
            return CS2VM_EXECNO_OK;
        case CS2_OP_STRINGVECTOR_GET: /* (vector, index) -> string */
            return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, LootStore_VectorGet(loot, vector, int_args[1])));
        case CS2_OP_STRINGVECTOR_SIZE:
            return CS2VM2_PushInt(vm, LootStore_VectorSize(loot, vector));
        case CS2_OP_STRINGVECTOR_CONTAINS: /* (vector, string, wildcard, case_sensitive) -> boolean */
            return CS2VM2_PushInt(
                vm, LootStore_VectorContains(loot, vector, str, int_args[1] != 0, int_args[2] != 0) ? 1 : 0);
        default: /* CS2_OP_STRINGVECTOR_CLEAR */
            LootStore_VectorClear(loot, vector);
            return CS2VM_EXECNO_OK;
        }
    }

    case CS2_OP_LOOTTRACKER_SOURCEADD: /* (name, category, level, unique identifier) */
        LootStore_AddSource(loot, request_name ? request_name : "", int_args[0], int_args[1], int_args[2]);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORELOOTDELAT:
        LootStore_ItemIgnoreRemoveAt(loot, int_args[0]);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORESOURCEDELAT:
        LootStore_SourceIgnoreRemoveAt(loot, int_args[0]);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_IGNORESOURCECLEAR:
        LootStore_SourceIgnoreClear(loot);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_SETDROPLIMIT:
        LootStore_SetDropLimit(loot, int_args[0]);
        return CS2VM_EXECNO_OK;

    case CS2_OP_LOOTTRACKER_LOOTADD:
    {
        /* int_args: [0]=event_id, [1]=qty, [2]=obj (pop order from 7192). */
        int event_id = int_args[0];
        int obj_id = int_args[2];
        int qty = int_args[1];
        int cost = 1;
        struct CacheProvider* provider = rs_cs2_provider(host);
        struct ToriRS_Objtype* obj =
            CacheProvider_ObjtypeGet(provider, obj_id);

        if( obj )
            cost = obj->cost;
        LootStore_AddKillLoot(
            loot, request_name ? request_name : "", obj_id, qty, cost, event_id);
        if( ToriTelemetry_DebugEnv("TORIRS_LOOT_TRACE") )
        {
            TORIRS_LOG("loot-add: \"%s\" obj=%d qty=%d event=%d\n",
                request_name ? request_name : "",
                obj_id,
                qty,
                event_id);
        }
        return CS2VM_EXECNO_OK;
    }

    default:
        assert(0 && "exec_loot: unexpected opcode");
        return CS2VM_EXECNO_OK;
    }
}

/* =========================================================================
 * Hiscores
 * ========================================================================= */

/*
 * The native client's HiscoresManager (ExecuteCommand7800To7899; the rev-239
 * Java client has no handler for any of these): a lookup (7800) asks either the
 * game server's hiscores service or the web hiscores (7812 picks which) for one
 * player, and the getters read per-skill and per-activity {rank, score} tables
 * out of the answer -- -1 for anything the answer does not have.
 *
 * This client has neither transport: the server protocol carries no hiscores
 * request and there is no HTTP fetch. So a lookup never produces data. It does
 * what the reference does when the request fails -- raise the error flag, which
 * HISCORE_GETSTATUS reports as 3 and script 7530 turns into the cache's own
 * "Unable to load hiscores" text -- and every getter answers the no-data value.
 * 7816 and 7820 (group ironman totals) exist in neither reference client;
 * their answer is the same no-data -1 as the rest of the family's.
 */
static int
exec_hiscores(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest const* request,
    int opcode)
{
    assert(host);
    assert(request);

    switch( opcode )
    {
    case CS2_OP_HISCORE_LOOKUP:
        host->hiscore_error = true;
        return CS2VM_EXECNO_OK;
    case CS2_OP_HISCORE_CLEAR:
        host->hiscore_error = false;
        return CS2VM_EXECNO_OK;
    case CS2_OP_HISCORE_SETAPI:
        host->hiscore_source_mode = request->u.HISCORE_SETAPI.key;
        return CS2VM_EXECNO_OK;

    /* 1 pending, 2 has data, 3 error, 0 nothing yet. No request is ever in
     * flight and no data ever arrives, so only 3 and 0 are reachable. */
    case CS2_OP_HISCORE_GETSTATUS:
        return CS2VM2_PushInt(vm, host->hiscore_error ? 3 : 0);

    /* The error detail. Empty: script 7530 falls back to the cache's
     * prefix-only message, and a game-facing string never comes from C. */
    case CS2_OP_HISCORE_GETERROR:
        return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));

    case CS2_OP_HISCORE_GETRANK:
    case CS2_OP_HISCORE_GETVALUE:
    case CS2_OP_HISCORE_GETSKILLRANK:
    case CS2_OP_HISCORE_GETGAMERANK:
    case CS2_OP_HISCORE_GETSKILLXP:
    case CS2_OP_HISCORE_GETGAMECOMPLETIONS:
    case CS2_OP_HISCORE_GETOVERALLRANK:
    case CS2_OP_HISCORE_GETBOSSRANK:
    case CS2_OP_HISCORE_GETBOSSKILLS:
    case CS2_OP_HISCORE_GETGROUPTOTALXP:
    case CS2_OP_HISCORE_GETMEMBERCONTRIBUTEDXP_BYNAME:
        return CS2VM2_PushInt(vm, -1);

    /* Overall xp is an int64 split into billions and the remainder; no data
     * is -1 for both halves. */
    case CS2_OP_HISCORE_GETOVERALLXP:
        if( CS2VM2_PushInt(vm, -1) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        return CS2VM2_PushInt(vm, -1);

    default:
        assert(0 && "exec_hiscores: unexpected opcode");
        return CS2VM_EXECNO_ERROR;
    }
}

/* A line the client prints itself (deob Statics.method6152: type 30, no
 * name). */
static void
social_refuse(
    struct RS_CS2Host* host,
    char const* text)
{
    RS_CS2Host_ChatAdd(host, 30, "", NULL, text);
}

/* FRIEND_ADD as the rev-239 client's 3605 (class58.method1188): refused with
 * a line when the list is full, the name is the local player's, already a
 * friend, or ignored; otherwise FRIENDLIST_ADD is sent and nothing changes
 * here until the server's UPDATE_FRIENDLIST names the friend. Full is 400,
 * or 200 for an account the login did not call a member (method1180). */
static void
social_friend_add(
    struct RS_CS2Host* host,
    char const* name)
{
    struct RS_Social const* social = host->social;
    char text[RS_SOCIAL_NAME_LEN + 64];

    assert(social);
    if( RS_Social_FriendListFull(social, host->member) )
        social_refuse(host, "Your friend list is full. Max of 200 for free users, and 400 for members");
    else if( host->local_player_name[0] && RS_Social_SameName(host->local_player_name, name) )
        social_refuse(host, "You can't add yourself to your own friend list");
    else if( RS_Social_IsFriend(social, name) )
    {
        snprintf(text, sizeof(text), "%s is already on your friend list", name);
        social_refuse(host, text);
    }
    else if( RS_Social_IsIgnored(social, name) )
    {
        snprintf(text, sizeof(text), "Please remove %s from your ignore list first", name);
        social_refuse(host, text);
    }
    else
        social_queue(host, RS_CS2_SOCIAL_SEND_FRIEND_ADD, name);
}

/* IGNORE_ADD as 3607 (class58.method1218): the same shape over the ignore
 * list, full at 400 or a free account's 100 (method1182). */
static void
social_ignore_add(
    struct RS_CS2Host* host,
    char const* name)
{
    struct RS_Social const* social = host->social;
    char text[RS_SOCIAL_NAME_LEN + 64];

    assert(social);
    if( RS_Social_IgnoreListFull(social, host->member) )
        social_refuse(host, "Your ignore list is full. Max of 100 for free users, and 400 for members");
    else if( host->local_player_name[0] && RS_Social_SameName(host->local_player_name, name) )
        social_refuse(host, "You can't add yourself to your own ignore list");
    else if( RS_Social_IsIgnored(social, name) )
    {
        snprintf(text, sizeof(text), "%s is already on your ignore list", name);
        social_refuse(host, text);
    }
    else if( RS_Social_IsFriend(social, name) )
    {
        snprintf(text, sizeof(text), "Please remove %s from your friend list first", name);
        social_refuse(host, text);
    }
    else
        social_queue(host, RS_CS2_SOCIAL_SEND_IGNORE_ADD, name);
}

static int
exec_social(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int index,
    char const* request_name)
{
    struct RS_Social* social = host->social;
    char name[RS_SOCIAL_NAME_LEN];

    switch( opcode )
    {
    case CS2_OP_FRIEND_COUNT:
        return CS2VM2_PushInt(vm, RS_Social_FriendCount(social));
    case CS2_OP_IGNORE_COUNT:
        return CS2VM2_PushInt(vm, RS_Social_IgnoreCount(social));

    /*
     * Two strings, in source order: the display name, then the player's
     * PREVIOUS name ("" when they have not renamed). Script 125 branches on
     * `string_length($string1) > 0` to offer "Reveal previous name".
     */
    /* The launch client (OldSchool rev 1) has no previous names: just the
     * display name. */
    case CS2_OP_FRIEND_GETNAME_V1:
        RS_Social_FriendName(social, index, name, (int)sizeof(name));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));
    case CS2_OP_IGNORE_GETNAME_V1:
        RS_Social_IgnoreName(social, index, name, (int)sizeof(name));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));
    case CS2_OP_FRIEND_GETNAME_V2:
        RS_Social_FriendName(social, index, name, (int)sizeof(name));
        if( CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name)) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        RS_Social_FriendPreviousName(social, index, name, (int)sizeof(name));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));
    case CS2_OP_IGNORE_GETNAME_V2:
        /* The name, then the previous name, as 3601 (deob 3622:
         * class454.method10200 / method10201). */
        RS_Social_IgnoreName(social, index, name, (int)sizeof(name));
        if( CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name)) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        RS_Social_IgnorePreviousName(social, index, name, (int)sizeof(name));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, name));

    case CS2_OP_FRIEND_GETWORLD:
        return CS2VM2_PushInt(vm, RS_Social_FriendWorld(social, index));
    case CS2_OP_FRIEND_GETRANK:
        /* The friends-chat rank UPDATE_FRIENDLIST carries. */
        return CS2VM2_PushInt(vm, RS_Social_FriendRank(social, index));

    /* Both test the name past its crown image (deob 3609 and 3623:
     * Statics.method11885 before the Username). */
    case CS2_OP_FRIEND_TEST:
        return CS2VM2_PushInt(vm, RS_Social_IsFriend(social, RS_Chat_Uncrowned(request_name)) ? 1 : 0);
    case CS2_OP_IGNORE_TEST:
        return CS2VM2_PushInt(vm, RS_Social_IsIgnored(social, RS_Chat_Uncrowned(request_name)) ? 1 : 0);

    /* An add only asks: the row appears when the server's update does. */
    case CS2_OP_FRIEND_ADD:
        assert(request_name);
        if( !request_name[0] )
            return CS2VM_EXECNO_OK;
        social_friend_add(host, request_name);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIEND_DEL:
        assert(request_name);
        if( !request_name[0] )
            return CS2VM_EXECNO_OK;
        if( social && RS_Social_DelFriend(social, request_name) )
            RS_CS2Host_NotifyFriendChanged(host);
        social_queue(host, RS_CS2_SOCIAL_SEND_FRIEND_DEL, request_name);
        return CS2VM_EXECNO_OK;
    case CS2_OP_IGNORE_ADD:
        assert(request_name);
        if( !request_name[0] )
            return CS2VM_EXECNO_OK;
        social_ignore_add(host, request_name);
        return CS2VM_EXECNO_OK;
    case CS2_OP_IGNORE_DEL:
        assert(request_name);
        if( !request_name[0] )
            return CS2VM_EXECNO_OK;
        if( social && RS_Social_DelIgnore(social, request_name) )
            RS_CS2Host_NotifyFriendChanged(host);
        social_queue(host, RS_CS2_SOCIAL_SEND_IGNORE_DEL, request_name);
        return CS2VM_EXECNO_OK;

    /*
     * Sort chains. Each comparator op appends one step (its boolean, ascending,
     * rides in `index`); reset empties the chain; apply sorts by it. The
     * scripts rebuild their rows themselves after applying, so nothing is
     * notified here. See enum RS_SocialSortKey for which steps chain.
     */
    case CS2_OP_FRIENDLIST_SORT_RESET:
        if( social )
            RS_Social_SortReset(&social->friend_sort);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_LEGACY:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_LEGACY, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_NAME:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_NAME, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_WORLD:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_WORLD, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_LASTWORLDCHANGE:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_LAST_WORLD_CHANGE, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_ONLINE_STATUS:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_ONLINE_STATUS, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_ONLINE_NAME:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_ONLINE_NAME, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_ONLINE_LASTWORLDCHANGE:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_ONLINE_LAST_WORLD_CHANGE, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_ONLINE_WORLD:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_ONLINE_WORLD, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_OWNWORLD_NAME:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_OWN_WORLD_NAME, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_OWNWORLD_WORLD:
        if( social )
            RS_Social_SortAppend(&social->friend_sort, RS_SOCIAL_SORT_OWN_WORLD_LAST_WORLD_CHANGE, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_FRIENDLIST_SORT_APPLY:
        if( social )
            RS_Social_SortFriends(social);
        return CS2VM_EXECNO_OK;
    case CS2_OP_IGNORELIST_SORT_RESET:
        if( social )
            RS_Social_SortReset(&social->ignore_sort);
        return CS2VM_EXECNO_OK;
    case CS2_OP_IGNORELIST_SORT_LEGACY:
        if( social )
            RS_Social_SortAppend(&social->ignore_sort, RS_SOCIAL_SORT_LEGACY, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_IGNORELIST_SORT_NAME:
        if( social )
            RS_Social_SortAppend(&social->ignore_sort, RS_SOCIAL_SORT_NAME, index == 1);
        return CS2VM_EXECNO_OK;
    case CS2_OP_IGNORELIST_SORT_APPLY:
        if( social )
            RS_Social_SortIgnores(social);
        return CS2VM_EXECNO_OK;

    default:
        assert(0 && "exec_social: unexpected opcode");
        return CS2VM_EXECNO_OK;
    }
}

/* Push a string, through the pool's shared empty when there is nothing to say.
 * The history opcodes run once per chat line drawn and most of their strings
 * are empty (a server message has no sender), so this is the difference
 * between a rebuild that touches the pool three times per line and one that
 * does not touch it at all. Mirrors CHAT_PLAYERNAME below. */
static int
rs_cs2_push_text(
    struct CS2VM2_Thread* vm,
    char const* text)
{
    assert(vm);
    assert(text);
    if( text[0] )
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, text));
    return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));
}

static int
exec_chat(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int public_mode,
    int private_mode,
    int trade_mode,
    int type,
    int line,
    int uid,
    int timestamps,
    int colour_effect,
    char const* request_name,
    char const* text)
{
    int* modes = host->chat_filter_mode;

    switch( opcode )
    {
    case CS2_OP_CHAT_GETFILTER_PUBLIC:
        return CS2VM2_PushInt(vm, modes ? modes[RS_UI_CHAT_FILTER_PUBLIC] : 0);
    case CS2_OP_CHAT_GETFILTER_PRIVATE:
        return CS2VM2_PushInt(vm, modes ? modes[RS_UI_CHAT_FILTER_PRIVATE] : 0);
    case CS2_OP_CHAT_GETFILTER_TRADE:
        return CS2VM2_PushInt(vm, modes ? modes[RS_UI_CHAT_FILTER_TRADE] : 0);

    case CS2_OP_CHAT_PLAYERNAME:
        /* The local player's display name. Reference `localPlayer.name`; here
         * the same string the chat model echoes with, so a public line and the
         * input line above it cannot spell the player differently. Through the
         * pool like every other VM string — a plain pointer would be freed as
         * one when the script ends. */
        if( host->local_player_name[0] )
            return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, host->local_player_name));
        return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));

    case CS2_OP_CHAT_SETFILTER:
    {
        struct RS_CS2SocialSend send;

        /* Set locally and tell the server, the reference's order
         * (Client.ts chatModeLoop). The server echoes CHAT_FILTER_SETTINGS
         * back, which is what makes the two ends agree if it disagrees. */
        if( modes )
        {
            modes[RS_UI_CHAT_FILTER_PUBLIC] = public_mode;
            modes[RS_UI_CHAT_FILTER_PRIVATE] = private_mode;
            modes[RS_UI_CHAT_FILTER_TRADE] = trade_mode;
        }
        memset(&send, 0, sizeof(send));
        send.kind = RS_CS2_SOCIAL_SEND_CHAT_SETMODE;
        send.modes[0] = public_mode;
        send.modes[1] = private_mode;
        send.modes[2] = trade_mode;
        rs_cs2_social_send_push(host, &send);
        RS_CS2Host_NotifyFriendChanged(host);
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_CHAT_SENDPRIVATE:
    {
        struct RS_CS2SocialSend send;

        assert(request_name);
        assert(text);
        if( !request_name[0] || !text[0] )
            return CS2VM_EXECNO_OK;
        memset(&send, 0, sizeof(send));
        send.kind = RS_CS2_SOCIAL_SEND_MESSAGE_PRIVATE;
        snprintf(send.name, sizeof(send.name), "%s", request_name);
        snprintf(send.text, sizeof(send.text), "%s", text);
        rs_cs2_social_send_push(host, &send);
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_CHAT_SENDPUBLIC_V1:
    {
        struct RS_CS2SocialSend send;

        /* The launch client's chat_sendpublic(mes) is also its cheat path:
         * Client.java sends a line that starts "::" as a cheat, the "::"
         * stripped, and anything else as public chat. The colour and effect
         * prefixes ("red:", "wave:") stay in the text; the rev-1 encoder
         * reads them from there. */
        assert(text);
        if( !text[0] )
            return CS2VM_EXECNO_OK;
        memset(&send, 0, sizeof(send));
        if( text[0] == ':' && text[1] == ':' )
        {
            send.kind = RS_CS2_SOCIAL_SEND_CHEAT;
            snprintf(send.text, sizeof(send.text), "%s", text + 2);
        }
        else
        {
            send.kind = RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC;
            send.colour_effect = 0;
            snprintf(send.text, sizeof(send.text), "%s", text);
        }
        rs_cs2_social_send_push(host, &send);
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_CHAT_SENDPUBLIC_V2:
    {
        struct RS_CS2SocialSend send;

        /* An empty line is not a message. The reference's own submit path
         * never calls this with one -- script 73 tests the typed string first
         * -- so this is the same "nothing to say" no-op the private send
         * above makes, not a guard against a caller bug. */
        assert(text);
        if( !text[0] )
            return CS2VM_EXECNO_OK;
        memset(&send, 0, sizeof(send));
        send.kind = RS_CS2_SOCIAL_SEND_MESSAGE_PUBLIC;
        send.colour_effect = colour_effect;
        snprintf(send.text, sizeof(send.text), "%s", text);
        rs_cs2_social_send_push(host, &send);
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_DOCHEAT:
    {
        struct RS_CS2SocialSend send;

        assert(text);
        if( !text[0] )
            return CS2VM_EXECNO_OK;
        memset(&send, 0, sizeof(send));
        send.kind = RS_CS2_SOCIAL_SEND_CHEAT;
        snprintf(send.text, sizeof(send.text), "%s", text);
        rs_cs2_social_send_push(host, &send);
        return CS2VM_EXECNO_OK;
    }

    /* ---- history ------------------------------------------------------
     *
     * The chatbox's whole data source. `[proc,rebuildchatbox]` asks
     * `[proc,script553]` for the newest uid (sweeping every chat type with
     * GETHISTORYLENGTH + GETHISTORYEX_BYTYPEANDLINE), then walks backwards
     * with GETPREVUID, reading each node with GETHISTORYEX_BYUID and writing
     * one line component per message that passes its own filters.
     *
     * Every host that runs scripts has a chat store (RS_CS2Host_SetChat);
     * a message that has fallen out of its ring answers as the reference
     * does, an empty history rather than a refusal. */
    case CS2_OP_CHAT_GETHISTORYLENGTH_V2:
        assert(host->chat);
        return CS2VM2_PushInt(vm, RS_Chat_TypeCount(host->chat, type));

    /* ---- the launch client's (OldSchool rev 1) history ----------------
     *
     * One list of the last 100 lines of every type, newest first
     * (Client.chatText / chatType / chatUsername / chatScreenName), read a
     * column at a time by line index -- which is RS_Chat.messages[]. Its
     * length is the count of lines ever added (Client.chatHistoryLength):
     * scripts 80 and 192 keep it in a varc to notice a new line, so it must
     * keep growing after the list is full. A line past the end answers as
     * the reference's empty slot does: "" for the strings, -1 for the type. */
    case CS2_OP_CHAT_GETHISTORYLENGTH_V1:
        assert(host->chat);
        return CS2VM2_PushInt(vm, host->chat->next_message_serial);
    case CS2_OP_OSRS1_CHAT_GETHISTORYTEXT:
    case CS2_OP_OSRS1_CHAT_GETHISTORYTYPE:
    case CS2_OP_OSRS1_CHAT_GETHISTORYNAME:
    case CS2_OP_OSRS1_CHAT_GETHISTORYCHANNEL:
    {
        struct RS_ChatMessage const* message = NULL;

        assert(host->chat);
        if( line >= 0 && line < host->chat->message_count )
            message = &host->chat->messages[line];
        if( opcode == CS2_OP_OSRS1_CHAT_GETHISTORYTYPE )
            return CS2VM2_PushInt(vm, message ? message->type : -1);
        if( opcode == CS2_OP_OSRS1_CHAT_GETHISTORYTEXT )
            return rs_cs2_push_text(vm, message ? message->text : "");
        if( opcode == CS2_OP_OSRS1_CHAT_GETHISTORYNAME )
            return rs_cs2_push_text(vm, message ? message->sender : "");
        /* The clan channel a type-9 line was said in. RS_Chat keeps no
         * channel name per line, so every line answers "". */
        return rs_cs2_push_text(vm, "");
    }

    case CS2_OP_CHAT_GETNEXTUID:
        assert(host->chat);
        return CS2VM2_PushInt(vm, RS_Chat_NextUid(host->chat, uid));

    case CS2_OP_CHAT_GETPREVUID:
        assert(host->chat);
        return CS2VM2_PushInt(vm, RS_Chat_PrevUid(host->chat, uid));

    case CS2_OP_CHAT_GETHISTORY_BYUID_PRE195:
    case CS2_OP_CHAT_GETHISTORY_BYTYPEANDLINE_PRE195:
    case CS2_OP_CHAT_GETHISTORY_BYUID:
    case CS2_OP_CHAT_GETHISTORY_BYTYPEANDLINE:
    {
        int const by_uid = opcode == CS2_OP_CHAT_GETHISTORY_BYUID_PRE195 ||
                           opcode == CS2_OP_CHAT_GETHISTORY_BYUID;
        int const extended = opcode == CS2_OP_CHAT_GETHISTORY_BYUID ||
                             opcode == CS2_OP_CHAT_GETHISTORY_BYTYPEANDLINE;
        struct RS_ChatNode const* node;

        assert(host->chat);
        node = by_uid ? RS_Chat_NodeByUid(host->chat, uid)
                      : RS_Chat_NodeByTypeAndLine(host->chat, type, line);

        /*
         * Six values, or eight for the `ex` forms:
         *
         *   0  the OTHER handle -- the by-uid forms return the type, the
         *      by-type-and-line forms return the uid. They are the same
         *      tuple otherwise, and getting this one backwards puts a chat
         *      type where a script expects a message handle.
         *   1  clock          the client cycle the message arrived on
         *   2  name           printable sender, "" for a system line
         *   3  sender         the account friend/ignore is keyed on
         *   4  text           the message
         *   5  friend state   1 friend, 2 ignored, 0 neither
         *   6  ""             reserved at this revision       (ex only)
         *   7  0              reserved at this revision       (ex only)
         *
         * A missing message answers (-1, 0, "", "", "", 0, "", 0) rather than
         * failing: the walk reads a uid it was handed one call earlier, and a
         * message can fall out of its ring in between.
         */
        if( CS2VM2_PushInt(vm, node ? (by_uid ? node->type : node->uid) : -1) !=
            CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        if( CS2VM2_PushInt(vm, node ? node->clock : 0) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        if( rs_cs2_push_text(vm, node ? node->name : "") != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        if( rs_cs2_push_text(vm, node ? node->sender : "") != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        if( rs_cs2_push_text(vm, node ? node->text : "") != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        if( CS2VM2_PushInt(vm, node ? RS_Chat_NodeFriendState(node, host->social) : 0) !=
            CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        if( !extended )
            return CS2VM_EXECNO_OK;
        if( CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm)) != CS2VM_EXECNO_OK )
            return CS2VM_EXECNO_ERROR;
        return CS2VM2_PushInt(vm, 0);
    }

    /* ---- client-side chat settings ------------------------------------ */

    case CS2_OP_CHAT_SETMESSAGEFILTER:
        /* The public-chat search box above the tabs. Client state: the
         * chatbox script reads it back and drops lines that do not match. */
        assert(host->chat);
        snprintf(
            host->chat->message_filter,
            sizeof(host->chat->message_filter),
            "%s",
            text ? text : "");
        /* A filter change re-selects which lines are visible, so the
         * scrollback has to be rebuilt -- the same channel a new message
         * uses, because it is the same redraw. */
        host->chat_transmit_dirty = 1;
        return CS2VM_EXECNO_OK;

    case CS2_OP_CHAT_GETMESSAGEFILTER:
        assert(host->chat);
        return rs_cs2_push_text(vm, host->chat->message_filter);

    case CS2_OP_CHAT_SETTIMESTAMPS:
        assert(host->chat);
        host->chat->timestamps = timestamps;
        host->chat_transmit_dirty = 1;
        return CS2VM_EXECNO_OK;

    case CS2_OP_CHAT_GETTIMESTAMPS:
        assert(host->chat);
        return CS2VM2_PushInt(vm, host->chat->timestamps);

    case CS2_OP_CHAT_SENDCLAN:
        /* No clan channel at this client. The arguments are popped by the VM
         * so the stack stays balanced; there is nowhere to send them. */
        return CS2VM_EXECNO_OK;

    case CS2_OP_MES:
        /* A script's own line, on the game channel -- `mes` is how the
         * cache's scripts talk to the player, and it lands in the same store
         * as a server message and wakes the same rebuild. */
    {
        /* Expanded as the reference expands it (Statics.java 47696). */
        size_t len = 0;
        RS_CS2Host_ChatAdd(host, RS_CHAT_TYPE_GAME, NULL, NULL,
            rs_cs2_expand_text(host, text, text ? strlen(text) : 0, &len));
        return CS2VM_EXECNO_OK;
    }

    case CS2_OP_STAFFMODLEVEL:
        /* The login response's staffModLevel, but only a moderator's: the deob
         * (op 3316) pushes client.field892 when it is at least 2 and 0 for
         * anything less. The chatbox's staff paths (chatdefault_onkey) and the
         * moderator options on a line key on it. */
        return CS2VM2_PushInt(vm, host->staff_mod_level >= 2 ? host->staff_mod_level : 0);

    default:
        assert(0 && "exec_chat: unexpected opcode");
        return CS2VM_EXECNO_OK;
    }
}

static int
exec_highlight_request(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int const args[CS2VM_HIGHLIGHT_ARG_MAX],
    int arg_count,
    char const* name,
    bool query)
{
    assert(host->tables);
    int answer = 0;
    bool handled;
    bool const debug = ToriTelemetry_DebugEnv("TORIRS_HIGHLIGHT_DEBUG") != NULL;
    /* Read only when `known`; set so the debug path's inlined name lookup
     * never sees an unwritten value. */
    enum RS_HighlightKind kind = RS_HIGHLIGHT_KIND_COUNT;
    bool const known = RS_HighlightOpcodeKind(opcode, &kind);

    if( debug )
    {
        TORIRS_REPORT("highlight: op %s (%s)",
            CS2_OpCode_String(opcode),
            known ? RS_HighlightKindName(kind) : "?");
        for( int i = 0; i < arg_count; i++ )
            TORIRS_REPORT(" %d", args[i]);
        if( name )
            TORIRS_REPORT(" '%s'", name);
    }

    handled = RS_HighlightApply(
        &host->tables->highlight, opcode, args, arg_count, name, &answer);
    if( debug )
    {
        if( known )
            TORIRS_REPORT(" -> %d %s",
                kind == RS_HIGHLIGHT_PLAYER ? host->tables->highlight.named_count
                                            : host->tables->highlight.member_count[kind],
                RS_HighlightKindName(kind));
        TORIRS_REPORT("\n");
    }
    if( !handled )
    {
        static bool announced = false;
        if( !announced )
        {
            announced = true;
            TORIRS_LOG("cs2: HIGHLIGHT opcode %s is not recorded -- nothing in this "
                "cache names a subject for its family\n",
                CS2_OpCode_String(opcode));
        }
    }
    return query ? CS2VM2_PushInt(vm, answer) : CS2VM_EXECNO_OK;
}

static int
exec_clientop_request(
    struct RS_CS2Host* host,
    int opcode,
    bool is_set,
    int slot,
    int script_id,
    char const* label)
{
    assert(host->tables);
    if( torirs_env_clientop_debug() )
        TORIRS_REPORT("clientop: op %s %s slot %d script %d '%s'\n",
            CS2_OpCode_String(opcode),
            is_set ? "set" : "del",
            slot,
            script_id,
            label ? label : "");
    if( !RS_ClientOpApply(&host->tables->clientop, opcode, is_set, slot, label, script_id) )
        TORIRS_LOG("cs2: CLIENTOP opcode %s is not in the 6700..6709 family\n",
            CS2_OpCode_String(opcode));
    return CS2VM_EXECNO_OK;
}

static int
exec_clientop_context_request(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode)
{
    assert(host->tables);
    int value = -1;
    char const* text = NULL;
    int running = -1;

    if( vm && vm->frame_sp > 0 && vm->frames[0] && vm->frames[0]->script )
        running = vm->frames[0]->script->script_id;
    if( !RS_ClientOpContextRead(&host->tables->clientop, opcode, running, &value, &text) )
    {
        TORIRS_LOG("cs2: opcode %s is not a client-op context getter\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
    if( opcode == CS2_OP_TILE_COORD && value < 0 )
        value = host->hover_coord;
    if( text )
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, text));
    return CS2VM2_PushInt(vm, value);
}

static int
exec_active_player_request(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int opcode,
    int index)
{
    assert(host->tables);
    int running = -1;
    struct RS_ClientOpContext const* subject;
    int uid = -1;
    int answer = -1;

    if( vm && vm->frame_sp > 0 && vm->frames[0] && vm->frames[0]->script )
        running = vm->frames[0]->script->script_id;
    subject = RS_ClientOpSubject(&host->tables->clientop, RS_CLIENTOP_PLAYER, running);
    if( subject )
        uid = subject->uid;

    switch( opcode )
    {
    case CS2_OP_ACTIVEPLAYER_SETLOCAL:
    {
        struct RS_ClientOpContext ctx;
        if( host->local_pid < 0 )
            break;
        memset(&ctx, 0, sizeof(ctx));
        ctx.kind = RS_CLIENTOP_PLAYER;
        ctx.script_id = -1;
        ctx.uid = host->local_pid;
        ctx.type = -1;
        ctx.layer = -1;
        ctx.coord = host->local_coord;
        RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_PLAYER, &ctx);
        answer = 1;
        break;
    }
    case CS2_OP_ACTIVEPLAYER_GETUID:
        answer = uid;
        break;
    case CS2_OP_LOCALPLAYER_GETUID:
        answer = host->local_pid;
        break;
    case CS2_OP_ACTIVEPLAYER_GETROUTELENGTH:
    case CS2_OP_ACTIVEPLAYER_GETROUTECOORD:
    {
        int coord = -1;
        int length = -1;
        if( uid >= 0 && host->player_route )
            length = host->player_route(host->world_user, uid, index, &coord);
        if( length < 0 )
            length = 0;
        answer = opcode == CS2_OP_ACTIVEPLAYER_GETROUTELENGTH ? length : coord;
        break;
    }
    default:
        TORIRS_LOG("cs2: opcode %s is not an active-player getter\n", CS2_OpCode_String(opcode));
        return CS2VM_EXECNO_ERROR;
    }
    if( ToriTelemetry_DebugEnv("TORIRS_HIGHLIGHT_DEBUG") )
        TORIRS_REPORT("activeplayer: op %s (uid %d, index %d) -> %d\n",
            CS2_OpCode_String(opcode),
            uid,
            index,
            answer);
    return CS2VM2_PushInt(vm, answer);
}

static int
exec_widget_get_op(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int component_id,
    int one_based_op_index)
{
    int const op_index = one_based_op_index - 1;
    int node = rs_cs2_node(host, component_id);
    if( (node >= 0) && op_index >= 0 && op_index < UITREE_MENU_OPTION_SLOTS )
    {
        struct UITreeMenuText const op = UITree_MenuOp(rs_cs2_tree(host), node, op_index);
        return CS2VM2_PushStr(vm, CS2VM2_StrDupLen(vm, op.text, op.len));
    }
    return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));
}

/* TORIRS_SETHIDE_DEBUG=1: the hide writes to a few interfaces, with whether
 * the node was there. Out of line: the write below is a script's commonest. */
static __attribute__((noinline)) void
rs_cs2_sethide_trace(
    int component_id,
    int hide,
    int32_t idx)
{
    int const g = (component_id >> 16) & 0xffff;
    if( g == 149 || g == 320 || g == 218 || (g == 161 && (component_id & 0xffff) >= 73) )
        TORIRS_LOG("sethide: component 0x%08x (%d|%d) hide=%d found=%d\n",
            (unsigned)component_id,
            g,
            component_id & 0xffff,
            hide,
            idx >= 0 ? 1 : 0);
}

static int
exec_widget_set_hide(
    struct RS_CS2Host* host,
    int component_id,
    bool hidden)
{
    static int sethide_debug = -1;
    struct UITree* tree = rs_cs2_tree(host);
    /* One lookup: the node whose flag is read here is the one written below
     * (UITree_SetHideAt, which is what UITree_ApplyHide resolved the id to). */
    int32_t const hide_idx = UITree_FindByComponentId(tree, component_id);
    int const was_hidden = hide_idx >= 0 && UITree_CompHide(tree, hide_idx);

#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: IF_SETHIDE component_id=%d hide=%d\n",
        component_id,
        hidden ? 1 : 0);
#endif
    if( sethide_debug < 0 )
        sethide_debug = ToriTelemetry_DebugEnv("TORIRS_SETHIDE_DEBUG") != NULL;
    if( sethide_debug )
        rs_cs2_sethide_trace(component_id, hidden ? 1 : 0, hide_idx);
    (void)UITree_SetHideAt(tree, hide_idx, hidden ? 1 : 0);
    if( host->if_written )
        host->if_written(host->if_written_user, RS_CS2_IF_WRITE_HIDE, component_id, hidden ? 1 : 0, NULL);
    if( was_hidden && !hidden )
        host->widgets_loaded_dirty = 1;
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_position(
    struct RS_CS2Host* host,
    int component_id,
    int x,
    int y,
    int xmode,
    int ymode)
{
    struct UITree* tree = rs_cs2_tree(host);
    /* TORIRS_DUMP_SETPOS=<group>: every position a script writes to that
     * interface, with the script that wrote it. The twin of
     * TORIRS_DUMP_SETSIZE above; both CC_SETPOSITION and IF_SETPOSITION come
     * through here, so one line covers the whole opcode pair, and
     * host->trace_script_id names the clientscript whose ThreadRun is on the
     * stack. Without it a moved box is a fact with no author.
     *
     * TORIRS_REPORT, not TORIRS_LOG, for the reason TORIRS_DUMP_BOUNDS gives:
     * the shipping lane compiles -DNDEBUG, which strips TORIRS_LOG, and the
     * gate binary and every porcelain shot ARE that build. Printed through
     * TORIRS_LOG this facility answered "no script moved it" about a box a
     * clientscript had just moved -- an answer that reads as the CLIENT having
     * moved it, and is how interface 164's own two-row tab stacking
     * (SETPOS 164|95 0,36 modes=2,2 script=901) nearly went down as a client
     * defect. An instrument that goes silent in the build it is used in is
     * worse than no instrument. */
    {
        static int setpos_want = -2;
        if( setpos_want == -2 )
        {
            char const* env = ToriTelemetry_DumpEnv("TORIRS_DUMP_SETPOS");
            setpos_want = env ? (int)strtol(env, NULL, 0) : -1;
        }
        if( setpos_want >= 0 )
        {
            int const group = (component_id >> 16) & 0xffff;
            if( group == setpos_want || setpos_want == 0 )
                TORIRS_REPORT("SETPOS com=0x%08x (%d|%d) %d,%d modes=%d,%d script=%d\n",
                    (unsigned)component_id,
                    group,
                    component_id & 0xffff,
                    x,
                    y,
                    xmode,
                    ymode,
                    host ? host->trace_script_id : -1);
        }
    }
    (void)UITree_ApplyPositionModes(tree, component_id, x, y, xmode, ymode);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_size(
    struct RS_CS2Host* host,
    int component_id,
    int width,
    int height,
    int wmode,
    int hmode)
{
    struct UITree* tree = rs_cs2_tree(host);
    /* TORIRS_DUMP_SETSIZE=<group>: the twin of TORIRS_DUMP_SETPOS below, and
     * TORIRS_REPORT for the same reason it is. */
    {
        static int setsize_want = -2;
        if( setsize_want == -2 )
        {
            char const* env = ToriTelemetry_DumpEnv("TORIRS_DUMP_SETSIZE");
            setsize_want = env ? (int)strtol(env, NULL, 0) : -1;
        }
        if( setsize_want >= 0 )
        {
            int const group = (component_id >> 16) & 0xffff;
            if( group == setsize_want )
                TORIRS_REPORT("SETSIZE com=0x%08x (%d|%d) %dx%d modes=%d,%d\n",
                    (unsigned)component_id,
                    group,
                    component_id & 0xffff,
                    width,
                    height,
                    wmode,
                    hmode);
        }
    }
#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SETSIZE component_id=%d size=%dx%d modes=%d,%d\n",
        component_id,
        width,
        height,
        wmode,
        hmode);
#endif
    (void)UITree_ApplySizeModes(tree, component_id, width, height, wmode, hmode);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_scroll_pos(
    struct RS_CS2Host* host,
    int component_id,
    int scroll_x,
    int scroll_y)
{
    struct UITree* tree = rs_cs2_tree(host);
    int node = rs_cs2_node(host, component_id);
    int const requested_y = scroll_y;
    if( (node >= 0) && UITree_CompType(tree, node) == UIELEM_RS_LAYER )
    {
        /* The clamp reads this layer's own box and nothing else, and a box
         * depends only on its ancestors: resolve that chain, not the tree. A
         * script that has just created a thousand children (bankmain_build
         * ends on if_setscrollsize) otherwise pays for laying every one of
         * them out here, and the settle pass lays them out again. */
        UITree_EnsureLayoutFor(tree, rs_cs2_find_node(host, component_id));
        int const max_x = UITree_ScrollMaxX(tree, node);
        int const max_y = UITree_ScrollMaxY(tree, node);
        if( scroll_x < 0 )
            scroll_x = 0;
        if( scroll_x > max_x )
            scroll_x = max_x;
        if( scroll_y < 0 )
            scroll_y = 0;
        if( scroll_y > max_y )
            scroll_y = max_y;
        if( torirs_trace_drag() )
            TORIRS_LOG("TORIRS_TRACE_DRAG setscrollpos id=%d req_sy=%d max_y=%d applied_sy=%d "
                "scroll_h=%d abs_h=%d\n",
                component_id,
                requested_y,
                max_y,
                scroll_y,
                UITree_CompRsLayer(tree, node)->scroll_height,
                UITree_CompAbsH(tree, node));
        (void)UITree_ApplyScrollPos(tree, component_id, scroll_x, scroll_y);
    }
    else if( torirs_trace_drag() )
        TORIRS_LOG("TORIRS_TRACE_DRAG setscrollpos SKIP id=%d node=%d type=%d req_sy=%d\n",
            component_id,
            node,
            node >= 0 ? (int)UITree_CompType(tree, node) : -1,
            requested_y);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_scroll_size(
    struct RS_CS2Host* host,
    int component_id,
    int scroll_width,
    int scroll_height)
{
    struct UITree* tree = rs_cs2_tree(host);
    if( UITree_ApplyScrollSize(tree, component_id, scroll_width, scroll_height) )
    {
        int node = rs_cs2_node(host, component_id);
        if( (node >= 0) && UITree_CompType(tree, node) == UIELEM_RS_LAYER )
        {
            int32_t const idx = rs_cs2_find_node(host, component_id);
            int scroll_x;
            int scroll_y;
            /* The layer's own box only; see exec_widget_set_scroll_pos. */
            UITree_EnsureLayoutFor(tree, idx);
            UITree_ScrollGetClamped(tree, node, &scroll_x, &scroll_y);
            (void)UITree_SetScrollPosAt(tree, idx, scroll_x, scroll_y);
        }
    }
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_graphic2(
    struct RS_CS2Host* host,
    int component_id,
    int graphic_id)
{
    struct UITree* tree = rs_cs2_tree(host);
    (void)UITree_SetNativeIntAt(tree, rs_cs2_find_node(host, component_id),
                                         UITREE_NATIVE_GRAPHIC_ACTIVE, graphic_id);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_text(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int component_id,
    char const* text)
{
    size_t len = 0;
    text = rs_cs2_expand_text(host, text, text ? strlen(text) : 0, &len);
#if UITREE_CLICK_DEBUG
    TORIRS_LOG("uitree_click: SETTEXT component_id=%d text=\"%.48s\"\n",
        component_id,
        text ? text : "");
#endif
    /* The applied-text boundary is where the settings dropdown's one
     * server-applied row is finished; see the function below the mirror queue
     * for why that row cannot finish itself. UITree_ApplyText answers true for
     * text that was already the same string, which is the right answer here:
     * re-picking the choice already showing is still a choice. */
    if( UITree_ApplyText(rs_cs2_tree(host), component_id, text) )
        rs_cs2_settings_apply_cargo_privacy_dropdown(host, vm);
    if( host->if_written )
        host->if_written(host->if_written_user, RS_CS2_IF_WRITE_TEXT, component_id, 0, text);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_tiling(
    struct RS_CS2Host* host,
    int component_id,
    int tiling)
{
    (void)UITree_ApplyGraphicTiled(rs_cs2_tree(host), component_id, tiling);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_graphic_shadow(
    struct RS_CS2Host* host,
    int component_id,
    int shadow)
{
    (void)UITree_ApplyGraphicShadow(rs_cs2_tree(host), component_id, shadow);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_colour(
    struct RS_CS2Host* host,
    int component_id,
    int colour)
{
    (void)UITree_ApplyColour(rs_cs2_tree(host), component_id, colour);
    if( host->if_written )
        host->if_written(host->if_written_user, RS_CS2_IF_WRITE_COLOUR, component_id, colour, NULL);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_fill(
    struct RS_CS2Host* host,
    int component_id,
    int requested_filled)
{
    struct UITree* tree = rs_cs2_tree(host);
    (void)UITree_SetNativeIntAt(tree, rs_cs2_find_node(host, component_id),
                                         UITREE_NATIVE_FILL, requested_filled);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_trans(
    struct RS_CS2Host* host,
    int component_id,
    int trans)
{
    struct UITree* tree = rs_cs2_tree(host);
    (void)UITree_SetTransparencyAt(tree, rs_cs2_find_node(host, component_id), trans);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_text_align(
    struct RS_CS2Host* host,
    int component_id,
    int x_align,
    int y_align,
    int line_height)
{
    (void)UITree_ApplyTextAlign(
        rs_cs2_tree(host), component_id, x_align, y_align, line_height);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_text_shadow(
    struct RS_CS2Host* host,
    int component_id,
    int shadowed)
{
    (void)UITree_ApplyTextShadow(rs_cs2_tree(host), component_id, shadowed);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_draggable(
    struct RS_CS2Host* host,
    int component_id,
    int parent_uid,
    int child_index)
{
    struct UITree* tree = rs_cs2_tree(host);
    int node = rs_cs2_node(host, component_id);
    int area_uid = parent_uid;
    if( node < 0 )
        return CS2VM_EXECNO_OK;
    if( parent_uid >= 0 && child_index >= 0 )
    {
        int32_t const parent_idx = UITree_FindByComponentId(tree, parent_uid);
        if( parent_idx >= 0 )
        {
            int32_t const child =
                UITree_FindDynamicChildBySubid(tree, parent_idx, child_index);
            if( child >= 0 )
                area_uid = UITree_CompComponentId(tree, child);
        }
    }
    (void)UITree_SetDragAreaAt(tree, rs_cs2_find_node(host, component_id), 1, area_uid, -1);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_draggable_behavior(
    struct RS_CS2Host* host,
    int component_id,
    int behavior)
{
    struct UITree* tree = rs_cs2_tree(host);
    (void)UITree_SetNativeIntAt(tree, rs_cs2_find_node(host, component_id),
                                         UITREE_NATIVE_DRAG_BEHAVIOR, behavior);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_component_param(
    struct RS_CS2Host* host,
    int component_id,
    int param_id,
    int value,
    char const* str_value)
{
    (void)UITree_ApplyComponentParam(
        rs_cs2_tree(host), component_id, param_id, value, str_value);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_op(
    struct RS_CS2Host* host,
    int component_id,
    int index,
    struct CS2VM2_Str const* text)
{
    size_t len = 0;
    char const* const shown = rs_cs2_expand_text(host, CS2VM2_StrText(text), CS2VM2_StrLen(text), &len);
    rs_cs2_apply_op(rs_cs2_tree(host), component_id, index, shown, len);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_op_base(
    struct RS_CS2Host* host,
    int component_id,
    struct CS2VM2_Str const* text)
{
    size_t len = 0;
    char const* const shown = rs_cs2_expand_text(host, CS2VM2_StrText(text), CS2VM2_StrLen(text), &len);
    (void)UITree_ApplyOpBaseLen(rs_cs2_tree(host), component_id, shown, len);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_get_op_base(
    struct RS_CS2Host* host,
    struct CS2VM2_Thread* vm,
    int component_id)
{
    int node = rs_cs2_node(host, component_id);
    if( node >= 0 )
    {
        struct UITreeMenuText const base = UITree_MenuOption(rs_cs2_tree(host), node);
        return CS2VM2_PushStr(vm, CS2VM2_StrDupLen(vm, base.text, base.len));
    }
    return CS2VM2_PushStr(vm, CS2VM2_StrEmpty(vm));
}

static int
exec_widget_set_target_verb(
    struct RS_CS2Host* host,
    int component_id,
    struct CS2VM2_Str const* text)
{
    size_t len = 0;
    char const* const shown = rs_cs2_expand_text(host, CS2VM2_StrText(text), CS2VM2_StrLen(text), &len);
    (void)UITree_ApplyTargetVerbLen(rs_cs2_tree(host), component_id, shown, len);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_op_submenu(
    struct RS_CS2Host* host,
    int component_id,
    int op_index,
    int sub_index,
    struct CS2VM2_Str const* text)
{
    size_t len = 0;
    char const* const shown = rs_cs2_expand_text(host, CS2VM2_StrText(text), CS2VM2_StrLen(text), &len);
    rs_cs2_apply_op_submenu(rs_cs2_tree(host), component_id, op_index, sub_index, shown, len);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_target_priority(
    struct RS_CS2Host* host,
    int component_id,
    int priority)
{
    (void)UITree_ApplyTargetPriority(rs_cs2_tree(host), component_id, priority);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_op_key(
    struct RS_CS2Host* host,
    int component_id,
    int op_index,
    int const key_mods[CS2VM_OPKEY_PAIR_MAX],
    int const key_codes[CS2VM_OPKEY_PAIR_MAX],
    int pair_count)
{
    (void)UITree_ApplyOpKey(
        rs_cs2_tree(host), component_id, op_index, key_mods, key_codes, pair_count);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_set_op_key_rate(
    struct RS_CS2Host* host,
    int component_id,
    int op_index,
    int rate,
    int enabled,
    int ignore_held)
{
    if( ignore_held )
        (void)UITree_ApplyOpKeyIgnoreHeld(rs_cs2_tree(host), component_id, op_index);
    if( !ignore_held )
        (void)UITree_ApplyOpKeyRate(
            rs_cs2_tree(host), component_id, op_index, rate, enabled);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_clear_ops(
    struct RS_CS2Host* host,
    int component_id)
{
    rs_cs2_clear_ops(rs_cs2_tree(host), component_id);
    return CS2VM_EXECNO_OK;
}

static int
exec_widget_drag_pickup(
    struct RS_CS2Host* host,
    int component_id,
    int pickup_x,
    int pickup_y)
{
    struct UITree* tree = rs_cs2_tree(host);
    int node;
    node = rs_cs2_node(host, component_id);
    if( node < 0 )
        return CS2VM_EXECNO_OK;
    if( UITree_CompDragRenderAreaUid(tree, node) < 0 &&
        UITree_ClickMaskDragDepth(UITree_CompClickMask(tree, node)) == 0 )
        return CS2VM_EXECNO_OK;
    (void)UITree_StageDragPickup(tree, (int32_t)((node)), pickup_x, pickup_y);
    return CS2VM_EXECNO_OK;
}

/* =========================================================================
 * Main dispatcher
 * ========================================================================= */

/*
 * THE HOST'S ONE ENTRY: every request any VM thread bound to this host asks
 * (CS2VM2_Ask) arrives here and is answered by the switch below, one case per
 * request kind. The kinds are numbered densely (cs2vm2_host.h), so the switch
 * is one bounds check and one indirect jump through one table. Nothing is
 * done around it: the profiling counters are the VM's (CS2VM2_Ask), and the
 * await record is written only on a yield (rs_cs2_yield_load) and retired by
 * the VM's loop (CS2VM2_AwaitSpent).
 */
int
RS_CS2Host_Exec(
    struct CS2VM2_Thread* vm,
    struct CS2VM_HostRequest* request)
{
    struct RS_CS2Host* host;
    struct UITree* tree;
    int node;

    assert(vm);
    assert(request);

    host = (struct RS_CS2Host*)CS2VM_USER(vm);
    assert(host && "CS2VM_USER(thread) must be RS_CS2Host*");

    tree = rs_cs2_tree(host);

    /* Keep adapters outside the switch body so their invocation order below
     * can mirror cs2vm2_host_request_kinds.def exactly. */
#define RS_CS2_KEY_CASE(name, state_array)                                      \
    case CS2VM_HOST_REQUEST_##name:                                             \
    {                                                                            \
        int const key_code = request->u.name.key_code;                           \
        int value = 0;                                                           \
        if( key_code >= 0 && key_code < TORIRS_OSRSKEY_COUNT )                   \
            value = host->state_array[key_code] ? 1 : 0;                         \
        return CS2VM2_PushInt(vm, value);                                        \
    }
#define RS_CS2_VARC_STRING_READ_CASE(name)                                     \
    case CS2VM_HOST_REQUEST_##name:                                            \
    {                                                                           \
        int const id = request->u.name.varc_id;                                 \
        char const* value = host->varcs ? VarCManager_GetString(host->varcs, id) : ""; \
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, value));                    \
    }
#define RS_CS2_VARC_STRING_WRITE_CASE(name)                                    \
    case CS2VM_HOST_REQUEST_##name:                                            \
        if( host->varcs )                                                       \
            VarCManager_SetString(                                             \
                host->varcs, request->u.name.varc_id, CS2VM2_StrCStr(request->u.name.value));  \
        return CS2VM_EXECNO_OK
#define RS_CS2_ENUM_CASE(name)                                                  \
    case CS2VM_HOST_REQUEST_##name:                                             \
        return exec_enum_lookup(                                                \
            host,                                                               \
            vm,                                                                 \
            CS2VM_HOST_REQUEST_##name == CS2VM_HOST_REQUEST_ENUM_STRING,        \
            request->u.name.input_type,                                         \
            request->u.name.output_type,                                        \
            request->u.name.enum_id,                                            \
            request->u.name.key)
#define RS_CS2_OC_INT_CASE(name)                                                \
    case CS2VM_HOST_REQUEST_##name:                                             \
        return exec_oc_int_param(host, vm, request->u.name.item_id, request->u.name.field)
#define RS_CS2_OC_FIND_CASE(name)                                               \
    case CS2VM_HOST_REQUEST_##name:                                             \
        return exec_oc_find(host, vm, request, request->u.name.opcode, CS2VM2_StrCStr(request->u.name.query))
#define RS_CS2_STAT_CASE(name, member)                                         \
    case CS2VM_HOST_REQUEST_##name:                                            \
    {                                                                           \
        int const stat = request->u.name.stat;                                  \
        int value = 0;                                                          \
        assert(host->stats);                                                    \
        if( stat >= 0 && stat < RS_PLAYER_STATS_SKILL_COUNT )                   \
            value = host->stats->member[stat];                                  \
        return CS2VM2_PushInt(vm, value);                                       \
    }
#define RS_CS2_SOCIAL_CASE(opname)                                             \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_social(                                                    \
            host,                                                              \
            vm,                                                                \
            request->u.opname.opcode,                                          \
            request->u.opname.index,                                           \
            CS2VM2_StrCStr(request->u.opname.name))
#define RS_CS2_LOOT_CASE(opname)                                               \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_loot(                                                      \
            host,                                                              \
            vm,                                                                \
            request->u.opname.opcode,                                          \
            CS2VM2_StrCStr(request->u.opname.name),                                            \
            request->u.opname.int_args)
#define RS_CS2_HISCORES_CASE(name)                                             \
    case CS2VM_HOST_REQUEST_##name:                                            \
        return exec_hiscores(host, vm, request, request->u.name.opcode)
#define RS_CS2_CHAT_CASE(opname)                                               \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_chat(                                                      \
            host,                                                              \
            vm,                                                                \
            request->u.opname.opcode,                                          \
            request->u.opname.public_mode,                                     \
            request->u.opname.private_mode,                                    \
            request->u.opname.trade_mode,                                      \
            request->u.opname.type,                                            \
            request->u.opname.line,                                            \
            request->u.opname.uid,                                             \
            request->u.opname.timestamps,                                      \
            request->u.opname.colour_effect,                                   \
            CS2VM2_StrCStr(request->u.opname.name),                                            \
            CS2VM2_StrCStr(request->u.opname.text))
#define RS_CS2_HIGHLIGHT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_highlight_request(host, vm, request->u.opname.opcode, request->u.opname.args, request->u.opname.arg_count, CS2VM2_StrCStr(request->u.opname.name), request->u.opname.query)
#define RS_CS2_CLIENTOP_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_clientop_request(host, request->u.opname.opcode, request->u.opname.is_set, request->u.opname.slot, request->u.opname.script_id, CS2VM2_StrCStr(request->u.opname.label))
#define RS_CS2_CLIENTOP_CONTEXT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_clientop_context_request(host, vm, request->u.opname.opcode)
#define RS_CS2_ACTIVE_PLAYER_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_active_player_request(host, vm, request->u.opname.opcode, request->u.opname.index)
#define RS_CS2_DB_CASE(opname)                                                  \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_db(host, vm, request, request->u.opname.opcode)
#define RS_CS2_MINIMENU_CASE(opname)                                            \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_minimenu(host, vm, request->u.opname.opcode)
#define RS_CS2_MINIMENU_AT_CASE(opname)                                         \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_minimenu_at(host, vm, request->u.opname.opcode, request->u.opname.index)
#define RS_CS2_GROUND_OBJ_CASE(opname)                                          \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_ground_obj(                                                 \
            host,                                                               \
            vm,                                                                 \
            request->u.opname.opcode,                                           \
            request->u.opname.coord,                                            \
            request->u.opname.index)
#define RS_CS2_CLIENT_OPTION_CASE(opname)                                      \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_client_option(                                             \
            host,                                                              \
            vm,                                                                \
            request->u.opname.opcode,                                          \
            request->u.opname.option_id,                                       \
            request->u.opname.value)
#define RS_CS2_MINIMAP_CASE(opname)                                             \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_minimap(                                                    \
            host, vm, request->u.opname.opcode, request->u.opname.value)
#define RS_CS2_LOCAL_NOTIFICATION_CASE(opname)                                  \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_local_notification(vm, request->u.opname.opcode)
#define RS_CS2_RESUME_PAUSE_CASE(opname)                                        \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        host->resume_pausebutton_component_id = request->u.opname.component_id; \
        return CS2VM_EXECNO_OK
#define RS_CS2_VIEWPORT_CASE(opname)                                            \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_viewport(                                                   \
            host, vm, request->u.opname.opcode, request->u.opname.args)
#define RS_CS2_UIZOOM_CASE(opname)                                              \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_uizoom(                                                     \
            host, vm, request->u.opname.opcode, request->u.opname.value)
#define RS_CS2_SAFEAREA_CASE(opname)                                            \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        return exec_safearea(host, vm, request->u.opname.opcode)
#define RS_CS2_WORLDMAP_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_worldmap(host, vm, request, request->u.opname.opcode, request->u.opname.arg0, request->u.opname.arg1)
#define RS_CS2_MEC_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_mec(host, vm, request->u.opname.opcode, request->u.opname.mec_id)
#define RS_CS2_UNMODELED_EVENT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        (void)request->u.opname.component_id; \
        return CS2VM_EXECNO_OK
#define RS_CS2_GET_OP_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_get_op(host, vm, request->u.opname.component_id, request->u.opname.op_index)
#define RS_CS2_SET_HIDE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_hide(host, request->u.opname.component_id, request->u.opname.hidden)
#define RS_CS2_SET_POSITION_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_position(host, request->u.opname.component_id, request->u.opname.x, request->u.opname.y, request->u.opname.xmode, request->u.opname.ymode)
#define RS_CS2_SET_SIZE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_size(host, request->u.opname.component_id, request->u.opname.width, request->u.opname.height, request->u.opname.wmode, request->u.opname.hmode)
#define RS_CS2_SET_SCROLL_POS_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_scroll_pos(host, request->u.opname.component_id, request->u.opname.scroll_x, request->u.opname.scroll_y)
#define RS_CS2_SET_SCROLL_SIZE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_scroll_size(host, request->u.opname.component_id, request->u.opname.scroll_width, request->u.opname.scroll_height)
#define RS_CS2_SET_GRAPHIC_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_set_graphic(host, vm, request, request->u.opname.component_id, request->u.opname.graphic_id)
#define RS_CS2_SET_GRAPHIC2_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_graphic2(host, request->u.opname.component_id, request->u.opname.graphic_id)
#define RS_CS2_SET_TEXT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_text(host, vm, request->u.opname.component_id, CS2VM2_StrCStr(request->u.opname.text))
#define RS_CS2_SET_TILING_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_tiling(host, request->u.opname.component_id, request->u.opname.tiling)
#define RS_CS2_SET_GRAPHIC_SHADOW_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_graphic_shadow(host, request->u.opname.component_id, request->u.opname.shadow)
#define RS_CS2_SET_COLOUR_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_colour(host, request->u.opname.component_id, request->u.opname.colour)
#define RS_CS2_SET_FILL_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_fill(host, request->u.opname.component_id, request->u.opname.filled)
#define RS_CS2_SET_TRANS_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_trans(host, request->u.opname.component_id, request->u.opname.trans)
#define RS_CS2_SET_TEXT_FONT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_set_text_font(host, vm, request, request->u.opname.component_id, request->u.opname.font_id)
#define RS_CS2_SET_TEXT_ALIGN_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_text_align(host, request->u.opname.component_id, request->u.opname.x_align, request->u.opname.y_align, request->u.opname.line_height)
#define RS_CS2_SET_TEXT_SHADOW_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_text_shadow(host, request->u.opname.component_id, request->u.opname.shadowed)
#define RS_CS2_SET_DRAGGABLE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_draggable(host, request->u.opname.component_id, request->u.opname.parent_uid, request->u.opname.child_index)
#define RS_CS2_SET_DRAG_BEHAVIOR_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_draggable_behavior(host, request->u.opname.component_id, request->u.opname.behavior)
#define RS_CS2_IF_SET_OBJECT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_set_object(host, vm, request, request->u.opname.component_id, request->u.opname.obj_id, request->u.opname.count, request->u.opname.num_mode)
#define RS_CS2_CC_SET_OBJECT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_set_object(host, vm, request, request->u.opname.component_id, request->u.opname.obj_id, request->u.opname.count, request->u.opname.num_mode)
#define RS_CS2_CREATE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_cc_create(host, vm, request, request->u.opname.parent_id, request->u.opname.component_type, request->u.opname.child_index, request->u.opname.dot_operand, request->u.opname.parent_is_sibling)
#define RS_CS2_CC_FIND_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_cc_find(host, vm, request, request->u.opname.parent_id, request->u.opname.sub_id, request->u.opname.dot_operand)
#define RS_CS2_OVERLAY_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_entity_overlay(host, vm, request->u.opname.opcode, request->u.opname.args, request->u.opname.arg_count, request->u.opname.dot_operand)
#define RS_CS2_SUBJECT_FIND_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_subject_find(host, vm, request->u.opname.opcode, request->u.opname.coord, request->u.opname.loc_type)
#define RS_CS2_IF_CHILDREN_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_children_find(host, vm, request, request->u.opname.uid, request->u.opname.start_index)
#define RS_CS2_SET_COMPONENT_PARAM_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_component_param(host, request->u.opname.component_id, request->u.opname.param_id, request->u.opname.value, CS2VM2_StrCStr(request->u.opname.str_value))
#define RS_CS2_SET_OP_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_op(host, request->u.opname.component_id, request->u.opname.index, request->u.opname.text)
#define RS_CS2_SET_OP_BASE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_op_base(host, request->u.opname.component_id, request->u.opname.text)
#define RS_CS2_SET_TARGET_VERB_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_target_verb(host, request->u.opname.component_id, request->u.opname.text)
#define RS_CS2_SET_OP_SUBMENU_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_op_submenu(host, request->u.opname.component_id, request->u.opname.op_index, request->u.opname.sub_index, request->u.opname.text)
#define RS_CS2_SET_TARGET_PRIORITY_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_target_priority(host, request->u.opname.component_id, request->u.opname.priority)
#define RS_CS2_SET_OP_KEY_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_op_key(host, request->u.opname.component_id, request->u.opname.op_index, request->u.opname.key_mods, request->u.opname.key_codes, request->u.opname.pair_count)
#define RS_CS2_SET_OP_KEY_RATE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_op_key_rate(host, request->u.opname.component_id, request->u.opname.op_index, request->u.opname.rate, request->u.opname.enabled, request->u.opname.ignore_held)
#define RS_CS2_CLEAR_OPS_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_clear_ops(host, request->u.opname.component_id)
#define RS_CS2_SOUND_CASE(opname, sound_kind)                                   \
    case CS2VM_HOST_REQUEST_##opname:                                           \
        rs_cs2_sound_push(                                                      \
            host,                                                              \
            sound_kind,                                                        \
            request->u.opname.id,                                              \
            request->u.opname.secondary_id,                                    \
            request->u.opname.loops,                                           \
            request->u.opname.delay,                                           \
            request->u.opname.fade_out_delay,                                  \
            request->u.opname.fade_out_speed,                                  \
            request->u.opname.fade_in_delay,                                   \
            request->u.opname.fade_in_speed);                                  \
        return CS2VM_EXECNO_OK
#define RS_CS2_IF_TRANSMIT_CASE(opname, helper)                                \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return helper(                                                         \
            host,                                                              \
            request->u.opname.component_id,                                    \
            request->u.opname.script_id,                                       \
            request->u.opname.trigger_ids,                                     \
            request->u.opname.trigger_count,                                   \
            request->u.opname.int_args,                                        \
            request->u.opname.int_arg_count,                                   \
            request->u.opname.str_arg_mask,                                    \
            request->u.opname.str_arg_count,                                   \
            request->u.opname.str_args)
#define RS_CS2_IF_EVENT_CASE(opname)                                           \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_set_on_if_event(                                           \
            host,                                                              \
            CS2VM_HOST_REQUEST_##opname,                                       \
            request->u.opname.component_id,                                    \
            request->u.opname.script_id,                                       \
            request->u.opname.int_args,                                        \
            request->u.opname.int_arg_count,                                   \
            request->u.opname.str_arg_mask,                                    \
            request->u.opname.str_arg_count,                                   \
            request->u.opname.str_args)
#define RS_CS2_CC_EVENT_CASE(opname)                                           \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_set_on_cc_event(                                           \
            host,                                                              \
            vm,                                                                \
            CS2VM_HOST_REQUEST_##opname,                                       \
            request->u.opname.component_id,                                    \
            request->u.opname.script_id,                                       \
            request->u.opname.int_args,                                        \
            request->u.opname.int_arg_count,                                   \
            request->u.opname.str_arg_mask,                                    \
            request->u.opname.str_arg_count,                                   \
            request->u.opname.str_args)
#define RS_CS2_CC_TRANSMIT_CASE(opname)                                        \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        return exec_set_on_cc_transmit(                                        \
            host,                                                              \
            vm,                                                                \
            CS2VM_HOST_REQUEST_##opname,                                       \
            request->u.opname.component_id,                                    \
            request->u.opname.script_id,                                       \
            request->u.opname.trigger_ids,                                     \
            request->u.opname.trigger_count,                                   \
            request->u.opname.int_args,                                        \
            request->u.opname.int_arg_count,                                   \
            request->u.opname.str_arg_mask,                                    \
            request->u.opname.str_arg_count,                                   \
            request->u.opname.str_args)
#define RS_CS2_DRAG_PICKUP_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_drag_pickup(host, request->u.opname.component_id, request->u.opname.pickup_x, request->u.opname.pickup_y)
#define RS_CS2_WIDGET_INT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_int(host, vm, request, request->u.opname.component_id, request->u.opname.field, request->u.opname.value)
#define RS_CS2_WIDGET_MODEL_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_model(host, vm, request, request->u.opname.component_id, request->u.opname.model_id)
#define RS_CS2_WIDGET_MODEL_ANGLE_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_model_angle(host, vm, request, request->u.opname.component_id, request->u.opname.offset_x, request->u.opname.offset_y, request->u.opname.angle_x, request->u.opname.angle_y, request->u.opname.angle_z, request->u.opname.zoom)
#define RS_CS2_WIDGET_ARC_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_arc(host, vm, request, request->u.opname.component_id, request->u.opname.arc_start, request->u.opname.arc_end)
#define RS_CS2_WIDGET_MODEL_KIND_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        return exec_widget_set_model_kind(host, vm, request, request->u.opname.component_id, request->u.opname.model_kind, request->u.opname.model_id)
#define RS_CS2_WIDGET_MODEL_GET_CASE(opname, member)                           \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        node = rs_cs2_node(host, request->u.opname.component_id);              \
        return CS2VM2_PushInt(                                                 \
            vm, node >= 0 && UITree_CompType(tree, node) == UIELEM_RS_MODEL     \
                    ? UITree_CompRsModel(tree, node)->member                   \
                    : 0)
#define RS_CS2_WIDGET_MODEL_TRANSPARENT_GET_CASE(opname)                       \
    case CS2VM_HOST_REQUEST_##opname:                                          \
        node = rs_cs2_node(host, request->u.opname.component_id);              \
        return CS2VM2_PushInt(                                                 \
            vm, node >= 0 && UITree_CompType(tree, node) == UIELEM_RS_MODEL     \
                    ? (UITree_CompModelTransparent(tree, node) ? 1 : 0)        \
                    : 0)
#define RS_CS2_UNMODELED_INPUT_CASE(opname) \
    case CS2VM_HOST_REQUEST_##opname: \
        (void)request->u.opname.component_id; \
        return CS2VM_EXECNO_OK

    switch( request->kind )
    {
    case CS2VM_HOST_REQUEST_PUSH_VAR:
        return exec_vars_read_varp(host, vm, request->u.PUSH_VAR.varp_id);

    /* POP_VAR / POP_VARBIT — until 2026-08-02 both popped their value and
     * returned OK, so every client-side var write in the cache vanished.
     *
     * This is deliberately fixed here, in the VM's var seam, and not in any one
     * panel: the write is not a world-map feature. 510 of this cache's 9,433
     * clientscripts write a varbit and 77 write a varp; the world map's key
     * panel (script 1718 → varbit 5640) is simply the one that was measured.
     * A per-panel workaround would have had to be written 587 more times.
     *
     * Optimistic: the client's own copy moves now, the server's authoritative
     * copy (var_serv) does not — the reference does the same, and the server
     * re-asserts with VARP_SMALL/LARGE when it disagrees.
     *
     * A script write DOES feed the var-transmit ring, but only when the value
     * actually moved. The reference depends on this: the settings mute icon
     * (script 9255) writes %var3796 and then re-syncs only the icon itself
     * (script 9254) — the four slider bobbles are re-coloured by script 7101
     * hanging off var3796's transmit hook, and nothing else ever calls it on
     * that path. The drag handlers (9232/9238/9244/9250) call ~script9256
     * explicitly precisely because they are the case that does not rely on the
     * hook. Suppress the notification and the bobbles keep whatever colour they
     * were built with, which reads as "the sliders are stuck grey".
     *
     * The change gate is what keeps this non-recursive. An earlier attempt
     * wired the ring to the unconditional ChangeFn and had rev230's gameframe
     * rebuilding its popout strip every few frames: a hook that re-asserts the
     * var it watches re-triggered itself forever. VarPManager_SetVarpOptimistic
     * early-returns on an equal write, so a hook that writes the same value
     * back announces nothing and the cascade stops on its own. Only a genuine
     * new value re-dispatches. */
    case CS2VM_HOST_REQUEST_POP_VAR:
        rs_cs2_settings_record_mirror(
            host, vm, RS_CS2_SETTINGS_MIRROR_VARP, request->u.POP_VAR.varp_id,
            request->u.POP_VAR.value);
        RS_CS2Host_ScriptWriteVarp(
            host, request->u.POP_VAR.varp_id, request->u.POP_VAR.value);
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_PUSH_VARBIT:
        return exec_vars_read_varbit(host, vm, request->u.PUSH_VARBIT.varbit_id);

    case CS2VM_HOST_REQUEST_POP_VARBIT:
        rs_cs2_settings_record_action(
            host, vm, request->u.POP_VARBIT.varbit_id,
            request->u.POP_VARBIT.value);
        rs_cs2_settings_record_mirror(
            host, vm, RS_CS2_SETTINGS_MIRROR_VARBIT, request->u.POP_VARBIT.varbit_id,
            request->u.POP_VARBIT.value);
        rs_cs2_settings_apply_client_layout(
            host, vm, request->u.POP_VARBIT.varbit_id,
            request->u.POP_VARBIT.value);
        rs_cs2_settings_apply_cargo_privacy(
            host, vm, request->u.POP_VARBIT.varbit_id,
            request->u.POP_VARBIT.value);
        RS_CS2Host_ScriptWriteVarbit(
            host, request->u.POP_VARBIT.varbit_id, request->u.POP_VARBIT.value);
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_GOSUB_WITH_PARAMS:
        return exec_push_script(
            host, vm, request, request->u.GOSUB_WITH_PARAMS.script_id);

    case CS2VM_HOST_REQUEST_PUSH_VARC_INT:
    {
        int id = request->u.PUSH_VARC_INT.varc_id;
        int value = host->varcs ? VarCManager_GetInt(host->varcs, id) : -1;
        return CS2VM2_PushInt(vm, value);
    }

    case CS2VM_HOST_REQUEST_POP_VARC_INT:
    {
        int id = request->u.POP_VARC_INT.varc_id;
        /*
         * A varc write notifies nothing, and that is the reference's design
         * rather than a gap here.
         *
         * This used to claim the manager fires `RS_CS2Host_NotifyVarChanged` on
         * a real change. It does not — nothing calls
         * `VarCManager_SetChangeCallback` outside its own unit test — and the
         * claim is worth correcting rather than deleting, because it reads as a
         * varc-driven transmit channel that a reader will then go looking for.
         *
         * There is no such channel at this revision. A rev-239 widget record
         * carries exactly three transmit hooks and three trigger arrays — varp,
         * inv, stat (deob `class308`: 18 `method7268` hook reads then
         * `field4024`/`field4041`/`field4137`) — and the CS2 setters stop at
         * 1407/1414/1415 with no varc opcode between them. The client's
         * changed-id ring (`class414`) is fed only from the VARP_SMALL /
         * VARP_LARGE handlers, so a varc never reaches a widget hook at all: a
         * script that writes a varc repaints whatever depends on it itself.
         *
         * `onVarcTransmit` exists only in the older IF3 layout — rscache reads
         * it in `decode_if3_rs2`, gated on `rev_is_643` — so it is a rev-643
         * question, not a 239 one. See app.c's `app_varp_server_update` header
         * for why feeding script-side writes into the ring is also wrong.
         */
        if( host->varcs )
            VarCManager_SetInt(host->varcs, id, request->u.POP_VARC_INT.value);
        return CS2VM_EXECNO_OK;
    }

    /* The long arms (rev-241 deob: 51/52 class94.method3541 / method3575,
     * 64/65 the field4355 long varps). A varp long write moves the client copy
     * only, like POP_VAR, and feeds the transmit ring on a real change. */
    case CS2VM_HOST_REQUEST_PUSH_VARC_LONG:
        return CS2VM2_PushLong(
            vm,
            host->varcs ? VarCManager_GetLong(host->varcs, request->u.PUSH_VARC_LONG.varc_id) : -1);
    case CS2VM_HOST_REQUEST_POP_VARC_LONG:
        if( host->varcs )
            VarCManager_SetLong(
                host->varcs, request->u.POP_VARC_LONG.varc_id, request->u.POP_VARC_LONG.value);
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_PUSH_VAR_LONG:
        return CS2VM2_PushLong(
            vm,
            VarPManager_GetVarpLong(rs_cs2_varps(host), request->u.PUSH_VAR_LONG.varp_id));
    case CS2VM_HOST_REQUEST_POP_VAR_LONG:
        RS_CS2Host_ScriptWriteVarpLong(
            host, request->u.POP_VAR_LONG.varp_id, request->u.POP_VAR_LONG.value);
        return CS2VM_EXECNO_OK;

        RS_CS2_VARC_STRING_READ_CASE(PUSH_VARC_STRING_OLD)

        RS_CS2_VARC_STRING_WRITE_CASE(POP_VARC_STRING_OLD);

        RS_CS2_VARC_STRING_READ_CASE(PUSH_VARC_STRING)

        RS_CS2_VARC_STRING_WRITE_CASE(POP_VARC_STRING);

        RS_CS2_CREATE_CASE(CC_CREATE);

    case CS2VM_HOST_REQUEST_CC_DELETE:
    {
        /* One child, not a parent's whole list. `UITree_CcDelete` frees the
         * node and its subtree and leaves the parent's remaining children in
         * place — the sub-ids of the survivors do not shift, which is what a
         * script deleting row 3 of a list expects. */
        int32_t idx = UITree_FindByComponentId(tree, request->u.CC_DELETE.component_id);
        if( idx >= 0 )
            UITree_CcDelete(tree, idx);
        return CS2VM_EXECNO_OK;
    }

    case CS2VM_HOST_REQUEST_CC_DELETEALL:
    {
        int32_t parent_idx =
            UITree_FindByComponentId(tree, request->u.CC_DELETEALL.component_id);
        if( parent_idx >= 0 )
            UITree_CcDeleteAll(tree, parent_idx);
        return CS2VM_EXECNO_OK;
    }

        RS_CS2_OVERLAY_CASE(CC_CREATE_ENTITYOVERLAY);

        RS_CS2_OVERLAY_CASE(CC_DELETEALL_ENTITYOVERLAY);

    case CS2VM_HOST_REQUEST_CC_COPY:
        return exec_cc_copy(
            host,
            vm,
            request,
            request->u.CC_COPY.parent_id,
            request->u.CC_COPY.src_sub_id,
            request->u.CC_COPY.dst_sub_id,
            request->u.CC_COPY.dot_operand);

        RS_CS2_CREATE_CASE(CC_CREATE_CHILD);

        RS_CS2_CREATE_CASE(CC_CREATE_SIBLING);

        RS_CS2_CC_FIND_CASE(CC_FIND);

    case CS2VM_HOST_REQUEST_IF_FIND:
        return exec_if_find(
            host,
            vm,
            request,
            request->u.IF_FIND.component_id,
            request->u.IF_FIND.dot_operand);

        RS_CS2_OVERLAY_CASE(IF_FIND_ENTITYOVERLAY);

        RS_CS2_OVERLAY_CASE(CC_FIND_ENTITYOVERLAY);

    case CS2VM_HOST_REQUEST_CC_FIND_PARENT:
        return exec_cc_find_relative(
            host, vm, request->kind, request->u.CC_FIND_PARENT.component_id,
            request->u.CC_FIND_PARENT.dot_operand);

    case CS2VM_HOST_REQUEST_CC_FIND_LAYER:
        return exec_cc_find_relative(
            host, vm, request->kind, request->u.CC_FIND_LAYER.component_id,
            request->u.CC_FIND_LAYER.dot_operand);

    case CS2VM_HOST_REQUEST_CC_FIND_NEXT_SIBLING:
        return exec_cc_find_relative(
            host, vm, request->kind, request->u.CC_FIND_NEXT_SIBLING.component_id,
            request->u.CC_FIND_NEXT_SIBLING.dot_operand);

        RS_CS2_IF_CHILDREN_CASE(IF_QUERY);

    case CS2VM_HOST_REQUEST_CC_QUERY:
        return exec_children_find(
            host,
            vm,
            request,
            request->u.CC_QUERY.parent_id,
            request->u.CC_QUERY.start_index);

        RS_CS2_CC_FIND_CASE(IF_QUERY_NEXT);
    /* The friends-chat and clan commands (rs_cs2_social_ops.c). */
    case CS2VM_HOST_REQUEST_FRIEND_SETRANK:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATDISPLAYNAME:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATCOUNT:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATUSERNAME:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATUSERWORLD:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATUSERRANK:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATMINKICK:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_KICKUSER:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATRANK:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_JOINCHAT:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_LEAVECHAT:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_ISSELF:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_GETCHATOWNERNAME:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_ISFRIEND:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_ISIGNORE:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_RESET:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_LEGACY:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_NAME:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_WORLD:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_LASTWORLDCHANGE:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_ONLINE_STATUS:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_ONLINE_NAME:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_ONLINE_LASTWORLDCHANGE:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_ONLINE_WORLD:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_OWNWORLD_NAME:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_OWNWORLD_WORLD:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_APPLY:
    case CS2VM_HOST_REQUEST_FRIENDLIST_SORT_RANK:
    case CS2VM_HOST_REQUEST_FRIENDSCHAT_SORT_RANK:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_FIND_LISTENED:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_FIND_AFFINED:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETCLANNAME:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETALLOWUNAFFINED:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETRANKTALK:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETRANKKICK:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETRANKLOOTSHARE:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETCOINSHARE:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDCOUNT:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDDISPLAYNAME:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDRANK:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETBANNEDCOUNT:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETBANNEDDISPLAYNAME:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDEXTRAINFO:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETCURRENTOWNER_SLOT:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETREPLACEMENTOWNER_SLOT:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDSLOT:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETSORTEDAFFINEDSLOT:
    case CS2VM_HOST_REQUEST_AFFINEDCLANSETTINGS_ADDBANNED_FROMCHANNEL:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDJOINRUNEDAY:
    case CS2VM_HOST_REQUEST_AFFINEDCLANSETTINGS_SETMUTED_FROMCHANNEL:
    case CS2VM_HOST_REQUEST_ACTIVECLANSETTINGS_GETAFFINEDMUTED:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_FIND_LISTENED:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_FIND_AFFINED:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETCLANNAME:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETRANKKICK:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETRANKTALK:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETUSERCOUNT:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETUSERDISPLAYNAME:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETUSERRANK:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETUSERWORLD:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_KICKUSER:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETUSERSLOT:
    case CS2VM_HOST_REQUEST_ACTIVECLANCHANNEL_GETSORTEDUSERSLOT:
    case CS2VM_HOST_REQUEST_CLANPROFILE_FIND:
        return RS_CS2Host_ExecSocialOp(host, vm, (struct CS2VM_HostSignatureArgs const*)&request->u);
    case CS2VM_HOST_REQUEST_STOCKMARKET_GETOFFERTYPE:
    case CS2VM_HOST_REQUEST_STOCKMARKET_GETOFFERITEM:
    case CS2VM_HOST_REQUEST_STOCKMARKET_GETOFFERPRICE:
    case CS2VM_HOST_REQUEST_STOCKMARKET_GETOFFERCOUNT:
    case CS2VM_HOST_REQUEST_STOCKMARKET_GETOFFERCOMPLETEDCOUNT:
    case CS2VM_HOST_REQUEST_STOCKMARKET_GETOFFERCOMPLETEDGOLD:
    case CS2VM_HOST_REQUEST_STOCKMARKET_ISOFFEREMPTY:
    case CS2VM_HOST_REQUEST_STOCKMARKET_ISOFFERSTABLE:
    case CS2VM_HOST_REQUEST_STOCKMARKET_ISOFFERFINISHED:
    case CS2VM_HOST_REQUEST_STOCKMARKET_ISOFFERADDING:
    case CS2VM_HOST_REQUEST_TRADINGPOST_SORTBY_NAME:
    case CS2VM_HOST_REQUEST_TRADINGPOST_SORTBY_PRICE:
    case CS2VM_HOST_REQUEST_TRADINGPOST_SORTFILTERBY_WORLD:
    case CS2VM_HOST_REQUEST_TRADINGPOST_SORTBY_AGE:
    case CS2VM_HOST_REQUEST_TRADINGPOST_SORTBY_COUNT:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETTOTALOFFERS:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERWORLD:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERNAME:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERPREVIOUSNAME:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERAGE:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERCOUNT:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERPRICE:
    case CS2VM_HOST_REQUEST_TRADINGPOST_GETOFFERITEM:
        return RS_CS2Host_ExecMarketOp(host, vm, (struct CS2VM_HostSignatureArgs const*)&request->u);
    case CS2VM_HOST_REQUEST_STOCKMARKET_SELLABLE:
    case CS2VM_HOST_REQUEST_STOCKMARKET_BUYABLE:
        return exec_stockmarket_obj_flag(host, vm, request);
    case CS2VM_HOST_REQUEST_STOCKMARKET_VALUE:
        return exec_stockmarket_value(host, vm);
    case CS2VM_HOST_REQUEST_PUSH_VARCLANSETTING:
        return RS_CS2Host_PushVarClanSetting(host, vm, request->u.PUSH_VARCLANSETTING.setting_id);
    case CS2VM_HOST_REQUEST_PUSH_VARCLAN:
        return RS_CS2Host_PushVarClan(host, vm, request->u.PUSH_VARCLAN.var_id);

    /* The client-state commands (rs_cs2_client_ops.c). */
    case CS2VM_HOST_REQUEST_MES_TYPED:
    case CS2VM_HOST_REQUEST_RESUME_NAMEDIALOG:
    case CS2VM_HOST_REQUEST_RESUME_STRINGDIALOG:
    case CS2VM_HOST_REQUEST_OPPLAYER:
    case CS2VM_HOST_REQUEST_SETMOUSECAM:
    case CS2VM_HOST_REQUEST_OPENURL:
    case CS2VM_HOST_REQUEST_RESUME_COUNTDIALOG_LONG:
    case CS2VM_HOST_REQUEST_RESUME_OBJDIALOG:
    case CS2VM_HOST_REQUEST_BUG_REPORT:
    case CS2VM_HOST_REQUEST_SETSHOWMOUSEOVERTEXT:
    case CS2VM_HOST_REQUEST_RENDERSELF:
    case CS2VM_HOST_REQUEST_SETDRAWPLAYERNAMES_FRIENDS:
    case CS2VM_HOST_REQUEST_SETDRAWPLAYERNAMES_CLANMATES:
    case CS2VM_HOST_REQUEST_SETDRAWPLAYERNAMES_OTHERS:
    case CS2VM_HOST_REQUEST_SETDRAWPLAYERNAMES_SELF:
    case CS2VM_HOST_REQUEST_RESETDRAWPLAYERNAMES:
    case CS2VM_HOST_REQUEST_SETSHOWMOUSECROSS:
    case CS2VM_HOST_REQUEST_SETFEEDBACKSHOWPOPUPTEXT:
    case CS2VM_HOST_REQUEST_SETSHOWLOADINGMESSAGES:
    case CS2VM_HOST_REQUEST_SETSIMULATEDSHIFTACTIVE:
    case CS2VM_HOST_REQUEST_GETSIMULATEDSHIFTACTIVE:
    case CS2VM_HOST_REQUEST_MINIMENU_SETADDMODE:
    case CS2VM_HOST_REQUEST_MINIMENU_SETBLOCKMODE:
    case CS2VM_HOST_REQUEST_MINIMENU_SETPRIORITYMODE:
    case CS2VM_HOST_REQUEST_SETFREECAMSPEED:
    case CS2VM_HOST_REQUEST_SETHIDEUSERNAME:
    case CS2VM_HOST_REQUEST_GETHIDEUSERNAME:
    case CS2VM_HOST_REQUEST_SETREMEMBERUSERNAME:
    case CS2VM_HOST_REQUEST_GETREMEMBERUSERNAME:
    case CS2VM_HOST_REQUEST_SETTITLESCREENSOUND:
    case CS2VM_HOST_REQUEST_GETTITLESCREENSOUND:
    case CS2VM_HOST_REQUEST_GETTERMSANDPRIVACY:
    case CS2VM_HOST_REQUEST_ELIGIBLEFORFREETRIAL:
    case CS2VM_HOST_REQUEST_ELIGIBLEFORINTRODUCTORYPRICE:
    case CS2VM_HOST_REQUEST_GETPUCHASEHISTORYSTATUS:
    case CS2VM_HOST_REQUEST_GETLOADINGPROGRESS:
    case CS2VM_HOST_REQUEST_GETPRELOADPROGRESS:
    case CS2VM_HOST_REQUEST_SHOP_PURCHASEITEMSTATUS:
    case CS2VM_HOST_REQUEST_SHOP_REQUESTDATASTATUS:
    case CS2VM_HOST_REQUEST_SHOP_GETCATEGORYCOUNT:
    case CS2VM_HOST_REQUEST_SHOP_GETCATEGORYID:
    case CS2VM_HOST_REQUEST_SHOP_GETINDEXFORCATEGORYID:
    case CS2VM_HOST_REQUEST_SHOP_GETINDEXFORCATEGORYNAME:
    case CS2VM_HOST_REQUEST_SHOP_GETCATEGORYDESCRIPTION:
    case CS2VM_HOST_REQUEST_SHOP_GETPRODUCTCOUNT:
    case CS2VM_HOST_REQUEST_SHOP_ISPRODUCTAVAILABLE:
    case CS2VM_HOST_REQUEST_SHOP_ISPRODUCTRECOMMENDED:
    case CS2VM_HOST_REQUEST_SHOP_GETPRODUCTDETAILS:
    case CS2VM_HOST_REQUEST_NOTIFICATIONS_GETENABLED:
    case CS2VM_HOST_REQUEST_SETBRIGHTNESS:
    case CS2VM_HOST_REQUEST_GETBRIGHTNESS:
    case CS2VM_HOST_REQUEST_GETANTIDRAG:
    case CS2VM_HOST_REQUEST_SETDRAWDISTANCE:
    case CS2VM_HOST_REQUEST_GETDRAWDISTANCE:
    case CS2VM_HOST_REQUEST_UNKNOWN_COMMAND_3187:
    case CS2VM_HOST_REQUEST_UNKNOWN_COMMAND_3188:
    case CS2VM_HOST_REQUEST_DEVICEOPTION_EXISTS:
    case CS2VM_HOST_REQUEST_GAMEOPTION_EXISTS:
    case CS2VM_HOST_REQUEST_GAMEOPTION_GETRANGE:
    case CS2VM_HOST_REQUEST_RT7_SETENABLED:
    case CS2VM_HOST_REQUEST_RT7_SD:
    case CS2VM_HOST_REQUEST_RT7_HD:
    case CS2VM_HOST_REQUEST_RT7_GETENABLED:
    case CS2VM_HOST_REQUEST_TRANSLATIONS_SET:
    case CS2VM_HOST_REQUEST_TRANSLATIONS_CLEAR:
    case CS2VM_HOST_REQUEST_REBOOTTIMER:
    case CS2VM_HOST_REQUEST_OBJ_ISUNLOCKED:
    case CS2VM_HOST_REQUEST_OBJ_UNLOCKCOUNT:
    case CS2VM_HOST_REQUEST_PLAYERMOD:
    case CS2VM_HOST_REQUEST_WORLDFLAGS:
    case CS2VM_HOST_REQUEST_IDLETIMER_GET:
    case CS2VM_HOST_REQUEST_IDLETIMER_RESET:
    case CS2VM_HOST_REQUEST_RUNENERGY:
    case CS2VM_HOST_REQUEST_STAT_UNKNOWN:
    case CS2VM_HOST_REQUEST_UNKNOWN_COMMAND_3333:
    case CS2VM_HOST_REQUEST_REBOOTMESSAGE:
    case CS2VM_HOST_REQUEST_WEC_NAME:
    case CS2VM_HOST_REQUEST_STEAM_SETACHIEVEMENT:
    case CS2VM_HOST_REQUEST_STEAM_SETSTAT:
    case CS2VM_HOST_REQUEST_STEAM_STORESTATS:
    case CS2VM_HOST_REQUEST_CHAT_SENDABUSEREPORT:
    case CS2VM_HOST_REQUEST_FEDERATED_LOGIN:
    case CS2VM_HOST_REQUEST_FEDERATED_LOGIN_STATE:
    case CS2VM_HOST_REQUEST_FEDERATED_SHOP:
    case CS2VM_HOST_REQUEST_SIDEBAR_SETWIDTH:
    case CS2VM_HOST_REQUEST_SIDEBAR_CLEARWIDTH:
    case CS2VM_HOST_REQUEST_SETFOLLOWEROPSLOWPRIORITY:
    case CS2VM_HOST_REQUEST_PLATFORMTYPE:
    case CS2VM_HOST_REQUEST_CLIENT_VERSION:
        return RS_CS2Host_ExecClientOp(host, vm, (struct CS2VM_HostSignatureArgs const*)&request->u);

    /* The group commands. Their own run of labels, AFTER the list above: a
     * `return` set down inside that list takes every label over it with it
     * (2026-11-08 to 11-09: mes_typed through translations_clear, 66 commands,
     * answered as group_getvar -- under NDEBUG a stray int pushed and nothing
     * done, so the `@key@` table stayed empty and chat printed
     * "@mes_hl_red@Dream"). */
    case CS2VM_HOST_REQUEST_GROUP_CHECK:
    case CS2VM_HOST_REQUEST_GROUP_GET:
    case CS2VM_HOST_REQUEST_GROUP_GETINDEX:
    case CS2VM_HOST_REQUEST_GROUP_GETVAR:
    case CS2VM_HOST_REQUEST_GROUP_GETVAR_SCOPED:
        return RS_CS2Host_ExecGroupOp(host, vm, request);

    case CS2VM_HOST_REQUEST_SETFEEDBACKSPRITE:
        return exec_set_feedback_sprite(host, vm, request);

    case CS2VM_HOST_REQUEST_IF_QUERY_REFINE:
        return exec_if_query_refine(host, vm, request);

    case CS2VM_HOST_REQUEST_CC_FIND_PARAM:
        return exec_cc_find_param(host, vm, request);

        RS_CS2_SET_POSITION_CASE(CC_SETPOSITION);

        RS_CS2_SET_SIZE_CASE(CC_SETSIZE);

    /* ---- IF / CC mutators ---- */
        RS_CS2_SET_HIDE_CASE(CC_SETHIDE);

        RS_CS2_WIDGET_INT_CASE(_1004);

    case CS2VM_HOST_REQUEST_CC_SETNOCLICKTHROUGH:
        (void)UITree_SetNativeIntAt(tree,
            rs_cs2_find_node(host, request->u.CC_SETNOCLICKTHROUGH.component_id),
            UITREE_NATIVE_NO_CLICK_THROUGH, request->u.CC_SETNOCLICKTHROUGH.enabled);
        return CS2VM_EXECNO_OK;

        RS_CS2_WIDGET_INT_CASE(CC_SETNOSCROLLTHROUGH);

        RS_CS2_SET_SCROLL_POS_CASE(CC_SETSCROLLPOS);

        RS_CS2_SET_COLOUR_CASE(CC_SETCOLOUR);

        RS_CS2_SET_FILL_CASE(CC_SETFILL);

        RS_CS2_SET_TRANS_CASE(CC_SETTRANS);

        RS_CS2_WIDGET_INT_CASE(CC_SETLINEWID);

        RS_CS2_SET_GRAPHIC_CASE(CC_SETGRAPHIC);

        RS_CS2_WIDGET_INT_CASE(CC_SET2DANGLE);

        RS_CS2_SET_TILING_CASE(CC_SETTILING);

        RS_CS2_WIDGET_MODEL_CASE(CC_SETMODEL);

        RS_CS2_WIDGET_MODEL_ANGLE_CASE(CC_SETMODELANGLE);

        RS_CS2_WIDGET_INT_CASE(CC_SETMODELANIM);

        RS_CS2_WIDGET_INT_CASE(CC_SETMODELORTHOG);

        RS_CS2_SET_TEXT_CASE(CC_SETTEXT);

        RS_CS2_SET_TEXT_FONT_CASE(CC_SETTEXTFONT);

        RS_CS2_SET_TEXT_ALIGN_CASE(CC_SETTEXTALIGN);

        RS_CS2_SET_TEXT_SHADOW_CASE(CC_SETTEXTSHADOW);

    case CS2VM_HOST_REQUEST_CC_SETOUTLINE:
        (void)UITree_ApplyGraphicOutline(
            tree, request->u.CC_SETOUTLINE.component_id, request->u.CC_SETOUTLINE.outline);
        return CS2VM_EXECNO_OK;

        RS_CS2_SET_GRAPHIC_SHADOW_CASE(CC_SETGRAPHICSHADOW);

        RS_CS2_WIDGET_INT_CASE(CC_SETVFLIP);

        RS_CS2_WIDGET_INT_CASE(CC_SETHFLIP);

        RS_CS2_SET_SCROLL_SIZE_CASE(CC_SETSCROLLSIZE);

    /* Last write wins within a tick — a double-fire of the continue listener
     * would otherwise queue two resumes for one pause. */
        RS_CS2_RESUME_PAUSE_CASE(CC_RESUME_PAUSEBUTTON);

        RS_CS2_SET_GRAPHIC2_CASE(CC_SETCLICKMASK);

        RS_CS2_WIDGET_INT_CASE(CC_SETBLENDCOLOUR);

        RS_CS2_WIDGET_INT_CASE(CC_SETBLENDTRANS);

        RS_CS2_WIDGET_INT_CASE(CC_SETBLENDMODE);

        RS_CS2_WIDGET_INT_CASE(CC_SETLINEDIRECTION);

        RS_CS2_WIDGET_INT_CASE(CC_SETMODELTRANSPARENT);

        RS_CS2_WIDGET_ARC_CASE(CC_SETARC);

    /* Input widget fields are not represented by UITree yet. */
        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETSELECTCOLOUR);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETSELECTBGCOLOUR);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETPLACEHOLDERTEXT);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETPLACEHOLDERTEXTCOLOUR);

    /* The one input field with a behaviour behind it: the typing cap. Every
     * type-12 field in the cache sets it from its own width
     * (`cc_input_setlinewrappingwidth(cc_getwidth - 2)`), and a keystroke that
     * would push the line past it is refused -- which is what stops a name from
     * running out of the search box. The rest of this group is presentation
     * this client does not model: selection colours (no selection), cursor
     * colour/size/offset (the caret is drawn as a glyph after the text), submit
     * and accept modes, and the char filter. */
    case CS2VM_HOST_REQUEST_CC_INPUT_SETLINEWRAPPINGWIDTH:
        (void)UITree_SetNativeIntAt(tree,
            rs_cs2_find_node(host, request->u.CC_INPUT_SETLINEWRAPPINGWIDTH.component_id),
            UITREE_NATIVE_INPUT_WRAP_WIDTH, request->u.CC_INPUT_SETLINEWRAPPINGWIDTH.value);
        return CS2VM_EXECNO_OK;

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETLINECOUNTLIMIT);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETLINEWIDTHLIMIT);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETFOCUS);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETFOCUSABLE);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETSELECTION);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETCARET);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETWRAPMODE);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETSUBMITMODE);

        RS_CS2_UNMODELED_INPUT_CASE(CC_INPUT_SETACCEPTMODE);

        RS_CS2_CC_SET_OBJECT_CASE(CC_SETOBJECT);

        RS_CS2_WIDGET_MODEL_KIND_CASE(CC_SETNPCHEAD);
        RS_CS2_WIDGET_MODEL_KIND_CASE(CC_SETLOCMODEL);

        RS_CS2_WIDGET_MODEL_KIND_CASE(CC_SETPLAYERHEAD_SELF);

        RS_CS2_WIDGET_MODEL_KIND_CASE(_1203);

        RS_CS2_WIDGET_MODEL_KIND_CASE(_1204);

        RS_CS2_CC_SET_OBJECT_CASE(CC_SETOBJECT_NONUM);

        RS_CS2_CC_SET_OBJECT_CASE(CC_SETOBJECT_ALWAYSNUM);

        RS_CS2_SET_OP_CASE(CC_SETOP);

        RS_CS2_SET_DRAGGABLE_CASE(CC_SETDRAGGABLE);

        RS_CS2_SET_DRAG_BEHAVIOR_CASE(CC_SETDRAGRENDERBEHAVIOUR);

    case CS2VM_HOST_REQUEST_CC_SETDRAGDEADZONE:
        (void)UITree_SetNativeIntAt(tree,
            rs_cs2_find_node(host, request->u.CC_SETDRAGDEADZONE.component_id),
            UITREE_NATIVE_DRAG_DEAD_ZONE, request->u.CC_SETDRAGDEADZONE.zone);
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_CC_SETDRAGDEADTIME:
        (void)UITree_SetNativeIntAt(tree,
            rs_cs2_find_node(host, request->u.CC_SETDRAGDEADTIME.component_id),
            UITREE_NATIVE_DRAG_DEAD_TIME, request->u.CC_SETDRAGDEADTIME.time);
        return CS2VM_EXECNO_OK;

        RS_CS2_SET_OP_BASE_CASE(CC_SETOPBASE);

        RS_CS2_SET_TARGET_VERB_CASE(CC_SETTARGETVERB);

        RS_CS2_CLEAR_OPS_CASE(CC_CLEAROPS);

        RS_CS2_WIDGET_INT_CASE(CC_SETALWAYSLEFTCLICK);

    case CS2VM_HOST_REQUEST_CC_CLEARSUBOPS:
        (void)UITree_ClearOpSubmenu(
            tree,
            request->u.CC_CLEARSUBOPS.component_id,
            request->u.CC_CLEARSUBOPS.op_index);
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_IF_CLEARSUBOPS:
        (void)UITree_ClearOpSubmenu(
            tree,
            request->u.IF_CLEARSUBOPS.component_id,
            request->u.IF_CLEARSUBOPS.op_index);
        return CS2VM_EXECNO_OK;

        RS_CS2_SET_OP_SUBMENU_CASE(CC_SETSUBOP);

        RS_CS2_SET_TARGET_PRIORITY_CASE(CC_SETOPPRIORITY);

        RS_CS2_SET_OP_KEY_CASE(CC_SETOPKEY);

        RS_CS2_SET_OP_KEY_CASE(CC_SETOPTKEY);

        RS_CS2_SET_OP_KEY_RATE_CASE(CC_SETOPKEYRATE);

        RS_CS2_SET_OP_KEY_RATE_CASE(CC_SETOPTKEYRATE);

        RS_CS2_SET_OP_KEY_RATE_CASE(CC_SETOPKEYIGNOREHELD);

        RS_CS2_SET_OP_KEY_RATE_CASE(CC_SETOPTKEYIGNOREHELD);

        RS_CS2_CC_EVENT_CASE(CC_SETONCLICK);

        RS_CS2_CC_EVENT_CASE(CC_SETONHOLD);

        RS_CS2_CC_EVENT_CASE(CC_SETONRELEASE);

        RS_CS2_CC_EVENT_CASE(CC_SETONMOUSEOVER);

        RS_CS2_CC_EVENT_CASE(CC_SETONMOUSELEAVE);

        RS_CS2_CC_EVENT_CASE(CC_SETONDRAG);

        RS_CS2_CC_EVENT_CASE(CC_SETONTARGETLEAVE);

        RS_CS2_CC_TRANSMIT_CASE(CC_SETONVARTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONTIMER);

        RS_CS2_CC_EVENT_CASE(CC_SETONOP);

        RS_CS2_CC_EVENT_CASE(CC_SETONDRAGCOMPLETE);

        RS_CS2_CC_EVENT_CASE(CC_SETONCLICKREPEAT);

        RS_CS2_CC_EVENT_CASE(CC_SETONMOUSEREPEAT);

        RS_CS2_CC_TRANSMIT_CASE(CC_SETONINVTRANSMIT);

        RS_CS2_CC_TRANSMIT_CASE(CC_SETONSTATTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONTARGETENTER);

        RS_CS2_CC_EVENT_CASE(CC_SETONSCROLLWHEEL);

        RS_CS2_CC_EVENT_CASE(CC_SETONCHATTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONKEY);

        RS_CS2_CC_EVENT_CASE(CC_SETONFRIENDTRANSMIT);

    /* Parsed exactly; UITree does not expose these event sources yet. */
        RS_CS2_CC_EVENT_CASE(CC_SETONCLANTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONACTIVEOFFERSTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONMISCTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONDIALOGABORT);

        RS_CS2_CC_EVENT_CASE(CC_SETONSUBCHANGE);

        RS_CS2_CC_EVENT_CASE(CC_SETONSTOCKTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONRESIZE);

        RS_CS2_CC_EVENT_CASE(CC_SETONCLANSETTINGSTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONCLANCHANNELTRANSMIT);

        RS_CS2_CC_EVENT_CASE(CC_SETONKEYDOWN);

        RS_CS2_CC_EVENT_CASE(CC_SETONKEYUP);

        RS_CS2_UNMODELED_EVENT_CASE(CC_SETONMAPPOST);

        RS_CS2_CC_EVENT_CASE(CC_INPUT_SETONFOCUSCHANGED);

    /* Nothing in cache.osrs239 registers an abort handler, so there is no slot
     * for it to land in -- see `on_input_submit` in ui/uitree_hook.h. */
        RS_CS2_UNMODELED_EVENT_CASE(CC_INPUT_SETONSELECT);

        RS_CS2_CC_EVENT_CASE(CC_INPUT_SETONSUBMIT);
        /* No hook slot: a CRM view never loads here, so its on-updated hook
         * has no event to fire on (cs2vm2.c, component-appearance). */
        RS_CS2_CC_EVENT_CASE(CC_CRMVIEW_SETONUPDATED);

        RS_CS2_CC_EVENT_CASE(CC_INPUT_SETONCHANGE);

    case CS2VM_HOST_REQUEST_CC_GETX:
        return CS2VM2_PushInt(
            vm, UITree_GetRelativeX(tree, request->u.CC_GETX.component_id));

    case CS2VM_HOST_REQUEST_CC_GETY:
        return CS2VM2_PushInt(
            vm, UITree_GetRelativeY(tree, request->u.CC_GETY.component_id));

    case CS2VM_HOST_REQUEST_CC_GETWIDTH:
        return CS2VM2_PushInt(
            vm, UITree_GetLayoutWidth(tree, request->u.CC_GETWIDTH.component_id));

    case CS2VM_HOST_REQUEST_CC_GETHEIGHT:
        return CS2VM2_PushInt(
            vm, UITree_GetLayoutHeight(tree, request->u.CC_GETHEIGHT.component_id));

    case CS2VM_HOST_REQUEST_CC_GETHIDE:
        node = rs_cs2_node(host, request->u.CC_GETHIDE.component_id);
        return CS2VM2_PushInt(vm, (node >= 0) && UITree_CompHide(tree, node) ? 1 : 0);

    case CS2VM_HOST_REQUEST_CC_GETLAYER:
        return CS2VM2_PushInt(
            vm,
            rs_cs2_declared_layer_component_id(
                tree, request->u.CC_GETLAYER.component_id));

    case CS2VM_HOST_REQUEST_CC_INPUT_GETFOCUS:
        return CS2VM2_PushInt(
            vm,
            UITree_InputFocusId(tree) ==
                        request->u.CC_INPUT_GETFOCUS.component_id
                ? 1
                : 0);

    case CS2VM_HOST_REQUEST_IF_INPUT_GETFOCUS:
        return CS2VM2_PushInt(
            vm,
            UITree_InputFocusId(tree) ==
                        request->u.IF_INPUT_GETFOCUS.component_id
                ? 1
                : 0);

    case CS2VM_HOST_REQUEST_CC_GETPARENTLAYER:
        return CS2VM2_PushInt(
            vm, rs_cs2_parent_layer_component_id(tree, request->u.CC_GETPARENTLAYER.component_id));

    case CS2VM_HOST_REQUEST_IF_GETPARENTLAYER:
        return CS2VM2_PushInt(
            vm, rs_cs2_parent_layer_component_id(tree, request->u.IF_GETPARENTLAYER.component_id));

    case CS2VM_HOST_REQUEST_CC_GETSCROLLX:
        node = rs_cs2_node(host, request->u.CC_GETSCROLLX.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompScrollX(tree, node) : 0);

    case CS2VM_HOST_REQUEST_CC_GETSCROLLY:
        node = rs_cs2_node(host, request->u.CC_GETSCROLLY.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompScrollY(tree, node) : 0);

    case CS2VM_HOST_REQUEST_CC_GETTEXT:
    {
        char buf[512];
        buf[0] = '\0';
        rs_cs2_get_text(tree, request->u.CC_GETTEXT.component_id, buf, (int)sizeof(buf));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, buf));
    }

    case CS2VM_HOST_REQUEST_CC_GETSCROLLWIDTH:
        node = rs_cs2_node(host, request->u.CC_GETSCROLLWIDTH.component_id);
        return CS2VM2_PushInt(
            vm, (node >= 0 && UITree_CompType(tree, node) == UIELEM_RS_LAYER) ? UITree_CompRsLayer(tree, node)->scroll_width : 0);

    case CS2VM_HOST_REQUEST_CC_GETSCROLLHEIGHT:
        node = rs_cs2_node(host, request->u.CC_GETSCROLLHEIGHT.component_id);
        return CS2VM2_PushInt(
            vm, (node >= 0 && UITree_CompType(tree, node) == UIELEM_RS_LAYER) ? UITree_CompRsLayer(tree, node)->scroll_height : 0);

        RS_CS2_WIDGET_MODEL_GET_CASE(CC_GETMODELZOOM, zoom);

        RS_CS2_WIDGET_MODEL_GET_CASE(CC_GETMODELANGLE_X, xan);

        RS_CS2_WIDGET_MODEL_GET_CASE(CC_GETMODELANGLE_Z, zan);

        RS_CS2_WIDGET_MODEL_GET_CASE(CC_GETMODELANGLE_Y, yan);

    case CS2VM_HOST_REQUEST_CC_GETTRANS:
        node = rs_cs2_node(host, request->u.CC_GETTRANS.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompTrans(tree, node) : 0);

    case CS2VM_HOST_REQUEST_CC_GETBLENDTRANS:
        node = rs_cs2_node(host, request->u.CC_GETBLENDTRANS.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompTransBot(tree, node) : 0);

    case CS2VM_HOST_REQUEST_CC_GETCOLOUR:
        node = rs_cs2_node(host, request->u.CC_GETCOLOUR.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompColour(tree, node) : 0);

    case CS2VM_HOST_REQUEST_CC_GETBLENDCOLOUR:
        node = rs_cs2_node(host, request->u.CC_GETBLENDCOLOUR.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompFillColour(tree, node) : 0);

        RS_CS2_WIDGET_MODEL_TRANSPARENT_GET_CASE(CC_GETMODELTRANSPARENT);

    case CS2VM_HOST_REQUEST_CC_GETARCSTART:
        node = rs_cs2_node(host, request->u.CC_GETARCSTART.component_id);
        return CS2VM2_PushInt(
            vm, (node >= 0) && UITree_CompType(tree, node) == UIELEM_RS_ARC ? UITree_CompRsArc(tree, node)->arc_start : 0);

    case CS2VM_HOST_REQUEST_CC_GETARCEND:
        node = rs_cs2_node(host, request->u.CC_GETARCEND.component_id);
        return CS2VM2_PushInt(
            vm, (node >= 0) && UITree_CompType(tree, node) == UIELEM_RS_ARC ? UITree_CompRsArc(tree, node)->arc_end : 0);

    case CS2VM_HOST_REQUEST_CC_GETBLENDMODE:
        /* The blend mode is not modelled: CC_/IF_SETBLENDMODE are accepted and
         * dropped (exec_widget_set_int has no case for FILL_MODE), so the getter
         * answers the default, 0. The RS2 command on this wire id arrives as
         * STRUCT_PARAM instead -- see CS2VM2_Op_RS2_CC_GetParam. */
        (void)request->u.CC_GETBLENDMODE.component_id;
        return CS2VM2_PushInt(vm, 0);

    case CS2VM_HOST_REQUEST_CC_GETINVOBJECT:
        node = rs_cs2_node(host, request->u.CC_GETINVOBJECT.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompItemId(tree, node) : UITREE_NO_OBJ);

    case CS2VM_HOST_REQUEST_CC_GETINVCOUNT:
        node = rs_cs2_node(host, request->u.CC_GETINVCOUNT.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompItemCount(tree, node) : 0);

    case CS2VM_HOST_REQUEST_CC_GETID:
        node = rs_cs2_node(host, request->u.CC_GETID.component_id);
        assert(node >= 0);

        return CS2VM2_PushInt(vm, UITree_CompDynamic(tree, node) ? UITree_CompDynamicChildIndex(tree, node) : -1);

    case CS2VM_HOST_REQUEST_CC_PARAM:
        return exec_cc_getcomponentparam(
            host,
            vm,
            request->u.CC_PARAM.component_id,
            request->u.CC_PARAM.param_id);

        RS_CS2_SET_COMPONENT_PARAM_CASE(CC_SETPARAM);

    case CS2VM_HOST_REQUEST_CC_GETTARGETMASK:
        return CS2VM2_PushInt(
            vm, rs_cs2_target_mask(host, request->u.CC_GETTARGETMASK.component_id));

        RS_CS2_GET_OP_CASE(CC_GETOP);

    case CS2VM_HOST_REQUEST_CC_GETOPBASE:
        return exec_widget_get_op_base(
            host, vm, request->u.CC_GETOPBASE.component_id);

    case CS2VM_HOST_REQUEST_CC_TRIGGEROP:
        /* Queued for the same reason as IF_CALLONRESIZE above. */
        rs_cs2_trigger_op_push(
            host,
            request->u.CC_TRIGGEROP.component_id,
            request->u.CC_TRIGGEROP.op_index);
        return CS2VM_EXECNO_OK;

    /* The key input mode (deob Statics.java 3136..3140): which op-key
     * components may answer a key (interact_op_keys). */
    case CS2VM_HOST_REQUEST_SETKEYINPUTMODE_COMPONENT:
        tree->key_input_mode = UITREE_KEY_INPUT_COMPONENT;
        tree->key_input_target = request->u.SETKEYINPUTMODE_COMPONENT.args.ints[0];
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_SETKEYINPUTMODE_INTERFACE:
        tree->key_input_mode = UITREE_KEY_INPUT_INTERFACE;
        tree->key_input_target = request->u.SETKEYINPUTMODE_INTERFACE.args.ints[0];
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_SETKEYINPUTMODE_ALL:
        tree->key_input_mode = UITREE_KEY_INPUT_ALL;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_SETKEYINPUTMODE_NONE:
        tree->key_input_mode = UITREE_KEY_INPUT_NONE;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_SETKEYINPUTMODE_ACTIVECOMPONENT:
    {
        /* The deob stores the active component's field4035, its address: a
         * dynamic child's is its parent's. */
        int address = request->u.SETKEYINPUTMODE_ACTIVECOMPONENT.component_id;
        int32_t node = UITree_FindByComponentId(tree, address);
        if( node >= 0 && UITree_CompDynamic(tree, node) && UITree_CompParent(tree, node) >= 0 )
            address = UITree_CompComponentId(tree, UITree_CompParent(tree, node));
        tree->key_input_mode = UITREE_KEY_INPUT_COMPONENT;
        tree->key_input_target = address;
        return CS2VM_EXECNO_OK;
    }

    case CS2VM_HOST_REQUEST_IF_TRIGGEROP:
    {
        /* The deob resolves (component, comsubid) with method7204 -- the
         * component for -1, its dynamic child `comsubid` otherwise -- and a
         * miss is the script's RuntimeException, not a silent no-op. The
         * queued id is the resolved node's own, so the drain
         * (app_cs2_enqueue_followups) runs THAT node's on_op and puts its
         * (container, sub) on the wire as a menu row's IF_BUTTON would. */
        int32_t node = UITree_FindByComponentId(tree, request->u.IF_TRIGGEROP.component_id);
        if( node >= 0 && request->u.IF_TRIGGEROP.sub_id != -1 )
            node = UITree_FindDynamicChildBySubid(tree, node, request->u.IF_TRIGGEROP.sub_id);
        if( node < 0 )
            return CS2VM_EXECNO_ERROR;
        rs_cs2_trigger_op_push(
            host,
            UITree_CompComponentId(tree, node),
            request->u.IF_TRIGGEROP.op_index);
        return CS2VM_EXECNO_OK;
    }

        RS_CS2_SET_POSITION_CASE(IF_SETPOSITION);

        RS_CS2_SET_SIZE_CASE(IF_SETSIZE);

        RS_CS2_SET_HIDE_CASE(IF_SETHIDE);

        RS_CS2_WIDGET_INT_CASE(_2004);

        RS_CS2_WIDGET_INT_CASE(IF_SETNOCLICKTHROUGH);

        RS_CS2_WIDGET_INT_CASE(IF_SETNOSCROLLTHROUGH);

        RS_CS2_SET_SCROLL_POS_CASE(IF_SETSCROLLPOS);

        RS_CS2_SET_COLOUR_CASE(IF_SETCOLOUR);

        RS_CS2_SET_FILL_CASE(IF_SETFILL);

        RS_CS2_SET_TRANS_CASE(IF_SETTRANS);

        RS_CS2_WIDGET_INT_CASE(IF_SETLINEWID);

        RS_CS2_SET_GRAPHIC_CASE(IF_SETGRAPHIC);

        RS_CS2_WIDGET_INT_CASE(IF_SET2DANGLE);

        RS_CS2_SET_TILING_CASE(IF_SETTILING);

        RS_CS2_WIDGET_MODEL_CASE(IF_SETMODEL);

        RS_CS2_WIDGET_MODEL_ANGLE_CASE(IF_SETMODELANGLE);

        RS_CS2_WIDGET_INT_CASE(IF_SETMODELANIM);

        RS_CS2_WIDGET_INT_CASE(IF_SETMODELORTHOG);

        RS_CS2_SET_TEXT_CASE(IF_SETTEXT);

        RS_CS2_SET_TEXT_FONT_CASE(IF_SETTEXTFONT);

        RS_CS2_SET_TEXT_ALIGN_CASE(IF_SETTEXTALIGN);

        RS_CS2_SET_TEXT_SHADOW_CASE(IF_SETTEXTSHADOW);

    case CS2VM_HOST_REQUEST_IF_SETOUTLINE:
        (void)UITree_ApplyGraphicOutline(
            tree, request->u.IF_SETOUTLINE.component_id, request->u.IF_SETOUTLINE.outline);
        return CS2VM_EXECNO_OK;

        RS_CS2_SET_GRAPHIC_SHADOW_CASE(IF_SETGRAPHICSHADOW);

        RS_CS2_WIDGET_INT_CASE(IF_SETVFLIP);

        RS_CS2_WIDGET_INT_CASE(IF_SETHFLIP);

        RS_CS2_SET_SCROLL_SIZE_CASE(IF_SETSCROLLSIZE);

        RS_CS2_RESUME_PAUSE_CASE(IF_RESUME_PAUSEBUTTON);

        RS_CS2_SET_GRAPHIC2_CASE(IF_SETCLICKMASK);

        RS_CS2_WIDGET_INT_CASE(IF_SETBLENDCOLOUR);

        RS_CS2_WIDGET_INT_CASE(IF_SETBLENDTRANS);

        RS_CS2_WIDGET_INT_CASE(IF_SETBLENDMODE);

        RS_CS2_WIDGET_INT_CASE(IF_SETLINEDIRECTION);

        RS_CS2_WIDGET_INT_CASE(IF_SETMODELTRANSPARENT);

        RS_CS2_WIDGET_ARC_CASE(IF_SETARC);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETSELECTCOLOUR);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETSELECTBGCOLOUR);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETPLACEHOLDERTEXT);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETPLACEHOLDERTEXTCOLOUR);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETLINEWRAPPINGWIDTH);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETLINECOUNTLIMIT);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETLINEWIDTHLIMIT);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETFOCUS);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETFOCUSABLE);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETSELECTION);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETCARET);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETWRAPMODE);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETSUBMITMODE);

        RS_CS2_UNMODELED_INPUT_CASE(IF_INPUT_SETACCEPTMODE);

        RS_CS2_IF_SET_OBJECT_CASE(IF_SETOBJECT);

        RS_CS2_WIDGET_MODEL_KIND_CASE(IF_SETNPCHEAD);
        RS_CS2_WIDGET_MODEL_KIND_CASE(IF_SETLOCMODEL);

        RS_CS2_WIDGET_MODEL_KIND_CASE(IF_SETPLAYERHEAD_SELF);

        RS_CS2_WIDGET_MODEL_KIND_CASE(_2203);

        RS_CS2_IF_SET_OBJECT_CASE(IF_SETOBJECT_NONUM);

        RS_CS2_IF_SET_OBJECT_CASE(IF_SETOBJECT_ALWAYSNUM);

        RS_CS2_SET_OP_CASE(IF_SETOP);

        RS_CS2_SET_DRAGGABLE_CASE(IF_SETDRAGGABLE);

        RS_CS2_SET_DRAG_BEHAVIOR_CASE(IF_SETDRAGRENDERBEHAVIOUR);

        RS_CS2_WIDGET_INT_CASE(IF_SETDRAGDEADZONE);

        RS_CS2_WIDGET_INT_CASE(IF_SETDRAGDEADTIME);

        RS_CS2_SET_OP_BASE_CASE(IF_SETOPBASE);

        RS_CS2_SET_TARGET_VERB_CASE(IF_SETTARGETVERB);

        RS_CS2_CLEAR_OPS_CASE(IF_CLEAROPS);

        RS_CS2_WIDGET_INT_CASE(IF_SETALWAYSLEFTCLICK);

        RS_CS2_SET_OP_SUBMENU_CASE(IF_SETSUBOP);

        RS_CS2_SET_TARGET_PRIORITY_CASE(IF_SETOPPRIORITY);

        RS_CS2_SET_OP_KEY_CASE(IF_SETOPKEY);

        RS_CS2_SET_OP_KEY_CASE(IF_SETOPTKEY);

        RS_CS2_SET_OP_KEY_RATE_CASE(IF_SETOPKEYRATE);

        RS_CS2_SET_OP_KEY_RATE_CASE(IF_SETOPTKEYRATE);

        RS_CS2_SET_OP_KEY_RATE_CASE(IF_SETOPKEYIGNOREHELD);

        RS_CS2_SET_OP_KEY_RATE_CASE(IF_SETOPTKEYIGNOREHELD);

        RS_CS2_IF_EVENT_CASE(IF_SETONCLICK);

        RS_CS2_IF_EVENT_CASE(IF_SETONHOLD);

        RS_CS2_IF_EVENT_CASE(IF_SETONRELEASE);

        RS_CS2_IF_EVENT_CASE(IF_SETONMOUSEOVER);

        RS_CS2_IF_EVENT_CASE(IF_SETONMOUSELEAVE);

        RS_CS2_IF_EVENT_CASE(IF_SETONDRAG);

        RS_CS2_IF_EVENT_CASE(IF_SETONTARGETLEAVE);

    /* ---- SetOn (hooks / no-ops) ---- */
        RS_CS2_IF_TRANSMIT_CASE(IF_SETONVARTRANSMIT, exec_set_on_var_transmit);

        RS_CS2_IF_EVENT_CASE(IF_SETONTIMER);

        RS_CS2_IF_EVENT_CASE(IF_SETONOP);

        RS_CS2_IF_EVENT_CASE(IF_SETONDRAGCOMPLETE);

        RS_CS2_IF_EVENT_CASE(IF_SETONCLICKREPEAT);

        RS_CS2_IF_EVENT_CASE(IF_SETONMOUSEREPEAT);

        RS_CS2_IF_TRANSMIT_CASE(IF_SETONINVTRANSMIT, exec_set_on_inv_transmit);

        RS_CS2_IF_TRANSMIT_CASE(IF_SETONSTATTRANSMIT, exec_set_on_stat_transmit);

        RS_CS2_IF_EVENT_CASE(IF_SETONTARGETENTER);

        RS_CS2_IF_EVENT_CASE(IF_SETONSCROLLWHEEL);

        RS_CS2_IF_EVENT_CASE(IF_SETONCHATTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONKEY);

        RS_CS2_IF_EVENT_CASE(IF_SETONFRIENDTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONCLANTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONACTIVEOFFERSTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONMISCTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONDIALOGABORT);

        RS_CS2_IF_EVENT_CASE(IF_SETONSUBCHANGE);

        RS_CS2_IF_EVENT_CASE(IF_SETONSTOCKTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONRESIZE);

        RS_CS2_IF_EVENT_CASE(IF_SETONCLANSETTINGSTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONCLANCHANNELTRANSMIT);

        RS_CS2_IF_EVENT_CASE(IF_SETONKEYDOWN);

        RS_CS2_IF_EVENT_CASE(IF_SETONKEYUP);

        RS_CS2_UNMODELED_EVENT_CASE(IF_SETONMAPPOST);

        RS_CS2_UNMODELED_EVENT_CASE(IF_INPUT_SETONFOCUSCHANGED);

        RS_CS2_UNMODELED_EVENT_CASE(IF_INPUT_SETONSELECT);

        RS_CS2_UNMODELED_EVENT_CASE(IF_INPUT_SETONSUBMIT);

        RS_CS2_UNMODELED_EVENT_CASE(IF_INPUT_SETONCHANGE);

    case CS2VM_HOST_REQUEST_IF_GETX:
        return CS2VM2_PushInt(
            vm, UITree_GetRelativeX(tree, request->u.IF_GETX.component_id));

    case CS2VM_HOST_REQUEST_IF_GETY:
        return CS2VM2_PushInt(
            vm, UITree_GetRelativeY(tree, request->u.IF_GETY.component_id));

    /* ---- IF getters ---- */
    case CS2VM_HOST_REQUEST_IF_GETWIDTH:
        return CS2VM2_PushInt(
            vm, UITree_GetLayoutWidth(tree, request->u.IF_GETWIDTH.component_id));

    case CS2VM_HOST_REQUEST_IF_GETHEIGHT:
    {
        int cid = request->u.IF_GETHEIGHT.component_id;
        int h = UITree_GetLayoutHeight(tree, cid);
        if( torirs_trace_drag() )
            TORIRS_LOG("TORIRS_TRACE_DRAG if_getheight id=%d -> %d\n", cid, h);
        return CS2VM2_PushInt(vm, h);
    }

    case CS2VM_HOST_REQUEST_IF_GETHIDE:
        node = rs_cs2_node(host, request->u.IF_GETHIDE.component_id);
        return CS2VM2_PushInt(vm, (node >= 0) && UITree_CompHide(tree, node) ? 1 : 0);

    case CS2VM_HOST_REQUEST_IF_GETLAYER:
    {
        /*
         * A component's *declared* layer, which stops at its own interface.
         *
         * The cache stores `layer` per component and a pack's root carries
         * none, so the reference answers -1 there — an interface mounted into
         * another interface's slot does not report that slot. Our tree has no
         * such seam: a mounted pack is baked under its owner, so the raw tree
         * parent walks straight out of the group.
         *
         * `~script5774` is the case that makes this load-bearing. It is the
         * generic dropdown's "where is this button, in the dropdown's own
         * coordinates" walk: recurse on if_getlayer, stop at `null` or at a
         * given layer, and sum if_getx/if_gety on the way back. Walking past
         * the interface root added the gameframe's offsets, so the music tab's
         * "All music" list was positioned at x≈1158 on an 807px canvas — built
         * correctly, mounted correctly, and entirely off-screen.
         */
        return CS2VM2_PushInt(
            vm,
            rs_cs2_declared_layer_component_id(
                tree, request->u.IF_GETLAYER.component_id));
    }

    case CS2VM_HOST_REQUEST_IF_GETSCROLLX:
        node = rs_cs2_node(host, request->u.IF_GETSCROLLX.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompScrollX(tree, node) : 0);

    case CS2VM_HOST_REQUEST_IF_GETSCROLLY:
        node = rs_cs2_node(host, request->u.IF_GETSCROLLY.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompScrollY(tree, node) : 0);

    case CS2VM_HOST_REQUEST_IF_GETTEXT:
    {
        char buf[512];
        buf[0] = '\0';
        rs_cs2_get_text(tree, request->u.IF_GETTEXT.component_id, buf, (int)sizeof(buf));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, buf));
    }

        RS_CS2_WIDGET_MODEL_GET_CASE(IF_GETMODELZOOM, zoom);

        RS_CS2_WIDGET_MODEL_GET_CASE(IF_GETMODELANGLE_X, xan);

        RS_CS2_WIDGET_MODEL_GET_CASE(IF_GETMODELANGLE_Z, zan);

        RS_CS2_WIDGET_MODEL_GET_CASE(IF_GETMODELANGLE_Y, yan);

    case CS2VM_HOST_REQUEST_IF_GETTRANS:
        node = rs_cs2_node(host, request->u.IF_GETTRANS.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompTrans(tree, node) : 0);

    case CS2VM_HOST_REQUEST_IF_GETSCROLLWIDTH:
        node = rs_cs2_node(host, request->u.IF_GETSCROLLWIDTH.component_id);
        return CS2VM2_PushInt(
            vm, (node >= 0 && UITree_CompType(tree, node) == UIELEM_RS_LAYER) ? UITree_CompRsLayer(tree, node)->scroll_width : 0);

    case CS2VM_HOST_REQUEST_IF_GETSCROLLHEIGHT:
    {
        int cid = request->u.IF_GETSCROLLHEIGHT.component_id;
        int sh = 0;
        node = rs_cs2_node(host, cid);
        if( (node >= 0) && UITree_CompType(tree, node) == UIELEM_RS_LAYER )
            sh = UITree_CompRsLayer(tree, node)->scroll_height;
        if( torirs_trace_drag() )
            TORIRS_LOG("TORIRS_TRACE_DRAG if_getscrollheight id=%d type=%d -> %d\n",
                cid,
                node >= 0 ? (int)UITree_CompType(tree, node) : -1,
                sh);
        return CS2VM2_PushInt(vm, sh);
    }

    case CS2VM_HOST_REQUEST_IF_GETCOLOUR:
        node = rs_cs2_node(host, request->u.IF_GETCOLOUR.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompColour(tree, node) : 0);

    case CS2VM_HOST_REQUEST_IF_GETBLENDCOLOUR:
        node = rs_cs2_node(host, request->u.IF_GETBLENDCOLOUR.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompFillColour(tree, node) : 0);

        RS_CS2_WIDGET_MODEL_TRANSPARENT_GET_CASE(IF_GETMODELTRANSPARENT);

    case CS2VM_HOST_REQUEST_IF_GETINVOBJECT:
        node = rs_cs2_node(host, request->u.IF_GETINVOBJECT.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompItemId(tree, node) : UITREE_NO_OBJ);

    case CS2VM_HOST_REQUEST_IF_GETINVCOUNT:
        node = rs_cs2_node(host, request->u.IF_GETINVCOUNT.component_id);
        return CS2VM2_PushInt(vm, node >= 0 ? UITree_CompItemCount(tree, node) : 0);

    case CS2VM_HOST_REQUEST_IF_HASSUB:
    {
        /* A component "has a sub" when an interface group is mounted into it
         * (IF_OPENSUB target). The InterfaceParent map records exactly that. */
        int cid = request->u.IF_HASSUB.component_id;
        int has = UITree_InterfaceParentFind(tree, cid) >= 0;
        static int hassub_debug = -1;
        if( hassub_debug < 0 )
            hassub_debug = ToriTelemetry_DebugEnv("TORIRS_HASSUB_DEBUG") != NULL;
        if( hassub_debug )
            TORIRS_LOG("hassub: query 0x%08x (%d|%d) -> %d  (parent_count=%d)\n",
                (unsigned)cid,
                (cid >> 16) & 0xffff,
                cid & 0xffff,
                has,
                tree->interface_parent_count);
        return CS2VM2_PushInt(vm, has ? 1 : 0);
    }

    case CS2VM_HOST_REQUEST_IF_PARAM:
        return exec_if_getcomponentparam(
            host,
            vm,
            request->u.IF_PARAM.component_id,
            request->u.IF_PARAM.param_id,
            request->u.IF_PARAM.value);

        RS_CS2_SET_COMPONENT_PARAM_CASE(IF_SETPARAM);

    case CS2VM_HOST_REQUEST__2705:
    {
        /* 2704/2705: widget has the given parent group mounted (rev 634 does
         * not distinguish modal vs overlay on the type field). */
        int cid = request->u._2705.component_id;
        int want = request->u._2705.group_id;
        int idx = UITree_InterfaceParentFind(tree, cid);
        int has = 0;
        if( idx >= 0 && tree->interface_parents[idx].group_id == want )
            has = 1;
        return CS2VM2_PushInt(vm, has);
    }

    case CS2VM_HOST_REQUEST_IF_GETTOP:
        return CS2VM2_PushInt(vm, host->top_interface_id);

    case CS2VM_HOST_REQUEST_IF_GETTARGETMASK:
        return CS2VM2_PushInt(
            vm,
            rs_cs2_target_mask(host, request->u.IF_GETTARGETMASK.component_id));

        RS_CS2_GET_OP_CASE(IF_GETOP);

    case CS2VM_HOST_REQUEST_IF_GETOPBASE:
        return exec_widget_get_op_base(
            host, vm, request->u.IF_GETOPBASE.component_id);

    case CS2VM_HOST_REQUEST_IF_CALLONRESIZE:
        /* Queued, not run: this is reached from inside a running CS2 script and
         * the host has no runner to nest a second one on. See the queue's
         * comment in rs_cs2_host.h for why deferring is safe for every call
         * site in this cache. */
        rs_cs2_call_on_resize_push(host, request->u.IF_CALLONRESIZE.component_id);
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_IF_SCRIPT_TRIGGER:
        return rs_cs2_triggeroplocal_push(host, &request->u.IF_SCRIPT_TRIGGER);

        RS_CS2_CHAT_CASE(MES);

    case CS2VM_HOST_REQUEST_IF_CLOSE:
        host->close_modal_requested = true;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_RESUME_COUNTDIALOG:
    {
        struct RS_CS2SocialSend send;

        /* An empty answer is not a zero: the opcode's callers always push a
         * rendered number, so nothing to send means nothing happened. */
        if( CS2VM2_StrLen(request->u.RESUME_COUNTDIALOG.text) == 0 )
            return CS2VM_EXECNO_OK;
        memset(&send, 0, sizeof(send));
        send.kind = RS_CS2_SOCIAL_SEND_RESUME_COUNTDIALOG;
        snprintf(
            send.text, sizeof(send.text), "%s", request->u.RESUME_COUNTDIALOG.text->text);
        rs_cs2_social_send_push(host, &send);
        return CS2VM_EXECNO_OK;
    }

        RS_CS2_DRAG_PICKUP_CASE(IF_DRAGPICKUP);

        RS_CS2_DRAG_PICKUP_CASE(CC_DRAGPICKUP);

        RS_CS2_CLIENT_OPTION_CASE(GETREMOVEROOFS);

        RS_CS2_CLIENT_OPTION_CASE(SETREMOVEROOFS);

        RS_CS2_LOCAL_NOTIFICATION_CASE(NOTIFICATIONS_SENDLOCAL);

        RS_CS2_LOCAL_NOTIFICATION_CASE(NOTIFICATIONS_SENDGROUPEDLOCAL);

        RS_CS2_LOCAL_NOTIFICATION_CASE(NOTIFICATIONS_CANCELLOCAL);

        RS_CS2_LOCAL_NOTIFICATION_CASE(NOTIFICATIONS_ISLOCALSCHEDULED);

    case CS2VM_HOST_REQUEST_SETANTIDRAG:
        tree->anti_drag = request->u.SETANTIDRAG.value ? 1 : 0;
        return CS2VM_EXECNO_OK;

        RS_CS2_SOUND_CASE(SOUND_SYNTH, RS_CS2_SOUND_SYNTH);

        RS_CS2_SOUND_CASE(SOUND_SONG, RS_CS2_SOUND_SONG);

        RS_CS2_SOUND_CASE(SOUND_JINGLE, RS_CS2_SOUND_JINGLE);

        RS_CS2_CLIENT_OPTION_CASE(SETVOLUMEMUSIC);

        RS_CS2_CLIENT_OPTION_CASE(GETVOLUMEMUSIC);

        RS_CS2_CLIENT_OPTION_CASE(SETVOLUMESOUNDS);

        RS_CS2_CLIENT_OPTION_CASE(GETVOLUMESOUNDS);

        RS_CS2_CLIENT_OPTION_CASE(SETVOLUMEAREASOUNDS);

        RS_CS2_CLIENT_OPTION_CASE(GETVOLUMEAREASOUNDS);

        RS_CS2_CLIENT_OPTION_CASE(CLIENTOPTION_SET);

        RS_CS2_CLIENT_OPTION_CASE(CLIENTOPTION_GET);

        RS_CS2_CLIENT_OPTION_CASE(DEVICEOPTION_SET);

        RS_CS2_CLIENT_OPTION_CASE(GAMEOPTION_SET);

        RS_CS2_CLIENT_OPTION_CASE(DEVICEOPTION_GET);

        RS_CS2_CLIENT_OPTION_CASE(GAMEOPTION_GET);

        RS_CS2_CLIENT_OPTION_CASE(DEVICEOPTION_GETRANGE);

        RS_CS2_SOUND_CASE(SOUND_SONG_WITHSECONDARY, RS_CS2_SOUND_SONG_WITHSECONDARY);

    /*
     * `fromdate(runeday)` — "d MMMM yyyy" from a day count.
     *
     * Day 0 is 1 January 2002, the epoch the game's own timestamps count from.
     * Computed, not fetched: the answer must not depend on today's date, and
     * the reference's own format has no leading zero on the day.
     *
     * Unhandled, this aborted the script that asked -- `clan_events_create`
     * builds its Date and Time rows through `script4421`, so both rows came
     * out blank and four of the panel's commands were missing.
     */
    case CS2VM_HOST_REQUEST_FROMDATE:
    {
        static char const* const months[12] = {
            "January", "February", "March",     "April",   "May",      "June",
            "July",    "August",   "September", "October", "November", "December"
        };
        /* Civil-from-days (Howard Hinnant's), with the era shifted so day 0 is
         * 2002-01-01: 11688 days from the 1970 epoch. */
        int64_t z = (int64_t)request->u.FROMDATE.day + 11688 + 719468;
        int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        unsigned doe = (unsigned)(z - era * 146097);
        unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        int64_t y = (int64_t)yoe + era * 400;
        unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        unsigned mp = (5 * doy + 2) / 153;
        unsigned d = doy - (153 * mp + 2) / 5 + 1;
        unsigned m = mp < 10 ? mp + 3 : mp - 9;
        char text[64];
        snprintf(
            text, sizeof(text), "%u %s %lld", d, months[m - 1],
            (long long)(y + (m <= 2 ? 1 : 0)));
        return CS2VM2_PushStr(vm, CS2VM2_StrDup(vm, text));
    }

    case CS2VM_HOST_REQUEST_CLIENTCLOCK:
        return CS2VM2_PushInt(vm, host->client_clock);

    case CS2VM_HOST_REQUEST_INV_GETOBJ:
        return CS2VM2_PushInt(
            vm,
            rs_cs2_inv_get_obj(host, request->u.INV_GETOBJ.inv_id, request->u.INV_GETOBJ.slot));
    case CS2VM_HOST_REQUEST_INVOTHER_GETOBJ:
        return CS2VM2_PushInt(vm, rs_cs2_inv_get_obj(host,
            (int)((uint32_t)request->u.INVOTHER_GETOBJ.inv_id + 32768u),
            request->u.INVOTHER_GETOBJ.slot));
    case CS2VM_HOST_REQUEST_INVOTHER_GETNUM:
        return CS2VM2_PushInt(vm, rs_cs2_inv_get_num(host,
            (int)((uint32_t)request->u.INVOTHER_GETNUM.inv_id + 32768u),
            request->u.INVOTHER_GETNUM.slot));
    case CS2VM_HOST_REQUEST_INVOTHER_TOTAL:
        return CS2VM2_PushInt(vm, rs_cs2_inv_total(host,
            (int)((uint32_t)request->u.INVOTHER_TOTAL.inv_id + 32768u),
            request->u.INVOTHER_TOTAL.item_id));

    case CS2VM_HOST_REQUEST_INV_GETNUM:
        return CS2VM2_PushInt(
            vm,
            rs_cs2_inv_get_num(host, request->u.INV_GETNUM.inv_id, request->u.INV_GETNUM.slot));

    case CS2VM_HOST_REQUEST_INV_TOTAL:
        return CS2VM2_PushInt(
            vm,
            rs_cs2_inv_total(
                host, request->u.INV_TOTAL.inv_id, request->u.INV_TOTAL.item_id));

    case CS2VM_HOST_REQUEST_INV_SIZE:
        return exec_inv_size(host, vm, request->u.INV_SIZE.inv_id);

        RS_CS2_STAT_CASE(STAT, current_level)

        RS_CS2_STAT_CASE(STAT_BASE, base_level)

        RS_CS2_STAT_CASE(STAT_VISIBLE_XP, xp)

    case CS2VM_HOST_REQUEST_COORD:
        /* MINUS ONE when there is no local player, which is the reference's own
         * answer: `Statics.method9635` returns null (or its validity check
         * fails) and opcode 3308 pushes -1 rather than a tile. Zero is a real
         * tile in the corner of the map and a script comparing against a box
         * cannot tell it from a position. */
        return CS2VM2_PushInt(vm, host->local_coord);

        RS_CS2_CHAT_CASE(STAFFMODLEVEL);

    case CS2VM_HOST_REQUEST_MAP_WORLD:
        /* Non-zero, or the friends panel headers read "World 0" and every
         * online friend draws yellow (script 125 compares each friend's world
         * against this to pick the green same-world colour). */
        return CS2VM2_PushInt(vm, host->map_world);

    case CS2VM_HOST_REQUEST_RUNENERGY_VISIBLE:
        assert(host->stats);
        return CS2VM2_PushInt(vm, host->stats->run_energy);

    case CS2VM_HOST_REQUEST_RUNWEIGHT_VISIBLE:
        assert(host->stats);
        return CS2VM2_PushInt(vm, host->stats->run_weight);

    case CS2VM_HOST_REQUEST_MOUSE_GETX:
        return CS2VM2_PushInt(vm, host->mouse_x);

    case CS2VM_HOST_REQUEST_MOUSE_GETY:
        return CS2VM2_PushInt(vm, host->mouse_y);

    case CS2VM_HOST_REQUEST__3330:
        return CS2VM2_PushInt(vm, host->dest_coord);

        RS_CS2_ENUM_CASE(ENUM_STRING);

        RS_CS2_ENUM_CASE(ENUM);

    case CS2VM_HOST_REQUEST_ENUM_GETOUTPUTCOUNT:
        return exec_enum_output_count(host, vm, request->u.ENUM_GETOUTPUTCOUNT.enum_id);

    case CS2VM_HOST_REQUEST_ENUM_GETINPUTS:
        return exec_enum_get_inputs(host, vm, request);

        RS_CS2_KEY_CASE(KEYHELD, osrs_key_held)

        RS_CS2_KEY_CASE(KEYPRESSED, osrs_key_pressed)

        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_RESET);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_LEGACY);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_NAME);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_WORLD);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_LASTWORLDCHANGE);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_ONLINE_STATUS);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_ONLINE_NAME);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_ONLINE_LASTWORLDCHANGE);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_ONLINE_WORLD);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_OWNWORLD_NAME);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_OWNWORLD_WORLD);
        RS_CS2_SOCIAL_CASE(FRIENDLIST_SORT_APPLY);
        RS_CS2_SOCIAL_CASE(IGNORELIST_SORT_RESET);
        RS_CS2_SOCIAL_CASE(IGNORELIST_SORT_LEGACY);
        RS_CS2_SOCIAL_CASE(IGNORELIST_SORT_NAME);
        RS_CS2_SOCIAL_CASE(IGNORELIST_SORT_APPLY);
        RS_CS2_SOCIAL_CASE(FRIEND_COUNT);

        RS_CS2_SOCIAL_CASE(FRIEND_GETNAME);

        RS_CS2_SOCIAL_CASE(FRIEND_GETWORLD);

        RS_CS2_SOCIAL_CASE(FRIEND_GETRANK);

        RS_CS2_SOCIAL_CASE(FRIEND_ADD);

        RS_CS2_SOCIAL_CASE(FRIEND_DEL);

        RS_CS2_SOCIAL_CASE(IGNORE_ADD);

        RS_CS2_SOCIAL_CASE(IGNORE_DEL);

        RS_CS2_SOCIAL_CASE(FRIEND_TEST);

        RS_CS2_SOCIAL_CASE(IGNORE_COUNT);

        RS_CS2_SOCIAL_CASE(IGNORE_GETNAME);

        RS_CS2_SOCIAL_CASE(IGNORE_TEST);

    case CS2VM_HOST_REQUEST_PARAHEIGHT:
        return exec_para_height(
            host,
            vm,
            request->u.PARAHEIGHT.font_id,
            request->u.PARAHEIGHT.max_width,
            CS2VM2_StrCStr(request->u.PARAHEIGHT.text),
            0);

    case CS2VM_HOST_REQUEST_PARAWIDTH:
        return exec_para_height(
            host,
            vm,
            request->u.PARAWIDTH.font_id,
            request->u.PARAWIDTH.max_width,
            CS2VM2_StrCStr(request->u.PARAWIDTH.text),
            1);

    case CS2VM_HOST_REQUEST_OC_NAME:
        return exec_oc_name(host, vm, request->u.OC_NAME.item_id);

    case CS2VM_HOST_REQUEST_OC_OP:
        return exec_oc_op(
            host,
            vm,
            request->u.OC_OP.opcode,
            request->u.OC_OP.item_id,
            request->u.OC_OP.op_index);

    case CS2VM_HOST_REQUEST_OC_IOP:
        return exec_oc_op(
            host,
            vm,
            request->u.OC_IOP.opcode,
            request->u.OC_IOP.item_id,
            request->u.OC_IOP.op_index);

        RS_CS2_OC_INT_CASE(OC_COST);

        RS_CS2_OC_INT_CASE(OC_STACKABLE);

    case CS2VM_HOST_REQUEST_OC_CERT:
        return CS2VM2_PushInt(vm, CfgStore_ObjCert(rs_cs2_store(host), request->u.OC_CERT.item_id));

    case CS2VM_HOST_REQUEST_OC_UNCERT:
        return CS2VM2_PushInt(vm, CfgStore_ObjUncert(rs_cs2_store(host), request->u.OC_UNCERT.item_id));

        RS_CS2_OC_INT_CASE(OC_MEMBERS);

    case CS2VM_HOST_REQUEST_OC_PLACEHOLDER:
        return exec_oc_placeholder(
            host, vm, request, request->u.OC_PLACEHOLDER.item_id);

    case CS2VM_HOST_REQUEST_OC_UNPLACEHOLDER:
        return exec_oc_unplaceholder(
            host, vm, request, request->u.OC_UNPLACEHOLDER.item_id);

        RS_CS2_OC_FIND_CASE(OC_FIND);
    case CS2VM_HOST_REQUEST_OC_BYID:
        return exec_oc_byid(host, vm, request->u.OC_BYID.item_id);

        RS_CS2_OC_FIND_CASE(OC_FINDNEXT);

        RS_CS2_OC_FIND_CASE(OC_FINDRESET);

    case CS2VM_HOST_REQUEST_OC_SHIFTCLICKIOP:
        return exec_oc_shiftclickiop(host, vm, request->u.OC_SHIFTCLICKIOP.item_id);

    case CS2VM_HOST_REQUEST_OC_WEARPOS:
        return exec_oc_wearpos(host, vm, request->u.OC_WEARPOS.item_id, 0);

    case CS2VM_HOST_REQUEST_OC_WEARPOS2:
        return exec_oc_wearpos(host, vm, request->u.OC_WEARPOS2.item_id, 1);

    case CS2VM_HOST_REQUEST_OC_WEARPOS3:
        return exec_oc_wearpos(host, vm, request->u.OC_WEARPOS3.item_id, 2);

    case CS2VM_HOST_REQUEST_OC_WEIGHT:
        return exec_oc_weight(host, vm, request->u.OC_WEIGHT.item_id);

    case CS2VM_HOST_REQUEST_OC_DESC:
        return exec_oc_examine(host, vm, request->u.OC_DESC.item_id);

    case CS2VM_HOST_REQUEST_OC_ISUBOP:
        return exec_oc_isubop(host,
            vm,
            request->u.OC_ISUBOP.item_id,
            request->u.OC_ISUBOP.op_index,
            request->u.OC_ISUBOP.sub_index);

        RS_CS2_CHAT_CASE(CHAT_GETFILTER_PUBLIC);

        RS_CS2_CHAT_CASE(CHAT_SETFILTER);

        RS_CS2_CHAT_CASE(CHAT_GETHISTORY_BYTYPEANDLINE_PRE195);

        RS_CS2_CHAT_CASE(CHAT_GETHISTORY_BYUID_PRE195);

        RS_CS2_CHAT_CASE(CHAT_GETFILTER_PRIVATE);

        RS_CS2_CHAT_CASE(CHAT_SENDPUBLIC);

        RS_CS2_CHAT_CASE(CHAT_SENDPRIVATE);

        RS_CS2_CHAT_CASE(CHAT_SENDCLAN);

        RS_CS2_CHAT_CASE(CHAT_PLAYERNAME);

        RS_CS2_CHAT_CASE(CHAT_GETFILTER_TRADE);

        RS_CS2_CHAT_CASE(CHAT_GETHISTORYLENGTH);

        RS_CS2_CHAT_CASE(CHAT_GETNEXTUID);

        RS_CS2_CHAT_CASE(CHAT_GETPREVUID);

        RS_CS2_CHAT_CASE(DOCHEAT);

        RS_CS2_CHAT_CASE(CHAT_SETMESSAGEFILTER);

        RS_CS2_CHAT_CASE(CHAT_GETMESSAGEFILTER);

        RS_CS2_CHAT_CASE(CHAT_SETTIMESTAMPS);

        RS_CS2_CHAT_CASE(CHAT_GETTIMESTAMPS);

        RS_CS2_CHAT_CASE(CHAT_GETHISTORY_BYTYPEANDLINE);

        RS_CS2_CHAT_CASE(CHAT_GETHISTORY_BYUID);

        RS_CS2_CHAT_CASE(OSRS1_CHAT_GETHISTORYTEXT);

        RS_CS2_CHAT_CASE(OSRS1_CHAT_GETHISTORYTYPE);

        RS_CS2_CHAT_CASE(OSRS1_CHAT_GETHISTORYNAME);

        RS_CS2_CHAT_CASE(OSRS1_CHAT_GETHISTORYCHANNEL);

    case CS2VM_HOST_REQUEST_SETWINDOWMODE:
        /* Reject anything outside the dialect's own domain rather than
         * resizing to a mode nothing names. */
        if( request->u.SETWINDOWMODE.mode != CS2VM_WINDOW_MODE_FIXED &&
            request->u.SETWINDOWMODE.mode != CS2VM_WINDOW_MODE_RESIZABLE )
            return CS2VM_EXECNO_OK;
        /* A locked device keeps Fixed, and the Display dropdown's layout with
         * it: no WINDOW_STATUS leaves for a change that did not happen. */
        if( request->u.SETWINDOWMODE.mode == CS2VM_WINDOW_MODE_RESIZABLE &&
            host->window_mode_locked_fixed )
        {
            host->window_mode_refused = true;
            return CS2VM_EXECNO_OK;
        }
        if( host->window_mode != request->u.SETWINDOWMODE.mode )
        {
            host->window_mode = request->u.SETWINDOWMODE.mode;
            /* The canvas and the window are the App's; it drains this. */
            host->window_mode_dirty = true;
        }
        /* Display dropdown: settings_client_mode always reaches setwindowmode
         * with $int0 = 0/1/2. Stash that so WINDOW_STATUS can tell Classic from
         * Modern (both resizable). */
        if( vm && vm->frame_sp > 0 )
        {
            struct CS2VM2_Frame* frame = vm->frames[vm->frame_sp - 1];
            if( frame && frame->script &&
                frame->script->script_id == host->script_settings_client_mode )
            {
                int layout = frame->int_locals[0];
                if( layout >= 0 && layout <= 2 )
                {
                    host->client_layout_mode = layout;
                    host->client_layout_dirty = true;
                }
            }
        }
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_SETDEFAULTWINDOWMODE:
        if( request->u.SETDEFAULTWINDOWMODE.mode != CS2VM_WINDOW_MODE_FIXED &&
            request->u.SETDEFAULTWINDOWMODE.mode != CS2VM_WINDOW_MODE_RESIZABLE )
            return CS2VM_EXECNO_OK;
        if( request->u.SETDEFAULTWINDOWMODE.mode == CS2VM_WINDOW_MODE_RESIZABLE &&
            host->window_mode_locked_fixed )
            return CS2VM_EXECNO_OK;
        host->default_window_mode = request->u.SETDEFAULTWINDOWMODE.mode;
        /* A script chose it, so it is the player's setting and outlives the
         * launch (game/rs_prefs.c). The boot config setting the same field is
         * not that, which is what this flag separates. */
        host->default_window_mode_from_script = true;
        return CS2VM_EXECNO_OK;

    /* Pitch is clamped to the range the orbit camera can actually reach, so a
     * script that reads, adjusts and writes back cannot walk the camera out of
     * bounds one call at a time. */
    case CS2VM_HOST_REQUEST_CAM_FORCEANGLE:
    {
        int angle_x = request->u.CAM_FORCEANGLE.angle_x;
        if( angle_x < 128 )
            angle_x = 128;
        if( angle_x > 383 )
            angle_x = 383;
        host->cam_angle_x = angle_x;
        host->cam_angle_y = request->u.CAM_FORCEANGLE.angle_y & 0x7ff;
        host->cam_yaw = host->cam_angle_y;
        host->cam_angle_forced = true;
        return CS2VM_EXECNO_OK;
    }

    case CS2VM_HOST_REQUEST_CAM_GETANGLE_XA:
        return CS2VM2_PushInt(vm, host->cam_angle_x);

    case CS2VM_HOST_REQUEST_CAM_GETANGLE_YA:
        return CS2VM2_PushInt(vm, host->cam_angle_y);

    case CS2VM_HOST_REQUEST_CAM_SETFOLLOWHEIGHT:
        host->cam_follow_height = request->u.CAM_SETFOLLOWHEIGHT.height;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_CAM_GETFOLLOWHEIGHT:
        return CS2VM2_PushInt(vm, host->cam_follow_height);

    case CS2VM_HOST_REQUEST_LOGOUT:
        host->logout_requested = true;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_MOBILE_KEYBOARDSHOW:
        host->keyboard_request = 1;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_MOBILE_KEYBOARDSHOWSTRING:
        (void)request->u.MOBILE_KEYBOARDSHOWSTRING.text;
        (void)request->u.MOBILE_KEYBOARDSHOWSTRING.limit;
        host->keyboard_request = 1;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_MOBILE_KEYBOARDSHOWINTEGER:
        (void)request->u.MOBILE_KEYBOARDSHOWINTEGER.text;
        (void)request->u.MOBILE_KEYBOARDSHOWINTEGER.limit;
        host->keyboard_request = 1;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_MOBILE_KEYBOARDHIDE:
        host->keyboard_request = -1;
        return CS2VM_EXECNO_OK;

    case CS2VM_HOST_REQUEST_MOBILE_BATTERYLEVEL:
        return CS2VM2_PushInt(vm, host->battery_percent);

    case CS2VM_HOST_REQUEST_MOBILE_BATTERYCHARGING:
        return CS2VM2_PushInt(vm, host->battery_charging ? 1 : 0);

    case CS2VM_HOST_REQUEST_MOBILE_WIFIAVAILABLE:
        return CS2VM2_PushInt(vm, host->network_kind == RS_CS2_NETWORK_WIFI ? 1 : 0);

    case CS2VM_HOST_REQUEST_RUNELITE_CALLBACK:
        if( host->script_callback_running ) return CS2VM_EXECNO_ERROR;
        if( host->script_callback )
        {
            char const* source=CS2VM2_StrCStr(request->u.RUNELITE_CALLBACK.name);
            char name[256];
            if( !source || strlen(source)>=sizeof(name) ) return CS2VM_EXECNO_ERROR;
            snprintf(name,sizeof(name),"%s",source);
            host->script_callback_running=true;
            host->script_callback(host->script_callback_user,vm,name);
            host->script_callback_running=false;
        }
        return CS2VM_EXECNO_OK;

        RS_CS2_VIEWPORT_CASE(VIEWPORT_SETFOV);

        RS_CS2_VIEWPORT_CASE(VIEWPORT_SETZOOM);

        RS_CS2_VIEWPORT_CASE(VIEWPORT_CLAMPFOV);

        RS_CS2_VIEWPORT_CASE(VIEWPORT_GETEFFECTIVESIZE);

        RS_CS2_VIEWPORT_CASE(VIEWPORT_GETZOOM);

        RS_CS2_VIEWPORT_CASE(VIEWPORT_GETFOV);

        RS_CS2_UIZOOM_CASE(UIZOOM_SET);

        RS_CS2_UIZOOM_CASE(UIZOOM_GET);

        RS_CS2_UIZOOM_CASE(UIZOOM_RESET);

        RS_CS2_UIZOOM_CASE(UIZOOM_GETDEFAULT);

        RS_CS2_SAFEAREA_CASE(SAFEAREA_GETMINX);

        RS_CS2_SAFEAREA_CASE(SAFEAREA_GETMINY);

        RS_CS2_SAFEAREA_CASE(SAFEAREA_GETMAXX);

        RS_CS2_SAFEAREA_CASE(SAFEAREA_GETMAXY);

    case CS2VM_HOST_REQUEST_NC_PARAM:
        return exec_type_param(
            host,
            vm,
            request->u.NC_PARAM.param_id,
            request->u.NC_PARAM.type_id,
            true);

    case CS2VM_HOST_REQUEST_LC_PARAM:
        return exec_type_param(
            host,
            vm,
            request->u.LC_PARAM.param_id,
            request->u.LC_PARAM.type_id,
            false);

    case CS2VM_HOST_REQUEST_OC_PARAM:
        return exec_oc_param(
            host,
            vm,
            request->u.OC_PARAM.param_id,
            request->u.OC_PARAM.item_id);

    case CS2VM_HOST_REQUEST_STRUCT_PARAM:
        return exec_struct_param(
            host,
            vm,
            request->u.STRUCT_PARAM.struct_id,
            request->u.STRUCT_PARAM.param_id);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_JUMPTOPLAYER);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETMAPNAME);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETMAP);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETZOOM);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETZOOM);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_ISLOADED);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_JUMPTODISPLAYCOORD);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_JUMPTODISPLAYCOORD_INSTANT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_JUMPTOSOURCECOORD);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_JUMPTOSOURCECOORD_INSTANT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETDISPLAYPOSITION);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETCONFIGORIGIN);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETCONFIGSIZE);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETCONFIGBOUNDS);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETCONFIGZOOM);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETSOURCEPOSITION);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETCURRENTMAP);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETDISPLAYCOORD);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETSOURCECOORD);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETMAP_COORD);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETMAP_COORD_OVERRIDE);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_COORDINMAP);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETSIZE);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETMAP);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETFLASHLOOPS);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETFLASHLOOPS_DEFAULT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETFLASHTICS);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_SETFLASHTICS_DEFAULT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_PERPETUALFLASH);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_FLASHELEMENT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_FLASHELEMENTCATEGORY);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_STOPCURRENTFLASHES);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_DISABLEELEMENTS);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_DISABLEELEMENT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_DISABLEELEMENTCATEGORY);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETDISABLEELEMENTS);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETDISABLEELEMENT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_GETDISABLEELEMENTCATEGORY);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_FINDNEARESTELEMENT);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_LISTELEMENT_START);

        RS_CS2_WORLDMAP_CASE(WORLDMAP_LISTELEMENT_NEXT);

        RS_CS2_MEC_CASE(MEC_TEXT);

        RS_CS2_MEC_CASE(MEC_TEXTSIZE);

        RS_CS2_MEC_CASE(MEC_CATEGORY);

        RS_CS2_MEC_CASE(MEC_SPRITE);

        RS_CS2_WORLDMAP_CASE(MEL_TYPE);

        RS_CS2_WORLDMAP_CASE(MEL_SOURCECOORD);

        RS_CS2_WORLDMAP_CASE(MEL_DISPLAYCOORD);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_NPC_SET);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_NPC_DEL);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_LOC_SET);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_LOC_DEL);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_OBJ_SET);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_OBJ_DEL);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_PLAYER_SET);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_PLAYER_DEL);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_TILE_SET);

        RS_CS2_CLIENTOP_CASE(CLIENTOP_TILE_DEL);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6750);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6751);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6752);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6753);

    case CS2VM_HOST_REQUEST_NC_NAME:
        return exec_nc_name(host, vm, request->u.NC_NAME.npc_id);

        RS_CS2_CLIENTOP_CONTEXT_CASE(LOC_NAME);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6801);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6802);

        RS_CS2_SUBJECT_FIND_CASE(LOC_FIND);

        RS_CS2_CLIENTOP_CONTEXT_CASE(OBJ_NAME);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6851);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6852);

        RS_CS2_CLIENTOP_CONTEXT_CASE(OBJ_COUNT);

        RS_CS2_GROUND_OBJ_CASE(OBJ_FINDBYINDEX);

        RS_CS2_GROUND_OBJ_CASE(OBJ_DESPAWNTIME);

        RS_CS2_GROUND_OBJ_CASE(OBJ_REVEALTIME);

        RS_CS2_GROUND_OBJ_CASE(OBJ_REVEALED);

        RS_CS2_GROUND_OBJ_CASE(OBJ_OWNER);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6900);

        RS_CS2_ACTIVE_PLAYER_CASE(ACTIVEPLAYER_SETLOCAL);

        RS_CS2_ACTIVE_PLAYER_CASE(ACTIVEPLAYER_GETROUTELENGTH);

        RS_CS2_ACTIVE_PLAYER_CASE(ACTIVEPLAYER_GETROUTECOORD);

        RS_CS2_ACTIVE_PLAYER_CASE(ACTIVEPLAYER_GETUID);

        RS_CS2_ACTIVE_PLAYER_CASE(LOCALPLAYER_GETUID);

        RS_CS2_CLIENTOP_CONTEXT_CASE(_6950);

        RS_CS2_SUBJECT_FIND_CASE(TILE_FIND);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPC_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPC_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPC_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPC_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPC_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPCTYPE_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPCTYPE_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPCTYPE_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPCTYPE_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_NPCTYPE_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOC_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOC_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOC_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOC_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOC_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOCTYPE_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOCTYPE_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOCTYPE_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOCTYPE_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_LOCTYPE_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJ_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJ_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJ_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJ_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJ_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJTYPE_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJTYPE_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJTYPE_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJTYPE_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OBJTYPE_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_PLAYER_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_PLAYER_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_PLAYER_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_PLAYER_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_PLAYER_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_TILE_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_TILE_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_TILE_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_TILE_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_TILE_CLEAR);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OPGROUP_SETUP);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OPGROUP_ON);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OPGROUP_OFF);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OPGROUP_GET);

        RS_CS2_HIGHLIGHT_CASE(HIGHLIGHT_OPGROUP_CLEAR);

        RS_CS2_MINIMENU_CASE(MINIMENU_TYPE);
        RS_CS2_MINIMENU_AT_CASE(MINIMENU_TYPEAT);
        RS_CS2_MINIMENU_AT_CASE(MINIMENU_FINDNPCAT);
        RS_CS2_MINIMENU_AT_CASE(MINIMENU_FINDLOCAT);
        RS_CS2_MINIMENU_AT_CASE(MINIMENU_FINDOBJAT);
        RS_CS2_MINIMENU_AT_CASE(MINIMENU_FINDPLAYERAT);
        RS_CS2_MINIMENU_AT_CASE(MINIMENU_HOVERED_INDEX);

    /* NPC_FINDUID (6758), from the native client (absent from the rev-239
     * Java): a uid that names an npc in the scene makes it the active npc and
     * answers 1; otherwise 0 and the register is left as it was. */
    case CS2VM_HOST_REQUEST_NPC_FINDUID:
    {
        struct RS_ClientOpContext found;
        if( !host->npc_by_uid ||
            !host->npc_by_uid(host->world_user, request->u.NPC_FINDUID.uid, &found) )
            return CS2VM2_PushInt(vm, 0);
        assert(host->tables);
        RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_NPC, &found);
        return CS2VM2_PushInt(vm, 1);
    }
    /* OBJ_FIND (6854), from the native client: the first stack of the obj on
     * the tile, whatever its count. A miss leaves the register alone. */
    case CS2VM_HOST_REQUEST_OBJ_FIND:
        return CS2VM2_PushInt(
            vm, rs_cs2_ground_obj_latch(host, request->u.OBJ_FIND.coord, request->u.OBJ_FIND.obj_id, -1));

        RS_CS2_MINIMENU_CASE(MINIMENU_ENTRY);

        RS_CS2_MINIMENU_CASE(MINIMENU_FINDNPC);

        RS_CS2_MINIMENU_CASE(MINIMENU_FINDLOC);

        RS_CS2_MINIMENU_CASE(MINIMENU_FINDOBJ);

        RS_CS2_MINIMENU_CASE(MINIMENU_FINDPLAYER);

        RS_CS2_MINIMENU_CASE(MINIMENU_COORD);

        RS_CS2_MINIMENU_CASE(MINIMENU_OBJTYPE);

        RS_CS2_MINIMENU_CASE(MINIMENU_ISOPEN);

        RS_CS2_MINIMENU_CASE(MINIMENU_FINDCOMPONENT);

        RS_CS2_MINIMENU_CASE(MINIMENU_NUMOPS);

        RS_CS2_GROUND_OBJ_CASE(OBJSTACK_SIZE);

        RS_CS2_GROUND_OBJ_CASE(OBJSTACK_OBJ);

        RS_CS2_GROUND_OBJ_CASE(OBJSTACK_COUNT);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_CREATE_NPC);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_CREATE_LOC);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_CREATE_PLAYER);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_CREATE_COORD);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_GET_NPC);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_GET_LOC);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_GET_PLAYER);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_GET_COORD);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_DELETE_NPC);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_DELETE_LOC);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_DELETE_PLAYER);

        RS_CS2_OVERLAY_CASE(ENTITYOVERLAY_DELETE_COORD);

        RS_CS2_MINIMAP_CASE(MINIMAP_SETZOOMABLE);

        RS_CS2_MINIMAP_CASE(MINIMAP_SETZOOM);

        RS_CS2_MINIMAP_CASE(MINIMAP_GETZOOM);

        RS_CS2_MINIMAP_CASE(MINIMAP_SETICONZOOMLIMIT);

        RS_CS2_LOOT_CASE(STRINGVECTOR_ADD);

        RS_CS2_LOOT_CASE(STRINGVECTOR_ADDUNIQUE);

        RS_CS2_LOOT_CASE(STRINGVECTOR_INSERT);

        RS_CS2_LOOT_CASE(STRINGVECTOR_SET);

        RS_CS2_LOOT_CASE(STRINGVECTOR_REMOVEAT);

        RS_CS2_LOOT_CASE(STRINGVECTOR_REMOVE);

        RS_CS2_LOOT_CASE(STRINGVECTOR_GET);

        RS_CS2_LOOT_CASE(STRINGVECTOR_SIZE);

        RS_CS2_LOOT_CASE(STRINGVECTOR_CONTAINS);

        RS_CS2_LOOT_CASE(STRINGVECTOR_CLEAR);

        RS_CS2_DB_CASE(DB_FIND);

        RS_CS2_DB_CASE(DB_FINDNEXT);

        RS_CS2_DB_CASE(DB_GETFIELD);

        RS_CS2_DB_CASE(DB_GETFIELDCOUNT);

        RS_CS2_DB_CASE(DB_LISTALL);

        RS_CS2_DB_CASE(DB_GETROWTABLE);

        RS_CS2_DB_CASE(DB_FIND_GET);

        RS_CS2_DB_CASE(DB_FIND_REFINE);

        RS_CS2_DB_CASE(DB_FIND_PRE228);

        RS_CS2_DB_CASE(DB_FIND_REFINE_PRE228);

        RS_CS2_DB_CASE(DB_LISTALL_PRE228);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCEADD);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORELOOTDELAT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORESOURCEDELAT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORESOURCECLEAR);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SETDROPLIMIT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCENAMECOUNT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCENAME);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCEID);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCECOUNT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCEQUERY_NEW);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCEQUERY_GET);

        RS_CS2_LOOT_CASE(LOOTTRACKER_GETDROPLIMIT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTCOUNT_BYNAME);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTCOUNT_BYID);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTGET_BYNAME);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTGET_BYID);

        RS_CS2_LOOT_CASE(LOOTTRACKER_CLEAR);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTDEL_BYNAME);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTDEL_BYID);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORELOOTADD);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORELOOTDEL);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORELOOTCOUNT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORELOOTGET);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORELOOTCLEAR);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORESOURCEADD);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORESOURCEDEL);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORESOURCECOUNT);

        RS_CS2_LOOT_CASE(LOOTTRACKER_IGNORESOURCEGET);

        RS_CS2_LOOT_CASE(LOOTTRACKER_LOOTADD);

        RS_CS2_LOOT_CASE(LOOTTRACKER_SOURCEDROPNAME);

        RS_CS2_HISCORES_CASE(HISCORE_LOOKUP);
        RS_CS2_HISCORES_CASE(HISCORE_GETRANK);
        RS_CS2_HISCORES_CASE(HISCORE_GETVALUE);
        RS_CS2_HISCORES_CASE(HISCORE_GETSKILLRANK);
        RS_CS2_HISCORES_CASE(HISCORE_GETGAMERANK);
        RS_CS2_HISCORES_CASE(HISCORE_GETSKILLXP);
        RS_CS2_HISCORES_CASE(HISCORE_GETGAMECOMPLETIONS);
        RS_CS2_HISCORES_CASE(HISCORE_GETOVERALLRANK);
        RS_CS2_HISCORES_CASE(HISCORE_GETOVERALLXP);
        RS_CS2_HISCORES_CASE(HISCORE_GETSTATUS);
        RS_CS2_HISCORES_CASE(HISCORE_CLEAR);
        RS_CS2_HISCORES_CASE(HISCORE_GETERROR);
        RS_CS2_HISCORES_CASE(HISCORE_SETAPI);
        RS_CS2_HISCORES_CASE(HISCORE_GETBOSSRANK);
        RS_CS2_HISCORES_CASE(HISCORE_GETBOSSKILLS);
        RS_CS2_HISCORES_CASE(HISCORE_GETGROUPTOTALXP);
        RS_CS2_HISCORES_CASE(HISCORE_GETMEMBERCONTRIBUTEDXP_BYNAME);

    case CS2VM_HOST_REQUEST_WORLDENTITY_SETRENDERLIMIT:
        host->world_entity_draw_limit = request->u.WORLDENTITY_SETRENDERLIMIT.limit < 0
            ? 0 : request->u.WORLDENTITY_SETRENDERLIMIT.limit;
        return CS2VM_EXECNO_OK;
    case CS2VM_HOST_REQUEST_WORLDENTITY_GETRENDERLIMIT:
        return CS2VM2_PushInt(vm, host->world_entity_draw_limit);

#undef RS_CS2_KEY_CASE
#undef RS_CS2_VARC_STRING_READ_CASE
#undef RS_CS2_VARC_STRING_WRITE_CASE
#undef RS_CS2_ENUM_CASE
#undef RS_CS2_OC_INT_CASE
#undef RS_CS2_OC_FIND_CASE
#undef RS_CS2_STAT_CASE
#undef RS_CS2_SOCIAL_CASE
#undef RS_CS2_LOOT_CASE
#undef RS_CS2_HISCORES_CASE
#undef RS_CS2_CHAT_CASE
#undef RS_CS2_HIGHLIGHT_CASE
#undef RS_CS2_CLIENTOP_CASE
#undef RS_CS2_CLIENTOP_CONTEXT_CASE
#undef RS_CS2_ACTIVE_PLAYER_CASE
#undef RS_CS2_DB_CASE
#undef RS_CS2_MINIMENU_CASE
#undef RS_CS2_MINIMENU_AT_CASE
#undef RS_CS2_CLIENT_OPTION_CASE
#undef RS_CS2_MINIMAP_CASE
#undef RS_CS2_LOCAL_NOTIFICATION_CASE
#undef RS_CS2_RESUME_PAUSE_CASE
#undef RS_CS2_VIEWPORT_CASE
#undef RS_CS2_UIZOOM_CASE
#undef RS_CS2_SAFEAREA_CASE
#undef RS_CS2_WORLDMAP_CASE
#undef RS_CS2_MEC_CASE
#undef RS_CS2_UNMODELED_EVENT_CASE
#undef RS_CS2_GET_OP_CASE
#undef RS_CS2_SET_HIDE_CASE
#undef RS_CS2_SET_POSITION_CASE
#undef RS_CS2_SET_SIZE_CASE
#undef RS_CS2_SET_SCROLL_POS_CASE
#undef RS_CS2_SET_SCROLL_SIZE_CASE
#undef RS_CS2_SET_GRAPHIC_CASE
#undef RS_CS2_SET_GRAPHIC2_CASE
#undef RS_CS2_SET_TEXT_CASE
#undef RS_CS2_SET_TILING_CASE
#undef RS_CS2_SET_GRAPHIC_SHADOW_CASE
#undef RS_CS2_SET_COLOUR_CASE
#undef RS_CS2_SET_FILL_CASE
#undef RS_CS2_SET_TRANS_CASE
#undef RS_CS2_SET_TEXT_FONT_CASE
#undef RS_CS2_SET_TEXT_ALIGN_CASE
#undef RS_CS2_SET_TEXT_SHADOW_CASE
#undef RS_CS2_SET_DRAGGABLE_CASE
#undef RS_CS2_SET_DRAG_BEHAVIOR_CASE
#undef RS_CS2_IF_SET_OBJECT_CASE
#undef RS_CS2_CC_SET_OBJECT_CASE
#undef RS_CS2_CREATE_CASE
#undef RS_CS2_CC_FIND_CASE
#undef RS_CS2_OVERLAY_CASE
#undef RS_CS2_SUBJECT_FIND_CASE
#undef RS_CS2_IF_CHILDREN_CASE
#undef RS_CS2_SET_COMPONENT_PARAM_CASE
#undef RS_CS2_SET_OP_CASE
#undef RS_CS2_SET_OP_BASE_CASE
#undef RS_CS2_SET_TARGET_VERB_CASE
#undef RS_CS2_SET_OP_SUBMENU_CASE
#undef RS_CS2_SET_TARGET_PRIORITY_CASE
#undef RS_CS2_SET_OP_KEY_CASE
#undef RS_CS2_SET_OP_KEY_RATE_CASE
#undef RS_CS2_CLEAR_OPS_CASE
#undef RS_CS2_SOUND_CASE
#undef RS_CS2_IF_TRANSMIT_CASE
#undef RS_CS2_IF_EVENT_CASE
#undef RS_CS2_CC_EVENT_CASE
#undef RS_CS2_CC_TRANSMIT_CASE
#undef RS_CS2_DRAG_PICKUP_CASE
#undef RS_CS2_WIDGET_INT_CASE
#undef RS_CS2_WIDGET_MODEL_CASE
#undef RS_CS2_WIDGET_MODEL_ANGLE_CASE
#undef RS_CS2_WIDGET_ARC_CASE
#undef RS_CS2_WIDGET_MODEL_KIND_CASE
#undef RS_CS2_WIDGET_MODEL_GET_CASE
#undef RS_CS2_WIDGET_MODEL_TRANSPARENT_GET_CASE
#undef RS_CS2_UNMODELED_INPUT_CASE

    default:
        /* Every kind without a case of its own, and anything that is not a
         * kind at all: loud, never a silent fall. */
        if( (unsigned)request->kind < (unsigned)CS2VM_HOST_REQUEST_COUNT )
            TORIRS_LOG(
                "RS_CS2Host_Exec: UNHANDLED request kind %d (opcode %d)\n",
                (int)request->kind,
                CS2VM_HostRequestWireOpcode(request->kind));
        else
            TORIRS_LOG("RS_CS2Host_Exec: request kind %d is not a kind\n", (int)request->kind);
        return CS2VM_EXECNO_ERROR;
    }
}

/* =========================================================================
 * Session checkpoint (replay/replay_checkpoint.h)
 *
 * The host is three kinds of field, and the checkpoint treats each its own
 * way:
 *
 *   LIVE   the App's wiring (the stores it points at, every callback) and what
 *          the DEVICE says (the window, the battery, the pointer and the keys
 *          as of this frame, the event context of a hook that is not running).
 *          Never copied back: a restore keeps the values it finds.
 *   DEEP   heap the host owns (the clan and group stores, the trading post,
 *          the three transmit-hook tables, the item search, the db rows, the
 *          CS2-only tables, the trigger-op ring) and the queues whose entries
 *          carry a UI node ref. Duplicated whole.
 *   PLAIN  everything else -- what a session packet or a script wrote. Copied
 *          by value, and compared one named field at a time.
 *
 * A field added to RS_CS2Host is PLAIN unless it is named in one of the two
 * other lists, which is the safe default: it is restored, and if it is
 * something a frame writes rather than the session, the checkpoint check
 * (`TORIRS_REPLAY_CHECKPOINT_CHECK`) says which field moved.
 * ========================================================================= */

#include "replay/replay_checkpoint_util.h"

#define RS_CS2_HOST_CKPT_PLAIN_FIELDS(F) \
    F(map_world) F(local_player_name) F(staff_mod_level) F(client_clock) \
    F(script_highlight_hover_tile) \
    F(script_highlight_current_tile) F(script_highlight_dest_tile) F(script_onclick_npc) \
    F(script_onclick_loc) F(script_onclick_obj) F(script_onclick_player) \
    F(script_ground_items_overlay) F(active_obj) F(active_obj_valid) F(stockmarket) \
    F(hiscore_error) F(hiscore_source_mode) F(world_entity_draw_limit) F(window_mode) \
    F(default_window_mode) F(default_window_mode_from_script) F(window_mode_dirty) \
    F(client_layout_mode) F(client_layout_dirty) F(script_settings_client_mode) \
    F(script_settings_client_apply) F(varbit_settings_last_changed) \
    F(settings_action_id) F(settings_action_value) F(settings_action_count) \
    F(settings_mirror_kind) F(settings_mirror_id) F(settings_mirror_value) F(settings_mirror_count) \
    F(settings_mirror_root_script) F(settings_colour_setting) F(settings_colour_varp) \
    F(settings_colour_count) F(script_settings_colour_click) F(script_settings_colour_get) \
    F(settings_colour_request) F(settings_colour_pending) F(settings_number_setting) \
    F(settings_number_varp) F(settings_number_count) F(script_settings_number_click) \
    F(script_settings_number_get) F(settings_number_request) F(settings_number_pending) \
    F(varbit_ground_items_enabled) F(varbit_ground_items_modifier_key) F(cam_follow_height) \
    F(top_interface_id) F(volume_music) F(volume_sounds) F(volume_area_sounds) F(game_options) \
    F(device_options) F(audio_settings_dirty) F(minimap_zoom) F(logout_requested) \
    F(keyboard_request) F(close_modal_requested) F(resume_pausebutton_component_id) \
    F(viewport_zoom) F(viewport_zoom_max) F(viewport_zoom_near) F(viewport_zoom_far) \
    F(viewport_fov_min) F(viewport_fov_max_clamp) F(viewport_aspect_min) F(viewport_aspect_max) \
    F(client_scale_dirty) F(cam_yaw) F(cam_angle_x) F(cam_angle_y) F(cam_angle_forced) \
    F(inv_transmit_hook_count) F(var_transmit_hook_count) F(stat_transmit_hook_count) \
    F(widgets_loaded_dirty) F(var_transmit_dirty) F(inv_transmit_dirty) F(stat_transmit_dirty) \
    F(stat_changed_ids) F(stat_changed_count) F(stat_changed_all) F(misc_transmit_dirty) \
    F(friend_transmit_dirty) F(clan_transmit_dirty) F(stock_transmit_dirty) \
    F(active_offers_transmit_dirty) F(clan_settings_transmit_dirty) F(clan_channel_transmit_dirty) \
    F(chat_transmit_dirty) F(inv_changed_ids) F(inv_changed_count) F(inv_changed_all) \
    F(var_changed_ids) F(var_changed_count) F(var_changed_all) F(var_change_serial) \
    F(inv_change_serial) F(stat_change_serial) F(var_changed_ring) F(inv_changed_ring)        \
    F(item_search_count) F(item_search_index) \
    F(db_find_count) F(db_find_cursor) F(social_send) F(social_send_count) F(social_send_head) \
    F(call_on_resize_count) F(call_on_resize_head) F(trigger_op_count) F(trigger_op_head) F(sound) \
    F(sound_count) F(sound_head) F(triggeroplocal_count) F(triggeroplocal_head)

/* The world's, mirrored into the host every tick for the scripts that read
 * it: restored with the rest (a script run before the next mirror reads the
 * checkpoint's), not compared (the world is not in a checkpoint). */
#define RS_CS2_HOST_CKPT_WORLD_FIELDS(F) F(local_coord) F(local_pid) F(dest_coord) F(hover_coord)

#define RS_CS2_HOST_CKPT_LIVE_FIELDS(F)                                                            \
    F(run_task_pool) F(timer_task_pool) F(wait_task_pool) F(timer_fires_pending) F(trigger_lists)  \
    F(tree)F(provider) F(invs) F(varps) F(stats) F(social) F(chat) F(chat_filter_mode) F(bridge)  \
    F(events_override_for_component) F(events_user) F(if_written) F(if_written_user)               \
    F(script_callback) F(script_callback_user) F(script_callback_running) F(loc_at_coord)          \
    F(item_search) F(item_search_user)                                                             \
    F(coord_in_scene) F(player_slot_by_name) F(worldentity_config_name) F(npc_by_uid)               \
    F(widget_model_continuation) F(widget_npc_head_continuation) F(widget_model_direct)            \
    F(widget_obj_icon_continuation) F(widget_loc_model_continuation)                               \
    F(widget_obj_model_continuation) F(pack_models_continuation) F(widget_visual_cancel)           \
    F(worldmap_continuation)                                                                       \
    F(assets) F(player_route) F(objs_on_coord) F(world_user) F(varcs) F(loot) F(worldmap) F(viewport_w)      \
    F(viewport_h) F(battery_percent) F(battery_charging) F(network_kind) F(renderer_active)        \
    F(renderer_available) F(renderer_refused) F(renderer_default) F(renderer_launch_flagged) F(renderer_picked) F(renderer_page_request) \
    F(safe_area_px) F(safe_area_window_w) F(safe_area_window_h) F(mouse_x) F(mouse_y)              \
    F(event_mouse_x) F(event_mouse_y) F(event_drag_target_id) F(event_drag_target_child_index)     \
    F(event_key_typed) F(event_key_pressed) F(event_op_index) F(event_op_subindex)                 \
    F(osrs_key_held) F(osrs_key_pressed) F(trace_script_id) F(has_pending) F(pending)              \
    F(client.last_input_ms) F(client.now_ms)

/* The hook tables are copied to their count, not their capacity (a table of
 * 512 records is megabytes); the restored table grows again on demand. */
static void
rs_cs2_host_ckpt_dup_deep(
    struct RS_CS2Host* dst,
    struct RS_CS2Host const* src)
{
    struct ToriMem_Group* g = ToriMem_Script();
    struct RS_ClanStore* clan;
    struct RS_GroupStore* groups;

    /* The two stores have their own checkpoint copies; borrow the result. */
    clan = RS_ClanStore_CheckpointTake(&src->clan);
    dst->clan = *clan;
    ToriMem_Free(ToriMem_Session(), clan);
    groups = RS_GroupStore_CheckpointTake(&src->groups);
    dst->groups = *groups;
    ToriMem_Free(ToriMem_Assets(), groups);
    dst->trading_post.offers =
        Ckpt_Dup(g, src->trading_post.offers, (size_t)src->trading_post.cap * sizeof(src->trading_post.offers[0]));
    dst->inv_transmit_hooks = Ckpt_Dup(
        g, src->inv_transmit_hooks, (size_t)src->inv_transmit_hook_count * sizeof(src->inv_transmit_hooks[0]));
    dst->inv_transmit_hook_cap = src->inv_transmit_hook_count;
    dst->var_transmit_hooks = Ckpt_Dup(
        g, src->var_transmit_hooks, (size_t)src->var_transmit_hook_count * sizeof(src->var_transmit_hooks[0]));
    dst->var_transmit_hook_cap = src->var_transmit_hook_count;
    dst->stat_transmit_hooks = Ckpt_Dup(
        g, src->stat_transmit_hooks, (size_t)src->stat_transmit_hook_count * sizeof(src->stat_transmit_hooks[0]));
    dst->stat_transmit_hook_cap = src->stat_transmit_hook_count;
    dst->item_search_results =
        Ckpt_Dup(g, src->item_search_results, (size_t)src->item_search_cap * sizeof(int));
    dst->db_find_rows = Ckpt_Dup(g, src->db_find_rows, (size_t)src->db_find_count * sizeof(int));
    /* NULL for a CS1 revision's host, which Ckpt_Dup keeps NULL. */
    dst->tables = Ckpt_Dup(g, src->tables, sizeof(*src->tables));
    /* NULL until the first if_scripttrigger made the ring. */
    dst->triggeroplocal = Ckpt_Dup(
        g, src->triggeroplocal, (size_t)RS_CS2_HOST_TRIGGEROPLOCAL_MAX * sizeof(src->triggeroplocal[0]));
}

static void
rs_cs2_host_ckpt_free_deep(struct RS_CS2Host* host)
{
    struct ToriMem_Group* g = ToriMem_Script();

    RS_ClanStore_Free(&host->clan);
    RS_GroupStore_Free(&host->groups);
    ToriMem_Free(g, host->trading_post.offers);
    ToriMem_Free(g, host->inv_transmit_hooks);
    ToriMem_Free(g, host->var_transmit_hooks);
    ToriMem_Free(g, host->stat_transmit_hooks);
    ToriMem_Free(g, host->item_search_results);
    ToriMem_Free(g, host->db_find_rows);
    ToriMem_Free(g, host->tables);
    ToriMem_Free(g, host->triggeroplocal);
    host->trading_post.offers = NULL;
    host->inv_transmit_hooks = NULL;
    host->var_transmit_hooks = NULL;
    host->stat_transmit_hooks = NULL;
    host->item_search_results = NULL;
    host->db_find_rows = NULL;
    host->tables = NULL;
    host->triggeroplocal = NULL;
}

struct RS_CS2Host*
RS_CS2Host_CheckpointTake(struct RS_CS2Host const* host)
{
    struct RS_CS2Host* cp;

    assert(host);
    /* A host request in flight belongs to a script that is not finished
     * (ReplayCheckpoint_CanTake refuses that moment). */
    assert(!host->has_pending);
    cp = ToriMem_Memdup(ToriMem_Script(), host, sizeof(*cp));
    assert(cp);
    rs_cs2_host_ckpt_dup_deep(cp, host);
    /* The pools hold the live host's finished tasks, not the copy's. */
    memset(&cp->run_task_pool, 0, sizeof(cp->run_task_pool));
    memset(&cp->timer_task_pool, 0, sizeof(cp->timer_task_pool));
    memset(&cp->wait_task_pool, 0, sizeof(cp->wait_task_pool));
    /* The live host owns the trigger lists; the copy's hooks borrow them,
     * which is safe because a list is never freed before RS_CS2Host_Free. */
    memset(&cp->trigger_lists, 0, sizeof(cp->trigger_lists));
    return cp;
}

void
RS_CS2Host_CheckpointRestore(
    struct RS_CS2Host* host,
    struct RS_CS2Host const* cp)
{
    struct RS_CS2Host* live;

    assert(host);
    assert(cp);
    assert(!host->has_pending);
    live = ToriMem_Memdup(ToriMem_Script(), host, sizeof(*live));
    assert(live);
    rs_cs2_host_ckpt_free_deep(host);
    memcpy(host, cp, sizeof(*host));
    rs_cs2_host_ckpt_dup_deep(host, cp);
#define RS_CS2_HOST_CKPT_KEEP(f) memcpy(&host->f, &live->f, sizeof(host->f));
    RS_CS2_HOST_CKPT_LIVE_FIELDS(RS_CS2_HOST_CKPT_KEEP)
#undef RS_CS2_HOST_CKPT_KEEP
    ToriMem_Free(ToriMem_Script(), live);
}

void
RS_CS2Host_CheckpointFree(struct RS_CS2Host* cp)
{
    if( !cp )
        return;
    rs_cs2_host_ckpt_free_deep(cp);
    ToriMem_Free(ToriMem_Script(), cp);
}

size_t
RS_CS2Host_CheckpointBytes(struct RS_CS2Host const* cp)
{
    assert(cp);
    return sizeof(*cp) + RS_ClanStore_CheckpointBytes(&cp->clan) - sizeof(cp->clan) +
           RS_GroupStore_CheckpointBytes(&cp->groups) - sizeof(cp->groups) +
           (size_t)cp->trading_post.cap * sizeof(cp->trading_post.offers[0]) +
           (size_t)cp->inv_transmit_hook_count * sizeof(cp->inv_transmit_hooks[0]) +
           (size_t)cp->var_transmit_hook_count * sizeof(cp->var_transmit_hooks[0]) +
           (size_t)cp->stat_transmit_hook_count * sizeof(cp->stat_transmit_hooks[0]) +
           (size_t)cp->item_search_cap * sizeof(int) + (size_t)cp->db_find_count * sizeof(int) +
           (cp->tables ? sizeof(*cp->tables) : 0) +
           (cp->triggeroplocal ? (size_t)RS_CS2_HOST_TRIGGEROPLOCAL_MAX * sizeof(cp->triggeroplocal[0]) : 0);
}

/* A node ref names the same node in two runs when its index does: the
 * incarnation is a process-wide serial, so a node created after a restore
 * carries a new one for the same slot. */
static int
rs_cs2_host_ckpt_ref_eq(
    struct UITreeNodeRef a,
    struct UITreeNodeRef b)
{
    return a.tree_instance == b.tree_instance && a.index == b.index;
}

/* The three transmit-hook records share a shape. */
#define RS_CS2_HOST_CKPT_HOOK_EQ(fn, type)                                                         \
    static int fn(type const* a, type const* b)                                                    \
    {                                                                                              \
        if( a->component_id != b->component_id || !rs_cs2_host_ckpt_ref_eq(a->ref, b->ref) ||       \
            a->script_id != b->script_id || a->int_arg_count != b->int_arg_count ||                \
            a->str_arg_mask != b->str_arg_mask || a->str_arg_count != b->str_arg_count ||          \
            a->trigger_count != b->trigger_count || a->last_seen_serial != b->last_seen_serial ||  \
            a->pending_unhide != b->pending_unhide )                                               \
            return 0;                                                                              \
        for( int i = 0; i < a->int_arg_count; i++ )                                                \
            if( a->int_args[i] != b->int_args[i] )                                                 \
                return 0;                                                                          \
        for( int i = 0; i < a->str_arg_count && i < CS2VM_SETON_STR_ARG_MAX; i++ )                 \
            if( strcmp(a->str_args[i], b->str_args[i]) != 0 )                                      \
                return 0;                                                                          \
        for( int i = 0; i < a->trigger_count; i++ )                                                \
            if( a->trigger_ids[i] != b->trigger_ids[i] )                                           \
                return 0;                                                                          \
        return 1;                                                                                  \
    }
RS_CS2_HOST_CKPT_HOOK_EQ(rs_cs2_host_ckpt_inv_hook_eq, struct RS_CS2InvTransmitHook)
RS_CS2_HOST_CKPT_HOOK_EQ(rs_cs2_host_ckpt_var_hook_eq, struct RS_CS2VarTransmitHook)
RS_CS2_HOST_CKPT_HOOK_EQ(rs_cs2_host_ckpt_stat_hook_eq, struct RS_CS2StatTransmitHook)
#undef RS_CS2_HOST_CKPT_HOOK_EQ

int
RS_CS2Host_CheckpointEqual(
    struct RS_CS2Host const* a,
    struct RS_CS2Host const* b,
    char* why,
    int why_cap)
{
    assert(a);
    assert(b);
#define RS_CS2_HOST_CKPT_CMP(f) CKPT_EQ_FIELD(a, b, f, why, why_cap);
    RS_CS2_HOST_CKPT_PLAIN_FIELDS(RS_CS2_HOST_CKPT_CMP)
#undef RS_CS2_HOST_CKPT_CMP
    {
        /* The client-state block, less the two wall clocks in it. */
        struct RS_CS2ClientState ca;
        struct RS_CS2ClientState cb;

        /* memcpy, not assignment: the padding has to come along too. */
        memcpy(&ca, &a->client, sizeof(ca));
        memcpy(&cb, &b->client, sizeof(cb));
        ca.last_input_ms = cb.last_input_ms = 0;
        ca.now_ms = cb.now_ms = 0;
        ca.idle_timeout_ms = cb.idle_timeout_ms = 0;
        if( memcmp(&ca, &cb, sizeof(ca)) != 0 )
        {
            Ckpt_Why(why, why_cap, "client (RS_CS2ClientState)");
            return 0;
        }
    }
    if( !a->tables != !b->tables )
    {
        Ckpt_Why(why, why_cap, "tables (made in one, not the other)");
        return 0;
    }
    if( a->tables )
    {
        CKPT_EQ_FIELD(a->tables, b->tables, highlight, why, why_cap);
        CKPT_EQ_FIELD(a->tables, b->tables, clientop, why, why_cap);
        CKPT_EQ_FIELD(a->tables, b->tables, overlay, why, why_cap);
        CKPT_EQ_FIELD(a->tables, b->tables, friends_chat, why, why_cap);
        CKPT_EQ_FIELD(a->tables, b->tables, objunlock_present, why, why_cap);
        CKPT_EQ_FIELD(a->tables, b->tables, objunlock_words, why, why_cap);
    }
    if( !RS_ClanStore_CheckpointEqual(&a->clan, &b->clan, why, why_cap) )
        return 0;
    if( !RS_GroupStore_CheckpointEqual(&a->groups, &b->groups, why, why_cap) )
        return 0;
    CKPT_EQ_INT(a, b, trading_post.present, why, why_cap);
    CKPT_EQ_INT(a, b, trading_post.obj, why, why_cap);
    CKPT_EQ_INT(a, b, trading_post.sell, why, why_cap);
    CKPT_EQ_INT(a, b, trading_post.count, why, why_cap);
    CKPT_EQ_INT(a, b, trading_post.clock_offset_ms, why, why_cap);
    for( int i = 0; i < a->trading_post.count; i++ )
    {
        struct RS_CS2TradingPostOffer const* oa = &a->trading_post.offers[i];
        struct RS_CS2TradingPostOffer const* ob = &b->trading_post.offers[i];

        if( strcmp(oa->name, ob->name) != 0 || strcmp(oa->previous_name, ob->previous_name) != 0 ||
            oa->world != ob->world || oa->time_ms != ob->time_ms || oa->price != ob->price ||
            oa->count != ob->count )
        {
            Ckpt_Why(why, why_cap, "trading_post.offers[%d]", i);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, inv_transmit_hook_count, why, why_cap);
    for( int i = 0; i < a->inv_transmit_hook_count; i++ )
    {
        if( !rs_cs2_host_ckpt_inv_hook_eq(&a->inv_transmit_hooks[i], &b->inv_transmit_hooks[i]) )
        {
            Ckpt_Why(why, why_cap, "inv_transmit_hooks[%d] (component %d script %d)", i,
                     a->inv_transmit_hooks[i].component_id, a->inv_transmit_hooks[i].script_id);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, var_transmit_hook_count, why, why_cap);
    for( int i = 0; i < a->var_transmit_hook_count; i++ )
    {
        if( !rs_cs2_host_ckpt_var_hook_eq(&a->var_transmit_hooks[i], &b->var_transmit_hooks[i]) )
        {
            struct RS_CS2VarTransmitHook const* ha = &a->var_transmit_hooks[i];
            struct RS_CS2VarTransmitHook const* hb = &b->var_transmit_hooks[i];

            for( int k = 0; k < ha->int_arg_count && k < hb->int_arg_count; k++ )
                if( ha->int_args[k] != hb->int_args[k] )
                {
                    Ckpt_Why(why, why_cap, "var_transmit_hooks[%d] (component %d script %d) int arg %d: %d != %d", i,
                             ha->component_id, ha->script_id, k, ha->int_args[k], hb->int_args[k]);
                    return 0;
                }
            for( int k = 0; k < ha->str_arg_count && k < CS2VM_SETON_STR_ARG_MAX; k++ )
                if( strcmp(ha->str_args[k], hb->str_args[k]) != 0 )
                {
                    Ckpt_Why(why, why_cap, "var_transmit_hooks[%d] (component %d script %d) str arg %d: \"%s\" != \"%s\"",
                             i, ha->component_id, ha->script_id, k, ha->str_args[k], hb->str_args[k]);
                    return 0;
                }
            for( int k = 0; k < ha->trigger_count && k < hb->trigger_count; k++ )
                if( ha->trigger_ids[k] != hb->trigger_ids[k] )
                {
                    Ckpt_Why(why, why_cap, "var_transmit_hooks[%d] (component %d) trigger %d: %d != %d", i,
                             ha->component_id, k, ha->trigger_ids[k], hb->trigger_ids[k]);
                    return 0;
                }
            {
                unsigned char const* pa = (unsigned char const*)ha;
                unsigned char const* pb = (unsigned char const*)hb;
                size_t first = 0;

                while( first < sizeof(*ha) && pa[first] == pb[first] )
                    first++;
                Ckpt_Why(why, why_cap, "var_transmit_hooks[%d] first byte %zu of %zu (ref at %zu, str_args at %zu, "
                         "triggers at %zu)", i, first, sizeof(*ha), offsetof(struct RS_CS2VarTransmitHook, ref),
                         offsetof(struct RS_CS2VarTransmitHook, str_args),
                         offsetof(struct RS_CS2VarTransmitHook, trigger_ids));
            }
            if( ha->ref.tree_instance != hb->ref.tree_instance )
            {
                Ckpt_Why(why, why_cap, "var_transmit_hooks[%d] (component %d) tree %llu != %llu", i, ha->component_id,
                         (unsigned long long)ha->ref.tree_instance, (unsigned long long)hb->ref.tree_instance);
                return 0;
            }
            if( ha->trigger_count != hb->trigger_count || ha->str_arg_mask != hb->str_arg_mask ||
                ha->str_arg_count != hb->str_arg_count || ha->int_arg_count != hb->int_arg_count )
            {
                Ckpt_Why(why, why_cap, "var_transmit_hooks[%d] (component %d) counts: triggers %d/%d str %d/%d int %d/%d",
                         i, ha->component_id, ha->trigger_count, hb->trigger_count, ha->str_arg_count,
                         hb->str_arg_count, ha->int_arg_count, hb->int_arg_count);
                return 0;
            }
            Ckpt_Why(why, why_cap,
                     "var_transmit_hooks[%d] (component %d script %d; ref %d/%d, serial %u/%u, unhide %d/%d, "
                     "script %d)",
                     i, a->var_transmit_hooks[i].component_id, a->var_transmit_hooks[i].script_id,
                     a->var_transmit_hooks[i].ref.index, b->var_transmit_hooks[i].ref.index,
                     a->var_transmit_hooks[i].last_seen_serial, b->var_transmit_hooks[i].last_seen_serial,
                     a->var_transmit_hooks[i].pending_unhide, b->var_transmit_hooks[i].pending_unhide,
                     b->var_transmit_hooks[i].script_id);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, stat_transmit_hook_count, why, why_cap);
    for( int i = 0; i < a->stat_transmit_hook_count; i++ )
    {
        if( !rs_cs2_host_ckpt_stat_hook_eq(&a->stat_transmit_hooks[i], &b->stat_transmit_hooks[i]) )
        {
            Ckpt_Why(why, why_cap, "stat_transmit_hooks[%d] (component %d script %d)", i,
                     a->stat_transmit_hooks[i].component_id, a->stat_transmit_hooks[i].script_id);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, item_search_count, why, why_cap);
    for( int i = 0; i < a->item_search_count; i++ )
        if( a->item_search_results[i] != b->item_search_results[i] )
        {
            Ckpt_Why(why, why_cap, "item_search_results[%d]", i);
            return 0;
        }
    CKPT_EQ_INT(a, b, db_find_count, why, why_cap);
    for( int i = 0; i < a->db_find_count; i++ )
        if( a->db_find_rows[i] != b->db_find_rows[i] )
        {
            Ckpt_Why(why, why_cap, "db_find_rows[%d]", i);
            return 0;
        }
    for( int i = 0; i < RS_CS2_HOST_CALL_ON_RESIZE_MAX; i++ )
        if( !rs_cs2_host_ckpt_ref_eq(a->call_on_resize[i], b->call_on_resize[i]) )
        {
            Ckpt_Why(why, why_cap, "call_on_resize[%d]", i);
            return 0;
        }
    CKPT_EQ_INT(a, b, call_on_resize_count, why, why_cap);
    CKPT_EQ_INT(a, b, call_on_resize_head, why, why_cap);
    for( int i = 0; i < RS_CS2_HOST_TRIGGER_OP_MAX; i++ )
        if( a->trigger_op[i].component_id != b->trigger_op[i].component_id ||
            a->trigger_op[i].op_index != b->trigger_op[i].op_index ||
            !rs_cs2_host_ckpt_ref_eq(a->trigger_op[i].ref, b->trigger_op[i].ref) )
        {
            Ckpt_Why(why, why_cap, "trigger_op[%d]", i);
            return 0;
        }
    CKPT_EQ_INT(a, b, trigger_op_count, why, why_cap);
    CKPT_EQ_INT(a, b, trigger_op_head, why, why_cap);
    if( !a->triggeroplocal != !b->triggeroplocal )
    {
        Ckpt_Why(why, why_cap, "triggeroplocal (made in one, not the other)");
        return 0;
    }
    for( int i = 0; a->triggeroplocal && i < RS_CS2_HOST_TRIGGEROPLOCAL_MAX; i++ )
    {
        struct RS_CS2TriggerOpLocal const* ta = &a->triggeroplocal[i];
        struct RS_CS2TriggerOpLocal const* tb = &b->triggeroplocal[i];

        if( ta->component_id != tb->component_id || !rs_cs2_host_ckpt_ref_eq(ta->ref, tb->ref) ||
            ta->sub != tb->sub || ta->crc != tb->crc || ta->child != tb->child ||
            strcmp(ta->signature, tb->signature) != 0 || memcmp(ta->values, tb->values, sizeof(ta->values)) != 0 )
        {
            Ckpt_Why(why, why_cap, "triggeroplocal[%d]", i);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, triggeroplocal_count, why, why_cap);
    CKPT_EQ_INT(a, b, triggeroplocal_head, why, why_cap);
    return 1;
}
