#include "pluginsnapshots/highlight_snapshots.h"

#include "game/rs_highlight.h"
#include "game/rs_instance_grid.h"
#include "mem/torirs_mem.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* One search: what is highlighted, where, and the list that it goes into. */
struct Search
{
    struct RS_HighlightState const* highlights;
    struct GameWorld* world;
    struct World const* map; /* the root map */
    struct HighlightList* list;
};

/* ---- the list ---- */

static void
reserve_items(
    struct HighlightList* list,
    int count)
{
    if( count <= list->capacity )
        return;
    list->capacity = list->capacity * 2 > count ? list->capacity * 2 : count;
    list->capacity = list->capacity > 16 ? list->capacity : 16;
    list->items = ToriMem_Realloc(
        ToriMem_Plugins(), list->items, (size_t)list->capacity * sizeof(*list->items));
    assert(list->items);
}

/* With the style of its group. Nothing is added of a group that is switched off. */
static void
add_item(
    struct Search const* search,
    struct ToriRS_HighlightItem const* found,
    enum RS_HighlightKind kind,
    int group,
    int member_flags)
{
    struct RS_HighlightStyle const* const style = &search->highlights->style[kind][group];
    struct HighlightList* const list = search->list;
    struct ToriRS_HighlightItem* item;

    if( !RS_HighlightGroupLive(search->highlights, kind, group) )
        return;
    reserve_items(list, list->count + 1);
    item = &list->items[list->count++];
    *item = *found;
    item->rgb = (uint32_t)style->colour & 0xffffff;
    item->opacity = style->opacity;
    item->outline_width = style->outline_width;
    item->flags = style->flags | member_flags;
}

/* ---- which highlights something has ---- */

/* By what an entity can be highlighted. */
struct HighlightKeys
{
    enum RS_HighlightKind type_kind;
    int type;
    int base_type; /* before a varp made another of it. -1: none did */
    enum RS_HighlightKind single_kind;
    int single;
    bool single_has_tile; /* that one is known by its type and its tile */
};

/* Some group is by names, of that kind. */
static bool
has_named_group(
    struct RS_HighlightState const* highlights,
    enum RS_HighlightKind kind)
{
    for( int i = 0; i < highlights->named_count; i++ )
        if( highlights->named[i].kind == (int)kind )
            return true;
    return false;
}

/* Else no entity with keys of these kinds has to be looked at. */
static bool
has_highlights_for(
    struct RS_HighlightState const* highlights,
    enum RS_HighlightKind type_kind,
    enum RS_HighlightKind single_kind)
{
    return highlights->member_count[type_kind] > 0 || highlights->member_count[single_kind] > 0 ||
           has_named_group(highlights, RS_HIGHLIGHT_OPGROUP);
}

static void
add_if_highlighted(
    struct Search const* search,
    struct ToriRS_HighlightItem const* item,
    struct HighlightKeys const* keys)
{
    struct RS_HighlightState const* const highlights = search->highlights;
    int const coord = RS_HIGHLIGHT_COORD(item->level, item->tile_x, item->tile_z);

    for( int i = 0; i < highlights->member_count[keys->type_kind]; i++ )
    {
        struct RS_HighlightMember const* const member = &highlights->member[keys->type_kind][i];

        if( member->key == keys->type || (keys->base_type >= 0 && member->key == keys->base_type) )
            add_item(search, item, keys->type_kind, member->group, member->flags);
    }
    for( int i = 0; i < highlights->member_count[keys->single_kind]; i++ )
    {
        struct RS_HighlightMember const* const member = &highlights->member[keys->single_kind][i];

        if( member->key == keys->single && (!keys->single_has_tile || member->coord == coord) )
            add_item(search, item, keys->single_kind, member->group, member->flags);
    }
    for( int i = 0; i < highlights->named_count; i++ )
        if( highlights->named[i].kind == RS_HIGHLIGHT_OPGROUP &&
            strcmp(highlights->named[i].name, item->name) == 0 )
        {
            add_item(search, item, RS_HIGHLIGHT_OPGROUP, highlights->named[i].group, 0);
            return;
        }
}

/* ---- through the world ---- */

static struct ToriRS_HighlightItem
make_item(
    struct World const* map,
    int kind,
    int entity,
    struct WorldEntityFacet_GridPosition const* tile,
    char const* name)
{
    struct ToriRS_HighlightItem item = {
        .kind = kind,
        .element_id = entity,
        .tile_x = map->_base_tile_x + tile->x,
        .tile_z = map->_base_tile_z + tile->z,
        .level = tile->level,
        .size_x = 1,
        .size_z = 1,
        .fine_x = tile->x * 128 + 64,
        .fine_z = tile->z * 128 + 64,
    };

    snprintf(item.name, sizeof(item.name), "%s", name);
    return item;
}

static void
search_locs(struct Search const* search)
{
    struct WorldEntity_Scenery const* loc;

    if( !has_highlights_for(search->highlights, RS_HIGHLIGHT_LOCTYPE, RS_HIGHLIGHT_LOC) )
        return;
    for( int at = -1; (loc = GameWorld_NextLoc(search->map, &at)); )
    {
        struct ToriRS_HighlightItem item = make_item(
            search->map,
            TORIRS_HIGHLIGHT_LOC,
            loc->element_id,
            &loc->grid_position,
            loc->info->name);

        item.size_x = loc->size_x > 0 ? loc->size_x : 1;
        item.size_z = loc->size_z > 0 ? loc->size_z : 1;
        add_if_highlighted(
            search,
            &item,
            &(struct HighlightKeys){ .type_kind = RS_HIGHLIGHT_LOCTYPE,
                                     .type = loc->loc_id,
                                     .base_type = -1,
                                     .single_kind = RS_HIGHLIGHT_LOC,
                                     .single = loc->loc_id,
                                     .single_has_tile = true });
    }
}

static void
search_npcs(struct Search const* search)
{
    struct WorldEntity_NPC const* npc;

    if( !has_highlights_for(search->highlights, RS_HIGHLIGHT_NPCTYPE, RS_HIGHLIGHT_NPC) )
        return;
    for( int at = -1; (npc = GameWorld_NextNpc(search->world, &at)); )
    {
        struct ToriRS_HighlightItem item = make_item(
            search->map,
            TORIRS_HIGHLIGHT_NPC,
            npc->element_id,
            &npc->grid_position,
            npc->labels->name);

        item.fine_x = (int)npc->draw_position.x;
        item.fine_z = (int)npc->draw_position.z;
        item.size_x = item.size_z = npc->size > 0 ? npc->size : 1;
        add_if_highlighted(
            search,
            &item,
            &(struct HighlightKeys){ .type_kind = RS_HIGHLIGHT_NPCTYPE,
                                     .type = npc->npc_id,
                                     .base_type = npc->base_npc_id,
                                     .single_kind = RS_HIGHLIGHT_NPC,
                                     .single = npc->server_slot });
    }
}

static void
search_ground_items(struct Search const* search)
{
    struct WorldEntity_ObjStack const* ground_item;

    if( !has_highlights_for(search->highlights, RS_HIGHLIGHT_OBJTYPE, RS_HIGHLIGHT_OBJ) )
        return;
    for( int at = -1; (ground_item = GameWorld_NextItem(search->map, &at)); )
    {
        struct ToriRS_HighlightItem const item = make_item(
            search->map,
            TORIRS_HIGHLIGHT_OBJ,
            ground_item->element_id,
            &ground_item->grid_position,
            ground_item->name);

        add_if_highlighted(
            search,
            &item,
            &(struct HighlightKeys){ .type_kind = RS_HIGHLIGHT_OBJTYPE,
                                     .type = ground_item->obj_id,
                                     .base_type = -1,
                                     .single_kind = RS_HIGHLIGHT_OBJ,
                                     .single = ground_item->obj_id,
                                     .single_has_tile = true });
    }
}

/* Players are highlighted by their names alone. */
static void
search_players(struct Search const* search)
{
    struct RS_HighlightState const* const highlights = search->highlights;
    struct WorldEntity_Player const* player;

    if( !has_named_group(highlights, RS_HIGHLIGHT_PLAYER) )
        return;
    for( int at = -1; (player = GameWorld_NextPlayer(search->world, &at)); )
    {
        char const* const name = GameWorld_GetPlayerName(search->world, player);
        struct ToriRS_HighlightItem item = make_item(
            search->map, TORIRS_HIGHLIGHT_PLAYER, player->element_id, &player->grid_position, name);

        item.fine_x = (int)player->draw_position.x;
        item.fine_z = (int)player->draw_position.z;
        for( int i = 0; i < highlights->named_count; i++ )
            if( highlights->named[i].kind == RS_HIGHLIGHT_PLAYER &&
                strcmp(highlights->named[i].name, name) == 0 )
                add_item(search, &item, RS_HIGHLIGHT_PLAYER, highlights->named[i].group, 0);
    }
}

static void
add_tiles(
    struct Search const* search,
    struct RS_ShownTiles* tiles)
{
    struct RS_InstanceGrid const grid = GameWorld_GetInstanceGrid(search->world, WORLDVIEW_ROOT);

    RS_ShownTiles_Update(
        tiles,
        search->highlights,
        &grid,
        search->map->_base_tile_x,
        search->map->_base_tile_z,
        search->map->_scene_size);
    for( int i = 0; i < tiles->count; i++ )
    {
        int const coord = tiles->tiles[i].coord;
        struct WorldEntityFacet_GridPosition const tile = {
            .x = (int16_t)(RS_HIGHLIGHT_COORD_X(coord) - search->map->_base_tile_x),
            .z = (int16_t)(RS_HIGHLIGHT_COORD_Z(coord) - search->map->_base_tile_z),
            .level = (uint8_t)RS_HIGHLIGHT_COORD_PLANE(coord),
        };
        struct ToriRS_HighlightItem const item =
            make_item(search->map, TORIRS_HIGHLIGHT_TILE, -1, &tile, "");

        add_item(search, &item, RS_HIGHLIGHT_TILE, tiles->tiles[i].group, 0);
    }
}

/* ---- all of it ---- */

static struct Search
make_search(
    struct RS_HighlightState const* highlights,
    struct GameWorld* world,
    struct HighlightList* list)
{
    return (struct Search){
        .highlights = highlights,
        .world = world,
        .map = GameWorld_GetRootMap(world),
        .list = list,
    };
}

static void
append_list(
    struct HighlightList* list,
    struct HighlightList const* more)
{
    if( more->count == 0 )
        return;
    reserve_items(list, list->count + more->count);
    memcpy(&list->items[list->count], more->items, (size_t)more->count * sizeof(*more->items));
    list->count += more->count;
}

void
HighlightSnapshots_Init(struct HighlightSnapshots* h)
{
    assert(h);
    *h = (struct HighlightSnapshots){ .locs_revision = -1 };
}

void
HighlightSnapshots_Clear(struct HighlightSnapshots* h)
{
    assert(h);
    ToriMem_Free(ToriMem_Plugins(), h->all.items);
    ToriMem_Free(ToriMem_Plugins(), h->locs.items);
    RS_ShownTiles_Cleanup(&h->tiles);
    h->all = h->locs = (struct HighlightList){ 0 };
    h->locs_revision = -1;
}

void
HighlightSnapshots_NoteLocChange(struct HighlightSnapshots* h)
{
    assert(h);
    h->locs_revision = -1;
    h->needs_loc_search = true;
}

void
HighlightSnapshots_NoteMapChange(struct HighlightSnapshots* h)
{
    HighlightSnapshots_NoteLocChange(h);
    RS_ShownTiles_NoteSceneChange(&h->tiles);
}

void
HighlightSnapshots_Update(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights,
    struct GameWorld* world)
{
    struct Search search;
    struct Search loc_search;

    assert(h);
    assert(highlights);
    assert(world);
    h->all.count = 0;
    if( !GameWorld_HasMap(world, WORLDVIEW_ROOT) )
        return;
    search = make_search(highlights, world, &h->all);
    add_tiles(&search, &h->tiles);
    search_npcs(&search);
    search_players(&search);
    if( h->locs_revision != highlights->revision )
    {
        loc_search = make_search(highlights, world, &h->locs);
        h->locs.count = 0;
        search_locs(&loc_search);
        h->locs_revision = highlights->revision;
    }
    append_list(&h->all, &h->locs);
    search_ground_items(&search);
}

/* ---- while no plugin is loaded ---- */

/* A group of that kind is switched on and has members. */
static bool
has_active_group(
    struct RS_HighlightState const* highlights,
    enum RS_HighlightKind kind)
{
    for( int i = 0; i < highlights->member_count[kind]; i++ )
        if( RS_HighlightGroupLive(highlights, kind, highlights->member[kind][i].group) )
            return true;
    for( int i = 0; i < highlights->named_count; i++ )
        if( highlights->named[i].kind == (int)kind &&
            RS_HighlightGroupLive(highlights, kind, highlights->named[i].group) )
            return true;
    return false;
}

void
HighlightSnapshots_NoteScriptChange(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights)
{
    assert(h);
    assert(highlights);
    h->needs_loc_search = true;
    h->has_active_group = false;
    for( int kind = 0; kind < RS_HIGHLIGHT_KIND_COUNT; kind++ )
        h->has_active_group |= has_active_group(highlights, kind);
}

static bool
is_loc_highlighted(
    struct RS_HighlightState const* highlights,
    struct WorldEntity_Scenery const* loc)
{
    static enum RS_HighlightKind const kinds[] = { RS_HIGHLIGHT_LOCTYPE, RS_HIGHLIGHT_LOC };

    for( int k = 0; k < 2; k++ )
        for( int i = 0; i < highlights->member_count[kinds[k]]; i++ )
        {
            struct RS_HighlightMember const* const member = &highlights->member[kinds[k]][i];

            if( member->key == loc->loc_id &&
                RS_HighlightGroupLive(highlights, kinds[k], member->group) )
                return true;
        }
    return false;
}

static bool
has_highlighted_loc(
    struct RS_HighlightState const* highlights,
    struct World const* map)
{
    struct WorldEntity_Scenery const* loc;

    if( has_active_group(highlights, RS_HIGHLIGHT_LOC) ||
        has_active_group(highlights, RS_HIGHLIGHT_LOCTYPE) )
        for( int at = -1; (loc = GameWorld_NextLoc(map, &at)); )
            if( is_loc_highlighted(highlights, loc) )
                return true;
    return false;
}

static bool
has_highlighted_tile_or_entity(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights,
    struct GameWorld* world)
{
    struct HighlightList found = { 0 };
    struct Search const search = make_search(highlights, world, &found);

    add_tiles(&search, &h->tiles);
    search_npcs(&search);
    search_players(&search);
    search_ground_items(&search);
    ToriMem_Free(ToriMem_Plugins(), found.items);
    return found.count > 0;
}

bool
HighlightSnapshots_NeedsPlugin(
    struct HighlightSnapshots* h,
    struct RS_HighlightState const* highlights,
    struct GameWorld* world)
{
    bool searches_locs;

    assert(h);
    assert(highlights);
    assert(world);
    if( !h->has_active_group || !GameWorld_HasMap(world, WORLDVIEW_ROOT) )
        return false;
    searches_locs = h->needs_loc_search;
    h->needs_loc_search = false;
    /* A group by names may be of anything, and is reason enough without a search. */
    return has_active_group(highlights, RS_HIGHLIGHT_OPGROUP) ||
           (searches_locs && has_highlighted_loc(highlights, GameWorld_GetRootMap(world))) ||
           has_highlighted_tile_or_entity(h, highlights, world);
}
