/* The round map: the answers to what it asks for (minimap/minimap.h, enum MiniMapRequestKind), most
 * of them by a Task when another map or another floor is in use; a door's line, which is drawn at
 * once; and for each picture of the client, who is where. */
#include "game/minimap_changes.h"

#include "configs/configs.h"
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

#include <assert.h>
#include <string.h>

enum
{
    /* Frames of the sprite "mapdots", and of "mapmarker". */
    DOT_ITEM = 0,
    DOT_NPC = 1,
    DOT_PLAYER = 2,
    MARKER_FLAG = 0,
    MARKER_HINT = 1,
    /* The hint arrow is there for so many steps, and away for as many. */
    BLINK = 10
};

static struct MiniMapGround
ground_of(struct GameCore const* core)
{
    struct World const* const world = core->world->root;

    return (struct MiniMapGround){ .lines = world->minimap,
                                   .flags = world->tile_flags,
                                   .size = world->_scene_size };
}

/* ---- what it asks for ---- */

/* The trees, rocks and altars of the map in use. */
static void
draw_things(
    struct GameCore* core,
    bool coming)
{
    struct MiniMapGround const ground = ground_of(core);
    struct World const* const world = core->world->root;

    for( int i = 0; i < world->mapscene_count; i++ )
    {
        struct World_MapSceneIcon const* const it = &world->mapscenes[i];
        struct MiniMapThing const thing = { it->mapscene, it->x,     it->z,
                                            it->level,    it->width, it->length };

        MiniMap_DrawThing(&core->minimap, &ground, &thing, coming);
    }
}

static void
answer(
    struct GameCore* core,
    struct MiniMapRequest const* asked)
{
    struct MiniMap* const map = &core->minimap;
    struct MiniMapGround const ground = ground_of(core);
    struct ToriRS_MapElement const* element;
    union SceneData const* data;

    switch( asked->kind )
    {
    case MINIMAP_FREE_SPRITE:
        Scene_Unlock(core->scene, asked->sprite);
        break;
    case MINIMAP_MAKE_SPRITE:
        MiniMap_SetSprite(
            map,
            Scene_LockMade(
                core->scene,
                ToriDraw_SpriteNewFromArgbOwned(asked->pixels, asked->width, asked->height)));
        core->seen_changed = true;
        break;
    case MINIMAP_MEASURE_SPRITE:
        data = Scene_Get(core->scene, asked->sprite);
        MiniMap_SetIconSize(
            map,
            data ? data->sprite.frames[0]->width : 0,
            data ? data->sprite.frames[0]->height : 0);
        break;
    case MINIMAP_DRAW_PIECE:
        MiniMap_DrawPiece(map, &ground);
        break;
    case MINIMAP_DRAW_THINGS:
        draw_things(core, true);
        MiniMap_FinishPicture(map);
        break;
    case MINIMAP_FIND_ICON:
        element = CacheProvider_MapElementGet(Configs_Provider(core->configs), asked->id);
        MiniMap_SetIcon(
            map, asked->id, element ? GameCore_LoadGraphic(core, element->sprite_id) : 0);
        break;
    }
}

/* What takes no time. */
static void
answer_quick(struct GameCore* core)
{
    struct MiniMapRequest asked;

    while( MiniMap_NextRequest(&core->minimap, &asked) && asked.kind < MINIMAP_DRAW_PIECE )
        answer(core, &asked);
}

/* ---- the Task ---- */

struct Task_MiniMap
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct MiniMapRequest asked;
};

/* What has to be loaded before the answer. NULL: nothing, or it is here. */
static struct ToriRS_Task*
loader(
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
picture_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_MiniMap* const self = (struct Task_MiniMap*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    ENDS_IF_OUTDATED(self);
    while( MiniMap_NextRequest(&core->minimap, &self->asked) )
    {
        if( self->asked.kind == MINIMAP_DRAW_PIECE || self->asked.kind == MINIMAP_DRAW_THINGS )
            TASK_YIELD_BEFORE(self, LEDGER_SCAN, 1);
        ENDS_IF_OUTDATED(self);
        TASK_AWAIT_TASK_IF(self, loader(core, &self->asked));
        ENDS_IF_OUTDATED(self);
        answer(core, &self->asked);
    }
    PT_END(&self->pt);
}

static void
picture_free(struct ToriRS_Task* task)
{
    struct Task_MiniMap* const self = (struct Task_MiniMap*)task;

    if( self->core->minimap_task == task )
        self->core->minimap_task = NULL;
    ToriMem_Free(ToriMem_Ui(), self);
}

static struct ToriRS_TaskVTable const k_picture = { .step = picture_step, .free = picture_free };

static void
draw_anew(struct GameCore* core)
{
    struct MiniMapGround const ground = ground_of(core);
    struct Task_MiniMap* const self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_picture;
    strcpy(self->task.name, "MapPicture");
    self->core = core;
    PT_INIT(&self->pt);
    MiniMap_BeginPicture(&core->minimap, &ground, GameWorld_PlayerFloor(core->world));
    core->minimap_task = &self->task;
    GameCoreScheduler_Start(core->scheduler, &self->task);
}

void
GameCore_ShiftMiniMap(
    struct GameCore* core,
    int tiles_x,
    int tiles_z)
{
    struct World const* const world = core->world->root;

    MiniMap_Shift(&core->minimap, tiles_x, tiles_z, world->_scene_size);
    for( int i = 0; i < world->mapfunc_count; i++ )
        MiniMap_AddIcon(
            &core->minimap,
            world->mapfuncs[i].func,
            world->mapfuncs[i].x,
            world->mapfuncs[i].z,
            world->mapfuncs[i].level);
    draw_anew(core);
}

void
GameCore_UpdateMiniMapFloor(struct GameCore* core)
{
    if( GameWorld_HasMap(core->world, WORLDVIEW_ROOT) && core->scene &&
        MiniMap_Level(&core->minimap) != GameWorld_PlayerFloor(core->world) )
        draw_anew(core);
}

/* False: no line is drawn for it. One that has a drawing has none. */
static bool
line_of(
    struct MapLoc const* loc,
    struct MiniMapLine* out)
{
    if( !loc->type || loc->type->map_scene_id != -1 )
        return false;
    *out = (struct MiniMapLine){ loc->shape, loc->angle, loc->type->is_interactive };
    return true;
}

void
GameCore_UpdateMiniMapLoc(
    struct GameCore* core,
    int x,
    int z,
    int level,
    struct MapLoc const* was,
    struct MapLoc const* now)
{
    struct MiniMapGround const ground = ground_of(core);
    struct MiniMapLine old_line;
    struct MiniMapLine line;
    bool const had = line_of(was, &old_line);
    bool const has = line_of(now, &line);

    if( !ground.lines )
        return; /* a map without a picture: before the first */
    MiniMap_ChangeLine(&ground, x, z, level, had ? &old_line : NULL, has ? &line : NULL);
    if( !core->scene )
        return;
    if( !MiniMap_DrawChanged(&core->minimap, &ground) )
        draw_anew(core);
    else if( minimap_dirty_count(ground.lines) > 0 )
        draw_things(core, false);
    MiniMap_FinishChanges(&ground);
}

/* ---- the session ---- */

void
GameCore_ForgetMiniMap(struct GameCore* core)
{
    core->minimap_task = NULL;
    MiniMap_Clear(&core->minimap);
    RS_HintArrow_Clear(&core->overlays.hint);
    if( core->scene )
    {
        answer_quick(core);
        UITree_HostInputsChanged(&core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_WORLD));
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
    struct World const* const world = core->world->views.views[view].world;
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
            GameWorld_PlayerFloor(core->world), world->_base_tile_x + x, world->_base_tile_z + z);
    }
    host->dest_coord = x < 0 ? -1 : it.coord;
    if( it.coord >= 0 && host->script_highlight_dest_tile > 0 )
        GameCore_QueueScriptAbout(core, host->script_highlight_dest_tile, &it);
    core->seen_changed = true;
}

/* ---- the list ---- */

int
GameCore_AnswerTreeMap(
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
        return !MiniMap_ShowsMap(&core->minimap);
    default:
        assert(request->kind == UITREE_HOST_GET_COMPASS_HIDDEN);
        return !MiniMap_ShowsCompass(&core->minimap);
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
mark_of(
    struct GameCore const* core,
    SceneId sprite,
    int frame,
    struct MiniMapMark* out)
{
    union SceneData const* const data = sprite ? Scene_Get(core->scene, sprite) : NULL;

    if( !data || frame >= data->sprite.count )
        return false;
    *out = (struct MiniMapMark){
        .sprite = sprite,
        .frame = frame,
        .width = data->sprite.frames[frame]->width,
        .height = data->sprite.frames[frame]->height,
    };
    return true;
}

static int
tile_middle(int tile)
{
    return tile * 128 + 64;
}

/* The boats, each as it lies; those that lie flat are none, nor is anybody who is on them. */
static void
mark_boats(
    struct GameCore* core,
    struct World const* world)
{
    struct Wevs* const boats = &core->world->boats;
    struct MiniMapMark mark;

    for( int i = 0; i < Wevs_ViewListCount(boats, WORLDVIEW_ROOT); i++ )
    {
        struct Wev const* const boat = Wevs_ViewListAt(boats, WORLDVIEW_ROOT, i);

        if( boat->config->minimap_sprite_id >= 0 && !boat->flattened &&
            mark_of(core, GameCore_LoadGraphic(core, boat->config->minimap_sprite_id), 0, &mark) )
        {
            /* Its picture has the bow up, and a boat that is not turned looks south. */
            mark.turn = (core->camera.still.yaw - boat->angle + 1024) & 0x7ff;
            MiniMap_AddMark(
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
is_on_floor(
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
    GameWorld_DeckToMap(core->world, on->view_id, out_x, out_z);
    return !core->world->boats.wevs[on->view_id].flattened;
}

static void
mark_everybody(
    struct GameCore* core,
    struct World* world,
    struct WorldEntity_Player const* self,
    int level)
{
    SceneId const dots = GameCore_ClientSprite(core, STATIC_SPRITE_MAPDOTS);
    struct World_EntityPool const* pool = &world->entities.obj_stack;
    struct MiniMapMark mark;
    int x;
    int z;

    if( mark_of(core, dots, DOT_ITEM, &mark) )
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_ObjStack const* const item = World_EntityPoolGet(pool, i);

            if( item->grid_position.level == level )
                MiniMap_AddMark(
                    &core->minimap,
                    tile_middle(item->grid_position.x),
                    tile_middle(item->grid_position.z),
                    &mark);
        }
    pool = &world->entities.npc;
    if( mark_of(core, dots, DOT_NPC, &mark) )
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_NPC const* const npc = World_EntityPoolGet(pool, i);

            if( !npc->multinpc_hidden && npc->minimap_visible && npc->interactable &&
                is_on_floor(
                    core,
                    &npc->view_placement,
                    &npc->draw_position,
                    npc->grid_position.level,
                    level,
                    &x,
                    &z) )
                MiniMap_AddMark(&core->minimap, x, z, &mark);
        }
    pool = &world->entities.player;
    if( mark_of(core, dots, DOT_PLAYER, &mark) )
        for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(pool, i) )
        {
            struct WorldEntity_Player const* const player = World_EntityPoolGet(pool, i);

            if( player != self && !player->hidden &&
                is_on_floor(
                    core,
                    &player->view_placement,
                    &player->draw_position,
                    player->grid_position.level,
                    level,
                    &x,
                    &z) )
                MiniMap_AddMark(&core->minimap, x, z, &mark);
        }
}

/* Where the hint arrow points. False: at nobody who is here. */
static bool
hint_place(
    struct GameCore* core,
    struct World* world,
    int* out_x,
    int* out_z)
{
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    struct WorldEntity_NPC const* npc;
    struct WorldEntity_Player const* player;

    if( hint->type == RS_HINT_ARROW_NPC && (npc = World_NpcGetByServerSlot(world, hint->target)) )
    {
        *out_x = (int)npc->draw_position.x;
        *out_z = (int)npc->draw_position.z;
        GameWorld_DeckToMap(core->world, npc->view_placement.view_id, out_x, out_z);
        return true;
    }
    if( hint->type == RS_HINT_ARROW_PLAYER &&
        (player = World_PlayerGetByServerPid(world, hint->target)) )
    {
        *out_x = (int)player->draw_position.x;
        *out_z = (int)player->draw_position.z;
        GameWorld_DeckToMap(core->world, player->view_placement.view_id, out_x, out_z);
        return true;
    }
    if( hint->type != RS_HINT_ARROW_COORD )
        return false;
    *out_x = RS_HintArrow_CoordFineX(hint, world->_base_tile_x);
    *out_z = RS_HintArrow_CoordFineZ(hint, world->_base_tile_z);
    return true;
}

static void
mark_hint(
    struct GameCore* core,
    struct World* world)
{
    struct MiniMapMark mark;
    struct MiniMapMark edge;
    int x;
    int z;

    if( core->steps % (2 * BLINK) < BLINK && hint_place(core, world, &x, &z) &&
        mark_of(core, GameCore_ClientSprite(core, STATIC_SPRITE_MAPMARKER), MARKER_HINT, &mark) &&
        mark_of(core, GameCore_ClientSprite(core, STATIC_SPRITE_MAPEDGE), 0, &edge) )
        MiniMap_AddHintArrow(&core->minimap, x, z, &mark, &edge, core->entries.minimap->w);
}

void
GameCore_PaintMiniMap(struct GameCore* core)
{
    struct UITreeEmitDesc* const entry = core->entries.minimap;
    struct UITreeEmitDesc* const compass = core->entries.compass;
    struct World* const world = core->world->root;
    struct WorldEntity_Player const* const self = GameWorld_LocalPlayer(core->world);
    struct MiniMapMark mark;
    int x = self ? (int)self->draw_position.x : core->camera.eye.x;
    int z = self ? (int)self->draw_position.z : core->camera.eye.z;

    if( !core->picture.interface || (!entry && !compass) )
        return;
    if( self )
        GameWorld_DeckToMap(core->world, self->view_placement.view_id, &x, &z);
    MiniMap_BeginMarks(&core->minimap, x, z, core->camera.still.yaw);
    answer_quick(core);
    if( self && entry && GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
    {
        int const level = GameWorld_PlayerFloor(core->world);
        struct MinimapView const* const view = &core->minimap.view;

        mark_boats(core, world);
        MiniMap_AddIconMarks(&core->minimap, level);
        mark_everybody(core, world, self, level);
        mark_hint(core, world);
        if( MinimapView_HasFlag(view) &&
            mark_of(
                core, GameCore_ClientSprite(core, STATIC_SPRITE_MAPMARKER), MARKER_FLAG, &mark) )
            MiniMap_AddMark(
                &core->minimap,
                tile_middle(view->flag_tile_x),
                tile_middle(view->flag_tile_z),
                &mark);
        if( !self->hidden )
            MiniMap_AddPlayerMark(&core->minimap);
    }
    if( entry )
        MiniMap_FillEntry(&core->minimap, entry);
    if( compass )
        MiniMap_FillEntry(&core->minimap, compass);
}
