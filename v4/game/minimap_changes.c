/* The round map: its picture is made by a Task when another map or another floor is in use; a
 * door's line is drawn at once; and for each picture of the client World says who is where. */
#include "configs/configs.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/minimap_part.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "game/world_part.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw_font.h"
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
    BLINK = 10,
    FONT_ICONS_MOST = 128
};

static struct MiniMapGround
ground_of(struct GameCore const* core)
{
    struct World const* const world = core->world->root;

    return (struct MiniMapGround){ .lines = world->minimap,
                                   .flags = world->tile_flags,
                                   .size = world->_scene_size };
}

/* ---- the picture ---- */

void
GameCore_DrawMapThings(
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

struct Task_MapPicture
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
};

static void
drop_picture(struct GameCore* core)
{
    if( core->map.picture )
        Scene_Unlock(core->scene, core->map.picture);
    core->map.picture = 0;
}

static void
show_picture(struct GameCore* core)
{
    struct MiniMapGround const ground = ground_of(core);
    int width;
    int height;
    uint32_t* const pixels = MiniMap_TakePicture(&core->minimap, &ground, &width, &height);

    drop_picture(core);
    core->map.picture =
        Scene_LockMade(core->scene, ToriDraw_SpriteNewFromArgbOwned(pixels, width, height));
    core->seen_changed = true;
}

/* What the next icon is, one of the cache's. NULL: it is none, or known. */
static struct ToriRS_Task*
icon_loader(struct GameCore* core)
{
    int const id = core->world->root->mapfuncs[core->map.icons_known].func;

    return id < 0 ? NULL
                  : AssetCache_LoadTask(
                        Configs_Provider(core->configs),
                        AssetKey_Make(ASSET_KIND_CONFIG, id, ASSET_CONFIG_MAPELEMENT),
                        NULL);
}

static void
know_icon(struct GameCore* core)
{
    int const id = core->world->root->mapfuncs[core->map.icons_known].func;
    struct ToriRS_MapElement const* const element =
        id >= 0 ? CacheProvider_MapElementGet(Configs_Provider(core->configs), id) : NULL;

    core->map.icons[core->map.icons_known++] =
        element ? GameCore_LoadGraphic(core, element->sprite_id) : 0;
}

/* Another map or floor by now, and another Task. */
#define ENDS_IF_OUTDATED(self)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( (self)->core->map.task != &(self)->task )                                              \
            PT_EXIT(&(self)->pt);                                                                  \
    } while( 0 )

static enum ToriRS_TaskStep
picture_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_MapPicture* const self = (struct Task_MapPicture*)task;
    struct GameCore* const core = self->core;
    struct MiniMapGround ground;

    PT_BEGIN(&self->pt);
    do
    {
        TASK_YIELD_BEFORE(self, LEDGER_SCAN, 1);
        ENDS_IF_OUTDATED(self);
        ground = ground_of(core);
    } while( MiniMap_DrawPiece(&core->minimap, &ground) );
    GameCore_DrawMapThings(core, true);
    show_picture(core);
    while( core->map.icons_known < core->map.icon_count )
    {
        TASK_AWAIT_TASK_IF(self, icon_loader(core));
        ENDS_IF_OUTDATED(self);
        know_icon(core);
    }
    PT_END(&self->pt);
}

static void
picture_free(struct ToriRS_Task* task)
{
    struct Task_MapPicture* const self = (struct Task_MapPicture*)task;

    if( self->core->map.task == task )
        self->core->map.task = NULL;
    ToriMem_Free(ToriMem_Ui(), self);
}

static struct ToriRS_TaskVTable const k_picture = { .step = picture_step, .free = picture_free };

static void
draw_anew(struct GameCore* core)
{
    struct MiniMapGround const ground = ground_of(core);
    struct Task_MapPicture* const self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_picture;
    strcpy(self->task.name, "MapPicture");
    self->core = core;
    PT_INIT(&self->pt);
    MiniMap_BeginPicture(&core->minimap, &ground, GameWorld_PlayerFloor(core->world));
    core->map.task = &self->task;
    GameCoreScheduler_Start(core->scheduler, &self->task);
}

void
GameCore_ShiftMiniMap(
    struct GameCore* core,
    int tiles_x,
    int tiles_z)
{
    struct World const* const world = core->world->root;
    struct MapPart* const map = &core->map;

    MiniMap_Shift(&core->minimap, tiles_x, tiles_z, world->_scene_size);
    draw_anew(core);
    map->icon_count = world->mapfunc_count;
    map->icons = ToriMem_Realloc(
        ToriMem_Ui(), map->icons, (size_t)(map->icon_count + 1) * sizeof(*map->icons));
    assert(map->icons);
    map->icons_known = 0;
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
        GameCore_DrawMapThings(core, false);
    MiniMap_FinishChanges(&ground);
}

/* ---- the session ---- */

void
GameCore_ForgetMap(struct GameCore* core)
{
    core->map.task = NULL;
    core->map.icon_count = core->map.icons_known = 0;
    MiniMap_Clear(&core->minimap);
    RS_HintArrow_Clear(&core->overlays.hint);
    if( core->scene )
    {
        drop_picture(core);
        UITree_HostInputsChanged(&core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_WORLD));
    }
}

void
GameCore_FreeMap(struct GameCore* core)
{
    ToriDraw_FontSetIcons(NULL, 0);
    MiniMap_Free(&core->minimap);
    ToriMem_Free(ToriMem_Ui(), core->map.icons);
    ToriMem_Free(ToriMem_Ui(), core->map.kept); /* Scene lets go of all its assets itself */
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
    case UITREE_HOST_GET_COMPASS_HIDDEN:
        return !MiniMap_ShowsCompass(&core->minimap);
    default:
        assert(request->kind == UITREE_HOST_GET_ENTITY_OVERLAYS);
        *request->u.get_entity_overlays.out_items = core->overlays.items;
        *request->u.get_entity_overlays.out_clip_x = 0;
        *request->u.get_entity_overlays.out_clip_y = 0;
        *request->u.get_entity_overlays.out_clip_w = core->config.canvas_width;
        *request->u.get_entity_overlays.out_clip_h = core->config.canvas_height;
        return 1; /* v3 has no entry for none; how many there are is known when the picture is
                     painted */
    }
}

void
GameCore_BindMiniMapEntries(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    struct MapPart* const map = &core->map;

    map->map = map->compass = map->over = NULL;
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_MINIMAP )
            map->map = &list->cmds[i];
        else if( list->cmds[i].kind == UITREE_EMIT_COMPASS )
            map->compass = &list->cmds[i];
        else if(
            list->cmds[i].kind == UITREE_EMIT_ENTITY_OVERLAY &&
            list->cmds[i].entity_overlay_source == UITREE_EMIT_OVERLAY_ENTITY )
            map->over = &list->cmds[i];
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

static void
mark_icons(
    struct GameCore* core,
    struct World const* world,
    int level)
{
    struct MiniMapMark mark;

    for( int i = 0; i < core->map.icons_known; i++ )
        if( world->mapfuncs[i].level == level && mark_of(core, core->map.icons[i], 0, &mark) )
            MiniMap_AddMark(
                &core->minimap,
                tile_middle(world->mapfuncs[i].x),
                tile_middle(world->mapfuncs[i].z),
                &mark);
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
        MiniMap_AddHintArrow(&core->minimap, x, z, &mark, &edge, core->map.map->w);
}

/* `<img=N>` in any text is the N-th of these. */
static void
give_font_icons(struct GameCore* core)
{
    struct ToriDraw_FontIcon icons[FONT_ICONS_MOST];
    SceneId const id = GameCore_ClientSprite(core, STATIC_SPRITE_MOD_ICONS);
    union SceneData const* const data = id ? Scene_Get(core->scene, id) : NULL;
    int const count = !data                                  ? 0
                      : data->sprite.count < FONT_ICONS_MOST ? data->sprite.count
                                                             : FONT_ICONS_MOST;

    for( int i = 0; i < count; i++ )
        icons[i] = (struct ToriDraw_FontIcon){ .width = data->sprite.frames[i]->width,
                                               .height = data->sprite.frames[i]->height,
                                               .pixels = data->sprite.frames[i]->pixels_argb,
                                               .scene_id = id,
                                               .frame = i };
    ToriDraw_FontSetIcons(icons, count);
    core->map.has_font_icons = count > 0;
}

void
GameCore_PaintMap(struct GameCore* core)
{
    struct MapPart* const map = &core->map;
    struct MiniMapGround const ground = ground_of(core);
    struct World* const world = core->world->root;
    struct WorldEntity_Player const* const self = GameWorld_LocalPlayer(core->world);
    struct MiniMapMark mark;
    int x = self ? (int)self->draw_position.x : core->camera.eye.x;
    int z = self ? (int)self->draw_position.z : core->camera.eye.z;

    if( !map->has_font_icons )
        give_font_icons(core);
    if( !core->picture.interface || (!map->map && !map->compass) )
        return;
    if( self )
        GameWorld_DeckToMap(core->world, self->view_placement.view_id, &x, &z);
    MiniMap_BeginMarks(&core->minimap, x, z, core->camera.still.yaw);
    if( self && map->map && GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
    {
        int const level = GameWorld_PlayerFloor(core->world);
        struct MinimapView const* const view = &core->minimap.view;

        mark_boats(core, world);
        mark_icons(core, world, level);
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
    if( map->map )
        MiniMap_FillEntry(&core->minimap, &ground, map->picture, map->map);
    if( map->compass )
        MiniMap_FillEntry(&core->minimap, &ground, map->picture, map->compass);
}
