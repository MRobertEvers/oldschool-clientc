/*
 * quest-driver: interfaces, tabs, the npc/loc/obj pools, keys, text and screenshots.
 *
 * Owner: verbs-ui (docs/archive/2026-09/ARCHITECT.md). Nobody else defines a function in this
 * file, and this file defines no function declared under another owner's
 * block in src/plugin/torirs_plugin_drive.h.
 *
 * D3: mount liveness is UITree_GroupPresent. interface_parents is CS2-only
 * and the dat1 lane mounts through CreateTask_SlotMount without ever writing
 * it. D4: modal_host_uid is initialised to -1, set on open and NEVER cleared
 * on close, so DriveUi_ModalLive re-verifies rather than testing non-zero --
 * here that re-verify is UITree_InterfaceParentFind on the exact uid
 * modal_host_uid names (D3's objection is to using interface_parents to find
 * a mount by NAME, which it cannot do; keyed by the uid we already hold, it
 * is exactly what the table is for).
 * D2: ui.invoke is app_plugin_if_click, not RS_CS2_PickOp.
 * This group also owns App_SetCameraPose, App_LocalPlayerIdle and the mount
 * liveness helper in src/app/app_plugin_api.c, which verbs-pointer calls.
 *
 * Four seams here reach outside this file, and all four are wired now:
 * DriveUi_IfClick/DriveUi_Tab go through App_PluginDriveIfClick /
 * App_PluginDriveTabSelect (app.h), the test-only exports of the raw
 * dispatchers -- the gated api_* path refuses a coroutine resumed on a bare
 * frame tick, and plan 5.8/U9 says the test module may call the seam directly.
 * DriveUi_Key/DriveUi_Text push onto the bus PluginDriveCore_CmdBus() hands
 * back, which content_test.c sets once a frame beside the embed pointer.
 */

#include "telemetry/telemetry.h"
#include "plugin/torirs_plugin_drive.h"
#include "world/world.h"

#if defined(TORIRS_EMBED_SERVER) && TORIRS_EMBED_SERVER

#include "app.h"
#include "cmd/cmdbus.h"
#include "input/torirs_keymap.h"
#include "plugin/torirs_plugin_lua.h"
#include "mem/torirs_mem.h"

#include "lauxlib.h"
#include "lua.h"
#include "engine/world_builder/world_builder.h"
#include "plugin/torirs_drive_plan_lua.h"
#include "plugin/torirs_drive_cox_lua.h"
#include "torirsserver/torirs_server.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum DriveResult
DriveUi_GroupPresent(struct App* app, int interface_id, int* out_present)
{
    assert(app);
    assert(out_present);
    *out_present = app->tree ? UITree_GroupPresent(app->tree, interface_id) : 0;
    return DRIVE_OK;
}

enum DriveResult
DriveUi_Component(struct App* app, char const* symbol, int sub, int* out_component_id)
{
    enum DriveResult symbol_result;
    int component_id;
    int32_t idx;

    assert(app);
    assert(symbol);
    assert(out_component_id);

    *out_component_id = -1;
    /* An unknown content symbol is the test author's typo or a symbol this
     * pack does not have -- DRIVE_NO_ROW, matching ui.widget's own declared
     * result set (plan 5.8: ok / no_row / not_visible). */
    symbol_result = DriveSymbol_Lookup(DRIVE_SYMBOL_COMPONENT, symbol, &component_id);
    if( symbol_result != DRIVE_OK )
        return DRIVE_NO_ROW;
    if( !app->tree )
        return DRIVE_NOT_VISIBLE;
    /* content_test.c:138-146 verbatim (the `widget()` helper), minus the
     * cache lookup this function's caller already did through DriveSymbol_Lookup. */
    idx = UITree_FindByComponentId(app->tree, component_id);
    if( idx >= 0 && sub >= 0 )
        idx = UITree_FindChildBySubid(app->tree, idx, component_id, sub);
    if( idx < 0 )
        return DRIVE_NOT_VISIBLE;
    *out_component_id = UITree_CompComponentId(app->tree, idx);
    return DRIVE_OK;
}

/*
 * The pose a MODEL component is drawn with right now: the three angles, the
 * zoom and the spin speeds IF_SETANGLE / IF_SETROTATESPEED (and the cache's
 * modelxan/modelyan/modelzoom before them) left in the tree.
 *
 * The read the server's if_setangle needed a witness for: the packet reaching
 * the wire proves the server half, and only the client's own component proves
 * the apply (rs_gameproto_exec.c -> UITree_ApplyModelAngle). A component that
 * is not a model has no pose, and says so -- REFUSED, not a row of zeroes.
 */
struct DriveUiModelPose
{
    int component_id;
    int model;
    int xan;
    int yan;
    int zan;
    int zoom;
    int rotate_x_speed;
    int rotate_y_speed;
};

static enum DriveResult
drive_ui_model_pose(
    struct App* app,
    char const* symbol,
    int sub,
    struct DriveUiModelPose* out)
{
    int c;
    int component_id;
    int32_t idx;

    assert(app);
    assert(symbol);
    assert(out);

    memset(out, 0, sizeof(*out));
    if( DriveSymbol_Lookup(DRIVE_SYMBOL_COMPONENT, symbol, &component_id) != DRIVE_OK )
        return DRIVE_NO_ROW;
    if( !app->tree )
        return DRIVE_NOT_VISIBLE;
    idx = UITree_FindByComponentId(app->tree, component_id);
    if( idx >= 0 && sub >= 0 )
        idx = UITree_FindChildBySubid(app->tree, idx, component_id, sub);
    if( idx < 0 )
        return DRIVE_NOT_VISIBLE;
    c = idx;
    if( UITree_CompType(app->tree, c) != UIELEM_RS_MODEL )
        return DRIVE_REFUSED;
    out->component_id = UITree_CompComponentId(app->tree, c);
    out->model = UITree_CompRsModel(app->tree, c)->gamecache_model_id;
    out->xan = UITree_CompRsModel(app->tree, c)->xan;
    out->yan = UITree_CompRsModel(app->tree, c)->yan;
    out->zan = UITree_CompRsModel(app->tree, c)->zan;
    out->zoom = UITree_CompRsModel(app->tree, c)->zoom;
    out->rotate_x_speed = UITree_CompRsModel(app->tree, c)->rotate_x_speed;
    out->rotate_y_speed = UITree_CompRsModel(app->tree, c)->rotate_y_speed;
    return DRIVE_OK;
}

enum DriveResult
DriveUi_IfClick(struct App* app, int64_t widget, int op)
{
    int component_id = (int)(int32_t)(widget & 0xffffffff);
    int32_t node;

    assert(app);
    /*
     * The ONE dispatcher every real click reaches, via the test-only export
     * App_PluginDriveIfClick (app.h). Reimplementing app_plugin_click_node's
     * ninety lines here would give the driver a second, divergent copy of the
     * press path, which is the one thing a test harness must never have: it
     * would pass while the real click broke.
     */
    if( op < 0 || op > 10 )
        return DRIVE_REFUSED;
    /* A child's handle presses that child's own node (its own onop, its own
     * events), through the same node press every click reaches. */
    if( (widget >> 32) != 0 )
    {
        if( !app->tree )
            return DRIVE_NOT_VISIBLE;
        node = PluginDrive_HandleNode(app->tree, widget);
        if( node < 0 )
            return DRIVE_NOT_VISIBLE;
        return App_PluginDriveIfClickNode(app, node, op) ? DRIVE_OK : DRIVE_REFUSED;
    }
    return App_PluginDriveIfClick(app, component_id, op) ? DRIVE_OK : DRIVE_REFUSED;
}

enum DriveResult
DriveUi_Tab(struct App* app, int tab_number)
{
    assert(app);
    /* app_plugin_tab_select already branches CS2 vs dat1 internally, so this
     * needs no lane handling of its own. It answers 0 for a tab this frame has
     * nothing on, which is a refusal a test should see rather than a silent
     * no-op. */
    if( tab_number < 0 )
        return DRIVE_REFUSED;
    return App_PluginDriveTabSelect(app, tab_number) ? DRIVE_OK : DRIVE_REFUSED;
}

enum DriveResult
DriveUi_TabByName(struct App* app, char const* name, int* out_tab_number)
{
    int number;

    assert(app);
    assert(name);
    assert(out_tab_number);

    *out_tab_number = -1;
    /* RevConfigRefs_Get answers -1 for "this revision does not have that",
     * which folds the two sources plan 5.8 names -- an explicit [tabs] row
     * and the [role:panel_<name>] derivation -- into one table already
     * built at boot (RevConfigRefs_AddItems, revconfig_refs.c:refs_add_tab_
     * from_panel_role): nothing here re-derives either. */
    number = RevConfigRefs_Get(&app->revconfig_refs, "tab", name);
    if( number < 0 )
        return DRIVE_NO_ROW;
    *out_tab_number = number;
    return DRIVE_OK;
}

enum DriveResult
DriveUi_ModalLive(struct App* app, int* out_live)
{
    assert(app);
    assert(out_live);
    *out_live = 0;
    if( RS_UISlots_ModalHost(&app->slots) >= 0 && app->tree &&
        UITree_InterfaceParentFind(app->tree, RS_UISlots_ModalHost(&app->slots)) >= 0 )
        *out_live = 1;
    return DRIVE_OK;
}

enum DriveResult
DriveUi_MenuRect(
    struct App* app,
    int has_point,
    int point_x,
    int point_y,
    int* out_visible,
    int* out_x,
    int* out_y,
    int* out_width,
    int* out_height,
    int* out_hit)
{
    struct UIMinimenu const* menu;

    assert(app);
    assert(out_visible);
    assert(out_x);
    assert(out_y);
    assert(out_width);
    assert(out_height);
    assert(out_hit);
    menu = app->world_views.frame->minimenu;
    *out_visible = menu->visible ? 1 : 0;
    if( !menu->visible )
        return DRIVE_OK;
    *out_x = menu->x;
    *out_y = menu->y;
    *out_width = menu->width;
    *out_height = menu->height;
    *out_hit = has_point ? UIMinimenu_HitOption(menu, point_x, point_y) : -2;
    return DRIVE_OK;
}

/* ------------------------------------------------------------- pool walks */

/* <col=RRGGBB>...</col> comes off WorldEntity_NPC.name wholesale: strip every
 * bracketed run rather than special-casing "col", matching the one grammar
 * this field is documented to carry (entity_npc.h:41-43). An unterminated
 * '<' is left as plain text -- the same rule game/rs_game_events.c's private
 * strip_markup uses, restated here because that function is not exported and
 * this group owns no file that could export it. */
static void
drive_ui_strip_tags(char const* in, char* out, size_t out_cap)
{
    size_t at = 0;

    assert(in);
    assert(out);
    assert(out_cap > 0);

    while( *in && at < out_cap - 1 )
    {
        if( *in == '<' )
        {
            char const* close = strchr(in, '>');
            if( close )
            {
                in = close + 1;
                continue;
            }
        }
        out[at++] = *in++;
    }
    out[at] = '\0';
}

/* Chebyshev tile distance: the "radius" a click/target verb states is a
 * square the way the client's own interaction range checks are (route
 * approach, not line-of-sight), and it is cheap to filter and to reason
 * about from a test. radius <= 0 is "the whole pool", per this group's own
 * header banner. */
/* How many ids one loc read may match (DriveLocQuery): a multiloc family's
 * slots, a symbol and its variants. */
#define DRIVE_UI_LOC_QUERY_IDS 256

/* TORIRS_DRIVE_DEBUG, read once: the walks below ask it per pool entry, and a
 * getenv is a linear scan of the environment under a lock. */
static int
drive_ui_debug(void)
{
    static int on = -1;
    if( on < 0 )
        on = ToriTelemetry_DebugEnv("TORIRS_DRIVE_DEBUG") != NULL;
    return on;
}

static int
drive_ui_within_radius(int ax, int az, int bx, int bz, int radius)
{
    int dx = ax - bx;
    int dz = az - bz;
    if( dx < 0 )
        dx = -dx;
    if( dz < 0 )
        dz = -dz;
    return radius <= 0 || (dx <= radius && dz <= radius);
}

static long
drive_ui_distance2(int ax, int az, int bx, int bz)
{
    long dx = ax - bx;
    long dz = az - bz;
    return dx * dx + dz * dz;
}

/* app_wev.c's "an aboard actor pushed out through its hull" -- the one
 * transform the client itself applies before anything main-world reads an
 * aboard actor's position (the minimap centre, app_minimap.c; the camera
 * focus, app_camera.c). Non-static there and declared only in the
 * layer-private app_internal.h, so declared here the way
 * torirs_plugin_drive_pointer.c declares its app-layer seams. */
extern int app_wev_actor_root_fine(
    struct App* app,
    struct WorldEntityFacet_ViewPlacement const* placement,
    int* out_fx,
    int* out_fz);

/*
 * The ROOT tile the npc and obj pool reads measure their radius from, and
 * rank "nearest" by.
 *
 * Ashore that is App_LocalPlayerTiles' own tile. ABOARD it is not: a rider's
 * grid position is VIEW-LOCAL (entity_facets.h, WorldEntityFacet_ViewPlacement
 * home_view -- the route arrays cannot carry deck staging tiles), so base +
 * grid is a tile near the scene's corner that no pool entry is anywhere near,
 * while the npcs and ground stacks the rider can see sit in the root pool at
 * root tiles round the hull. Measured (build/quest_gate/
 * parity1p_pryingtimes_probe): hull 3073,2984, the Prying Times drink troll at
 * 3074,2984 on the rider's own deck, rider origin read as 3027,2939 -> "outside
 * radius 30". So aboard, the origin is the rider pushed out through the hull
 * with the client's own transform (app_wev_actor_root_fine); it answers 0 --
 * origin untouched -- whenever the player is not in a live root-parented
 * view, which is every ashore frame.
 *
 * The placement is the rider's DRAW point, not route[0]'s whole tile; a radius
 * filter and a nearest-first ranking cannot tell the difference, and the
 * alternative is a second copy of the deck-box math.
 */
static struct WorldEntity_Player*
drive_ui_local_player(struct App* app)
{
    int world_idx;

    assert(app);
    assert(app->world);
    /* Mirrors app_world_query.c's app_local_player (app-layer-private), as
     * torirs_plugin_drive_pointer.c's drive_pointer_local_player does. */
    if( !RS_EntitySync_FindPlayer(
            &app->esync, app->esync.local_pid >= 0 ? app->esync.local_pid : 2047, &world_idx, NULL) )
        return NULL;
    return World_EntityPoolGet(&app->world->entities.player, world_idx);
}

static int
drive_ui_search_origin(struct App* app, int* out_x, int* out_z, int* out_aboard)
{
    int level, dest_x, dest_z, flag_x, flag_z, draw_x, draw_z;
    struct WorldEntity_Player* player;
    int fine_x, fine_z;

    assert(app);
    assert(app->world);
    assert(out_x);
    assert(out_z);
    assert(out_aboard);

    *out_aboard = 0;
    if( !App_LocalPlayerTiles(
            app, out_x, out_z, &level, &dest_x, &dest_z, &flag_x, &flag_z, &draw_x, &draw_z) )
        return 0;
    player = drive_ui_local_player(app);
    if( !player )
        return 1;
    fine_x = draw_x;
    fine_z = draw_z;
    if( !app_wev_actor_root_fine(app, &player->view_placement, &fine_x, &fine_z) )
        return 1;
    *out_x = app->world->_base_tile_x + (fine_x >> 7);
    *out_z = app->world->_base_tile_z + (fine_z >> 7);
    *out_aboard = 1;
    return 1;
}

/*
 * The combat half of a row: the overhead health bar and the newest live
 * hitsplat.  See struct DriveNpcRow for why a RATIO is the only hitpoints
 * reading a client has, and why `end_fill` is the one that reads 0 on death.
 *
 * Mirrors app_plugin_fill_npc_for_world's health pair (the plugin ABI's own
 * answer to the same question) rather than inventing a second scale, and
 * app_overlay_entities.c's two liveness tests -- `healthbar_end_cycle >
 * cycle` for the bar, `start <= cycle < end` for a splat -- rather than
 * guessing how long either lives.  A driver that read an expired splat slot
 * would see the same "fresh hit" forever, and a combat verb built on it would
 * never re-engage a fight that had stopped.
 */
static void
drive_ui_fill_npc_combat(
    struct App* app, struct WorldEntity_NPC const* npc, struct DriveNpcRow* out)
{
    struct WorldEntityFacet_Combat const* combat;
    int cycle;
    int i;

    assert(app);
    assert(app->world);
    assert(npc);
    assert(out);

    combat = &npc->combat;
    cycle = app->world->cycle;

    if( combat->healthbar_type >= 0 )
    {
        struct RS_HealthbarType const* type =
            RS_Healthbars_TypeFor(&app->overheads.healthbars, combat->healthbar_type);
        out->health_ratio = combat->healthbar_end_fill;
        out->health_scale = type->width > 0 ? type->width : RS_HEALTHBAR_DEFAULT_WIDTH;
        out->health_active = combat->healthbar_end_cycle > cycle;
    }
    else
    {
        out->health_ratio = -1;
        out->health_scale = -1;
        out->health_active = 0;
    }

    out->hit_damage = -1;
    out->hit_cycle = 0;
    out->splat_count = 0;
    for( i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        if( combat->damage_start_cycles[i] <= cycle && combat->damage_cycles[i] > cycle )
        {
            out->splat_damage[out->splat_count] = (int)combat->damage_values[i];
            out->splat_type[out->splat_count] = (int)combat->damage_types[i];
            out->splat_start[out->splat_count] = combat->damage_start_cycles[i];
            out->splat_count++;
        }
    }
    for( i = 0; i < WORLD_ENTITY_DAMAGE_SLOTS; i++ )
    {
        if( combat->damage_start_cycles[i] > cycle || combat->damage_cycles[i] <= cycle )
            continue;
        if( combat->damage_start_cycles[i] < out->hit_cycle )
            continue;
        out->hit_cycle = combat->damage_start_cycles[i];
        out->hit_damage = (int)combat->damage_values[i];
    }
}

/*
 * Which slot of the entity's idle set `seq` is (DriveNpcRow.pose_kind).
 *
 * The order follows who put the seq on the track. A walking entity's
 * secondary was chosen by World_UpdateMoverMovementAndAnimation from the walk
 * family (walk, then its back/left/right variants, run on a speed-8 step) --
 * or it is still the readyanim because an action seq holds the route; a
 * standing entity's was the readyanim, or World_EntityFace's turnanim, or the
 * walkanim World_EntityFace falls back to when the type has no turnanim. Many
 * types reuse one seq for two slots (Bloat's turn is its walk), so the slot is
 * matched in the order the mover that is running would have picked it.
 */
static char const*
drive_ui_pose_kind(struct WorldEntityFacet_IdleAnimations const* idle, int seq, int moving)
{
    assert(idle);

    if( seq < 0 )
        return "none";
    if( moving )
    {
        if( seq == idle->walkanim )
            return "walk";
        if( seq == idle->runanim )
            return "run";
        if( seq == idle->walkanim_b )
            return "walk_back";
        if( seq == idle->walkanim_l )
            return "walk_left";
        if( seq == idle->walkanim_r )
            return "walk_right";
        if( seq == idle->readyanim )
            return "ready";
        if( seq == idle->turnanim )
            return "turn";
        return "other";
    }
    if( seq == idle->readyanim )
        return "ready";
    if( seq == idle->turnanim )
        return "turn";
    /* World_EntityFace's fallback: no turnanim, so a standing turn plays the
     * walkanim. With a turnanim, a standing walkanim is the last cycle of a
     * route the mover has not yet swapped back to ready. */
    if( seq == idle->walkanim )
        return idle->turnanim == -1 ? "turn" : "walk";
    if( seq == idle->runanim )
        return "run";
    if( seq == idle->walkanim_b )
        return "walk_back";
    if( seq == idle->walkanim_l )
        return "walk_left";
    if( seq == idle->walkanim_r )
        return "walk_right";
    return "other";
}

/*
 * The pose half of a row (DriveNpcRow.pose_anim's banner): the secondary
 * (locomotion) track as world_cycle.c last set it, and the idle set the
 * client holds for this entity now.
 */
static void
drive_ui_fill_npc_pose(struct WorldEntity_NPC const* npc, struct DriveNpcRow* out)
{
    struct WorldEntityFacet_IdleAnimations const* idle;
    int seq;

    assert(npc);
    assert(out);

    idle = &npc->idle_animations;
    /* The same "no track" pair anim_step_active and World_ApplySecondaryAnim
     * use: 0xFFFF is cleared, 0 is a fresh entity's zeroed track. */
    if( npc->animation.secondary.anim_id == (int32_t)-1 || npc->animation.secondary.anim_id == 0 )
    {
        seq = -1;
        out->pose_frame = -1;
    }
    else
    {
        seq = npc->animation.secondary.anim_id;
        out->pose_frame = npc->animation.secondary.frame;
    }
    out->pose_anim = seq;
    out->pose_kind = drive_ui_pose_kind(idle, seq, npc->pathing.route_length > 0);
    out->ready_anim = idle->readyanim;
    out->walk_anim = idle->walkanim;
    out->turn_anim = idle->turnanim;
    out->run_anim = idle->runanim;
}

/*
 * The state half of a row (struct DriveNpcRow's banner): the action track and
 * graphic being drawn, and the newest SEQUENCE / SPOTANIM op the server sent
 * with the server tick it arrived on. The tick is the cycle stamp divided
 * down to SERVER ticks -- the unit api_drive.tick() and every deadline in a
 * test are written in -- never a raw cycle.
 */
static void
drive_ui_fill_npc_state(
    struct App const* app, struct WorldEntity_NPC const* npc, struct DriveNpcRow* out)
{
    int anim;

    assert(app);
    assert(app->world);
    assert(npc);
    assert(out);

    /* THE ACTION SEQ FROM ITS PACKET, as scriptrun's npc row reads it
     * (torirs_server_scriptrun.c push_npc_row): the newest SEQUENCE op, ended
     * once its length (the server's seqinfo, loaded on every seat) has run
     * out, in whole server ticks. The drawn track (animation.primary) is
     * parked while either seq's frames load (world.c's pending_set) and
     * never ends while they are missing, so a first-seen attack read a tick
     * late or hung on (live lane audit, 2026-10-10). anim_frame is the drawn
     * frame when the drawn track is that seq, else 0 (scriptrun's). */
    anim = (npc->seq_sent_id >= 0 && npc->seq_sent_id != 65535) ? npc->seq_sent_id : -1;
    if( anim >= 0 )
    {
        int len = ToriRSServer_SeqLengthCycles(anim);
        int now_tick = PluginDrive_ServerTickOfCycle((int)app->world->cycle);
        int sent_tick = PluginDrive_ServerTickOfCycle((int)npc->seq_sent_cycle);

        if( len > 0 && (now_tick - sent_tick) * 30 >= len )
            anim = -1;
    }
    out->anim_id = anim;
    out->anim_frame = (anim >= 0 && npc->animation.primary.anim_id == (int32_t)anim)
        ? npc->animation.primary.frame
        : 0;
    out->spotanim_id = npc->spotanim_packet_id;
    out->seq_id = npc->seq_sent_id;
    out->seq_tick =
        npc->seq_sent_id >= 0 ? PluginDrive_ServerTickOfCycle((int)npc->seq_sent_cycle) : -1;
    out->spotanim_sent_id = npc->spotanim_sent_id;
    out->spotanim_tick = npc->spotanim_sent_id >= 0
        ? PluginDrive_ServerTickOfCycle((int)npc->spotanim_sent_cycle)
        : -1;
    out->headicon_group = npc->headicon_custom ? npc->headicon_group[0] : -1;
    out->headicon_index = npc->headicon_custom ? npc->headicon_index[0] : -1;
    out->body_model = World_NpcBodyCustom(app->world, npc)->model_count > 0 ? World_NpcBodyCustom(app->world, npc)->models[0] : -1;
    out->facing = npc->facing.entity_id;
    /* The newest FACE_COORD op, in absolute tiles: the wire's half-tiles
     * ((tile << 1) + size) halved. 0,0 is the wire's "none". */
    if( npc->face_sent_x != 0 || npc->face_sent_z != 0 )
    {
        out->face_x = npc->face_sent_x >> 1;
        out->face_z = npc->face_sent_z >> 1;
        out->face_tick = PluginDrive_ServerTickOfCycle((int)npc->face_sent_cycle);
    }
    else
    {
        out->face_x = -1;
        out->face_z = -1;
        out->face_tick = -1;
    }
    drive_ui_fill_npc_pose(npc, out);
}

enum DriveResult
DriveUi_Npcs(struct App* app, int radius, struct DriveNpcRow* out, int cap, int* out_count)
{
    int px = 0, pz = 0;
    int have_player;
    int aboard;
    int base_x, base_z;
    int count = 0;
    struct World_EntityPool* pool;
    int i;

    assert(app);
    assert(out);
    assert(cap > 0);
    assert(out_count);

    *out_count = 0;
    if( !app->world )
        return DRIVE_OK;

    have_player = drive_ui_search_origin(app, &px, &pz, &aboard);
    base_x = app->world->_base_tile_x;
    base_z = app->world->_base_tile_z;

    pool = &app->world->entities.npc;
    if( drive_ui_debug() )
        fprintf(stderr,
            "drive_npcs: world=%p npc_pool=%d head=%d player_pool=%d scenery_pool=%d "
            "load_complete=%d have_player=%d at %d,%d%s base=%d,%d radius=%d\n",
            (void*)app->world, pool->count, World_EntityPoolHead(pool),
            app->world->entities.player.count, app->world->entities.scenery.count,
            app->world->load_complete, have_player, px, pz, aboard ? " (aboard, via hull)" : "",
            base_x, base_z, radius);
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        int tile_x, tile_z;
        long distance;
        int j, insert_at;

        if( !npc || npc->server_slot < 0 )
        {
            if( drive_ui_debug() )
                fprintf(stderr,
                    "drive_npcs: index %d dropped (npc=%p slot=%d)\n",
                    i, (void const*)npc, npc ? npc->server_slot : -1);
            continue;
        }
        /* THE TRUE TILE (route[0] while a route is in flight), as scriptrun's
         * row and the player rows' server_x read it: grid_position is the
         * tile the figure is drawn stepping on, a tick behind while it walks,
         * and the radius and the nearest-first order used it too. */
        tile_x = base_x + (npc->pathing.route_length > 0 ? npc->pathing.route_x[0]
                                                         : npc->grid_position.x);
        tile_z = base_z + (npc->pathing.route_length > 0 ? npc->pathing.route_z[0]
                                                         : npc->grid_position.z);
        /* A deck's npc (homed by its world's own NPC_INFO) stands in the
         * view's tiles: pushed out through the hull, as the search origin of
         * a rider is (drive_ui_search_origin). */
        if( npc->view_placement.home_view != 0 )
        {
            int fine_x = (int)npc->draw_position.x;
            int fine_z = (int)npc->draw_position.z;
            if( app_wev_actor_root_fine(app, &npc->view_placement, &fine_x, &fine_z) )
            {
                tile_x = base_x + (fine_x >> 7);
                tile_z = base_z + (fine_z >> 7);
            }
        }
        if( have_player && !drive_ui_within_radius(tile_x, tile_z, px, pz, radius) )
        {
            if( drive_ui_debug() )
                fprintf(stderr,
                    "drive_npcs: slot %d id %d at %d,%d outside radius %d of %d,%d\n",
                    npc->server_slot, npc->npc_id, tile_x, tile_z, radius, px, pz);
            continue;
        }

        distance = have_player ? drive_ui_distance2(tile_x, tile_z, px, pz) : 0;

        /* Insertion into a bounded nearest-`cap` array: cap is small (a test
         * asks for a handful of candidates), the pool is a few thousand, and
         * this keeps the whole walk to one pass with no second buffer. */
        insert_at = count < cap ? count : cap - 1;
        if( count >= cap )
        {
            long worst = have_player
                ? drive_ui_distance2(out[cap - 1].tile_x, out[cap - 1].tile_z, px, pz)
                : 0;
            if( have_player && distance >= worst )
                continue;
        }
        for( j = insert_at; j > 0; j-- )
        {
            long prev_distance = have_player
                ? drive_ui_distance2(out[j - 1].tile_x, out[j - 1].tile_z, px, pz)
                : 0;
            if( !have_player || prev_distance <= distance )
                break;
            out[j] = out[j - 1];
        }
        out[j].slot = npc->server_slot;
        out[j].npc_id = npc->npc_id;
        out[j].base_npc_id = npc->base_npc_id;
        out[j].tile_x = tile_x;
        out[j].tile_z = tile_z;
        out[j].server_x = tile_x;
        out[j].server_z = tile_z;
        if( npc->pathing.route_length > 0 )
        {
            out[j].server_x = base_x + npc->pathing.route_x[0];
            out[j].server_z = base_z + npc->pathing.route_z[0];
        }
        out[j].level = npc->grid_position.level;
        out[j].element_id = npc->element_id;
        drive_ui_fill_npc_combat(app, npc, &out[j]);
        out[j].yaw = npc->orientation.yaw;
        out[j].dst_yaw = npc->orientation.dst_yaw;
        out[j].anim_primary = npc->animation.primary.anim_id;
        out[j].anim_secondary = npc->animation.secondary.anim_id;
        out[j].facing_entity = npc->facing.entity_id;
        out[j].view_id = npc->view_placement.view_id;
        out[j].draw_x = (int)npc->draw_position.x;
        out[j].draw_z = (int)npc->draw_position.z;
        drive_ui_strip_tags(npc->labels->name, out[j].name, sizeof(out[j].name));
        /* Overhead SAY (DriveNpcRow.overhead's banner for why a test needs
         * it).  The facet clears `message` itself the cycle the timer hits 0
         * (world_cycle.c), so the two agree already; reading the timer first
         * keeps them agreeing even if a future decode leaves a stale string
         * behind, and costs nothing. */
        if( npc->chat.timer > 0 )
        {
            drive_ui_strip_tags(World_ChatText(app->world, &npc->chat), out[j].overhead, sizeof(out[j].overhead));
            out[j].overhead_timer = npc->chat.timer;
        }
        else
        {
            out[j].overhead[0] = '\0';
            out[j].overhead_timer = 0;
        }
        drive_ui_fill_npc_state(app, npc, &out[j]);
        /* The footprint (DriveNpcRow.size): World_NpcSetType stores the
         * config's size clamped to 1, and every reader of the entity
         * (world_cycle.c, app_world_click.c) clamps again; so does this. */
        out[j].size = npc->size > 0 ? npc->size : 1;
        if( count < cap )
            count++;
    }
    *out_count = count;
    return DRIVE_OK;
}

/*
 * The multiloc child a placement currently draws as.
 *
 * The client's scenery entity keeps the id the map or the packet named and
 * resolves the transform table on the way to the model
 * (app_varp_refresh_loc_transforms, app_tasks_locs.c's loc change task), so this is the only place a reader can ask "what IS that thing".
 * Answers `loc_id` for the overwhelming majority of defs, which carry no
 * transform table at all; -1 is the table's own "hidden" and is passed
 * through rather than folded into `loc_id`, because a hidden loc and a plain
 * loc are different answers to a test asking why it cannot click something.
 */
static int
drive_ui_loc_resolved(struct App* app, int loc_id)
{
    struct ToriRS_Location* cfg;

    assert(app);
    if( loc_id < 0 || !app->provider )
        return loc_id;
    cfg = CacheProvider_LocationGet(app->provider, loc_id);
    if( !cfg || cfg->transform_count <= 0 || !cfg->transforms )
        return loc_id;
    return VarPManager_ResolveTransform(
        &app->varps, cfg->transforms, cfg->transform_count, cfg->transform_varbit,
        cfg->transform_varp);
}

/*
 * The sequence a scene element is PLAYING now (DriveLocRow.seq,
 * DriveSpotanimRow.seq, DriveProjectileRow.seq): `anim_seq_id` is set only
 * once a seq is bound and playable (app_world_try_bind_seq,
 * scenery_load_animation) and reset to -1 when a one-shot runs out
 * (ToriDraw_SceneElementSetAnimation(NULL)), so it is the element's own answer
 * to "what is it drawing", never the record's. An entity with no element yet
 * (-1, a body still loading) or an element already released is a legitimate
 * state of the pool, not a caller error: -1 / -1.
 */
static void
drive_ui_element_seq(struct App* app, int element_id, int* out_seq, int* out_frame)
{
    struct ToriDraw_SceneElement const* element;

    assert(app);
    assert(out_seq);
    assert(out_frame);

    *out_seq = -1;
    *out_frame = -1;
    if( element_id < 0 || !app->scene || !ToriDraw_SceneElementIsLive(app->scene, element_id) )
        return;
    element = ToriDraw_SceneElementGet(app->scene, element_id);
    assert(element);
    if( element->anim_seq_id < 0 )
        return;
    *out_seq = element->anim_seq_id;
    *out_frame = element->anim_frame;
}

/*
 * Attach each row's registered area sound (DriveLocRow.ambient_*).
 *
 * world->area_sounds is keyed by the emitter's scene south-west tile, which is
 * the placement's own grid position (world_builder_add_loc_area_sound is
 * handed the same scene_x/scene_z the scenery is placed at, on the map build
 * and on a LOC_ADD_CHANGE). A row pool can be the whole scenery pool (8,000+)
 * and an emitter list hundreds, so the emitters are bucketed by tile once per
 * read rather than searched per row: one pass over each, never rows x
 * emitters.
 */
static void
drive_ui_locs_attach_ambient(struct App* app, struct DriveLocRow* rows, int count)
{
    int* head; /* (level, z, x) -> emitter index + 1, 0 = none */
    int* next; /* emitter index -> next emitter index + 1 on its tile */
    struct World* world;
    int size;
    int tiles;
    int i;

    assert(app);
    assert(app->world);
    assert(rows);

    world = app->world;
    for( i = 0; i < count; i++ )
    {
        rows[i].ambient_sound = -1;
        rows[i].ambient_range = -1;
        rows[i].ambient_inner = -1;
        rows[i].ambient_random = 0;
    }
    if( world->area_sound_count <= 0 || count <= 0 )
        return;
    assert(world->area_sounds);

    size = world->_scene_size;
    tiles = size * size * COLLISION_LEVELS;
    if( tiles <= 0 )
        return;
    /* Per read, not kept: a drive read is a test step, and a buffer kept in
     * a static is one nobody frees. */
    head = ToriMem_Calloc(ToriMem_Plugins(), (size_t)tiles, sizeof(*head));
    next = ToriMem_Alloc(ToriMem_Plugins(), (size_t)world->area_sound_count * sizeof(*next));
    for( i = 0; i < world->area_sound_count; i++ )
    {
        struct World_AreaSound const* emitter = &world->area_sounds[i];
        int key;

        next[i] = 0;
        if( emitter->x < 0 || emitter->z < 0 || emitter->x >= size || emitter->z >= size ||
            emitter->level < 0 || emitter->level >= COLLISION_LEVELS )
            continue;
        key = emitter->x + emitter->z * size + emitter->level * size * size;
        next[i] = head[key];
        head[key] = i + 1;
    }

    for( i = 0; i < count; i++ )
    {
        struct World_AreaSound const* found = NULL;
        int scene_x = rows[i].tile_x - world->_base_tile_x;
        int scene_z = rows[i].tile_z - world->_base_tile_z;
        int level;

        if( scene_x < 0 || scene_z < 0 || scene_x >= size || scene_z >= size )
            continue;
        /* The row's own level first; then the others, because the emitter
         * keeps the level the loc stream stored while the scenery entity
         * holds the one a bridge pushed it down to. */
        for( level = -1; level < COLLISION_LEVELS && !found; level++ )
        {
            int at = level < 0 ? rows[i].level : level;
            int link;

            if( at < 0 || at >= COLLISION_LEVELS || (level >= 0 && level == rows[i].level) )
                continue;
            link = head[scene_x + scene_z * size + at * size * size];
            for( ; link != 0 && !found; link = next[link - 1] )
            {
                struct World_AreaSound const* emitter = &world->area_sounds[link - 1];
                if( emitter->loc_id == rows[i].loc_id || emitter->loc_id == rows[i].resolved_loc_id )
                    found = emitter;
            }
        }
        if( !found )
            continue;
        rows[i].ambient_sound = found->sound_id;
        rows[i].ambient_range = found->distance;
        rows[i].ambient_inner = found->inner;
        rows[i].ambient_random = found->sound_id_count > 0 ? found->sound_id_count : 0;
    }
    ToriMem_Free(ToriMem_Plugins(), next);
    ToriMem_Free(ToriMem_Plugins(), head);
}

/* The root's loc changes still pending (App_DriveLocChangesPending), read
 * afresh: the rows a loc read overlays on the scenery. Valid until the next
 * call. */
static struct App_DriveLocChange g_drive_ui_pending[WORLD_LOC_CHANGE_MAX];

static int
drive_ui_pending_locs(struct App* app)
{
    return App_DriveLocChangesPending(app, g_drive_ui_pending, WORLD_LOC_CHANGE_MAX);
}

/* The pending loc change for this scenery's tile and layer, or NULL. */
static struct App_DriveLocChange const*
drive_ui_loc_pending(
    struct App_DriveLocChange const* rows,
    int count,
    int x,
    int z,
    int level,
    int layer)
{
    for( int k = 0; k < count; k++ )
    {
        struct App_DriveLocChange const* c = &rows[k];
        if( c->x == x && c->z == z && c->level == level && c->layer == layer )
            return c;
    }
    return NULL;
}


/*
 * THE COLLISION route AND plan READ: the world's maps while no loc change is
 * pending, else copies of them with each pending change's collision applied
 * (WorldBuilder_LocChangeCollisionInto).
 *
 * A LOC_ADD_CHANGE or LOC_DEL reaches the world's collision only when its loc
 * task lands -- after the new loc's config and models load -- where the
 * headless client's copy of the same task (game/rs_loc_tasks.h) lands in the
 * pump straight after its packet, its loaders answering at once, and stamps
 * through ScriptrunCore_LocPlace. A door opened or
 * a pillar dropped this tick then routed the live solver through the old
 * state a tick longer than the scriptrun one. The copies keep the world's own
 * maps untouched, so the change's own apply still makes the only add/del pair
 * the world sees and nothing can apply twice; a change leaves the copies when
 * it applies, which is when the world shows it itself.
 *
 * Cached on what can change it: the scene, and the pending changes
 * (App.loc_task_serial).
 */
static struct
{
    struct CollisionMap* maps[COLLISION_LEVELS];
    struct World const* world;
    unsigned load_seq;
    uint32_t loc_task_serial;
    int base_x, base_z;
    int valid;
} g_drive_ui_collision;

/* The loc whose config was missing when a view was last built, so the warning
 * below is said once per loc rather than once per read. */
static int g_drive_ui_collision_missing_loc = -1;

static struct CollisionMap* const*
drive_ui_collision_maps(struct App* app)
{
    struct World* world;
    int base_x, base_z;
    int level, k, pending;

    assert(app);
    world = app->world;
    assert(world);
    pending = drive_ui_pending_locs(app);
    if( pending == 0 )
        return world->collision_maps;

    base_x = world->_base_tile_x;
    base_z = world->_base_tile_z;
    if( g_drive_ui_collision.valid && g_drive_ui_collision.world == world &&
        g_drive_ui_collision.load_seq == world->load_seq &&
        g_drive_ui_collision.loc_task_serial == app->loc_task_serial &&
        g_drive_ui_collision.base_x == base_x && g_drive_ui_collision.base_z == base_z )
        return g_drive_ui_collision.maps;

    /* The root builder answers the rung and the loc config; the copies are
     * the world's maps, flags and route window both. */
    assert(app->world_builder);
    for( level = 0; level < COLLISION_LEVELS; level++ )
    {
        struct CollisionMap const* src = world->collision_maps[level];
        struct CollisionMap* dst = g_drive_ui_collision.maps[level];

        if( !src )
        {
            if( dst )
                collision_map_free(dst);
            g_drive_ui_collision.maps[level] = NULL;
            continue;
        }
        if( dst && (dst->size_x != src->size_x || dst->size_z != src->size_z) )
        {
            collision_map_free(dst);
            dst = NULL;
        }
        if( !dst )
        {
            dst = collision_map_new(ToriMem_Plugins(), src->size_x, src->size_z);
            assert(dst);
            g_drive_ui_collision.maps[level] = dst;
        }
        memcpy(dst->flags, src->flags, (size_t)src->size_x * (size_t)src->size_z * sizeof(*dst->flags));
        dst->route_window = src->route_window;
    }
    for( k = 0; k < pending; k++ )
    {
        struct App_DriveLocChange const* c = &g_drive_ui_pending[k];
        int sx = c->x - base_x;
        int sz = c->z - base_z;

        /* Only the live scene's changes are rows. */
        assert(c->base_x == base_x);
        assert(c->base_z == base_z);
        if( sx < 0 || sz < 0 || sx >= world->_scene_size || sz >= world->_scene_size )
            continue;
        if( !WorldBuilder_LocChangeCollisionInto(app->world_builder, g_drive_ui_collision.maps, sx,
                sz, c->level, c->loc_id, c->shape, c->angle) &&
            c->loc_id != g_drive_ui_collision_missing_loc )
        {
            /* Not a state to read quietly: the change's tile reads as the old
             * loc removed and nothing stamped. The change loads this config
             * before it applies, so it is a read between the packet and the
             * task's first step. */
            g_drive_ui_collision_missing_loc = c->loc_id;
            fprintf(stderr,
                "drive: route/plan collision: loc %d (pending at %d,%d,l%d) has no resident "
                "config; its collision is missing from this read\n",
                c->loc_id, c->x, c->z, c->level);
        }
    }
    g_drive_ui_collision.world = world;
    g_drive_ui_collision.load_seq = world->load_seq;
    g_drive_ui_collision.loc_task_serial = app->loc_task_serial;
    g_drive_ui_collision.base_x = base_x;
    g_drive_ui_collision.base_z = base_z;
    g_drive_ui_collision.valid = 1;
    return g_drive_ui_collision.maps;
}

/* ------------------------------------------------------------- THE LOC INDEX
 *
 * The root world's scenery, kept as a table the driver can ASK rather than
 * walk: every placed copy of a loc id, every loc on a scene tile, and every
 * multiloc wrapper, each a linked list over the pool's own slots.
 *
 * It is not rebuilt by scanning while it keeps up. The world journals every
 * place, re-place and removal of a scenery entity, and every reset of the pool
 * (World::scenery_journal), and before each read the index replays what it
 * has not seen, relinking one slot per record. A walk seeds it when it first
 * meets a world (or a new one replaces it), or when it has fallen further
 * behind than the journal reaches -- a rebuild, which re-places every loc;
 * after that a door opening costs one unlink and one link. Every read checks
 * the index's live count against the pool's, so a mutation path that bypassed
 * the journal aborts at the first read after it instead of answering from a
 * stale table.
 *
 * What a row says that the pool does not store -- the multiloc child the
 * varbits pick, the seq an element is playing, its area sound -- is read when
 * the row is asked for, so it is as current as the frame. A loc change still
 * waiting on its models (App_DriveLocChangesPending) overlays the index exactly as
 * it overlaid the old pool walk: the tile and layer it covers answer from the
 * packet.
 *
 * ORDER. Rows come nearest the player first, and equal distances in the
 * pool's walk order -- the order the old nearest-first insertion produced,
 * kept because a test's "nearest copy" must not change with the data
 * structure. The pool appends a slot to its walk when it ACTIVATES it and a
 * re-registration keeps its place, so the index stamps a serial at activation
 * and keeps it across a re-place; pending changes rank after every pool row,
 * in arrival order, as they were inserted after the walk before. */

enum
{
    DRIVE_LOC_NIL = -1,
    /* A loc row's identity order for a pending change: after every pool row. */
    DRIVE_LOC_PENDING_ORDER_BASE = 0x7fffffff
};

struct DriveLocSlot
{
    int loc_id; /* placed id; -1 while the slot is not live */
    int next_id, prev_id;
    int next_tile, prev_tile;
    int next_wrap, prev_wrap;
    int tile; /* bucket: z * size + x, or `tiles` for a tile off the grid */
    int wrapper;
    unsigned int serial;
};

static struct
{
    struct World* world;
    struct App* app;
    struct DriveLocSlot* slots;
    int slot_cap;
    int* id_head; /* placed loc id -> first slot */
    int id_cap;
    int* tile_head; /* tile bucket -> first slot; [tiles] holds off-grid locs */
    int tiles;
    int scene_size;
    int wrap_head;
    int live;
    unsigned int serial;
    /* World::scenery_journal records this index has applied. */
    uint64_t journal_seen;
} g_drive_loc_index;

static void
drive_loc_index_grow_slots(int idx)
{
    int old_cap = g_drive_loc_index.slot_cap;
    int cap = old_cap ? old_cap : 4096;
    int i;

    if( idx < old_cap )
        return;
    while( cap <= idx )
        cap *= 2;
    g_drive_loc_index.slots = ToriMem_Realloc(
        ToriMem_Plugins(), g_drive_loc_index.slots, (size_t)cap * sizeof(struct DriveLocSlot));
    assert(g_drive_loc_index.slots);
    for( i = old_cap; i < cap; i++ )
        g_drive_loc_index.slots[i].loc_id = -1;
    g_drive_loc_index.slot_cap = cap;
}

static void
drive_loc_index_grow_ids(int loc_id)
{
    int old_cap = g_drive_loc_index.id_cap;
    int cap = old_cap ? old_cap : 65536;
    int i;

    if( loc_id < old_cap )
        return;
    while( cap <= loc_id )
        cap *= 2;
    g_drive_loc_index.id_head =
        ToriMem_Realloc(ToriMem_Plugins(), g_drive_loc_index.id_head, (size_t)cap * sizeof(int));
    assert(g_drive_loc_index.id_head);
    for( i = old_cap; i < cap; i++ )
        g_drive_loc_index.id_head[i] = DRIVE_LOC_NIL;
    g_drive_loc_index.id_cap = cap;
}

static int
drive_loc_index_tile_of(struct WorldEntity_Scenery const* sc)
{
    int size = g_drive_loc_index.scene_size;
    int x = sc->grid_position.x;
    int z = sc->grid_position.z;
    if( x < 0 || z < 0 || x >= size || z >= size )
        return g_drive_loc_index.tiles;
    return z * size + x;
}

/* A def with a transform table, or one not resident to say: either may draw
 * as another id, so a resolved-id read has to look at it. Over-including a
 * plain loc only costs that read one resolve. */
static int
drive_loc_index_is_wrapper(struct App* app, int loc_id)
{
    struct ToriRS_Location* cfg;

    if( !app->provider )
        return 1;
    cfg = CacheProvider_LocationGet(app->provider, loc_id);
    return !cfg || (cfg->transform_count > 0 && cfg->transforms);
}

static void
drive_loc_index_unlink(int idx)
{
    struct DriveLocSlot* s = &g_drive_loc_index.slots[idx];

    assert(s->loc_id >= 0);
    if( s->prev_id != DRIVE_LOC_NIL )
        g_drive_loc_index.slots[s->prev_id].next_id = s->next_id;
    else
        g_drive_loc_index.id_head[s->loc_id] = s->next_id;
    if( s->next_id != DRIVE_LOC_NIL )
        g_drive_loc_index.slots[s->next_id].prev_id = s->prev_id;

    if( s->prev_tile != DRIVE_LOC_NIL )
        g_drive_loc_index.slots[s->prev_tile].next_tile = s->next_tile;
    else
        g_drive_loc_index.tile_head[s->tile] = s->next_tile;
    if( s->next_tile != DRIVE_LOC_NIL )
        g_drive_loc_index.slots[s->next_tile].prev_tile = s->prev_tile;

    if( s->wrapper )
    {
        if( s->prev_wrap != DRIVE_LOC_NIL )
            g_drive_loc_index.slots[s->prev_wrap].next_wrap = s->next_wrap;
        else
            g_drive_loc_index.wrap_head = s->next_wrap;
        if( s->next_wrap != DRIVE_LOC_NIL )
            g_drive_loc_index.slots[s->next_wrap].prev_wrap = s->prev_wrap;
    }
    s->loc_id = -1;
    g_drive_loc_index.live--;
}

static void
drive_loc_index_link(int idx, struct WorldEntity_Scenery const* sc, unsigned int serial)
{
    struct DriveLocSlot* s;
    int head;

    assert(sc->loc_id >= 0);
    drive_loc_index_grow_slots(idx);
    drive_loc_index_grow_ids(sc->loc_id);
    s = &g_drive_loc_index.slots[idx];
    assert(s->loc_id < 0);
    s->loc_id = sc->loc_id;
    s->serial = serial;

    head = g_drive_loc_index.id_head[sc->loc_id];
    s->prev_id = DRIVE_LOC_NIL;
    s->next_id = head;
    if( head != DRIVE_LOC_NIL )
        g_drive_loc_index.slots[head].prev_id = idx;
    g_drive_loc_index.id_head[sc->loc_id] = idx;

    s->tile = drive_loc_index_tile_of(sc);
    head = g_drive_loc_index.tile_head[s->tile];
    s->prev_tile = DRIVE_LOC_NIL;
    s->next_tile = head;
    if( head != DRIVE_LOC_NIL )
        g_drive_loc_index.slots[head].prev_tile = idx;
    g_drive_loc_index.tile_head[s->tile] = idx;

    s->wrapper = drive_loc_index_is_wrapper(g_drive_loc_index.app, sc->loc_id);
    s->prev_wrap = DRIVE_LOC_NIL;
    s->next_wrap = DRIVE_LOC_NIL;
    if( s->wrapper )
    {
        head = g_drive_loc_index.wrap_head;
        s->next_wrap = head;
        if( head != DRIVE_LOC_NIL )
            g_drive_loc_index.slots[head].prev_wrap = idx;
        g_drive_loc_index.wrap_head = idx;
    }
    g_drive_loc_index.live++;
}

/* Empty every list, sized for `world`'s scene. */
static void
drive_loc_index_clear(struct World* world)
{
    int i;

    for( i = 0; i < g_drive_loc_index.slot_cap; i++ )
        g_drive_loc_index.slots[i].loc_id = -1;
    for( i = 0; i < g_drive_loc_index.id_cap; i++ )
        g_drive_loc_index.id_head[i] = DRIVE_LOC_NIL;
    if( world->_scene_size != g_drive_loc_index.scene_size || !g_drive_loc_index.tile_head )
    {
        g_drive_loc_index.scene_size = world->_scene_size > 0 ? world->_scene_size : 0;
        g_drive_loc_index.tiles = g_drive_loc_index.scene_size * g_drive_loc_index.scene_size;
        g_drive_loc_index.tile_head = ToriMem_Realloc(ToriMem_Plugins(),
            g_drive_loc_index.tile_head, (size_t)(g_drive_loc_index.tiles + 1) * sizeof(int));
        assert(g_drive_loc_index.tile_head);
    }
    for( i = 0; i <= g_drive_loc_index.tiles; i++ )
        g_drive_loc_index.tile_head[i] = DRIVE_LOC_NIL;
    g_drive_loc_index.wrap_head = DRIVE_LOC_NIL;
    g_drive_loc_index.live = 0;
}

/* A rebuild may resize the scene between its reset and its first placement:
 * re-bucket what is live (nothing, after a reset) to the new grid. */
static void
drive_loc_index_fit_scene(struct World* world)
{
    int i;

    if( world->_scene_size == g_drive_loc_index.scene_size )
        return;
    g_drive_loc_index.scene_size = world->_scene_size > 0 ? world->_scene_size : 0;
    g_drive_loc_index.tiles = g_drive_loc_index.scene_size * g_drive_loc_index.scene_size;
    g_drive_loc_index.tile_head = ToriMem_Realloc(ToriMem_Plugins(), g_drive_loc_index.tile_head,
        (size_t)(g_drive_loc_index.tiles + 1) * sizeof(int));
    assert(g_drive_loc_index.tile_head);
    for( i = 0; i <= g_drive_loc_index.tiles; i++ )
        g_drive_loc_index.tile_head[i] = DRIVE_LOC_NIL;
    for( i = 0; i < g_drive_loc_index.slot_cap; i++ )
    {
        struct DriveLocSlot* s = &g_drive_loc_index.slots[i];
        struct WorldEntity_Scenery const* sc;
        int head;

        if( s->loc_id < 0 )
            continue;
        sc = World_EntityPoolGet(&world->entities.scenery, i);
        assert(sc);
        s->tile = drive_loc_index_tile_of(sc);
        head = g_drive_loc_index.tile_head[s->tile];
        s->prev_tile = DRIVE_LOC_NIL;
        s->next_tile = head;
        if( head != DRIVE_LOC_NIL )
            g_drive_loc_index.slots[head].prev_tile = i;
        g_drive_loc_index.tile_head[s->tile] = i;
    }
}

static void
drive_loc_index_apply(struct World* world, enum World_SceneryEvent event, int idx)
{
    struct WorldEntity_Scenery const* sc;
    unsigned int serial;

    assert(world == g_drive_loc_index.world);
    if( event == WORLD_SCENERY_RESET )
    {
        drive_loc_index_clear(world);
        return;
    }
    assert(idx >= 0);
    if( event == WORLD_SCENERY_REMOVED )
    {
        if( idx < g_drive_loc_index.slot_cap && g_drive_loc_index.slots[idx].loc_id >= 0 )
            drive_loc_index_unlink(idx);
        return;
    }
    /* Replayed, not live: a slot placed and since removed again is settled by
     * the REMOVED record that follows this one. */
    if( !World_EntityPoolIsActive(&world->entities.scenery, idx) )
        return;
    drive_loc_index_fit_scene(world);
    sc = World_EntityPoolGet(&world->entities.scenery, idx);
    assert(sc);
    if( idx < g_drive_loc_index.slot_cap && g_drive_loc_index.slots[idx].loc_id >= 0 )
    {
        /* Re-placed while live: the pool kept its walk position. */
        serial = g_drive_loc_index.slots[idx].serial;
        drive_loc_index_unlink(idx);
    }
    else
        serial = ++g_drive_loc_index.serial;
    drive_loc_index_link(idx, sc, serial);
}

/* TORIRS_DRIVE_LOC_INDEX_AUDIT=1: at every read, check the index against a
 * walk of the pool -- every live slot indexed under its own id and tile, and
 * nothing else -- and abort naming the first disagreement. The proof that
 * the listener sees every mutation; a full walk per read, so off by
 * default. Not an assert: it has to work in the optimized builds the quest
 * runs use. */
static void
drive_loc_index_audit(struct World* world)
{
    static int on = -1;
    struct World_EntityPool* pool = &world->entities.scenery;
    int walked = 0;
    int i;

    if( on < 0 )
    {
        char const* e = getenv("TORIRS_DRIVE_LOC_INDEX_AUDIT");
        on = e && e[0] && e[0] != '0';
    }
    if( !on )
        return;
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* sc = World_EntityPoolGet(pool, i);
        struct DriveLocSlot const* slot;
        int found = 0;

        walked++;
        if( i >= g_drive_loc_index.slot_cap || g_drive_loc_index.slots[i].loc_id != sc->loc_id ||
            g_drive_loc_index.slots[i].tile != drive_loc_index_tile_of(sc) )
        {
            fprintf(stderr, "drive: loc index audit: slot %d (loc %d at %d,%d) is %s\n", i,
                sc->loc_id, sc->grid_position.x, sc->grid_position.z,
                i >= g_drive_loc_index.slot_cap || g_drive_loc_index.slots[i].loc_id < 0
                    ? "not indexed"
                    : "indexed stale");
            abort();
        }
        slot = &g_drive_loc_index.slots[i];
        for( int j = g_drive_loc_index.id_head[sc->loc_id]; j != DRIVE_LOC_NIL;
             j = g_drive_loc_index.slots[j].next_id )
            if( j == i )
                found = 1;
        if( !found )
        {
            fprintf(stderr, "drive: loc index audit: slot %d is off loc %d's list\n", i,
                sc->loc_id);
            abort();
        }
        (void)slot;
    }
    if( walked != g_drive_loc_index.live )
    {
        fprintf(stderr, "drive: loc index audit: pool has %d live scenery, index %d\n", walked,
            g_drive_loc_index.live);
        abort();
    }
}

/* The index for app->world, seeded by one walk the first time it meets that
 * world; afterwards the listener alone keeps it. */
static void
drive_loc_index_sync(struct App* app)
{
    struct World* world = app->world;
    struct World_EntityPool* pool;
    int i;

    assert(world);
    g_drive_loc_index.app = app;
    if( g_drive_loc_index.world == world )
    {
        uint64_t const head = world->scenery_journal_head;
        uint64_t seq = g_drive_loc_index.journal_seen;

        for( ; seq < head; seq++ )
        {
            struct World_SceneryJournalEntry const* e = World_SceneryJournalAt(world, seq);
            if( !e )
                break; /* fell behind the journal: re-seed below */
            drive_loc_index_apply(world, (enum World_SceneryEvent)e->event, e->idx);
        }
        if( seq == head )
            g_drive_loc_index.journal_seen = head;
    }
    if( g_drive_loc_index.world != world || g_drive_loc_index.journal_seen != world->scenery_journal_head )
    {
        g_drive_loc_index.world = world;
        g_drive_loc_index.journal_seen = world->scenery_journal_head;
        drive_loc_index_clear(world);
        pool = &world->entities.scenery;
        for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Scenery const* sc = World_EntityPoolGet(pool, i);
            assert(sc);
            drive_loc_index_link(i, sc, ++g_drive_loc_index.serial);
        }
    }
    assert(g_drive_loc_index.live == world->entities.scenery.active_count);
    drive_loc_index_audit(world);
}

/* One loc read: which candidates, and what each must match. */
struct DriveLocQuery
{
    int ids[DRIVE_UI_LOC_QUERY_IDS];
    int n_ids;     /* 0: no id test */
    int either;    /* match the resolved (multiloc child) id too */
    int radius;    /* around the player; 0 = the whole scene */
    int level;     /* -1 = any */
    int at_tile;   /* only tile_x,tile_z (absolute) */
    int tile_x, tile_z;
};

struct DriveLocKey
{
    long distance;
    long long order;
    int gathered;
};

static struct DriveLocRow* g_drive_loc_gather;
static struct DriveLocKey* g_drive_loc_keys;
static int g_drive_loc_gather_cap;

static void
drive_loc_gather(int* count, struct DriveLocRow const* row, long distance, long long order)
{
    if( *count == g_drive_loc_gather_cap )
    {
        int cap = g_drive_loc_gather_cap ? g_drive_loc_gather_cap * 2 : 1024;
        g_drive_loc_gather = ToriMem_Realloc(
            ToriMem_Plugins(), g_drive_loc_gather, (size_t)cap * sizeof(*g_drive_loc_gather));
        assert(g_drive_loc_gather);
        g_drive_loc_keys = ToriMem_Realloc(
            ToriMem_Plugins(), g_drive_loc_keys, (size_t)cap * sizeof(*g_drive_loc_keys));
        assert(g_drive_loc_keys);
        g_drive_loc_gather_cap = cap;
    }
    g_drive_loc_gather[*count] = *row;
    g_drive_loc_keys[*count].distance = distance;
    g_drive_loc_keys[*count].order = order;
    g_drive_loc_keys[*count].gathered = *count;
    (*count)++;
}

static int
drive_loc_key_compare(void const* a, void const* b)
{
    struct DriveLocKey const* ka = a;
    struct DriveLocKey const* kb = b;
    if( ka->distance != kb->distance )
        return ka->distance < kb->distance ? -1 : 1;
    return ka->order < kb->order ? -1 : (ka->order > kb->order ? 1 : 0);
}

static int
drive_loc_query_id_listed(struct DriveLocQuery const* q, int id)
{
    for( int i = 0; i < q->n_ids; i++ )
        if( q->ids[i] == id )
            return 1;
    return 0;
}

/* Everything a candidate shares, slot or pending change: the radius, the
 * tile, the level, and the id test. `resolved` is computed by the caller. */
static int
drive_loc_query_keeps(struct DriveLocQuery const* q, int have_player, int px, int pz,
    struct DriveLocRow const* row)
{
    if( have_player && !drive_ui_within_radius(row->tile_x, row->tile_z, px, pz, q->radius) )
        return 0;
    if( q->at_tile && (row->tile_x != q->tile_x || row->tile_z != q->tile_z) )
        return 0;
    if( q->level >= 0 && row->level != q->level )
        return 0;
    if( q->n_ids > 0 && !drive_loc_query_id_listed(q, row->loc_id) &&
        !(q->either && drive_loc_query_id_listed(q, row->resolved_loc_id)) )
        return 0;
    return 1;
}

struct DriveLocRead
{
    struct App* app;
    /* The pending loc changes (drive_ui_pending_locs). */
    struct App_DriveLocChange const* pending;
    int pending_count;
    struct DriveLocQuery const* q;
    int have_player, px, pz, base_x, base_z;
    int count;
};

static void
drive_loc_read_slot(struct DriveLocRead* r, int idx)
{
    struct WorldEntity_Scenery const* sc =
        World_EntityPoolGet(&r->app->world->entities.scenery, idx);
    struct DriveLocRow row;

    assert(sc);
    memset(&row, 0, sizeof(row));
    row.loc_id = sc->loc_id;
    row.tile_x = r->base_x + sc->grid_position.x;
    row.tile_z = r->base_z + sc->grid_position.z;
    row.level = sc->grid_position.level;
    row.element_id = sc->element_id;
    row.shape = sc->shape;
    /* The cheap tests before the resolve; the id test needs it. */
    if( r->have_player && !drive_ui_within_radius(row.tile_x, row.tile_z, r->px, r->pz,
                              r->q->radius) )
        return;
    /* A change still waiting on its models replaces this loc. */
    if( drive_ui_loc_pending(r->pending, r->pending_count, row.tile_x, row.tile_z, row.level,
            World_LocShapeToLayer(sc->shape)) )
        return;
    row.resolved_loc_id = drive_ui_loc_resolved(r->app, sc->loc_id);
    if( !drive_loc_query_keeps(r->q, r->have_player, r->px, r->pz, &row) )
        return;
    drive_ui_element_seq(r->app, sc->element_id, &row.seq, &row.seq_frame);
    drive_loc_gather(&r->count, &row,
        r->have_player ? drive_ui_distance2(row.tile_x, row.tile_z, r->px, r->pz) : 0,
        (long long)g_drive_loc_index.slots[idx].serial);
}

static void
drive_loc_read_tile_bucket(struct DriveLocRead* r, int tile)
{
    for( int i = g_drive_loc_index.tile_head[tile]; i != DRIVE_LOC_NIL;
         i = g_drive_loc_index.slots[i].next_tile )
        drive_loc_read_slot(r, i);
}

/*
 * The query every loc reader answers through: candidates from the narrowest
 * list that can hold every match (an id's copies and the wrappers that may
 * draw as it; a tile's bucket; the buckets inside the radius; else every live
 * slot), the pending overlay, sorted into the order above. Writes the first
 * `cap` rows to `out` and answers how many matched in all.
 */
static int
drive_loc_query(struct App* app, struct DriveLocQuery const* q, struct DriveLocRow* out, int cap,
    int* out_count)
{
    struct DriveLocRead r;
    int plevel, dest_x, dest_z, flag_x, flag_z, draw_x, draw_z;
    int kept;
    int i;

    assert(app);
    assert(q);
    assert(out);
    assert(cap > 0);
    assert(out_count);
    *out_count = 0;
    if( !app->world )
        return 0;
    drive_loc_index_sync(app);

    memset(&r, 0, sizeof(r));
    r.app = app;
    r.q = q;
    r.have_player = App_LocalPlayerTiles(
        app, &r.px, &r.pz, &plevel, &dest_x, &dest_z, &flag_x, &flag_z, &draw_x, &draw_z);
    r.base_x = app->world->_base_tile_x;
    r.base_z = app->world->_base_tile_z;
    /* FROM THE PACKETS where the scene lags them: a loc change waits on its
     * models before the scenery shows it, so the tiles it touches answer
     * from the change itself (App_DriveLocChangesPending), as scriptrun's
     * packet-built loc list does, until the scenery catches up. */
    r.pending_count = drive_ui_pending_locs(app);
    r.pending = g_drive_ui_pending;
    if( drive_ui_debug() )
        fprintf(stderr,
            "drive_locs: index live=%d ids=%d either=%d radius=%d level=%d at_tile=%d "
            "have_player=%d at %d,%d pending=%d\n",
            g_drive_loc_index.live, q->n_ids, q->either, q->radius, q->level, q->at_tile,
            r.have_player, r.px, r.pz, r.pending_count);

    if( q->n_ids > 0 )
    {
        for( int k = 0; k < q->n_ids; k++ )
        {
            int id = q->ids[k];
            if( id < 0 || id >= g_drive_loc_index.id_cap )
                continue;
            for( i = g_drive_loc_index.id_head[id]; i != DRIVE_LOC_NIL;
                 i = g_drive_loc_index.slots[i].next_id )
                drive_loc_read_slot(&r, i);
        }
        /* A wrapper drawing as a listed id; one whose own id is listed was
         * read with that id's copies. */
        if( q->either )
            for( i = g_drive_loc_index.wrap_head; i != DRIVE_LOC_NIL;
                 i = g_drive_loc_index.slots[i].next_wrap )
                if( !drive_loc_query_id_listed(q, g_drive_loc_index.slots[i].loc_id) )
                    drive_loc_read_slot(&r, i);
    }
    else if( q->at_tile || (r.have_player && q->radius > 0) )
    {
        int size = g_drive_loc_index.scene_size;
        int cx = (q->at_tile ? q->tile_x : r.px) - r.base_x;
        int cz = (q->at_tile ? q->tile_z : r.pz) - r.base_z;
        int reach = q->at_tile ? 0 : q->radius;
        int x0 = cx - reach < 0 ? 0 : cx - reach;
        int z0 = cz - reach < 0 ? 0 : cz - reach;
        int x1 = cx + reach >= size ? size - 1 : cx + reach;
        int z1 = cz + reach >= size ? size - 1 : cz + reach;
        for( int z = z0; z <= z1; z++ )
            for( int x = x0; x <= x1; x++ )
                drive_loc_read_tile_bucket(&r, z * size + x);
        drive_loc_read_tile_bucket(&r, g_drive_loc_index.tiles);
    }
    else
    {
        for( i = 0; i < g_drive_loc_index.slot_cap; i++ )
            if( g_drive_loc_index.slots[i].loc_id >= 0 )
                drive_loc_read_slot(&r, i);
    }

    for( i = 0; i < r.pending_count; i++ )
    {
        struct App_DriveLocChange const* c = &r.pending[i];
        struct DriveLocRow row;

        if( c->loc_id < 0 )
            continue;
        /* The packet's facts: no element (nothing drawn yet), no seq. */
        memset(&row, 0, sizeof(row));
        row.loc_id = c->loc_id;
        row.resolved_loc_id = drive_ui_loc_resolved(app, c->loc_id);
        row.tile_x = c->x;
        row.tile_z = c->z;
        row.level = c->level;
        row.element_id = 0;
        row.shape = c->shape;
        row.seq = -1;
        row.seq_frame = 0;
        if( !drive_loc_query_keeps(q, r.have_player, r.px, r.pz, &row) )
            continue;
        drive_loc_gather(&r.count, &row,
            r.have_player ? drive_ui_distance2(row.tile_x, row.tile_z, r.px, r.pz) : 0,
            (long long)DRIVE_LOC_PENDING_ORDER_BASE + 1 + i);
    }

    if( r.count > 1 )
        qsort(g_drive_loc_keys, (size_t)r.count, sizeof(*g_drive_loc_keys), drive_loc_key_compare);
    kept = r.count < cap ? r.count : cap;
    for( i = 0; i < kept; i++ )
        out[i] = g_drive_loc_gather[g_drive_loc_keys[i].gathered];
    drive_ui_locs_attach_ambient(app, out, kept);
    *out_count = kept;
    return r.count;
}

static void
drive_loc_query_init(struct DriveLocQuery* q)
{
    memset(q, 0, sizeof(*q));
    q->level = -1;
}

enum DriveResult
DriveUi_Locs(struct App* app, int radius, struct DriveLocRow* out, int cap, int* out_count)
{
    struct DriveLocQuery q;

    drive_loc_query_init(&q);
    q.radius = radius;
    drive_loc_query(app, &q, out, cap, out_count);
    return DRIVE_OK;
}

enum DriveResult
DriveUi_LocCopies(
    struct App* app,
    int loc_id,
    int radius,
    struct DriveLocRow* out,
    int cap,
    int* out_count,
    int* out_total)
{
    struct DriveLocQuery q;

    assert(out_total);
    drive_loc_query_init(&q);
    q.ids[0] = loc_id;
    q.n_ids = 1;
    q.radius = radius;
    *out_total = drive_loc_query(app, &q, out, cap, out_count);
    return DRIVE_OK;
}

/* The live copy that is scene element `element_id`, as a row: one slot read,
 * no walk. 0 when no such copy is placed, or a loc change waiting on its
 * models covers its tile (the pool walk hid it the same way). */
static int
drive_loc_element_row(struct App* app, int element_id, struct DriveLocRow* out)
{
    struct WorldEntity_Scenery const* sc;
    int idx;
    int pending;

    assert(app);
    assert(out);
    if( !app->world || element_id < 0 )
        return 0;
    drive_loc_index_sync(app);
    idx = ToriDraw_ElementIndexOfRaw(element_id);
    if( idx < 0 || idx >= g_drive_loc_index.slot_cap || g_drive_loc_index.slots[idx].loc_id < 0 )
        return 0;
    sc = World_EntityPoolGet(&app->world->entities.scenery, idx);
    assert(sc);
    if( sc->element_id != element_id )
        return 0;
    pending = drive_ui_pending_locs(app);
    memset(out, 0, sizeof(*out));
    out->loc_id = sc->loc_id;
    out->tile_x = app->world->_base_tile_x + sc->grid_position.x;
    out->tile_z = app->world->_base_tile_z + sc->grid_position.z;
    out->level = sc->grid_position.level;
    out->element_id = sc->element_id;
    out->shape = sc->shape;
    if( drive_ui_loc_pending(g_drive_ui_pending, pending, out->tile_x, out->tile_z, out->level,
            World_LocShapeToLayer(sc->shape)) )
        return 0;
    out->resolved_loc_id = drive_ui_loc_resolved(app, sc->loc_id);
    drive_ui_element_seq(app, sc->element_id, &out->seq, &out->seq_frame);
    drive_ui_locs_attach_ambient(app, out, 1);
    return 1;
}


/* The one loc def DriveUi_LocVariants is currently fetching, and how many
 * times it has been asked since -- see the retry note in the body. */

/*
 * Flatten a multiloc family.  Breadth-first over `out_slots` itself: each id
 * appended is visited in turn, so a table whose child is itself a multiloc
 * (a farming patch's growth chain) comes out whole, and the dedup that guards
 * the append is also what terminates a table pointing back at an ancestor.
 *
 * A child whose own def is not resident contributes no grandchildren -- it is
 * still IN the list, which is all a symbol match needs -- and no load is
 * queued for it: the one id worth waiting for is the one the caller named,
 * and fanning loads across a whole family would queue hundreds of reads for a
 * question already answered.
 */
enum DriveResult
DriveUi_LocVariants(
    struct App* app, int loc_id, int* out_resolved, int* out_slots, int cap, int* out_count)
{
    struct ToriRS_Location* cfg;
    int head = 0;
    int count = 0;

    assert(app);
    assert(out_resolved);
    assert(out_slots);
    assert(cap > 0);
    assert(out_count);
    assert(loc_id >= 0);

    *out_count = 0;
    *out_resolved = loc_id;
    if( !app->provider )
        return DRIVE_NO_ROW;

    cfg = CacheProvider_LocationGet(app->provider, loc_id);
    if( !cfg )
    {
        /* Asked of the assets table, which keeps one load in flight per loc
         * however often this is polled (once a frame, from an await's
         * `level`). Absent and not loading: this cache cannot produce one,
         * and no amount of polling will change that. */
        enum AssetState const state = Assets_Want(
            app->assets, AssetKey_Make(ASSET_KIND_CONFIG, loc_id, ASSET_CONFIG_LOC));
        if( state == ASSET_STATE_FAILED || state == ASSET_STATE_HERE )
            return DRIVE_NOT_FOUND;
        return DRIVE_TIMEOUT;
    }
    *out_resolved = drive_ui_loc_resolved(app, loc_id);

    for( ;; )
    {
        int i;

        if( cfg && cfg->transforms )
            for( i = 0; i < cfg->transform_count && count < cap; i++ )
            {
                int child = cfg->transforms[i];
                int seen = child < 0 || child == loc_id;
                int j;

                for( j = 0; !seen && j < count; j++ )
                    seen = out_slots[j] == child;
                if( seen )
                    continue;
                out_slots[count++] = child;
            }
        if( head >= count )
            break;
        cfg = CacheProvider_LocationGet(app->provider, out_slots[head++]);
    }
    *out_count = count;
    return DRIVE_OK;
}

enum DriveResult
DriveUi_Objs(struct App* app, int radius, struct DriveObjRow* out, int cap, int* out_count)
{
    int px = 0, pz = 0;
    int have_player;
    int aboard;
    int base_x, base_z;
    int count = 0;
    struct World_EntityPool* pool;
    int i;

    assert(app);
    assert(out);
    assert(cap > 0);
    assert(out_count);

    *out_count = 0;
    if( !app->world )
        return DRIVE_OK;

    have_player = drive_ui_search_origin(app, &px, &pz, &aboard);
    base_x = app->world->_base_tile_x;
    base_z = app->world->_base_tile_z;

    pool = &app->world->entities.obj_stack;
    if( drive_ui_debug() )
        fprintf(stderr,
            "drive_objs: obj_pool=%d have_player=%d at %d,%d%s base=%d,%d radius=%d\n",
            pool->count, have_player, px, pz, aboard ? " (aboard, via hull)" : "", base_x,
            base_z, radius);
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* stack = World_EntityPoolGet(pool, i);
        int tile_x, tile_z;
        long distance;
        int j, insert_at;

        if( !stack )
            continue;
        tile_x = base_x + stack->grid_position.x;
        tile_z = base_z + stack->grid_position.z;
        if( have_player && !drive_ui_within_radius(tile_x, tile_z, px, pz, radius) )
            continue;

        distance = have_player ? drive_ui_distance2(tile_x, tile_z, px, pz) : 0;
        insert_at = count < cap ? count : cap - 1;
        if( count >= cap )
        {
            long worst = have_player
                ? drive_ui_distance2(out[cap - 1].tile_x, out[cap - 1].tile_z, px, pz)
                : 0;
            if( have_player && distance >= worst )
                continue;
        }
        for( j = insert_at; j > 0; j-- )
        {
            long prev_distance = have_player
                ? drive_ui_distance2(out[j - 1].tile_x, out[j - 1].tile_z, px, pz)
                : 0;
            if( !have_player || prev_distance <= distance )
                break;
            out[j] = out[j - 1];
        }
        out[j].obj_id = stack->obj_id;
        out[j].count = stack->count;
        out[j].tile_x = tile_x;
        out[j].tile_z = tile_z;
        out[j].level = stack->grid_position.level;
        out[j].element_id = stack->element_id;
        if( count < cap )
            count++;
    }
    *out_count = count;
    return DRIVE_OK;
}

/*
 * Nearest-first insertion shared by the two hazard readers below: `rows` is
 * an array of `cap` records of `row_size` bytes, `distances` its parallel
 * keys. Answers the index the new record goes to (rows after it already
 * shifted down), or -1 when the array is full of nearer ones. Same order as
 * DriveUi_Npcs's inline insertion: ties keep pool order.
 */
static int
drive_ui_nearest_insert(
    void* rows, size_t row_size, long* distances, int* count, int cap, long distance)
{
    unsigned char* bytes = rows;
    int insert_at;
    int j;

    assert(rows);
    assert(distances);
    assert(count);
    assert(cap > 0);

    if( *count >= cap && distance >= distances[cap - 1] )
        return -1;
    insert_at = *count < cap ? *count : cap - 1;
    for( j = insert_at; j > 0 && distances[j - 1] > distance; j-- )
        ;
    if( insert_at > j )
    {
        memmove(bytes + (size_t)(j + 1) * row_size, bytes + (size_t)j * row_size,
            (size_t)(insert_at - j) * row_size);
        memmove(&distances[j + 1], &distances[j], (size_t)(insert_at - j) * sizeof(long));
    }
    distances[j] = distance;
    if( *count < cap )
        (*count)++;
    return j;
}

/* Every map graphic the ring holds, as scriptrun's d_spotanims answers, so the
 * two lanes see the same rows. 512 was enough for a Nylocas or Zebak wave, but
 * one Yama shadow wave is 514 tiles and two overlap in phase 3: the live rows
 * kept the nearest 512, never showed the second wave arrive, and the solver
 * walked into 16 waves a fight that scriptrun dodged (2026-11-10). */
#define DRIVE_UI_HAZARD_CAP APP_DRIVE_MAP_ANIM_CAP
/* api.drive.route: as many tiles as app_world_click.c routes a click over */
#define DRIVE_UI_ROUTE_CAP 4000

/* The spotanim rows from `anims` (n of them, oldest first). */
static int
drive_ui_spotanim_rows(
    struct App* app,
    struct App_DriveMapAnim const* anims,
    int n,
    int radius,
    struct DriveSpotanimRow* out,
    int cap)
{
    static long distances[DRIVE_UI_HAZARD_CAP];
    int px = 0, pz = 0;
    int have_player;
    int aboard;
    int count = 0;
    struct World_EntityPool* pool;
    int i;

    have_player = drive_ui_search_origin(app, &px, &pz, &aboard);
    pool = &app->world->entities.spotanim;
    for( i = 0; i < n; i++ )
    {
        struct App_DriveMapAnim const* a = &anims[i];
        int left = APP_DRIVE_MAP_ANIM_LIFE - App_DriveMapAnimElapsed(a);
        int e;
        int j;

        if( left < 0 )
            continue;
        if( have_player && !drive_ui_within_radius(a->x, a->z, px, pz, radius) )
            continue;
        j = drive_ui_nearest_insert(out, sizeof(*out), distances, &count, cap,
            have_player ? drive_ui_distance2(a->x, a->z, px, pz) : 0);
        if( j < 0 )
            continue;
        memset(&out[j], 0, sizeof(out[j]));
        out[j].spotanim_id = a->spotanim;
        out[j].tile_x = a->x;
        out[j].tile_z = a->z;
        out[j].level = a->level;
        out[j].active = 1;
        out[j].cycles_left = left;
        out[j].element_id = 0;
        out[j].seq = -1;
        out[j].seq_frame = 0;
        for( e = World_EntityPoolHead(pool); e != WORLD_ENTITY_NIL; e = World_EntityPoolNext(pool, e) )
        {
            struct WorldEntity_Spotanim const* spot = World_EntityPoolGet(pool, e);

            /* A graphic whose body has not landed has no element to read. */
            if( !spot || spot->spotanim_id != a->spotanim || spot->element_id < 0 )
                continue;
            if( app->world->_base_tile_x + (int)(spot->draw_position.x >> 7) != a->x
                || app->world->_base_tile_z + (int)(spot->draw_position.z >> 7) != a->z )
                continue;
            out[j].element_id = spot->element_id;
            drive_ui_element_seq(app, spot->element_id, &out[j].seq, &out[j].seq_frame);
            break;
        }
    }
    return count;
}

enum DriveResult
DriveUi_Spotanims(
    struct App* app, int radius, struct DriveSpotanimRow* out, int cap, int* out_count)
{
    /*
     * FROM THE PACKETS, NOT THE POOL, as DriveUi_Projectiles below and for the
     * same reason: the world's graphic draws once its spotanim's assets land,
     * and the rows are what the server said, in the server's ticks. These
     * rows are the applied MAP_ANIMs (App_DriveMapAnimNote, kept in the
     * effect log) with scriptrun's arithmetic (torirs_server_scriptrun.c
     * d_spotanims): active, and cycles_left from a 40-tick life counted from
     * the apply in whole server ticks (App_DriveMapAnimElapsed), not off the
     * client's cycle. The scene element and its seq are filled from the
     * pool's graphic on that tile once its body has landed (0 / -1 before,
     * scriptrun's values); no solver reads them.
     */
    static struct App_DriveMapAnim logged[APP_DRIVE_EFFECT_LOG_CAPACITY];
    int n;

    assert(app);
    assert(out);
    assert(cap > 0);
    assert(cap <= DRIVE_UI_HAZARD_CAP);
    assert(out_count);

    *out_count = 0;
    if( !app->world )
        return DRIVE_OK;

    n = App_DriveEffectMapAnims(app, logged, APP_DRIVE_EFFECT_LOG_CAPACITY);
    *out_count = drive_ui_spotanim_rows(app, logged, n, radius, out, cap);
    return DRIVE_OK;
}

/* The projectile rows from `shots` (n of them, oldest first). */
static int
drive_ui_projectile_rows(
    struct App* app,
    struct App_DriveProjectile const* shots,
    int n,
    int radius,
    struct DriveProjectileRow* out,
    int cap)
{
    int px = 0, pz = 0;
    int have_player = 0;
    int aboard;
    int now_tick, count = 0;
    int i;

    if( radius > 0 )
        have_player = drive_ui_search_origin(app, &px, &pz, &aboard);
    now_tick = PluginDrive_ServerTick();
    for( i = 0; i < n && count < cap; i++ )
    {
        struct App_DriveProjectile const* p = &shots[i];
        int elapsed = (now_tick - PluginDrive_ServerTickOfCycle(p->cycle)) * APP_SERVER_TICK_LOGIC_CYCLES;
        struct DriveProjectileRow* row;

        /* Gone once its flight is over, counted in the same whole ticks
         * scriptrun prunes by (ScriptrunCore_BeginTick keeps a projectile
         * while launch + end_delay >= the tick's cycle). The client's own
         * cycle drifts against the server tick and moves mid-tick, so a
         * row expired on it outlived scriptrun's by a tick: the Maiden
         * freezer saw a landed blood throw again and keyed it as a new
         * pool (seed mxp, 2026-10-09). */
        if( elapsed > p->end_delay )
            continue;
        if( have_player && !drive_ui_within_radius(p->dst_x, p->dst_z, px, pz, radius) )
            continue;
        row = &out[count++];
        memset(row, 0, sizeof(*row));
        row->spotanim_id = p->spotanim;
        row->src_tile_x = p->src_x;
        row->src_tile_z = p->src_z;
        row->dst_tile_x = p->dst_x;
        row->dst_tile_z = p->dst_z;
        row->level = p->level;
        row->target = p->target;
        row->target_npc_slot = p->target > 0 ? p->target - 1 : -1;
        row->launched = elapsed >= p->start_delay;
        row->cycles_left = p->end_delay - elapsed > 0 ? p->end_delay - elapsed : 0;
        row->duration = p->end_delay;
        row->element_id = 0;
        row->seq = -1;
        row->seq_frame = 0;
    }
    return count;
}

enum DriveResult
DriveUi_Projectiles(
    struct App* app, int radius, struct DriveProjectileRow* out, int cap, int* out_count)
{
    /*
     * FROM THE PACKETS, NOT THE POOL. The world's projectile exists from its
     * packet but draws once its spotanim's assets land, and a pool read a
     * frame after the fence counted its flight from that frame, where
     * scriptrun counts from the tick's end. These rows are the applied
     * MAP_PROJANIMs (App_DriveProjectileNote, kept in the effect log), in
     * packet order, with scriptrun's arithmetic (torirs_server_scriptrun.c
     * d_projectiles): elapsed is whole ticks from the tick that SENT it
     * (PluginDrive_ServerTickOfCycle) to the tick perceived now, so a row
     * read on the tick its packet is perceived has elapsed 30 on both lanes.
     * No seq, no element: the model is the drawing's business, not the
     * driver's.
     */
    static struct App_DriveProjectile logged[APP_DRIVE_EFFECT_LOG_CAPACITY / 2];

    assert(app);
    assert(out);
    assert(cap > 0);
    assert(cap <= DRIVE_UI_HAZARD_CAP);
    assert(out_count);

    *out_count = 0;
    if( !app->world )
        return DRIVE_OK;

    *out_count = drive_ui_projectile_rows(
        app, logged, App_DriveEffectProjectiles(app, logged, APP_DRIVE_EFFECT_LOG_CAPACITY / 2),
        radius, out, cap);
    return DRIVE_OK;
}

enum DriveResult
DriveUi_PlayerTile(struct App* app, int* out_x, int* out_z, int* out_level)
{
    int dest_x, dest_z, flag_x, flag_z, draw_x, draw_z;

    assert(app);
    assert(out_x);
    assert(out_z);
    assert(out_level);

    if( !App_LocalPlayerTiles(
            app, out_x, out_z, out_level, &dest_x, &dest_z, &flag_x, &flag_z, &draw_x, &draw_z) )
    {
        *out_x = 0;
        *out_z = 0;
        *out_level = 0;
        return DRIVE_NOT_VISIBLE;
    }
    return DRIVE_OK;
}

/*
 * api.drive.route (owner_rooms4, 2026-10-07; the owner: "Does the lua
 * scripting engine have access to a function that provides the full path? It
 * should."). The walk a click on (dst_x, dst_z) would take, as the client's
 * own collision map answers it: collision_map_route_tiles -- the same flood
 * and backtrace ToriRSServer_SceneRoute / _SceneRouteOp run on the server
 * (collision_map.c collision_flood: west, east, south, north, then the four
 * diagonals; a diagonal needs both its sides open) -- from the player's whole
 * tile (route[0], App_LocalPlayerTiles), every tile in walk order. With
 * entity_size > 0 the arrival is the reach of an entity of that size whose
 * south-west tile is dst (the npc approach app_try_move_npc builds under the
 * RECT model, the op click's nearest search); 0 is a ground click (the ground
 * nearest model, as the click itself). Absolute tiles in and out. Every seat
 * has it: a party member has no server of its own.
 *
 * Why (the Bloat Normal trio, _play_bloat t227-229): the plan judged a walk
 * by two straight shapes toward its tile, the server routed it round the
 * tank's corner and the tick ended on a falling-flesh shadow.
 */
enum DriveResult
DriveUi_Route(
    struct App* app,
    int dst_x,
    int dst_z,
    int entity_size,
    int range,
    int steps_per_tick,
    int from_x,
    int from_z,
    int* out_x,
    int* out_z,
    int cap,
    int* out_count,
    int* out_arrive_x,
    int* out_arrive_z,
    int* out_nearest)
{
    struct WorldEntity_Player* player;
    struct CollisionMap* cm;
    struct CollisionNearestOpts nearest_opts = { 0 };
    struct CollisionApproach approach = { 0 };
    int src_x, src_z, level;
    int base_x, base_z, arrive_x, arrive_z, nearest = 0;
    int steps;
    int i;

    assert(app);
    assert(out_x);
    assert(out_z);
    assert(cap > 0);
    assert(out_count);
    assert(out_arrive_x);
    assert(out_arrive_z);
    assert(out_nearest);
    assert(entity_size >= 0);
    assert(steps_per_tick >= 1);

    *out_count = 0;
    *out_nearest = 0;
    if( !app->world || !app->world->load_complete )
        return DRIVE_NOT_VISIBLE;
    player = drive_ui_local_player(app);
    if( !player )
        return DRIVE_NOT_VISIBLE;
    level = player->grid_position.level;
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = drive_ui_collision_maps(app)[level];
    if( !cm )
        return DRIVE_NO_ROW;
    base_x = app->world->_base_tile_x;
    base_z = app->world->_base_tile_z;
    if( from_x >= 0 && from_z >= 0 )
    {
        src_x = from_x - base_x;
        src_z = from_z - base_z;
        if( src_x < 0 || src_z < 0 || src_x >= app->world->_scene_size ||
            src_z >= app->world->_scene_size )
            return DRIVE_REFUSED;
    }
    else if( player->pathing.route_length > 0 )
    {
        src_x = player->pathing.route_x[0];
        src_z = player->pathing.route_z[0];
    }
    else
    {
        src_x = player->grid_position.x;
        src_z = player->grid_position.z;
    }
    if( dst_x - base_x < 0 || dst_z - base_z < 0 || dst_x - base_x >= app->world->_scene_size ||
        dst_z - base_z >= app->world->_scene_size )
        return DRIVE_REFUSED;
    if( entity_size > 0 )
    {
        collision_approach_from_shape(-2, 0, entity_size, entity_size, 0, 1, &approach);
        nearest_opts.range = app->features.op_click_nearest_range;
        nearest_opts.max_dist = 100;
        nearest_opts.rank_by_rect_distance = app->features.nearest_ranks_by_rect_distance;
        nearest_opts.unbounded = 0;
    }
    else
    {
        collision_nearest_opts_from_model(app->features.ground_click_nearest_model, &nearest_opts);
        nearest_opts.unbounded = app->features.ground_click_nearest_unbounded;
    }
    arrive_x = dst_x - base_x;
    arrive_z = dst_z - base_z;
    steps = collision_map_route_tiles(
        cm, src_x, src_z, dst_x - base_x, dst_z - base_z, entity_size > 0 ? &approach : NULL,
        &nearest_opts, out_x, out_z, cap, &nearest, &arrive_x, &arrive_z);
    if( steps < 0 )
        return DRIVE_NOT_FOUND;
    if( range >= 0 && entity_size > 0 )
        steps = collision_route_cut_in_range(cm, src_x, src_z, out_x, out_z, steps, steps_per_tick,
                                             dst_x - base_x, dst_z - base_z, entity_size, range);
    if( range >= 0 && entity_size > 0 )
    {
        arrive_x = steps > 0 ? out_x[steps - 1] : src_x;
        arrive_z = steps > 0 ? out_z[steps - 1] : src_z;
    }
    for( i = 0; i < steps; i++ )
    {
        out_x[i] += base_x;
        out_z[i] += base_z;
    }
    *out_count = steps;
    *out_arrive_x = arrive_x + base_x;
    *out_arrive_z = arrive_z + base_z;
    *out_nearest = nearest;
    return DRIVE_OK;
}

enum DriveResult
DriveUi_Key(struct App* app, char const* name, int down)
{
    struct ToriRS_CmdBus* bus;
    int key;

    assert(app);
    assert(name);

    /* The bus main.c drains every loop iteration, handed to the driver once a
     * frame by content_test.c the same way the embed pointer is. A push from
     * inside on_frame_start is drained on the NEXT iteration, which is the
     * extra frame every cadence in this driver budgets for. */
    bus = PluginDriveCore_CmdBus();
    if( !bus )
        return DRIVE_UNSUPPORTED;

    key = LibToriRS_OsrsKeyFromName(name);
    /* A name this keymap does not know is the test author's typo, not a
     * contract violation: answer refused and let the ledger name it. */
    if( key < 0 )
        return DRIVE_REFUSED;

    /* content_test.c:610-624's "key " cheat, which is the proven shape: the
     * down edge carries its character echo, because one real client frame's
     * input would carry both. */
    if( down )
    {
        CmdBus_PushOsrsKey(bus, key, 1, 1);
        CmdBus_PushKeyEvent(bus, key, 0, 0);
    }
    else
    {
        CmdBus_PushOsrsKey(bus, key, 0, 0);
    }
    return DRIVE_OK;
}

enum DriveResult
DriveUi_Text(struct App* app, char const* text)
{
    struct ToriRS_CmdBus* bus;
    size_t length;
    size_t i;

    assert(app);
    assert(text);

    bus = PluginDriveCore_CmdBus();
    if( !bus )
        return DRIVE_UNSUPPORTED;

    /* A test author's typo -- an empty string, a control character, something
     * longer than the chat line holds -- is a legitimate refusal, not a
     * contract violation. Same bounds as content_test.c:596-608. */
    length = strlen(text);
    if( length < 1 || length > 63 )
        return DRIVE_REFUSED;
    for( i = 0; i < length; i++ )
        if( (unsigned char)text[i] < 0x20 || (unsigned char)text[i] > 0x7e )
            return DRIVE_REFUSED;

    for( i = 0; i < length; i++ )
        CmdBus_PushKeyEvent(bus, -1, (int)(unsigned char)text[i], 0);
    return DRIVE_OK;
}

/* One capture outstanding at a time: t.shot is awaited synchronously by the
 * coroutine that requested it (core.lua's flush happens before the next
 * step), so a second name can only arrive after this one settles. */
static char g_drive_ui_shot_path[1024];

/*
 * QD-11: the slot leaving app->plugin_screenshots is not the same moment as
 * the file landing on disk, and this counts the polls spent in that gap.
 *
 * The write-back is Task_PluginAssetWrite (app_plugin_assets.c:390,
 * task_plugin_io.c:550-563): queued the frame the slot is released, and run
 * -- write-then-rename, platform_x_io.c:508-556 -- on a LATER pass of the
 * async task budget (app_load_queue.c's step loop). App_AsyncPending(app) looked
 * like the right gate here (it is what content_test.c's own equivalent poll
 * effectively waits behind, content_test.c:700 before its stat at :973), but
 * it is measured wrong for this call site: drive_pump_once runs from
 * on_frame_start (ARCHITECT.md A1), which is BEFORE this frame's async
 * budget loop, so the flag this function would read is the ONE FRAME STALE
 * value left by the frame before -- the one that queued the write, not the
 * one running it. Traced live (TORIRS_STDERR_UNBUFFERED=1, a t.shot smoke
 * script): the first poll after the slot clears sees async_pending=0 and
 * stat()=-1 in the same breath, every time -- the exact false refusal the
 * finding reported (4 of 4 shots). A bounded retry count sidesteps the
 * staleness instead of chasing it: the write is at most a couple of frames
 * behind the slot clearing (one to run the write, one for this poll to see
 * it), so a small bound clears the ordinary case in 1-2 polls and still
 * refuses a genuine failure (a write error logs and returns with no file,
 * task_plugin_io.c:558-560) well inside ui.lua's outer 3-SERVER-TICK
 * deadline (ui.lua:186-195), rather than leaving this static stuck for the
 * rest of the run.
 */
#define DRIVE_UI_SHOT_MISS_BUDGET 60
static int g_drive_ui_shot_misses;

/*
 * The unchanged frame, and why a picture of it is not written.
 *
 * t.exec/t.check shoot after EVERY verb, including the many that change
 * nothing on screen -- an await that was already satisfied, a count read out
 * of the backpack, a walk to a tile the player is standing on. Four
 * consecutive shots of Sheep Herder (equip-trousers, sheep1-present,
 * walk-near-sheep1, blocked) came out BYTE-IDENTICAL, and gate.py's
 * duplicate-MD5 rule -- which exists to catch a driver that drove nothing --
 * then failed the quest for it. The author had done nothing wrong; the
 * harness had photographed the same frame four times and the gate called
 * that a dead driver.
 *
 * So the driver stops writing the same picture twice in a row of its own
 * accord: a capture whose bytes are identical to the LAST SHOT THIS RUN
 * ACTUALLY WROTE is deleted again and answered ("ok", "unchanged since
 * <that shot's name>"), the Lua side drops the name from the row's `shots`
 * column, and the row's detail says `[frame unchanged]` instead. The gate's
 * duplicate-MD5 rule is left exactly as it was: it can no longer fire on
 * this class at all, and it still catches a driver whose every INTERACTION
 * produced the same frame, because those shots are the ones that are
 * suppressed rather than duplicated -- a quest that really drove nothing
 * ends up with one PNG and a ledger full of `[frame unchanged]`, which is
 * far more legible than N copies of one picture.
 *
 * The comparison is the written PNG's own bytes, not the framebuffer: the
 * pixels this capture is made of live in app_plugin_screenshots_write
 * (src/app/app_plugin_assets.c), one frame shared by every plugin's pending
 * request and encoded there once -- reaching into that shared path to hash
 * it for the quest driver alone is a bigger change, in a file this owner
 * does not own, for the same answer. Encoding is deterministic (one
 * tdefl_write_image_to_png_file_in_memory_ex call with fixed settings), so
 * equal frames are equal files and "byte-identical PNG" is precisely the
 * equivalence gate.py's MD5 rule already measures.
 *
 * `keep` is the one way past it, and t.exec's `<name>-FAIL` capture is what
 * it is for: a FAIL row must keep its picture even when the failing verb
 * changed nothing, because that picture is the first thing a human opens.
 * A kept shot still becomes the new "last written", so the next capture is
 * compared against what is really on disk.
 */
static unsigned char* g_drive_ui_shot_last_bytes;
static long g_drive_ui_shot_last_size;
static char g_drive_ui_shot_last_name[192];
/* The in-flight request's own name and keep flag: the poll branch below is
 * re-entered a frame or two later and only the REQUEST knew them. */
static char g_drive_ui_shot_name[192];
static int g_drive_ui_shot_keep;

static unsigned char*
drive_ui_shot_read(char const* path, long* out_size)
{
    FILE* file;
    unsigned char* bytes;
    long size;

    assert(path);
    assert(out_size);

    *out_size = 0;
    file = fopen(path, "rb");
    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 )
    {
        fclose(file);
        return NULL;
    }
    size = ftell(file);
    if( size <= 0 )
    {
        fclose(file);
        return NULL;
    }
    rewind(file);
    bytes = ToriMem_Alloc(ToriMem_Plugins(), (size_t)size);
    if( fread(bytes, 1, (size_t)size, file) != (size_t)size )
    {
        ToriMem_Free(ToriMem_Plugins(), bytes);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = size;
    return bytes;
}

/* 1 when `path` is byte-identical to the last shot this run wrote -- in
 * which case `path` is removed again and the cache is left naming that
 * earlier shot. 0 otherwise, and then `path` IS the last shot from here on. */
static int
drive_ui_shot_dedupe(char const* path, char const* name, int keep)
{
    unsigned char* bytes;
    long size = 0;

    assert(path);
    assert(name);

    bytes = drive_ui_shot_read(path, &size);
    if( !bytes )
    {
        /* stat() said there was a file and it could not be read back. Forget
         * what the last frame was rather than compare the NEXT shot against
         * a cache that no longer describes anything on disk: an unreadable
         * capture costs one duplicate picture at worst, a stale cache
         * silently drops a frame that really did change. */
        ToriMem_Free(ToriMem_Plugins(), g_drive_ui_shot_last_bytes);
        g_drive_ui_shot_last_bytes = NULL;
        g_drive_ui_shot_last_size = 0;
        g_drive_ui_shot_last_name[0] = '\0';
        return 0;
    }
    if( !keep && g_drive_ui_shot_last_bytes && size == g_drive_ui_shot_last_size &&
        memcmp(bytes, g_drive_ui_shot_last_bytes, (size_t)size) == 0 )
    {
        ToriMem_Free(ToriMem_Plugins(), bytes);
        remove(path);
        return 1;
    }
    ToriMem_Free(ToriMem_Plugins(), g_drive_ui_shot_last_bytes);
    g_drive_ui_shot_last_bytes = bytes;
    g_drive_ui_shot_last_size = size;
    snprintf(g_drive_ui_shot_last_name, sizeof(g_drive_ui_shot_last_name), "%s", name);
    return 0;
}

/* The loc index and the read's scratch, freed with the driver. The world
 * holds nothing of the index's: its journal is read, not subscribed to. */
static void
drive_loc_index_release(void)
{
    ToriMem_Free(ToriMem_Plugins(), g_drive_loc_index.slots);
    ToriMem_Free(ToriMem_Plugins(), g_drive_loc_index.id_head);
    ToriMem_Free(ToriMem_Plugins(), g_drive_loc_index.tile_head);
    memset(&g_drive_loc_index, 0, sizeof(g_drive_loc_index));
    ToriMem_Free(ToriMem_Plugins(), g_drive_loc_gather);
    ToriMem_Free(ToriMem_Plugins(), g_drive_loc_keys);
    g_drive_loc_gather = NULL;
    g_drive_loc_keys = NULL;
    g_drive_loc_gather_cap = 0;
}

/* The row buffers the api_drive list verbs fill (up to 8192 rows, ~100 KB
 * each): made the first time each verb runs and kept, since a quest asks
 * them every step; a process that never drives carries none of them.
 * DriveUi_Shutdown ends them. Kept rather than made per call: a Lua error
 * raised between the make and the free (luaL_argcheck) would leak it. */
enum
{
    DRIVE_UI_ROWS_LOCS,
    DRIVE_UI_ROWS_LOC_COPIES,
    DRIVE_UI_ROWS_LOC_FIND,
    DRIVE_UI_ROWS_OBJS,
    DRIVE_UI_ROWS_LOCS_OF,
    DRIVE_UI_ROWS_SPOTANIMS,
    DRIVE_UI_ROWS_PROJECTILES,
    DRIVE_UI_ROWS_COUNT
};
static void* g_drive_ui_rows[DRIVE_UI_ROWS_COUNT];

static void*
drive_ui_rows(
    int which,
    size_t bytes)
{
    assert(which >= 0);
    assert(which < DRIVE_UI_ROWS_COUNT);
    if( !g_drive_ui_rows[which] )
    {
        g_drive_ui_rows[which] = ToriMem_Alloc(ToriMem_Plugins(), bytes);
        assert(g_drive_ui_rows[which]);
    }
    return g_drive_ui_rows[which];
}

void
DriveUi_Shutdown(void)
{
    drive_loc_index_release();
    /* The planner's tables (api_drive.aplan, yellow_chains), made on first use. */
    action_plan_free();
    for( int i = 0; i < DRIVE_UI_ROWS_COUNT; i++ )
    {
        ToriMem_Free(ToriMem_Plugins(), g_drive_ui_rows[i]);
        g_drive_ui_rows[i] = NULL;
    }
    ToriMem_Free(ToriMem_Plugins(), g_drive_ui_shot_last_bytes);
    g_drive_ui_shot_last_bytes = NULL;
    g_drive_ui_shot_last_size = 0;
    g_drive_ui_shot_last_name[0] = '\0';
}

/* THE SHOT'S FILE NAME (TEST-3, waves seam pass 7, 2026-10-05).
 *
 * A capture's file is <session>/shots/<name>.png, and the name is the ledger
 * row's own (core.lua's "NNN-<step>"). The screenshot slot it is queued in
 * (struct PluginScreenshot's name, plugin/plugin_screenshots.h) holds 71
 * characters, and a name that did not fit used to be cut there, ".png" and
 * all:
 * "089-spec.nibblers_and_pillars.nibbler_player_hits_while_pillar_stands.p"
 * was written with no extension, and gate.py then failed a green row for
 * claiming a shot that was not on disk. Wave spec rows are long by
 * construction (spec.<unit>.<mechanic>).
 *
 * So a name too long for the slot is SHORTENED HERE, never cut: the first
 * DRIVE_UI_SHOT_HEAD characters (the NNN- number and the row's head), a "~",
 * eight hex digits of the FNV-1a 32 hash of the WHOLE name, a "~", and the
 * last DRIVE_UI_SHOT_TAIL characters (so a "-FAIL" capture still says so).
 * The stem is exactly the slot's capacity less ".png". A name that fits is
 * written byte-for-byte as before. gate.py's shot_file_stem mirrors this rule
 * (the two must agree: the ledger's `shots` column keeps the row's own name),
 * and ui.lua's QD.shot notes "shot <name> is file <file>" in the row's detail
 * whenever the two differ. */
#define DRIVE_UI_SHOT_HASH_DIGITS 8
#define DRIVE_UI_SHOT_TAIL 8

static unsigned int
drive_ui_shot_name_hash(char const* name)
{
    unsigned int hash = 2166136261u;
    unsigned char const* cursor;

    assert(name);

    for( cursor = (unsigned char const*)name; *cursor; cursor++ )
    {
        hash ^= (unsigned int)*cursor;
        hash *= 16777619u;
    }
    return hash;
}

static void
drive_ui_shot_file_stem(char const* name, size_t stem_max, char* out, size_t out_cap)
{
    size_t length;
    size_t head;

    assert(name);
    assert(out);
    assert(stem_max > DRIVE_UI_SHOT_HASH_DIGITS + DRIVE_UI_SHOT_TAIL + 2);
    assert(out_cap > stem_max);

    length = strlen(name);
    if( length <= stem_max )
    {
        snprintf(out, out_cap, "%s", name);
        return;
    }
    head = stem_max - DRIVE_UI_SHOT_HASH_DIGITS - DRIVE_UI_SHOT_TAIL - 2;
    snprintf(out, out_cap, "%.*s~%08x~%s", (int)head, name,
             drive_ui_shot_name_hash(name), name + length - DRIVE_UI_SHOT_TAIL);
    assert(strlen(out) == stem_max);
}

static enum DriveResult
drive_ui_shot(
    struct App* app,
    char const* name,
    int keep,
    char* out_path,
    int out_cap,
    int* out_unchanged)
{
    char const* session_dir;
    char dir[900];
    char filename[164];
    char stem[sizeof(filename) - 4];
    struct stat info;
    int i;

    assert(app);
    assert(name);
    assert(out_path);
    assert(out_cap > 0);

    out_path[0] = '\0';
    if( out_unchanged )
        *out_unchanged = 0;

    if( g_drive_ui_shot_path[0] )
    {
        /* A request is already in flight: poll it, exactly as
         * content_test.c:964-971 does -- still registered under
         * app->plugin_screenshots means the renderer has not written it yet;
         * DRIVE_TIMEOUT here is this function's own private "not yet"
         * signal, re-checked by ui.lua's await loop, and is never the value
         * a test sees (t.shot's declared result set is ok/refused). */
        if( PluginScreenshots_IsWaiting(&app->plugin_screenshots, g_drive_ui_shot_path) )
            return DRIVE_TIMEOUT;
        if( stat(g_drive_ui_shot_path, &info) == 0 && info.st_size > 0 )
        {
            /* The banner above: an identical picture is deleted again and
             * the answer names the shot it would have duplicated, so the
             * detail a test sees is never a path that is not there. */
            int unchanged = drive_ui_shot_dedupe(
                g_drive_ui_shot_path, g_drive_ui_shot_name, g_drive_ui_shot_keep);
            if( unchanged )
                snprintf(out_path, (size_t)out_cap, "unchanged since %s",
                         g_drive_ui_shot_last_name);
            else
                snprintf(out_path, (size_t)out_cap, "%s", g_drive_ui_shot_path);
            if( out_unchanged )
                *out_unchanged = unchanged;
            g_drive_ui_shot_path[0] = '\0';
            g_drive_ui_shot_misses = 0;
            return DRIVE_OK;
        }
        /* See the banner above: the slot is clear but the write-back has not
         * landed on disk yet, ordinarily for one or two more polls. */
        if( ++g_drive_ui_shot_misses < DRIVE_UI_SHOT_MISS_BUDGET )
            return DRIVE_TIMEOUT;
        g_drive_ui_shot_path[0] = '\0';
        g_drive_ui_shot_misses = 0;
        return DRIVE_REFUSED;
    }

    session_dir = DriveCore_SessionDir();
    if( !session_dir )
        return DRIVE_REFUSED;
    snprintf(dir, sizeof(dir), "%s/shots", session_dir);
    /* The slot's capacity less ".png": see THE SHOT'S FILE NAME above. */
    drive_ui_shot_file_stem(
        name, PLUGIN_SCREENSHOT_NAME_CAP - 1 - strlen(".png"), stem, sizeof(stem));
    snprintf(filename, sizeof(filename), "%s.png", stem);
    if( !App_RequestScreenshot(app, dir, filename, g_drive_ui_shot_path, sizeof(g_drive_ui_shot_path)) )
    {
        g_drive_ui_shot_path[0] = '\0';
        return DRIVE_REFUSED;
    }
    /* content_test.c:355's own capture() removes any stale file at this path
     * first, so a leftover from an earlier run cannot be mistaken for this
     * one's completion. */
    remove(g_drive_ui_shot_path);
    snprintf(g_drive_ui_shot_name, sizeof(g_drive_ui_shot_name), "%s", name);
    g_drive_ui_shot_keep = keep;
    g_drive_ui_shot_misses = 0;
    RedrawRequest_Raise(&app->redraw_request);
    return DRIVE_TIMEOUT; /* queued; the caller polls again next frame */
}

/* The declared seam (torirs_plugin_drive.h), unchanged: a caller that has no
 * opinion about duplicate frames gets the ordinary suppressing capture. */
enum DriveResult
DriveUi_Shot(struct App* app, char const* name, char* out_path, int out_cap)
{
    return drive_ui_shot(app, name, 0, out_path, out_cap, NULL);
}

/* -------------------------------------------------------------- Lua thunks */

static int
lua_drive_group_present(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int interface_id = PluginDrive_ArgInt(L, 1);
    int present = 0;
    enum DriveResult result;

    assert(app);
    result = DriveUi_GroupPresent(app, interface_id, &present);
    lua_pushstring(L, DriveResultName(result));
    lua_pushboolean(L, present);
    return 2;
}

static int
lua_drive_component(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* symbol = PluginDrive_ArgString(L, 1);
    int sub = PluginDrive_ArgOptInt(L, 2, -1);
    int component_id = -1;
    enum DriveResult result;

    assert(app);
    result = DriveUi_Component(app, symbol, sub, &component_id);
    lua_pushstring(L, DriveResultName(result));
    /* A child's handle is its PARENT's component id and its sub
     * (PluginDrive_Handle): a cc_create child carries an id of its own that
     * no symbol names, so the parent and the sub are what find it again --
     * the pair the client's press reports and the server armed. */
    if( result == DRIVE_OK && sub >= 0 )
    {
        int parent_component_id = -1;
        enum DriveResult parent_result = DriveUi_Component(app, symbol, -1, &parent_component_id);
        assert(parent_result == DRIVE_OK);
        (void)parent_result;
        lua_pushinteger(L, (lua_Integer)PluginDrive_Handle(parent_component_id, sub));
    }
    else if( result == DRIVE_OK )
        lua_pushinteger(L, component_id);
    else
        lua_pushnil(L);
    return 2;
}

/* api_drive.model_pose(symbol [, sub]) -> result, {component, model, xan,
 * yan, zan, zoom, x_speed, y_speed} | nil. */
static int
lua_drive_model_pose(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* symbol = PluginDrive_ArgString(L, 1);
    int sub = PluginDrive_ArgOptInt(L, 2, -1);
    struct DriveUiModelPose pose;
    enum DriveResult result;

    assert(app);
    result = drive_ui_model_pose(app, symbol, sub, &pose);
    lua_pushstring(L, DriveResultName(result));
    if( result != DRIVE_OK )
    {
        lua_pushnil(L);
        return 2;
    }
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, pose.component_id);
    lua_setfield(L, -2, "component");
    lua_pushinteger(L, pose.model);
    lua_setfield(L, -2, "model");
    lua_pushinteger(L, pose.xan);
    lua_setfield(L, -2, "xan");
    lua_pushinteger(L, pose.yan);
    lua_setfield(L, -2, "yan");
    lua_pushinteger(L, pose.zan);
    lua_setfield(L, -2, "zan");
    lua_pushinteger(L, pose.zoom);
    lua_setfield(L, -2, "zoom");
    lua_pushinteger(L, pose.rotate_x_speed);
    lua_setfield(L, -2, "x_speed");
    lua_pushinteger(L, pose.rotate_y_speed);
    lua_setfield(L, -2, "y_speed");
    return 2;
}

static int
lua_drive_if_click(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int64_t widget = PluginDrive_ArgHandle(L, 1);
    int op = PluginDrive_ArgInt(L, 2);
    enum DriveResult result;

    assert(app);
    result = DriveUi_IfClick(app, widget, op);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_tab(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int tab_number = PluginDrive_ArgInt(L, 1);
    enum DriveResult result;

    assert(app);
    result = DriveUi_Tab(app, tab_number);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_tab_by_name(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* name = PluginDrive_ArgString(L, 1);
    int tab_number = -1;
    enum DriveResult result;

    assert(app);
    result = DriveUi_TabByName(app, name, &tab_number);
    lua_pushstring(L, DriveResultName(result));
    if( result == DRIVE_OK )
        lua_pushinteger(L, tab_number);
    else
        lua_pushnil(L);
    return 2;
}

static int
lua_drive_modal_live(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int live = 0;
    enum DriveResult result;

    assert(app);
    result = DriveUi_ModalLive(app, &live);
    lua_pushstring(L, DriveResultName(result));
    lua_pushboolean(L, live);
    return 2;
}

/* api_drive.menu_rect([x, y]) -> ("ok", {x, y, width, height, margin, hit})
 * while a minimenu is up, ("closed", nil) when none is (DriveUi_MenuRect's
 * banner).  `margin` is UIMinimenu_HitOption's close margin.  `hit` answers
 * "what would a press at (x, y) do": a 1-based index into api_drive.menu_rows()
 * (the row it would SELECT), -1 swallowed (title bar or margin), -2 outside
 * (the menu closes); -2 when no point is passed. */
static int
lua_drive_menu_rect(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int has_point = lua_gettop(L) >= 2;
    int point_x = PluginDrive_ArgOptInt(L, 1, 0);
    int point_y = PluginDrive_ArgOptInt(L, 2, 0);
    int visible = 0;
    int x = 0, y = 0, width = 0, height = 0, hit = -2;
    enum DriveResult result;

    assert(app);
    result = DriveUi_MenuRect(
        app, has_point, point_x, point_y, &visible, &x, &y, &width, &height, &hit);
    if( result != DRIVE_OK || !visible )
    {
        lua_pushstring(L, DriveResultName(result != DRIVE_OK ? result : DRIVE_CLOSED));
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, y);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, width);
    lua_setfield(L, -2, "width");
    lua_pushinteger(L, height);
    lua_setfield(L, -2, "height");
    lua_pushinteger(L, 10);
    lua_setfield(L, -2, "margin");
    lua_pushinteger(L, hit >= 0 ? hit + 1 : hit);
    lua_setfield(L, -2, "hit");
    return 2;
}

static void
drive_ui_push_npc_row(struct lua_State* L, struct DriveNpcRow const* row)
{
    lua_newtable(L);
    lua_pushinteger(L, row->slot);
    lua_setfield(L, -2, "slot");
    lua_pushinteger(L, row->npc_id);
    lua_setfield(L, -2, "npc_id");
    lua_pushinteger(L, row->base_npc_id);
    lua_setfield(L, -2, "base_npc_id");
    lua_pushinteger(L, row->tile_x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, row->tile_z);
    lua_setfield(L, -2, "z");
    lua_pushinteger(L, row->server_x);
    lua_setfield(L, -2, "server_x");
    lua_pushinteger(L, row->server_z);
    lua_setfield(L, -2, "server_z");
    lua_pushinteger(L, row->level);
    lua_setfield(L, -2, "level");
    lua_pushinteger(L, row->element_id);
    lua_setfield(L, -2, "element_id");
    /* The combat half (struct DriveNpcRow): a RATIO out of the healthbar
     * type's own denominator, never hitpoints -- the client is never told an
     * npc's hitpoints.  -1/-1 is "no bar has ever been sent for this npc". */
    lua_pushinteger(L, row->health_ratio);
    lua_setfield(L, -2, "health_ratio");
    lua_pushinteger(L, row->health_scale);
    lua_setfield(L, -2, "health_scale");
    lua_pushboolean(L, row->health_active);
    lua_setfield(L, -2, "health_active");
    lua_pushinteger(L, row->hit_damage);
    lua_setfield(L, -2, "hit_damage");
    lua_newtable(L);
    for( int k = 0; k < row->splat_count; k++ )
    {
        lua_newtable(L);
        lua_pushinteger(L, row->splat_damage[k]);
        lua_setfield(L, -2, "damage");
        lua_pushinteger(L, row->splat_type[k]);
        lua_setfield(L, -2, "type");
        lua_pushinteger(L, row->splat_start[k]);
        lua_setfield(L, -2, "start");
        lua_rawseti(L, -2, k + 1);
    }
    lua_setfield(L, -2, "splats");
    lua_pushinteger(L, row->hit_cycle);
    lua_setfield(L, -2, "hit_cycle");
    lua_pushinteger(L, row->yaw);
    lua_setfield(L, -2, "yaw");
    lua_pushinteger(L, row->dst_yaw);
    lua_setfield(L, -2, "dst_yaw");
    lua_pushinteger(L, row->anim_primary);
    lua_setfield(L, -2, "anim_primary");
    lua_pushinteger(L, row->anim_secondary);
    lua_setfield(L, -2, "anim_secondary");
    lua_pushinteger(L, row->facing_entity);
    lua_setfield(L, -2, "facing_entity");
    lua_pushinteger(L, row->view_id);
    lua_setfield(L, -2, "view_id");
    lua_pushinteger(L, row->draw_x);
    lua_setfield(L, -2, "draw_x");
    lua_pushinteger(L, row->draw_z);
    lua_setfield(L, -2, "draw_z");
    lua_pushstring(L, row->name);
    lua_setfield(L, -2, "name");
    /* The overhead half: `npc_say`'s SAY mask, which never reaches the
     * chatbox (SS_OP_NPC_SAY) and so is invisible to api_drive.messages.
     * Always a string here: "" is "nothing overhead".  A `nil` therefore
     * means one thing only -- a binary built before this field -- which is
     * what pointer.lua's reader tests for, so a quest run on the shared
     * torirs_questtest degrades to the old behaviour instead of lying. */
    lua_pushstring(L, row->overhead);
    lua_setfield(L, -2, "overhead");
    lua_pushinteger(L, row->overhead_timer);
    lua_setfield(L, -2, "overhead_timer");
    /* The state half (struct DriveNpcRow): what the npc is drawing, and the
     * newest SEQUENCE / SPOTANIM op with the SERVER tick it arrived on. A
     * `nil` anim_id means a binary built before these fields. */
    lua_pushinteger(L, row->anim_id);
    lua_setfield(L, -2, "anim_id");
    lua_pushinteger(L, row->anim_frame);
    lua_setfield(L, -2, "anim_frame");
    lua_pushinteger(L, row->spotanim_id);
    lua_setfield(L, -2, "spotanim_id");
    lua_pushinteger(L, row->seq_id);
    lua_setfield(L, -2, "seq_id");
    lua_pushinteger(L, row->seq_tick);
    lua_setfield(L, -2, "seq_tick");
    lua_pushinteger(L, row->spotanim_sent_id);
    lua_setfield(L, -2, "spotanim_sent_id");
    lua_pushinteger(L, row->spotanim_tick);
    lua_setfield(L, -2, "spotanim_tick");
    lua_pushinteger(L, row->headicon_group);
    lua_setfield(L, -2, "headicon_group");
    lua_pushinteger(L, row->headicon_index);
    lua_setfield(L, -2, "headicon_index");
    lua_pushinteger(L, row->body_model);
    lua_setfield(L, -2, "body_model");
    lua_pushinteger(L, row->facing);
    lua_setfield(L, -2, "facing");
    /* The newest FACE_COORD op (npc_facesquare): tile and server tick, -1
     * before the first. A `nil` face_x means a binary built before them. */
    lua_pushinteger(L, row->face_x);
    lua_setfield(L, -2, "face_x");
    lua_pushinteger(L, row->face_z);
    lua_setfield(L, -2, "face_z");
    lua_pushinteger(L, row->face_tick);
    lua_setfield(L, -2, "face_tick");
    /* The footprint in tiles (DriveNpcRow.size), the type's size as the
     * client holds it now -- a transmog changes it. A `nil` size means a
     * binary built before raid seam4 npc_state_size_and_stale_menu. */
    lua_pushinteger(L, row->size);
    lua_setfield(L, -2, "size");
    /* The pose half (DriveNpcRow.pose_anim): the locomotion track the client
     * plays under the action track, which slot of the idle set it is, and
     * that idle set as the client resolved it for this entity. A `nil`
     * pose_anim means a binary built before raid seam9
     * client_played_anim_reads. */
    lua_pushinteger(L, row->pose_anim);
    lua_setfield(L, -2, "pose_anim");
    lua_pushinteger(L, row->pose_frame);
    lua_setfield(L, -2, "pose_frame");
    lua_pushstring(L, row->pose_kind);
    lua_setfield(L, -2, "pose_kind");
    lua_pushinteger(L, row->ready_anim);
    lua_setfield(L, -2, "ready_anim");
    lua_pushinteger(L, row->walk_anim);
    lua_setfield(L, -2, "walk_anim");
    lua_pushinteger(L, row->turn_anim);
    lua_setfield(L, -2, "turn_anim");
    lua_pushinteger(L, row->run_anim);
    lua_setfield(L, -2, "run_anim");
}

static int
lua_drive_npcs(struct lua_State* L)
{
    enum
    {
        DRIVE_UI_POOL_CAP = 64
    };
    struct App* app = PluginDrive_App();
    int radius = PluginDrive_ArgOptInt(L, 1, 0);
    struct DriveNpcRow rows[DRIVE_UI_POOL_CAP];
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DriveUi_Npcs(app, radius, rows, DRIVE_UI_POOL_CAP, &count);
    lua_pushstring(L, DriveResultName(result));
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        drive_ui_push_npc_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

/* One DriveLocRow as the Lua table api_drive.locs / api_drive.loc_copies
 * hand back (tile_x/tile_z spelled x/z, world.lua's banner). */
static void
drive_ui_push_loc_row(struct lua_State* L, const struct DriveLocRow* row)
{
    lua_newtable(L);
    lua_pushinteger(L, row->loc_id);
    lua_setfield(L, -2, "loc_id");
    lua_pushinteger(L, row->resolved_loc_id);
    lua_setfield(L, -2, "resolved_loc_id");
    lua_pushinteger(L, row->tile_x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, row->tile_z);
    lua_setfield(L, -2, "z");
    lua_pushinteger(L, row->level);
    lua_setfield(L, -2, "level");
    lua_pushinteger(L, row->element_id);
    lua_setfield(L, -2, "element_id");
    lua_pushinteger(L, row->shape);
    lua_setfield(L, -2, "shape");
    /* What the client plays on the placement (DriveLocRow.seq) and the
     * area sound it registered for it (DriveLocRow.ambient_*); -1 when
     * static / silent. A `nil` seq means a binary built before raid
     * seam9 client_played_anim_reads. */
    lua_pushinteger(L, row->seq);
    lua_setfield(L, -2, "seq");
    lua_pushinteger(L, row->seq_frame);
    lua_setfield(L, -2, "seq_frame");
    lua_pushinteger(L, row->ambient_sound);
    lua_setfield(L, -2, "ambient_sound");
    lua_pushinteger(L, row->ambient_range);
    lua_setfield(L, -2, "ambient_range");
    lua_pushinteger(L, row->ambient_inner);
    lua_setfield(L, -2, "ambient_inner");
    lua_pushinteger(L, row->ambient_random);
    lua_setfield(L, -2, "ambient_random");
}

static int
lua_drive_locs(struct lua_State* L)
{
    /*
     * R-B (locs): 64 was the npc-pool figure, carried over without checking
     * the scenery pool's own scale. A live Lumbridge walk (TORIRS_DRIVE_DEBUG=1)
     * found 8,515 scenery entities in the world and 7,479 inside radius 60 of
     * the player -- walls, fences and floor decor alone dwarf 64, so the
     * nearest-K insertion above filled entirely with those and every "tree"
     * (53 within that same radius) ranked outside the kept window and never
     * reached DriveUi_Locs's caller. world.loc_near's own linear scan for a
     * matching loc_id then saw a truncated table and answered not_found on a
     * symbol the map is "full of" (test/quests/_conformance.lua's own
     * comment on LOC_SYMBOL) -- this cap, not the symbol table or the pool
     * walk, was R-B's remaining bug. 8192 covers the observed pool with
     * headroom; drive_ui_rows keeps a buffer this size off the stack. */
    enum
    {
        DRIVE_UI_POOL_CAP = 8192
    };
    struct App* app = PluginDrive_App();
    int radius = PluginDrive_ArgOptInt(L, 1, 0);
    struct DriveLocRow* rows = drive_ui_rows(DRIVE_UI_ROWS_LOCS, (size_t)DRIVE_UI_POOL_CAP * sizeof(struct DriveLocRow));
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DriveUi_Locs(app, radius, rows, DRIVE_UI_POOL_CAP, &count);
    lua_pushstring(L, DriveResultName(result));
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        drive_ui_push_loc_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

/* api.drive.loc_copies(loc_id, [radius]) -> "ok", {row, ..., total = N}.
 * Every placed copy of `loc_id` (the PLACED id, DriveLocRow.loc_id) in the
 * loaded scene, nearest first, rows shaped as api_drive.locs's; `total` is
 * every copy inside `radius` (0 = the whole scene), which exceeds #rows only
 * when more than DRIVE_UI_COPIES_CAP matched. DriveUi_LocCopies says why
 * this is not api_drive.locs(0) plus a filter. */
static int
lua_drive_loc_copies(struct lua_State* L)
{
    enum
    {
        DRIVE_UI_COPIES_CAP = 1024
    };
    struct App* app = PluginDrive_App();
    int loc_id = PluginDrive_ArgInt(L, 1);
    int radius = PluginDrive_ArgOptInt(L, 2, 0);
    struct DriveLocRow* rows = drive_ui_rows(DRIVE_UI_ROWS_LOC_COPIES, (size_t)DRIVE_UI_COPIES_CAP * sizeof(struct DriveLocRow));
    int count = 0;
    int total = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DriveUi_LocCopies(app, loc_id, radius, rows, DRIVE_UI_COPIES_CAP, &count, &total);
    lua_pushstring(L, DriveResultName(result));
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        drive_ui_push_loc_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    lua_pushinteger(L, total);
    lua_setfield(L, -2, "total");
    return 2;
}

/* api_drive.loc_find(ids, [opts]) -> "ok", {row, ..., total = N}.
 *
 * The loc index's own question, so a verb never has to read the whole scene
 * to find one thing in it. `ids` is nil (no id test), one id, or a list of up
 * to DRIVE_UI_LOC_QUERY_IDS; opts:
 *   rule   "either" (default): loc_id OR resolved_loc_id is listed -- the pair
 *          _target_tile and _live_loc_id match on; "placed": loc_id only
 *   radius around the player, 0 (default) the whole scene
 *   level  only this level (default any)
 *   x, z   only this absolute tile
 *   limit  rows returned (default 1: the nearest); `total` counts every match
 * Rows and their order are api_drive.locs's. */
static int
lua_drive_loc_find(struct lua_State* L)
{
    enum
    {
        DRIVE_UI_FIND_CAP = 8192
    };
    struct App* app = PluginDrive_App();
    struct DriveLocRow* rows = drive_ui_rows(DRIVE_UI_ROWS_LOC_FIND, (size_t)DRIVE_UI_FIND_CAP * sizeof(struct DriveLocRow));
    struct DriveLocQuery q;
    int limit = 1;
    int count = 0;
    int total;
    int i;

    assert(app);
    drive_loc_query_init(&q);
    q.either = 1;
    if( lua_isinteger(L, 1) )
    {
        q.ids[0] = (int)lua_tointeger(L, 1);
        q.n_ids = 1;
    }
    else if( lua_istable(L, 1) )
    {
        int n = (int)lua_rawlen(L, 1);
        luaL_argcheck(L, n >= 1 && n <= DRIVE_UI_LOC_QUERY_IDS, 1, "loc_find: 1..256 ids");
        for( i = 0; i < n; i++ )
        {
            int id;
            lua_rawgeti(L, 1, i + 1);
            id = (int)luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            if( !drive_loc_query_id_listed(&q, id) )
                q.ids[q.n_ids++] = id;
        }
    }
    else
        luaL_argcheck(L, lua_isnoneornil(L, 1), 1, "loc_find: an id, a list of ids, or nil");
    if( lua_istable(L, 2) )
    {
        lua_getfield(L, 2, "rule");
        if( !lua_isnil(L, -1) )
        {
            char const* rule = luaL_checkstring(L, -1);
            luaL_argcheck(L, !strcmp(rule, "either") || !strcmp(rule, "placed"), 2,
                "loc_find: rule is \"either\" or \"placed\"");
            q.either = !strcmp(rule, "either");
        }
        lua_pop(L, 1);
        lua_getfield(L, 2, "radius");
        q.radius = (int)luaL_optinteger(L, -1, 0);
        lua_pop(L, 1);
        lua_getfield(L, 2, "level");
        q.level = (int)luaL_optinteger(L, -1, -1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "limit");
        limit = (int)luaL_optinteger(L, -1, 1);
        lua_pop(L, 1);
        lua_getfield(L, 2, "x");
        lua_getfield(L, 2, "z");
        if( !lua_isnil(L, -2) || !lua_isnil(L, -1) )
        {
            q.at_tile = 1;
            q.tile_x = (int)luaL_checkinteger(L, -2);
            q.tile_z = (int)luaL_checkinteger(L, -1);
        }
        lua_pop(L, 2);
    }
    luaL_argcheck(L, limit >= 1, 2, "loc_find: limit >= 1");
    if( limit > DRIVE_UI_FIND_CAP )
        limit = DRIVE_UI_FIND_CAP;
    total = drive_loc_query(app, &q, rows, limit, &count);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        drive_ui_push_loc_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    lua_pushinteger(L, total);
    lua_setfield(L, -2, "total");
    return 2;
}

/* api_drive.loc_element(element_id) -> "ok", row | "not_found", nil: the copy
 * that is that scene element, read off its slot. */
static int
lua_drive_loc_element(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct DriveLocRow row;

    assert(app);
    if( !drive_loc_element_row(app, PluginDrive_ArgInt(L, 1), &row) )
    {
        lua_pushstring(L, "not_found");
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, "ok");
    drive_ui_push_loc_row(L, &row);
    return 2;
}

/* (result, {resolved = <id>, slots = {<id>, ...}}).  `timeout` means the def
 * is being fetched -- poll again next frame; the second return is nil, the way
 * every non-ok read in this module answers. */
static int
lua_drive_loc_variants(struct lua_State* L)
{
    enum
    {
        DRIVE_UI_VARIANT_CAP = 64
    };
    struct App* app = PluginDrive_App();
    int loc_id = PluginDrive_ArgInt(L, 1);
    int slots[DRIVE_UI_VARIANT_CAP];
    int resolved = loc_id;
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    if( loc_id < 0 )
        return luaL_error(L, "drive.loc_variants: loc id %d is not a resolved symbol", loc_id);
    result = DriveUi_LocVariants(app, loc_id, &resolved, slots, DRIVE_UI_VARIANT_CAP, &count);
    lua_pushstring(L, DriveResultName(result));
    if( result != DRIVE_OK )
    {
        lua_pushnil(L);
        return 2;
    }
    lua_newtable(L);
    lua_pushinteger(L, resolved);
    lua_setfield(L, -2, "resolved");
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        lua_pushinteger(L, slots[i]);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "slots");
    return 2;
}

static int
lua_drive_objs(struct lua_State* L)
{
    /* Same audit as lua_drive_locs above (R-B): ground-item stacks are far
     * fewer than static scenery in the areas this driver has actually
     * walked, so 64 has not been observed to truncate one, but the failure
     * mode is identical if a quest test ever drops enough loot nearby --
     * raised alongside locs' fix rather than leaving a same-shaped trap. */
    enum
    {
        DRIVE_UI_POOL_CAP = 2048
    };
    struct App* app = PluginDrive_App();
    int radius = PluginDrive_ArgOptInt(L, 1, 0);
    struct DriveObjRow* rows = drive_ui_rows(DRIVE_UI_ROWS_OBJS, (size_t)DRIVE_UI_POOL_CAP * sizeof(struct DriveObjRow));
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DriveUi_Objs(app, radius, rows, DRIVE_UI_POOL_CAP, &count);
    lua_pushstring(L, DriveResultName(result));
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        lua_newtable(L);
        lua_pushinteger(L, rows[i].obj_id);
        lua_setfield(L, -2, "obj_id");
        lua_pushinteger(L, rows[i].count);
        lua_setfield(L, -2, "count");
        lua_pushinteger(L, rows[i].tile_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, rows[i].tile_z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, rows[i].level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, rows[i].element_id);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

static int
lua_drive_player_tile(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int x = 0, z = 0, level = 0;
    enum DriveResult result;

    assert(app);
    result = DriveUi_PlayerTile(app, &x, &z, &level);
    lua_pushstring(L, DriveResultName(result));
    if( result == DRIVE_OK )
    {
        lua_newtable(L);
        lua_pushinteger(L, x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, level);
        lua_setfield(L, -2, "level");
    }
    else
        lua_pushnil(L);
    return 2;
}

/* api_drive.instance_zone(x, z, level) -> result, { template_x, template_z,
 * template_level, rotation }: the instance template zone this client was
 * sent for that tile -- the REBUILD_REGION grid the app keeps
 * (App rebuild_region, the CoX helper's source), decoded as
 * app_plugin_instance_zone does. Scriptrun answers the same
 * (ScriptrunCore_InstanceZone). */
static int
lua_drive_instance_zone(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int x = (int)luaL_checkinteger(L, 1);
    int z = (int)luaL_checkinteger(L, 2);
    int level = (int)luaL_checkinteger(L, 3);
    int32_t packed;

    assert(app);
    packed = RS_RebuildRegion_InstanceTemplate(&app->rebuild_region, level, x >> 3, z >> 3);
    if( packed == 0 )
    {
        lua_pushstring(L, "not_found");
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, "ok");
    lua_newtable(L);
    lua_pushinteger(L, ((packed >> 14) & 0x3ff) * 8);
    lua_setfield(L, -2, "template_x");
    lua_pushinteger(L, ((packed >> 3) & 0x7ff) * 8);
    lua_setfield(L, -2, "template_z");
    lua_pushinteger(L, (packed >> 24) & 3);
    lua_setfield(L, -2, "template_level");
    lua_pushinteger(L, (packed >> 1) & 3);
    lua_setfield(L, -2, "rotation");
    return 2;
}

/* api_drive.route(x, z [, opts]) -> result, { tiles = { {x, z}, ... },
 * ticks = { {x, z}, ... }, arrive = {x, z}, nearest, run, from = {x, z} }
 * (DriveUi_Route). `tiles` is every tile of the walk in walk order (the
 * player's own tile is not one); `ticks` the tile the player stands on at the
 * end of each server tick of it -- two tiles a tick running, one walking, the
 * last tick the remainder; tiles[k].run says the step is the second of a
 * tick's two. opts.size > 0 routes to the reach of an entity of that size
 * whose south-west tile is (x, z) (an npc); opts.range (with opts.size) is a
 * ranged interaction's walk, cut where the server fires it (the first tick's
 * end within range and in line of sight); opts.run (boolean, default false:
 * the caller reads its own run orb) is the rate. "not_found" = no route. */
/* api_drive.plan(spec): the raider's beam search over the client's own
 * collision map (plugin/torirs_drive_plan_lua.h, shared with scriptrun's
 * d_plan). "not_visible": no player or world yet. */
static int
lua_drive_plan(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct WorldEntity_Player* player;
    struct CollisionMap* cm;
    int level;

    luaL_checktype(L, 1, LUA_TTABLE);
    if( !app->world || !app->world->load_complete )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    player = drive_ui_local_player(app);
    if( !player )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    level = player->grid_position.level;
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = drive_ui_collision_maps(app)[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    /* The TRUE tile (route[0] while a route is in flight), the same reading
     * as DriveUi_PlayerTile and scriptrun's d_plan: grid_position is the
     * drawn tile, a tile behind the server's while the figure steps, and a
     * plan from it reads "step onto my own tile" as "stay" (the live leader
     * stood while its tornado walked on, 2026-10-09). */
    {
        int tx, tz, tl, dest_x, dest_z, flag_x, flag_z, draw_x, draw_z;
        if( !App_LocalPlayerTiles(app, &tx, &tz, &tl, &dest_x, &dest_z, &flag_x, &flag_z, &draw_x, &draw_z) )
        {
            lua_pushstring(L, "not_visible");
            lua_pushnil(L);
            return 2;
        }
        return DrivePlanLua(L, 1, cm, app->world->_base_tile_x, app->world->_base_tile_z, app->world->_scene_size, tx, tz);
    }
}

/* api_drive.aplan(spec): the ToB v2 action planner over the client's own
 * collision map (plugin/torirs_drive_plan_lua.h DriveActionPlanLua, shared
 * with scriptrun's d_aplan; world/map/action_plan.c). The same
 * player/map reading as lua_drive_plan. "not_visible": no player or world. */
static int
lua_drive_aplan(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct WorldEntity_Player* player;
    struct CollisionMap* cm;
    int level;

    luaL_checktype(L, 1, LUA_TTABLE);
    if( !app->world || !app->world->load_complete )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    player = drive_ui_local_player(app);
    if( !player )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    level = player->grid_position.level;
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = drive_ui_collision_maps(app)[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    /* The TRUE tile (route[0] while a route is in flight), the same reading
     * as DriveUi_PlayerTile and scriptrun's d_plan: grid_position is the
     * drawn tile, a tile behind the server's while the figure steps, and a
     * plan from it reads "step onto my own tile" as "stay" (the live leader
     * stood while its tornado walked on, 2026-10-09). */
    {
        int tx, tz, tl, dest_x, dest_z, flag_x, flag_z, draw_x, draw_z;
        if( !App_LocalPlayerTiles(app, &tx, &tz, &tl, &dest_x, &dest_z, &flag_x, &flag_z, &draw_x, &draw_z) )
        {
            lua_pushstring(L, "not_visible");
            lua_pushnil(L);
            return 2;
        }
        return DriveActionPlanLua(L, 1, cm, app->world->_base_tile_x, app->world->_base_tile_z, app->world->_scene_size, tx, tz);
    }
}

/* The relay's heavy Lua in C (plugin/torirs_drive_plan_lua.h; scriptrun binds
 * the same functions): pure ones take no world. */
static int
lua_drive_yellow_chains(struct lua_State* L)
{
    return DriveYellowChainsLua(L);
}

static int
lua_drive_yellow_match(struct lua_State* L)
{
    return DriveYellowMatchLua(L);
}

static int
lua_drive_tiles_nearest(struct lua_State* L)
{
    return DriveTilesNearestLua(L);
}

static int
lua_drive_sote_guard(struct lua_State* L)
{
    return DriveSoteGuardLua(L);
}

/* api_drive.bloat_first_bad(spec, x, z, at): over the client's collision map
 * at the player's level, as lua_drive_aplan reads it. */
static int
lua_drive_bloat_first_bad(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct WorldEntity_Player* player;
    struct CollisionMap* cm;
    int level;

    luaL_checktype(L, 1, LUA_TTABLE);
    if( !app->world || !app->world->load_complete )
    {
        lua_pushstring(L, "not_visible");
        return 1;
    }
    player = drive_ui_local_player(app);
    if( !player )
    {
        lua_pushstring(L, "not_visible");
        return 1;
    }
    level = player->grid_position.level;
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = drive_ui_collision_maps(app)[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        return 1;
    }
    return DriveBloatFirstBadLua(L, 1, cm, app->world->_base_tile_x, app->world->_base_tile_z);
}

/* api_drive.npc_stall(x, z, size, tx, tz, steps): a naive npc walk over the
 * client's collision map at the player's level (plugin/torirs_drive_cox_lua.h
 * DriveNpcStallLua, shared with scriptrun's d_npc_stall). */
static int
lua_drive_npc_stall(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct WorldEntity_Player* player;
    struct CollisionMap* cm;
    int level;

    if( !app->world || !app->world->load_complete )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    player = drive_ui_local_player(app);
    if( !player )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    level = player->grid_position.level;
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = drive_ui_collision_maps(app)[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    return DriveNpcStallLua(L, 1, cm, app->world->_base_tile_x, app->world->_base_tile_z);
}

/* api_drive.npc_sees(x, z, size, tx, tz): the watcher sight test over the
 * client's collision map at the player's level (plugin/torirs_drive_cox_lua.h
 * DriveNpcSeesLua, shared with scriptrun's d_npc_sees). */
static int
lua_drive_npc_sees(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct WorldEntity_Player* player;
    struct CollisionMap* cm;
    int level;

    if( !app->world || !app->world->load_complete )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    player = drive_ui_local_player(app);
    if( !player )
    {
        lua_pushstring(L, "not_visible");
        lua_pushnil(L);
        return 2;
    }
    level = player->grid_position.level;
    if( level < 0 )
        level = 0;
    if( level >= COLLISION_LEVELS )
        level = COLLISION_LEVELS - 1;
    cm = drive_ui_collision_maps(app)[level];
    if( !cm )
    {
        lua_pushstring(L, "no_row");
        lua_pushnil(L);
        return 2;
    }
    return DriveNpcSeesLua(L, 1, cm, app->world->_base_tile_x, app->world->_base_tile_z);
}

/* api_drive.locs_of(radius, ids) -> api_drive.locs(radius)'s rows, in its
 * order, kept only where loc_id or resolved_loc_id is one of `ids` (the
 * filter the room loops did over every row in Lua). Answered from the loc
 * index: the ids' copies and the wrappers that may draw as them. */
static int
lua_drive_locs_of(struct lua_State* L)
{
    enum
    {
        DRIVE_UI_POOL_CAP = 8192,
        DRIVE_UI_IDS_MAX = 16
    };
    struct App* app = PluginDrive_App();
    struct DriveLocRow* rows = drive_ui_rows(DRIVE_UI_ROWS_LOCS_OF, (size_t)DRIVE_UI_POOL_CAP * sizeof(struct DriveLocRow));
    struct DriveLocQuery q;
    int n_ids, count = 0, i;

    assert(app);
    drive_loc_query_init(&q);
    q.radius = PluginDrive_ArgOptInt(L, 1, 0);
    q.either = 1;
    luaL_checktype(L, 2, LUA_TTABLE);
    n_ids = (int)lua_rawlen(L, 2);
    luaL_argcheck(L, n_ids >= 1 && n_ids <= DRIVE_UI_IDS_MAX, 2, "locs_of: 1..16 ids");
    for( i = 0; i < n_ids; i++ )
    {
        int id;
        lua_rawgeti(L, 2, i + 1);
        id = (int)luaL_checkinteger(L, -1);
        lua_pop(L, 1);
        if( !drive_loc_query_id_listed(&q, id) )
            q.ids[q.n_ids++] = id;
    }
    drive_loc_query(app, &q, rows, DRIVE_UI_POOL_CAP, &count);
    lua_pushstring(L, "ok");
    lua_newtable(L);
    for( i = 0; i < count; i++ )
    {
        drive_ui_push_loc_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

/* api_drive.meet_rank(spec): Verzik P3's ball meeting-tile rank
 * (plugin/torirs_drive_plan_lua.h DriveMeetRankLua, shared with scriptrun's
 * d_meet_rank; world/map/action_plan.c meet_rank). Pure geometry:
 * no world, no map. */
static int
lua_drive_meet_rank(struct lua_State* L)
{
    return DriveMeetRankLua(L, 1);
}

static int
lua_drive_route(struct lua_State* L)
{
    static int path_x[DRIVE_UI_ROUTE_CAP];
    static int path_z[DRIVE_UI_ROUTE_CAP];
    struct App* app = PluginDrive_App();
    int x = PluginDrive_ArgInt(L, 1);
    int z = PluginDrive_ArgInt(L, 2);
    int size = 0, run = 0, range = -1, count = 0, arrive_x = 0, arrive_z = 0, nearest = 0, per, ticks, i;
    int from_x = 0, from_z = 0, from_level = 0;
    int start_x = -1, start_z = -1;
    enum DriveResult result;

    assert(app);
    if( lua_gettop(L) >= 3 && !lua_isnil(L, 3) )
    {
        luaL_checktype(L, 3, LUA_TTABLE);
        /* opts.from = {x, z}: plan from that tile instead of the player's */
        lua_getfield(L, 3, "from");
        if( !lua_isnil(L, -1) )
        {
            luaL_checktype(L, -1, LUA_TTABLE);
            lua_getfield(L, -1, "x");
            start_x = (int)luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            lua_getfield(L, -1, "z");
            start_z = (int)luaL_checkinteger(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        lua_getfield(L, 3, "size");
        if( !lua_isnil(L, -1) )
            size = (int)luaL_checkinteger(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 3, "run");
        if( !lua_isnil(L, -1) )
        {
            luaL_checktype(L, -1, LUA_TBOOLEAN);
            run = lua_toboolean(L, -1);
        }
        lua_pop(L, 1);
        lua_getfield(L, 3, "range");
        if( !lua_isnil(L, -1) )
            range = (int)luaL_checkinteger(L, -1);
        lua_pop(L, 1);
    }
    luaL_argcheck(L, size >= 0, 3, "opts.size is an entity size, 0 or more");
    luaL_argcheck(L, range < 0 || size > 0, 3, "opts.range needs opts.size: it is a range to an entity");
    result = DriveUi_Route(app, x, z, size, range, run ? 2 : 1, start_x, start_z, path_x, path_z, DRIVE_UI_ROUTE_CAP, &count,
        &arrive_x, &arrive_z, &nearest);
    lua_pushstring(L, DriveResultName(result));
    if( result != DRIVE_OK )
    {
        lua_pushnil(L);
        return 2;
    }
    DriveUi_PlayerTile(app, &from_x, &from_z, &from_level);
    if( start_x >= 0 )
    {
        from_x = start_x;
        from_z = start_z;
    }
    per = run ? 2 : 1;
    ticks = (count + per - 1) / per;
    lua_createtable(L, 0, 6);
    lua_createtable(L, count, 0);
    for( i = 0; i < count; i++ )
    {
        lua_createtable(L, 0, 3);
        lua_pushinteger(L, path_x[i]);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, path_z[i]);
        lua_setfield(L, -2, "z");
        lua_pushboolean(L, run && (i % 2) == 1);
        lua_setfield(L, -2, "run");
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "tiles");
    lua_createtable(L, ticks, 0);
    for( i = 0; i < ticks; i++ )
    {
        int k = (i + 1) * per - 1;
        if( k > count - 1 )
            k = count - 1;
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, path_x[k]);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, path_z[k]);
        lua_setfield(L, -2, "z");
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "ticks");
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, arrive_x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, arrive_z);
    lua_setfield(L, -2, "z");
    lua_setfield(L, -2, "arrive");
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, from_x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, from_z);
    lua_setfield(L, -2, "z");
    lua_setfield(L, -2, "from");
    lua_pushboolean(L, nearest != 0);
    lua_setfield(L, -2, "nearest");
    lua_pushboolean(L, run != 0);
    lua_setfield(L, -2, "run");
    return 2;
}

static int
lua_drive_key(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* name = PluginDrive_ArgString(L, 1);
    int down;
    enum DriveResult result;

    assert(app);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    down = lua_toboolean(L, 2);
    result = DriveUi_Key(app, name, down);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_text(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* text = PluginDrive_ArgString(L, 1);
    enum DriveResult result;

    assert(app);
    result = DriveUi_Text(app, text);
    return PluginDrive_PushResult(L, result, NULL);
}

/* 1 while the in-flight capture is still registered under
 * app->plugin_screenshots, i.e. the renderer has not taken its pixels yet. */
static int
drive_ui_shot_slot_busy(struct App const* app)
{
    assert(app);
    if( !g_drive_ui_shot_path[0] )
        return 0;
    return PluginScreenshots_IsWaiting(&app->plugin_screenshots, g_drive_ui_shot_path) ? 1 : 0;
}

/* api.drive.shot(name, keep) -> (result, detail, unchanged, captured).
 *
 * A THIRD return value, and ui.lua's QD.shot is the only reader: on an
 * `unchanged` capture the detail is "unchanged since <name>" rather than a
 * path, and the two are told apart by this boolean instead of by parsing
 * that sentence. `keep` (t.exec's `-FAIL` shot) writes the picture whether
 * it changed or not.
 *
 * The FOURTH, `captured`, is true once the renderer has taken this
 * capture's pixels (its slot has left app->plugin_screenshots) -- including
 * on a `timeout` answer, while the file is still being written.  QD.shot
 * aims the camera for a photograph and must not put the press pose back
 * before the frame it is taken from has been drawn: a draw the frame pacer
 * skipped defers the capture by a frame or more, so "the next poll" is not
 * that moment and this is. */
static int
lua_drive_shot(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* name = PluginDrive_ArgString(L, 1);
    int keep = lua_toboolean(L, 2);
    char path[1024];
    int unchanged = 0;
    enum DriveResult result;

    assert(app);
    result = drive_ui_shot(app, name, keep, path, (int)sizeof(path), &unchanged);
    PluginDrive_PushResult(L, result, result == DRIVE_OK ? path : NULL);
    lua_pushboolean(L, unchanged);
    lua_pushboolean(L, result != DRIVE_TIMEOUT || !drive_ui_shot_slot_busy(app));
    return 4;
}


/* api_drive.spotanims(radius) -> result, { {spotanim_id, x, z, level, active,
 * cycles_left, element_id, seq, seq_frame}, ... } nearest first (struct
 * DriveSpotanimRow). */
static int
lua_drive_spotanims(struct lua_State* L)
{
    struct DriveSpotanimRow* rows = drive_ui_rows(DRIVE_UI_ROWS_SPOTANIMS, (size_t)DRIVE_UI_HAZARD_CAP * sizeof(struct DriveSpotanimRow));
    struct App* app = PluginDrive_App();
    int radius = PluginDrive_ArgOptInt(L, 1, 0);
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DriveUi_Spotanims(app, radius, rows, DRIVE_UI_HAZARD_CAP, &count);
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, count, 0);
    for( i = 0; i < count; i++ )
    {
        lua_createtable(L, 0, 9);
        lua_pushinteger(L, rows[i].seq);
        lua_setfield(L, -2, "seq");
        lua_pushinteger(L, rows[i].seq_frame);
        lua_setfield(L, -2, "seq_frame");
        lua_pushinteger(L, rows[i].spotanim_id);
        lua_setfield(L, -2, "spotanim_id");
        lua_pushinteger(L, rows[i].tile_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, rows[i].tile_z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, rows[i].level);
        lua_setfield(L, -2, "level");
        lua_pushboolean(L, rows[i].active);
        lua_setfield(L, -2, "active");
        lua_pushinteger(L, rows[i].cycles_left);
        lua_setfield(L, -2, "cycles_left");
        lua_pushinteger(L, rows[i].element_id);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

/* api_drive.loc_anims(radius) -> result, { {x, z, level, shape, seq_id,
 * tick}, ... } every applied LOC_ANIM sent in the last
 * APP_DRIVE_LOC_ANIM_TICKS server ticks, oldest first, `tick` the server tick
 * that sent it (PluginDrive_ServerTickOfCycle, lesson 67). Scriptrun's
 * d_loc_anims answers the same rows. */
static int
lua_drive_loc_anims(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int radius = PluginDrive_ArgOptInt(L, 1, 0);
    struct App_DriveRing const* ring;
    int px = 0, pz = 0, aboard = 0;
    int have_player;
    int now_tick;
    int n = 0;
    int i;

    assert(app);
    lua_pushstring(L, DriveResultName(DRIVE_OK));
    lua_newtable(L);
    if( !app->world )
        return 2;
    have_player = drive_ui_search_origin(app, &px, &pz, &aboard);
    now_tick = PluginDrive_ServerTickOfCycle((int)app->world->cycle);
    assert(app->drive_events);
    ring = app->drive_events;
    for( i = 0; i < ring->loc_anim_count; i++ )
    {
        struct App_DriveLocAnim const* a = &ring->loc_anims[i];
        int tick = PluginDrive_ServerTickOfCycle(a->cycle);
        if( now_tick - tick > APP_DRIVE_LOC_ANIM_TICKS )
            continue;
        if( have_player && !drive_ui_within_radius(a->x, a->z, px, pz, radius) )
            continue;
        lua_createtable(L, 0, 6);
        lua_pushinteger(L, a->x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, a->z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, a->level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, a->shape);
        lua_setfield(L, -2, "shape");
        lua_pushinteger(L, a->seq);
        lua_setfield(L, -2, "seq_id");
        lua_pushinteger(L, tick);
        lua_setfield(L, -2, "tick");
        lua_rawseti(L, -2, ++n);
    }
    return 2;
}

/* api_drive.projectiles(radius) -> result, { {spotanim_id, src_x, src_z,
 * dst_x, dst_z, level, target, target_npc_slot, launched, cycles_left,
 * duration, element_id, seq, seq_frame}, ... } nearest DESTINATION first (struct
 * DriveProjectileRow). */
static int
lua_drive_projectiles(struct lua_State* L)
{
    struct DriveProjectileRow* rows = drive_ui_rows(DRIVE_UI_ROWS_PROJECTILES, (size_t)DRIVE_UI_HAZARD_CAP * sizeof(struct DriveProjectileRow));
    struct App* app = PluginDrive_App();
    int radius = PluginDrive_ArgOptInt(L, 1, 0);
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DriveUi_Projectiles(app, radius, rows, DRIVE_UI_HAZARD_CAP, &count);
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, count, 0);
    for( i = 0; i < count; i++ )
    {
        lua_createtable(L, 0, 13);
        lua_pushinteger(L, rows[i].seq);
        lua_setfield(L, -2, "seq");
        lua_pushinteger(L, rows[i].seq_frame);
        lua_setfield(L, -2, "seq_frame");
        lua_pushinteger(L, rows[i].spotanim_id);
        lua_setfield(L, -2, "spotanim_id");
        lua_pushinteger(L, rows[i].src_tile_x);
        lua_setfield(L, -2, "src_x");
        lua_pushinteger(L, rows[i].src_tile_z);
        lua_setfield(L, -2, "src_z");
        lua_pushinteger(L, rows[i].dst_tile_x);
        lua_setfield(L, -2, "dst_x");
        lua_pushinteger(L, rows[i].dst_tile_z);
        lua_setfield(L, -2, "dst_z");
        lua_pushinteger(L, rows[i].level);
        lua_setfield(L, -2, "level");
        lua_pushinteger(L, rows[i].target);
        lua_setfield(L, -2, "target");
        lua_pushinteger(L, rows[i].target_npc_slot);
        lua_setfield(L, -2, "target_npc_slot");
        lua_pushboolean(L, rows[i].launched);
        lua_setfield(L, -2, "launched");
        lua_pushinteger(L, rows[i].cycles_left);
        lua_setfield(L, -2, "cycles_left");
        lua_pushinteger(L, rows[i].duration);
        lua_setfield(L, -2, "duration");
        lua_pushinteger(L, rows[i].element_id);
        lua_setfield(L, -2, "element_id");
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

static struct LuaFn const LUA_DRIVE_UI_FNS[] = {
    {"group_present", lua_drive_group_present},
    {"component", lua_drive_component},
    {"model_pose", lua_drive_model_pose},
    {"if_click", lua_drive_if_click},
    {"tab", lua_drive_tab},
    {"tab_by_name", lua_drive_tab_by_name},
    {"modal_live", lua_drive_modal_live},
    {"menu_rect", lua_drive_menu_rect},
    {"npcs", lua_drive_npcs},
    {"locs", lua_drive_locs},
    {"loc_copies", lua_drive_loc_copies},
    {"loc_find", lua_drive_loc_find},
    {"loc_element", lua_drive_loc_element},
    {"loc_variants", lua_drive_loc_variants},
    {"objs", lua_drive_objs},
    {"spotanims", lua_drive_spotanims},
    {"loc_anims", lua_drive_loc_anims},
    {"projectiles", lua_drive_projectiles},
    {"player_tile", lua_drive_player_tile},
    {"instance_zone", lua_drive_instance_zone},
    {"route", lua_drive_route},
    {"plan", lua_drive_plan},
    {"aplan", lua_drive_aplan},
    {"meet_rank", lua_drive_meet_rank},
    {"yellow_chains", lua_drive_yellow_chains},
    {"yellow_match", lua_drive_yellow_match},
    {"tiles_nearest", lua_drive_tiles_nearest},
    {"sote_guard", lua_drive_sote_guard},
    {"bloat_first_bad", lua_drive_bloat_first_bad},
    {"npc_stall", lua_drive_npc_stall},
    {"npc_sees", lua_drive_npc_sees},
    {"locs_of", lua_drive_locs_of},
    {"key", lua_drive_key},
    {"text", lua_drive_text},
    {"shot", lua_drive_shot},
    {NULL, NULL},
};

void
PluginDriveUi_RegisterLua(struct lua_State* L, void* script)
{
    assert(L);
    assert(script);
    PluginLua_AppendModule(L, script, LUA_DRIVE_UI_FNS);
}

#else /* !TORIRS_EMBED_SERVER */

/* No embedded server, no driver. The registrar stays so the module assembly
 * in torirs_plugin_drive.c needs no second spelling. */
void
PluginDriveUi_RegisterLua(struct lua_State* L, void* script)
{
    (void)L;
    (void)script;
}

#endif /* TORIRS_EMBED_SERVER */
