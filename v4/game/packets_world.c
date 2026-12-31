/*
 * The world's packets: each calls the one function for what it changes (world_changes.h), with the
 * full place.
 *
 * NO PACKET WAITS. What is for a zone of a map that is still being made is kept by MapLoading, and
 * is done; it is applied when that map is in (GameCore_InstallMap). `age` is how long that
 * took.
 */
#include "game/core.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "net/torirs_control.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "world/entities.h"

#include <assert.h>
#include <string.h>

/* ---- where ---- */

/* The zone that a header or a tile of the packet names; both count from the map that the server
 * speaks of. */
static struct GameWorldZone
to_zone(
    struct GameCore* core,
    int x,
    int z,
    int level)
{
    struct GameWorld* const w = core->world;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(w);
    int const view = WorldviewRegistry_Active(&w->views);
    int base_x;
    int base_z;

    GameWorld_GetServerBase(w, view, &base_x, &base_z);
    /* The first protocols name no level: it is the player's. */
    return (struct GameWorldZone){ view,
                                   base_x + (x & ~7),
                                   base_z + (z & ~7),
                                   level >= 0 ? level
                                   : me       ? me->grid_position.level
                                              : 0 };
}

static struct GameWorldTile
unpack_zone_tile(
    struct GameWorldZone zone,
    int pos)
{
    return (
        struct GameWorldTile){ zone.view, zone.x + (pos >> 4 & 7), zone.z + (pos & 7), zone.level };
}

static int
pack_zone_tile(
    int x,
    int z)
{
    return (x & 7) << 4 | (z & 7);
}

/* ---- one of a zone, applied ---- */

static void
apply_effect(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* p,
    int age)
{
    if( p->name == PKT_NAME_MAP_ANIM )
        GameCore_AddSpotanim(core, unpack_zone_tile(zone, p->_map_anim.pos), &p->_map_anim, age);
    else if( p->name == PKT_NAME_SCRIPTEDPROJ_ADD )
        GameCore_AddScriptedProjectile(
            core, unpack_zone_tile(zone, p->_scriptedproj_add.pos), &p->_scriptedproj_add, age);
    else if( p->name == PKT_NAME_SCRIPTEDPROJ_CHANGE )
        GameCore_ChangeScriptedProjectile(core, &p->_scriptedproj_change);
    else
    {
        struct PktMapProjAnim const* const m = &p->_map_projanim;
        struct GameWorldTile const from = unpack_zone_tile(zone, m->pos);
        struct PktProjAnimSpecific const projectile = {
            .level = from.level,
            .x = from.x,
            .z = from.z,
            .dst_level = m->dst_abs ? m->dst_abs_level : from.level,
            .dst_x = m->dst_abs ? m->dst_abs_x : from.x + m->dx_offset,
            .dst_z = m->dst_abs ? m->dst_abs_z : from.z + m->dz_offset,
            .spotanim = m->spotanim,
            .src_height = m->src_height,
            .dst_height = m->dst_height,
            .start_delay = m->start_delay,
            .end_delay = m->end_delay,
            .peak = m->peak,
            .arc = m->arc,
            .target = m->target,
            .source = m->source,
        };

        assert(p->name == PKT_NAME_MAP_PROJANIM);
        GameCore_AddProjectile(core, &projectile, age);
    }
}

static void
apply_item(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* p,
    int age)
{
    if( p->name == PKT_NAME_OBJ_ADD )
        GameCore_AddItem(core, unpack_zone_tile(zone, p->_obj_add.pos), &p->_obj_add, age);
    else if( p->name == PKT_NAME_OBJ_DEL )
        GameCore_RemoveItem(core, unpack_zone_tile(zone, p->_obj_del.pos), p->_obj_del.obj_id);
    else if( p->name == PKT_NAME_OBJ_COUNT )
        GameCore_SetItemCount(
            core,
            unpack_zone_tile(zone, p->_obj_count.pos),
            p->_obj_count.obj_id,
            p->_obj_count.old_count,
            p->_obj_count.new_count);
    else if( p->name == PKT_NAME_OBJ_REVEAL && p->_obj_reveal.has_enabled_ops )
        GameCore_SetItemOps(
            core,
            unpack_zone_tile(zone, p->_obj_reveal.pos),
            p->_obj_reveal.obj_id,
            p->_obj_reveal.enabled_ops);
    else if( p->name == PKT_NAME_OBJ_REVEAL )
    {
        struct PktObjAdd const item = { .obj_id = p->_obj_reveal.obj_id,
                                        .count = p->_obj_reveal.count };
        int const me = core->world->sync.local_pid;

        /* For one player: the others see it already. */
        if( me < 0 || p->_obj_reveal.receiver == me )
            GameCore_AddItem(core, unpack_zone_tile(zone, p->_obj_reveal.pos), &item, age);
    }
    else if( p->name == PKT_NAME_OBJ_UNCUSTOMISE )
        GameCore_CustomiseItem(
            core,
            unpack_zone_tile(zone, p->_obj_uncustomise.pos),
            p->_obj_uncustomise.obj_id,
            p->_obj_uncustomise.count,
            NULL);
    else
    {
        struct PktObjCustomise const* const c = &p->_obj_customise;
        struct WorldEntity_ObjCustomise const as = {
            .model = c->fields.model,
            .tint = c->fields.tint,
            .recol_count = c->fields.recol_count,
            .recol_index = c->fields.recol_index,
            .recol_value = c->fields.recol_value,
            .retex_count = c->fields.retex_count,
            .retex_index = c->fields.retex_index,
            .retex_value = c->fields.retex_value,
        };

        assert(p->name == PKT_NAME_OBJ_CUSTOMISE);
        GameCore_CustomiseItem(core, unpack_zone_tile(zone, c->pos), c->obj_id, c->count, &as);
    }
}

void
GameCore_ApplyZonePacket(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* p,
    int age)
{
    static char const own[5][32] = { { 0 } };

    switch( p->name )
    {
    case PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS:
        GameCore_ClearZone(core, zone);
        break;
    case PKT_NAME_LOC_ADD_CHANGE:
        GameCore_PlaceLoc(
            core,
            unpack_zone_tile(zone, p->_loc_add_change.pos),
            p->_loc_add_change.loc_id,
            p->_loc_add_change.info >> 2,
            p->_loc_add_change.info & 3,
            p->_loc_add_change.op_flags,
            p->_loc_add_change.ops);
        break;
    case PKT_NAME_LOC_DEL:
        GameCore_PlaceLoc(
            core,
            unpack_zone_tile(zone, p->_loc_del.pos),
            -1,
            p->_loc_del.info >> 2,
            p->_loc_del.info & 3,
            0x1f,
            own);
        break;
    case PKT_NAME_LOC_MERGE:
        GameCore_MergeLocWithPlayer(
            core, unpack_zone_tile(zone, p->_loc_merge.pos), &p->_loc_merge, age);
        break;
    case PKT_NAME_LOC_ANIM:
        GameCore_AnimateLoc(
            core,
            unpack_zone_tile(zone, p->_loc_anim.pos),
            p->_loc_anim.info >> 2,
            p->_loc_anim.seq_id,
            age);
        if( zone.view == WORLDVIEW_ROOT )
            GameCore_NotifyPluginsLocAnimated(
                core,
                &(struct ToriRS_LocAnimSnapshot){
                    .tile_x = unpack_zone_tile(zone, p->_loc_anim.pos).x,
                    .tile_z = unpack_zone_tile(zone, p->_loc_anim.pos).z,
                    .level = zone.level,
                    .shape = p->_loc_anim.info >> 2,
                    .seq_id = p->_loc_anim.seq_id,
                    .cycle = GameWorld_GetRootMap(core->world)->cycle,
                });
        break;
    case PKT_NAME_SOUND_AREA:
        /* 65535 is the wire's -1: an npc without a sound of its own. */
        if( p->_sound_area.id != 65535 )
            GameCore_PlaySoundAt(
                core,
                unpack_zone_tile(zone, p->_sound_area.pos),
                (struct SoundRange){ p->_sound_area.radius, p->_sound_area.inner },
                p->_sound_area.id,
                p->_sound_area.loops,
                p->_sound_area.delay - age);
        break;
    case PKT_NAME_MAP_ANIM:
    case PKT_NAME_MAP_PROJANIM:
    case PKT_NAME_SCRIPTEDPROJ_ADD:
    case PKT_NAME_SCRIPTEDPROJ_CHANGE:
        apply_effect(core, zone, p, age);
        break;
    default:
        apply_item(core, zone, p, age);
    }
}

/* ---- now, or once its map is in ---- */

/* What MapLoading keeps of one. */
struct DeferredPacket
{
    struct GameWorldZone zone;
    struct PktZoneSubPacket packet;
};

size_t
GameCore_GetDeferredPacketSize(void)
{
    return sizeof(struct DeferredPacket);
}

/* What flies ends at a rebuild, as in the real client. */
static bool
is_transient_effect(enum GameProtoPktName name)
{
    return name == PKT_NAME_MAP_ANIM || name == PKT_NAME_MAP_PROJANIM ||
           name == PKT_NAME_SCRIPTEDPROJ_ADD || name == PKT_NAME_SCRIPTEDPROJ_CHANGE;
}

static void
defer_packet(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* packet)
{
    struct MapPacketTarget const place = {
        .view = zone.view,
        .zone_x = zone.x >> 3,
        .zone_z = zone.z >> 3,
        .is_for_this_map_only = is_transient_effect(packet->name),
        .cycle = core->world->cycle,
    };
    struct DeferredPacket const waiting = { zone, *packet };

    MapLoading_DeferPacket(&core->map_loading, &place, &waiting);
}

void
GameCore_ApplyDeferredPackets(
    struct GameCore* core,
    int view)
{
    struct MapPacket next = { 0 };

    while( MapLoading_TakeDeferredPacket(&core->map_loading, view, &next) )
    {
        struct DeferredPacket waiting;

        memcpy(&waiting, next.bytes, sizeof(waiting));
        GameCore_ApplyZonePacket(
            core, waiting.zone, &waiting.packet, (int)(core->world->cycle - next.cycle));
    }
}

/* One that was kept for a zone came when that was another piece, in a map that was wanted before:
 * what comes after it waits, too. */
static bool
can_apply_now(
    struct GameCore const* core,
    struct GameWorldZone zone)
{
    return GameWorld_CanApplyZonePacket(core->world, zone) &&
           !MapLoading_HasDeferredPacket(&core->map_loading, zone.view, zone.x >> 3, zone.z >> 3);
}

/* The other end of a projectile must have a place too; on a deck it always has. */
static bool
is_projectile_target_on_map(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* p)
{
    struct GameWorld const* const w = core->world;
    int x = p->_map_projanim.dst_abs_x;
    int z = p->_map_projanim.dst_abs_z;
    int deck_x;
    int deck_z;

    if( p->name == PKT_NAME_SCRIPTEDPROJ_ADD )
    {
        x = p->_scriptedproj_add.target_x;
        z = p->_scriptedproj_add.target_z;
    }
    else if( p->name != PKT_NAME_MAP_PROJANIM )
        return true;
    else if( !p->_map_projanim.dst_abs )
    {
        x = unpack_zone_tile(zone, p->_map_projanim.pos).x + p->_map_projanim.dx_offset;
        z = unpack_zone_tile(zone, p->_map_projanim.pos).z + p->_map_projanim.dz_offset;
    }
    return WorldviewRegistry_HomeViewForAbsTile(&w->views, x, z, &deck_x, &deck_z) !=
               WORLDVIEW_ROOT ||
           can_apply_now(core, (struct GameWorldZone){ WORLDVIEW_ROOT, x & ~7, z & ~7, 0 });
}

static void
handle_zone_packet(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* p)
{
    struct GameWorld* const w = core->world;
    bool const comes = GameWorld_GetRequestedMap(w, zone.view) != NULL;

    /* A loc that is away is so in one map alone: the one that comes. */
    if( can_apply_now(core, zone) &&
        !(comes && (p->name == PKT_NAME_LOC_MERGE || !is_projectile_target_on_map(core, zone, p))) )
        GameCore_ApplyZonePacket(core, zone, p, 0);
    else if( comes )
        defer_packet(core, zone, p);
    else
        TORIRS_LOG(
            "world: packet %d for zone %d,%d, which no map has\n", (int)p->name, zone.x, zone.z);
}

/* ---- packets with a tile of their own ---- */

/* Made one of the zone that their tile is in. */

static void
handle_item_packet(
    struct GameCore* core,
    enum GameProtoPktName name,
    struct PktObjSpecific const* p)
{
    struct GameWorldZone const zone = { WORLDVIEW_ROOT, p->x & ~7, p->z & ~7, p->level };
    int const pos = pack_zone_tile(p->x, p->z);
    struct PktZoneSubPacket sub = { 0 };

    if( name == PKT_NAME_OBJ_ADD_SPECIFIC )
    {
        sub.name = PKT_NAME_OBJ_ADD;
        sub._obj_add = (struct PktObjAdd){
            .pos = pos,
            .obj_id = p->obj_id,
            .count = p->count,
            .time_until_public = p->time_until_public,
            .time_until_despawn = p->time_until_despawn,
            .ownership_type = p->ownership_type,
            .never_becomes_public = p->never_becomes_public,
        };
    }
    else if( name == PKT_NAME_OBJ_DEL_SPECIFIC )
    {
        sub.name = PKT_NAME_OBJ_DEL;
        sub._obj_del = (struct PktObjDel){ .pos = pos, .obj_id = p->obj_id };
    }
    else if( name == PKT_NAME_OBJ_COUNT_SPECIFIC )
    {
        sub.name = PKT_NAME_OBJ_COUNT;
        sub._obj_count = (struct PktObjCount){
            .pos = pos, .obj_id = p->obj_id, .old_count = p->old_count, .new_count = p->count
        };
    }
    else
    {
        assert(name == PKT_NAME_OBJ_ENABLED_OPS_SPECIFIC);
        sub.name = PKT_NAME_OBJ_REVEAL;
        sub._obj_reveal = (struct PktObjReveal){
            .pos = pos, .obj_id = p->obj_id, .has_enabled_ops = 1, .enabled_ops = p->op_flags
        };
    }
    handle_zone_packet(core, zone, &sub);
}

static void
handle_customise_packet(
    struct GameCore* core,
    bool customised,
    struct PktObjCustomiseSpecific const* p)
{
    struct GameWorldZone const zone = { WORLDVIEW_ROOT, p->x & ~7, p->z & ~7, p->level };
    int const pos = pack_zone_tile(p->x, p->z);
    struct PktZoneSubPacket sub = { .name = customised ? PKT_NAME_OBJ_CUSTOMISE
                                                       : PKT_NAME_OBJ_UNCUSTOMISE };

    if( customised )
        sub._obj_customise = (struct PktObjCustomise){
            .pos = pos, .obj_id = p->obj_id, .count = p->count, .fields = p->fields
        };
    else
        sub._obj_uncustomise =
            (struct PktObjUncustomise){ .pos = pos, .obj_id = p->obj_id, .count = p->count };
    handle_zone_packet(core, zone, &sub);
}

static void
handle_projectile_packet(
    struct GameCore* core,
    struct PktProjAnimSpecific const* p)
{
    struct PktZoneSubPacket sub = { .name = PKT_NAME_MAP_PROJANIM };

    if( p->spotanim == 65535 )
        return;
    sub._map_projanim = (struct PktMapProjAnim){
        .pos = pack_zone_tile(p->x, p->z),
        .target = p->target,
        .source = p->source,
        .spotanim = p->spotanim,
        .src_height = p->src_height,
        .dst_height = p->dst_height,
        .start_delay = p->start_delay,
        .end_delay = p->end_delay,
        .peak = p->peak,
        .arc = p->arc,
        .dst_abs = 1,
        .dst_abs_level = p->dst_level,
        .dst_abs_x = p->dst_x,
        .dst_abs_z = p->dst_z,
    };
    handle_zone_packet(
        core, (struct GameWorldZone){ WORLDVIEW_ROOT, p->x & ~7, p->z & ~7, p->level }, &sub);
}

/* ---- the zone packets ---- */

/* A packet of the zone that was named last. */
#define OF_THE_ZONE(NAME, field)                                                                   \
    case NAME:                                                                                     \
        sub.name = NAME;                                                                           \
        sub.field = packet->field;                                                                 \
        handle_zone_packet(core, core->zone, &sub);                                                \
        return true

static bool
handle_zone_packets(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktZoneSubPacket sub = { 0 };
    struct GameWorldZone* const zone = &core->zone;

    switch( packet->packet_type )
    {
    case PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS:
        *zone = to_zone(
            core,
            packet->_update_zone_partial_follows.base_x,
            packet->_update_zone_partial_follows.base_z,
            packet->_update_zone_partial_follows.level);
        return true;
    case PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS:
        *zone = to_zone(
            core,
            packet->_update_zone_full_follows.base_x,
            packet->_update_zone_full_follows.base_z,
            packet->_update_zone_full_follows.level);
        sub.name = PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS;
        handle_zone_packet(core, *zone, &sub);
        return true;
    case PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED:
        *zone = to_zone(
            core,
            packet->_update_zone_enclosed.base_x,
            packet->_update_zone_enclosed.base_z,
            packet->_update_zone_enclosed.level);
        for( int i = 0; i < packet->_update_zone_enclosed.count; i++ )
            handle_zone_packet(core, *zone, &packet->_update_zone_enclosed.entries[i]);
        return true;
        OF_THE_ZONE(PKT_NAME_LOC_ADD_CHANGE, _loc_add_change);
        OF_THE_ZONE(PKT_NAME_LOC_DEL, _loc_del);
        OF_THE_ZONE(PKT_NAME_LOC_ANIM, _loc_anim);
        OF_THE_ZONE(PKT_NAME_LOC_MERGE, _loc_merge);
        OF_THE_ZONE(PKT_NAME_OBJ_ADD, _obj_add);
        OF_THE_ZONE(PKT_NAME_OBJ_DEL, _obj_del);
        OF_THE_ZONE(PKT_NAME_OBJ_COUNT, _obj_count);
        OF_THE_ZONE(PKT_NAME_OBJ_REVEAL, _obj_reveal);
        OF_THE_ZONE(PKT_NAME_OBJ_CUSTOMISE, _obj_customise);
        OF_THE_ZONE(PKT_NAME_OBJ_UNCUSTOMISE, _obj_uncustomise);
        OF_THE_ZONE(PKT_NAME_MAP_ANIM, _map_anim);
        OF_THE_ZONE(PKT_NAME_MAP_PROJANIM, _map_projanim);
        OF_THE_ZONE(PKT_NAME_SCRIPTEDPROJ_ADD, _scriptedproj_add);
        OF_THE_ZONE(PKT_NAME_SCRIPTEDPROJ_CHANGE, _scriptedproj_change);
        OF_THE_ZONE(PKT_NAME_SOUND_AREA, _sound_area);
    case PKT_NAME_MAP_ANIM_SPECIFIC:
        sub.name = PKT_NAME_MAP_ANIM;
        sub._map_anim = (struct PktMapAnim){
            .pos = pack_zone_tile(packet->_map_anim_specific.x, packet->_map_anim_specific.z),
            .id = packet->_map_anim_specific.id,
            .height = packet->_map_anim_specific.height,
            .delay = packet->_map_anim_specific.delay
        };
        handle_zone_packet(
            core,
            to_zone(core, packet->_map_anim_specific.x, packet->_map_anim_specific.z, -1),
            &sub);
        return true;
    case PKT_NAME_LOC_ANIM_SPECIFIC:
        sub.name = PKT_NAME_LOC_ANIM;
        sub._loc_anim = (struct PktLocAnim){
            .pos = pack_zone_tile(packet->_loc_anim_specific.x, packet->_loc_anim_specific.z),
            .info = packet->_loc_anim_specific.info,
            .seq_id = packet->_loc_anim_specific.seq_id
        };
        handle_zone_packet(
            core,
            to_zone(core, packet->_loc_anim_specific.x, packet->_loc_anim_specific.z, -1),
            &sub);
        return true;
    case PKT_NAME_PROJANIM_SPECIFIC:
        handle_projectile_packet(core, &packet->_projanim_specific);
        return true;
    case PKT_NAME_OBJ_ADD_SPECIFIC:
    case PKT_NAME_OBJ_DEL_SPECIFIC:
    case PKT_NAME_OBJ_COUNT_SPECIFIC:
    case PKT_NAME_OBJ_ENABLED_OPS_SPECIFIC:
        handle_item_packet(core, packet->packet_type, &packet->_obj_specific);
        return true;
    case PKT_NAME_OBJ_CUSTOMISE_SPECIFIC:
    case PKT_NAME_OBJ_UNCUSTOMISE_SPECIFIC:
        handle_customise_packet(
            core,
            packet->packet_type == PKT_NAME_OBJ_CUSTOMISE_SPECIFIC,
            &packet->_obj_customise_specific);
        return true;
    default:
        return false;
    }
}

/* ---- the rebuilds ---- */

static void
add_square(
    struct WorldAsk* ask,
    int x,
    int z)
{
    for( int i = 0; i < ask->square_count; i++ )
        if( ask->squares[i * 2] == x && ask->squares[i * 2 + 1] == z )
            return;
    /* The server's word: past the most, a zone is empty, and nothing is wrong here. */
    if( ask->square_count == CACHE_LIBRARY_SQUARES_MAX )
        return;
    ask->squares[ask->square_count * 2] = x;
    ask->squares[ask->square_count * 2 + 1] = z;
    ask->square_count++;
}

/* The map squares that hold what it is made of. */
static void
list_map_squares(
    struct WorldAsk* ask,
    int side,
    int32_t const* copied)
{
    int const west = (ask->zone_x - side / 16) * 8; /* a map begins with a zone */
    int const south = (ask->zone_z - side / 16) * 8;

    for( int i = 0; copied && i < PKT_MAP_REBUILD_ZONES; i++ )
        if( copied[i] != 0 )
            add_square(ask, (copied[i] >> 14 & 0x3ff) >> 3, (copied[i] >> 3 & 0x7ff) >> 3);
    for( int x = west >> 6; !copied && x <= (west + side - 1) >> 6; x++ )
        for( int z = south >> 6; z <= (south + side - 1) >> 6; z++ )
            add_square(ask, x, z);
}

static void
request_map(
    struct GameCore* core,
    int view,
    int zone_x,
    int zone_z,
    int side,
    int32_t const* copied)
{
    struct WorldAsk ask = { .view = view, .zone_x = zone_x, .zone_z = zone_z };
    int squares[CACHE_LIBRARY_SQUARES_MAX * 2];
    int count;

    list_map_squares(&ask, side, copied);
    count = ask.square_count;
    for( int i = 0; i < count * 2; i++ )
        squares[i] = ask.squares[i];
    WorldAsk_Centre(&ask, zone_x, zone_z, side, squares, count, copied);
    GameCore_RequestMap(core, &ask);
}

struct Task_StoreMapKeys
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct IoMapKeys keys; /* last: it is as long as it has squares */
};

static enum ToriRS_TaskStep
store_map_keys_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_StoreMapKeys* const self = (struct Task_StoreMapKeys*)task;

    PT_BEGIN(&self->pt);
    IoQueue_PutV4Request(pass->door, &self->ask, IO_STORE_MAP_KEYS, &self->keys);
    TASK_AWAIT_READ(self, &self->ask);
    ToriRS_IO_ClearItem(&self->ask.item);
    PT_END(&self->pt);
}

static void
store_map_keys_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Task_StoreMapKeys*)task)->ask, task->completed);
    ToriMem_Free(ToriMem_Session(), task);
}

/* Before revision 237 the locs of a map square are encrypted, and the packet has a key for each
 * square of its map, in the order of list_map_squares. The platform keeps them beside the cache.
 * This Task is older than the map's, so its request stands before those for what is encrypted. */
static void
store_map_keys(
    struct GameCore* core,
    struct PktMapRebuild const* p)
{
    static struct ToriRS_TaskVTable const k_keep = { .step = store_map_keys_step,
                                                     .free = store_map_keys_free };
    enum
    {
        SIDE = 104 /* of the server's map, in tiles, however large ours is */
    };
    struct WorldAsk ask = { .zone_x = p->zonex, .zone_z = p->zonez };
    struct Task_StoreMapKeys* self;

    if( !p->region_keys )
        return;
    list_map_squares(&ask, SIDE, p->zones);
    if( ask.square_count != p->region_count )
    {
        TORIRS_LOG(
            "world: %d keys for a map of %d squares: none is used\n",
            p->region_count,
            ask.square_count);
        return;
    }
    self = ToriMem_Calloc(
        ToriMem_Session(),
        1,
        sizeof(*self) + (size_t)ask.square_count * sizeof(self->keys.squares[0]));
    assert(self);
    self->task.vtable = &k_keep;
    strcpy(self->task.name, "KeepMapKeys");
    PT_INIT(&self->pt);
    self->keys.count = ask.square_count;
    for( int i = 0; i < ask.square_count; i++ )
    {
        self->keys.squares[i].map_x = ask.squares[i * 2];
        self->keys.squares[i].map_z = ask.squares[i * 2 + 1];
        memcpy(
            self->keys.squares[i].key, &p->region_keys[i * 4], sizeof(self->keys.squares[i].key));
    }
    GameCoreScheduler_StartTask(core->scheduler, &self->task);
}

struct WorldAsk const*
GameCore_GetNewestMap(struct GameCore const* core)
{
    struct WorldAsk const* const wanted = GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT);

    return wanted ? wanted : GameWorld_GetCurrentMap(core->world, WORLDVIEW_ROOT);
}

/* Of the big map, whatever area the packet names (the real client reads that and drops it). */
static void
handle_map_rebuild(
    struct GameCore* core,
    struct PktMapRebuild const* p)
{
    struct WorldAsk const* const last = GameCore_GetNewestMap(core);

    /* The same place again is no news; the real client does not answer it either. An instance may
     * have other zones at the same place. */
    store_map_keys(core, p);
    if( !p->zones && last && last->zone_x == p->zonex && last->zone_z == p->zonez )
        return;
    if( p->map_square_count > 0 )
        GameCore_RequestServerMaps(core, p);
    request_map(
        core,
        WORLDVIEW_ROOT,
        p->zonex,
        p->zonez,
        core->revision->profile.memory.working_map,
        p->zones);
    if( p->local_valid )
        GameCore_PlaceLocalPlayer(core, p->local_x, p->local_z, p->local_level);
}

void
GameCore_ReloadMap(struct GameCore* core)
{
    struct WorldAsk const* const last = GameCore_GetNewestMap(core);

    if( last )
        request_map(
            core,
            WORLDVIEW_ROOT,
            last->zone_x,
            last->zone_z,
            core->revision->profile.memory.working_map,
            last->kind == WORLD_BUILD_INSTANCE ? last->templates : NULL);
}

static void
handle_deck_rebuild(
    struct GameCore* core,
    struct PktRebuildWev const* p)
{
    int const view = WorldviewRegistry_Active(&core->world->views);
    struct Worldview const* const deck = WorldviewRegistry_Get(&core->world->views, view);
    /* A map is square: what a longer deck does not have is empty. */
    int const side =
        deck->size_x_tiles > deck->size_z_tiles ? deck->size_x_tiles : deck->size_z_tiles;
    int32_t zones[PKT_MAP_REBUILD_ZONES];

    if( view == WORLDVIEW_ROOT || p->base_x % 8 != 0 || p->base_z % 8 != 0 ||
        !PktRebuildWev_DecodeZones(p, deck->size_x_tiles / 8, deck->size_z_tiles / 8, zones) )
    {
        TORIRS_LOG("world: the map of deck %d at %d,%d is refused\n", view, p->base_x, p->base_z);
        return;
    }
    request_map(core, view, p->base_x / 8 + side / 16, p->base_z / 8 + side / 16, side, zones);
}

/* ---- all ---- */

static void
set_active_world(
    struct GameWorld* w,
    struct PktSetActiveWorld const* p)
{
    int const view = WorldviewRegistry_SlotForWire(&w->views, p->world_id);

    if( view == WORLDVIEW_SLOT_NONE )
        TORIRS_LOG("world: packets for boat %d, which is not here\n", p->world_id);
    else
        WorldviewRegistry_SetActiveWorld(&w->views, view, p->level);
}

bool
GameCore_HandleWorldPacket(
    struct GameCore* core,
    struct RevPacket* packet)
{
    struct GameWorld* const w = core->world;

    assert(packet);
    switch( packet->packet_type )
    {
    case PKT_NAME_NONE: /* a control frame of our own server's */
        if( packet->_control->type != TORIRS_CONTROL_CACHE_INVALIDATE )
            return false;
        GameCore_HandleCacheChange(core, packet->_control);
        return true;
    case PKT_NAME_REBUILD_NORMAL:
    case PKT_NAME_REBUILD_REGION:
        handle_map_rebuild(core, &packet->_map_rebuild);
        return true;
    case PKT_NAME_REBUILD_WORLDENTITY:
        handle_deck_rebuild(core, &packet->_rebuild_wev);
        return true;
    case PKT_NAME_PLAYER_INFO:
        GameCore_ApplyPlayerInfo(core, packet->_player_info.data, packet->_player_info.length);
        if( core->protocol->packetin_wire(PKT_NAME_SERVER_TICK_END) < 0 )
            GameCore_EndServerTick(core);
        return true;
    case PKT_NAME_NPC_INFO:
    case PKT_NAME_NPC_INFO_LARGE:
        GameCore_ApplyNpcInfo(core, &packet->_npc_info);
        return true;
    case PKT_NAME_WORLDENTITY_INFO:
        GameCore_ApplyBoatInfo(core, &packet->_worldentity_info);
        return true;
    case PKT_NAME_CLEAR_ENTITIES:
        GameCore_ClearEntities(core);
        return true;
    case PKT_NAME_SET_ACTIVE_WORLD:
        set_active_world(w, &packet->_set_active_world);
        return true;
    case PKT_NAME_SET_NPC_UPDATE_ORIGIN:
        GameWorld_SetNpcInfoOrigin(
            w, packet->_set_npc_update_origin.x, packet->_set_npc_update_origin.z);
        return true;
    case PKT_NAME_SERVER_TICK_END:
        WorldviewRegistry_ResetActive(&w->views);
        return false;
    case PKT_NAME_UPDATE_PID:
        w->sync.local_pid = packet->_update_pid.local_player_index;
        return false;
    case PKT_NAME_ANIM_SPECIFIC:
        GameCore_AnimatePlayer(
            core, GameWorld_LocalPid(w), packet->_anim_specific.id, packet->_anim_specific.delay);
        return true;
    case PKT_NAME_NPC_ANIM_SPECIFIC:
        GameCore_AnimateNpc(
            core,
            packet->_npc_anim_specific.index,
            packet->_npc_anim_specific.id,
            packet->_npc_anim_specific.delay);
        return true;
    case PKT_NAME_NPC_SPOTANIM_SPECIFIC:
    case PKT_NAME_PLAYER_SPOTANIM_SPECIFIC:
        GameCore_SetActorSpotanim(
            core,
            packet->packet_type == PKT_NAME_NPC_SPOTANIM_SPECIFIC,
            &packet->_entity_spotanim_specific);
        return true;
    case PKT_NAME_NPC_HEADICON_SPECIFIC:
        GameCore_SetNpcHeadIcon(core, &packet->_npc_headicon_specific);
        return true;
    case PKT_NAME_RESET_ANIMS:
        GameCore_ResetAnimations(core);
        return true;
    default:
        return handle_zone_packets(core, packet);
    }
}
