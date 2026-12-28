/*
 * The rebuild-window rig: diagnostics that put real traffic inside a
 * background world rebuild and say what it did, so a background run can be
 * judged against a blocking run of the same scenario.
 *
 * One translation unit of the App layer (app/app_internal.h). Every knob is
 * an environment variable read once; with none set nothing here does
 * anything, and no run that sets none differs from one built without it.
 *
 *   TORIRS_WORLD_JOB_WINDOW_FRAMES=<n>
 *       The window's length in App_RunOnce frames, not in wall time. The
 *       job's gather and staging build are finished unsliced at its first
 *       poll (App_TaskJobFinish, as a full window's job is), so no frame of the window
 *       depends on how much a 2 ms floor slice got done; the commit then
 *       waits until n frames have run since the REBUILD. Under --unlocked
 *       (one logic cycle a frame) the window is n logic cycles, n/30 server
 *       ticks, every run. 0 commits at the job's first poll: in the same
 *       pump as the REBUILD, before the next packet -- the blocking flow's
 *       order, the rig's control for "the window's length is the only
 *       difference". Unset (-1): the job's own pace.
 *
 *   TORIRS_REBUILD_RIG_DIGEST=1
 *       At every server tick's fence (the point TORIRS_WORLD_DIGEST_EVERY
 *       digests), one `rig_digest:` line: the replay digest's ten domains
 *       (absolute, packet-decided: replay/replay_digest.h) plus what they
 *       leave out -- player route heads in absolute tiles, the npcs' and
 *       players' primary seqs, the camera, the minimap flag, live
 *       projectiles and map spot anims, and whether a job is pending.
 *       Keyed by the server tick serial, so two runs whose packets landed at
 *       different frames compare tick by tick. `varpsx` is the varps less
 *       the ones the embedded server sets from the wall clock
 *       (TORIRS_REBUILD_RIG_VARP_SKIP, default 3077,3078,6496). `mapfuncs`:
 *       the minimap's function icons, absolute; `triggers`: every client
 *       trigger fired so far with its subject's coord (what plugin overlays
 *       and trigger scripts are told), summed order-free; `uiset`: every live
 *       interface component and the hooks it holds, order-free, a scripted
 *       component's id masked (app_rebuild_rig_uiset).
 *       TORIRS_REBUILD_RIG_DUMP=<prefix>: every TORIRS_REBUILD_RIG_DUMP_EVERY
 *       (25) ticks, the digest's items and the varps to <prefix>.<tick>.txt.
 *
 *   TORIRS_REBUILD_RIG_TRACE=1
 *       While a job is pending: a `rig_window:` block at the window's first
 *       frame, at every fence inside it and at its last frame before the
 *       commit -- every player and npc with the tile it is DRAWN on in the
 *       old scene, its absolute tile where the client knows one, the obj
 *       stacks, projectiles and spot anims, the camera and the flag, and both
 *       bases -- and at the commit a summary of the packets executed inside
 *       the window, by kind.
 */

#include "app/app_internal.h"
#include "net/rev/pktnames.h"
#include "replay/replay_digest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The varps the embedded server sets from the wall clock (the date and its
 * minutes, the farming patch's next growth time): they differ between two
 * runs of anything, so `varpsx` leaves them out. */
#define APP_REBUILD_RIG_VARP_SKIP_DEFAULT "3077,3078,6496"
#define APP_REBUILD_RIG_VARP_SKIP_MAX 32

struct AppRebuildRig
{
    int read;
    long window_frames;
    int digest;
    int trace;
    char const* dump;
    long dump_every;
    int skip[APP_REBUILD_RIG_VARP_SKIP_MAX];
    int skip_count;
};

static struct AppRebuildRig g_rig;

/* The window being traced: one at a time, as there is one job. */
static struct
{
    int open;
    int serial;
    uint64_t start_frame;
    int zone_x;
    int zone_z;
    int fences;
    int packets;
    int by_kind[PKT_NAME_COUNT];
} g_window;

static long
app_rebuild_rig_env_long(char const* name)
{
    char const* value = getenv(name);

    return value && value[0] ? strtol(value, NULL, 0) : 0;
}

static struct AppRebuildRig const*
app_rebuild_rig(void)
{
    if( !g_rig.read )
    {
        g_rig.read = 1;
        {
            char const* value = getenv("TORIRS_WORLD_JOB_WINDOW_FRAMES");

            g_rig.window_frames = value && value[0] ? strtol(value, NULL, 0) : -1;
        }
        g_rig.digest = app_rebuild_rig_env_long("TORIRS_REBUILD_RIG_DIGEST") > 0;
        g_rig.trace = app_rebuild_rig_env_long("TORIRS_REBUILD_RIG_TRACE") > 0;
        if( g_rig.window_frames < -1 )
            g_rig.window_frames = -1;
        g_rig.dump = getenv("TORIRS_REBUILD_RIG_DUMP");
        if( g_rig.dump && !g_rig.dump[0] )
            g_rig.dump = NULL;
        g_rig.dump_every = app_rebuild_rig_env_long("TORIRS_REBUILD_RIG_DUMP_EVERY");
        if( g_rig.dump_every <= 0 )
            g_rig.dump_every = 25;
        {
            char const* skip = getenv("TORIRS_REBUILD_RIG_VARP_SKIP");
            char const* at = skip ? skip : APP_REBUILD_RIG_VARP_SKIP_DEFAULT;

            while( *at && g_rig.skip_count < APP_REBUILD_RIG_VARP_SKIP_MAX )
            {
                char* end = NULL;
                long const id = strtol(at, &end, 0);

                if( end == at )
                    break;
                g_rig.skip[g_rig.skip_count++] = (int)id;
                at = *end == ',' ? end + 1 : end;
            }
        }
    }
    return &g_rig;
}

long
app_rebuild_rig_window_frames(void)
{
    return app_rebuild_rig()->window_frames;
}

uint64_t
app_rebuild_rig_window_start(void)
{
    return g_window.start_frame;
}

/* --- what the old scene draws where --------------------------------------- */

static void
app_rebuild_rig_dump(
    struct App* app,
    char const* why)
{
    struct World* world = app->world;
    struct World_EntityPool const* pool;
    struct App_WorldView const* view;
    int n;

    if( !world )
        return;
    /* The runner's view (render/world_views.h): the one the game frame draws. */
    view = &app->world_views.views[0];
    TORIRS_REPORT(
        "rig_window: %s window=%d frame=+%llu server_tick=%u drawn_base=%d,%d logical_base=%d,%d "
        "camera=%d,%d flag=%d,%d\n",
        why,
        g_window.serial,
        (unsigned long long)(FrameClockSerial_RunOnce(&app->frame_clock.serial) - g_window.start_frame),
        RS_ServerTick_Serial(&app->server_tick),
        world->_base_tile_x,
        world->_base_tile_z,
        RS_RebuildRegion_SceneBaseX(&app->rebuild_region),
        RS_RebuildRegion_SceneBaseZ(&app->rebuild_region),
        (int)view->world_camera_pos.x,
        (int)view->world_camera_pos.z,
        app->minimap.flag_tile_x,
        app->minimap.flag_tile_z);
    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* p = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !p )
            continue;
        TORIRS_REPORT(
            "rig_window:   player idx=%d route=%d,%d grid=%d,%d,l%d draw=%u,%u abs=%d,%d home=%d seq=%d parked=%d%s\n",
            i,
            p->pathing.route_x[0],
            p->pathing.route_z[0],
            p->grid_position.x,
            p->grid_position.z,
            p->grid_position.level,
            p->draw_position.x,
            p->draw_position.z,
            p->view_placement.has_abs ? p->view_placement.abs_x : -1,
            p->view_placement.has_abs ? p->view_placement.abs_z : -1,
            p->view_placement.home_view,
            p->animation.primary.anim_id == (int32_t)-1 ? -1 : (int)p->animation.primary.anim_id,
            p->view_placement.parked,
            p->view_placement.parked_by_step ? " by_step" : "");
    }
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* e = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !e )
            continue;
        TORIRS_REPORT(
            "rig_window:   npc slot=%d type=%d route=%d,%d grid=%d,%d,l%d draw=%u,%u home=%d seq=%d\n",
            e->server_slot,
            e->npc_id,
            e->pathing.route_x[0],
            e->pathing.route_z[0],
            e->grid_position.x,
            e->grid_position.z,
            e->grid_position.level,
            e->draw_position.x,
            e->draw_position.z,
            e->view_placement.home_view,
            e->animation.primary.anim_id == (int32_t)-1 ? -1 : (int)e->animation.primary.anim_id);
    }
    n = 0;
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* s = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !s )
            continue;
        TORIRS_REPORT(
            "rig_window:   obj id=%d x%d at %d,%d,l%d\n",
            s->obj_id,
            s->count,
            s->grid_position.x,
            s->grid_position.z,
            s->grid_position.level);
        n++;
    }
    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile const* p = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !p )
            continue;
        TORIRS_REPORT(
            "rig_window:   projectile spotanim=%d src=%d,%d (fine) dst_wire=%d,%d level=%d serial=%u\n",
            p->spotanim_id,
            p->src_x,
            p->src_z,
            p->wire_dst_x,
            p->wire_dst_z,
            p->level,
            p->serial);
    }
    pool = &world->entities.spotanim;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Spotanim const* s = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !s )
            continue;
        TORIRS_REPORT(
            "rig_window:   spotanim id=%d draw=%u,%u level=%d serial=%u\n",
            s->spotanim_id,
            s->draw_position.x,
            s->draw_position.z,
            s->level,
            s->serial);
    }
    TORIRS_REPORT(
        "rig_window: %s end (%d loc changes, %d obj stacks)\n", why, world->loc_change_count, n);
}

void
app_rebuild_rig_job_started(
    struct App* app,
    int zone_x,
    int zone_z)
{
    assert(app);
    if( g_window.open && app_rebuild_rig()->trace )
        TORIRS_REPORT(
            "rig_window: window %d (zone %d,%d) superseded by a new job before it committed\n",
            g_window.serial,
            g_window.zone_x,
            g_window.zone_z);
    g_window.open = 1;
    g_window.serial++;
    g_window.start_frame = FrameClockSerial_RunOnce(&app->frame_clock.serial);
    g_window.zone_x = zone_x;
    g_window.zone_z = zone_z;
    g_window.fences = 0;
    g_window.packets = 0;
    memset(g_window.by_kind, 0, sizeof(g_window.by_kind));
    if( app_rebuild_rig()->trace )
    {
        TORIRS_REPORT(
            "rig_window: window %d opens: zone %d,%d server_tick=%u cycle=%llu\n",
            g_window.serial,
            zone_x,
            zone_z,
            RS_ServerTick_Serial(&app->server_tick),
            (unsigned long long)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
        app_rebuild_rig_dump(app, "first");
    }
}

void
app_rebuild_rig_packet(
    struct App* app,
    int packet_type)
{
    assert(app);
    if( !g_window.open || !App_WorldJobPending(app) )
        return;
    if( (packet_type == PKT_NAME_REBUILD_NORMAL || packet_type == PKT_NAME_REBUILD_REGION) &&
        app_rebuild_rig()->trace )
        TORIRS_REPORT(
            "rig_window: window %d: a REBUILD (packet %d) popped while its job is pending\n",
            g_window.serial,
            packet_type);
    g_window.packets++;
    if( packet_type >= 0 && packet_type < PKT_NAME_COUNT )
        g_window.by_kind[packet_type]++;
    if( packet_type == PKT_NAME_SERVER_TICK_END )
        g_window.fences++;
}

void
app_rebuild_rig_fence(struct App* app)
{
    assert(app);
    if( !app_rebuild_rig()->trace || !g_window.open || !App_WorldJobPending(app) )
        return;
    app_rebuild_rig_dump(app, "fence");
}

void
app_rebuild_rig_before_commit(struct App* app)
{
    assert(app);
    if( !app_rebuild_rig()->trace || !g_window.open )
        return;
    app_rebuild_rig_dump(app, "last");
}

void
app_rebuild_rig_ended(
    struct App* app,
    int committed)
{
    char kinds[1024];
    int at = 0;

    assert(app);
    if( !g_window.open )
        return;
    g_window.open = 0;
    if( !app_rebuild_rig()->trace )
        return;
    kinds[0] = '\0';
    for( int k = 0; k < PKT_NAME_COUNT && at < (int)sizeof(kinds) - 16; k++ )
    {
        if( g_window.by_kind[k] == 0 )
            continue;
        at += snprintf(kinds + at, sizeof(kinds) - (size_t)at, "%s%d:%d", at ? "," : "", k, g_window.by_kind[k]);
    }
    TORIRS_REPORT(
        "rig_window: window %d %s after %llu frames: zone %d,%d server_tick=%u packets_in_window=%d "
        "fences_in_window=%d kinds=[%s]\n",
        g_window.serial,
        committed ? "committed" : "cancelled",
        (unsigned long long)(FrameClockSerial_RunOnce(&app->frame_clock.serial) - g_window.start_frame),
        g_window.zone_x,
        g_window.zone_z,
        RS_ServerTick_Serial(&app->server_tick),
        g_window.packets,
        g_window.fences,
        kinds);
}

void
app_rebuild_rig_note_effect(
    struct App* app,
    int kind,
    int id,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int cycles_left,
    int held)
{
    long long const at = app->world ? (long long)app->world->cycle : 0;

    if( !app_rebuild_rig()->trace )
        return;
    TORIRS_REPORT(
        "rig_fx: kind=%d id=%d src=%d,%d dst=%d,%d end_cycle=%lld %s%s%s\n",
        kind,
        id,
        src_x,
        src_z,
        dst_x,
        dst_z,
        at + cycles_left,
        held ? "held" : "live",
        held && cycles_left <= 0 && kind != 1 ? " expired" : "",
        !held && App_WorldJobPending(app) ? " window" : "");
}

/* --- the per-tick digest ---------------------------------------------------- */

/* Every client trigger fired so far (its subject's kind, type and coord, and
 * the script), summed order-free: what plugin overlays and trigger scripts
 * were told, which the packet-set domains do not see. */
static uint32_t g_trigger_sum;
static int g_trigger_count;
/* The loc triggers apart: a scene's LOC_ADD triggers fire when it is built,
 * so a REBUILD that a later one cancels before its swap never fires its
 * scene's -- the one thing a superseded window cannot match. */
static uint32_t g_loc_trigger_sum;
static int g_loc_trigger_count;

void
app_rebuild_rig_note_trigger(
    int kind,
    int type,
    int coord,
    int script_id)
{
    uint32_t h = 2166136261u;

    if( !app_rebuild_rig()->digest )
        return;
    h = (h ^ (uint32_t)kind) * 16777619u;
    h = (h ^ (uint32_t)type) * 16777619u;
    h = (h ^ (uint32_t)coord) * 16777619u;
    h = (h ^ (uint32_t)script_id) * 16777619u;
    if( kind == RS_CLIENTOP_LOC )
    {
        g_loc_trigger_sum += h;
        g_loc_trigger_count++;
        return;
    }
    g_trigger_sum += h;
    g_trigger_count++;
}

static uint32_t
app_rebuild_rig_mix(
    uint32_t hash,
    int value)
{
    uint32_t v = (uint32_t)value;

    for( int i = 0; i < 4; i++ )
    {
        hash ^= (v >> (i * 8)) & 0xffu;
        hash *= 16777619u;
    }
    return hash;
}

/*
 * Every live interface component and the hooks it holds, summed order-free.
 * A static component is named by its id; a script-made one by what does not
 * depend on the order things were made in: a cc_create child by its
 * interface and the child index the script gave it (its component id is the
 * next free slot), an entity overlay's layer (group 0, numbered as made) by
 * nothing but its hooks. Two runs that made the same components in a
 * different order agree; one that is missing a component does not.
 */
static uint32_t
app_rebuild_rig_uiset(
    struct App* app,
    int* out_count)
{
    uint32_t sum = 0;
    int count = 0;

    *out_count = 0;
    if( !app->tree )
        return 0;
    /* tree-walk-exempt: rebuild-window rig digest, only under TORIRS_REBUILD_RIG_DIGEST */
    for( uint32_t i = 0; i < app->tree->component_count; i++ )
    {
        int const group = (UITree_CompComponentId(app->tree, i) >> 16) & 0xFFFF;
        uint32_t h = 2166136261u;

        if( UITree_CompFreed(app->tree, i) )
            continue;
        h = app_rebuild_rig_mix(h, group);
        if( group != 0 )
            h = app_rebuild_rig_mix(h, UITree_CompDynamic(app->tree, i) ? 0x10000 + UITree_CompDynamicChildIndex(app->tree, i) : UITree_CompComponentId(app->tree, i) & 0xFFFF);
        for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
        {
            struct UITreeRuntimeScriptHook const slot = UITree_Hook(app->tree, (int)i, (enum UITreeHookKind)k);

            if( !UITree_HookIsSet(&slot) )
                continue;
            h = app_rebuild_rig_mix(h, k);
            h = app_rebuild_rig_mix(h, slot.script_id);
            h = app_rebuild_rig_mix(h, slot.argc);
        }
        sum += h;
        count++;
    }
    *out_count = count;
    return sum;
}

static int
app_rebuild_rig_varp_skipped(int id)
{
    for( int i = 0; i < g_rig.skip_count; i++ )
        if( g_rig.skip[i] == id )
            return 1;
    return 0;
}

void
app_rebuild_rig_tick(struct App* app)
{
    struct ReplayDigest d;
    struct World* world;
    struct World_EntityPool const* pool;
    struct App_WorldView const* view;
    uint32_t h_route = 2166136261u;
    uint32_t h_seq = 2166136261u;
    uint32_t h_fx = 2166136261u;
    uint32_t h_varps = 2166136261u;
    uint32_t h_mapfuncs = 0;
    int n_proj = 0;
    int n_spot = 0;
    char line[1024];
    int at;
    int ui_count;
    uint32_t ui_sum;

    assert(app);
    if( !app_rebuild_rig()->digest )
        return;
    world = app->world;
    if( !world || !world->load_complete )
        return;
    {
        unsigned const tick = RS_ServerTick_Serial(&app->server_tick);

        if( app_rebuild_rig()->dump && tick % (unsigned)app_rebuild_rig()->dump_every == 0 )
        {
            char path[1024];
            FILE* f;

            snprintf(path, sizeof(path), "%s.%u.txt", app_rebuild_rig()->dump, tick);
            ReplayDigest_TakeDumping(app, &d, path);
            /* The varps too, which the replay digest's dump leaves out. */
            f = fopen(path, "a");
            if( f )
            {
                for( int slot = 0; slot < app->varps.varp_count; slot++ )
                {
                    int const id = VarPManager_IdAtSlot(&app->varps, slot);

                    if( id >= 0 && VarPManager_GetVarp(&app->varps, id) != 0 &&
                        !app_rebuild_rig_varp_skipped(id) )
                        fprintf(f, "varp %d %d\n", id, VarPManager_GetVarp(&app->varps, id));
                }
                /* Every actor's primary seq (the digest's `seqs`), by its
                 * server slot / pool index. */
                for( int i = World_EntityPoolHead(&world->entities.npc); i != WORLD_ENTITY_NIL;
                     i = World_EntityPoolNext(&world->entities.npc, i) )
                {
                    struct WorldEntity_NPC const* e = World_EntityPoolGet(&world->entities.npc, i);

                    if( e )
                        fprintf(
                            f,
                            "seq npc %d %d parked=%d\n",
                            e->server_slot,
                            e->animation.primary.anim_id == (int32_t)-1 ? -1 : (int)e->animation.primary.anim_id,
                            e->view_placement.parked);
                }
                for( int i = World_EntityPoolHead(&world->entities.player); i != WORLD_ENTITY_NIL;
                     i = World_EntityPoolNext(&world->entities.player, i) )
                {
                    struct WorldEntity_Player const* p = World_EntityPoolGet(&world->entities.player, i);

                    if( p )
                        fprintf(
                            f,
                            "seq player %d %d parked=%d draw=%.2f,%.2f route_length=%d grid=%d,%d\n",
                            i,
                            p->animation.primary.anim_id == (int32_t)-1 ? -1 : (int)p->animation.primary.anim_id,
                            p->view_placement.parked,
                            p->draw_position.fx + world->_base_tile_x * 128.0f,
                            p->draw_position.fz + world->_base_tile_z * 128.0f,
                            p->pathing.route_length,
                            p->grid_position.x + world->_base_tile_x,
                            p->grid_position.z + world->_base_tile_z);
                }
                fclose(f);
            }
        }
        else
            ReplayDigest_Take(app, &d);
    }
    for( int slot = 0; slot < app->varps.varp_count; slot++ )
    {
        int const id = VarPManager_IdAtSlot(&app->varps, slot);

        if( id < 0 || app_rebuild_rig_varp_skipped(id) )
            continue;
        h_varps = app_rebuild_rig_mix(h_varps, VarPManager_GetVarp(&app->varps, id));
    }
    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* p = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !p )
            continue;
        h_route = app_rebuild_rig_mix(h_route, i);
        if( p->view_placement.home_view == 0 )
        {
            h_route = app_rebuild_rig_mix(h_route, world->_base_tile_x + p->pathing.route_x[0]);
            h_route = app_rebuild_rig_mix(h_route, world->_base_tile_z + p->pathing.route_z[0]);
        }
        h_seq = app_rebuild_rig_mix(h_seq, i);
        h_seq = app_rebuild_rig_mix(h_seq, p->animation.primary.anim_id);
    }
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* e = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !e )
            continue;
        h_seq = app_rebuild_rig_mix(h_seq, e->server_slot);
        h_seq = app_rebuild_rig_mix(h_seq, e->animation.primary.anim_id);
    }
    /* The minimap's function icons where the scene put them, absolute. */
    for( int i = 0; i < world->mapfunc_count; i++ )
    {
        uint32_t h = 2166136261u;

        h = app_rebuild_rig_mix(h, world->_base_tile_x + world->mapfuncs[i].x);
        h = app_rebuild_rig_mix(h, world->_base_tile_z + world->mapfuncs[i].z);
        h = app_rebuild_rig_mix(h, world->mapfuncs[i].level);
        h = app_rebuild_rig_mix(h, world->mapfuncs[i].func);
        h_mapfuncs += h;
    }
    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile const* p = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !p )
            continue;
        n_proj++;
        h_fx = app_rebuild_rig_mix(h_fx, p->spotanim_id);
    }
    pool = &world->entities.spotanim;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Spotanim const* s = World_EntityPoolGet((struct World_EntityPool*)pool, i);

        if( !s )
            continue;
        n_spot++;
        h_fx = app_rebuild_rig_mix(h_fx, s->spotanim_id);
    }
    ui_sum = app_rebuild_rig_uiset(app, &ui_count);
    /* The runner's view (render/world_views.h): the one the game frame draws. */
    view = &app->world_views.views[0];
    at = snprintf(line, sizeof(line), "rig_digest: tick=%u", RS_ServerTick_Serial(&app->server_tick));
    for( int k = 0; k < REPLAY_DIGEST_COUNT; k++ )
        at += snprintf(
            line + at,
            sizeof(line) - (size_t)at,
            " %s=%016llx",
            ReplayDigest_DomainName(k),
            (unsigned long long)d.v[k]);
    /* The camera and the flag in absolute terms (fine units / tiles), so a
     * window's frame and the swapped scene's compare. */
    snprintf(
        line + at,
        sizeof(line) - (size_t)at,
        " varpsx=%08x routes=%08x seqs=%08x fx=%d/%d/%08x camera=%d,%d flag=%d,%d mapfuncs=%d/%08x "
        "triggers=%d/%08x loctriggers=%d/%08x uiset=%d/%08x pending=%d cycle=%llu\n",
        h_varps,
        h_route,
        h_seq,
        n_proj,
        n_spot,
        h_fx,
        (int)view->world_camera_pos.x + world->_base_tile_x * 128,
        (int)view->world_camera_pos.z + world->_base_tile_z * 128,
        MinimapView_HasFlag(&app->minimap) ? app->minimap.flag_tile_x + world->_base_tile_x : -1,
        MinimapView_HasFlag(&app->minimap) ? app->minimap.flag_tile_z + world->_base_tile_z : -1,
        world->mapfunc_count,
        h_mapfuncs,
        g_trigger_count,
        g_trigger_sum,
        g_loc_trigger_count,
        g_loc_trigger_sum,
        ui_count,
        ui_sum,
        App_WorldJobPending(app),
        (unsigned long long)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
    TORIRS_REPORT("%s", line);
}

/*
 * TORIRS_WORLD_JOB_WALK="<zone_x>,<zone_z>;..." with TORIRS_WORLD_JOB_WALK_EVERY
 * (frames, default 120): in a world with no server, the REBUILD_NORMALs of a
 * player walking or teleporting through those centre zones, one each period,
 * by the path a packet takes. The way to put a cache whose server is not at
 * hand through rebuilds. Ends the run after the last (TORIRS_MAX_FRAMES).
 */
void
app_rebuild_rig_walk(struct App* app)
{
    static char const* at;
    static long every = -1;
    static long frames;
    int chunks[18];
    int count = 0;
    int zone_x;
    int zone_z;
    struct WorldAsk ask = { .view = WORLDVIEW_ROOT };

    assert(app);
    if( every < 0 )
    {
        at = getenv("TORIRS_WORLD_JOB_WALK");
        every = getenv("TORIRS_WORLD_JOB_WALK_EVERY") ? atol(getenv("TORIRS_WORLD_JOB_WALK_EVERY"))
                                                      : 120;
        if( every <= 0 )
            every = 1;
    }
    if( !at || !at[0] || !app->world || !app->world->load_complete || app->net ||
        frames++ % every != every - 1 )
        return;
    if( sscanf(at, "%d,%d", &zone_x, &zone_z) != 2 )
    {
        TORIRS_LOG("rebuild_rig: TORIRS_WORLD_JOB_WALK: no zone at '%s'\n", at);
        at = NULL;
        return;
    }
    at = strchr(at, ';') ? strchr(at, ';') + 1 : NULL;
    for( int x = (zone_x - 6) / 8; x <= (zone_x + 6) / 8; x++ )
        for( int z = (zone_z - 6) / 8; z <= (zone_z + 6) / 8 && count < 9; z++ )
        {
            chunks[count * 2] = x;
            chunks[count * 2 + 1] = z;
            count++;
        }
    if( App_WorldJobPending(app) )
        App_WorldJobSupersede(app);
    if( !App_WorldRebuildBegin(app, zone_x, zone_z, 1) )
        return;
    TORIRS_REPORT("rebuild_rig: walk to zone %d,%d\n", zone_x, zone_z);
    WorldAsk_Centre(
        &ask,
        zone_x,
        zone_z,
        app->revconfig_profile.memory.working_map,
        chunks,
        count,
        NULL);
    App_WorldJobStart(app, &ask);
}
