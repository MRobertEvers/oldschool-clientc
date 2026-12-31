#include "scriptrun_core.h"
#include "mem/torirs_mem.h"

#include "game/rs_chat.h" /* RS_CHAT_TYPE_PUBLIC: the client chatbox's type */
#include "game/rs_entity_apply.h"
#include "game/rs_entity_sync.h"
#include "net/rev/gameproto_revisions.h"
#include "streams/rsprot_info.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "torirsserver/torirs_server.h"
#include "world/entity_npc.h"
#include "world/entity_player.h"
#include "world/world.h"
#include "net/net_capture.h"
#include "net/torirs_control.h"
#include "scriptrun/scriptrun_shadow.h"
#include "scriptrun/scriptrun_tasks.h"
#include "torirsserver/torirs_server_wire.h" /* the opcode names, for the wirelog's every-packet line */

#include <assert.h>
#include <datatypes/dat2_configs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The local-player sentinel while no UPDATE_PID has arrived (rev 239 never
 * sends one), as game/rs_entity_apply.c reads it. */
enum
{
    CORE_LOCAL_SENTINEL = 2047,
};

static FILE*
core_wirelog_file(void);

static char const*
core_pkt_name(int pkt_name);

/* The server wire of the bot's revision (the same name as its client table),
 * set when the core is made: the wirelog names packets by it. A process runs
 * one revision. */
static const struct ToriRSServerWire* g_core_wire;

/* world/world.h's hitmark defaults: the values the client falls back to when
 * the hitsplat config has no record (game/rs_hitsplat.c). */
#ifndef WORLD_HITMARK_DEFAULT_DURATION
#define WORLD_HITMARK_DEFAULT_DURATION 70
#endif

/* ------------------------------------------------------------------ setup */

static int
core_npc_head_icon(
    void* ctx,
    int npc_id,
    int* out_group,
    int* out_index);

struct ScriptrunCore*
ScriptrunCore_New(struct GameProtoRevTable const* rev)
{
    struct ScriptrunCore* core;

    assert(rev);
    core = ToriMem_Calloc(ToriMem_ServerPlayers(), 1, sizeof(*core));
    assert(core);
    core->rev = rev;
    core->skillmulti_script = -1;
    core->count_script = -1;
    core->menu_script = -1;
    core->world = World_New();
    assert(core->world);
    core->esync = ToriMem_Calloc(ToriMem_ServerPlayers(), 1, sizeof(*core->esync));
    assert(core->esync);
    RS_EntitySync_Init(core->esync);
    /* The lists are allocated on their first packet. */
    core->info_scratch.npc.group = ToriMem_ServerPlayers();
    core->info_scratch.player.group = ToriMem_ServerPlayers();
    ScriptrunModel_Init(&core->model,
        rev->number,
        &core->world->cycle,
        core->world,
        core->esync,
        (struct RS_EventSink){
            .ring = &core->events,
            .entries = core->event_entries,
            .capacity = SCRIPTRUN_EVENTS,
            .full = RS_EVENT_RING_OVERWRITE,
            .cycle = &core->world->cycle,
        });
    core->model.state.npc_head_icon = core_npc_head_icon;
    core->model.state.npc_head_icon_ctx = core;
    ScriptrunZone_Init(&core->zone,
        (struct RS_EventSink){
            .ring = &core->events,
            .entries = core->event_entries,
            .capacity = SCRIPTRUN_EVENTS,
            .full = RS_EVENT_RING_OVERWRITE,
            .cycle = &core->world->cycle,
        });
    core->toplevel = -1;
    core->resume_pending = -1;
    core->next_element_id = 1;
    core->tasks = ScriptrunTasks_New(core);
    if( rev->player_info_state_size )
    {
        core->player_decoder_state =
            ToriMem_Calloc(ToriMem_ServerPlayers(), 1, rev->player_info_state_size());
        assert(core->player_decoder_state);
    }
    g_core_wire = ToriRSServer_WireByName(rev->name);
    assert(g_core_wire);
    {
        /* Unset or empty: no shadow. */
        char const* shadow_path = getenv("TORIRS_SCRIPTRUN_SHADOW");

        if( shadow_path && shadow_path[0] )
            core->shadow = ScriptrunShadow_New(
                shadow_path, rev->number, &core->world->cycle, core_pkt_name);
    }
    return core;
}

void
ScriptrunCore_Free(struct ScriptrunCore* core)
{
    if( !core )
        return;
    /* First: a task still queued (a merge waiting out its time) is its own
     * host's, and frees itself through the core. */
    ScriptrunTasks_Free(core->tasks);
    ScriptrunShadow_Free(core->shadow);
    ScriptrunCore_FreeCollision(core);
    ToriMem_Free(ToriMem_ServerPlayers(), core->locs);
    ScriptrunModel_Free(&core->model);
    UIIfModels_Free(&core->if_models);
    ScriptrunZone_Free(&core->zone);
    RS_EntitySync_Free(core->esync);
    ToriMem_Free(ToriMem_ServerPlayers(), core->esync);
    World_Free(core->world);
    EntityInfoScratch_Free(&core->info_scratch);
    ToriMem_Free(ToriMem_ServerPlayers(), core->player_decoder_state);
    ToriMem_Free(ToriMem_ServerPlayers(), core);
}

void
ScriptrunCore_SetLocalIndex(
    struct ScriptrunCore* core,
    int index)
{
    assert(core);
    assert(index >= 0);
    core->esync->local_pid = index;
    /* The live client mirrors this every frame (app_world_frame); the world's
     * local-player rules (the scene-edge teleport, the off-band reset) read it. */
    core->world->local_pid = index;
    if( core->player_decoder_state )
    {
        core->rev->player_info_set_local(index);
        core->rev->player_info_state_save(core->player_decoder_state);
    }
}

void
ScriptrunCore_Event(
    struct ScriptrunCore* core,
    int kind,
    int a,
    int b,
    int c,
    int d)
{
    struct RS_Event ev;

    assert(core);
    assert(kind > SCRIPTRUN_EV_NONE);
    assert(kind < SCRIPTRUN_EV_KIND_COUNT);
    ev = (struct RS_Event){
        .kind = kind, .cycle = (int32_t)core->world->cycle, .a = a, .b = b, .c = c, .d = d
    };
    RS_EventRing_Push(&core->events, core->event_entries, SCRIPTRUN_EVENTS, RS_EVENT_RING_OVERWRITE, &ev);
}

void
ScriptrunCore_BeginTick(
    struct ScriptrunCore* core,
    int server_tick)
{
    int now;

    assert(core);
    core->tick = server_tick;
    core->world->cycle = (uint64_t)server_tick * SCRIPTRUN_CYCLES_PER_TICK;
    now = (int)core->world->cycle;
    ScriptrunZone_BeginTick(&core->zone, server_tick, now);
    if( core->shadow )
        ScriptrunShadow_BeginTick(core->shadow, server_tick, now);
    /* The cycle clock moves: a loc merge due by now hides or restores. */
    ScriptrunTasks_BeginTick(core->tasks, (uint32_t)now);
    /* And a friend's login/logout notice due by now is a chatbox line, as
     * the real client files it (once a cycle there, once a tick here). */
    RS_ServerState_FriendNotices(&core->model.social, &core->model.chat, now);
}

/* ------------------------------------------------------------------ helpers */

static int
core_base_x(struct ScriptrunCore const* core)
{
    return (core->rebuild_zone_x - 6) * 8;
}

static int
core_base_z(struct ScriptrunCore const* core)
{
    return (core->rebuild_zone_z - 6) * 8;
}

/*
 * One camera packet into the read side, in the real client's arithmetic
 * (app_gameproto_exec.c exec_cam_*): the same record (world tiles, the same
 * fields per op) and the same "a script holds the eye" state, so
 * t.cutscene.await reads one sequence on both clients. The eye itself is not
 * walked: a headless client draws nothing. A smooth reset ends at once, the
 * glide home being frames this client does not have.
 */
static void
core_camera(
    struct ScriptrunCore* core,
    int pkt_name,
    struct RevPacket const* p)
{
    int bx = core_base_x(core);
    int bz = core_base_z(core);
    int tick = core->tick;

    if( pkt_name == PKT_NAME_CAM_MOVETO || pkt_name == PKT_NAME_CAM_LOOKAT )
    {
        struct PktCamMoveTo const* m = &p->_cam_moveto;
        struct PktCamLookAt const* l = &p->_cam_lookat;
        int moveto = pkt_name == PKT_NAME_CAM_MOVETO;
        int lx = moveto ? m->local_x : l->local_x;
        int lz = moveto ? m->local_z : l->local_z;
        int height = moveto ? m->height : l->height;
        int rate = moveto ? m->rate : l->rate;
        int rate2 = moveto ? m->rate2 : l->rate2;

        if( moveto ? m->absolute : l->absolute )
        {
            lx -= bx;
            lz -= bz;
        }
        if( moveto )
            (void)CamScript_MoveTo(&core->cam, lx, lz, height, rate, rate2);
        else
            (void)CamScript_LookAt(&core->cam, lx, lz, height, rate, rate2);
        CamScript_Record(&core->cam, moveto ? CAM_SCRIPT_OP_MOVETO : CAM_SCRIPT_OP_LOOKAT,
                         lx + bx, lz + bz, height, rate, rate2, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_MOVETO_CYCLES )
    {
        struct PktCamMoveToCycles const* c = &p->_cam_moveto_cycles;

        CamScript_Record(&core->cam, CAM_SCRIPT_OP_MOVETO_CYCLES, c->x - (c->absolute ? 0 : -bx),
                         c->z - (c->absolute ? 0 : -bz), c->height, c->cycles, c->easing, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_ROTATEBY || pkt_name == PKT_NAME_CAM_ROTATETO )
    {
        struct PktCamRotate const* r = &p->_cam_rotate;

        CamScript_Record(&core->cam,
                         pkt_name == PKT_NAME_CAM_ROTATEBY ? CAM_SCRIPT_OP_ROTATEBY
                                                          : CAM_SCRIPT_OP_ROTATETO,
                         -1, -1, r->yaw, r->pitch, r->cycles, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_LOOKAT_CYCLES )
    {
        struct PktCamLookAtCycles const* l = &p->_cam_lookat_cycles;

        CamScript_Record(&core->cam, CAM_SCRIPT_OP_LOOKAT_CYCLES, l->x, l->z, l->height,
                         l->cycles, l->easing, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_MOVETO_ARC )
    {
        struct PktCamMoveToArc const* a = &p->_cam_moveto_arc;
        int base_x = a->absolute ? bx : 0;
        int base_z = a->absolute ? bz : 0;

        CamScript_Record(&core->cam, CAM_SCRIPT_OP_MOVETO_ARC, a->x - base_x + bx,
                         a->z - base_z + bz, a->height, a->cycles, a->easing, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_ROTATETO_COORDINATE )
    {
        struct PktCamRotateToCoordinate const* c = &p->_cam_rotateto_coordinate;

        CamScript_Record(&core->cam, CAM_SCRIPT_OP_ROTATETO_COORDINATE,
                         c->x - (c->absolute ? 0 : -bx), c->z - (c->absolute ? 0 : -bz),
                         c->height, c->cycles, c->easing, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_SHAKE )
    {
        struct PktCamShake const* s = &p->_cam_shake;

        CamScript_Record(&core->cam, CAM_SCRIPT_OP_SHAKE, -1, -1, s->frequency, s->axis,
                         s->speed, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_RESET )
    {
        CamScript_Reset(&core->cam);
        CamScript_Record(&core->cam, CAM_SCRIPT_OP_RESET, -1, -1, 0, 0, 0, tick);
    }
    else if( pkt_name == PKT_NAME_CAM_SMOOTHRESET )
    {
        struct PktCamSmoothReset const* s = &p->_cam_smoothreset;

        if( CamScript_IsScripted(&core->cam) )
            CamScript_Reset(&core->cam);
        CamScript_Record(&core->cam, CAM_SCRIPT_OP_SMOOTHRESET, -1, -1, 0,
                         s->move_constant_speed, s->move_proportional_speed, tick);
    }
}

/* WorldviewRegistry_HomeViewForAbsTile: the live view whose staging
 * rectangle holds an absolute tile (a rider on a deck), or 0. A view not yet
 * rebuilt has base 0,0 and claims nothing. */
static int
core_home_view(
    struct ScriptrunCore const* core,
    int abs_x,
    int abs_z)
{
    for( int id = 1; id < SCRIPTRUN_VIEWS; id++ )
    {
        struct ScriptrunView const* v = &core->views[id];

        if( !v->live || (v->base_x == 0 && v->base_z == 0) )
            continue;
        if( abs_x < v->base_x || abs_x >= v->base_x + v->size_x )
            continue;
        if( abs_z < v->base_z || abs_z >= v->base_z + v->size_z )
            continue;
        return id;
    }
    return 0;
}

/* The origin the SET_ACTIVE_WORLD cursor's zone headers are relative to: the
 * root scene's south-west corner, or the addressed deck's staging base
 * (torirs_server_encode.c ToriRSServer_SendZoneHeaderAt). */
static int
core_cursor_base_x(struct ScriptrunCore const* core)
{
    if( core->active_world > 0 )
        return core->views[core->active_world].base_x;
    return core_base_x(core);
}

static int
core_cursor_base_z(struct ScriptrunCore const* core)
{
    if( core->active_world > 0 )
        return core->views[core->active_world].base_z;
    return core_base_z(core);
}

static int
core_local_pid(struct ScriptrunCore const* core)
{
    return core->esync->local_pid >= 0 ? core->esync->local_pid : CORE_LOCAL_SENTINEL;
}

/* game/task_exec_entity_info.c player_local_tile: routeX[0], not the grid. */
static void
core_player_local_tile(
    struct ScriptrunCore* core,
    int* out_x,
    int* out_z,
    int* out_level)
{
    int world_idx;

    *out_x = 52;
    *out_z = 52;
    *out_level = 0;
    if( RS_EntitySync_FindPlayer(core->esync, core_local_pid(core), &world_idx, NULL) )
    {
        struct WorldEntity_Player* player =
            World_EntityPoolGet(&core->world->entities.player, world_idx);
        if( player )
        {
            *out_x = player->pathing.route_x[0];
            *out_z = player->pathing.route_z[0];
            *out_level = player->grid_position.level;
        }
    }
}

/* RS_EntityInfo_NpcOrigin, less the sailing view. */
static void
core_npc_origin(
    struct ScriptrunCore* core,
    int* out_x,
    int* out_z,
    int* out_level)
{
    core_player_local_tile(core, out_x, out_z, out_level);
    if( core->npc_origin_valid )
    {
        *out_x = core->npc_origin_x;
        *out_z = core->npc_origin_z;
    }
}

int
ScriptrunCore_InstanceZone(
    struct ScriptrunCore const* core,
    int x,
    int z,
    int level,
    int* template_x,
    int* template_z,
    int* template_level,
    int* rotation)
{
    int dx;
    int dz;
    int32_t packed;

    assert(core);
    assert(template_x);
    assert(template_z);
    assert(template_level);
    assert(rotation);
    if( !core->have_scene || !core->instance_active || level < 0 || level > 3 )
        return 0;
    /* The grid is 13 zones a side with the rebuild's zone at index 6 (the
     * client's own indexing, app_plugin_instance_zone). */
    dx = (x >> 3) - (core->rebuild_zone_x - 6);
    dz = (z >> 3) - (core->rebuild_zone_z - 6);
    if( dx < 0 || dx >= 13 || dz < 0 || dz >= 13 )
        return 0;
    packed = core->instance_zones[level * 169 + dx * 13 + dz];
    if( packed == 0 )
        return 0;
    *rotation = (packed >> 1) & 3;
    *template_z = ((packed >> 3) & 0x7ff) * 8;
    *template_x = ((packed >> 14) & 0x3ff) * 8;
    *template_level = (packed >> 24) & 3;
    return 1;
}

int
ScriptrunCore_LocalTile(
    struct ScriptrunCore const* core,
    int* x,
    int* z,
    int* level)
{
    int sx, sz, slevel;
    int world_idx;

    assert(core);
    assert(x);
    assert(z);
    assert(level);
    if( !core->have_scene ||
        !RS_EntitySync_FindPlayer(core->esync, core_local_pid(core), &world_idx, NULL) )
        return 0;
    core_player_local_tile((struct ScriptrunCore*)core, &sx, &sz, &slevel);
    *x = core_base_x(core) + sx;
    *z = core_base_z(core) + sz;
    /* Aboard, the route is deck-local (player_apply_op's ABS_XZLEVEL): the
     * absolute tile is the deck's staging tile, as the server keeps it. */
    if( core->local_view > 0 && core->views[core->local_view].live )
    {
        *x = core->views[core->local_view].base_x + sx;
        *z = core->views[core->local_view].base_z + sz;
    }
    *level = slevel;
    return 1;
}

/* ---------------------------------------------------- the entity streams */

/*
 * PLAYER_INFO and NPC_INFO go through the real client's rules
 * (game/rs_entity_apply.h). What is this client's: the lookups, answered from
 * the server's own records of the pack's CLIENT npc configs
 * (ToriRSServer_NpcInfoRecord, the same bytes the client codec reads), the
 * makers (an entity with a counted element id and no model), and the
 * presentation: the chat store, the drive events this client stamps
 * (npc_seq, npc_face), its own player's sequence history, its home view, and
 * the wirelog of what its own player was told.
 */

int
ScriptrunCore_NpcResolve(
    struct ScriptrunCore const* core,
    int npc_id)
{
    assert(core);
    /* App_NpctypeResolveMultiId: VarPManager_ResolveTransform over this
     * client's varps, four rungs (TORIRS_NPC_MULTI_MAX_DEPTH). */
    for( int depth = 0; depth < 4 && npc_id >= 0; depth++ )
    {
        const struct ToriRSServerNpcInfo* row = ToriRSServer_NpcInfoRecord(npc_id);
        int index = -1;
        int resolved;

        if( !row || row->transform_count <= 0 || !row->transforms )
            return npc_id;
        if( row->transform_varbit != -1 )
        {
            if( !ScriptrunCore_Varbit(core, row->transform_varbit, &index) )
                index = 0;
        }
        else if( row->transform_varp >= 0 )
            index = VarPManager_GetVarp(&core->model.varps, row->transform_varp);
        if( index >= 0 && index < row->transform_count - 1 )
            resolved = row->transforms[index];
        else
            resolved = row->transforms[row->transform_count - 1];
        if( resolved < 0 )
            return -1;
        if( resolved == npc_id )
            return npc_id;
        npc_id = resolved;
    }
    return npc_id;
}

static int
core_host_npc_resolve(
    void* ctx,
    int base_type)
{
    return ScriptrunCore_NpcResolve((struct ScriptrunCore const*)ctx, base_type);
}

/*
 * An npc type's facts as this client's records carry them: name, ops and
 * combat level off the drawn RUNG, size and turn speed off the shell the
 * wire named (torirs_types.h ToriRS_NpcEntityFacts: verzik_initial's rung
 * states no size, its shell says 5). The server's record carries no stance
 * set and no draw flags: the stances are -1 (none, as an absent record
 * decodes) and the flags the defaults a spawn starts with.
 */
static int
core_host_npc_type(
    void* ctx,
    int npc_type,
    int base_type,
    struct RS_EntityNpcType* out)
{
    const struct ToriRSServerNpcInfo* rung;
    const struct ToriRSServerNpcInfo* shell;
    const struct ToriRSServerNpcInfo* src;

    (void)ctx;
    rung = npc_type >= 0 ? ToriRSServer_NpcInfoRecord(npc_type) : NULL;
    if( !rung )
        return 0;
    shell = base_type >= 0 ? ToriRSServer_NpcInfoRecord(base_type) : NULL;
    src = shell ? shell : rung;
    memset(out, 0, sizeof(*out));
    out->size = src->size > 0 ? src->size : 1;
    out->turn_speed = src->turnspeed;
    memset(&out->idle, 0xff, sizeof(out->idle));
    out->idle.idle_anim_restart = 0;
    out->name = rung->name ? rung->name : "";
    for( int i = 0; i < 5; i++ )
        out->actions[i] = rung->ops[i] ? rung->ops[i] : "";
    out->combat_level = rung->combat_level;
    out->alwaysontop = false;
    out->minimap_visible = true;
    out->interactable = true;
    out->no_rotation_flag = false;
    return 1;
}

/* No hitsplat configs here: the reference's own defaults (70, discard), what
 * the client falls back to when the config has no record. */
static void
core_host_hitsplat(
    void* ctx,
    int type,
    int* out_duration,
    int* out_policy)
{
    (void)ctx;
    (void)type;
    *out_duration = WORLD_HITMARK_DEFAULT_DURATION;
    *out_policy = WORLD_HITMARK_POLICY_DISCARD;
}

/* No healthbar configs here: a bar ends with its duration. */
static int
core_host_headbar_persist(
    void* ctx,
    int type)
{
    (void)ctx;
    (void)type;
    return 0;
}

static int
core_host_home_view(
    void* ctx,
    int abs_x,
    int abs_z,
    int* out_x,
    int* out_z)
{
    struct ScriptrunCore const* core = ctx;
    int view = core_home_view(core, abs_x, abs_z);

    if( view > 0 )
    {
        *out_x = abs_x - core->views[view].base_x;
        *out_z = abs_z - core->views[view].base_z;
    }
    return view;
}

/* The root's origin: SET_NPC_UPDATE_ORIGIN when one was sent, else the local
 * player's route (RS_EntityInfo_NpcOrigin, less the sailing level). A deck's
 * own stream: SET_NPC_UPDATE_ORIGIN as sent -- deck-local tiles -- on the
 * deck's plane (the rider's own when they ride it; decks are authored at 1). */
/* The headless client records every public line the server sent: a test
 * reads what was said, so nothing here is hidden by the ignore list, the
 * tutorial gate or a speaker's hidden flag, all of which the real client
 * applies (RS_ServerState_PublicChatShown). */
static bool
core_host_public_chat_shown(
    void* ctx,
    char const* sender,
    bool ignorable,
    bool hidden)
{
    (void)ctx;
    (void)sender;
    (void)ignorable;
    (void)hidden;
    return true;
}

static void
core_host_npc_origin(
    void* ctx,
    int view,
    int* out_x,
    int* out_z,
    int* out_level)
{
    struct ScriptrunCore* core = ctx;
    int px, pz, plevel;

    if( view == 0 )
    {
        core_npc_origin(core, out_x, out_z, out_level);
        return;
    }
    core_player_local_tile(core, &px, &pz, &plevel);
    *out_x = core->npc_origin_x;
    *out_z = core->npc_origin_z;
    *out_level = core->local_view == view ? plevel : 1;
}

static int
core_host_player_spawn(
    void* ctx,
    int tile_x,
    int tile_z,
    int level)
{
    struct ScriptrunCore* core = ctx;

    return World_PlayerSpawn(
        core->world, core->next_element_id++, level, tile_x, tile_z, RS_EntityApply_PlayerSpawnIdle());
}

/* The client spawns the RUNG (app_world_spawn.c) with the type's facts, and
 * an npc whose type it has no config for as one tile with no stances. */
static int
core_host_npc_spawn(
    void* ctx,
    int npc_type,
    int base_type,
    int tile_x,
    int tile_z,
    int level)
{
    struct ScriptrunCore* core = ctx;
    struct RS_EntityNpcType type;
    int idx;

    if( !core_host_npc_type(ctx, npc_type, base_type, &type) )
    {
        struct WorldEntityFacet_IdleAnimations idle;

        memset(&idle, 0xff, sizeof(idle));
        idle.idle_anim_restart = 0;
        idx = World_NpcSpawn(core->world, core->next_element_id++, npc_type, level, tile_x, tile_z, 1, idle);
    }
    else
    {
        idx = World_NpcSpawn(
            core->world, core->next_element_id++, npc_type, level, tile_x, tile_z, type.size, type.idle);
        RS_EntityApply_NpcSpawned(core->world, idx, &type);
    }
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(&core->world->entities.npc, idx);

        assert(npc);
        npc->server_slot = -1;
        if( base_type >= 0 )
            npc->base_npc_id = base_type;
    }
    return idx;
}

/* App_WorldApplyNpcType's World half: a type this client has no config for
 * leaves the npc as it is (the real client mounts it no body). */
static void
core_host_npc_retype(
    void* ctx,
    int idx,
    int element_id,
    int npc_type,
    int base_type)
{
    struct ScriptrunCore* core = ctx;
    struct RS_EntityNpcType type;

    (void)element_id;
    if( core_host_npc_type(ctx, npc_type, base_type, &type) )
        RS_EntityApply_NpcRetyped(core->world, idx, npc_type, &type);
}

/* What the bot's own player was told, for the wirelog (TORIRS_SCRIPTRUN_WIRELOG). */
static void
core_wirelog_own_op(
    struct ScriptrunCore* core,
    struct RS_EntityNote const* n)
{
    FILE* f = core_wirelog_file();
    struct RsprotInfoOp const* op = n->op;

    if( !f || n->pid != core_local_pid(core) )
        return;
    switch( op->kind )
    {
    case RSPROT_OP_FACE_ENTITY:
        fprintf(f, "%d\tface_entity\t%d\n", core->tick,
            op->face_entity.entity_id == 65535 ? -1 : op->face_entity.entity_id);
        break;
    case RSPROT_OP_FACE_COORD:
        /* A rev-241 face is printed as the wire states it, the way RSProx
         * does: the loc's south-west tile, and its size when bigger than one
         * (`coord=(3302, 3163, 3), sizex=3`). */
        if( op->face_coord.modern && (op->face_coord.size_x > 1 || op->face_coord.size_z > 1) )
            fprintf(f, "%d\tface_coord\t%d\t%d\t%d\t%d\n", core->tick, op->face_coord.tile_x,
                op->face_coord.tile_z, op->face_coord.size_x, op->face_coord.size_z);
        else
            fprintf(f, "%d\tface_coord\t%d\t%d\n", core->tick,
                op->face_coord.modern ? op->face_coord.tile_x : op->face_coord.x >> 1,
                op->face_coord.modern ? op->face_coord.tile_z : op->face_coord.z >> 1);
        break;
    case RSPROT_OP_EXACT_MOVE:
        /* Absolute tiles, and the delays in wire order: the 241 decoder files
         * the wire's delay1 as end_cycle_delta (osrs241_entity_info.c). */
        fprintf(f, "%d\texactmove\t%d,%d\t%d,%d\t%d\t%d\t%d\n", core->tick, n->x0 + core->world->_base_tile_x,
            n->z0 + core->world->_base_tile_z, n->x1 + core->world->_base_tile_x,
            n->z1 + core->world->_base_tile_z, op->exact_move.end_cycle_delta,
            op->exact_move.start_cycle_delta, op->exact_move.facing);
        break;
    case RSPROT_OP_FACE_ANGLE:
        fprintf(f, "%d\tface_angle\t%d\t%d\n", core->tick, op->face_angle.angle, op->face_angle.instant ? 1 : 0);
        break;
    case RSPROT_OP_TRANSPARENCY:
        fprintf(f, "%d\ttransparency\t%d\t%d\t%d\t%d\t%d\n", core->tick,
            (int16_t)op->transparency.start_cycle_delta, (int16_t)op->transparency.end_cycle_delta,
            (uint8_t)op->transparency.from, (uint8_t)op->transparency.to, op->transparency.use_start ? 1 : 0);
        break;
    default:
        break;
    }
}

/* The bot's own sequences, newest last (the drive's own_seq rows). */
static void
core_own_seq(
    struct ScriptrunCore* core,
    int seq)
{
    int k = core->own_seq_count < 16 ? core->own_seq_count++ : 15;

    if( k == 15 && core->own_seq_count == 16 )
    {
        memmove(core->own_seq, core->own_seq + 1, 15 * sizeof(int));
        memmove(core->own_seq_tick, core->own_seq_tick + 1, 15 * sizeof(int));
        memmove(core->own_seq_n, core->own_seq_n + 1, 15 * sizeof(int));
    }
    core->own_seq_starts++;
    core->own_seq[k] = seq;
    core->own_seq_tick[k] = core->tick;
    core->own_seq_n[k] = core->own_seq_starts;
}

static void
core_host_present(
    void* ctx,
    struct RS_EntityNote const* n)
{
    struct ScriptrunCore* core = ctx;

    switch( n->kind )
    {
    case RS_ENTITY_NOTE_NPC_SEQ:
        /* DRIVE_STAMP npc_seq: a=slot b=seq c=tick, on the op's arrival. */
        if( n->slot >= 0 )
            ScriptrunCore_Event(core, SCRIPTRUN_EV_NPC_SEQ, n->slot, n->seq, core->tick, 0);
        break;
    case RS_ENTITY_NOTE_NPC_FACE:
        /* DRIVE_STAMP npc_face: a=slot b=x c=z d=tick (tiles, halved). */
        if( n->slot >= 0 )
            ScriptrunCore_Event(core, SCRIPTRUN_EV_NPC_FACE, n->slot, n->x >> 1, n->z >> 1, core->tick);
        break;
    case RS_ENTITY_NOTE_PLAYER_SEQ:
        if( n->pid == core_local_pid(core) && n->seq >= 0 )
            core_own_seq(core, n->seq);
        break;
    case RS_ENTITY_NOTE_CHAT:
        /* A chatbox row; the store stamps chat_message (RS_Chat_AddMessage). */
        RS_Chat_AddMessage(&core->model.chat, n->chat_type, n->sender, n->sender_key, n->text, core->world->cycle);
        break;
    case RS_ENTITY_NOTE_PLAYER_PLACED:
        if( n->pid == core_local_pid(core) )
            core->local_view = n->view;
        break;
    case RS_ENTITY_NOTE_PLAYER_OP:
        core_wirelog_own_op(core, n);
        break;
    case RS_ENTITY_NOTE_NPC_GONE:
    case RS_ENTITY_NOTE_NPC_SPAWNED:
    case RS_ENTITY_NOTE_NPC_ADDED:
    case RS_ENTITY_NOTE_PLAYER_APPEARANCE:
    case RS_ENTITY_NOTE_SPOTANIM:
        break;
    }
}

static void
core_entity_apply_in(
    struct ScriptrunCore* core,
    struct RS_EntityApplyHost* host,
    struct RS_EntityApplyIn* in)
{
    *host = (struct RS_EntityApplyHost){
        .ctx = core,
        .npc_resolve = core_host_npc_resolve,
        .npc_type = core_host_npc_type,
        .hitsplat = core_host_hitsplat,
        .headbar_persist = core_host_headbar_persist,
        .home_view = core_host_home_view,
        .npc_origin = core_host_npc_origin,
        .public_chat_shown = core_host_public_chat_shown,
        .player_spawn = core_host_player_spawn,
        .npc_spawn = core_host_npc_spawn,
        .npc_retype = core_host_npc_retype,
        .present = core_host_present,
    };
    *in = (struct RS_EntityApplyIn){
        .world = core->world,
        .esync = core->esync,
        .rev = core->rev,
        .host = host,
    };
    /* One scene, built in place: the logical and drawn bases are one. */
    RS_SceneFrame_Set(&in->frame, core_base_x(core), core_base_z(core), core_base_x(core), core_base_z(core), 0);
}

/* app_varp_transforms.c: a varp change re-resolves every multinpc in view,
 * the server's overrides kept (app_npc_varp_retype_apply). */
static void
core_npcs_reresolve(struct ScriptrunCore* core)
{
    struct World_EntityPool* pool = &core->world->entities.npc;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
        const struct ToriRSServerNpcInfo* shell;
        int resolved;
        int effective;

        if( !npc || npc->server_slot < 0 )
            continue;
        shell = ToriRSServer_NpcInfoRecord(npc->base_npc_id);
        if( !shell || shell->transform_count <= 0 )
            continue;
        resolved = ScriptrunCore_NpcResolve(core, npc->base_npc_id);
        effective = resolved < 0 ? npc->base_npc_id : resolved;
        if( npc->npc_id != effective )
            core_host_npc_retype(core, i, npc->element_id, effective, npc->base_npc_id);
        npc = World_EntityPoolGet(pool, i);
        npc->multinpc_hidden = resolved < 0;
    }
}

static void
core_player_info(
    struct ScriptrunCore* core,
    uint8_t const* data,
    int length)
{
    struct RS_EntityApplyHost host;
    struct RS_EntityApplyIn in;
    struct EntityInfoReader reader = { 0 };
    RsprotInfoList list;
    int op_count;

    assert(core->rev->player_info_read);
    reader.read = core->rev->player_info_read;
    reader.state_size = core->rev->player_info_state_size;
    reader.state_save = core->rev->player_info_state_save;
    reader.state_load = core->rev->player_info_state_load;
    EntityInfoScratch_Borrow(&core->info_scratch.player, &list);
    op_count = EntityInfoScratch_Read(&core->info_scratch.player, &list, &reader, data, length);
    core_entity_apply_in(core, &host, &in);
    RS_EntityApply_PlayerInfo(&in, list.ops, op_count);
    EntityInfoScratch_Release(&core->info_scratch.player, &list);
}

/* osrs1's REBUILD_NORMAL places the local player (startRebuild ->
 * localPlayer.teleport): the same ops the real client applies
 * (RS_EntityInfo_PlaceLocal), the tracked list kept as it is. */
static void
core_place_local(
    struct ScriptrunCore* core,
    int local_x,
    int local_z,
    int level)
{
    struct RS_EntityApplyHost host;
    struct RS_EntityApplyIn in;
    struct RsprotInfoOp* ops;
    int tracked = core->esync->active_player_count;
    int n = 0;

    ops = ToriMem_Calloc(ToriMem_ServerPlayers(), (size_t)(3 + 2 * tracked), sizeof(*ops));
    assert(ops);
    ops[n++].kind = RSPROT_OP_SET_LOCAL_PLAYER;
    ops[n].kind = RSPROT_OP_LOCAL_XZLEVEL;
    ops[n].xz_level.x = (int16_t)local_x;
    ops[n].xz_level.z = (int16_t)local_z;
    ops[n].xz_level.level = (uint8_t)level;
    n++;
    ops[n].kind = RSPROT_OP_COUNT_RESET;
    ops[n++].value = (uint64_t)tracked;
    for( int i = 0; i < tracked; i++ )
    {
        ops[n].kind = RSPROT_OP_ADD_OLD;
        ops[n++].value = (uint64_t)i;
        ops[n++].kind = RSPROT_OP_INFO;
    }
    core_entity_apply_in(core, &host, &in);
    RS_EntityApply_PlayerInfo(&in, ops, n);
    ToriMem_Free(ToriMem_ServerPlayers(), ops);
}

/* What a typed customisation block's lookup reads: this client and the view
 * the packet is for. */
struct CoreNpcTypeLookup
{
    struct ScriptrunCore* core;
    int view;
};

/* The typed customisation blocks' question (GameProtoNpcTypeLengths), from
 * the server's own records, which hold every type: a type it has no record
 * of has no lists, as the reference's default type. */
static int
core_npc_type_lengths(
    void* ctx,
    int old,
    int npc_type,
    int head,
    int* recolours,
    int* retextures)
{
    struct CoreNpcTypeLookup const* lookup = ctx;
    struct ToriRSServerNpcInfo const* record;

    (void)head;
    *recolours = 0;
    *retextures = 0;
    if( npc_type < 0 && old >= 0 )
    {
        npc_type = RS_EntityApply_NpcOldType(lookup->core->world, lookup->core->esync, lookup->view, old);
        if( npc_type < 0 )
            return 0; /* no npc this side has: nothing to read the arrays by */
    }
    record = npc_type >= 0 ? ToriRSServer_NpcInfoRecord(npc_type) : NULL;
    if( record )
    {
        *recolours = record->recolour_count;
        *retextures = record->retexture_count;
    }
    return 1;
}

static void
core_npc_info(
    struct ScriptrunCore* core,
    uint8_t const* data,
    int length)
{
    struct RS_EntityApplyHost host;
    struct RS_EntityApplyIn in;
    /* The npc stream keeps no state across packets. */
    struct EntityInfoReader reader = { 0 };
    RsprotInfoList list;
    int op_count;
    int view = core->active_world;
    struct CoreNpcTypeLookup lookup = { core, view };

    assert(core->rev->npc_info_read);
    reader.npc_read = core->rev->npc_info_read;
    reader.lengths = core_npc_type_lengths;
    reader.lengths_ctx = &lookup;
    EntityInfoScratch_Borrow(&core->info_scratch.npc, &list);
    op_count = EntityInfoScratch_Read(&core->info_scratch.npc, &list, &reader, data, length);
    /* A deck view that is not live has no npcs to describe. */
    if( view > 0 && !core->views[view].live )
    {
        EntityInfoScratch_Release(&core->info_scratch.npc, &list);
        return;
    }
    core_entity_apply_in(core, &host, &in);
    RS_EntityApply_NpcInfo(&in, view, list.ops, op_count);
    EntityInfoScratch_Release(&core->info_scratch.npc, &list);
}

/* ------------------------------------------------------------ zone packets */

static void
core_zone_tile(
    struct ScriptrunCore const* core,
    int pos,
    int* abs_x,
    int* abs_z,
    int* level)
{
    *abs_x = core_cursor_base_x(core) + core->zone_base_x + ((pos >> 4) & 7);
    *abs_z = core_cursor_base_z(core) + core->zone_base_z + (pos & 7);
    *level = core->zone_level;
}

static int
core_zone_header_level(
    struct ScriptrunCore* core,
    int header_level)
{
    int x, z, level;

    if( header_level >= 0 )
        return header_level;
    if( ScriptrunCore_LocalTile(core, &x, &z, &level) )
        return level;
    return 0;
}


/* A zone loc packet's tile in the cursor's view: its scene tile and the
 * CACHE level it means there (zone_loc_tile_at's bridge climb). */
static void
core_zone_loc_tile(
    struct ScriptrunCore const* core,
    struct RS_LocHost const* host,
    int pos,
    int* scene_x,
    int* scene_z,
    int* level)
{
    *scene_x = core->zone_base_x + ((pos >> 4) & 7);
    *scene_z = core->zone_base_z + (pos & 7);
    *level = host->ops->cache_level(host->ctx, core->active_world, *scene_x, *scene_z, core->zone_level);
}

static void
core_zone_sub(
    struct ScriptrunCore* core,
    int name,
    void const* payload)
{
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    struct RS_LocHost const host = ScriptrunTasks_LocHost(core->tasks);
    struct RS_LocChange c;
    int x, z, level;

    switch( name )
    {
    /* The loc kinds are the tasks both clients run (game/rs_loc_tasks.h),
     * on this bot's parallel queue; a change applies in the pump after its
     * packet, a merge at its cycles. */
    case PKT_NAME_LOC_ADD_CHANGE:
    {
        struct PktLocAddChange const* pkt = payload;
        core_zone_loc_tile(core, &host, pkt->pos, &x, &z, &level);
        RS_LocChange_Fill(&c, x, z, level, pkt->loc_id, pkt->info >> 2, pkt->info & 3,
            pkt->op_flags & 0x1f, pkt->ops);
        (void)RS_LocChangeContinuation(&host, core->active_world, &c, NULL, (unsigned)core->tick, 1);
        break;
    }
    case PKT_NAME_LOC_DEL:
    {
        struct PktLocDel const* pkt = payload;
        core_zone_loc_tile(core, &host, pkt->pos, &x, &z, &level);
        RS_LocChange_Fill(&c, x, z, level, -1, pkt->info >> 2, pkt->info & 3, 0x1f, none);
        (void)RS_LocChangeContinuation(&host, core->active_world, &c, NULL, (unsigned)core->tick, 1);
        break;
    }
    case PKT_NAME_LOC_MERGE:
    {
        /* The loc model riding with the player is drawn, not kept. */
        struct PktLocMerge const* pkt = payload;
        core_zone_loc_tile(core, &host, pkt->pos, &x, &z, &level);
        RS_LocMergeContinuation(&host, core->active_world, x, z, level, pkt->info >> 2, pkt->start, pkt->end);
        break;
    }
    case PKT_NAME_SOUND_AREA:
    {
        /* Logged only: a scriptrun plays no sound, but the wire audit needs every
         * area sound the zone sent, out of range or not (RSProx hears sparring
         * gladiators 20 tiles off). */
        struct PktSoundArea const* pkt = payload;
        core_zone_tile(core, pkt->pos, &x, &z, &level);
        if( core_wirelog_file() )
            fprintf(core_wirelog_file(), "%d\tsound_area\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", core->tick, pkt->id,
                    pkt->loops, pkt->delay, pkt->radius, pkt->inner, x, z);
        break;
    }
    case PKT_NAME_MAP_PROJANIM:
    {
        /* Logged only: the projectile is the zone's effect log's
         * (ScriptrunCore_ZoneFamilies). */
        struct PktMapProjAnim const* pkt = payload;
        int dst_x, dst_z;
        core_zone_tile(core, pkt->pos, &x, &z, &level);
        dst_x = pkt->dst_abs ? pkt->dst_abs_x : x + pkt->dx_offset;
        dst_z = pkt->dst_abs ? pkt->dst_abs_z : z + pkt->dz_offset;
        if( core_wirelog_file() )
            fprintf(core_wirelog_file(), "%d\tprojectile\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n",
                    core->tick, pkt->spotanim, x, z, dst_x, dst_z, pkt->target, pkt->src_height,
                    pkt->dst_height, pkt->start_delay, pkt->end_delay, pkt->peak, pkt->arc);
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------ the zone families */

enum
{
    CORE_SCENE_SIZE = 104,
};

/* A ScriptrunZoneAt for a zone at scene tile (`base_x`, `base_z`) of `view`
 * on walked plane `level`. */
static void
core_zone_at_for(
    struct ScriptrunCore const* core,
    int view,
    int base_x,
    int base_z,
    int level,
    struct ScriptrunZoneAt* at)
{
    memset(at, 0, sizeof(*at));
    at->view = view;
    at->base_x = base_x;
    at->base_z = base_z;
    at->level = level;
    at->local_pid = core->esync->local_pid;
    if( view > 0 )
    {
        struct ScriptrunView const* v = &core->views[view];

        at->origin_x = v->base_x;
        at->origin_z = v->base_z;
        at->scene_size = v->size_x > v->size_z ? v->size_x : v->size_z;
        return;
    }
    at->origin_x = core_base_x(core);
    at->origin_z = core_base_z(core);
    at->scene_size = CORE_SCENE_SIZE;
    for( int dx = 0; dx < 8; dx++ )
        for( int dz = 0; dz < 8; dz++ )
            at->loc_climb[dx][dz] =
                (uint8_t)(ScriptrunCore_LocCacheLevel(core, base_x + dx, base_z + dz, level) != level);
}

int
ScriptrunCore_Objs(
    struct ScriptrunCore const* core,
    struct ScriptrunObjRow* out,
    int cap)
{
    int deck_x[SCRIPTRUN_ZONE_VIEWS];
    int deck_z[SCRIPTRUN_ZONE_VIEWS];

    assert(core);
    for( int v = 0; v < SCRIPTRUN_ZONE_VIEWS && v < SCRIPTRUN_VIEWS; v++ )
    {
        deck_x[v] = core->views[v].base_x;
        deck_z[v] = core->views[v].base_z;
    }
    return ScriptrunZone_Objs(&core->zone, deck_x, deck_z, out, cap);
}

int
ScriptrunCore_ObjCount(struct ScriptrunCore const* core)
{
    assert(core);
    return ScriptrunZone_ObjCount(&core->zone);
}

void
ScriptrunCore_ZoneAt(
    struct ScriptrunCore const* core,
    struct ScriptrunZoneAt* out)
{
    assert(core);
    assert(out);
    core_zone_at_for(
        core, core->active_world, core->zone_base_x, core->zone_base_z, core->zone_level, out);
}

/* The local player's plane: a *_SPECIFIC form's (zone_player_level). */
static int
core_player_level(struct ScriptrunCore const* core)
{
    int x, z, level;

    if( ScriptrunCore_LocalTile(core, &x, &z, &level) )
        return level;
    return 0;
}

/* exec_obj_specific: an absolute tile of the root, through the zone OBJ arms
 * with its zone as the base. Outside the scene: refused. */
static void
core_zone_obj_specific(
    struct ScriptrunCore const* core,
    struct ScriptrunZone* zone,
    int name,
    struct PktObjSpecific const* pkt)
{
    union
    {
        struct PktObjAdd add;
        struct PktObjDel del;
        struct PktObjCount count;
        struct PktObjReveal reveal;
    } sub;
    struct ScriptrunZoneAt at;
    int const lx = pkt->x - core_base_x(core);
    int const lz = pkt->z - core_base_z(core);
    int const pos = ((lx & 7) << 4) | (lz & 7);
    int sub_name;

    if( lx < 0 || lz < 0 || lx >= CORE_SCENE_SIZE || lz >= CORE_SCENE_SIZE )
        return;
    memset(&sub, 0, sizeof(sub));
    if( name == PKT_NAME_OBJ_ADD_SPECIFIC )
    {
        sub_name = PKT_NAME_OBJ_ADD;
        sub.add.pos = pos;
        sub.add.obj_id = pkt->obj_id;
        sub.add.count = pkt->count;
    }
    else if( name == PKT_NAME_OBJ_DEL_SPECIFIC )
    {
        sub_name = PKT_NAME_OBJ_DEL;
        sub.del.pos = pos;
        sub.del.obj_id = pkt->obj_id;
    }
    else if( name == PKT_NAME_OBJ_ENABLED_OPS_SPECIFIC )
    {
        sub_name = PKT_NAME_OBJ_REVEAL;
        sub.reveal.pos = pos;
        sub.reveal.obj_id = pkt->obj_id;
        sub.reveal.receiver = -1;
        sub.reveal.has_enabled_ops = 1;
        sub.reveal.enabled_ops = pkt->op_flags;
    }
    else
    {
        assert(name == PKT_NAME_OBJ_COUNT_SPECIFIC);
        sub_name = PKT_NAME_OBJ_COUNT;
        sub.count.pos = pos;
        sub.count.obj_id = pkt->obj_id;
        sub.count.old_count = pkt->old_count;
        sub.count.new_count = pkt->count;
    }
    core_zone_at_for(core, 0, lx & ~7, lz & ~7, pkt->level, &at);
    ScriptrunZone_Apply(zone, &at, core->tick, (int)core->world->cycle, sub_name, &sub);
}

/* A zone LOC_ADD_CHANGE / LOC_DEL's record in a zone that runs no loc tasks
 * (the shadow's), the root's only: what the tasks' place writes
 * (ScriptrunTasks_LocRecord). */
static void
core_zone_loc(
    struct ScriptrunCore const* core,
    struct ScriptrunZone* zone,
    struct ScriptrunZoneAt const* at,
    int name,
    void const* payload)
{
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    struct PktLocAddChange const* add = payload;
    struct PktLocDel const* del = payload;
    int const pos = name == PKT_NAME_LOC_ADD_CHANGE ? add->pos : del->pos;
    int const info = name == PKT_NAME_LOC_ADD_CHANGE ? add->info : del->info;
    int const tx = (pos >> 4) & 7;
    int const tz = pos & 7;
    struct RS_LocChange c;

    assert(name == PKT_NAME_LOC_ADD_CHANGE || name == PKT_NAME_LOC_DEL);
    if( at->view != 0 )
        return;
    if( name == PKT_NAME_LOC_ADD_CHANGE )
        RS_LocChange_Fill(&c, at->base_x + tx, at->base_z + tz, at->level + at->loc_climb[tx][tz],
            add->loc_id, info >> 2, info & 3, add->op_flags & 0x1f, add->ops);
    else
        RS_LocChange_Fill(&c, at->base_x + tx, at->base_z + tz, at->level + at->loc_climb[tx][tz],
            -1, info >> 2, info & 3, 0x1f, none);
    ScriptrunTasks_LocRecord(core, zone, zone->world, 0, &c, -1);
}

/*
 * A rebuild of the root put the map's locs back: every change that stood
 * before it and is still on the scene is a loc change again, on the new scene
 * -- the real client's carry-over (App_WorldViewLoadFinish,
 * World_LocChangesTakeStanding, deob client.method2278). The server does not
 * resend a zone that stayed in view.
 */
static void
core_replace_standing(struct ScriptrunCore* core)
{
    static struct World_LocChange standing[WORLD_LOC_CHANGE_MAX];
    struct RS_LocHost const host = ScriptrunTasks_LocHost(core->tasks);
    int const count =
        World_LocChangesTakeStanding(core->zone.world, standing, WORLD_LOC_CHANGE_MAX);

    for( int i = 0; i < count; i++ )
    {
        struct World_LocChange const* rec = &standing[i];
        struct RS_LocChange c;

        RS_LocChange_Fill(&c, rec->x, rec->z, rec->level, rec->new_type, rec->new_shape,
            rec->new_angle, rec->op_flags, rec->ops);
        (void)RS_LocChangeContinuation(&host, 0, &c, NULL, (unsigned)core->tick, 0);
    }
}

void
ScriptrunCore_ZoneFamilies(
    struct ScriptrunCore const* core,
    struct ScriptrunZone* zone,
    struct RevPacket const* packet,
    int loc_records)
{
    struct ScriptrunZoneAt at;
    int const name = packet->packet_type;
    int const tick = core->tick;
    int const now = (int)core->world->cycle;

    assert(core);
    assert(zone);
    assert(packet);
    if( name == PKT_NAME_REBUILD_NORMAL || name == PKT_NAME_REBUILD_REGION )
    {
        /* The real client skips a REBUILD_NORMAL to the centre it already
         * shows (App_WorldRebuild's checkSame); an instance never is. */
        if( name == PKT_NAME_REBUILD_NORMAL && zone->have_base && zone->base_x == core_base_x(core) &&
            zone->base_z == core_base_z(core) )
            return;
        ScriptrunZone_Rebuild(zone, core_base_x(core), core_base_z(core), CORE_SCENE_SIZE);
        return;
    }
    if( name == PKT_NAME_WORLDENTITY_INFO || name == PKT_NAME_REBUILD_WORLDENTITY )
    {
        /* A deck that went takes its rows; a rebuilt deck is a new world. */
        for( int v = 1; v < SCRIPTRUN_ZONE_VIEWS && v < SCRIPTRUN_VIEWS; v++ )
            if( zone->decks[v] && (!core->views[v].live ||
                                     (name == PKT_NAME_REBUILD_WORLDENTITY && v == core->active_world)) )
                ScriptrunZone_DropView(zone, v);
        return;
    }
    if( name == PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS )
    {
        ScriptrunCore_ZoneAt(core, &at);
        /* The bot's own records were reset with its loc tasks (the packet's
         * switch, RS_LocTasks_ZoneReset). A zone that keeps its records here
         * (`loc_records`, the shadow's) takes the same rule's records half,
         * and records each put-back as the bot's apply does. */
        if( loc_records && at.view == 0 )
        {
            static struct RS_LocChange restores[RS_LOC_ZONE_KEYS];
            int levels[8][8];
            int count;

            for( int dx = 0; dx < 8; dx++ )
                for( int dz = 0; dz < 8; dz++ )
                    levels[dx][dz] = at.level + at.loc_climb[dx][dz];
            count = RS_LocZone_ResetRecords(zone->world, at.base_x, at.base_z, levels, true, restores);
            for( int i = 0; i < count; i++ )
                ScriptrunTasks_LocRecord(core, zone, zone->world, 0, &restores[i], -1);
        }
        ScriptrunZone_Apply(zone, &at, tick, now, name, NULL);
        return;
    }
    if( name == PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED )
    {
        struct PktUpdateZoneEnclosed const* enc = &packet->_update_zone_enclosed;

        ScriptrunCore_ZoneAt(core, &at);
        for( int i = 0; i < enc->count; i++ )
        {
            int const sub = enc->entries[i].name;

            if( sub == PKT_NAME_LOC_ADD_CHANGE || sub == PKT_NAME_LOC_DEL )
            {
                if( loc_records )
                    core_zone_loc(core, zone, &at, sub, &enc->entries[i]._loc_add_change);
            }
            else
                ScriptrunZone_Apply(zone, &at, tick, now, sub, &enc->entries[i]._loc_add_change);
        }
        return;
    }
    if( name == PKT_NAME_LOC_ADD_CHANGE || name == PKT_NAME_LOC_DEL )
    {
        if( !loc_records )
            return;
        ScriptrunCore_ZoneAt(core, &at);
        core_zone_loc(core, zone, &at, name,
            name == PKT_NAME_LOC_DEL ? (void const*)&packet->_loc_del : (void const*)&packet->_loc_add_change);
        return;
    }
    if( name == PKT_NAME_OBJ_ADD || name == PKT_NAME_OBJ_DEL || name == PKT_NAME_OBJ_COUNT ||
        name == PKT_NAME_OBJ_REVEAL || name == PKT_NAME_MAP_ANIM || name == PKT_NAME_MAP_PROJANIM ||
        name == PKT_NAME_SCRIPTEDPROJ_ADD || name == PKT_NAME_LOC_ANIM )
    {
        void const* payload = &packet->_obj_add;

        if( name == PKT_NAME_OBJ_DEL )
            payload = &packet->_obj_del;
        else if( name == PKT_NAME_OBJ_COUNT )
            payload = &packet->_obj_count;
        else if( name == PKT_NAME_OBJ_REVEAL )
            payload = &packet->_obj_reveal;
        else if( name == PKT_NAME_MAP_ANIM )
            payload = &packet->_map_anim;
        else if( name == PKT_NAME_MAP_PROJANIM )
            payload = &packet->_map_projanim;
        else if( name == PKT_NAME_SCRIPTEDPROJ_ADD )
            payload = &packet->_scriptedproj_add;
        else if( name == PKT_NAME_LOC_ANIM )
            payload = &packet->_loc_anim;
        ScriptrunCore_ZoneAt(core, &at);
        ScriptrunZone_Apply(zone, &at, tick, now, name, payload);
        return;
    }
    if( name == PKT_NAME_MAP_ANIM_SPECIFIC || name == PKT_NAME_LOC_ANIM_SPECIFIC )
    {
        /* exec_map_anim_specific / exec_loc_anim_specific: a build-area tile
         * of the cursor's view on the player's plane, through the MAP_ANIM /
         * LOC_ANIM arm with its zone as the base. */
        union
        {
            struct PktMapAnim map;
            struct PktLocAnim loc;
        } sub;
        int x, z;

        memset(&sub, 0, sizeof(sub));
        if( name == PKT_NAME_MAP_ANIM_SPECIFIC )
        {
            struct PktMapAnimSpecific const* pkt = &packet->_map_anim_specific;

            x = pkt->x;
            z = pkt->z;
            sub.map.pos = ((x & 7) << 4) | (z & 7);
            sub.map.id = pkt->id;
            sub.map.height = pkt->height;
            sub.map.delay = pkt->delay;
        }
        else
        {
            struct PktLocAnimSpecific const* pkt = &packet->_loc_anim_specific;

            x = pkt->x;
            z = pkt->z;
            sub.loc.pos = ((x & 7) << 4) | (z & 7);
            sub.loc.info = pkt->info;
            sub.loc.seq_id = pkt->seq_id;
        }
        core_zone_at_for(core, core->active_world, x & ~7, z & ~7, core_player_level(core), &at);
        ScriptrunZone_Apply(zone, &at, tick, now,
            name == PKT_NAME_MAP_ANIM_SPECIFIC ? PKT_NAME_MAP_ANIM : PKT_NAME_LOC_ANIM, &sub);
        return;
    }
    if( name == PKT_NAME_PROJANIM_SPECIFIC )
    {
        /* exec_projanim_specific: both ends absolute, the root's scene; the
         * source's zone is the base. */
        struct PktProjAnimSpecific const* pkt = &packet->_projanim_specific;
        struct PktMapProjAnim sub;
        int const lx = pkt->x - core_base_x(core);
        int const lz = pkt->z - core_base_z(core);

        if( pkt->spotanim == 65535 || lx < 0 || lz < 0 || lx >= CORE_SCENE_SIZE ||
            lz >= CORE_SCENE_SIZE )
            return;
        memset(&sub, 0, sizeof(sub));
        sub.pos = ((lx & 7) << 4) | (lz & 7);
        sub.target = pkt->target;
        sub.source = pkt->source;
        sub.spotanim = pkt->spotanim;
        sub.src_height = pkt->src_height;
        sub.dst_height = pkt->dst_height;
        sub.start_delay = pkt->start_delay;
        sub.end_delay = pkt->end_delay;
        sub.peak = pkt->peak;
        sub.arc = pkt->arc;
        sub.dst_abs = 1;
        sub.dst_abs_level = pkt->dst_level;
        sub.dst_abs_x = pkt->dst_x;
        sub.dst_abs_z = pkt->dst_z;
        core_zone_at_for(core, 0, lx & ~7, lz & ~7, pkt->level, &at);
        ScriptrunZone_Apply(zone, &at, tick, now, PKT_NAME_MAP_PROJANIM, &sub);
        return;
    }
    if( name == PKT_NAME_OBJ_ADD_SPECIFIC || name == PKT_NAME_OBJ_DEL_SPECIFIC ||
        name == PKT_NAME_OBJ_COUNT_SPECIFIC || name == PKT_NAME_OBJ_ENABLED_OPS_SPECIFIC )
        core_zone_obj_specific(core, zone, name, &packet->_obj_specific);
}

/* ------------------------------------------------------- world entities */

/* The live slot the server knows as `wire_id` (-1 is the root, slot 0), or
 * -1: WorldviewRegistry_SlotForWire's answer, over this core's views. */
static int
core_view_for_wire(
    struct ScriptrunCore const* core,
    int wire_id)
{
    if( wire_id == -1 )
        return 0;
    for( int id = 1; id < SCRIPTRUN_VIEWS; id++ )
        if( core->views[id].live && core->views[id].wire_id == wire_id )
            return id;
    return -1;
}

/* SET_ACTIVE_WORLD: wire data, so a dead view is refused (the client logs and
 * keeps its cursor), never asserted. */
static void
core_set_active_world(
    struct ScriptrunCore* core,
    struct PktSetActiveWorld const* pkt)
{
    int slot = core_view_for_wire(core, pkt->world_id);

    if( slot < 0 )
    {
        core->wev_refused++;
        return;
    }
    core->active_world = slot;
    core->active_world_level = pkt->level < 0 ? 0 : (pkt->level > 3 ? 3 : pkt->level);
    if( slot > 0 )
        core->views[slot].level = core->active_world_level;
}

static void
core_view_despawn(
    struct ScriptrunCore* core,
    int id)
{
    int kept = 0;

    assert(id > 0 && id < SCRIPTRUN_VIEWS);
    ScriptrunCore_DropViewLocs(core, id);
    ScriptrunTasks_SceneBuilt(core->tasks, id);
    RS_EntitySync_ClearViewNpcs(core->esync, core->world, id);
    memset(&core->views[id], 0, sizeof(core->views[id]));
    for( int i = 0; i < core->view_list_count; i++ )
        if( core->view_list[i] != id )
            core->view_list[kept++] = core->view_list[i];
    core->view_list_count = kept;
    if( core->local_view == id )
        core->local_view = 0;
}

/* WORLDENTITY_INFO, as exec_worldentity_info applies it: records address the
 * view list positionally, a short count despawns the tail, despawns are
 * collected before they are swept, then the spawn trailer. The transform kept
 * is the newest target (a move is a delta off the last one). */
static void
core_worldentity_info(
    struct ScriptrunCore* core,
    struct PktWorldEntityInfo const* pkt)
{
    int despawn[SCRIPTRUN_VIEWS];
    int despawn_count = 0;

    /* Only the root carries an entity list in this engine (no boat inside a
     * boat); one aimed at a deck, or longer than the list, is the server and
     * this client disagreeing -- refused like the client's count check. */
    if( core->active_world != 0 || pkt->count > core->view_list_count )
    {
        core->wev_refused++;
        return;
    }
    for( int i = pkt->count; i < core->view_list_count; i++ )
        despawn[despawn_count++] = core->view_list[i];
    for( int i = 0; i < pkt->count; i++ )
    {
        struct PktWevUpdate const* up = &pkt->updates[i];
        struct ScriptrunView* v = &core->views[core->view_list[i]];

        if( up->op == PKT_WEV_OP_DESPAWN )
        {
            despawn[despawn_count++] = core->view_list[i];
            continue;
        }
        if( up->op == PKT_WEV_OP_ENQUEUE || up->op == PKT_WEV_OP_SNAP )
        {
            v->fine_x += up->dx;
            v->fine_z += up->dz;
            v->angle = (v->angle + up->dangle) & 0x7ff;
        }
        if( up->has_op_mask )
            v->op_mask = up->op_mask;
    }
    for( int i = 0; i < despawn_count; i++ )
        core_view_despawn(core, despawn[i]);
    for( int i = 0; i < pkt->spawn_count; i++ )
    {
        struct PktWevSpawn const* sp = &pkt->spawns[i];
        struct ScriptrunView* v;
        int slot;

        if( sp->id == -1 || sp->size_x_tiles <= 0 || sp->size_z_tiles <= 0 )
        {
            core->wev_refused++;
            continue;
        }
        slot = core_view_for_wire(core, sp->id);
        if( slot > 0 )
            core_view_despawn(core, slot);
        slot = 1;
        while( slot < SCRIPTRUN_VIEWS && core->views[slot].live )
            slot++;
        if( slot == SCRIPTRUN_VIEWS )
        {
            core->wev_refused++;
            continue;
        }
        v = &core->views[slot];
        v->live = 1;
        v->wire_id = sp->id;
        v->config_id = sp->config_id;
        v->size_x = sp->size_x_tiles;
        v->size_z = sp->size_z_tiles;
        v->priority_group = sp->priority_group;
        /* Fine units from the build area's origin on the wire (deob class467
         * keeps them scene-local); kept absolute here, as the client's Wev
         * transform is (rs_gameproto_exec.c exec_worldentity_info). */
        v->fine_x = core_base_x(core) * 128 + sp->x;
        v->fine_z = core_base_z(core) * 128 + sp->z;
        v->angle = sp->angle & 0x7ff;
        v->op_mask = sp->has_op_mask ? sp->op_mask : PKT_WEV_OP_MASK_ALL;
        core->view_list[core->view_list_count++] = slot;
    }
}

/* REBUILD_WORLDENTITY: the cursor's deck map. Its base is the staging square
 * every deck tile, rider and deck zone header is relative to; its grid's
 * extent is the view's spawn-time size (PktRebuildWev_DecodeZones). */
static void
core_rebuild_worldentity(
    struct ScriptrunCore* core,
    struct PktRebuildWev const* pkt)
{
    int32_t* zones;
    struct ScriptrunView* v;
    int id = core->active_world;

    if( id <= 0 || !core->views[id].live )
    {
        core->wev_refused++;
        return;
    }
    v = &core->views[id];
    zones = ToriMem_Calloc(ToriMem_ServerPlayers(), PKT_MAP_REBUILD_ZONES, sizeof(*zones));
    assert(zones);
    if( !PktRebuildWev_DecodeZones(pkt, v->size_x / 8, v->size_z / 8, zones) )
    {
        core->wev_refused++;
        ToriMem_Free(ToriMem_ServerPlayers(), zones);
        return;
    }
    ScriptrunCore_DropViewLocs(core, id);
    v->base_x = pkt->base_x;
    v->base_z = pkt->base_z;
    ScriptrunCore_LoadViewLocs(core, id, zones, v->size_x / 8, v->size_z / 8);
    ScriptrunTasks_SceneBuilt(core->tasks, id);
    ToriMem_Free(ToriMem_ServerPlayers(), zones);
}

static void
core_rebuild(
    struct ScriptrunCore* core,
    int zone_x,
    int zone_z)
{
    if( core->have_scene && (zone_x != core->rebuild_zone_x || zone_z != core->rebuild_zone_z) )
    {
        /* App_WorldRebuildShift: entities keep their world tile. The delta is
         * the NEW base minus the old, as task_gameproto_exec.c passes it;
         * World_ShiftEntities subtracts it. The reverse sign moved every kept
         * entity twice the rebuild's distance the wrong way: the Maiden, kept
         * across the walkway entry's 6424 -> 6384 re-centre, landed 40 tiles
         * west of the scene and her room's bots never saw her again. */
        int dx = (zone_x - core->rebuild_zone_x) * 8;
        int dz = (zone_z - core->rebuild_zone_z) * 8;
        World_ShiftEntities(core->world, dx, dz);
    }
    core->rebuild_zone_x = zone_x;
    core->rebuild_zone_z = zone_z;
    core->have_scene = 1;
    core->world->_base_tile_x = core_base_x(core);
    core->world->_base_tile_z = core_base_z(core);
    core->world->load_complete = true;
    ScriptrunTasks_SceneBuilt(core->tasks, 0);
}

static void
core_packet(
    struct ScriptrunCore* core,
    int wire,
    int pkt_name,
    const uint8_t* payload,
    int len);

/* TORIRS_SCRIPTRUN_WIRELOG=<file>: one line per decoded packet of the kinds a
 * content audit diffs against an RSProx transcript and the tick log does not
 * carry (interfaces, clientscripts, messages, vars, camera, minimap, synths,
 * music), as `<tick>\t<kind>\t<fields>`. Component ids print as group:child,
 * vars by number: tools/rsprox/wirelog_tells.py names them. */
static FILE*
core_wirelog_file(void)
{
    static int opened = 0;
    static FILE* f = NULL;

    if( !opened )
    {
        char const* path = getenv("TORIRS_SCRIPTRUN_WIRELOG");
        opened = 1;
        if( path && *path )
        {
            f = fopen(path, "w");
            assert(f);
        }
    }
    return f;
}

/* RSProt's name for a decoded packet kind at the bot's revision, for the
 * wirelog: the wire says which prot carries it. */
static char const*
core_pkt_name(int pkt_name)
{
    const struct ToriRSServerWire* wire = g_core_wire;
    int const opcode = wire ? wire->opcode(pkt_name) : -1;
    char const* prot = opcode >= 0 && wire->prot_name ? wire->prot_name(opcode) : NULL;

    return prot ? prot : "?";
}

/* Every packet the bot receives, named, whether or not it is decoded or acted
 * on: a wire audit that compares only the kinds someone thought to log cannot
 * see a kind one side sends and the other never does. */
static void
core_wirelog_every(
    struct ScriptrunCore* core,
    int pkt_name,
    int len)
{
    FILE* f = core_wirelog_file();

    if( f )
        fprintf(f, "%d\tpkt\t%s\t%d\n", core->tick, core_pkt_name(pkt_name), len);
}

static void
core_wirelog(
    struct ScriptrunCore* core,
    int pkt_name,
    struct RevPacket const* p)
{
    FILE* f = core_wirelog_file();
    int t = core->tick;

    if( !f )
        return;
#define COMP(uid) ((unsigned)(uid) >> 16), ((unsigned)(uid)&0xffffu)
    switch( pkt_name )
    {
    case PKT_NAME_IF_OPENSUB:
        fprintf(f, "%d\tif_opensub\t%u:%u\t%d\t%d\n", t, COMP(p->_if_opensub.target_uid),
                p->_if_opensub.interface_id, p->_if_opensub.type);
        break;
    case PKT_NAME_IF_CLOSESUB:
        fprintf(f, "%d\tif_closesub\t%u:%u\n", t, COMP(p->_if_closesub.target_uid));
        break;
    case PKT_NAME_IF_SETTEXT:
        fprintf(f, "%d\tif_settext\t%u:%u\t%s\n", t, COMP(p->_if_settext.component_id),
                p->_if_settext.text ? p->_if_settext.text : "");
        break;
    case PKT_NAME_IF_SETEVENTS:
        fprintf(f, "%d\tif_setevents\t%u:%u\t%d\t%d\t%d\n", t, COMP(p->_if_setevents.component_id),
                p->_if_setevents.from, p->_if_setevents.to, p->_if_setevents.events);
        break;
    case PKT_NAME_IF_SETHIDE:
        fprintf(f, "%d\tif_sethide\t%u:%u\t%d\n", t, COMP(p->_if_sethide.component_id), p->_if_sethide.hide);
        break;
    case PKT_NAME_IF_SETCOLOUR:
        fprintf(f, "%d\tif_setcolour\t%u:%u\t%d\n", t, COMP(p->_if_setcolour.component_id),
                p->_if_setcolour.colour);
        break;
    case PKT_NAME_IF_SETOBJECT:
        fprintf(f, "%d\tif_setobject\t%u:%u\t%d\t%d\n", t, COMP(p->_if_setobject.component_id),
                p->_if_setobject.obj_id, p->_if_setobject.zoom);
        break;
    case PKT_NAME_IF_SETMODEL:
        fprintf(f, "%d\tif_setmodel\t%u:%u\t%d\n", t, COMP(p->_if_setmodel.component_id),
                p->_if_setmodel.model_id);
        break;
    case PKT_NAME_IF_SETPOSITION:
        fprintf(f, "%d\tif_setposition\t%u:%u\t%d\t%d\n", t, COMP(p->_if_setposition.component_id),
                p->_if_setposition.x, p->_if_setposition.z);
        break;
    case PKT_NAME_UPDATE_STAT:
        fprintf(f, "%d\tupdate_stat\t%d\t%d\t%d\n", t, p->_update_stat.stat, p->_update_stat.level,
                p->_update_stat.xp);
        break;
    case PKT_NAME_HINT_ARROW:
        fprintf(f, "%d\thint_arrow\t%d\t%d\t%d\t%d\n", t, p->_hint_arrow.type, p->_hint_arrow.id,
                p->_hint_arrow.z, p->_hint_arrow.height);
        break;
    case PKT_NAME_MIDI_JINGLE:
        fprintf(f, "%d\tmidi_jingle\t%d\t%d\n", t, p->_midi_jingle.id, p->_midi_jingle.delay);
        break;
    case PKT_NAME_UPDATE_INV_FULL:
        fprintf(f, "%d\tupdate_inv_full\t%u:%u\t%d\t%d", t, COMP(p->_update_inv_full.component_id),
                p->_update_inv_full.inv_id, p->_update_inv_full.size);
        for( int i = 0; i < p->_update_inv_full.size && p->_update_inv_full.obj_ids; i++ )
            if( p->_update_inv_full.obj_ids[i] > 0 )
                fprintf(f, "\t%d:%dx%d", i, p->_update_inv_full.obj_ids[i] - 1,
                        p->_update_inv_full.obj_counts ? p->_update_inv_full.obj_counts[i] : 0);
        fputc('\n', f);
        break;
    case PKT_NAME_UPDATE_INV_PARTIAL:
        fprintf(f, "%d\tupdate_inv_partial\t%u:%u\t%d", t, COMP(p->_update_inv_partial.component_id),
                p->_update_inv_partial.inv_id);
        for( int i = 0; i < p->_update_inv_partial.count && p->_update_inv_partial.entries; i++ )
            fprintf(f, "\t%d:%dx%d", p->_update_inv_partial.entries[i].slot,
                    p->_update_inv_partial.entries[i].obj_id - 1, p->_update_inv_partial.entries[i].count);
        fputc('\n', f);
        break;
    case PKT_NAME_IF_SETANIM:
        fprintf(f, "%d\tif_setanim\t%u:%u\t%d\n", t, COMP(p->_if_setanim.component_id), p->_if_setanim.anim_id);
        break;
    case PKT_NAME_IF_SETNPCHEAD:
        fprintf(f, "%d\tif_setnpchead\t%u:%u\t%d\n", t, COMP(p->_if_setnpchead.component_id),
                p->_if_setnpchead.npc_id);
        break;
    case PKT_NAME_IF_SETPLAYERHEAD:
        fprintf(f, "%d\tif_setplayerhead\t%u:%u\n", t, COMP(p->_if_setplayerhead.component_id));
        break;
    case PKT_NAME_RUNCLIENTSCRIPT:
        if( p->_runclientscript )
        {
            struct PktRunClientScript const* rcs = p->_runclientscript;
            fprintf(f, "%d\trunclientscript\t%d\t", t, rcs->script_id);
            for( int a = 0; a < rcs->argc && a < PKT_RUNCLIENTSCRIPT_ARG_MAX; a++ )
            {
                if( (rcs->str_mask >> a) & 1u )
                    fprintf(f, "%s\"%s\"", a ? "," : "", pkt_runclientscript_str(rcs, a));
                else
                    fprintf(f, "%s%d", a ? "," : "", rcs->intv[a]);
            }
            fputc('\n', f);
        }
        break;
    case PKT_NAME_MESSAGE_GAME:
        fprintf(f, "%d\tmessage_game\t%d\t%s\n", t, p->_message_game.type,
                p->_message_game.text ? p->_message_game.text : "");
        break;
    case PKT_NAME_VARP_SMALL:
        fprintf(f, "%d\tvarp\t%d\t%d\n", t, p->_varp_small.variable, p->_varp_small.value);
        break;
    case PKT_NAME_VARP_LARGE:
        fprintf(f, "%d\tvarp\t%d\t%d\n", t, p->_varp_large.variable, p->_varp_large.value);
        break;
    case PKT_NAME_VARP_LONG:
        fprintf(f, "%d\tvarp_long\t%d\t%lld\n", t, p->_varp_long.variable,
                (long long)p->_varp_long.value);
        break;
    case PKT_NAME_MINIMAP_TOGGLE:
        fprintf(f, "%d\tminimap_toggle\t%d\n", t, p->_minimap_toggle.state);
        break;
    case PKT_NAME_CAM_UNLOCK:
        fprintf(f, "%d\tcam_unlock\t%d\n", t, p->_cam_unlock.unlock);
        break;
    case PKT_NAME_HIDENPCOPS:
    case PKT_NAME_HIDELOCOPS:
    case PKT_NAME_HIDEOBJOPS:
        fprintf(f, "%d\t%s\t%d\n", t,
                pkt_name == PKT_NAME_HIDENPCOPS   ? "hidenpcops"
                : pkt_name == PKT_NAME_HIDELOCOPS ? "hidelocops"
                                                  : "hideobjops",
                p->_hide_ops.hidden);
        break;
    case PKT_NAME_SYNTH_SOUND:
        fprintf(f, "%d\tsynth_sound\t%d\t%d\t%d\n", t, p->_synth_sound.id, p->_synth_sound.loops,
                p->_synth_sound.delay);
        break;
    case PKT_NAME_MIDI_SONG:
        fprintf(f, "%d\tmidi_song\t%d\n", t, p->_midi_song.id);
        break;
    case PKT_NAME_MIDI_SONG_WITHSECONDARY:
        fprintf(f, "%d\tmidi_song_withsecondary\t%d\t%d\n", t, p->_midi_song_with_secondary.primary_id,
                p->_midi_song_with_secondary.secondary_id);
        break;
    case PKT_NAME_CAM_RESET:
        fprintf(f, "%d\tcam_reset\n", t);
        break;
    case PKT_NAME_CAM_SMOOTHRESET:
        fprintf(f, "%d\tcam_smoothreset\t%d\t%d\t%d\t%d\n", t, p->_cam_smoothreset.move_constant_speed,
                p->_cam_smoothreset.move_proportional_speed, p->_cam_smoothreset.look_constant_speed,
                p->_cam_smoothreset.look_proportional_speed);
        break;
    case PKT_NAME_CAM_SHAKE:
        fprintf(f, "%d\tcam_shake\t%d\t%d\t%d\t%d\n", t, p->_cam_shake.axis, p->_cam_shake.amplitude,
                p->_cam_shake.frequency, p->_cam_shake.speed);
        break;
    case PKT_NAME_CAM_MOVETO:
        fprintf(f, "%d\tcam_moveto\t%d\t%d\t%d\t%d\t%d\t%d\n", t, p->_cam_moveto.local_x, p->_cam_moveto.local_z,
                p->_cam_moveto.height, p->_cam_moveto.rate, p->_cam_moveto.rate2, p->_cam_moveto.absolute);
        break;
    case PKT_NAME_CAM_LOOKAT:
        fprintf(f, "%d\tcam_lookat\t%d\t%d\t%d\t%d\t%d\t%d\n", t, p->_cam_lookat.local_x, p->_cam_lookat.local_z,
                p->_cam_lookat.height, p->_cam_lookat.rate, p->_cam_lookat.rate2, p->_cam_lookat.absolute);
        break;
    case PKT_NAME_CAM_MOVETO_CYCLES:
        fprintf(f, "%d\tcam_moveto_cycles\t%d\t%d\t%d\t%d\t%d\t%d\n", t, p->_cam_moveto_cycles.x,
                p->_cam_moveto_cycles.z, p->_cam_moveto_cycles.height, p->_cam_moveto_cycles.cycles,
                p->_cam_moveto_cycles.ignore_terrain, p->_cam_moveto_cycles.easing);
        break;
    case PKT_NAME_CAM_MOVETO_ARC:
        fprintf(f, "%d\tcam_moveto_arc\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", t, p->_cam_moveto_arc.x,
                p->_cam_moveto_arc.z, p->_cam_moveto_arc.via_x, p->_cam_moveto_arc.via_z,
                p->_cam_moveto_arc.height, p->_cam_moveto_arc.cycles, p->_cam_moveto_arc.ignore_terrain,
                p->_cam_moveto_arc.easing);
        break;
    case PKT_NAME_CAM_ROTATETO_COORDINATE:
        fprintf(f, "%d\tcam_rotateto_coordinate\t%d\t%d\t%d\t%d\t%d\n", t, p->_cam_rotateto_coordinate.x,
                p->_cam_rotateto_coordinate.z, p->_cam_rotateto_coordinate.height,
                p->_cam_rotateto_coordinate.cycles, p->_cam_rotateto_coordinate.easing);
        break;
    default:
        break;
    }
#undef COMP
    fflush(f);
}

void
ScriptrunCore_Packet(
    struct ScriptrunCore* core,
    int wire,
    const uint8_t* payload,
    int len)
{
    /* TORIRS_SCRIPTRUN_CAPTURE: what the sink handed over, as a recording. */
    static struct NetCapture capture;

    assert(core);
    assert(wire >= 0);
    assert(len >= 0);
    net_capture_server(&capture, "TORIRS_SCRIPTRUN_CAPTURE", core->rev, wire, payload, len);
    core->packets++;
    if( core->player_decoder_state )
        core->rev->player_info_state_load(core->player_decoder_state);
    core_packet(core, wire, core->rev->packetin_code(wire), payload, len);
    if( core->player_decoder_state )
        core->rev->player_info_state_save(core->player_decoder_state);
}

void
ScriptrunCore_Control(
    struct ScriptrunCore* core,
    int type,
    const uint8_t* payload,
    int len)
{
    struct TorirsControlFrame frame;
    FILE* f = core_wirelog_file();
    int index = -1;
    int count = 0;
    int decoded;

    assert(core);
    assert(len >= 0);
    if( f )
        fprintf(f, "%d\tctl\t%s\t%d\n", core->tick, torirs_control_type_name(type), len);
    if( type != TORIRS_CONTROL_CACHE_INVALIDATE )
        return;
    frame.type = type;
    frame.length = len;
    frame.payload = (uint8_t*)payload;
    /* The server wrote it, so it decodes. The call is OUTSIDE the assert: it
     * was the assert's expression, so NDEBUG -- every release build -- never
     * decoded the frame, and the test below read an uninitialised index and
     * count. */
    decoded = torirs_control_invalidate_decode(&frame, &index, &count);
    assert(decoded);
    (void)decoded;
    /* The live reload rewrote these archives. The bot's loc configs are
     * decoded from the server's own records (ToriRSServer_SceneLocConfigDecode),
     * which the reload has already replaced; the config group 2/6 row is the
     * bot's cue to drop its decodes, as the client drops its loctypes. Its npc
     * and obj rows read the server's tables at every lookup. */
    if( index != 2 )
        return;
    for( int i = 0; i < count; i++ )
    {
        if( torirs_control_invalidate_archive(&frame, i) != RSCACHE_DAT2_CONFIG_KIND_LOCS )
            continue;
        fprintf(stderr, "scriptrun: cache invalidate: %d loc config(s) dropped\n",
                ScriptrunCore_LocConfigsInvalidate());
    }
}

/* The packets the bot takes from the packet model: every one it applies,
 * except UPDATE_UID192, which writes the process's login state
 * (net/login/login_osrs.c), the server's here, shared by every bot. The
 * per-player entity setters (ANIM_SPECIFIC, NPC_ANIM_SPECIFIC, the two
 * SPOTANIM_SPECIFICs, NPC_HEADICON_SPECIFIC) apply to this core's World, which
 * the bot's entity stream fills by the shared rules (game/rs_entity_apply.c);
 * the headicon's first write reads the type through core_npc_head_icon. */
static int
core_model_feeds(int pkt_name)
{
    return pkt_name != PKT_NAME_UPDATE_UID192;
}

/* The npc type's own head icons, every slot, for NPC_HEADICON_SPECIFIC's
 * first write (RS_ServerState.npc_head_icon): the server's record of them. */
static int
core_npc_head_icon(
    void* ctx,
    int npc_id,
    int* out_group,
    int* out_index)
{
    const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfoRecord(npc_id);

    (void)ctx;
    assert(out_group);
    assert(out_index);
    if( !info )
        return 0;
    _Static_assert(TORIRSSERVER_NPC_HEADICON_SLOTS == WORLD_NPC_HEADICON_SLOTS, "one slot count");
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        out_group[i] = info->head_icon_group[i];
        out_index[i] = info->head_icon_index[i];
    }
    return 1;
}

/* `group` leaves the slot it was mounted in for `incoming_group` (0: a close),
 * by the packet model's rule; when that unloads it (another group takes the
 * slot), the models its components were told to show go with it, as the real
 * client's close-serial expiry drops them (app_if_forget_closed). */
static void
core_slot_group_leaves(
    struct ScriptrunCore* core,
    int group,
    int incoming_group)
{
    int i = 0;

    if( !RS_ServerState_SlotGroupLeaves(&core->model.state, group, incoming_group) )
        return;
    while( i < core->if_models.head_count )
    {
        if( ((core->if_models.heads[i].com_id >> 16) & 0xffff) == group )
            UIIfModels_RemoveHeadAt(&core->if_models, i);
        else
            i++;
    }
}

/* IF_SETNPCHEAD_ACTIVE: the head of the npc in server slot `slot`, as the
 * real client resolves it (App_SetInterfaceNpcHeadActive): a chathead
 * customisation that mirrors shows the local player, anything else the npc's
 * type. An npc this bot does not track sets nothing, as the client's lookup
 * misses. */
static void
core_set_npc_head_active(
    struct ScriptrunCore* core,
    int component,
    int slot)
{
    struct WorldEntity_NPC const* npc;
    int idx;

    if( !RS_EntitySync_FindNpc(core->esync, slot, &idx, NULL) )
        return;
    npc = World_EntityPoolGet(&core->world->entities.npc, idx);
    assert(npc);
    if( World_NpcHeadCustom(core->world, npc)->active && World_NpcHeadCustom(core->world, npc)->mirror )
        (void)UIIfModels_SetHead(&core->if_models, component, UI_IFHEAD_PLAYER, -1, 0, 0);
    else
        (void)UIIfModels_SetHead(&core->if_models, component, UI_IFHEAD_NPC, npc->npc_id, 0, 0);
}

/* The bot's mount under `target_uid`, or -1. */
static int
core_mount_index(
    struct ScriptrunCore const* core,
    int target_uid)
{
    for( int i = 0; i < core->mount_count; i++ )
        if( core->mounts[i].target_uid == target_uid )
            return i;
    return -1;
}

/* IF_OPENSUB's mount: the group leaving the slot loses its armed events, even
 * when the same group goes straight back in, and its texts, hides, colours
 * and models when another group takes the slot (the real client's
 * app_close_slot). */
static void
core_open_sub(
    struct ScriptrunCore* core,
    int target,
    int group,
    int type)
{
    int i = core_mount_index(core, target);

    if( i >= 0 && core->mounts[i].interface_id > 0 )
        core_slot_group_leaves(core, core->mounts[i].interface_id, group);
    if( i < 0 && core->mount_count < SCRIPTRUN_MOUNTS )
        i = core->mount_count++;
    if( i >= 0 )
    {
        core->mounts[i].target_uid = target;
        core->mounts[i].interface_id = group;
        core->mounts[i].type = type;
    }
    /* The client raises sub_opened on the packet and sub_mounted once the
     * group is loaded; the bot's group is loaded the moment it is named. */
    ScriptrunCore_Event(core, SCRIPTRUN_EV_SUB_OPENED, target, group, type, 0);
    ScriptrunCore_Event(core, SCRIPTRUN_EV_SUB_MOUNTED, target, group, type, 0);
}

/* IF_CLOSESUB's close of the slot `target` (nothing when it holds nothing). */
static void
core_close_sub(
    struct ScriptrunCore* core,
    int target)
{
    int const i = core_mount_index(core, target);

    if( i < 0 )
        return;
    ScriptrunCore_Event(core, SCRIPTRUN_EV_SUB_CLOSED, target, core->mounts[i].interface_id, 0, 0);
    if( core->mounts[i].interface_id > 0 )
        core_slot_group_leaves(core, core->mounts[i].interface_id, 0);
    core->mounts[i] = core->mounts[--core->mount_count];
}

/* What was kept in `group`'s own slots comes back with it, each after the
 * group it lives in (the real client's app_reopen_detached_under). */
static void
core_reopen_kept_under(
    struct ScriptrunCore* core,
    int group)
{
    int i = 0;

    while( i < UITreeKeptMounts_Count(&core->kept_mounts) )
    {
        struct UITreeInterfaceParent const inner = *UITreeKeptMounts_At(&core->kept_mounts, i);

        if( ((inner.container_uid >> 16) & 0xffff) != group )
        {
            i++;
            continue;
        }
        (void)UITreeKeptMounts_Take(&core->kept_mounts, inner.container_uid);
        core_open_sub(core, inner.container_uid, inner.group_id, inner.type);
        core_reopen_kept_under(core, inner.group_id);
        i = 0;
    }
}

/* IF_OPENTOP: the old top's mounts are kept, not closed (the reference keeps
 * its InterfaceParent table, App_RootMountsDetach), for the IF_MOVESUBs that
 * relink them into the new top; what was kept in the new top's own slots
 * comes back with it. */
static void
core_open_top(
    struct ScriptrunCore* core,
    int top)
{
    struct UITreeInterfaceParent live[UITREE_INTERFACE_PARENT_MAX];
    struct UITreeInterfaceParent forgotten[UITREE_INTERFACE_PARENT_MAX];
    int live_count = 0;
    int forgotten_count;

    /* The kept table holds what the real client's tree can (its interface
     * parents); a mount past that is forgotten, as a full table forgets. */
    for( int i = 0; i < core->mount_count; i++ )
    {
        if( live_count == UITREE_INTERFACE_PARENT_MAX )
        {
            fprintf(stderr, "scriptrun: if-opentop: kept mount table full; iface=%d at 0x%08x is forgotten\n",
                    core->mounts[i].interface_id, (unsigned)core->mounts[i].target_uid);
            continue;
        }
        live[live_count].container_uid = core->mounts[i].target_uid;
        live[live_count].group_id = core->mounts[i].interface_id;
        live[live_count].type = core->mounts[i].type;
        live_count++;
    }
    forgotten_count = UITreeKeptMounts_Detach(&core->kept_mounts, live, live_count, forgotten);
    for( int i = 0; i < forgotten_count; i++ )
        fprintf(stderr, "scriptrun: if-opentop: kept mount table full; iface=%d at 0x%08x is forgotten\n",
                forgotten[i].group_id, (unsigned)forgotten[i].container_uid);
    core->mount_count = 0;
    core->toplevel = top;
    core_reopen_kept_under(core, top);
}

/*
 * IF_MOVESUB (class415.method9481), as the real client applies it
 * (App_MoveSubInterface): close what the destination holds, unloading it
 * unless it is the moved group, and relink the source's group there with its
 * arming, its stores and the subs open inside it; the group is not unloaded.
 * A source this top does not hold is a sub of the top an IF_OPENTOP replaced
 * (reopened at the destination with what was open inside it) or an empty
 * slot, whose move still closes what it lands on.
 */
static void
core_move_sub(
    struct ScriptrunCore* core,
    int source,
    int dest)
{
    int const s = core_mount_index(core, source);
    int d;
    int group;
    int type;

    if( s < 0 )
    {
        struct UITreeInterfaceParent const kept = UITreeKeptMounts_Take(&core->kept_mounts, source);

        d = core_mount_index(core, dest);
        if( kept.group_id > 0 )
        {
            core_open_sub(core, dest, kept.group_id, kept.type);
            core_reopen_kept_under(core, kept.group_id);
        }
        else if( d >= 0 )
            core_close_sub(core, dest);
        return;
    }
    group = core->mounts[s].interface_id;
    type = core->mounts[s].type;
    d = core_mount_index(core, dest);
    if( d >= 0 && d != s )
    {
        if( core->mounts[d].interface_id > 0 )
            core_slot_group_leaves(core, core->mounts[d].interface_id, group);
        core->mounts[d] = core->mounts[--core->mount_count];
    }
    ScriptrunCore_Event(core, SCRIPTRUN_EV_SUB_OPENED, dest, group, type, 0);
    /* The removal above may have moved the source's record. */
    d = core_mount_index(core, source);
    assert(d >= 0);
    core->mounts[d].target_uid = dest;
    ScriptrunCore_Event(core, SCRIPTRUN_EV_SUB_CLOSED, source, group, 0, 0);
    ScriptrunCore_Event(core, SCRIPTRUN_EV_SUB_MOUNTED, dest, group, type, 0);
}

static void
core_packet(
    struct ScriptrunCore* core,
    int wire,
    int pkt_name,
    const uint8_t* payload,
    int len)
{
    struct RevPacket packet;
    int parsed;
    int rebuilt;

    core_wirelog_every(core, pkt_name, len);
    /* PLAYER_INFO / NPC_INFO: the client decodes the raw stream itself. */
    if( pkt_name == PKT_NAME_PLAYER_INFO )
    {
        core_player_info(core, payload, len);
        return;
    }
    if( pkt_name == PKT_NAME_NPC_INFO )
    {
        core_npc_info(core, payload, len);
        return;
    }

    /* By wire opcode, as net/net.c decodes: the prot at that opcode, its
     * RSProt codec, its adapter (net/proto/). */
    memset(&packet, 0, sizeof(packet));
    packet.packet_type = pkt_name;
    assert(core->rev->parse_wire);
    parsed = core->rev->parse_wire(core->rev, wire, payload, len, &packet);
    if( parsed <= 0 )
    {
        core->unhandled++;
        gameproto_free(&packet);
        return;
    }
    core_wirelog(core, pkt_name, &packet);
    if( core->shadow )
        ScriptrunShadow_Before(core->shadow, core, &packet);
    /* The model first, as the real client applies it (RS_GameProto_Exec):
     * what follows is this bot's presentation of what it wrote. */
    if( core_model_feeds(pkt_name) )
        (void)RS_ServerState_Apply(&core->model.state, &packet);
    rebuilt = pkt_name == PKT_NAME_REBUILD_NORMAL || pkt_name == PKT_NAME_REBUILD_REGION;

    switch( pkt_name )
    {
    case PKT_NAME_REBUILD_NORMAL:
        /* The real client skips a REBUILD_NORMAL to the centre it already
         * shows (App_WorldRebuild's checkSame): its scene, its loc changes and
         * its collision stand. ScriptrunCore_ZoneFamilies makes the same
         * test. */
        if( core->have_scene && packet._map_rebuild.zonex == core->rebuild_zone_x &&
            packet._map_rebuild.zonez == core->rebuild_zone_z )
        {
            rebuilt = 0;
            break;
        }
        core_rebuild(core, packet._map_rebuild.zonex, packet._map_rebuild.zonez);
        core->instance_active = 0;
        ScriptrunCore_BuildCollision(core);
        if( packet._map_rebuild.local_valid )
            core_place_local(core, packet._map_rebuild.local_x, packet._map_rebuild.local_z,
                packet._map_rebuild.local_level);
        break;
    case PKT_NAME_REBUILD_REGION:
        /* An instance: the scene is copied zone by zone from template zones
         * (WorldBuilder_BuildBeginInstance), collision with it. */
        core_rebuild(core, packet._map_rebuild.zonex, packet._map_rebuild.zonez);
        assert(packet._map_rebuild.zones);
        memcpy(core->instance_zones, packet._map_rebuild.zones, sizeof(core->instance_zones));
        core->instance_active = 1;
        ScriptrunCore_BuildInstanceCollision(core, packet._map_rebuild.zones);
        break;
    case PKT_NAME_SET_NPC_UPDATE_ORIGIN:
        core->npc_origin_x = packet._set_npc_update_origin.x;
        core->npc_origin_z = packet._set_npc_update_origin.z;
        core->npc_origin_valid = 1;
        break;
    case PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS:
        core->zone_base_x = packet._update_zone_partial_follows.base_x;
        core->zone_base_z = packet._update_zone_partial_follows.base_z;
        core->zone_level =
            core_zone_header_level(core, packet._update_zone_partial_follows.level);
        break;
    case PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS:
    {
        struct RS_LocHost const host = ScriptrunTasks_LocHost(core->tasks);

        core->zone_base_x = packet._update_zone_full_follows.base_x;
        core->zone_base_z = packet._update_zone_full_follows.base_z;
        core->zone_level = core_zone_header_level(core, packet._update_zone_full_follows.level);
        /* A full zone resend restates every obj in it: the zone families
         * forget the old ones (ScriptrunCore_ZoneFamilies, below). And it
         * resets its locs to the map's by the loc core's rule, the real
         * client's (RS_LocTasks_ZoneReset): the zone's pending changes go,
         * its records say the map's loc stands, and the map's loc is put back
         * through a loc change wherever one left something else -- placed,
         * key by key, in the pump after this packet. */
        (void)RS_LocTasks_ZoneReset(&host, core->active_world, core->zone_base_x,
            core->zone_base_z, core->zone_level, (unsigned)core->tick);
        break;
    }
    case PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED:
    {
        struct PktUpdateZoneEnclosed const* enc = &packet._update_zone_enclosed;
        core->zone_base_x = enc->base_x;
        core->zone_base_z = enc->base_z;
        core->zone_level = core_zone_header_level(core, enc->level);
        for( int i = 0; i < enc->count; i++ )
            core_zone_sub(core, enc->entries[i].name, &enc->entries[i]._loc_add_change);
        break;
    }
    case PKT_NAME_LOC_ADD_CHANGE:
        core_zone_sub(core, pkt_name, &packet._loc_add_change);
        break;
    case PKT_NAME_LOC_DEL:
        core_zone_sub(core, pkt_name, &packet._loc_del);
        break;
    case PKT_NAME_MAP_PROJANIM:
        core_zone_sub(core, pkt_name, &packet._map_projanim);
        break;
    case PKT_NAME_VARP_SMALL:
    case PKT_NAME_VARP_LARGE:
    case PKT_NAME_VARP_SYNC:
    case PKT_NAME_VARP_RESET:
        /* The model wrote the varps and stamped varp_changed; a multinpc
         * whose rung reads one shows its new rung (the client's varp change
         * callback, app/app_varp_transforms.c). */
        core_npcs_reresolve(core);
        break;
    case PKT_NAME_SET_ACTIVE_WORLD:
        core_set_active_world(core, &packet._set_active_world);
        break;
    case PKT_NAME_WORLDENTITY_INFO:
        core_worldentity_info(core, &packet._worldentity_info);
        break;
    case PKT_NAME_REBUILD_WORLDENTITY:
        core_rebuild_worldentity(core, &packet._rebuild_wev);
        break;
    case PKT_NAME_UNSET_MAP_FLAG:
        /* The client's DRIVE_STAMP for it (app_gameproto_exec.c
         * exec_unset_map_flag): a=-1 when cleared, else the flag's tile. The
         * driver's click settle resolves a routed press with no line and no
         * page on the route's clear (pointer.lua _settle_after_click, the
         * map_flag arm); without this a silent walk-through door settled
         * only by timing out (Waterfall's second Baxtorian door, 2026-11-22).
         * The tile is the packet's own terms (absolute in the V2 form): no
         * driver arm reads more than "set or clear". */
        if( packet._set_map_flag.clear )
            ScriptrunCore_Event(core, SCRIPTRUN_EV_MAP_FLAG, -1, -1, 0, 0);
        else
            ScriptrunCore_Event(core, SCRIPTRUN_EV_MAP_FLAG, packet._set_map_flag.x,
                                packet._set_map_flag.z, 0, 0);
        break;
    case PKT_NAME_SERVER_TICK_END:
        /* SET_ACTIVE_WORLD lasts until the fence (rs_gameproto_exec.c); the
         * model stamped server_tick. */
        core->active_world = 0;
        core->active_world_level = 0;
        break;
    case PKT_NAME_IF_OPENTOP:
        /* The arming and the stores stay, as the real client keeps them
         * (rs_gameproto_exec.c IF_OPENTOP: the reference's open-top never
         * touches the flags table, RSProx index 4378). Any interface mount or
         * close answers a pause. */
        core->resume_pending = -1;
        core_open_top(core, packet._if_opentop.interface_id);
        break;
    case PKT_NAME_IF_OPENSUB:
        core->resume_pending = -1;
        core_open_sub(core, packet._if_opensub.target_uid, packet._if_opensub.interface_id,
                      packet._if_opensub.type);
        break;
    case PKT_NAME_IF_CLOSESUB:
        core->resume_pending = -1;
        /* A kept mount at the slot goes too: the reference's table is one
         * table (App_CloseSubInterface). */
        (void)UITreeKeptMounts_Take(&core->kept_mounts, packet._if_closesub.target_uid);
        core_close_sub(core, packet._if_closesub.target_uid);
        break;
    case PKT_NAME_IF_MOVESUB:
        core->resume_pending = -1;
        /* Wire data: a component uid is never negative; the real client
         * refuses one, in one place, with a line (exec_if_movesub). */
        if( packet._if_movesub.source_uid < 0 || packet._if_movesub.dest_uid < 0 )
        {
            fprintf(stderr, "scriptrun: IF_MOVESUB 0x%08x -> 0x%08x names no component, refused\n",
                    (unsigned)packet._if_movesub.source_uid, (unsigned)packet._if_movesub.dest_uid);
            break;
        }
        core_move_sub(core, packet._if_movesub.source_uid, packet._if_movesub.dest_uid);
        break;
    /* The models the server tells MODEL components to show: recorded as the
     * real client records them (UIIfModels_SetHead), for widget_model. */
    case PKT_NAME_IF_SETNPCHEAD:
        (void)UIIfModels_SetHead(&core->if_models, packet._if_setnpchead.component_id, UI_IFHEAD_NPC,
                                 packet._if_setnpchead.npc_id, 0, 0);
        break;
    case PKT_NAME_IF_SETNPCHEAD_ACTIVE:
        core_set_npc_head_active(core, packet._if_setnpchead_active.component_id,
                                 packet._if_setnpchead_active.index);
        break;
    case PKT_NAME_IF_SETPLAYERHEAD:
        (void)UIIfModels_SetHead(&core->if_models, packet._if_setplayerhead.component_id, UI_IFHEAD_PLAYER,
                                 -1, 0, 0);
        break;
    case PKT_NAME_IF_SETOBJECT:
        (void)UIIfModels_SetHead(&core->if_models, packet._if_setobject.component_id, UI_IFHEAD_OBJ,
                                 packet._if_setobject.obj_id, packet._if_setobject.zoom, 0);
        break;
    case PKT_NAME_IF_SETMODEL:
        (void)UIIfModels_SetHead(&core->if_models, packet._if_setmodel.component_id, UI_IFHEAD_MODEL,
                                 packet._if_setmodel.model_id, 0, 0);
        break;
    case PKT_NAME_RUNCLIENTSCRIPT:
        if( packet._runclientscript )
        {
            struct PktRunClientScript const* rcs = packet._runclientscript;
            int strs = 0;
            if( core->menu_script < 0 || rcs->script_id == core->menu_script )
            {
                memset(&core->last_script, 0, sizeof(core->last_script));
                core->last_script.script_id = rcs->script_id;
                core->last_script.argc = rcs->argc < SCRIPTRUN_SCRIPT_ARGS ? rcs->argc
                                                                            : SCRIPTRUN_SCRIPT_ARGS;
                for( int a = 0; a < core->last_script.argc; a++ )
                {
                    core->last_script.int_args[a] = rcs->intv[a];
                    if( (rcs->str_mask >> a) & 1u )
                    {
                        if( strs < 4 )
                            snprintf(core->last_script.str_args[strs++], SCRIPTRUN_TEXT, "%s",
                                     pkt_runclientscript_str(rcs, a));
                    }
                }
                core->last_script.serial = ++core->script_serial;
            }
            if( rcs->script_id == core->count_script )
                core->count_prompt = 7;
            if( rcs->script_id == core->skillmulti_script )
            {
                /* The client's script takes its ints in order whatever the
                 * string's place among them: Jagex sends the name list second
                 * (RSProx 4753 [459]: int, string, int, 18 objs, int). So the
                 * mode, max and default are the 0th, 1st and 20th INT
                 * arguments, not argument positions. */
                int ints[3] = { 0, 0, 0 };
                int n = 0;

                for( int a = 0; a < rcs->argc; a++ )
                {
                    if( (rcs->str_mask >> a) & 1u )
                        continue;
                    if( n == 0 )
                        ints[0] = rcs->intv[a];
                    else if( n == 1 )
                        ints[1] = rcs->intv[a];
                    else if( n == 20 )
                        ints[2] = rcs->intv[a];
                    n++;
                }
                if( n > 20 )
                {
                    core->skillmulti_mode = ints[0];
                    core->skillmulti_max = ints[1];
                    core->skillmulti_default = ints[2];
                    core->skillmulti_valid = 1;
                }
            }
        }
        break;
    case PKT_NAME_LOGOUT:
    case PKT_NAME_LOGOUT_WITHREASON:
        core->logged_out = 1;
        /* The real client goes to its title screen, which forgets them. */
        UITreeKeptMounts_Clear(&core->kept_mounts);
        ScriptrunTasks_CancelAll(core->tasks);
        break;
    default:
        break;
    }
    /* The zone families, by the real client's rules, after the switch has
     * moved the cursor and the scene (scriptrun_zone.h); then a rebuilt
     * root's standing loc changes, on the new scene. */
    ScriptrunCore_ZoneFamilies(core, &core->zone, &packet, 0);
    if( rebuilt )
        core_replace_standing(core);
    /* The camera after the scene: a rebuild ends a script's hold on the eye
     * (app_world_rebuild.c, CamScript_Rebase), and a camera packet's scene
     * tiles are this scene's. */
    if( rebuilt )
        CamScript_Rebase(&core->cam);
    core_camera(core, pkt_name, &packet);
    /* The parallel queue, until every task is done or parked: the loc
     * changes this packet made are placed here. At the tick's end nothing
     * may be left but a wait for a cycle. */
    ScriptrunTasks_Pump(core->tasks);
    if( pkt_name == PKT_NAME_SERVER_TICK_END )
        ScriptrunTasks_AssertIdle(core->tasks);
    if( core->shadow )
    {
        ScriptrunCore_ZoneFamilies(core, ScriptrunShadow_Zone(core->shadow), &packet, 1);
        ScriptrunShadow_After(core->shadow, core, &packet);
    }
    gameproto_free(&packet);
}

/* ------------------------------------------------------------- readers */

int
ScriptrunCore_IfEvents(
    struct ScriptrunCore const* core,
    int com_id,
    int sub_id,
    unsigned* out_events)
{
    assert(core);
    assert(out_events);
    return UIIfEventTable_Lookup(&core->model.if_events, com_id, sub_id, out_events);
}

int
ScriptrunCore_VarpAddressable(
    struct ScriptrunCore const* core,
    int varp_id)
{
    assert(core);
    if( varp_id < 0 )
        return 0;
    /* The modelled client holds exactly the varps the client cache declares
     * (ScriptrunModel_Init). */
    return VarPManager_Slot(&core->model.varps, varp_id) >= 0;
}

int
ScriptrunCore_Varbit(
    struct ScriptrunCore const* core,
    int varbit_id,
    int* value)
{
    int basevar, startbit, endbit;
    uint32_t mask;
    int width;

    assert(core);
    assert(value);
    if( !ToriRSServer_VarbitRange(varbit_id, &basevar, &startbit, &endbit) )
        return 0;
    if( !ScriptrunCore_VarpAddressable(core, basevar) )
        return 0;
    width = endbit - startbit + 1;
    mask = width >= 32 ? 0xffffffffu : ((1u << width) - 1u);
    *value = (int)(((uint32_t)VarPManager_GetVarp(&core->model.varps, basevar) >> startbit) & mask);
    return 1;
}

struct InvContainer const*
ScriptrunCore_Inv(
    struct ScriptrunCore const* core,
    int inv_id)
{
    assert(core);
    return InvManager_FindContainer(&core->model.invs, inv_id);
}

int
ScriptrunCore_MountedAt(
    struct ScriptrunCore const* core,
    int target_uid)
{
    assert(core);
    for( int i = 0; i < core->mount_count; i++ )
        if( core->mounts[i].target_uid == target_uid )
            return core->mounts[i].interface_id;
    return -1;
}

int
ScriptrunCore_InterfaceOpen(
    struct ScriptrunCore const* core,
    int interface_id)
{
    assert(core);
    if( core->toplevel == interface_id )
        return 1;
    for( int i = 0; i < core->mount_count; i++ )
        if( core->mounts[i].interface_id == interface_id )
            return 1;
    return 0;
}

char const*
ScriptrunCore_Text(
    struct ScriptrunCore const* core,
    int component)
{
    assert(core);
    return UIIfTextStore_Get(&core->model.if_texts, component);
}

int
ScriptrunCore_SetHide(
    struct ScriptrunCore const* core,
    int component)
{
    assert(core);
    return UIIfIntStore_Get(&core->model.if_hides, component, -1);
}

struct UIIfHead const*
ScriptrunCore_Head(
    struct ScriptrunCore const* core,
    int component)
{
    int i;

    assert(core);
    i = UIIfModels_HeadIndex(&core->if_models, component);
    return i >= 0 ? &core->if_models.heads[i] : NULL;
}
