/* The snapshot of game_snapshot.h: what is on the screen, as data. It only reads. */
#include "game/game_snapshot.h"

#include "game/core.h"
#include "game/pointer_changes.h"
#include "game/rs_minimenu_build.h"
#include "game/rs_player_stats.h"
#include "interface/component_roles.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/widgets.h"
#include "mem/torirs_mem.h"
#include "playerdata/stats.h"
#include "playerdata/variables.h"
#include "render/torirs_world_projection.h"
#include "revision/revision.h"
#include "session/session.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/ground.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    NEAR_PLANE = 50,
    BODY_MIDDLE = 60, /* over the ground: feet may stand behind a table */
    ITEM_MIDDLE = 10,
    TILE = 128,
    /* So near its edge a body is half under the frame. */
    VIEW_MARGIN = 12
};

/* A colour (<col=ffff00>, @yel@) or a picture in a text is no word of it; a new line is a
 * space. */
static void
copy_plain_text(
    char* to,
    size_t size,
    char const* from)
{
    size_t used = 0;

    for( char const* at = from; *at && used + 1 < size; at++ )
    {
        char const* const end = *at == '<' ? strchr(at, '>') : NULL;

        if( *at == '@' && at[1] && at[2] && at[3] && at[4] == '@' )
        {
            at += 4;
            continue;
        }
        if( !end )
        {
            to[used++] = *at;
            continue;
        }
        if( strncmp(at, "<br>", 4) == 0 )
            to[used++] = ' ';
        else if( strncmp(at, "<lt>", 4) == 0 )
            to[used++] = '<';
        else if( strncmp(at, "<gt>", 4) == 0 )
            to[used++] = '>';
        at = end;
    }
    to[used] = '\0';
}

/* ---- in the 3D view ---- */

/* x, z: fine units of the big map; `y`: down from sea level, as v3 counts. */
static bool
project_point(
    struct GameCore* core,
    int x,
    int z,
    int y,
    int* screen_x,
    int* screen_y)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct WorldPictureCamera eye;

    if( view->kind != UITREE_EMIT_WORLD || x < TILE || z < TILE )
        return false;
    eye = GameCore_GetPictureCamera(core);
    return ToriRS_WorldProjectPoint(
               &eye.camera,
               &eye.pos,
               view->x,
               view->y,
               view->w,
               view->h,
               NEAR_PLANE,
               x,
               y,
               z,
               screen_x,
               screen_y) != 0;
}

static bool
is_in_view(
    struct GameCore const* core,
    int x,
    int y,
    int margin)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;

    return x >= view->x + margin && x < view->x + view->w - margin && y >= view->y + margin &&
           y < view->y + view->h - margin;
}

static void
place_entity(
    struct GameCore* core,
    struct SnapshotEntity* e,
    int x,
    int z,
    int y)
{
    e->on_screen = project_point(core, x, z, y, &e->screen_x, &e->screen_y) &&
                   is_in_view(core, e->screen_x, e->screen_y, VIEW_MARGIN);
    e->covered = e->on_screen && !GameCore_IsPointerOverWorld(core, e->screen_x, e->screen_y);
}

/* ---- who and what is there ---- */

static struct SnapshotEntity*
add_entity(struct GameSnapshot* out)
{
    struct SnapshotEntity* e;

    if( out->entity_count == out->entity_capacity )
    {
        out->entity_capacity = out->entity_capacity ? out->entity_capacity * 2 : 64;
        out->entities = ToriMem_Realloc(
            ToriMem_Process(),
            out->entities,
            (size_t)out->entity_capacity * sizeof(*out->entities));
        assert(out->entities);
    }
    e = &out->entities[out->entity_count++];
    *e = (struct SnapshotEntity){ .slot = -1,
                                  .type = -1,
                                  .count = 1,
                                  .width = 1,
                                  .depth = 1,
                                  .shape = -1,
                                  .animation = -1,
                                  .health = -1 };
    return e;
}

static int
find_playing_sequence(struct WorldEntityFacet_Animation const* animation)
{
    return animation->primary.anim_id > 0 ? animation->primary.anim_id : -1;
}

/* Where the server has them: a step that is still to be walked counts. */
static void
find_true_tile(
    struct GameCore* core,
    int home_view,
    struct WorldEntityFacet_Pathing const* pathing,
    struct WorldEntityFacet_GridPosition const* grid,
    int* x,
    int* z)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct Worldview const* const deck =
        home_view != WORLDVIEW_ROOT && GameWorld_HasView(core->world, home_view)
            ? GameWorld_GetView(core->world, home_view)
            : NULL;

    *x = (deck ? deck->base_x : map->_base_tile_x) +
         (pathing->route_length > 0 ? pathing->route_x[0] : grid->x);
    *z = (deck ? deck->base_z : map->_base_tile_z) +
         (pathing->route_length > 0 ? pathing->route_z[0] : grid->z);
}

static void
place_actor(
    struct GameCore* core,
    struct SnapshotEntity* e,
    struct WorldEntityFacet_ViewPlacement const* placement,
    struct WorldEntityFacet_DrawPosition const* drawn)
{
    int x = (int)drawn->x;
    int z = (int)drawn->z;

    if( placement->home_view != WORLDVIEW_ROOT &&
        GameWorld_HasView(core->world, placement->home_view) )
        GameWorld_DeckToRootPosition(core->world, placement->home_view, &x, &z);
    place_entity(
        core,
        e,
        x,
        z,
        Ground_GetHeight(GameWorld_GetRootMap(core->world), x, z, e->level) - BODY_MIDDLE);
}

static void
list_npcs(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    struct WorldEntity_NPC const* npc;
    int at = -1;

    while( (npc = GameWorld_NextNpc(core->world, &at)) )
    {
        struct SnapshotEntity* e;

        if( npc->server_slot < 0 || npc->multinpc_hidden )
            continue;
        e = add_entity(out);
        e->slot = npc->server_slot;
        e->type = npc->npc_id;
        e->level = npc->grid_position.level;
        e->width = e->depth = npc->size > 0 ? npc->size : 1;
        e->animation = find_playing_sequence(&npc->animation);
        copy_plain_text(e->name, sizeof(e->name), npc->labels->name);
        find_true_tile(
            core, npc->view_placement.home_view, &npc->pathing, &npc->grid_position, &e->x, &e->z);
        if( npc->combat.healthbar_type >= 0 )
            e->health = npc->combat.healthbar_end_fill;
        for( int i = 0; i < SNAPSHOT_OPTIONS; i++ )
            if( npc->visible_ops >> i & 1 )
                snprintf(e->options[i], sizeof(e->options[i]), "%s", npc->labels->actions[i].name);
        place_actor(core, e, &npc->view_placement, &npc->draw_position);
    }
}

static void
list_players(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    struct WorldEntity_Player const* player;
    int at = -1;

    while( (player = GameWorld_NextPlayer(core->world, &at)) )
    {
        struct SnapshotEntity* const e = add_entity(out);

        e->slot = player->server_pid;
        e->level = player->grid_position.level;
        e->animation = find_playing_sequence(&player->animation);
        copy_plain_text(e->name, sizeof(e->name), GameWorld_GetPlayerName(core->world, player));
        find_true_tile(
            core,
            player->view_placement.home_view,
            &player->pathing,
            &player->grid_position,
            &e->x,
            &e->z);
        place_actor(core, e, &player->view_placement, &player->draw_position);
    }
}

static void
list_locs(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldEntity_Scenery const* loc;
    int at = -1;

    while( (loc = GameWorld_NextLoc(map, &at)) )
    {
        struct SnapshotEntity* e;
        struct GroundPosition middle;

        if( !loc->interactive )
            continue;
        e = add_entity(out);
        e->type = loc->loc_id;
        e->shape = loc->shape;
        e->x = map->_base_tile_x + loc->grid_position.x;
        e->z = map->_base_tile_z + loc->grid_position.z;
        e->level = loc->grid_position.level;
        e->width = loc->size_x > 0 ? loc->size_x : 1;
        e->depth = loc->size_z > 0 ? loc->size_z : 1;
        copy_plain_text(e->name, sizeof(e->name), loc->info->name);
        for( int i = 0; i < SNAPSHOT_OPTIONS; i++ )
            snprintf(e->options[i], sizeof(e->options[i]), "%s", loc->info->actions[i].name);
        middle = Ground_GetLocPosition(map, loc);
        place_entity(core, e, middle.x, middle.z, middle.y - BODY_MIDDLE);
    }
}

static void
list_ground_items(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldEntity_ObjStack const* item;
    int at = -1;

    while( (item = GameWorld_NextItem(map, &at)) )
    {
        struct SnapshotEntity* const e = add_entity(out);

        e->type = item->obj_id;
        e->count = item->count;
        e->x = map->_base_tile_x + item->grid_position.x;
        e->z = map->_base_tile_z + item->grid_position.z;
        e->level = item->grid_position.level;
        copy_plain_text(e->name, sizeof(e->name), item->name);
        for( int i = 0; i < SNAPSHOT_OPTIONS; i++ )
            snprintf(e->options[i], sizeof(e->options[i]), "%s", item->actions[i].name);
        place_entity(
            core,
            e,
            item->grid_position.x * TILE + TILE / 2,
            item->grid_position.z * TILE + TILE / 2,
            Ground_GetItemHeight(map, item) - ITEM_MIDDLE);
    }
}

static void
find_tile(
    struct GameCore* core,
    struct SnapshotQuestion const* question,
    struct GameSnapshot* out)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    int const x = question->tile_x - map->_base_tile_x;
    int const z = question->tile_z - map->_base_tile_z;
    int middle_x;
    int middle_z;
    int height;

    out->tile_is_loaded = x >= 1 && z >= 1 && x < map->_scene_size - 1 && z < map->_scene_size - 1;
    if( !out->tile_is_loaded )
        return;
    middle_x = x * TILE + TILE / 2;
    middle_z = z * TILE + TILE / 2;
    height = Ground_GetHeight(map, middle_x, middle_z, GameWorld_GetPlayerLevel(core->world));
    out->tile_is_in_view = project_point(
                               core,
                               middle_x,
                               middle_z,
                               height - question->tile_height,
                               &out->tile_screen_x,
                               &out->tile_screen_y) &&
                           is_in_view(core, out->tile_screen_x, out->tile_screen_y, 0);
    out->tile_is_covered =
        out->tile_is_in_view &&
        !GameCore_IsPointerOverWorld(core, out->tile_screen_x, out->tile_screen_y);
}

/* ---- the interface ---- */

static struct SnapshotRect
clip_rect(
    struct SnapshotRect rect,
    struct InterfaceBox const* to)
{
    int const right =
        rect.x + rect.width < to->x + to->width ? rect.x + rect.width : to->x + to->width;
    int const bottom =
        rect.y + rect.height < to->y + to->height ? rect.y + rect.height : to->y + to->height;

    rect.x = rect.x > to->x ? rect.x : to->x;
    rect.y = rect.y > to->y ? rect.y : to->y;
    rect.width = right > rect.x ? right - rect.x : 0;
    rect.height = bottom > rect.y ? bottom - rect.y : 0;
    return rect;
}

/* As much of it as the layers show that it lies in. */
static void
find_seen_rect(
    struct GameCore* core,
    int32_t node,
    struct InterfaceBox const* drawn,
    struct SnapshotComponent* out)
{
    struct SnapshotRect seen = { drawn->x, drawn->y, drawn->width, drawn->height };

    for( int32_t in = Interface_FindParent(core->interface, node); in >= 0;
         in = Interface_FindParent(core->interface, in) )
    {
        struct InterfaceBox box;

        if( Interface_DescribeNode(core->interface, in).type == UIELEM_RS_LAYER &&
            Interface_GetLastBox(core->interface, in, &box) )
            seen = clip_rect(seen, &box);
    }
    out->scrolled_out = seen.width == 0 || seen.height == 0;
    out->rect = out->scrolled_out
                    ? (struct SnapshotRect){ drawn->x, drawn->y, drawn->width, drawn->height }
                    : seen;
}

static void
add_component(
    struct GameCore* core,
    int32_t node,
    struct GameSnapshot* out)
{
    struct InterfaceNode const is = Interface_DescribeNode(core->interface, node);
    struct InterfaceWidgetDetail detail;
    struct InterfaceBox drawn;
    struct SnapshotComponent* c;

    if( !Interface_GetLastBox(core->interface, node, &drawn) ||
        !Interface_IsWidgetVisible(core->interface, &core->tree_host, -1, node) )
        return;
    if( out->component_count == out->component_capacity )
    {
        out->component_capacity = out->component_capacity ? out->component_capacity * 2 : 256;
        out->components = ToriMem_Realloc(
            ToriMem_Process(),
            out->components,
            (size_t)out->component_capacity * sizeof(*out->components));
        assert(out->components);
    }
    Interface_ReadWidgetDetail(core->interface, node, &detail);
    c = &out->components[out->component_count++];
    *c = (struct SnapshotComponent){ .component = is.child >= 0 ? is.parent : is.component,
                                     .child = is.child,
                                     .kind = is.type,
                                     .obj = is.obj,
                                     .count = detail.obj_count };
    copy_plain_text(c->text, sizeof(c->text), detail.text);
    for( int i = 0; i < SNAPSHOT_COMPONENT_OPTIONS && i < detail.operation_count; i++ )
        copy_plain_text(c->options[i], sizeof(c->options[i]), detail.operations[i]);
    if( detail.operation_count == 0 && detail.option )
        copy_plain_text(c->options[0], sizeof(c->options[0]), detail.option);
    find_seen_rect(core, node, &drawn, c);
}

static void
list_components(
    struct GameCore* core,
    int group,
    struct GameSnapshot* out)
{
    for( int32_t node = -1; (node = Interface_NextNode(core->interface, node)) >= 0; )
    {
        struct InterfaceNode const is = Interface_DescribeNode(core->interface, node);

        if( group < 0 || (is.child >= 0 ? is.parent : is.component) >> 16 == group )
            add_component(core, node, out);
    }
}

/* The text of a component that the revision has a name for. False: it is not to be seen. */
static bool
read_named_text(
    struct GameCore* core,
    char const* name,
    char* to,
    size_t size)
{
    /* The interface itself has these names only while there are plugins (gameframe_roles.c). */
    struct UITreeRoleTable names = core->revision->component_roles;
    int32_t const node = Interface_FindNodeByRole(core->interface, &names, name);
    struct InterfaceWidgetDetail detail;

    if( node < 0 || !Interface_IsNodeShown(core->interface, node) ||
        Interface_DescribeNode(core->interface, node).type != UIELEM_RS_TEXT )
        return false;
    Interface_ReadWidgetDetail(core->interface, node, &detail);
    copy_plain_text(to, size, detail.text);
    return true;
}

static void
read_dialogue(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    static struct
    {
        char const* kind;
        char const* text;
        char const* speaker;
        char const* proceed;
    } const k_pages[] = {
        { "npc",    "dialog_npc_text",           "dialog_npc_name",            "dialog_npc_continue"           },
        { "player", "dialog_player_text",        "dialog_player_name",         "dialog_player_continue"        },
        { "mesbox", "dialog_mesbox_text",        NULL,                         "dialog_mesbox_continue"        },
        { "mesbox",
         "dialog_mesbox_titled_text",            "dialog_mesbox_titled_title",
         "dialog_mesbox_titled_continue"                                                                       },
        { "objbox", "dialog_objbox_text",        NULL,                         NULL                            },
        { "objbox", "dialog_objbox_double_text", NULL,                         "dialog_objbox_double_continue" },
    };

    for( size_t i = 0; i < sizeof(k_pages) / sizeof(k_pages[0]) && !out->page_kind; i++ )
    {
        if( !read_named_text(core, k_pages[i].text, out->page_text, sizeof(out->page_text)) )
            continue;
        out->page_kind = k_pages[i].kind;
        if( k_pages[i].speaker )
            (void)read_named_text(
                core, k_pages[i].speaker, out->page_speaker, sizeof(out->page_speaker));
        if( k_pages[i].proceed )
            (void)read_named_text(
                core, k_pages[i].proceed, out->page_continue, sizeof(out->page_continue));
    }
    for( int row = 0; row < SNAPSHOT_DIALOGUE_ROWS; row++ )
    {
        char name[40];

        snprintf(name, sizeof(name), "dialog_options_row_%d", row + 1);
        if( !read_named_text(core, name, out->options[row], sizeof(out->options[row])) )
            break;
        out->option_count = row + 1;
    }
    if( out->option_count > 0 )
        (void)read_named_text(
            core, "dialog_options_title", out->options_title, sizeof(out->options_title));
}

static void
read_menu(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    struct UIMinimenu const* const menu = &core->pointer.interaction.minimenu;
    struct UITargetSelect const* const armed = &core->pointer.armed;
    struct UIMinimenu const* const hovered = &core->pointer.left_click;
    int const click = RS_Minimenu_DefaultOptionIndex(hovered);

    if( armed->obj.active )
        snprintf(out->armed, sizeof(out->armed), "Use %s with", armed->obj.name);
    else if( armed->target.active )
        copy_plain_text(out->armed, sizeof(out->armed), armed->target.op);
    if( click >= 0 )
        copy_plain_text(out->hover, sizeof(out->hover), hovered->options[click].text);
    out->menu_is_open = menu->visible;
    if( !menu->visible )
        return;
    out->menu_rect = (struct SnapshotRect){ menu->x, menu->y, menu->width, menu->height };
    out->menu_row_count =
        menu->option_count < SNAPSHOT_MENU_ROWS ? menu->option_count : SNAPSHOT_MENU_ROWS;
    out->menu_rows =
        ToriMem_Calloc(ToriMem_Process(), (size_t)out->menu_row_count + 1, sizeof(*out->menu_rows));
    assert(out->menu_rows);
    for( int i = 0; i < out->menu_row_count; i++ )
    {
        copy_plain_text(
            out->menu_rows[i].text, sizeof(out->menu_rows[i].text), menu->options[i].text);
        out->menu_rows[i].rect =
            (struct SnapshotRect){ menu->x,
                                   UIMinimenu_OptionY(menu, i) - menu->layout.hover_above,
                                   menu->width,
                                   menu->layout.hover_above + menu->layout.hover_below };
    }
}

static void
read_chat(
    struct GameCore const* core,
    struct GameSnapshot* out)
{
    int const count = core->chat_box.lines.message_count;

    out->chat_count = count < SNAPSHOT_CHAT_LINES ? count : SNAPSHOT_CHAT_LINES;
    out->chat = ToriMem_Calloc(ToriMem_Process(), (size_t)out->chat_count + 1, sizeof(*out->chat));
    assert(out->chat);
    for( int i = 0; i < out->chat_count; i++ )
    {
        struct RS_ChatMessage const* const said = &core->chat_box.lines.messages[i];

        out->chat[i].serial = said->serial;
        out->chat[i].type = said->type;
        copy_plain_text(out->chat[i].sender, sizeof(out->chat[i].sender), said->sender);
        copy_plain_text(out->chat[i].text, sizeof(out->chat[i].text), said->text);
    }
}

/* ---- the player ---- */

static void
read_player(
    struct GameCore* core,
    struct GameSnapshot* out)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct MinimapView const* const map = &core->minimap.view;

    if( !player || !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    out->has_player = true;
    copy_plain_text(
        out->player_name, sizeof(out->player_name), GameWorld_GetPlayerName(core->world, player));
    out->player_level = player->grid_position.level;
    out->player_animation = find_playing_sequence(&player->animation);
    find_true_tile(
        core,
        player->view_placement.home_view,
        &player->pathing,
        &player->grid_position,
        &out->player_x,
        &out->player_z);
    out->walks_to_x = out->player_x;
    out->walks_to_z = out->player_z;
    out->player_is_idle = player->pathing.route_length == 0 && !MinimapView_HasFlag(map);
    if( MinimapView_HasFlag(map) && GameWorld_HasView(core->world, map->flag_view) )
    {
        struct World const* const of_flag = GameWorld_GetView(core->world, map->flag_view)->world;

        out->walks_to_x = of_flag->_base_tile_x + map->flag_tile_x;
        out->walks_to_z = of_flag->_base_tile_z + map->flag_tile_z;
    }
}

static char const*
get_screen_name(struct GameCore const* core)
{
    if( core->starting )
        return "boot";
    if( Session_IsLoggingIn(core->session) )
        return "connecting";
    return Title_IsOpen(&core->title) || !Session_IsInGame(core->session) ? "title" : "game";
}

void
GameCore_TakeSnapshot(
    struct GameCore* core,
    struct SnapshotQuestion const* question,
    struct GameSnapshot* out)
{
    struct RS_PlayerStats const* stats;

    assert(core);
    assert(question);
    assert(out);
    stats = PlayerData_GetStats(core->player_data);
    *out = (struct GameSnapshot){ .screen = get_screen_name(core),
                                  .width = core->config.canvas_width,
                                  .height = core->config.canvas_height,
                                  .server_ticks = core->server_tick_count,
                                  .run_energy = stats->run_energy,
                                  .camera_yaw = core->camera.steady.yaw,
                                  .camera_pitch = core->camera.steady.pitch };
    out->in_game = strcmp(out->screen, "game") == 0 && !core->logging_in;
    out->connected = Session_IsInGame(core->session) && !Session_IsReconnecting(core->session);
    for( int i = 0; i < SNAPSHOT_SKILLS; i++ )
    {
        out->skill_level[i] = stats->current_level[i];
        out->skill_base[i] = stats->base_level[i];
        out->skill_xp[i] = stats->xp[i];
    }
    if( question->varp >= 0 )
        out->varp_value = PlayerData_GetVarp(core->player_data, question->varp);
    if( question->varbit >= 0 )
        out->varbit_value = PlayerData_GetVarbit(core->player_data, question->varbit);
    if( !core->interface )
        return;
    read_menu(core, out);
    read_chat(core, out);
    read_dialogue(core, out);
    if( question->lists & SNAPSHOT_COMPONENTS )
        list_components(core, question->component_group, out);
    out->map_is_loading = GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT) != NULL;
    if( !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    read_player(core, out);
    if( question->lists & SNAPSHOT_NPCS )
        list_npcs(core, out);
    if( question->lists & SNAPSHOT_PLAYERS )
        list_players(core, out);
    if( question->lists & SNAPSHOT_LOCS )
        list_locs(core, out);
    if( question->lists & SNAPSHOT_GROUND_ITEMS )
        list_ground_items(core, out);
    if( question->wants_tile )
        find_tile(core, question, out);
}

void
GameSnapshot_Free(struct GameSnapshot* snapshot)
{
    if( !snapshot )
        return;
    ToriMem_Free(ToriMem_Process(), snapshot->menu_rows);
    ToriMem_Free(ToriMem_Process(), snapshot->chat);
    ToriMem_Free(ToriMem_Process(), snapshot->entities);
    ToriMem_Free(ToriMem_Process(), snapshot->components);
    *snapshot = (struct GameSnapshot){ 0 };
}
