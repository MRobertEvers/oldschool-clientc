/* What the world map asks for (worldmap/worldmap.h, enum WorldMapRequestKind), and the answers:
 * what takes no time at once, and the rest by a Task, which loads it first. */
#include "configs/configs.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "engine/world_builder/world_decode_tile.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/rs_worldmap.h"
#include "game/rs_worldmap_render.h"
#include "graphics/shared_tables.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "osrs/palette.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "task/asyncio.h"
#include "toridraw_sprite.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

enum
{
    MAX_SQUARE_SOURCES = 64 /* a square is put together from at most 8 x 8 pieces */
};

/* ---- the answers ---- */

static SceneId
create_sprite(
    struct GameCore* core,
    struct WorldMapRequest const* asked)
{
    size_t const bytes = (size_t)asked->width * (size_t)asked->height * sizeof(uint32_t);
    uint32_t* const pixels = TORIDRAW_MALLOC(bytes);

    assert(pixels);
    memcpy(pixels, asked->pixels, bytes);
    return Scene_AddLockedSprite(
        core->scene, ToriDraw_SpriteNewFromArgbOwned(pixels, asked->width, asked->height));
}

/* The cache says where in the world they are; that is somewhere else on the map. */
static void
list_icons(
    struct GameCore* core,
    int area_id)
{
    struct ToriRS_WorldMapArea const* const area = RS_WorldMap_Area(core->cs2->worldmap, area_id);
    struct WorldMapIcon* const icons =
        ToriMem_Alloc(ToriMem_Ui(), (size_t)(area->icon_count + 1) * sizeof(*icons));
    int count = 0;

    assert(icons);
    for( int i = 0; i < area->icon_count; i++ )
    {
        int level;
        int x;
        int z;

        ToriRS_WorldMapUnpackCoord(area->icons[i].coord, &level, &x, &z);
        icons[count].element = area->icons[i].element;
        if( !area->icons[i].hidden &&
            ToriRS_WorldMapArea_Position(area, level, x, z, &icons[count].x, &icons[count].y) )
            count++;
    }
    WorldMap_SetIcons(&core->world_map, icons, count);
    ToriMem_Free(ToriMem_Ui(), icons);
}

/* The players that this client knows, on the surface or wherever the map shows. */
static void
list_players(
    struct GameCore* core,
    int area_id)
{
    struct ToriRS_WorldMapArea const* const area = RS_WorldMap_Area(core->cs2->worldmap, area_id);
    struct World const* const world =
        GameWorld_HasMap(core->world, WORLDVIEW_ROOT) ? GameWorld_GetRootMap(core->world) : NULL;
    struct HeatmapPoint* const people = ToriMem_Alloc(
        ToriMem_Ui(), (size_t)(world ? world->entities.player.count + 1 : 1) * sizeof(*people));
    struct WorldEntity_Player const* player;
    int count = 0;

    assert(people);

    for( int at = -1; world && (player = GameWorld_NextPlayer(core->world, &at)); )
    {
        if( ToriRS_WorldMapArea_Position(
                area,
                player->grid_position.level,
                world->_base_tile_x + ((int)player->draw_position.x >> 7),
                world->_base_tile_z + ((int)player->draw_position.z >> 7),
                &people[count].x,
                &people[count].y) )
            count++;
    }
    WorldMap_SetPlayers(&core->world_map, people, count);
    ToriMem_Free(ToriMem_Ui(), people);
}

static void
update_element(
    struct GameCore* core,
    struct WorldMapRequest const* asked)
{
    struct RS_WorldMapState const* const said = core->cs2->worldmap;
    union SceneData const* const data = Scene_GetAsset(core->scene, asked->sprite);
    struct ToriDraw_Sprite const* const sprite = data ? data->sprite.frames[0] : NULL;

    WorldMap_UpdateElement(
        &core->world_map,
        asked->id,
        RS_WorldMap_IconVisible(said, asked->id, asked->category),
        RS_WorldMap_ShouldFlashIcon(said, asked->id, asked->category),
        !sprite                  ? 0
        : sprite->crop_width > 0 ? sprite->crop_width
                                 : sprite->width,
        !sprite                   ? 0
        : sprite->crop_height > 0 ? sprite->crop_height
                                  : sprite->height);
}

static int
get_underlay_rgb(
    struct CacheProvider* provider,
    int id)
{
    struct ToriRS_Flotype const* const underlay = CacheProvider_UnderlayGet(provider, id);

    return underlay ? underlay->rgb_color & 0xFFFFFF : SQUARE_NO_COLOUR;
}

/* As the ground of the world has it, from its texture if it has one; a little darker. */
static int
get_overlay_rgb(
    struct CacheProvider* provider,
    int id)
{
    struct ToriRS_Flotype const* const overlay = CacheProvider_FlotypeGet(provider, id);
    struct ToriRS_Texture const* texture = NULL;
    int hsl;

    if( !overlay )
        return SQUARE_NO_COLOUR;
    if( overlay->secondary_rgb_color < 0 && overlay->texture >= 0 )
        texture = CacheProvider_TextureGet(provider, overlay->texture);
    else if( overlay->secondary_rgb_color < 0 && (overlay->rgb_color & 0xFFFFFF) == 0xFF00FF )
        return SQUARE_NO_COLOUR;
    if( texture )
        hsl = texture->average_hsl;
    else
        hsl = palette_rgb_to_hsl16(
            (overlay->secondary_rgb_color >= 0 ? overlay->secondary_rgb_color
                                               : overlay->rgb_color) &
            0xFFFFFF);
    return g_hsl16_to_pixel_table[terrain_adjust_lightness(hsl, 96) & 0xFFFF] & 0xFFFFFF;
}

static void
handle_world_map_request(
    struct GameCore* core,
    struct WorldMapRequest const* asked)
{
    struct WorldMap* const map = &core->world_map;
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    int const tiles = CacheProvider_WorldMapGeographyKey(asked->area, asked->x, asked->y);
    struct ToriRS_MapElement const* element;
    struct ToriRS_Location const* loc;

    switch( asked->kind )
    {
    case WORLDMAP_FREE_SPRITE:
        Scene_UnlockAsset(core->scene, asked->sprite);
        break;
    case WORLDMAP_FREE_TILES:
        CacheProvider_WorldMapGeographyRelease(provider, tiles); /* a quarter of a megabyte */
        break;
    case WORLDMAP_MAKE_SPRITE:
        WorldMap_SetSprite(map, asked, create_sprite(core, asked));
        break;
    case WORLDMAP_LIST_ICONS:
        list_icons(core, asked->area);
        break;
    case WORLDMAP_LIST_PLAYERS:
        list_players(core, asked->area);
        break;
    case WORLDMAP_UPDATE_ELEMENT:
        update_element(core, asked);
        break;
    case WORLDMAP_FIND_ELEMENT:
        element = CacheProvider_MapElementGet(provider, asked->id);
        WorldMap_SetElement(
            map,
            asked->id,
            element ? element->category : -1,
            element ? GameCore_LoadSprite(core, element->sprite_id) : 0);
        break;
    case WORLDMAP_FIND_TILES:
        WorldMap_SetTiles(map, asked, CacheProvider_WorldMapGeographyGet(provider, tiles));
        break;
    case WORLDMAP_FIND_UNDERLAY:
        WorldMap_SetFloorColour(map, asked, get_underlay_rgb(provider, asked->id));
        break;
    case WORLDMAP_FIND_OVERLAY:
        WorldMap_SetFloorColour(map, asked, get_overlay_rgb(provider, asked->id));
        break;
    case WORLDMAP_FIND_LOC:
        loc = Configs_Loc(core->configs, asked->id);
        WorldMap_AddLocType(
            map,
            &(struct WorldMapLoc){ .element = loc->map_function_id,
                                   .sprite_index = loc->map_scene_id,
                                   .size_x = loc->size_x,
                                   .size_z = loc->size_z,
                                   .is_door = loc->is_interactive });
        break;
    case WORLDMAP_DRAW_COLUMNS:
        WorldMap_DrawColumns(map, core->minimap.loc_sprites, core->minimap.loc_sprite_count);
        break;
    }
}

void
GameCore_HandleWorldMapRequests(struct GameCore* core)
{
    struct WorldMapRequest asked;

    while( WorldMap_NextRequest(&core->world_map, &asked) && asked.kind < WORLDMAP_FIND_ELEMENT )
        handle_world_map_request(core, &asked);
}

/* ---- the Task ---- */

struct Task_WorldMap
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct WorldMapRequest request;
};

/* What has to be loaded before the answer. NULL: nothing, or it is here. */
static struct ToriRS_Task*
create_load_task(
    struct GameCore* core,
    struct WorldMapRequest const* asked)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    struct ToriRS_WorldMapRegionSource sources[MAX_SQUARE_SOURCES];
    enum AssetConfigType const kind = asked->kind == WORLDMAP_FIND_ELEMENT ? ASSET_CONFIG_MAPELEMENT
                                      : asked->kind == WORLDMAP_FIND_UNDERLAY
                                          ? ASSET_CONFIG_UNDERLAY
                                          : ASSET_CONFIG_FLOTYPE;

    if( asked->kind == WORLDMAP_FIND_TILES )
        return CreateTask_WorldMapGeographyLoad(
            provider,
            CacheProvider_WorldMapGeographyKey(asked->area, asked->x, asked->y),
            sources,
            RS_WorldMapRender_RegionSources(
                RS_WorldMap_Area(core->cs2->worldmap, asked->area),
                asked->x,
                asked->y,
                sources,
                MAX_SQUARE_SOURCES));
    if( asked->kind != WORLDMAP_FIND_ELEMENT && asked->kind != WORLDMAP_FIND_UNDERLAY &&
        asked->kind != WORLDMAP_FIND_OVERLAY )
        return NULL;
    return AssetCache_LoadTask(provider, AssetKey_Make(ASSET_KIND_CONFIG, asked->id, kind), NULL);
}

/* And after that: an overlay's texture says its colour. */
static struct ToriRS_Task*
create_texture_load_task(
    struct GameCore* core,
    struct WorldMapRequest const* asked)
{
    struct CacheProvider* const provider = Configs_Provider(core->configs);
    struct ToriRS_Flotype const* const overlay =
        asked->kind == WORLDMAP_FIND_OVERLAY ? CacheProvider_FlotypeGet(provider, asked->id) : NULL;

    return overlay && overlay->texture >= 0
               ? AssetCache_LoadTask(
                     provider, AssetKey_Make(ASSET_KIND_TEXTURE, overlay->texture, 0), NULL)
               : NULL;
}

static enum ToriRS_TaskStep
world_map_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldMap* const self = (struct Task_WorldMap*)task;
    struct GameCore* const core = self->core;

    PT_BEGIN(&self->pt);
    while( WorldMap_NextRequest(&core->world_map, &self->request) )
    {
        if( self->request.kind == WORLDMAP_DRAW_COLUMNS )
            TASK_YIELD_BEFORE(self, LEDGER_SCAN, 1);
        TASK_AWAIT_TASK_IF(self, create_load_task(core, &self->request));
        TASK_AWAIT_TASK_IF(self, create_texture_load_task(core, &self->request));
        handle_world_map_request(core, &self->request);
    }
    PT_END(&self->pt);
}

static void
world_map_free(struct ToriRS_Task* task)
{
    struct Task_WorldMap* const self = (struct Task_WorldMap*)task;

    self->core->world_map_task = NULL;
    ToriMem_Free(ToriMem_Ui(), self);
}

static struct ToriRS_TaskVTable const k_world_map = { .step = world_map_step,
                                                      .free = world_map_free };

void
GameCore_StartWorldMapTask(struct GameCore* core)
{
    struct WorldMapRequest asked;
    struct Task_WorldMap* self;

    if( core->world_map_task || !WorldMap_NextRequest(&core->world_map, &asked) )
        return;
    self = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_world_map;
    strcpy(self->task.name, "WorldMap");
    self->core = core;
    PT_INIT(&self->pt);
    core->world_map_task = &self->task;
    GameCoreScheduler_StartTask(core->scheduler, &self->task);
}
