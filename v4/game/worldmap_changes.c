/* The world map in the game: what the scripts have it show, its entries in the interface's list,
 * and the mouse on it. */
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "game/rs_hint_arrow.h"
#include "game/rs_worldmap.h"
#include "interface/nodes.h"
#include "net/net_out.h"
#include "session/session.h"
#include "toridraw_brightness.h"

#include <assert.h>

/* What the scripts have it show. False: the cache's list of areas is not here. */
static bool
get_world_map_view(
    struct GameCore* core,
    struct WorldMapView* view)
{
    struct RS_WorldMapState* const said = core->cs2->worldmap;
    struct RS_HintArrow const* const hint = &core->overlays.hint;
    struct ToriRS_WorldMapArea const* const area =
        RS_WorldMap_Sync(said) ? RS_WorldMap_CurrentArea(said) : NULL;

    if( !area )
        return false;
    *view = (struct WorldMapView){
        .area = area->id,
        .background = (int)ToriDraw_BrightenRgb((uint32_t)area->background_colour & 0xFFFFFFu),
        .min_square_x = area->region_low_x,
        .min_square_y = area->region_low_y,
        .max_square_x = area->region_high_x,
        .max_square_y = area->region_high_y,
        .scale = RS_WorldMap_ZoomScale(said),
        .scale_256 = RS_WorldMap_ZoomScaleFp(said) * 256 / RS_WORLDMAP_ZOOM_SCALE_ONE,
        .overview = area->overview_pixels,
        .overview_width = area->overview_width,
        .overview_height = area->overview_height,
    };
    view->step = core->step_count;
    RS_WorldMap_DisplayPosition(said, &view->center_x, &view->center_y);
    view->has_hint = hint->type == RS_HINT_ARROW_COORD &&
                     ToriRS_WorldMapArea_Position(
                         area, 0, hint->target, hint->tile_z, &view->hint_x, &view->hint_y);
    return true;
}

void
GameCore_PaintWorldMap(struct GameCore* core)
{
    struct WorldMap* const map = &core->world_map;
    struct UITreeEmitDesc* const entry = core->entries.world_map;
    struct UITreeEmitDesc* const overview = core->entries.world_map_overview;
    struct WorldMapView view;
    bool has_view;

    if( !WorldMap_IsShown(map) )
    {
        if( !core->world_map_task )
            GameCore_FreeWorldMap(core);
        return;
    }
    has_view = get_world_map_view(core, &view);
    WorldMap_BeginFrame(map, has_view ? &view : NULL);
    GameCore_HandleWorldMapRequests(core);
    WorldMap_EndFrame(map);
    if( entry )
    {
        entry->color = has_view ? view.background : 0;
        entry->worldmap_tiles = map->tiles;
        entry->worldmap_tile_count = map->tile_count;
    }
    if( overview )
    {
        overview->color = has_view ? view.background : 0;
        overview->worldmap_tiles = &map->overview_tile;
        overview->worldmap_tile_count = map->overview_sprite ? 1 : 0;
    }
    GameCore_StartWorldMapTask(core);
}

void
GameCore_BindWorldMapEntry(
    struct GameCore* core,
    struct UITreeEmitBuffer* list)
{
    struct UITreeEmitDesc* entry = NULL;
    struct UITreeEmitDesc* overview = NULL;

    for( int i = 0; list && i < list->count; i++ )
        if( list->cmds[i].kind != UITREE_EMIT_WORLDMAP )
            continue;
        else if(
            Interface_DescribeNode(core->interface, list->cmds[i].node_index).type ==
            UIELEM_BUILTIN_WORLDMAP_OVERVIEW )
            overview = &list->cmds[i];
        else
            entry = &list->cmds[i];
    core->entries.world_map = entry;
    core->entries.world_map_overview = overview;
    WorldMap_SetBoxes(
        &core->world_map,
        entry ? &(struct WorldMapBox){ entry->x, entry->y, entry->w, entry->h } : NULL,
        overview ? &(struct WorldMapBox){ overview->x, overview->y, overview->w, overview->h }
                 : NULL);
    /* A script asks how much of the map is seen. */
    if( entry && RS_WorldMap_Sync(core->cs2->worldmap) && entry->w > 0 && entry->h > 0 )
        RS_WorldMap_SetDisplayPixelSize(core->cs2->worldmap, entry->w, entry->h);
}

void
GameCore_FreeWorldMap(struct GameCore* core)
{
    assert(core);
    WorldMap_Close(&core->world_map);
    GameCore_HandleWorldMapRequests(core);
}

/* ---- the mouse on it ---- */

void
GameCore_HandleWorldMapMouse(
    struct GameCore* core,
    bool taken)
{
    struct RS_WorldMapState* const said = core->cs2->worldmap;
    struct LibToriRS_Input* const in = core->device.input;
    struct WorldMapMouse const mouse = {
        .x = in->curr.mouse_x,
        .y = in->curr.mouse_y,
        .pressed = LibToriRS_Input_IsMouseDown(in, TORIRSM_LEFT),
        .held = LibToriRS_Input_IsMouseHeld(in, TORIRSM_LEFT),
        .released = in->curr.mouse_button_up[TORIRSM_LEFT],
        .is_blocked = taken || core->pointer.interaction.minimenu.visible ||
                      core->pointer.interaction.published_hover_com_id >= 0,
    };
    struct WorldMapView view;
    bool const is =
        core->entries.world_map && RS_WorldMap_IsLoaded(said) && get_world_map_view(core, &view);
    int tile;
    int level;
    int x;
    int y;

    switch( WorldMap_HandleMouse(&core->world_map, is ? &view : NULL, &mouse, &x, &y) )
    {
    case WORLDMAP_MOUSE_NOTHING:
        return;
    case WORLDMAP_MOUSE_DRAGGED:
        RS_WorldMap_SetDisplayPosition(said, x, y);
        return;
    case WORLDMAP_MOUSE_CLICKED:
        break;
    }
    /* The server is told of the tile. (To staff it is a teleport.) */
    tile = RS_WorldMap_DisplayToSource(said, ToriRS_WorldMapPackCoord(0, x, y));
    if( tile < 0 )
        return;
    ToriRS_WorldMapUnpackCoord(tile, &level, &x, &y);
    SESSION_SEND(
        core->session,
        net_out_click_world_map(net->rev, net->opcode_cipher, buf, sizeof(buf), level, x, y));
}
