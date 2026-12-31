/* The round map: the answers to what it asks for (minimap/minimap.h, enum MiniMapRequestKind), most
 * of them by a Task when another map or another floor is in use; a door's line, which is drawn at
 * once; and for each picture of the client, who is where. */
#include "game/minimap_changes.h"

#include "configs/configs.h"
#include "duelisteners/due_listeners.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw_sprite.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_host.h"
#include "world/boats.h"
#include "world/entities.h"

#include <assert.h>
#include <string.h>

enum
{
    /* Frames of the sprite "mapdots", and of "mapmarker". */
    MAPDOT_FRAME_ITEM = 0,
    MAPDOT_FRAME_NPC = 1,
    MAPDOT_FRAME_PLAYER = 2,
    MARKER_FLAG = 0,
    MARKER_HINT = 1,
    /* The hint arrow is there for so many steps, and away for as many. */
    BLINK = 10
};

static struct MiniMapGround
get_minimap_ground(struct GameCore const* core)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);

    return (struct MiniMapGround){ .walls = world->minimap,
                                   .flags = world->tile_flags,
                                   .size = world->_scene_size };
}

/* ---- what it asks for ---- */

/* The trees, rocks and altars of the map in use. */
static void
draw_minimap_locs(
    struct GameCore* core,
    bool coming)
{
    struct MiniMapGround const ground = get_minimap_ground(core);
    struct World const* const world = GameWorld_GetRootMap(core->world);

    for( int i = 0; i < world->mapscene_count; i++ )
    {
        struct World_MapSceneIcon const* const it = &world->mapscenes[i];
        struct MiniMapLoc const thing = { it->mapscene, it->x,     it->z,
                                          it->level,    it->width, it->length };

        MiniMap_DrawLoc(&core->minimap, &ground, &thing, coming);
    }
}

static void
handle_minimap_request(
    struct GameCore* core,
    struct MiniMapRequest const* asked)
{
    struct MiniMap* const map = &core->minimap;
    struct MiniMapGround const ground = get_minimap_ground(core);
    struct ToriRS_MapElement const* element;
    union SceneData const* data;

    switch( asked->kind )
    {
    case MINIMAP_FREE_SPRITE:
        Scene_UnlockAsset(core->scene, asked->sprite);
        break;
    case MINIMAP_MAKE_SPRITE:
        MiniMap_SetImage(
            map,
            Scene_AddLockedSprite(
                core->scene,
                ToriDraw_SpriteNewFromArgbOwned(asked->pixels, asked->width, asked->height)));
        core->picture_dirty = true;
        break;
    case MINIMAP_MEASURE_SPRITE:
        data = Scene_GetAsset(core->scene, asked->sprite);
        MiniMap_SetIconSize(
            map,
            data ? data->sprite.frames[0]->width : 0,
            data ? data->sprite.frames[0]->height : 0);
        break;
    case MINIMAP_DRAW_COLUMNS:
        MiniMap_DrawColumns(map, &ground);
        break;
    case MINIMAP_DRAW_LOCS:
        draw_minimap_locs(core, true);
        MiniMap_FinishImage(map);
        break;
    case MINIMAP_FIND_ICON:
        element = CacheProvider_MapElementGet(Configs_Provider(core->configs), asked->id);
        MiniMap_SetIconSprite(
            map, asked->id, element ? GameCore_LoadSprite(core, element->sprite_id) : 0);
        break;
    }
}

/* What takes no time. */
static void
handle_quick_requests(struct GameCore* core)
{
    struct MiniMapRequest asked;

    while( MiniMap_NextRequest(&core->minimap, &asked) && asked.kind < MINIMAP_DRAW_COLUMNS )
        handle_minimap_request(core, &asked);
}

/* ---- the Task ---- */

struct Task_MiniMap
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct MiniMapRequest request;
};

/* What has to be loaded before the answer. NULL: nothing, or it is here. */
static struct ToriRS_Task*
create_load_task(
    struct GameCore* core,
    struct MiniMapRequest const* asked)
{
    return asked->kind == MINIMAP_FIND_ICON
               ? AssetCache_LoadTask(
                     Configs_Provider(core->configs),
                     AssetKey_Make(ASSET_KIND_CONFIG, asked->id, ASSET_CONFIG_MAPELEMENT),
                     NULL)
               : NULL;
}

/* Another map or floor by now, and another Task. */
#define ENDS_IF_OUTDATED(self)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( (self)->core->minimap_task != &(self)->task )                                          \
            PT_EXIT(&(self)->pt);                                                                  \
    } while( 0 )

static enum ToriRS_TaskStep
minimap_image_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_MiniMap* const self = (struct Task_MiniMap*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    ENDS_IF_OUTDATED(self);
    while( MiniMap_NextRequest(&core->minimap, &self->request) )
    {
        if( self->request.kind == MINIMAP_DRAW_COLUMNS || self->request.kind == MINIMAP_DRAW_LOCS )
            TASK_YIELD_BEFORE(self, LEDGER_SCAN, 1);
        ENDS_IF_OUTDATED(self);
        TASK_AWAIT_TASK_IF(self, create_load_task(core, &self->request));
        ENDS_IF_OUTDATED(self);
        handle_minimap_request(core, &self->request);
    }
    PT_END(&self->pt);
}

static void
minimap_image_free(struct ToriRS_Task* task)
{
    struct Task_MiniMap* const self = (struct Task_MiniMap*)task;

    if( self->core->minimap_task == task )
        self->core->minimap_task = NULL;
    ToriMem_Free(ToriMem_Ui(), self);
}

static struct ToriRS_TaskVTable const k_minimap_image = { .step = minimap_image_step,
                                                          .free = minimap_image_free };

static void
start_minimap_image(struct GameCore* core)
{
    struct MiniMapGround const ground = get_minimap_ground(core);
    struct Task_MiniMap* const self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_minimap_image;
    strcpy(self->task.name, "MapPicture");
    self->core = core;
    PT_INIT(&self->pt);
    MiniMap_BeginImage(&core->minimap, &ground, GameWorld_GetPlayerLevel(core->world));
    core->minimap_task = &self->task;
    GameCoreScheduler_StartTask(core->scheduler, &self->task);
}

void
GameCore_MoveMiniMapToMap(
    struct GameCore* core,
    int tiles_x,
    int tiles_z)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);

    MiniMap_MoveToMap(&core->minimap, tiles_x, tiles_z, world->_scene_size);
    for( int i = 0; i < world->mapfunc_count; i++ )
        MiniMap_AddIcon(
            &core->minimap,
            world->mapfuncs[i].func,
            world->mapfuncs[i].x,
            world->mapfuncs[i].z,
            world->mapfuncs[i].level);
    start_minimap_image(core);
}

void
GameCore_UpdateMiniMapLevel(struct GameCore* core)
{
    if( GameWorld_HasMap(core->world, WORLDVIEW_ROOT) && core->scene &&
        MiniMap_GetLevel(&core->minimap) != GameWorld_GetPlayerLevel(core->world) )
        start_minimap_image(core);
}

/* False: no line is drawn for it. One that has a drawing has none. */
static bool
make_minimap_wall(
    struct MinimapLocChange const* loc,
    struct MiniMapWall* out)
{
    if( !loc->type || loc->type->map_scene_id != -1 )
        return false;
    *out = (struct MiniMapWall){ loc->shape, loc->angle, loc->type->is_interactive };
    return true;
}

void
GameCore_UpdateMiniMapLoc(
    struct GameCore* core,
    int x,
    int z,
    int level,
    struct MinimapLocChange const* was,
    struct MinimapLocChange const* now)
{
    struct MiniMapGround const ground = get_minimap_ground(core);
    struct MiniMapWall old_line;
    struct MiniMapWall line;
    bool const had = make_minimap_wall(was, &old_line);
    bool const has = make_minimap_wall(now, &line);

    if( !ground.walls )
        return; /* a map without a picture: before the first */
    MiniMap_ReplaceWall(&ground, x, z, level, had ? &old_line : NULL, has ? &line : NULL);
    if( !core->scene )
        return;
    if( !MiniMap_DrawChangedTiles(&core->minimap, &ground) )
        start_minimap_image(core);
    else if( minimap_dirty_count(ground.walls) > 0 )
        draw_minimap_locs(core, false);
    MiniMap_ClearChangedTiles(&ground);
}

/* ---- the session ---- */

void
GameCore_ResetMiniMap(struct GameCore* core)
{
    core->minimap_task = NULL;
    MiniMap_Reset(&core->minimap);
    RS_HintArrow_Clear(&core->overlays.hint);
    if( core->scene )
    {
        handle_quick_requests(core);
        UITree_HostInputsChanged(&core->tree_host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_WORLD));
    }
}

/* ---- the flag ---- */

void
GameCore_SetMapFlag(
    struct GameCore* core,
    int view,
    int x,
    int z)
{
    struct RS_CS2Host* const host = core->cs2;
    struct World const* const world = GameWorld_GetMap(core->world, view);
    struct RS_ClientOpContext it = { .kind = RS_CLIENTOP_TILE,
                                     .script_id = -1,
                                     .uid = -1,
                                     .type = -1,
                                     .count = -1,
                                     .layer = -1,
                                     .coord = -1 };

    if( x < 0 )
    {
        MinimapView_ClearFlag(&core->minimap.view);
        /* He is there: the script puts out the tile's mark where he stands now. */
        it.coord = host->dest_coord >= 0 ? host->local_coord : -1;
    }
    else
    {
        /* One on a deck is drawn as if it were a tile of the big map, as in the real client. */
        MinimapView_SetFlagInView(&core->minimap.view, view, x, z);
        it.coord = RS_CLIENTOP_COORD(
            GameWorld_GetPlayerLevel(core->world),
            world->_base_tile_x + x,
            world->_base_tile_z + z);
    }
    host->dest_coord = x < 0 ? -1 : it.coord;
    if( it.coord >= 0 && host->script_highlight_dest_tile > 0 )
        DueListeners_AddScript(core->due_listeners, host->script_highlight_dest_tile, &it);
    core->picture_dirty = true;
}

/* ---- the list ---- */

int
GameCore_AnswerTreeMinimapRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request)
{
    switch( request->kind )
    {
    case UITREE_HOST_GET_MINIMAP_STATE:
        *request->u.get_minimap_state.out_src_anchor_x = 0;
        *request->u.get_minimap_state.out_src_anchor_y = 0;
        return UITREE_SCENE_WORLD_MAP_SPRITE_ID; /* v3 has no entry for a map without a picture;
                                                    which it is Paint says */
    case UITREE_HOST_GET_MINIMAP_HIDDEN:
        return !MiniMap_IsMapVisible(&core->minimap);
    default:
        assert(request->kind == UITREE_HOST_GET_COMPASS_HIDDEN);
        return !MiniMap_IsCompassVisible(&core->minimap);
    }
}

void
GameCore_BindMiniMapEntries(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    core->entries.minimap = core->entries.compass = NULL;
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_MINIMAP )
            core->entries.minimap = &list->cmds[i];
        else if( list->cmds[i].kind == UITREE_EMIT_COMPASS )
            core->entries.compass = &list->cmds[i];
}

/* ---- the marks ---- */

/* False: it is not here yet, and has no size. */
static bool
get_sprite_dot(
    struct GameCore const* core,
    SceneId sprite,
    int frame,
    struct MiniMapDot* out)
{
    union SceneData const* const data = sprite ? Scene_GetAsset(core->scene, sprite) : NULL;

    if( !data || frame >= data->sprite.count )
        return false;
    *out = (struct MiniMapDot){
        .sprite = sprite,
        .frame = frame,
        .width = data->sprite.frames[frame]->width,
        .height = data->sprite.frames[frame]->height,
    };
    return true;
}

static int
tile_center(int tile)
{
    return tile * 128 + 64;
}

/* The boats, each as it lies; those that lie flat are none, nor is anybody who is on them. */
static void
add_boat_dots(
    struct GameCore* core,
    struct World const* world)
{
    struct Wev const* boat;
    struct MiniMapDot mark;

    for( int i = 0; (boat = GameWorld_GetBoatInView(core->world, WORLDVIEW_ROOT, i)); i++ )
    {
        if( boat->config->minimap_sprite_id >= 0 && !boat->flattened &&
            get_sprite_dot(
                core, GameCore_LoadSprite(core, boat->config->minimap_sprite_id), 0, &mark) )
        {
            /* Its picture has the bow up, and a boat that is not turned looks south. */
            mark.rotation = (core->camera.steady.yaw - boat->angle + 1024) & 0x7ff;
            MiniMap_AddDot(
                &core->minimap,
                boat->x - world->_base_tile_x * 128,
                boat->z - world->_base_tile_z * 128,
                &mark);
        }
    }
}

/* `*out_x`, `*out_z`: where he is on the big map. Whose deck he is on has no level of its own
 * there. False: he is not on this floor, or not here. */
static bool
find_root_position(
    struct GameCore const* core,
    struct WorldEntityFacet_ViewPlacement const* on,
    struct WorldEntityFacet_DrawPosition const* at,
    int level,
    int floor,
    int* out_x,
    int* out_z)
{
    *out_x = (int)at->x;
    *out_z = (int)at->z;
    if( on->view_id == WORLDVIEW_ROOT )
        return !on->parked && level == floor;
    GameWorld_DeckToRootPosition(core->world, on->view_id, out_x, out_z);
    return !GameWorld_GetBoat(core->world, on->view_id)->flattened;
}

static void
add_entity_dots(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Player const* self,
    int level)
{
    SceneId const dots = GameCore_GetClientSprite(core, STATIC_SPRITE_MAPDOTS);
    struct WorldEntity_ObjStack const* item;
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;
    struct MiniMapDot mark;
    int x;
    int z;

    if( get_sprite_dot(core, dots, MAPDOT_FRAME_ITEM, &mark) )
        for( int at = -1; (item = GameWorld_NextItem(world, &at)); )
        {
            if( item->grid_position.level == level )
                MiniMap_AddDot(
                    &core->minimap,
                    tile_center(item->grid_position.x),
                    tile_center(item->grid_position.z),
                    &mark);
        }
    if( get_sprite_dot(core, dots, MAPDOT_FRAME_NPC, &mark) )
        for( int at = -1; (npc = GameWorld_NextNpc(core->world, &at)); )
        {
            if( !npc->multinpc_hidden && npc->minimap_visible && npc->interactable &&
                find_root_position(
                    core,
                    &npc->view_placement,
                    &npc->draw_position,
                    npc->grid_position.level,
                    level,
                    &x,
                    &z) )
                MiniMap_AddDot(&core->minimap, x, z, &mark);
        }
    if( get_sprite_dot(core, dots, MAPDOT_FRAME_PLAYER, &mark) )
        for( int at = -1; (player = GameWorld_NextPlayer(core->world, &at)); )
        {
            if( player != self && !player->hidden &&
                find_root_position(
                    core,
                    &player->view_placement,
                    &player->draw_position,
                    player->grid_position.level,
                    level,
                    &x,
                    &z) )
                MiniMap_AddDot(&core->minimap, x, z, &mark);
        }
}

/* Where the hint arrow points. False: at nobody who is here. */
static bool
find_hint_position(
    struct GameCore* core,
    struct World const* world,
    int* out_x,
    int* out_z)
{
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;

    if( hint->type == RS_HINT_ARROW_NPC && (npc = GameWorld_FindNpc(core->world, hint->target)) )
    {
        *out_x = (int)npc->draw_position.x;
        *out_z = (int)npc->draw_position.z;
        GameWorld_DeckToRootPosition(core->world, npc->view_placement.view_id, out_x, out_z);
        return true;
    }
    if( hint->type == RS_HINT_ARROW_PLAYER &&
        (player = GameWorld_FindPlayer(core->world, hint->target)) )
    {
        *out_x = (int)player->draw_position.x;
        *out_z = (int)player->draw_position.z;
        GameWorld_DeckToRootPosition(core->world, player->view_placement.view_id, out_x, out_z);
        return true;
    }
    if( hint->type != RS_HINT_ARROW_COORD )
        return false;
    *out_x = RS_HintArrow_CoordFineX(hint, world->_base_tile_x);
    *out_z = RS_HintArrow_CoordFineZ(hint, world->_base_tile_z);
    return true;
}

static void
add_hint_dot(
    struct GameCore* core,
    struct World const* world)
{
    struct MiniMapDot mark;
    struct MiniMapDot edge;
    int x;
    int z;

    if( core->step_count % (2 * BLINK) < BLINK && find_hint_position(core, world, &x, &z) &&
        get_sprite_dot(
            core, GameCore_GetClientSprite(core, STATIC_SPRITE_MAPMARKER), MARKER_HINT, &mark) &&
        get_sprite_dot(core, GameCore_GetClientSprite(core, STATIC_SPRITE_MAPEDGE), 0, &edge) )
        MiniMap_AddHintArrow(&core->minimap, x, z, &mark, &edge, core->entries.minimap->w);
}

void
GameCore_PaintMiniMap(struct GameCore* core)
{
    struct UITreeEmitDesc* const entry = core->entries.minimap;
    struct UITreeEmitDesc* const compass = core->entries.compass;
    struct World const* const world = GameWorld_GetRootMap(core->world);
    struct WorldEntity_Player const* const self = GameWorld_LocalPlayer(core->world);
    struct MiniMapDot mark;
    int x = self ? (int)self->draw_position.x : core->camera.eye.x;
    int z = self ? (int)self->draw_position.z : core->camera.eye.z;

    if( !core->picture.interface_list || (!entry && !compass) )
        return;
    if( self )
        GameWorld_DeckToRootPosition(core->world, self->view_placement.view_id, &x, &z);
    MiniMap_BeginDots(&core->minimap, x, z, core->camera.steady.yaw);
    handle_quick_requests(core);
    if( self && entry && GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
    {
        int const level = GameWorld_GetPlayerLevel(core->world);
        struct MinimapView const* const view = &core->minimap.view;

        add_boat_dots(core, world);
        MiniMap_AddIconDots(&core->minimap, level);
        add_entity_dots(core, world, self, level);
        add_hint_dot(core, world);
        if( MinimapView_HasFlag(view) &&
            get_sprite_dot(
                core, GameCore_GetClientSprite(core, STATIC_SPRITE_MAPMARKER), MARKER_FLAG, &mark) )
            MiniMap_AddDot(
                &core->minimap,
                tile_center(view->flag_tile_x),
                tile_center(view->flag_tile_z),
                &mark);
        if( !self->hidden )
            MiniMap_AddPlayerDot(&core->minimap);
    }
    if( entry )
        MiniMap_FillDrawEntry(&core->minimap, entry);
    if( compass )
        MiniMap_FillDrawEntry(&core->minimap, compass);
}
