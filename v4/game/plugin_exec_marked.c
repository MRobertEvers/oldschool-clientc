/*
 * PluginExec, of what scripts mark in the world (their ops highlight_...): npcs, items, locs,
 * players and tiles, each by its type or as this one. v3's nxt_highlight draws them.
 *
 * It is looked up once for each picture, for what is marked moves. A loc does not, and there are
 * thousands: those that are marked are remembered until a script marks something else, or a loc
 * changes.
 */
#include "game/core.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_highlight.h"
#include "mem/torirs_mem.h"
#include "plugins/plugins.h"
#include "world/game_world.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct RS_HighlightState const*
marks_of(struct GameCore* core)
{
    return &core->cs2->tables->highlight;
}

/* As the group says that it is to look. */
static void
add(
    struct GameCore* core,
    struct PluginMarked* onto,
    struct ToriRS_HighlightItem const* what,
    enum RS_HighlightKind kind,
    int group,
    int flags)
{
    struct RS_HighlightState const* const marks = marks_of(core);
    struct RS_HighlightStyle const* const style = &marks->style[kind][group];
    struct ToriRS_HighlightItem* item;

    if( !RS_HighlightGroupLive(marks, kind, group) )
        return;
    if( onto->count == onto->cap )
    {
        onto->cap = onto->cap ? onto->cap * 2 : 16;
        onto->items = ToriMem_Realloc(
            ToriMem_Plugins(), onto->items, (size_t)onto->cap * sizeof(*onto->items));
        assert(onto->items);
    }
    item = &onto->items[onto->count++];
    *item = *what;
    item->rgb = (uint32_t)style->colour & 0xffffff;
    item->opacity = style->opacity;
    item->outline_width = style->outline_width;
    item->flags = style->flags | flags;
}

/* What it may be marked by. */
struct Subject
{
    enum RS_HighlightKind by_type;
    int type;
    int other_type; /* what a varp makes of it. -1: nothing */
    enum RS_HighlightKind by_itself;
    int self;
    bool by_place; /* itself: that type on its tile */
};

/* False: it is in none of these groups, and not worth a look at its name. */
static bool
any_named(
    struct RS_HighlightState const* marks,
    enum RS_HighlightKind kind)
{
    for( int i = 0; i < marks->named_count; i++ )
        if( marks->named[i].kind == (int)kind )
            return true;
    return false;
}

static void
add_if_marked(
    struct GameCore* core,
    struct PluginMarked* onto,
    struct ToriRS_HighlightItem const* what,
    struct Subject const* s)
{
    struct RS_HighlightState const* const marks = marks_of(core);
    int const coord = RS_HIGHLIGHT_COORD(what->level, what->tile_x, what->tile_z);

    for( int i = 0; i < marks->member_count[s->by_type]; i++ )
    {
        struct RS_HighlightMember const* const m = &marks->member[s->by_type][i];

        if( m->key == s->type || (s->other_type >= 0 && m->key == s->other_type) )
            add(core, onto, what, s->by_type, m->group, m->flags);
    }
    for( int i = 0; i < marks->member_count[s->by_itself]; i++ )
    {
        struct RS_HighlightMember const* const m = &marks->member[s->by_itself][i];

        if( m->key == s->self && (!s->by_place || m->coord == coord) )
            add(core, onto, what, s->by_itself, m->group, m->flags);
    }
    for( int i = 0; i < marks->named_count; i++ )
        if( marks->named[i].kind == RS_HIGHLIGHT_OPGROUP &&
            strcmp(marks->named[i].name, what->name) == 0 )
        {
            add(core, onto, what, RS_HIGHLIGHT_OPGROUP, marks->named[i].group, 0);
            return;
        }
}

static bool
may_be_marked(
    struct RS_HighlightState const* marks,
    enum RS_HighlightKind by_type,
    enum RS_HighlightKind by_itself)
{
    return marks->member_count[by_type] > 0 || marks->member_count[by_itself] > 0 ||
           any_named(marks, RS_HIGHLIGHT_OPGROUP);
}

static struct ToriRS_HighlightItem
item_at(
    struct World const* world,
    int kind,
    int entity,
    struct WorldEntityFacet_GridPosition const* at,
    char const* name)
{
    struct ToriRS_HighlightItem item = {
        .kind = kind,
        .element_id = entity,
        .tile_x = world->_base_tile_x + at->x,
        .tile_z = world->_base_tile_z + at->z,
        .level = at->level,
        .size_x = 1,
        .size_z = 1,
        .fine_x = at->x * 128 + 64,
        .fine_z = at->z * 128 + 64,
    };

    snprintf(item.name, sizeof(item.name), "%s", name);
    return item;
}

static void
find_locs(
    struct GameCore* core,
    struct PluginMarked* onto)
{
    struct World* const root = core->world->root;
    struct World_EntityPool* const pool = &root->entities.scenery;

    onto->count = 0;
    if( !may_be_marked(marks_of(core), RS_HIGHLIGHT_LOCTYPE, RS_HIGHLIGHT_LOC) )
        return;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolGet(pool, i);
        struct ToriRS_HighlightItem item = item_at(
            root, TORIRS_HIGHLIGHT_LOC, loc->element_id, &loc->grid_position, loc->info->name);

        item.size_x = loc->size_x > 0 ? loc->size_x : 1;
        item.size_z = loc->size_z > 0 ? loc->size_z : 1;
        add_if_marked(
            core,
            onto,
            &item,
            &(struct Subject){
                RS_HIGHLIGHT_LOCTYPE, loc->loc_id, -1, RS_HIGHLIGHT_LOC, loc->loc_id, true });
    }
}

static void
find_npcs(
    struct GameCore* core,
    struct PluginMarked* onto)
{
    struct World* const root = core->world->root;
    struct World_EntityPool* const pool = &root->entities.npc;

    if( !may_be_marked(marks_of(core), RS_HIGHLIGHT_NPCTYPE, RS_HIGHLIGHT_NPC) )
        return;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* const npc = World_EntityPoolGet(pool, i);
        struct ToriRS_HighlightItem item = item_at(
            root, TORIRS_HIGHLIGHT_NPC, npc->element_id, &npc->grid_position, npc->labels->name);

        item.fine_x = (int)npc->draw_position.x;
        item.fine_z = (int)npc->draw_position.z;
        item.size_x = item.size_z = npc->size > 0 ? npc->size : 1;
        add_if_marked(
            core,
            onto,
            &item,
            &(struct Subject){ RS_HIGHLIGHT_NPCTYPE,
                               npc->npc_id,
                               npc->base_npc_id,
                               RS_HIGHLIGHT_NPC,
                               npc->server_slot,
                               false });
    }
}

static void
find_items(
    struct GameCore* core,
    struct PluginMarked* onto)
{
    struct World* const root = core->world->root;
    struct World_EntityPool* const pool = &root->entities.obj_stack;

    if( !may_be_marked(marks_of(core), RS_HIGHLIGHT_OBJTYPE, RS_HIGHLIGHT_OBJ) )
        return;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* const it = World_EntityPoolGet(pool, i);
        struct ToriRS_HighlightItem const item =
            item_at(root, TORIRS_HIGHLIGHT_OBJ, it->element_id, &it->grid_position, it->name);

        add_if_marked(
            core,
            onto,
            &item,
            &(struct Subject){
                RS_HIGHLIGHT_OBJTYPE, it->obj_id, -1, RS_HIGHLIGHT_OBJ, it->obj_id, true });
    }
}

static void
find_players(
    struct GameCore* core,
    struct PluginMarked* onto)
{
    struct RS_HighlightState const* const marks = marks_of(core);
    struct World* const root = core->world->root;
    struct World_EntityPool* const pool = &root->entities.player;

    if( !any_named(marks, RS_HIGHLIGHT_PLAYER) )
        return;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* const player = World_EntityPoolGet(pool, i);
        struct ToriRS_HighlightItem item = item_at(
            root,
            TORIRS_HIGHLIGHT_PLAYER,
            player->element_id,
            &player->grid_position,
            World_PlayerName(root, player));

        item.fine_x = (int)player->draw_position.x;
        item.fine_z = (int)player->draw_position.z;
        for( int m = 0; m < marks->named_count; m++ )
            if( marks->named[m].kind == RS_HIGHLIGHT_PLAYER &&
                strcmp(marks->named[m].name, World_PlayerName(root, player)) == 0 )
                add(core, onto, &item, RS_HIGHLIGHT_PLAYER, marks->named[m].group, 0);
    }
}

static void
find_tiles(
    struct GameCore* core,
    struct PluginMarked* onto)
{
    struct RS_HighlightState const* const marks = marks_of(core);
    struct World const* const root = core->world->root;

    for( int i = 0; i < marks->member_count[RS_HIGHLIGHT_TILE]; i++ )
    {
        struct RS_HighlightMember const* const m = &marks->member[RS_HIGHLIGHT_TILE][i];
        struct WorldEntityFacet_GridPosition const at = {
            .x = (int16_t)(RS_HIGHLIGHT_COORD_X(m->coord) - root->_base_tile_x),
            .z = (int16_t)(RS_HIGHLIGHT_COORD_Z(m->coord) - root->_base_tile_z),
            .level = (uint8_t)RS_HIGHLIGHT_COORD_PLANE(m->coord),
        };
        struct ToriRS_HighlightItem const item = item_at(root, TORIRS_HIGHLIGHT_TILE, -1, &at, "");

        add(core, onto, &item, RS_HIGHLIGHT_TILE, m->group, m->flags);
    }
}

static void
find_all(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;
    int const revision = marks_of(core)->revision;
    int count;

    p->marked.count = 0;
    if( !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    find_tiles(core, &p->marked);
    find_npcs(core, &p->marked);
    find_players(core, &p->marked);
    if( p->marked_locs_of != revision )
        find_locs(core, &p->marked_locs);
    p->marked_locs_of = revision;
    count = p->marked.count;
    if( p->marked_locs.count > 0 )
    {
        p->marked.cap = p->marked.cap > count + p->marked_locs.count ? p->marked.cap
                                                                     : count + p->marked_locs.count;
        p->marked.items = ToriMem_Realloc(
            ToriMem_Plugins(), p->marked.items, (size_t)p->marked.cap * sizeof(*p->marked.items));
        assert(p->marked.items);
        memcpy(
            p->marked.items + count,
            p->marked_locs.items,
            (size_t)p->marked_locs.count * sizeof(*p->marked.items));
        p->marked.count += p->marked_locs.count;
    }
    find_items(core, &p->marked);
}

static int
highlight_next(
    void* user,
    int iterator,
    struct ToriRS_HighlightItem* out)
{
    struct GameCore* const core = user;
    struct PluginMarked const* const marked = &core->plugins->marked;
    int const at = iterator < 0 ? 0 : iterator + 1;

    if( iterator < 0 )
        find_all(core);
    if( at >= marked->count )
        return -1;
    *out = marked->items[at];
    out->overhead_height =
        out->element_id > 0 ? GameCore_PluginThingHeight(core, out->element_id) : 0;
    return at;
}

/* ---- before there is a host ---- */

static bool
any_live(
    struct RS_HighlightState const* marks,
    enum RS_HighlightKind kind)
{
    bool any = false;

    for( int i = 0; i < marks->member_count[kind]; i++ )
        any |= RS_HighlightGroupLive(marks, kind, marks->member[kind][i].group);
    for( int i = 0; i < marks->named_count; i++ )
        any |= marks->named[i].kind == (int)kind &&
               RS_HighlightGroupLive(marks, kind, marks->named[i].group);
    return any;
}

static bool
loc_is_marked(
    struct RS_HighlightState const* marks,
    struct WorldEntity_Scenery const* loc)
{
    static enum RS_HighlightKind const kinds[] = { RS_HIGHLIGHT_LOCTYPE, RS_HIGHLIGHT_LOC };

    for( int k = 0; k < 2; k++ )
        for( int i = 0; i < marks->member_count[kinds[k]]; i++ )
            if( marks->member[kinds[k]][i].key == loc->loc_id &&
                RS_HighlightGroupLive(marks, kinds[k], marks->member[kinds[k]][i].group) )
                return true;
    return false;
}

static bool
any_loc_is_marked(struct GameCore* core)
{
    struct RS_HighlightState const* const marks = marks_of(core);
    struct World_EntityPool* const pool = &core->world->root->entities.scenery;
    bool any = false;

    if( any_live(marks, RS_HIGHLIGHT_LOC) || any_live(marks, RS_HIGHLIGHT_LOCTYPE) )
        for( int i = World_EntityPoolHead(pool); !any && i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
            any = loc_is_marked(marks, World_EntityPoolGet(pool, i));
    return any;
}

void
GameCore_FindHighlighted(struct GameCore* core)
{
    struct PluginMarked found = { 0 };
    bool any;

    if( core->plugins || !core->marks || !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    /* A mark by name may be of anything: it is not looked for here, but is reason enough. */
    any = any_live(marks_of(core), RS_HIGHLIGHT_OPGROUP) ||
          (core->marks_or_locs_changed && any_loc_is_marked(core));
    core->marks_or_locs_changed = false;
    if( !any )
    {
        find_tiles(core, &found);
        find_npcs(core, &found);
        find_players(core, &found);
        find_items(core, &found);
        any = found.count > 0;
        ToriMem_Free(ToriMem_Plugins(), found.items);
    }
    if( any )
        GameCore_LoadBuiltInPlugins(core);
}

void
GameCore_NoteScriptHighlight(struct GameCore* core)
{
    core->marks_or_locs_changed = true;
    core->marks = false;
    for( int kind = 0; !core->plugins && kind < RS_HIGHLIGHT_KIND_COUNT; kind++ )
        core->marks |= any_live(marks_of(core), kind);
}

void
PluginExec_Marked(struct ToriRS_PluginEngine* t)
{
    t->highlight_next = highlight_next;
}
