/* The world map in the picture, and the Task that makes its squares (worldmap/worldmap.h). */
#include "configs/configs.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/rs_hint_arrow.h"
#include "game/rs_worldmap.h"
#include "game/rs_worldmap_surface.h"
#include "game/worldmap_part.h"
#include "interface/interface.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "net/net_out.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "task/asyncio.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <string.h>

/* v3's: white, in a yellow ring. */
#define DISC_SIDE 30
#define DISC_WHITE 7

/* ---- what is missing ---- */

struct Task_WorldMap
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct ToriRS_Task* load;
};

/* NULL: it is here. */
static struct ToriRS_Task*
element_loader(struct GameCore* core)
{
    struct WorldMapPart const* const part = &core->world_map;

    return AssetCache_LoadTask(
        Configs_Provider(core->configs),
        AssetKey_Make(
            ASSET_KIND_CONFIG, part->wanted[part->wanted_count - 1], ASSET_CONFIG_MAPELEMENT),
        NULL);
}

static void
know_element(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    int const id = part->wanted[--part->wanted_count];
    struct ToriRS_MapElement const* const element =
        CacheProvider_MapElementGet(Configs_Provider(core->configs), id);

    part->elements[id].known = true;
    part->elements[id].category = element ? element->category : -1;
    part->elements[id].sprite = element ? GameCore_LoadGraphic(core, element->sprite_id) : 0;
}

static bool
draw_piece(struct GameCore* core)
{
    struct WorldMap* const map = &core->world_map.map;
    int id;

    for( int at = 0; (id = WorldMap_NextLoc(map, &at)) >= 0; )
        (void)Configs_Loc(core->configs, id); /* so that v3's store has it */
    return WorldMap_DrawPiece(map, core->minimap.drawings, core->minimap.drawing_count);
}

static void
show_square(struct GameCore* core)
{
    struct WorldMap* const map = &core->world_map.map;
    int side;
    uint32_t* const pixels = WorldMap_TakeSquare(map, &side);

    WorldMap_SetSquare(
        map,
        pixels ? Scene_LockMade(core->scene, ToriDraw_SpriteNewFromArgbOwned(pixels, side, side))
               : 0);
}

static enum ToriRS_TaskStep
missing_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldMap* const self = (struct Task_WorldMap*)task;
    struct GameCore* const core = self->core;
    struct WorldMapPart* const part = &core->world_map;

    PT_BEGIN(&self->pt);
    for( ;; )
    {
        while( part->wanted_count > 0 )
        {
            TASK_AWAIT_TASK_IF(self, element_loader(core));
            know_element(core);
        }
        if( !WorldMap_BeginSquare(&part->map) )
            PT_EXIT(&self->pt);
        TASK_AWAIT_TASK_IF(self, WorldMap_LoadTiles(&part->map));
        while( WorldMap_NextFloor(&part->map, &self->load) )
            TASK_AWAIT_TASK(self, self->load);
        do
            TASK_YIELD_BEFORE(self, LEDGER_SCAN, 1);
        while( draw_piece(core) );
        show_square(core);
    }
    PT_END(&self->pt);
}

static void
missing_free(struct ToriRS_Task* task)
{
    struct Task_WorldMap* const self = (struct Task_WorldMap*)task;

    self->core->world_map.task = NULL;
    ToriMem_Free(ToriMem_Ui(), self);
}

static struct ToriRS_TaskVTable const k_missing = { .step = missing_step, .free = missing_free };

static void
make_missing(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    struct Task_WorldMap* self;

    if( part->task || (part->wanted_count == 0 && WorldMap_IsComplete(&part->map)) )
        return;
    self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_missing;
    strcpy(self->task.name, "WorldMap");
    self->core = core;
    PT_INIT(&self->pt);
    part->task = &self->task;
    GameCoreScheduler_Start(core->scheduler, &self->task);
}

/* NULL: it is not here yet. */
static struct WorldMapElement const*
element_of(
    struct WorldMapPart* part,
    int id)
{
    assert(id >= 0);
    if( id >= part->element_cap )
    {
        int const cap = id * 2 > 1024 ? id * 2 : 1024;

        part->elements =
            ToriMem_Realloc(ToriMem_Ui(), part->elements, (size_t)cap * sizeof(*part->elements));
        assert(part->elements);
        memset(
            part->elements + part->element_cap,
            0,
            (size_t)(cap - part->element_cap) * sizeof(*part->elements));
        part->element_cap = cap;
    }
    if( part->elements[id].wanted )
        return part->elements[id].known ? &part->elements[id] : NULL;
    if( part->wanted_count == part->wanted_cap )
    {
        part->wanted_cap = part->wanted_cap ? part->wanted_cap * 2 : 64;
        part->wanted = ToriMem_Realloc(
            ToriMem_Ui(), part->wanted, (size_t)part->wanted_cap * sizeof(*part->wanted));
        assert(part->wanted);
    }
    part->elements[id].wanted = true;
    part->wanted[part->wanted_count++] = id;
    return NULL;
}

/* ---- in the picture ---- */

static SceneId
disc(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    uint32_t* pixels;

    if( part->disc )
        return part->disc;
    pixels = TORIDRAW_CALLOC((size_t)DISC_SIDE * DISC_SIDE, sizeof(*pixels));
    assert(pixels);
    for( int i = 0; i < DISC_SIDE * DISC_SIDE; i++ )
    {
        int const x = i % DISC_SIDE - DISC_SIDE / 2;
        int const y = i / DISC_SIDE - DISC_SIDE / 2;

        if( x * x + y * y <= DISC_WHITE * DISC_WHITE )
            pixels[i] = 0xFFFFFFFFu;
        else if( x * x + y * y <= DISC_SIDE / 2 * (DISC_SIDE / 2) )
            pixels[i] = 0x80FFFF00u;
    }
    return part->disc = Scene_LockMade(
               core->scene, ToriDraw_SpriteNewFromArgbOwned(pixels, DISC_SIDE, DISC_SIDE));
}

/* Its middle there. */
static void
put_sprite(
    struct GameCore* core,
    SceneId id,
    int x,
    int y)
{
    union SceneData const* const data = id ? Scene_Get(core->scene, id) : NULL;
    struct ToriDraw_Sprite const* sprite;
    int width;
    int height;

    if( !data )
        return;
    sprite = data->sprite.frames[0];
    width = sprite->crop_width > 0 ? sprite->crop_width : sprite->width;
    height = sprite->crop_height > 0 ? sprite->crop_height : sprite->height;
    WorldMap_AddEntry(
        &core->world_map.map,
        id,
        &(struct WorldMapBox){ x - width / 2, y - height / 2, width, height },
        false);
}

static void
put_icons(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    struct WorldMapIcon icon;

    for( int at[2] = { 0, 0 }; WorldMap_NextIcon(&part->map, at, &icon); )
    {
        struct WorldMapElement const* const element = element_of(part, icon.element);

        if( !element || !element->sprite ||
            !RS_WorldMap_IconVisible(part->map.said, icon.element, element->category) )
            continue;
        if( RS_WorldMap_ShouldFlashIcon(part->map.said, icon.element, element->category) )
            put_sprite(core, disc(core), icon.x, icon.y);
        put_sprite(core, element->sprite, icon.x, icon.y);
    }
    if( hint->type == RS_HINT_ARROW_COORD &&
        WorldMap_TileToCanvas(&part->map, 0, hint->target, hint->tile_z, &icon.x, &icon.y) )
        put_sprite(core, disc(core), icon.x, icon.y);
}

static void
paint_map(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    struct UITreeEmitDesc* const entry = part->shown;
    struct WorldMapBox const box = { entry->x, entry->y, entry->w, entry->h };
    int sprite;

    while( (sprite = WorldMap_TakeUnusedSquare(&part->map)) )
        Scene_Unlock(core->scene, sprite);
    if( WorldMap_SetView(&part->map, &box) )
    {
        WorldMap_PutSquares(&part->map);
        put_icons(core);
    }
    entry->color = WorldMap_Background(&part->map);
    entry->worldmap_tiles = part->map.tiles;
    entry->worldmap_tile_count = part->map.tile_count;
    make_missing(core);
}

/* The cache has it as a picture of its own. */
static void
paint_overview(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    struct UITreeEmitDesc* const entry = part->shown_small;
    struct ToriRS_WorldMapArea const* const area = RS_WorldMap_CurrentArea(part->map.said);
    bool const is = area && area->overview_pixels;

    entry->color = area ? area->background_colour & 0xFFFFFF : 0;
    entry->worldmap_tile_count = 0;
    if( part->overview && part->overview_area != area )
    {
        Scene_Unlock(core->scene, part->overview);
        part->overview = 0;
    }
    if( is && !part->overview )
    {
        size_t const bytes = (size_t)area->overview_width * (size_t)area->overview_height * 4;
        uint32_t* const pixels = TORIDRAW_MALLOC(bytes);

        assert(pixels);
        memcpy(pixels, area->overview_pixels, bytes);
        part->overview_area = area;
        part->overview = Scene_LockMade(
            core->scene,
            ToriDraw_SpriteNewFromArgbOwned(pixels, area->overview_width, area->overview_height));
    }
    if( !is )
        return;
    part->overview_tile = (struct UITreeWorldMapTile){ .scene_id = part->overview,
                                                       .x = entry->x,
                                                       .y = entry->y,
                                                       .w = entry->w,
                                                       .h = entry->h,
                                                       .scaled = 1 };
    entry->worldmap_tiles = &part->overview_tile;
    entry->worldmap_tile_count = 1;
}

/* What it showed is let go. The icons' sprites are the client's own by now, and few. */
static void
close_map(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;
    int sprite;

    while( (sprite = WorldMap_TakeAnySquare(&part->map)) )
        Scene_Unlock(core->scene, sprite);
    if( part->disc )
        Scene_Unlock(core->scene, part->disc);
    if( part->overview )
        Scene_Unlock(core->scene, part->overview);
    ToriMem_Free(ToriMem_Ui(), part->elements);
    ToriMem_Free(ToriMem_Ui(), part->wanted);
    part->elements = NULL;
    part->wanted = NULL;
    part->element_cap = part->wanted_count = part->wanted_cap = 0;
    part->disc = part->overview = 0;
}

void
GameCore_PaintWorldMap(struct GameCore* core)
{
    struct WorldMapPart* const part = &core->world_map;

    if( part->shown )
        paint_map(core);
    if( part->shown_small )
        paint_overview(core);
    if( part->shown || part->shown_small )
        return;
    WorldMap_Hide(&part->map);
    if( !part->task && (part->map.visits || part->map.square_count > 0 || part->overview) )
        close_map(core);
}

void
GameCore_BindWorldMapEntry(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    struct WorldMapPart* const part = &core->world_map;

    part->shown = part->shown_small = NULL;
    for( int i = 0; list && i < list->count; i++ )
    {
        struct UITreeEmitDesc* const entry = &list->cmds[i];

        if( entry->kind != UITREE_EMIT_WORLDMAP )
            continue;
        if( UITree_CompType(Interface_Tree(core->interface), entry->node_index) ==
            UIELEM_BUILTIN_WORLDMAP_OVERVIEW )
        {
            part->shown_small = entry;
            continue;
        }
        part->shown = entry;
        /* A script asks how much of the map is seen. */
        if( RS_WorldMap_Sync(part->map.said) && entry->w > 0 && entry->h > 0 )
            RS_WorldMap_SetDisplayPixelSize(part->map.said, entry->w, entry->h);
    }
}

/* ---- */

void
GameCore_OpenWorldMap(struct GameCore* core)
{
    assert(core);
    WorldMap_Init(&core->world_map.map, core->cs2->worldmap, Configs_Provider(core->configs));
}

void
GameCore_FreeWorldMap(struct GameCore* core)
{
    assert(core);
    close_map(core);
    WorldMap_Free(&core->world_map.map);
}

/* ---- the mouse on it ---- */

/* The server is told of the tile. (To staff it is a teleport.) */
static void
click(
    struct GameCore* core,
    struct RS_WorldMapState* map,
    int x,
    int y)
{
    struct UITreeEmitDesc const* const box = core->world_map.shown;
    struct RS_WorldMapSurface const surface = {
        .drag = { .box_x = box->x, .box_y = box->y, .box_w = box->w, .box_h = box->h }
    };
    int const scale = RS_WorldMap_ZoomScaleFp(map);
    int at_x;
    int at_y;
    int map_x;
    int map_y;
    int tile;
    int level;

    RS_WorldMap_DisplayPosition(map, &at_x, &at_y);
    if( at_x < 0 || at_y < 0 || scale <= 0 )
        return;
    RS_WorldMapSurface_ScreenToDisplay(&surface, at_x, at_y, scale, x, y, &map_x, &map_y);
    tile = RS_WorldMap_DisplayToSource(map, ToriRS_WorldMapPackCoord(0, map_x, map_y));
    if( tile < 0 )
        return;
    ToriRS_WorldMapUnpackCoord(tile, &level, &map_x, &map_y);
    SESSION_SEND(
        core->session,
        net_out_click_world_map(net->rev, net->random_out, buf, sizeof(buf), level, map_x, map_y));
}

void
GameCore_DragWorldMap(
    struct GameCore* core,
    bool taken)
{
    struct RS_WorldMapState* const map = core->cs2->worldmap;
    struct UITreeEmitDesc const* const box = core->world_map.shown;
    struct UIWorldMapDrag* const drag = &core->world_map.drag;
    struct LibToriRS_Input* const in = core->device.input;
    struct UIWorldMapDragInput const input = {
        .mouse_x = in->curr.mouse_x,
        .mouse_y = in->curr.mouse_y,
        .left_down = LibToriRS_Input_IsMouseDown(in, TORIRSM_LEFT),
        .left_held = LibToriRS_Input_IsMouseHeld(in, TORIRSM_LEFT),
        .left_up = in->curr.mouse_button_up[TORIRSM_LEFT],
        .pointer_consumed = taken,
        .minimenu_visible = core->pointer.minimenu.visible,
        .hover_component_id = core->pointer.published_hover_com_id,
        .surface_live = box && map && RS_WorldMap_IsLoaded(map),
    };

    if( box )
    {
        drag->box_x = box->x;
        drag->box_y = box->y;
        drag->box_w = box->w;
        drag->box_h = box->h;
    }
    if( UIWorldMapDrag_Tick(drag, &input, map) == UI_WORLDMAP_DRAG_CLICKED )
        click(core, map, input.mouse_x, input.mouse_y);
}
