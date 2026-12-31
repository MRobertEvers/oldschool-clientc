/*
 * What can change of the world: one function for each kind (world_changes.h). It looks up what
 * World must know of a type, writes World, and tells whom else it concerns.
 */
#include "game/world_changes.h"

#include "compare/digest.h"
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/boats.h"
#include "game/core.h"
#include "game/entity_info_scratch.h"
#include "game/entity_looks.h"
#include "game/rs_entity_apply.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_rebuild_region.h"
#include "game/rs_scene_frame.h"
#include "game/rs_server_state.h"
#include "game/sound_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "painter/drawn_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "streams/rsprot_info.h"
#include "world/map/heightmap.h"
#include "world/old_players.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

/* A link of a chain of locs or npcs that varps choose. */
#define CHAIN_MOST 16
/* An item's times are said in server ticks, and kept in cycles of the scripts' clock. */
#define CYCLES_A_TICK 30

static struct GameProtoRevTable const*
protocol(struct GameCore* core)
{
    return core->revision->protocol;
}

void
GameCore_HandleWorldEvents(struct GameCore* core)
{
    struct World* const root = core->world->root;
    int const* graphics;
    int count;

    for( int i = 0; i < World_EventsCount(root); i++ )
    {
        struct World_Event const* const event = World_EventsPeek(root, i);

        if( event->kind == WorldEventKind_SeqWanted )
            World_SeqTableSet(
                root, event->seq_id, &Configs_Seq(core->configs, event->seq_id)->info);
        else if( event->kind == WorldEventKind_EntityRemoved && event->removed_npc )
            GameCore_TellPluginsNpcRemoved(core, event->removed_npc);
        else if( event->kind == WorldEventKind_AnimFrameSound )
            GameCore_PlaySequenceSound(
                core,
                event->seq_id,
                event->frame,
                GameWorld_DeckOfActor(core->world, event->x, event->z),
                event->x,
                event->z);
    }
    GameWorld_EventsRead(core->world, root);
    /* step 5: Scene: is given back what Looks_NextUnused says */
    count = World_SeqTableSpotanimPending(root, &graphics);
    for( int i = count - 1; i >= 0; i-- ) /* the answer takes it off the list */
    {
        int seq;

        if( !GameCore_FindWornSequence(core, graphics[i], &seq) )
            continue;
        if( seq >= 0 )
            World_SeqTableSet(root, seq, &Configs_Seq(core->configs, seq)->info);
        World_SeqTableSetSpotanim(root, graphics[i], seq >= 0 ? seq : WORLD_SPOTANIM_SEQ_NONE);
        (void)World_SeqTableSpotanimPending(root, &graphics);
    }
}

/* ---- types that varps choose ---- */

/* What npc `id` is now, or -1: it is not to be seen. `*turns`: `varp`, or for -1 any varp, has a
 * say in it. */
static int
npc_now(
    struct GameCore* core,
    int id,
    int varp,
    bool* turns)
{
    for( int i = 0; i < TORIRS_NPC_MULTI_MAX_DEPTH && id >= 0; i++ )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(core->configs, id);
        int next;

        if( type->transform_count <= 0 )
            return id;
        *turns |= varp < 0 || VarPManager_TransformDependsOnVarp(
                                  &core->varps,
                                  type->transforms,
                                  type->transform_count,
                                  type->transform_varbit,
                                  type->transform_varp,
                                  varp);
        next = VarPManager_ResolveTransform(
            &core->varps,
            type->transforms,
            type->transform_count,
            type->transform_varbit,
            type->transform_varp);
        if( next == id )
            return id;
        id = next < 0 ? -1 : next;
    }
    return id;
}

static int
loc_now(
    struct GameCore* core,
    int id,
    int varp,
    bool* turns)
{
    for( int i = 0; i < CHAIN_MOST; i++ )
    {
        struct ToriRS_Location const* const type = Configs_Loc(core->configs, id);
        int next;

        if( type->transform_count <= 0 )
            return id;
        *turns |= varp < 0 || VarPManager_TransformDependsOnVarp(
                                  &core->varps,
                                  type->transforms,
                                  type->transform_count,
                                  type->transform_varbit,
                                  type->transform_varp,
                                  varp);
        next = VarPManager_ResolveTransform(
            &core->varps,
            type->transforms,
            type->transform_count,
            type->transform_varbit,
            type->transform_varp);
        if( next < 0 || next == id )
            return next;
        id = next;
    }
    return -1;
}

/* ---- players and npcs: v3's rules (game/rs_entity_apply.h), one copy for all its clients ---- */

/* The outer type has the size and how it stands and walks; what is shown of it, the name and the
 * options. */
static int
npc_facts(
    void* c,
    int id,
    int outer,
    struct RS_EntityNpcType* out)
{
    struct GameCore* const core = c;
    struct ToriRS_Npctype const* type;
    struct ToriRS_NpcEntityFacts f;

    if( id < 0 )
        return 0;
    type = Configs_Npc(core->configs, id);
    ToriRS_NpctypeEntityFacts(type, outer >= 0 ? Configs_Npc(core->configs, outer) : NULL, &f);
    *out = (struct RS_EntityNpcType){
        .size = f.size,
        .turn_speed = f.turn_speed,
        .idle = { .readyanim = f.readyanim,
                 .walkanim = f.walkanim,
                 .turnanim = f.turnanim,
                 .turnanim_r = f.turnanim_r,
                 .runanim = f.runanim,
                 .walkanim_b = f.walkanim_b,
                 .walkanim_r = f.walkanim_r,
                 .walkanim_l = f.walkanim_l,
                 .runanim_b = f.runanim_b,
                 .runanim_r = f.runanim_r,
                 .runanim_l = f.runanim_l,
                 .crawlanim = f.crawlanim,
                 .crawlanim_b = f.crawlanim_b,
                 .crawlanim_r = f.crawlanim_r,
                 .crawlanim_l = f.crawlanim_l,
                 .idle_anim_restart = type->idle_anim_restart ? 1 : 0 },
        .name = type->name,
        .combat_level = type->combat_level,
        .alwaysontop = type->alwaysontop,
        .minimap_visible = type->minimap_visible,
        .interactable = type->interactable,
        .no_rotation_flag = type->no_rotation_flag,
    };
    for( int i = 0; i < 5; i++ )
        out->actions[i] = type->actions[i];
    return 1;
}

static int
npc_shown(
    void* c,
    int id)
{
    bool turns = false;

    return npc_now(c, id, -1, &turns);
}

/* Which splat is drawn is a varp's to choose, and it says how long. */
static void
hitsplat(
    void* c,
    int type,
    int* out_duration,
    int* out_policy)
{
    struct GameCore* const core = c;
    struct RS_Hitsplats const* const splats = Configs_Hitsplats(core->configs);
    int const drawn = RS_Hitsplats_ResolveType(splats, &core->varps, type);

    *out_duration = RS_Hitsplats_DurationFor(splats, drawn >= 0 ? drawn : type);
    *out_policy = RS_Hitsplats_SlotPolicyFor(splats, drawn >= 0 ? drawn : type);
}

static int
healthbar_stays(
    void* c,
    int type)
{
    return RS_Healthbars_TypeFor(Configs_Healthbars(((struct GameCore*)c)->configs), type)
        ->persist_cycles;
}

static int
home_view(
    void* c,
    int x,
    int z,
    int* out_x,
    int* out_z)
{
    return WorldviewRegistry_HomeViewForAbsTile(
        &((struct GameCore*)c)->world->views, x, z, out_x, out_z);
}

/* From where an NPC_INFO counts: the tile that the server named for it, or where the player walks
 * to. */
static void
npc_origin(
    void* c,
    int view,
    int* out_x,
    int* out_z,
    int* out_level)
{
    struct GameWorld* const w = ((struct GameCore*)c)->world;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(w);
    struct RS_SceneFrame frame;
    int const aboard = me ? me->view_placement.home_view : WORLDVIEW_ROOT;

    GameWorld_FillSceneFrame(w, view, &frame);
    *out_x = 52;
    *out_z = 52;
    *out_level = view != WORLDVIEW_ROOT ? GameWorld_DeckLevel(w, view)
                 : me                   ? me->grid_position.level
                                        : 0;
    if( view == WORLDVIEW_ROOT && aboard != WORLDVIEW_ROOT )
        *out_level = w->boats.wevs[aboard].parent_level;
    if( view != WORLDVIEW_ROOT || RS_NpcUpdateOrigin_IsSet(&((struct GameCore*)c)->npc_origin) )
    {
        *out_x = RS_SceneFrame_PlaceWireX(
            &frame, RS_NpcUpdateOrigin_X(&((struct GameCore*)c)->npc_origin));
        *out_z = RS_SceneFrame_PlaceWireZ(
            &frame, RS_NpcUpdateOrigin_Z(&((struct GameCore*)c)->npc_origin));
    }
    else if( me && me->view_placement.has_abs && aboard == WORLDVIEW_ROOT )
    {
        *out_x = RS_SceneFrame_AbsToDrawnX(&frame, me->view_placement.abs_x);
        *out_z = RS_SceneFrame_AbsToDrawnZ(&frame, me->view_placement.abs_z);
    }
    else if( me )
    {
        *out_x = me->pathing.route_x[0];
        *out_z = me->pathing.route_z[0];
    }
}

static bool
is_event_wanted(
    void* c,
    char const* sender,
    bool ignorable,
    bool hidden)
{
    struct GameCore* const core = c;

    struct RS_ServerState const state = { .social = &core->friends,
                                          .staff_mod_level =
                                              Session_Player(core->session).staff_mod_level,
                                          .world = core->world->root,
                                          .esync = &core->world->sync };

    return RS_ServerState_PublicChatShown(&state, sender, ignorable, hidden);
}

static int
player_new(
    void* c,
    int x,
    int z,
    int level)
{
    struct GameWorld* const w = ((struct GameCore*)c)->world;
    int const index = World_PlayerSpawn(
        w->root, GameWorld_NewId(w), level, x, z, RS_EntityApply_PlayerSpawnIdle());
    struct WorldEntity_Player* const player = World_EntityPoolGet(&w->root->entities.player, index);
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(w);

    player->server_pid = -1;
    /* A server of 2004 says how far from him the newcomer is, and no more. While his map loads
     * that is needed as a tile of the whole world, for in the old map there may be none. */
    if( me && me->view_placement.has_abs && me->view_placement.home_view == WORLDVIEW_ROOT )
    {
        player->view_placement.abs_x = me->view_placement.abs_x;
        player->view_placement.abs_z = me->view_placement.abs_z;
        player->view_placement.has_abs = 1;
    }
    return index;
}

static int
npc_new(
    void* c,
    int id,
    int outer,
    int x,
    int z,
    int level)
{
    struct GameWorld* const w = ((struct GameCore*)c)->world;
    struct RS_EntityNpcType facts;
    struct WorldEntity_NPC* npc;
    int index;

    /* No type at all (-1) is one of defaults: what the server says of it later must have a
     * place. */
    (void)npc_facts(c, id >= 0 ? id : INT32_MAX, outer, &facts);
    index = World_NpcSpawn(w->root, GameWorld_NewId(w), id, level, x, z, facts.size, facts.idle);
    npc = World_EntityPoolGet(&w->root->entities.npc, index);
    if( outer >= 0 )
        npc->base_npc_id = outer;
    RS_EntityApply_NpcSpawned(w->root, index, &facts);
    GameCore_UpdateNpcModel(c, npc);
    return index;
}

static void
npc_turned(
    void* c,
    int index,
    int entity,
    int id,
    int outer)
{
    struct GameCore* const core = c;
    struct RS_EntityNpcType facts;

    if( npc_facts(core, id, outer, &facts) )
        RS_EntityApply_NpcRetyped(core->world->root, index, id, &facts);
    GameCore_UpdateNpcModel(core, World_EntityPoolGet(&core->world->root->entities.npc, index));
    GameCore_UpdateActiveNpcHeads(
        core, World_EntityPoolGet(&core->world->root->entities.npc, index));
    GameCore_TellPluginsNpcAdded(
        core, World_EntityPoolGet(&core->world->root->entities.npc, index));
}

static void
look_player(
    struct GameCore* core,
    int index)
{
    struct WorldEntity_Player* const player =
        World_EntityPoolGet(&core->world->root->entities.player, index);

    GameCore_UpdatePlayerModel(core, player, npc_shown(core, player->transmog_npc_id));
}

static void
told(
    void* c,
    struct RS_EntityNote const* n)
{
    struct GameCore* const core = c;
    struct World_EntityList* const all = &core->world->root->entities;

    if( n->kind == RS_ENTITY_NOTE_PLAYER_APPEARANCE )
        look_player(core, n->idx);
    if( n->kind == RS_ENTITY_NOTE_PLAYER_SEQ )
        GameCore_SetHeldItemsOfSequence(core, n->pid, n->seq);
    if( n->kind == RS_ENTITY_NOTE_SPOTANIM && n->pid >= 0 )
        GameCore_UpdateActorGraphicModels(
            core,
            &((struct WorldEntity_Player*)World_EntityPoolGet(&all->player, n->idx))->spotanims);
    if( n->kind == RS_ENTITY_NOTE_SPOTANIM && n->pid < 0 )
        GameCore_UpdateActorGraphicModels(
            core, &((struct WorldEntity_NPC*)World_EntityPoolGet(&all->npc, n->idx))->spotanims);
    GameCore_TellScriptsNote(core, n);
    GameCore_TellPluginsNote(core, n);
}

static struct RS_EntityApplyIn
apply_in(
    struct GameCore* core,
    struct RS_EntityApplyHost* host)
{
    struct RS_EntityApplyIn in = {
        .world = core->world->root, .esync = &core->world->sync, .rev = protocol(core), .host = host
    };

    *host = (struct RS_EntityApplyHost){
        .ctx = core,
        .npc_resolve = npc_shown,
        .npc_type = npc_facts,
        .hitsplat = hitsplat,
        .headbar_persist = healthbar_stays,
        .home_view = home_view,
        .npc_origin = npc_origin,
        .public_chat_shown = is_event_wanted,
        .player_spawn = player_new,
        .npc_spawn = npc_new,
        .npc_retype = npc_turned,
        .present = told,
    };
    GameWorld_FillSceneFrame(core->world, WORLDVIEW_ROOT, &in.frame);
    return in;
}

/* Has the server said where the map is? Before that no tile means anything, and nobody is let
 * in. */
static bool
has_tile(struct GameCore const* core)
{
    return GameWorld_HasMap(core->world, WORLDVIEW_ROOT) ||
           GameWorld_RequestedMap(core->world, WORLDVIEW_ROOT);
}

void
GameCore_ApplyPlayers(
    struct GameCore* core,
    uint8_t const* info,
    int length)
{
    struct GameProtoRevTable const* const rev = protocol(core);
    struct EntityInfoReader const reader = { .read = rev->player_info_read,
                                             .state_size = rev->player_info_state_size,
                                             .state_save = rev->player_info_state_save,
                                             .state_load = rev->player_info_state_load };
    struct RsprotInfoList list = { 0 };
    struct RS_EntityApplyHost host;
    struct RS_EntityApplyIn in;
    struct RsprotInfoOp* ops;
    int count;

    if( length <= 0 || !has_tile(core) )
        return;
    EntityInfoScratch_Borrow(&core->info_lists.player, &list);
    count = EntityInfoScratch_Read(&core->info_lists.player, &list, &reader, info, length);
    ops = list.ops;
    if( !rev->player_info_state_size ) /* the stream of 2004 */
    {
        if( !core->old_players )
            core->old_players = OldPlayers_New();
        count = OldPlayers_Read(
            core->old_players,
            core->world->sync.active_players,
            core->world->sync.active_player_count,
            &ops,
            count);
    }
    in = apply_in(core, &host);
    RS_EntityApply_PlayerInfo(&in, ops, count);
    for( int i = 0; core->old_players && i < core->old_players->said_count; i++ )
        GameCore_MakePlayerSay(
            core, core->old_players->said[i].player, core->old_players->said[i].text);
    EntityInfoScratch_Release(&core->info_lists.player, &list);
    GameCore_TellScriptsPlayerMoved(core);
    GameCore_HandleWorldEvents(core);
    core->seen_changed = true;
    GameCore_UpdateMiniMapFloor(core);
}

/* As a PLAYER_INFO that moves him and keeps the others. */
void
GameCore_PlaceLocalPlayer(
    struct GameCore* core,
    int x,
    int z,
    int level)
{
    int const others = core->world->sync.active_player_count;
    struct RsprotInfoOp* const ops =
        ToriMem_Calloc(ToriMem_Session(), (size_t)(3 + 2 * others), sizeof(*ops));
    struct RS_EntityApplyHost host;
    struct RS_EntityApplyIn const in = apply_in(core, &host);
    int count = 3;

    assert(ops);
    ops[0].kind = RSPROT_OP_SET_LOCAL_PLAYER;
    ops[1].kind = RSPROT_OP_LOCAL_XZLEVEL;
    ops[1].xz_level.x = (int16_t)x;
    ops[1].xz_level.z = (int16_t)z;
    ops[1].xz_level.level = (uint8_t)level;
    ops[2].kind = RSPROT_OP_COUNT_RESET;
    ops[2].value = (uint64_t)others;
    for( int i = 0; i < others; i++ )
    {
        ops[count].kind = RSPROT_OP_ADD_OLD;
        ops[count++].value = (uint64_t)i;
        ops[count++].kind = RSPROT_OP_INFO;
    }
    RS_EntityApply_PlayerInfo(&in, ops, count);
    ToriMem_Free(ToriMem_Session(), ops);
}

/* A block that recolours an npc has as many colours as the npc's type: that is not in the
 * packet. */
static int
npc_colours(
    void* c,
    int old,
    int id,
    int head,
    int* out_colours,
    int* out_textures)
{
    struct GameCore* const core = c;
    struct GameWorld* const w = core->world;

    *out_colours = 0;
    *out_textures = 0;
    if( id < 0 && old >= 0 )
    {
        id = RS_EntityApply_NpcOldType(w->root, &w->sync, WorldviewRegistry_Active(&w->views), old);
        if( id < 0 )
            return 0; /* an npc that was never told of: nothing says how many, and the reader stops
                       */
    }
    if( id >= 0 )
    {
        *out_colours = Configs_Npc(core->configs, id)->recolor_count;
        *out_textures = Configs_Npc(core->configs, id)->retexture_count;
    }
    return 1;
}

void
GameCore_ApplyNpcs(
    struct GameCore* core,
    struct PktNpcInfo const* info)
{
    struct GameProtoRevTable const* const rev = protocol(core);
    struct EntityInfoReader const reader = { .npc_read = info->large ? rev->npc_info_read_large
                                                                     : rev->npc_info_read,
                                             .lengths = npc_colours,
                                             .lengths_ctx = core };
    struct RsprotInfoList list = { 0 };
    struct RS_EntityApplyHost host;
    struct RS_EntityApplyIn in;
    int count;

    if( info->length <= 0 || !has_tile(core) )
        return;
    EntityInfoScratch_Borrow(&core->info_lists.npc, &list);
    count = EntityInfoScratch_Read(&core->info_lists.npc, &list, &reader, info->data, info->length);
    in = apply_in(core, &host);
    RS_EntityApply_NpcInfo(&in, WorldviewRegistry_Active(&core->world->views), list.ops, count);
    GameCore_UpdateChangedNpcModels(
        core, WorldviewRegistry_Active(&core->world->views), list.ops, count);
    EntityInfoScratch_Release(&core->info_lists.npc, &list);
    GameCore_HandleWorldEvents(core);
    core->seen_changed = true;
}

void
GameCore_ClearEntities(struct GameCore* core)
{
    struct GameWorld* const w = core->world;
    int const view = WorldviewRegistry_Active(&w->views);

    while( Wevs_ViewListCount(&w->boats, view) > 0 )
        GameCore_RemoveBoat(core, Wevs_ViewListAt(&w->boats, view, 0)->id);
    if( view != WORLDVIEW_ROOT )
        RS_EntitySync_ClearViewNpcs(&w->sync, w->root, view);
    for( int i = 0; view == WORLDVIEW_ROOT && i < w->sync.active_npc_count; i++ )
        RS_EntitySync_RemoveNpc(&w->sync, w->root, w->sync.active_npcs[i]);
    if( view == WORLDVIEW_ROOT )
        w->sync.active_npc_count = 0;
    WorldviewRegistry_ResetActive(&w->views);
    GameCore_HandleWorldEvents(core);
    core->seen_changed = true;
}

/* ---- one actor ---- */

/* The next four tell nobody else: what is drawn of it World says, picture by picture. */

void
GameCore_AnimatePlayer(
    struct GameCore* core,
    int pid,
    int seq,
    int delay)
{
    int index;

    if( RS_EntitySync_FindPlayer(&core->world->sync, pid, &index, NULL) )
        World_PlayerSetPrimaryAnimation(core->world->root, index, seq, delay);
    GameCore_SetHeldItemsOfSequence(core, pid, seq);
    GameCore_HandleWorldEvents(core);
}

void
GameCore_AnimateNpc(
    struct GameCore* core,
    int slot,
    int seq,
    int delay)
{
    int index;

    if( RS_EntitySync_FindNpc(&core->world->sync, slot, &index, NULL) )
        World_NpcSetPrimaryAnimation(core->world->root, index, seq, delay);
    GameCore_HandleWorldEvents(core);
}

/* RESET_ANIMS. (The real client: client.java 2103.) */
void
GameCore_StopActions(struct GameCore* core)
{
    struct World* const root = core->world->root;
    struct World_EntityPool const* const players = &root->entities.player;
    struct World_EntityPool const* const npcs = &root->entities.npc;
    int const view = WorldviewRegistry_Active(&core->world->views);

    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
        if( ((struct WorldEntity_Player const*)World_EntityPoolGet(players, i))
                ->view_placement.home_view == view )
            World_PlayerSetPrimaryAnimation(root, i, -1, 0);
    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
        if( ((struct WorldEntity_NPC const*)World_EntityPoolGet(npcs, i))
                ->view_placement.home_view == view )
            World_NpcSetPrimaryAnimation(root, i, -1, 0);
    GameCore_HandleWorldEvents(core);
    core->seen_changed = true;
}

void
GameCore_SetActorGraphic(
    struct GameCore* core,
    bool npc,
    struct PktEntitySpotanimSpecific const* g)
{
    struct RS_EntitySync* const sync = &core->world->sync;
    struct World_EntityList* const all = &core->world->root->entities;
    int index;

    if( npc && RS_EntitySync_FindNpc(sync, g->index, &index, NULL) )
    {
        World_NpcSetSpotanim(core->world->root, index, g->slot, g->id, g->height, g->delay, false);
        GameCore_UpdateActorGraphicModels(
            core, &((struct WorldEntity_NPC*)World_EntityPoolGet(&all->npc, index))->spotanims);
    }
    else if( !npc && RS_EntitySync_FindPlayer(sync, g->index, &index, NULL) )
    {
        World_PlayerSetSpotanim(
            core->world->root, index, g->slot, g->id, g->height, g->delay, false);
        GameCore_UpdateActorGraphicModels(
            core,
            &((struct WorldEntity_Player*)World_EntityPoolGet(&all->player, index))->spotanims);
    }
    GameCore_HandleWorldEvents(core);
}

void
GameCore_SetNpcHeadIcon(
    struct GameCore* core,
    struct PktNpcHeadiconSpecific const* icon)
{
    struct World* const root = core->world->root;
    struct WorldEntity_NPC const* npc;
    struct ToriRS_Npctype const* type;
    int group[WORLD_NPC_HEADICON_SLOTS];
    int sprite[WORLD_NPC_HEADICON_SLOTS];
    int index;

    if( icon->slot < 0 || icon->slot >= WORLD_NPC_HEADICON_SLOTS ||
        !RS_EntitySync_FindNpc(&core->world->sync, icon->npc_index, &index, NULL) )
        return;
    npc = World_EntityPoolGet(&root->entities.npc, index);
    type = Configs_Npc(core->configs, npc->npc_id);
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        group[i] = npc->headicon_custom ? npc->headicon_group[i] : type->head_icon_group[i];
        sprite[i] = npc->headicon_custom ? npc->headicon_index[i] : type->head_icon_index[i];
    }
    group[icon->slot] = icon->group;
    sprite[icon->slot] = icon->index;
    World_NpcSetHeadiconCustom(root, index, true, group, sprite);
}

/* ---- locs ---- */

/* `c`: a tile of the map in use, and the cache's level. */
static void
place_loc(
    struct GameCore* core,
    int view,
    struct RS_LocChange const* c,
    int until)
{
    struct World* const world = core->world->views.views[view].world;
    struct WorldEntity_Scenery const* const old =
        GameWorld_LocAt(core->world, view, c->x, c->z, c->level, c->shape);
    struct ToriRS_Location old_type;
    struct ToriRS_Location type;
    struct PlacedLoc placed;
    bool turns = false;
    int const shown = c->loc_id >= 0 ? loc_now(core, c->loc_id, -1, &turns) : -1;
    struct MapLoc const was = {
        old ? old->shape : 0,
        old ? old->angle : 0,
        old ? GameCore_ShownLocType(core, old->loc_id, old->shown_loc_id, &old_type) : NULL
    };
    struct MapLoc const now = {
        c->shape, c->angle, shown >= 0 ? GameCore_ShownLocType(core, c->loc_id, shown, &type) : NULL
    };

    struct PluginLoc const old_loc = { old ? old->loc_id : -1, was.shape, was.angle };

    GameWorld_PlaceLoc(core->world, view, c, was.type, now.type, turns, until, &placed);
    GameCore_ReplaceLocModel(core, view, c, &placed);
    for( int i = 0; i < placed.count; i++ )
    {
        WorldPainter_SetRule(world, placed.at[i], i);
        GameCore_UpdateLocModel(core, view, placed.at[i], &type, i, placed.gone_count > 0);
    }
    core->seen_changed = true;
    GameCore_MarkDeckChanged(core, view);
    if( view == WORLDVIEW_ROOT )
    {
        GameCore_SetLocSound(core, c->x, c->z, c->level, c->angle, placed.count > 0 ? &type : NULL);
        GameCore_UpdateMiniMapLoc(core, c->x, c->z, c->level, &was, &now);
        GameCore_TellPluginsLocChanged(
            core,
            c->x,
            c->z,
            c->level,
            old_loc,
            (struct PluginLoc){ c->loc_id, c->shape, c->angle });
    }
    if( placed.count > 0 )
        GameCore_TellScriptsLocChanged(
            core, world, World_EntityPoolGet(&world->entities.scenery, placed.at[0]));
}

/* The tile in the map in use. */
static struct World const*
in_map(
    struct GameCore* core,
    struct GameWorldTile at,
    int* out_x,
    int* out_z)
{
    struct World const* const world = WorldviewRegistry_Get(&core->world->views, at.view)->world;

    *out_x = at.x - world->_base_tile_x;
    *out_z = at.z - world->_base_tile_z;
    return world;
}

void
GameCore_PlaceLoc(
    struct GameCore* core,
    struct GameWorldTile at,
    int loc,
    int shape,
    int angle,
    int ops,
    char const text[5][32])
{
    struct RS_LocChange c;
    int x;
    int z;
    struct World const* const world = in_map(core, at, &x, &z);

    RS_LocChange_Fill(
        &c, x, z, World_LocCacheLevel(world, x, z, at.level), loc, shape, angle, ops, text);
    place_loc(core, at.view, &c, -1);
}

void
GameCore_MergeLoc(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktLocMerge const* merge,
    int age)
{
    struct World* const root = core->world->root;
    struct WorldEntity_Player* const player = merge->pid == core->world->sync.local_pid
                                                  ? GameWorld_LocalPlayer(core->world)
                                                  : World_PlayerGetByServerPid(root, merge->pid);
    int const from = merge->start - age;
    int const until = merge->end - age;
    int x;
    int z;
    struct World const* const world = in_map(core, at, &x, &z);

    if( until > 0 )
        GameWorld_AddTimedLoc(
            core->world,
            at.view,
            x,
            z,
            World_LocCacheLevel(world, x, z, at.level),
            merge->info >> 2,
            from,
            until);
    if( !player )
        return;
    player->loc_start_cycle = root->cycle + from;
    player->loc_stop_cycle = root->cycle + until;
    player->loc_merge_id = merge->loc_id;
    player->loc_merge_shape = merge->info >> 2;
    player->loc_merge_angle = merge->info & 3;
}

void
GameCore_ClearZone(
    struct GameCore* core,
    struct GameWorldZone zone)
{
    struct RS_LocChange* const back =
        ToriMem_Alloc(ToriMem_Scene(), RS_LOC_ZONE_KEYS * sizeof(*back));
    int count;

    assert(back);
    GameCore_SnapshotItemsForPlugins(core);
    count = GameWorld_ResetZone(core->world, zone, back);
    GameCore_TellPluginsItemsRemoved(core);
    for( int i = 0; i < count; i++ )
        place_loc(core, zone.view, &back[i], -1);
    ToriMem_Free(ToriMem_Scene(), back);
    GameCore_TellScriptsAllItemsChanged(core);
}

/* The locs of a map that are something else than they were, by `varp`, or -1: by any. */
static void
turn_locs(
    struct GameCore* core,
    int view,
    int varp)
{
    struct GameWorldView const* const v = core->world->view[view];

    for( int i = 0; i < v->multiloc_count; i++ )
    {
        struct RS_LocChange const c = v->multilocs[i]; /* it is written anew where it is */
        struct WorldEntity_Scenery const* old;
        bool turns = false;
        int const now = loc_now(core, c.loc_id, varp, &turns);

        if( !turns )
            continue;
        old = GameWorld_LocAt(core->world, view, c.x, c.z, c.level, c.shape);
        if( now != (old ? old->shown_loc_id : -1) )
            place_loc(core, view, &c, -1);
    }
}

/* ---- varps ---- */

static void
turn_npcs(
    struct GameCore* core,
    int varp)
{
    struct World_EntityPool const* const npcs = &core->world->root->entities.npc;

    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC* const npc = World_EntityPoolGet(npcs, i);
        bool turns = false;
        int const now = npc_now(core, npc->base_npc_id, varp, &turns);
        int const shown = now >= 0 ? now : npc->base_npc_id;

        if( !turns )
            continue;
        npc->multinpc_hidden = now < 0;
        if( npc->npc_id != shown )
            npc_turned(core, i, npc->element_id, shown, npc->base_npc_id);
    }
}

/* Those who are drawn as an npc that varps choose. */
static void
turn_players(
    struct GameCore* core,
    int varp)
{
    struct World_EntityPool const* const players = &core->world->root->entities.player;

    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        bool turns = false;

        (void)npc_now(
            core,
            ((struct WorldEntity_Player*)World_EntityPoolGet(players, i))->transmog_npc_id,
            varp,
            &turns);
        if( turns )
            look_player(core, i);
    }
}

void
GameCore_UpdateWorldForVarp(
    struct GameCore* core,
    int varp)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( GameWorld_HasMap(core->world, view) )
            turn_locs(core, view, varp);
    turn_npcs(core, varp);
    turn_players(core, varp);
    GameCore_HandleWorldEvents(core);
}

/* ---- ground items ---- */

static struct World*
items_at(
    struct GameCore* core,
    struct GameWorldTile at,
    int* out_x,
    int* out_z)
{
    (void)in_map(core, at, out_x, out_z);
    core->seen_changed = true;
    return core->world->views.views[at.view].world;
}

/* A deck's tiles are no places of the world that a script could name. */
static void
tell_of_pile(
    struct GameCore* core,
    struct GameWorldTile at)
{
    if( at.view == WORLDVIEW_ROOT )
        GameCore_TellScriptsItemsChanged(core, at.x, at.z, at.level);
}

static void
tell_of_item(
    struct GameCore* core,
    struct GameWorldTile at,
    int index,
    enum PluginItemChange change)
{
    if( at.view == WORLDVIEW_ROOT )
        GameCore_TellPluginsItemAdded(
            core, World_EntityPoolGet(&core->world->root->entities.obj_stack, index), change);
}

static void
item_actions(
    struct GameCore* core,
    int obj,
    char actions[5][32])
{
    for( int i = 0; i < 5; i++ )
        snprintf(actions[i], 32, "%s", Configs_Obj(core->configs, obj)->ground_actions[i]);
}

void
GameCore_AddItem(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktObjAdd const* item,
    int age)
{
    int const now = (int)core->world->cycle + 1 - age; /* the cycle in which it came */
    char actions[5][32];
    int x;
    int z;
    struct World* const world = items_at(core, at, &x, &z);
    int index;

    if( item->count <= 0 )
        return;
    item_actions(core, item->obj_id, actions);
    index = World_ObjStackAdd(
        world,
        GameWorld_NewId(core->world),
        x,
        z,
        at.level,
        item->obj_id,
        item->count,
        Configs_Obj(core->configs, item->obj_id)->name,
        actions);
    World_ObjStackSetOwnership(
        world,
        index,
        item->time_until_public > 0 ? now + item->time_until_public * CYCLES_A_TICK : -1,
        item->time_until_despawn > 0 ? now + item->time_until_despawn * CYCLES_A_TICK : -1,
        item->ownership_type,
        item->never_becomes_public);
    GameCore_UpdateItemModel(core, World_EntityPoolGet(&world->entities.obj_stack, index));
    tell_of_pile(core, at);
    tell_of_item(core, at, index, PLUGIN_ITEM_CAME);
}

/* One of that kind: the oldest. */
void
GameCore_RemoveItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj)
{
    int x;
    int z;
    struct World* const world = items_at(core, at, &x, &z);
    int const index = World_ObjStackFind(world, x, z, at.level, obj);

    if( index < 0 )
        return;
    tell_of_item(core, at, index, PLUGIN_ITEM_GOES);
    World_ObjStackDel(world, index);
    tell_of_pile(core, at);
}

void
GameCore_CountItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int old_count,
    int count)
{
    int x;
    int z;
    struct World* const world = items_at(core, at, &x, &z);
    int const index = World_ObjStackFindExact(world, x, z, at.level, obj, old_count);

    if( index < 0 )
        return;
    World_ObjStackSetCount(world, index, count);
    GameCore_UpdateItemModel(core, World_EntityPoolGet(&world->entities.obj_stack, index));
    tell_of_pile(core, at);
    tell_of_item(core, at, index, PLUGIN_ITEM_COUNTS);
}

void
GameCore_SetItemOps(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int ops)
{
    char actions[5][32];
    int x;
    int z;
    struct World* const world = items_at(core, at, &x, &z);
    int const index = World_ObjStackFind(world, x, z, at.level, obj);

    if( index < 0 )
        return;
    World_ObjStackSetEnabledOps(world, index, ops);
    item_actions(core, obj, actions);
    World_ObjStackSetMenu(world, index, Configs_Obj(core->configs, obj)->name, actions);
}

void
GameCore_CustomiseItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int count,
    struct WorldEntity_ObjCustomise const* as)
{
    int x;
    int z;
    struct World* const world = items_at(core, at, &x, &z);
    int const index = World_ObjStackFindExact(world, x, z, at.level, obj, count);
    struct WorldEntity_ObjStack* item;

    if( index < 0 )
        return;
    item = World_EntityPoolGet(&world->entities.obj_stack, index);
    item->customised = as != NULL;
    if( !as )
    {
        item->custom_model = -1;
        item->custom_tint = -1;
        item->custom_recol_mask = 0;
        item->custom_retex_mask = 0;
        GameCore_UpdateItemModel(core, item);
        return;
    }
    if( as->model > -1 )
        item->custom_model = as->model;
    item->custom_tint = as->tint;
    for( int i = 0; i < as->recol_count; i++ )
        if( as->recol_index[i] >= 0 && as->recol_index[i] < WORLD_OBJSTACK_CUSTOM_SLOTS )
        {
            item->custom_recol[as->recol_index[i]] = (int16_t)as->recol_value[i];
            item->custom_recol_mask |= 1u << as->recol_index[i];
        }
    for( int i = 0; i < as->retex_count; i++ )
        if( as->retex_index[i] >= 0 && as->retex_index[i] < WORLD_OBJSTACK_CUSTOM_SLOTS )
        {
            item->custom_retex[as->retex_index[i]] = (int16_t)as->retex_value[i];
            item->custom_retex_mask |= 1u << as->retex_index[i];
        }
    GameCore_UpdateItemModel(core, item);
}

/* ---- effects ---- */

/* How long a graphic is there: as long as it moves, and its first frame is a cycle longer
 * (GameCore_SequenceFrameAt). */
static int
length_of(
    struct GameCore* core,
    int spotanim)
{
    int const seq = Configs_Spotanim(core->configs, spotanim)->seq;
    struct World_SeqInfo const* const info =
        seq >= 0 ? &Configs_Seq(core->configs, seq)->info : NULL;
    int cycles = !info || info->frame_delays ? 1 : 0;

    for( int i = 0; info && i < info->frame_count; i++ )
        cycles += info->frame_delays ? info->frame_delays[i] : 1;
    return cycles;
}

void
GameCore_AddGraphic(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktMapAnim const* graphic,
    int age)
{
    int const delay = graphic->delay - age;
    /* The cycles it has been there already. World counts the one in which a delay ends as its
     * first. */
    int const shown = delay > 0 ? 0 : graphic->delay > 0 && age > 0 ? 1 - delay : -delay;
    int length;
    int x;
    int z;
    struct World* const world = items_at(core, at, &x, &z);
    struct WorldEntity_Spotanim* it;
    int index;

    if( graphic->id == 65535 )
        return;
    length = length_of(core, graphic->id);
    if( age > 0 && shown >= length )
        return; /* it is over, unseen */
    x = x * 128 + 64;
    z = z * 128 + 64;
    index = World_SpotanimSpawn(
        world,
        GameWorld_NewId(core->world),
        at.level,
        x,
        z,
        World_HeightAt(world, x, z, at.level) - graphic->height,
        0,
        delay > 0 ? delay : 0,
        length);
    it = World_EntityPoolGet(&world->entities.spotanim, index);
    it->spotanim_id = graphic->id;
    it->active_cycle = shown;
    GameCore_UpdateGraphicModel(core, it);
    if( at.view == WORLDVIEW_ROOT )
        GameCore_TellPluginsGraphicPlayed(
            core,
            &(struct ToriRS_MapAnimEvent){ .tile_x = at.x,
                                           .tile_z = at.z,
                                           .level = at.level,
                                           .spotanim = graphic->id,
                                           .height = graphic->height,
                                           .delay = graphic->delay,
                                           .cycle = world->cycle });
}

/* A tile in 128ths, counted in the map in use, whatever view it is in. True: it is on a deck. */
static bool
effect_end(
    struct GameCore* core,
    int abs_x,
    int abs_z,
    int* out_x,
    int* out_z)
{
    int deck_x;
    int deck_z;

    *out_x = (abs_x - core->world->root->_base_tile_x) * 128 + 64;
    *out_z = (abs_z - core->world->root->_base_tile_z) * 128 + 64;
    return WorldviewRegistry_HomeViewForAbsTile(
               &core->world->views, abs_x, abs_z, &deck_x, &deck_z) != WORLDVIEW_ROOT;
}

/* It flies over the big map, also from deck to deck; an end that is on a deck goes with the
 * boat. */
static int
launch(
    struct GameCore* core,
    struct PktProjAnimSpecific const* p,
    int id,
    int from_height,
    int to_height)
{
    struct World* const root = core->world->root;
    int from_x;
    int from_z;
    int to_x;
    int to_z;
    bool const from_deck = effect_end(core, p->x, p->z, &from_x, &from_z);
    bool const to_deck = effect_end(core, p->dst_x, p->dst_z, &to_x, &to_z);
    int const index = World_ProjectileSpawn(
        root,
        id,
        p->level,
        p->dst_level,
        from_x,
        from_z,
        to_x,
        to_z,
        World_HeightAt(root, from_x, from_z, p->level) - from_height,
        from_height,
        to_height,
        p->start_delay,
        p->end_delay,
        p->peak,
        p->arc,
        p->target,
        p->source);

    ((struct WorldEntity_Projectile*)World_EntityPoolGet(&root->entities.projectile, index))
        ->spotanim_id = p->spotanim;
    if( from_deck )
        World_ProjectileSourceAboard(root, index, p->x, p->z);
    if( to_deck )
        World_ProjectileTargetAboard(root, index, p->dst_x, p->dst_z);
    core->seen_changed = true;
    return index;
}

void
GameCore_AddProjectile(
    struct GameCore* core,
    struct PktProjAnimSpecific const* projectile,
    int age)
{
    struct PktProjAnimSpecific p = *projectile;

    p.start_delay -= age;
    p.end_delay -= age;
    /* It has landed, unseen. */
    if( age > 0 && p.end_delay <= 0 )
        return;
    GameCore_UpdateProjectileModel(
        core,
        World_EntityPoolGet(
            &core->world->root->entities.projectile,
            launch(core, &p, GameWorld_NewId(core->world), p.src_height * 4, p.dst_height * 4)));
}

void
GameCore_AddScriptedProjectile(
    struct GameCore* core,
    struct GameWorldTile from,
    struct PktScriptedProjAdd const* s,
    int age)
{
    struct World* const root = core->world->root;
    struct PktProjAnimSpecific const p = {
        .level = from.level,
        .x = from.x,
        .z = from.z,
        .dst_level = s->target_level,
        .dst_x = s->target_x,
        .dst_z = s->target_z,
        .spotanim = s->spotanim,
        .start_delay = s->start_delay - age,
        .end_delay = s->end_delay - age,
        .target = s->target,
        .source = s->source,
    };
    int index;

    /* One for each slot, and it stays until it has ended. */
    if( World_ProjectileFindScriptedSlot(root, s->slot) >= 0 || (age > 0 && p.end_delay <= 0) )
        return;
    index = launch(core, &p, GameWorld_NewId(core->world), s->source_height, s->target_height);
    World_ProjectileMakeScripted(
        root,
        index,
        s->curve_h,
        s->curve_a,
        s->curve_t,
        s->source_offset_x,
        s->source_offset_z,
        s->target_offset_x,
        s->target_offset_z,
        s->slot);
    GameCore_UpdateProjectileModel(core, World_EntityPoolGet(&root->entities.projectile, index));
}

void
GameCore_ChangeScriptedProjectile(
    struct GameCore* core,
    struct PktScriptedProjChange const* c)
{
    struct World* const root = core->world->root;
    int const index = World_ProjectileFindScriptedSlot(root, c->slot);
    int x;
    int z;

    if( index < 0 )
        return;
    if( c->target_x != -1 )
    {
        bool const deck = effect_end(core, c->target_x, c->target_z, &x, &z);

        World_ProjectileScriptedRetarget(
            root,
            index,
            x,
            z,
            c->target_level,
            c->target_offset_x,
            c->target_offset_z,
            c->target_height,
            c->target);
        if( deck )
            World_ProjectileRetargetAboard(root, index, c->target_x, c->target_z);
    }
    if( c->freeze_cycles != -1 )
        World_ProjectileScriptedFreeze(root, index, c->freeze_cycles, c->delete_on_freeze_end != 0);
}

/* ---- the map ---- */

static void
want_zones(
    struct GameCore* core,
    int view)
{
    struct WorldAsk const* const ask = GameWorld_RequestedMap(core->world, view);
    struct WorldStreamWindow const at = WorldAsk_Window(ask);
    struct MapWindow const window = {
        .base_x = at.base_x,
        .base_z = at.base_z,
        .side = at.side,
        .middle_x = ask->zone_x,
        .middle_z = ask->zone_z,
    };

    _Static_assert((int)MAP_VIEWS_MAX == (int)WORLDVIEW_MAX, "the same views");
    MapLoading_WantMap(&core->maps, view, &window, core->steps);
}

void
GameCore_WantWorldWindow(
    struct GameCore* core,
    struct WorldAsk* ask)
{
    int const view = ask->view;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    GameCore_DropWorldWindow(core, view);
    /* The server's camera was for the map before: what it says from now on is for this one. (The
     * real client: client.java 4637.) */
    if( view == WORLDVIEW_ROOT )
        CamScript_Rebase(&core->camera.server);
    ask->lowmem = core->revision->lowmem;
    /* Of a deck every level is built. */
    ask->lowmem.build_current_level &= view == WORLDVIEW_ROOT;
    ask->lowmem_level = me ? me->grid_position.level : 0;
    ask->loc_occluders_off = core->rules.features.loc_occluders_off;
    ask->ground_decor_blocks_inactive = core->rules.features.ground_decor_blocks_inactive;
    WorldAsk_TakeVarps(ask, &core->varps);
    GameCore_SnapshotItemsForPlugins(core);
    GameWorld_RequestMap(core->world, ask);
    want_zones(core, view);
    GameCore_TellPluginsItemsRemoved(core);
    /* A deck that has moved: World has an empty map there until this one is in. */
    if( !GameWorld_HasMap(core->world, view) )
    {
        GameCore_FreeZones(core, view);
        GameCore_DropPendingLocs(core, view);
    }
    core->world_windows[view] = CreateTask_WorldWindow(core, view);
    GameCoreScheduler_Start(core->scheduler, core->world_windows[view]);
}

void
GameCore_InstallWorldWindow(
    struct GameCore* core,
    int view,
    struct RegionBuild* made,
    struct DrawnMap* drawn)
{
    struct GameWorld* const w = core->world;
    struct RS_LocChange change;
    int count;
    struct RS_LocChange* const multilocs = RegionBuild_TakeMultilocs(made, &count);
    int const was_x = w->root->_base_tile_x;
    int const was_z = w->root->_base_tile_z;
    struct PlayedLoc* played;
    int played_count;

    GameCore_HandleWorldEvents(core); /* of the old map */
    played_count = GameCore_TakePlayedLocs(core, view, &played);
    GameCore_SnapshotItemsForPlugins(core);
    GameWorld_InstallMap(w, view, RegionBuild_World(made), multilocs, count);
    GameCore_TellPluginsItemsRemoved(core);
    RegionBuild_SetInstalled(made, w->views.views[view].world);
    /* What the map before had already of its zones goes on. */
    core->drawn[view] = drawn;
    GameCore_DropPendingLocs(core, view);
    for( int zone = 0; zone < drawn->side * drawn->side; zone++ )
        if( drawn->zones[zone].group )
            GameCore_ShowMovingLocs(core, view, made, zone);
    if( view == WORLDVIEW_ROOT )
    {
        GameCore_ShiftCamera(core, w->root->_base_tile_x - was_x, w->root->_base_tile_z - was_z);
        GameCore_ShiftMiniMap(core, w->root->_base_tile_x - was_x, w->root->_base_tile_z - was_z);
        GameCore_CloseMenu(core); /* its rows name tiles of the old map */
        GameCore_TellPluginsMapChanged(core);
    }
    GameCore_TellScriptsMapChanged(core, view); /* the others tell of themselves */
    /* It is as the cache has it. What packets have changed since, first; then what varps have, for
     * it was made by those of the rebuild packet; then what waited for it. */
    while( GameWorld_NextStandingLoc(w, view, &change) )
        place_loc(core, view, &change, -1);
    turn_locs(core, view, -1);
    GameCore_PlayLocsAgain(core, played, played_count);
    GameCore_ApplyWaitingPackets(core, view);
    GameCore_HandleWorldEvents(core);
    core->seen_changed = true;
    if( view == WORLDVIEW_ROOT )
        SESSION_SEND(
            core->session, net_out_map_build_complete(net->rev, net->random_out, buf, sizeof(buf)));
    /* step 8: the menu closes */
}

/* ---- time ---- */

void
GameCore_StepWorld(struct GameCore* core)
{
    struct RS_LocChange change;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);
    int steps_left;
    int view;
    int until;

    GameCore_LogSlowMaps(core);
    GameCore_HandleWorldEvents(core); /* what it steps by is there */
    GameCore_UpdateScriptedPaths(core);
    steps_left = me ? me->pathing.route_length : 0;
    GameWorld_Step(core->world);
    GameCore_StepBoats(core);
    if( me && me->pathing.route_length != steps_left )
        GameCore_TellScriptsPlayerMoved(core); /* he took one: v3's world says nothing of it */
    GameCore_StepHeldItems(core);
    while( GameWorld_NextExpiredLoc(core->world, &view, &change, &until) )
        place_loc(core, view, &change, until);
    GameCore_HandleWorldEvents(core);
}

void
GameCore_ClearWorld(struct GameCore* core)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        GameCore_DropWorldWindow(core, view);
        GameCore_FreeZones(core, view);
    }
    core->picture.world = NULL; /* what it lists has gone, and nobody points at it any more */
    core->locs_to_come_count = 0;
    core->hands_count = 0;
    GameCore_ForgetLateGraphics(core);
    core->with_depth = false;
    GameCore_ForgetBoats(core);
    MapLoading_Clear(&core->maps);
    GameWorld_Clear(core->world);
    RS_NpcUpdateOrigin_Forget(&core->npc_origin);
    World_SetFeatures(core->world->root, &core->rules.features);
    if( core->scene )
        GameCamera_Reset(&core->camera, &core->rules.camera);
}

void
GameCore_DigestWorld(
    struct GameCore const* core,
    struct Digest* digest,
    FILE* dump)
{
    struct GameWorld const* const w = core->world;
    struct GameProtoRevTable const* const rev = core->revision->protocol;
    struct WorldAsk const* const map = GameWorld_MapInUse(w, WORLDVIEW_ROOT);
    struct WorldAsk const* const newest = GameCore_NewestMap(core);
    /* v3's word for both. */
    struct RS_RebuildRegion region = { .zone_x = newest ? newest->zone_x : -1,
                                       .zone_z = newest ? newest->zone_z : -1 };

    if( map && map->kind == WORLD_BUILD_INSTANCE )
        RS_RebuildRegion_KeepInstance(&region, map->templates, map->zone_x, map->zone_z);
    Digest_Set(digest, DIGEST_PLAYERS, Digest_Players(w->root, &w->sync, dump));
    if( rev->player_info_state_save )
        Digest_Set(digest, DIGEST_PLAYER_TABLE, Digest_PlayerTable(rev, dump));
    Digest_Set(digest, DIGEST_NPCS, Digest_Npcs(w->root, &w->sync, dump));
    Digest_Set(digest, DIGEST_ZONES, Digest_Zones(w->root, dump));
    Digest_Set(digest, DIGEST_SCENE, Digest_Scene(w->root, &region, map != NULL, dump));
}
