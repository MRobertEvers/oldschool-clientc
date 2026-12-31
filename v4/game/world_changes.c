/*
 * What can change of the world: one function for each kind (world_changes.h). It looks up what
 * World must know of a type, writes World, and tells whom else it concerns.
 */
#include "game/world_changes.h"

#include "compare/digest.h"
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/chat_lines_2004.h"
#include "game/core.h"
#include "game/entity_info_scratch.h"
#include "game/entity_model_changes.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_rebuild_region.h"
#include "game/rs_scene_frame.h"
#include "game/rs_server_state.h"
#include "game/sailing_changes.h"
#include "game/sound_changes.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "playerdata/friends.h"
#include "playerdata/variables.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "streams/rsprot_info.h"
#include "world/actor_changes.h"
#include "world/appearance_cache.h"
#include "world/boats.h"
#include "world/effects.h"
#include "world/entities.h"
#include "world/ground.h"
#include "world/items.h"
#include "world/map/heightmap.h"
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
get_protocol(struct GameCore* core)
{
    return core->protocol;
}

void
GameCore_HandleWorldEvents(struct GameCore* core)
{
    struct GameWorldEvent event;
    int seq;

    while( GameWorld_NextEvent(core->world, &event) )
        if( event.kind == WORLD_NEEDS_SEQUENCE )
            GameWorld_SetSequenceInfo(
                core->world, event.id, &Configs_Seq(core->configs, event.id)->info);
        else if( event.kind == WORLD_NPC_REMOVED )
            GameCore_NotifyPluginsNpcRemoved(core, event.npc);
        else if( event.kind == WORLD_SEQUENCE_SOUND_DUE )
            GameCore_PlaySequenceSound(core, event.id, event.frame, event.view, event.x, event.z);
        else if( GameCore_FindSpotanimSequence(core, event.id, &seq) )
        {
            if( seq >= 0 )
                GameWorld_SetSequenceInfo(core->world, seq, &Configs_Seq(core->configs, seq)->info);
            GameWorld_SetGraphicSequence(core->world, event.id, seq);
        }
    /* step 5: Scene: is given back what EntityModels_TakeUnused says */
}

/* ---- types that varps choose ---- */

/* What npc `id` is now, or -1: it is not to be seen. `*turns`: `varp`, or for -1 any varp, has a
 * say in it. */
static int
resolve_npc_transform(
    struct GameCore* core,
    int id,
    int varp,
    bool* turns)
{
    for( int i = 0; i < TORIRS_NPC_MULTI_MAX_DEPTH && id >= 0; i++ )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(core->configs, id);
        struct VarpTransform const transform = { .ids = type->transforms,
                                                 .count = type->transform_count,
                                                 .varbit = type->transform_varbit,
                                                 .varp = type->transform_varp };
        int next;

        if( type->transform_count <= 0 )
            return id;
        *turns |= varp < 0 || PlayerData_IsTransformOfVarp(core->player_data, &transform, varp);
        next = PlayerData_ResolveTransform(core->player_data, &transform);
        if( next == id )
            return id;
        id = next < 0 ? -1 : next;
    }
    return id;
}

static int
resolve_loc_transform(
    struct GameCore* core,
    int id,
    int varp,
    bool* turns)
{
    for( int i = 0; i < CHAIN_MOST; i++ )
    {
        struct ToriRS_Location const* const type = Configs_Loc(core->configs, id);
        struct VarpTransform const transform = { .ids = type->transforms,
                                                 .count = type->transform_count,
                                                 .varbit = type->transform_varbit,
                                                 .varp = type->transform_varp };
        int next;

        if( type->transform_count <= 0 )
            return id;
        *turns |= varp < 0 || PlayerData_IsTransformOfVarp(core->player_data, &transform, varp);
        next = PlayerData_ResolveTransform(core->player_data, &transform);
        if( next < 0 || next == id )
            return next;
        id = next;
    }
    return -1;
}

/* ---- players and npcs: what Actors asks of their types ---- */

/* The outer type has the size and how it stands and walks; what is shown of it, the name and the
 * options. */
static void
fill_npc_type_facts(
    struct GameCore* core,
    int id,
    int outer,
    struct RS_EntityNpcType* out)
{
    struct ToriRS_Npctype const* type;
    struct ToriRS_NpcEntityFacts f;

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
}

int
GameCore_ResolveNpcTransform(
    struct GameCore* core,
    int id)
{
    bool turns = false;

    return resolve_npc_transform(core, id, -1, &turns);
}

/* Which splat is drawn is a varp's to choose, and it says how long. */
static void
find_hitsplat_timing(
    struct GameCore* core,
    int type,
    struct ActorAnswer* out)
{
    struct RS_Hitsplats const* const splats = Configs_Hitsplats(core->configs);
    int const drawn =
        RS_Hitsplats_ResolveType(splats, PlayerData_GetVarps(core->player_data), type);

    out->duration = RS_Hitsplats_DurationFor(splats, drawn >= 0 ? drawn : type);
    out->policy = RS_Hitsplats_SlotPolicyFor(splats, drawn >= 0 ? drawn : type);
}

static void
answer_actor_questions(struct GameCore* core)
{
    struct ActorQuestion q;

    while( Actors_NextQuestion(core->actors, &q) )
    {
        struct ActorAnswer answer = { 0 };

        if( q.kind == QUESTION_SHOWN_NPC )
            answer.shown = GameCore_ResolveNpcTransform(core, q.type);
        else if( q.kind == QUESTION_NPC_TYPE )
            fill_npc_type_facts(core, q.type >= 0 ? q.type : INT32_MAX, q.outer, &answer.npc);
        else if( q.kind == QUESTION_HITSPLAT )
            find_hitsplat_timing(core, q.type, &answer);
        else
            answer.duration =
                RS_Healthbars_TypeFor(Configs_Healthbars(core->configs), q.type)->persist_cycles;
        Actors_SetAnswer(core->actors, &answer);
    }
}

/* ---- players and npcs: whom it concerns what a packet did ---- */

static void
request_player_model(
    struct GameCore* core,
    struct WorldEntity_Player const* player)
{
    GameCore_UpdatePlayerModel(
        core, player, GameCore_ResolveNpcTransform(core, player->transmog_npc_id));
}

static void
handle_player_note(
    struct GameCore* core,
    struct ActorNote const* n)
{
    int const at = GameWorld_FindPlayerIndex(core->world, n->number);
    bool const is_me = n->number == GameWorld_LocalPid(core->world);

    if( n->kind == PLAYER_APPEARANCE_CHANGED && at >= 0 )
        request_player_model(core, GameWorld_GetPlayer(core->world, at));
    if( n->kind == PLAYER_APPEARANCE_CHANGED && is_me && n->text[0] )
    {
        GameCore_NotifyScriptsPlayerName(core, n->text);
        GameCore_SetPlayerName(core, n);
    }
    if( n->kind == PLAYER_SEQUENCE_STARTED )
        GameCore_AddSequenceItems(core, n->number, n->sequence);
    if( n->kind == PLAYER_GRAPHIC_ATTACHED && at >= 0 )
        GameCore_UpdateActorSpotanimModels(core, false, at);
    if( n->kind == PLAYER_CHAT_LINE )
    {
        GameCore_AddPlayerChat(core, n);
        GameCore_NotifyPluginsChatLine(
            core, n->chat_type, n->sender_name ? n->sender_name : "Player", n->text);
    }
}

static void
handle_npc_note(
    struct GameCore* core,
    struct ActorNote const* n)
{
    int const at = GameWorld_FindNpcIndex(core->world, n->number);
    struct WorldEntity_NPC const* const npc = at >= 0 ? GameWorld_GetNpc(core->world, at) : NULL;

    if( (n->kind == NPC_CREATED || n->kind == NPC_TYPE_CHANGED ||
         n->kind == NPC_BODY_OVERRIDE_CHANGED) &&
        npc )
        GameCore_UpdateNpcModel(core, npc);
    if( (n->kind == NPC_TYPE_CHANGED || n->kind == NPC_HEAD_OVERRIDE_CHANGED) && npc )
        GameCore_UpdateActiveNpcHeads(core, npc);
    if( n->kind == NPC_TYPE_CHANGED )
        GameCore_NotifyPluginsNpcAdded(core, n->npc);
    if( n->kind == NPC_GRAPHIC_ATTACHED && npc )
        GameCore_UpdateActorSpotanimModels(core, true, at);
    if( n->kind == NPC_ADDED )
    {
        GameCore_NotifyScriptsNpcAdded(core, n->npc);
        GameCore_NotifyPluginsNpcSpawned(core, n->npc);
    }
    if( n->kind == NPC_REMOVED )
        GameCore_NotifyScriptsNpcRemoved(core, n->number);
}

static struct ActorsRules
make_actors_rules(struct GameCore* core)
{
    return (struct ActorsRules){
        .rev = get_protocol(core),
        .friends = PlayerData_GetFriends(core->player_data),
        .staff_mod_level = Session_Player(core->session).staff_mod_level,
        .formats_display_names = core->interface && Interface_HasGameframe(core->interface),
    };
}

static void
apply_player_ops(
    struct GameCore* core,
    struct RsprotInfoOp const* ops,
    int count)
{
    struct ActorsRules const rules = make_actors_rules(core);
    struct ActorNote note;

    Actors_BeginPlayers(core->actors, core->world, &rules, ops, count);
    answer_actor_questions(core);
    Actors_ApplyPacket(core->actors);
    while( Actors_NextNote(core->actors, &note) )
        handle_player_note(core, &note);
}

/* Has the server said where the map is? Before that no tile means anything, and nobody is let
 * in. */
static bool
has_map_position(struct GameCore const* core)
{
    return GameWorld_HasMap(core->world, WORLDVIEW_ROOT) ||
           GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT);
}

void
GameCore_ApplyPlayerInfo(
    struct GameCore* core,
    uint8_t const* info,
    int length)
{
    struct GameProtoRevTable const* const rev = get_protocol(core);
    struct EntityInfoReader const reader = { .read = rev->player_info_read,
                                             .state_size = rev->player_info_state_size,
                                             .state_save = rev->player_info_state_save,
                                             .state_load = rev->player_info_state_load };
    struct RsprotInfoList list = { 0 };
    struct RsprotInfoOp* ops;
    int count;

    if( length <= 0 || !has_map_position(core) )
        return;
    EntityInfoScratch_Borrow(&core->info_lists.player, &list);
    count = EntityInfoScratch_Read(&core->info_lists.player, &list, &reader, info, length);
    ops = list.ops;
    if( !rev->player_info_state_size ) /* the stream of 2004 */
    {
        int tracked_count;
        int const* const tracked = GameWorld_GetTrackedPlayers(core->world, &tracked_count);

        if( !core->appearance_cache )
            core->appearance_cache = AppearanceCache_New();
        count = AppearanceCache_CompletePacket(
            core->appearance_cache, tracked, tracked_count, &ops, count);
    }
    apply_player_ops(core, ops, count);
    GameCore_ShowPublicChat(core);
    EntityInfoScratch_Release(&core->info_lists.player, &list);
    GameCore_NotifyScriptsPlayerMoved(core);
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
    GameCore_UpdateMiniMapLevel(core);
}

/* As a PLAYER_INFO that moves him and keeps the others. */
void
GameCore_PlaceLocalPlayer(
    struct GameCore* core,
    int x,
    int z,
    int level)
{
    struct RsprotInfoOp* ops;
    int others;
    int count = 3;

    (void)GameWorld_GetTrackedPlayers(core->world, &others);
    ops = ToriMem_Calloc(ToriMem_Session(), (size_t)(3 + 2 * others), sizeof(*ops));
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
    apply_player_ops(core, ops, count);
    ToriMem_Free(ToriMem_Session(), ops);
}

/* A block that recolours an npc has as many colours as the npc's type: that is not in the
 * packet. */
static int
count_npc_colours(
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
        struct WorldEntity_NPC const* const npc =
            GameWorld_FindNpc(w, GameWorld_GetTrackedNpcSlot(w, GameWorld_GetPacketView(w), old));

        if( !npc || npc->base_npc_id < 0 )
            return 0; /* an npc that was never told of: nothing says how many, and the reader stops
                       */
        id = npc->base_npc_id;
    }
    if( id >= 0 )
    {
        *out_colours = Configs_Npc(core->configs, id)->recolor_count;
        *out_textures = Configs_Npc(core->configs, id)->retexture_count;
    }
    return 1;
}

void
GameCore_ApplyNpcInfo(
    struct GameCore* core,
    struct PktNpcInfo const* info)
{
    struct GameProtoRevTable const* const rev = get_protocol(core);
    struct EntityInfoReader const reader = { .npc_read = info->large ? rev->npc_info_read_large
                                                                     : rev->npc_info_read,
                                             .lengths = count_npc_colours,
                                             .lengths_ctx = core };
    struct RsprotInfoList list = { 0 };
    struct ActorsRules const rules = make_actors_rules(core);
    struct ActorNote note;
    int count;

    if( info->length <= 0 || !has_map_position(core) )
        return;
    EntityInfoScratch_Borrow(&core->info_lists.npc, &list);
    count = EntityInfoScratch_Read(&core->info_lists.npc, &list, &reader, info->data, info->length);
    Actors_BeginNpcs(
        core->actors, core->world, &rules, GameWorld_GetPacketView(core->world), list.ops, count);
    answer_actor_questions(core);
    Actors_ApplyPacket(core->actors);
    while( Actors_NextNote(core->actors, &note) )
        handle_npc_note(core, &note);
    EntityInfoScratch_Release(&core->info_lists.npc, &list);
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
}

void
GameCore_ClearEntities(struct GameCore* core)
{
    struct GameWorld* const w = core->world;
    int const view = GameWorld_GetPacketView(w);

    struct Wev const* boat;

    while( (boat = GameWorld_GetBoatInView(w, view, 0)) )
        GameCore_RemoveBoat(core, boat->id);
    GameWorld_RemoveNpcsInView(w, view);
    GameWorld_ResetPacketView(w);
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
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
    GameWorld_PlayPlayerSequence(core->world, pid, seq, delay);
    GameCore_AddSequenceItems(core, pid, seq);
    GameCore_HandleWorldEvents(core);
}

void
GameCore_AnimateNpc(
    struct GameCore* core,
    int slot,
    int seq,
    int delay)
{
    GameWorld_PlayNpcSequence(core->world, slot, seq, delay);
    GameCore_HandleWorldEvents(core);
}

/* RESET_ANIMS. (The real client: client.java 2103.) */
void
GameCore_ResetAnimations(struct GameCore* core)
{
    GameWorld_StopSequencesInView(core->world, GameWorld_GetPacketView(core->world));
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
}

void
GameCore_SetActorSpotanim(
    struct GameCore* core,
    bool npc,
    struct PktEntitySpotanimSpecific const* g)
{
    struct AttachedGraphic const graphic = {
        .slot = g->slot, .id = g->id, .height = g->height, .delay = g->delay
    };
    int const at = npc ? GameWorld_FindNpcIndex(core->world, g->index)
                       : GameWorld_FindPlayerIndex(core->world, g->index);

    (npc ? GameWorld_AttachGraphicToNpc
         : GameWorld_AttachGraphicToPlayer)(core->world, g->index, &graphic);
    if( at >= 0 )
        GameCore_UpdateActorSpotanimModels(core, npc, at);
    GameCore_HandleWorldEvents(core);
}

void
GameCore_SetNpcHeadIcon(
    struct GameCore* core,
    struct PktNpcHeadiconSpecific const* icon)
{
    struct WorldEntity_NPC const* const npc = GameWorld_FindNpc(core->world, icon->npc_index);
    struct ToriRS_Npctype const* type;
    int group[NPC_HEAD_ICONS];
    int sprite[NPC_HEAD_ICONS];

    if( icon->slot < 0 || icon->slot >= NPC_HEAD_ICONS || !npc )
        return;
    type = Configs_Npc(core->configs, npc->npc_id);
    for( int i = 0; i < NPC_HEAD_ICONS; i++ )
    {
        group[i] = npc->headicon_custom ? npc->headicon_group[i] : type->head_icon_group[i];
        sprite[i] = npc->headicon_custom ? npc->headicon_index[i] : type->head_icon_index[i];
    }
    group[icon->slot] = icon->group;
    sprite[icon->slot] = icon->index;
    GameWorld_SetNpcHeadIcons(core->world, icon->npc_index, group, sprite);
}

/* ---- locs ---- */

/* The map in use has only the player's level ([lowmem] loc_change_other_level=ignore). */
static bool
is_change_on_unloaded_level(
    struct GameCore const* core,
    int view,
    int level)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    return core->revision->lowmem.loc_change_other_level_ignored && view == WORLDVIEW_ROOT && me &&
           me->grid_position.level != level;
}

/* `c`: a tile of the map in use, and the cache's level. */
static void
replace_loc(
    struct GameCore* core,
    int view,
    struct RS_LocChange const* c,
    int until)
{
    struct World const* const world = GameWorld_GetMap(core->world, view);
    struct WorldEntity_Scenery const* const old =
        GameWorld_FindLoc(core->world, view, c->x, c->z, c->level, c->shape);
    struct ToriRS_Location old_type;
    struct ToriRS_Location type;
    struct PlacedLoc placed;
    bool turns = false;
    int const shown = c->loc_id >= 0 ? resolve_loc_transform(core, c->loc_id, -1, &turns) : -1;
    struct MinimapLocChange const was = {
        old ? old->shape : 0,
        old ? old->angle : 0,
        old ? GameCore_GetShownLocType(core, old->loc_id, old->shown_loc_id, &old_type) : NULL
    };
    struct MinimapLocChange const now = {
        c->shape,
        c->angle,
        shown >= 0 ? GameCore_GetShownLocType(core, c->loc_id, shown, &type) : NULL
    };

    struct PluginLoc const old_loc = { old ? old->loc_id : -1, was.shape, was.angle };

    if( is_change_on_unloaded_level(core, view, c->level) )
    {
        GameWorld_RecordLocChange(core->world, view, c, until);
        return;
    }
    GameWorld_PlaceLoc(core->world, view, c, was.type, now.type, turns, until, &placed);
    GameCore_ReplaceLocModel(core, view, c, &placed);
    for( int i = 0; i < placed.count; i++ )
    {
        GameCore_UpdateLocModel(
            core, view, placed.pool_index[i], &type, i, placed.removed_count > 0);
    }
    core->picture_dirty = true;
    GameCore_InvalidateBoatFootprint(core, view);
    if( view == WORLDVIEW_ROOT )
    {
        GameCore_ReplaceLocSound(
            core, c->x, c->z, c->level, c->angle, placed.count > 0 ? &type : NULL);
        GameCore_UpdateMiniMapLoc(core, c->x, c->z, c->level, &was, &now);
        GameCore_NotifyPluginsLocChanged(
            core,
            c->x,
            c->z,
            c->level,
            old_loc,
            (struct PluginLoc){ c->loc_id, c->shape, c->angle });
    }
    if( placed.count > 0 )
        GameCore_NotifyScriptsLocAdded(core, world, GameWorld_GetLoc(world, placed.pool_index[0]));
}

/* The tile in the map in use. */
static struct World const*
find_tile_in_map(
    struct GameCore* core,
    struct GameWorldTile at,
    int* out_x,
    int* out_z)
{
    struct World const* const world = GameWorld_GetMap(core->world, at.view);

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
    struct World const* const world = find_tile_in_map(core, at, &x, &z);

    RS_LocChange_Fill(
        &c, x, z, Ground_GetLocCacheLevel(world, x, z, at.level), loc, shape, angle, ops, text);
    replace_loc(core, at.view, &c, -1);
}

void
GameCore_MergeLocWithPlayer(
    struct GameCore* core,
    struct GameWorldTile at,
    struct PktLocMerge const* merge,
    int age)
{
    int const from = merge->start - age;
    int const until = merge->end - age;
    int x;
    int z;
    struct World const* const world = find_tile_in_map(core, at, &x, &z);

    if( until > 0 )
        GameWorld_HideLoc(
            core->world,
            at.view,
            x,
            z,
            Ground_GetLocCacheLevel(world, x, z, at.level),
            merge->info >> 2,
            from,
            until);
    GameWorld_AttachLocToPlayer(
        core->world,
        merge->pid,
        &(struct AttachedLoc){ .loc = merge->loc_id,
                               .shape = merge->info >> 2,
                               .angle = merge->info & 3,
                               .from = from,
                               .until = until });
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
    count = GameWorld_ListZoneResets(core->world, zone, back);
    GameCore_NotifyPluginsItemsRemoved(core);
    for( int i = 0; i < count; i++ )
        replace_loc(core, zone.view, &back[i], -1);
    ToriMem_Free(ToriMem_Scene(), back);
    GameCore_InvalidateGroundLabels(core);
}

/* The locs of a map that are something else than they were, by `varp`, or -1: by any. */
static void
update_transformed_locs(
    struct GameCore* core,
    int view,
    int varp)
{
    struct RS_LocChange c; /* replace_loc writes World's own anew */

    for( int i = 0; GameWorld_GetMultiloc(core->world, view, i, &c); i++ )
    {
        struct WorldEntity_Scenery const* old;
        bool turns = false;
        int const now = resolve_loc_transform(core, c.loc_id, varp, &turns);

        if( !turns )
            continue;
        old = GameWorld_FindLoc(core->world, view, c.x, c.z, c.level, c.shape);
        if( now != (old ? old->shown_loc_id : -1) )
            replace_loc(core, view, &c, -1);
    }
}

/* ---- varps ---- */

static void
update_transformed_npcs(
    struct GameCore* core,
    int varp)
{
    struct WorldEntity_NPC const* npc;

    for( int i = -1; (npc = GameWorld_NextNpc(core->world, &i)); )
    {
        struct RS_EntityNpcType facts;
        bool turns = false;
        int const now = resolve_npc_transform(core, npc->base_npc_id, varp, &turns);
        int const shown = now >= 0 ? now : npc->base_npc_id;
        bool const is_another = npc->npc_id != shown;

        if( !turns )
            continue;
        if( is_another )
            fill_npc_type_facts(core, shown, npc->base_npc_id, &facts);
        Actors_ChangeNpcType(core->world, i, shown, now < 0, is_another ? &facts : NULL);
        if( !is_another )
            continue;
        GameCore_UpdateNpcModel(core, npc);
        GameCore_UpdateActiveNpcHeads(core, npc);
        GameCore_NotifyPluginsNpcAdded(core, npc);
    }
}

/* Those who are drawn as an npc that varps choose. */
static void
update_transformed_players(
    struct GameCore* core,
    int varp)
{
    struct WorldEntity_Player const* player;

    for( int i = -1; (player = GameWorld_NextPlayer(core->world, &i)); )
    {
        bool turns = false;

        (void)resolve_npc_transform(core, player->transmog_npc_id, varp, &turns);
        if( turns )
            request_player_model(core, player);
    }
}

void
GameCore_UpdateWorldForVarp(
    struct GameCore* core,
    int varp)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( GameWorld_HasMap(core->world, view) )
            update_transformed_locs(core, view, varp);
    update_transformed_npcs(core, varp);
    update_transformed_players(core, varp);
    GameCore_HandleWorldEvents(core);
}

/* ---- ground items ---- */

/* A deck's tiles are no places of the world that a script could name. */
static void
notify_scripts_of_tile_items(
    struct GameCore* core,
    struct GameWorldTile at)
{
    if( at.view == WORLDVIEW_ROOT )
        GameCore_NotifyScriptsItemsChanged(core, at.x, at.z, at.level);
}

static void
notify_plugins_of_item(
    struct GameCore* core,
    struct GameWorldTile at,
    int item,
    enum PluginItemChange change)
{
    if( at.view == WORLDVIEW_ROOT )
        GameCore_NotifyPluginsItemChanged(
            core, GameWorld_GetItem(GameWorld_GetRootMap(core->world), item), change);
}

static void
update_item_model(
    struct GameCore* core,
    int view,
    int item)
{
    GameCore_UpdateItemModel(core, GameWorld_GetItem(GameWorld_GetMap(core->world, view), item));
}

static void
copy_item_actions(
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
    int place;

    core->picture_dirty = true;
    if( item->count <= 0 )
        return;
    copy_item_actions(core, item->obj_id, actions);
    place = GameWorld_AddItem(
        core->world,
        at,
        &(struct GroundItem){
            .obj = item->obj_id,
            .count = item->count,
            .name = Configs_Obj(core->configs, item->obj_id)->name,
            .actions = actions,
            .public_at =
                item->time_until_public > 0 ? now + item->time_until_public * CYCLES_A_TICK : -1,
            .removed_at =
                item->time_until_despawn > 0 ? now + item->time_until_despawn * CYCLES_A_TICK : -1,
            .owner = item->ownership_type,
            .stays_private = item->never_becomes_public,
        });
    update_item_model(core, at.view, place);
    notify_scripts_of_tile_items(core, at);
    notify_plugins_of_item(core, at, place, PLUGIN_ITEM_ADDED);
}

/* One of that kind: the oldest. */
void
GameCore_RemoveItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj)
{
    int const item = GameWorld_FindItemIndex(core->world, at, obj, -1);

    core->picture_dirty = true;
    if( item < 0 )
        return;
    notify_plugins_of_item(core, at, item, PLUGIN_ITEM_REMOVED);
    GameWorld_RemoveItem(core->world, at.view, item);
    notify_scripts_of_tile_items(core, at);
}

void
GameCore_SetItemCount(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int old_count,
    int count)
{
    int const item = GameWorld_FindItemIndex(core->world, at, obj, old_count);

    core->picture_dirty = true;
    if( item < 0 )
        return;
    GameWorld_SetItemCount(core->world, at.view, item, count);
    update_item_model(core, at.view, item);
    notify_scripts_of_tile_items(core, at);
    notify_plugins_of_item(core, at, item, PLUGIN_ITEM_COUNT_CHANGED);
}

void
GameCore_SetItemOps(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int ops)
{
    char actions[5][32];
    int const item = GameWorld_FindItemIndex(core->world, at, obj, -1);

    core->picture_dirty = true;
    if( item < 0 )
        return;
    copy_item_actions(core, obj, actions);
    GameWorld_SetItemOps(
        core->world, at.view, item, ops, Configs_Obj(core->configs, obj)->name, actions);
}

void
GameCore_CustomiseItem(
    struct GameCore* core,
    struct GameWorldTile at,
    int obj,
    int count,
    struct WorldEntity_ObjCustomise const* as)
{
    int const item = GameWorld_FindItemIndex(core->world, at, obj, count);

    core->picture_dirty = true;
    if( item < 0 )
        return;
    GameWorld_SetItemAppearance(core->world, at.view, item, as);
    update_item_model(core, at.view, item);
}

/* ---- effects ---- */

/* How long a graphic is there: as long as it moves, and its first frame is a cycle longer
 * (GameCore_CalculateSequenceFrame). */
static int
measure_graphic_duration(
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
GameCore_AddSpotanim(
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
    int place;

    core->picture_dirty = true;
    if( graphic->id == 65535 )
        return;
    length = measure_graphic_duration(core, graphic->id);
    if( age > 0 && shown >= length )
        return; /* it is over, unseen */
    place = GameWorld_AddGroundGraphic(
        core->world,
        at,
        &(struct GroundGraphic){ .graphic = graphic->id,
                                 .height = graphic->height,
                                 .delay = delay > 0 ? delay : 0,
                                 .length = length,
                                 .shown = shown });
    GameCore_UpdateSpotanimModel(
        core, GameWorld_GetGraphic(GameWorld_GetMap(core->world, at.view), place));
    if( at.view == WORLDVIEW_ROOT )
        GameCore_NotifyPluginsSpotanimPlayed(
            core,
            &(struct ToriRS_MapAnimEvent){ .tile_x = at.x,
                                           .tile_z = at.z,
                                           .level = at.level,
                                           .spotanim = graphic->id,
                                           .height = graphic->height,
                                           .delay = graphic->delay,
                                           .cycle = GameWorld_GetRootMap(core->world)->cycle });
}

void
GameCore_AddProjectile(
    struct GameCore* core,
    struct PktProjAnimSpecific const* projectile,
    int age)
{
    struct PktProjAnimSpecific const* const p = projectile;
    struct ProjectilePath const shot = {
        .graphic = p->spotanim,
        .from_x = p->x,
        .from_z = p->z,
        .from_level = p->level,
        .from_height = p->src_height * 4,
        .to_x = p->dst_x,
        .to_z = p->dst_z,
        .to_level = p->dst_level,
        .to_height = p->dst_height * 4,
        .start = p->start_delay - age,
        .end = p->end_delay - age,
        .peak = p->peak,
        .arc = p->arc,
        .source = p->source,
        .target = p->target,
    };

    /* It has landed, unseen. */
    if( age > 0 && shot.end <= 0 )
        return;
    core->picture_dirty = true;
    GameCore_UpdateProjectileModel(
        core, GameWorld_GetProjectile(core->world, GameWorld_AddProjectile(core->world, &shot)));
}

void
GameCore_AddScriptedProjectile(
    struct GameCore* core,
    struct GameWorldTile from,
    struct PktScriptedProjAdd const* s,
    int age)
{
    struct ProjectilePath const shot = {
        .graphic = s->spotanim,
        .from_x = from.x,
        .from_z = from.z,
        .from_level = from.level,
        .from_height = s->source_height,
        .to_x = s->target_x,
        .to_z = s->target_z,
        .to_level = s->target_level,
        .to_height = s->target_height,
        .start = s->start_delay - age,
        .end = s->end_delay - age,
        .source = s->source,
        .target = s->target,
    };
    struct ProjectileScripts const scripts = {
        .slot = s->slot,
        .along = s->curve_h,
        .across = s->curve_a,
        .up = s->curve_t,
        .from_offset_x = s->source_offset_x,
        .from_offset_z = s->source_offset_z,
        .to_offset_x = s->target_offset_x,
        .to_offset_z = s->target_offset_z,
    };
    int const at = age > 0 && shot.end <= 0
                       ? -1
                       : GameWorld_AddScriptedProjectile(core->world, &shot, &scripts);

    if( at < 0 )
        return;
    core->picture_dirty = true;
    GameCore_UpdateProjectileModel(core, GameWorld_GetProjectile(core->world, at));
}

void
GameCore_ChangeScriptedProjectile(
    struct GameCore* core,
    struct PktScriptedProjChange const* c)
{
    struct ProjectilePath const to = {
        .to_x = c->target_x,
        .to_z = c->target_z,
        .to_level = c->target_level,
        .to_height = c->target_height,
        .target = c->target,
    };

    if( c->target_x != -1 )
        GameWorld_RetargetProjectile(
            core->world, c->slot, &to, c->target_offset_x, c->target_offset_z);
    if( c->freeze_cycles != -1 )
        GameWorld_FreezeProjectile(
            core->world, c->slot, c->freeze_cycles, c->delete_on_freeze_end != 0);
}

/* ---- the map ---- */

static void
request_map_loading(
    struct GameCore* core,
    int view)
{
    struct WorldAsk const* const ask = GameWorld_GetRequestedMap(core->world, view);
    struct WorldStreamWindow const at = WorldAsk_Window(ask);
    struct MapWindow const window = {
        .base_x = at.base_x,
        .base_z = at.base_z,
        .side = at.side,
        .center_x = ask->zone_x,
        .center_z = ask->zone_z,
    };

    _Static_assert((int)MAP_VIEWS_MAX == (int)WORLDVIEW_MAX, "the same views");
    MapLoading_RequestMap(&core->map_loading, view, &window, core->step_count);
}

bool
GameCore_HasRoomForTwoMaps(struct GameCore const* core)
{
    return !core->config.low_memory && core->revision->profile.memory.world_ahead_mb > 0;
}

void
GameCore_RequestMap(
    struct GameCore* core,
    struct WorldAsk* ask)
{
    int const view = ask->view;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    GameCore_CancelMapLoading(core, view);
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
    WorldAsk_TakeVarps(ask, PlayerData_GetVarps(core->player_data));
    GameCore_SnapshotItemsForPlugins(core);
    GameWorld_RequestMap(core->world, ask);
    request_map_loading(core, view);
    if( view == WORLDVIEW_ROOT && !GameCore_HasRoomForTwoMaps(core) )
        MapLoading_ReleasePreviousMapFirst(&core->map_loading, view);
    GameCore_NotifyPluginsItemsRemoved(core);
    /* A deck that has moved: World has an empty map there until this one is in. */
    if( !GameWorld_HasMap(core->world, view) )
    {
        GameCore_ReleaseZones(core, view);
        GameCore_ClearPendingLocs(core, view);
    }
    core->map_tasks[view] = CreateTask_MapLoading(core, view);
    GameCoreScheduler_StartTask(core->scheduler, core->map_tasks[view]);
}

void
GameCore_InstallMap(
    struct GameCore* core,
    int view,
    struct RegionBuild* made,
    struct PainterMap* drawn)
{
    struct GameWorld* const w = core->world;
    struct RS_LocChange change;
    int count;
    struct RS_LocChange* const multilocs = RegionBuild_TakeMultilocs(made, &count);
    int const was_x = GameWorld_GetRootMap(w)->_base_tile_x;
    int const was_z = GameWorld_GetRootMap(w)->_base_tile_z;
    struct PlayingLoc* played;
    int played_count;

    GameCore_HandleWorldEvents(core); /* of the old map */
    played_count = GameCore_ListPlayingLocs(core, view, &played);
    GameCore_SnapshotItemsForPlugins(core);
    GameWorld_InstallMap(w, view, RegionBuild_World(made), multilocs, count);
    GameCore_NotifyPluginsItemsRemoved(core);
    /* v3's builder goes on in the World that has the map now. */
    RegionBuild_SetInstalled(made, GameWorld_GetV3World(w).views->views[view].world);
    /* What the map before had already of its zones goes on. */
    core->painter_maps[view] = drawn;
    GameCore_ClearPendingLocs(core, view);
    for( int zone = 0; zone < drawn->side * drawn->side; zone++ )
        if( drawn->zones[zone].group )
            GameCore_ShowAnimatedLocs(core, view, made, zone);
    if( view == WORLDVIEW_ROOT )
    {
        struct World const* const root = GameWorld_GetRootMap(w);

        Camera_ShiftToMap(&core->camera, root->_base_tile_x - was_x, root->_base_tile_z - was_z);
        GameCore_MoveMiniMapToMap(core, root->_base_tile_x - was_x, root->_base_tile_z - was_z);
        GameCore_CloseMenu(core); /* its rows name tiles of the old map */
        GameCore_NotifyPluginsMapChanged(core);
    }
    GameCore_NotifyScriptsMapChanged(core, view); /* the others tell of themselves */
    /* It is as the cache has it. What packets have changed since, first; then what varps have, for
     * it was made by those of the rebuild packet; then what waited for it. */
    while( GameWorld_TakeCarriedLocChange(w, view, &change) )
        replace_loc(core, view, &change, -1);
    update_transformed_locs(core, view, -1);
    GameCore_RestorePlayingLocs(core, played, played_count);
    GameCore_ApplyDeferredPackets(core, view);
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
    if( view == WORLDVIEW_ROOT && core->interface )
        Interface_FreeUnusedMemory(core->interface);
    if( view == WORLDVIEW_ROOT )
        SESSION_SEND(
            core->session,
            net_out_map_build_complete(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    /* step 8: the menu closes */
}

/* ---- the level, in low memory mode ---- */

/* Some maps are made whole all the same ([lowmem] full_build_squares). */
static bool
has_full_build_square(
    struct ToriRS_LowMem const* low,
    struct WorldAsk const* map)
{
    for( int i = 0; i < map->square_count; i++ )
        for( int k = 0; k < low->full_build_square_count; k++ )
            if( (map->squares[i * 2] << 8 | map->squares[i * 2 + 1]) == low->full_build_squares[k] )
                return true;
    return false;
}

/* Of the big map only the player's level is there. When they are on another one, the same map is
 * loaded for that. (289's Client.checkMinimap.) */
static void
reload_map_for_level(struct GameCore* core)
{
    struct ToriRS_LowMem const* const low = &core->revision->lowmem;
    struct WorldAsk const* const map = GameWorld_GetCurrentMap(core->world, WORLDVIEW_ROOT);
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);
    struct WorldAsk again = { 0 };

    if( !low->build_current_level || !map || !me || core->map_tasks[WORLDVIEW_ROOT] ||
        me->grid_position.level == map->lowmem_level || has_full_build_square(low, map) )
        return;
    WorldAsk_Again(&again, map);
    GameCore_RequestMap(core, &again);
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
    reload_map_for_level(core);
    GameCore_HandleWorldEvents(core); /* what it steps by is there */
    GameCore_UpdateScriptedProjectiles(core);
    steps_left = me ? me->pathing.route_length : 0;
    GameWorld_Step(core->world);
    GameCore_StepBoats(core);
    if( me && me->pathing.route_length != steps_left )
        GameCore_NotifyScriptsPlayerMoved(core); /* he took one: v3's world says nothing of it */
    GameCore_StepSequenceItems(core);
    while( GameWorld_TakeDueHiddenLoc(core->world, &view, &change, &until) )
        replace_loc(core, view, &change, until);
    GameCore_HandleWorldEvents(core);
}

void
GameCore_ResetWorld(struct GameCore* core)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        GameCore_CancelMapLoading(core, view);
        GameCore_ReleaseZones(core, view);
    }
    core->picture.world_order = NULL; /* what it lists has gone, and nobody points at it any more */
    core->pending_loc_count = 0;
    core->sequence_item_count = 0;
    GameCore_ClearPendingSpotanims(core);
    core->has_depth_test = false;
    GameCore_ReleaseBoatAssets(core);
    MapLoading_Reset(&core->map_loading);
    GameWorld_Reset(core->world);
    if( core->scene )
        GameCore_ResetCamera(core);
}

void
GameCore_DigestWorld(
    struct GameCore const* core,
    struct Digest* digest,
    FILE* dump)
{
    struct GameWorld* const w = core->world;
    struct V3World const v3 = GameWorld_GetV3World(w);
    struct GameProtoRevTable const* const rev = core->protocol;
    struct WorldAsk const* const map = GameWorld_GetCurrentMap(w, WORLDVIEW_ROOT);
    struct WorldAsk const* const newest = GameCore_GetNewestMap(core);
    /* v3's word for both. */
    struct RS_RebuildRegion region = { .zone_x = newest ? newest->zone_x : -1,
                                       .zone_z = newest ? newest->zone_z : -1 };

    if( map && map->kind == WORLD_BUILD_INSTANCE )
        RS_RebuildRegion_KeepInstance(&region, map->templates, map->zone_x, map->zone_z);
    Digest_SetDomain(digest, DIGEST_PLAYERS, Digest_Players(v3.root, v3.sync, dump));
    if( rev->player_info_state_save )
        Digest_SetDomain(digest, DIGEST_PLAYER_TABLE, Digest_PlayerTable(rev, dump));
    Digest_SetDomain(digest, DIGEST_NPCS, Digest_Npcs(v3.root, v3.sync, dump));
    Digest_SetDomain(digest, DIGEST_ZONES, Digest_Zones(v3.root, dump));
    Digest_SetDomain(digest, DIGEST_SCENE, Digest_Scene(v3.root, &region, map != NULL, dump));
}
