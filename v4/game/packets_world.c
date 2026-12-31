/*
 * The world's packets: each calls the one function for what it changes (world_part.h), with the
 * full place.
 *
 * NO PACKET WAITS. What is for a zone of a map that is still being made is kept by World, and is
 * done; it is applied when that map is in (GameCore_InstallWorldWindow). `age` is how long that
 * took.
 */
#include "game/core.h"
#include "game/game_host.h"
#include "game/sound_part.h"
#include "game/world_part.h"
#include "log/torirs_log.h"
#include "net/rev/revpacket.h"
#include "net/torirs_control.h"
#include "revision/revision.h"

#include <assert.h>

/* ---- where ---- */

/* The zone that a header or a tile of the packet names; both count from the map that the server
 * speaks of. */
static struct GameWorldZone
zone_of(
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

    GameWorld_ServerBase(w, view, &base_x, &base_z);
    /* The first protocols name no level: it is the player's. */
    return (struct GameWorldZone){ view,
                                   base_x + (x & ~7),
                                   base_z + (z & ~7),
                                   level >= 0 ? level
                                   : me       ? me->grid_position.level
                                              : 0 };
}

static struct GameWorldTile
tile_in(
    struct GameWorldZone zone,
    int pos)
{
    return (
        struct GameWorldTile){ zone.view, zone.x + (pos >> 4 & 7), zone.z + (pos & 7), zone.level };
}

static int
pos_of(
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
        GameCore_AddGraphic(core, tile_in(zone, p->_map_anim.pos), &p->_map_anim, age);
    else if( p->name == PKT_NAME_SCRIPTEDPROJ_ADD )
        GameCore_AddScriptedProjectile(
            core, tile_in(zone, p->_scriptedproj_add.pos), &p->_scriptedproj_add, age);
    else if( p->name == PKT_NAME_SCRIPTEDPROJ_CHANGE )
        GameCore_ChangeScriptedProjectile(core, &p->_scriptedproj_change);
    else
    {
        struct PktMapProjAnim const* const m = &p->_map_projanim;
        struct GameWorldTile const from = tile_in(zone, m->pos);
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
        GameCore_AddItem(core, tile_in(zone, p->_obj_add.pos), &p->_obj_add, age);
    else if( p->name == PKT_NAME_OBJ_DEL )
        GameCore_RemoveItem(core, tile_in(zone, p->_obj_del.pos), p->_obj_del.obj_id);
    else if( p->name == PKT_NAME_OBJ_COUNT )
        GameCore_CountItem(
            core,
            tile_in(zone, p->_obj_count.pos),
            p->_obj_count.obj_id,
            p->_obj_count.old_count,
            p->_obj_count.new_count);
    else if( p->name == PKT_NAME_OBJ_REVEAL && p->_obj_reveal.has_enabled_ops )
        GameCore_SetItemOps(
            core,
            tile_in(zone, p->_obj_reveal.pos),
            p->_obj_reveal.obj_id,
            p->_obj_reveal.enabled_ops);
    else if( p->name == PKT_NAME_OBJ_REVEAL )
    {
        struct PktObjAdd const item = { .obj_id = p->_obj_reveal.obj_id,
                                        .count = p->_obj_reveal.count };
        int const me = core->world->sync.local_pid;

        /* For one player: the others see it already. */
        if( me < 0 || p->_obj_reveal.receiver == me )
            GameCore_AddItem(core, tile_in(zone, p->_obj_reveal.pos), &item, age);
    }
    else if( p->name == PKT_NAME_OBJ_UNCUSTOMISE )
        GameCore_CustomiseItem(
            core,
            tile_in(zone, p->_obj_uncustomise.pos),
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
        GameCore_CustomiseItem(core, tile_in(zone, c->pos), c->obj_id, c->count, &as);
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
            tile_in(zone, p->_loc_add_change.pos),
            p->_loc_add_change.loc_id,
            p->_loc_add_change.info >> 2,
            p->_loc_add_change.info & 3,
            p->_loc_add_change.op_flags,
            p->_loc_add_change.ops);
        break;
    case PKT_NAME_LOC_DEL:
        GameCore_PlaceLoc(
            core,
            tile_in(zone, p->_loc_del.pos),
            -1,
            p->_loc_del.info >> 2,
            p->_loc_del.info & 3,
            0x1f,
            own);
        break;
    case PKT_NAME_LOC_MERGE:
        GameCore_MergeLoc(core, tile_in(zone, p->_loc_merge.pos), &p->_loc_merge, age);
        break;
    case PKT_NAME_LOC_ANIM:
        GameCore_AnimateLoc(
            core,
            tile_in(zone, p->_loc_anim.pos),
            p->_loc_anim.info >> 2,
            p->_loc_anim.seq_id,
            age);
        if( zone.view == WORLDVIEW_ROOT )
            GameCore_TellPluginsLocAnimated(
                core,
                &(struct ToriRS_LocAnimSnapshot){
                    .tile_x = tile_in(zone, p->_loc_anim.pos).x,
                    .tile_z = tile_in(zone, p->_loc_anim.pos).z,
                    .level = zone.level,
                    .shape = p->_loc_anim.info >> 2,
                    .seq_id = p->_loc_anim.seq_id,
                    .cycle = core->world->root->cycle,
                });
        break;
    case PKT_NAME_SOUND_AREA:
        /* 65535 is the wire's -1: an npc without a sound of its own. */
        if( p->_sound_area.id != 65535 )
            GameCore_PlaySoundAt(
                core,
                tile_in(zone, p->_sound_area.pos),
                (struct SoundAt){ p->_sound_area.radius, p->_sound_area.inner },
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

/* What waits for the map of its view (core.h). */
struct KeptPacket
{
    struct GameWorldZone zone;
    uint64_t cycle; /* when it came */
    struct PktZoneSubPacket packet;
};

static void
keep(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* packet)
{
    if( !GameWorld_WillContain(core->world, zone) )
        return;
    if( core->kept_count == core->kept_cap )
    {
        core->kept_cap = core->kept_cap ? core->kept_cap * 2 : 64;
        core->kept = ToriMem_Realloc(
            ToriMem_Scene(), core->kept, (size_t)core->kept_cap * sizeof(*core->kept));
        assert(core->kept);
    }
    core->kept[core->kept_count++] = (struct KeptPacket){ zone, core->world->cycle, *packet };
}

static bool
is_effect(enum GameProtoPktName name)
{
    return name == PKT_NAME_MAP_ANIM || name == PKT_NAME_MAP_PROJANIM ||
           name == PKT_NAME_SCRIPTEDPROJ_ADD || name == PKT_NAME_SCRIPTEDPROJ_CHANGE;
}

/* What flies ends at a rebuild, as in the real client. */
void
GameCore_DropWaitingPackets(
    struct GameCore* core,
    int view)
{
    int count = 0;

    for( int i = 0; i < core->kept_count; i++ )
        if( core->kept[i].zone.view != view ||
            (GameWorld_RequestedMap(core->world, view) &&
             GameWorld_WillContain(core->world, core->kept[i].zone) &&
             !is_effect(core->kept[i].packet.name)) )
            core->kept[count++] = core->kept[i];
    core->kept_count = count;
}

void
GameCore_ApplyWaitingPackets(
    struct GameCore* core,
    int view)
{
    int count = 0;

    for( int i = 0; i < core->kept_count; i++ )
    {
        struct KeptPacket const it = core->kept[i];

        if( it.zone.view != view )
            core->kept[count++] = it;
        else
            GameCore_ApplyZonePacket(
                core, it.zone, &it.packet, (int)(core->world->cycle - it.cycle));
    }
    core->kept_count = count;
    if( count > 0 )
        return;
    ToriMem_Free(ToriMem_Scene(), core->kept);
    core->kept = NULL;
    core->kept_cap = 0;
}

/* One that was kept for a zone came when that was another piece, in a map that was wanted before:
 * what comes after it waits, too. */
static bool
has_place(
    struct GameCore const* core,
    struct GameWorldZone zone)
{
    if( !GameWorld_Contains(core->world, zone) )
        return false;
    for( int i = 0; GameWorld_RequestedMap(core->world, zone.view) && i < core->kept_count; i++ )
        if( core->kept[i].zone.view == zone.view && core->kept[i].zone.x == zone.x &&
            core->kept[i].zone.z == zone.z )
            return false;
    return true;
}

/* The other end of a projectile must have a place too; on a deck it always has. */
static bool
lands(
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
        x = tile_in(zone, p->_map_projanim.pos).x + p->_map_projanim.dx_offset;
        z = tile_in(zone, p->_map_projanim.pos).z + p->_map_projanim.dz_offset;
    }
    return WorldviewRegistry_HomeViewForAbsTile(&w->views, x, z, &deck_x, &deck_z) !=
               WORLDVIEW_ROOT ||
           has_place(core, (struct GameWorldZone){ WORLDVIEW_ROOT, x & ~7, z & ~7, 0 });
}

static void
zone_packet(
    struct GameCore* core,
    struct GameWorldZone zone,
    struct PktZoneSubPacket const* p)
{
    struct GameWorld* const w = core->world;
    bool const comes = GameWorld_RequestedMap(w, zone.view) != NULL;

    /* A loc that is away is so in one map alone: the one that comes. */
    if( has_place(core, zone) &&
        !(comes && (p->name == PKT_NAME_LOC_MERGE || !lands(core, zone, p))) )
        GameCore_ApplyZonePacket(core, zone, p, 0);
    else if( comes )
        keep(core, zone, p);
    else
        TORIRS_LOG(
            "world: packet %d for zone %d,%d, which no map has\n", (int)p->name, zone.x, zone.z);
}

/* ---- packets with a tile of their own ---- */

/* Made one of the zone that their tile is in. */

static void
item_packet(
    struct GameCore* core,
    enum GameProtoPktName name,
    struct PktObjSpecific const* p)
{
    struct GameWorldZone const zone = { WORLDVIEW_ROOT, p->x & ~7, p->z & ~7, p->level };
    int const pos = pos_of(p->x, p->z);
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
    zone_packet(core, zone, &sub);
}

static void
customise_packet(
    struct GameCore* core,
    bool customised,
    struct PktObjCustomiseSpecific const* p)
{
    struct GameWorldZone const zone = { WORLDVIEW_ROOT, p->x & ~7, p->z & ~7, p->level };
    int const pos = pos_of(p->x, p->z);
    struct PktZoneSubPacket sub = { .name = customised ? PKT_NAME_OBJ_CUSTOMISE
                                                       : PKT_NAME_OBJ_UNCUSTOMISE };

    if( customised )
        sub._obj_customise = (struct PktObjCustomise){
            .pos = pos, .obj_id = p->obj_id, .count = p->count, .fields = p->fields
        };
    else
        sub._obj_uncustomise =
            (struct PktObjUncustomise){ .pos = pos, .obj_id = p->obj_id, .count = p->count };
    zone_packet(core, zone, &sub);
}

static void
projectile_packet(
    struct GameCore* core,
    struct PktProjAnimSpecific const* p)
{
    struct PktZoneSubPacket sub = { .name = PKT_NAME_MAP_PROJANIM };

    if( p->spotanim == 65535 )
        return;
    sub._map_projanim = (struct PktMapProjAnim){
        .pos = pos_of(p->x, p->z),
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
    zone_packet(
        core, (struct GameWorldZone){ WORLDVIEW_ROOT, p->x & ~7, p->z & ~7, p->level }, &sub);
}

/* ---- the zone packets ---- */

/* A packet of the zone that was named last. */
#define OF_THE_ZONE(NAME, field)                                                                   \
    case NAME:                                                                                     \
        sub.name = NAME;                                                                           \
        sub.field = packet->field;                                                                 \
        zone_packet(core, core->zone, &sub);                                                       \
        return true

static bool
zone_packets(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktZoneSubPacket sub = { 0 };
    struct GameWorldZone* const zone = &core->zone;

    switch( packet->packet_type )
    {
    case PKT_NAME_UPDATE_ZONE_PARTIAL_FOLLOWS:
        *zone = zone_of(
            core,
            packet->_update_zone_partial_follows.base_x,
            packet->_update_zone_partial_follows.base_z,
            packet->_update_zone_partial_follows.level);
        return true;
    case PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS:
        *zone = zone_of(
            core,
            packet->_update_zone_full_follows.base_x,
            packet->_update_zone_full_follows.base_z,
            packet->_update_zone_full_follows.level);
        sub.name = PKT_NAME_UPDATE_ZONE_FULL_FOLLOWS;
        zone_packet(core, *zone, &sub);
        return true;
    case PKT_NAME_UPDATE_ZONE_PARTIAL_ENCLOSED:
        *zone = zone_of(
            core,
            packet->_update_zone_enclosed.base_x,
            packet->_update_zone_enclosed.base_z,
            packet->_update_zone_enclosed.level);
        for( int i = 0; i < packet->_update_zone_enclosed.count; i++ )
            zone_packet(core, *zone, &packet->_update_zone_enclosed.entries[i]);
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
            .pos = pos_of(packet->_map_anim_specific.x, packet->_map_anim_specific.z),
            .id = packet->_map_anim_specific.id,
            .height = packet->_map_anim_specific.height,
            .delay = packet->_map_anim_specific.delay
        };
        zone_packet(
            core,
            zone_of(core, packet->_map_anim_specific.x, packet->_map_anim_specific.z, -1),
            &sub);
        return true;
    case PKT_NAME_LOC_ANIM_SPECIFIC:
        sub.name = PKT_NAME_LOC_ANIM;
        sub._loc_anim = (struct PktLocAnim){
            .pos = pos_of(packet->_loc_anim_specific.x, packet->_loc_anim_specific.z),
            .info = packet->_loc_anim_specific.info,
            .seq_id = packet->_loc_anim_specific.seq_id
        };
        zone_packet(
            core,
            zone_of(core, packet->_loc_anim_specific.x, packet->_loc_anim_specific.z, -1),
            &sub);
        return true;
    case PKT_NAME_PROJANIM_SPECIFIC:
        projectile_packet(core, &packet->_projanim_specific);
        return true;
    case PKT_NAME_OBJ_ADD_SPECIFIC:
    case PKT_NAME_OBJ_DEL_SPECIFIC:
    case PKT_NAME_OBJ_COUNT_SPECIFIC:
    case PKT_NAME_OBJ_ENABLED_OPS_SPECIFIC:
        item_packet(core, packet->packet_type, &packet->_obj_specific);
        return true;
    case PKT_NAME_OBJ_CUSTOMISE_SPECIFIC:
    case PKT_NAME_OBJ_UNCUSTOMISE_SPECIFIC:
        customise_packet(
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
name_squares(
    struct WorldAsk* ask,
    int side,
    int32_t const* copied)
{
    int const west = ask->zone_x * 8 - side / 2;
    int const south = ask->zone_z * 8 - side / 2;

    for( int i = 0; copied && i < PKT_MAP_REBUILD_ZONES; i++ )
        if( copied[i] != 0 )
            add_square(ask, (copied[i] >> 14 & 0x3ff) >> 3, (copied[i] >> 3 & 0x7ff) >> 3);
    for( int x = west >> 6; !copied && x <= (west + side - 1) >> 6; x++ )
        for( int z = south >> 6; z <= (south + side - 1) >> 6; z++ )
            add_square(ask, x, z);
}

static void
want(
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

    name_squares(&ask, side, copied);
    count = ask.square_count;
    for( int i = 0; i < count * 2; i++ )
        squares[i] = ask.squares[i];
    WorldAsk_Centre(&ask, zone_x, zone_z, side, squares, count, copied);
    GameCore_WantWorldWindow(core, &ask);
}

/* Before revision 237 the locs of a map square are encrypted, and the packet has a key for each
 * square of its map, in the order of name_squares. The platform keeps them beside the cache. */
static void
keep_keys(
    struct GameCore* core,
    struct PktMapRebuild const* p)
{
    enum
    {
        SIDE = 104 /* of the server's map, in tiles, however large ours is */
    };
    struct WorldAsk ask = { .zone_x = p->zonex, .zone_z = p->zonez };

    if( !p->region_keys || !core->host->store )
        return;
    name_squares(&ask, SIDE, p->zones);
    if( ask.square_count != p->region_count )
    {
        TORIRS_LOG(
            "world: %d keys for a map of %d squares: none is used\n",
            p->region_count,
            ask.square_count);
        return;
    }
    for( int i = 0; i < ask.square_count; i++ )
        (void)Platform_IO_MapKeyPut(
            core->host->store, ask.squares[i * 2], ask.squares[i * 2 + 1], &p->region_keys[i * 4]);
}

/* Of the big map, whatever area the packet names (the real client reads that and drops it). */
static void
rebuild(
    struct GameCore* core,
    struct PktMapRebuild const* p)
{
    struct RS_RebuildRegion* const last = &core->rebuild;
    bool const forced = RS_RebuildRegion_TakeForced(last);

    /* The same place again is no news; the real client does not answer it either. An instance may
     * have other zones at the same place. */
    keep_keys(core, p);
    if( !p->zones && !forced && RS_RebuildRegion_IsCentre(last, p->zonex, p->zonez) )
        return;
    want(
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
GameCore_RebuildMap(struct GameCore* core)
{
    struct RS_RebuildRegion const* const last = &core->rebuild;

    if( RS_RebuildRegion_CentreX(last) >= 0 )
        want(
            core,
            WORLDVIEW_ROOT,
            RS_RebuildRegion_CentreX(last),
            RS_RebuildRegion_CentreZ(last),
            core->revision->profile.memory.working_map,
            RS_RebuildRegion_InstanceActive(last) ? RS_RebuildRegion_InstanceGrid(last) : NULL);
}

static void
rebuild_deck(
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
    want(core, view, p->base_x / 8 + side / 16, p->base_z / 8 + side / 16, side, zones);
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
        rebuild(core, &packet->_map_rebuild);
        return true;
    case PKT_NAME_REBUILD_WORLDENTITY:
        rebuild_deck(core, &packet->_rebuild_wev);
        return true;
    case PKT_NAME_PLAYER_INFO:
        GameCore_ApplyPlayers(core, packet->_player_info.data, packet->_player_info.length);
        return true;
    case PKT_NAME_NPC_INFO:
    case PKT_NAME_NPC_INFO_LARGE:
        GameCore_ApplyNpcs(core, &packet->_npc_info);
        return true;
    case PKT_NAME_WORLDENTITY_INFO:
        GameCore_ApplyBoats(core, &packet->_worldentity_info);
        return true;
    case PKT_NAME_CLEAR_ENTITIES:
        GameCore_ClearEntities(core);
        return true;
    case PKT_NAME_SET_ACTIVE_WORLD:
        set_active_world(w, &packet->_set_active_world);
        return true;
    case PKT_NAME_SET_NPC_UPDATE_ORIGIN:
        RS_NpcUpdateOrigin_Set(
            &core->npc_origin, packet->_set_npc_update_origin.x, packet->_set_npc_update_origin.z);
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
        GameCore_SetActorGraphic(
            core,
            packet->packet_type == PKT_NAME_NPC_SPOTANIM_SPECIFIC,
            &packet->_entity_spotanim_specific);
        return true;
    case PKT_NAME_NPC_HEADICON_SPECIFIC:
        GameCore_SetNpcHeadIcon(core, &packet->_npc_headicon_specific);
        return true;
    case PKT_NAME_RESET_ANIMS:
        /* step 5: Scene: every animation from its first frame */
        return true;
    default:
        return zone_packets(core, packet);
    }
}
