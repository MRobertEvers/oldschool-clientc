#include "game/rs_worldmap_surface.h"

#include "game/rs_worldmap.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

void
RS_WorldMapSurface_Init(
    struct RS_WorldMapSurface* surface,
    struct RS_WorldMapRender* render)
{
    assert(surface);
    memset(surface, 0, sizeof(*surface));
    surface->render = render;
    surface->overview_scene_id = 0;
    surface->overview_area_id = -1;
}

/* One filled rect of the loading bar, red as the reference's (-65536). */
static void
loading_rect(
    struct UITreeEntityOverlay* item,
    int x,
    int y,
    int w,
    int h)
{
    memset(item, 0, sizeof(*item));
    item->kind = UITREE_ENTITY_OVERLAY_RECT;
    item->x = x;
    item->y = y;
    item->w = w;
    item->h = h;
    item->color = 0xFF0000u;
}

int
RS_WorldMapSurface_LoadingBar(
    struct RS_WorldMapSurface* surface,
    int box_x,
    int box_y,
    int box_w,
    int box_h,
    int percent,
    int font_id)
{
    /* class652.method13775: var8 the box's centre x, var9 the outline's top. */
    int const text_drop = 20;
    int const centre_x = box_w / 2 + box_x;
    int const top = box_h / 2 + box_y - 18 - text_drop;
    int n = 0;

    assert(surface);
    assert(percent >= 0);
    assert(percent <= 100);
    /* method15067(var8 - 152, var9, 304, 34): the outline, edge by edge. */
    loading_rect(&surface->loading[n++], centre_x - 152, top, 304, 1);
    loading_rect(&surface->loading[n++], centre_x - 152, top + 33, 304, 1);
    loading_rect(&surface->loading[n++], centre_x - 152, top, 1, 34);
    loading_rect(&surface->loading[n++], centre_x - 152 + 303, top, 1, 34);
    /* method15063(var8 - 150, var9 + 2, var5 * 3, 30): the bar. */
    if( percent > 0 )
        loading_rect(&surface->loading[n++], centre_x - 150, top + 2, percent * 3, 30);
    /* method183(field4023, var8, var9 + var7, -1, -1): centred, baseline. */
    if( font_id >= 0 )
    {
        struct UITreeEntityOverlay* text = &surface->loading[n++];
        memset(text, 0, sizeof(*text));
        text->kind = UITREE_ENTITY_OVERLAY_TEXT;
        text->x = centre_x;
        text->y = top + text_drop;
        text->color = 0xFFFFFFu;
        text->font_id = font_id;
        snprintf(text->text, sizeof(text->text), "%s", "Loading...");
    }
    assert(n <= RS_WORLDMAP_LOADING_ITEMS);
    return n;
}

struct RS_WorldMapRender*
RS_WorldMapSurface_TakeRender(struct RS_WorldMapSurface* surface)
{
    struct RS_WorldMapRender* render;

    assert(surface);
    render = surface->render;
    surface->render = NULL;
    return render;
}

void
RS_WorldMapSurface_SetHeatmap(
    struct RS_WorldMapSurface* surface,
    bool on)
{
    assert(surface);
    surface->heatmap_on = on;
    surface->heatmap_built_cycle = -1;
}

void
RS_WorldMapSurface_HeatmapOff(struct RS_WorldMapSurface* surface)
{
    assert(surface);
    surface->heatmap_on = false;
}

bool
RS_WorldMapSurface_HeatmapOn(struct RS_WorldMapSurface const* surface)
{
    assert(surface);
    return surface->heatmap_on;
}

bool
RS_WorldMapSurface_HeatmapStale(
    struct RS_WorldMapSurface const* surface,
    struct RS_WorldMapHeatmapKey const* key,
    int cycle)
{
    struct RS_WorldMapHeatmapKey const* built;

    assert(surface);
    assert(key);
    built = &surface->heatmap_built;
    return surface->heatmap_built_cycle < 0 || cycle - surface->heatmap_built_cycle >= 50 ||
           built->box_w != key->box_w || built->box_h != key->box_h ||
           built->centre_x != key->centre_x || built->centre_y != key->centre_y ||
           built->region_px != key->region_px;
}

void
RS_WorldMapSurface_HeatmapBuilt(
    struct RS_WorldMapSurface* surface,
    struct RS_WorldMapHeatmapKey const* key,
    int cycle)
{
    assert(surface);
    assert(key);
    surface->heatmap_built_cycle = cycle;
    surface->heatmap_built = *key;
}

void
RS_WorldMapSurface_SetBox(
    struct RS_WorldMapSurface* surface,
    int x,
    int y,
    int w,
    int h)
{
    assert(surface);
    surface->drag.box_x = x;
    surface->drag.box_y = y;
    surface->drag.box_w = w;
    surface->drag.box_h = h;
}

bool
RS_WorldMapSurface_BoxContains(
    struct RS_WorldMapSurface const* surface,
    int x,
    int y)
{
    struct UIWorldMapDrag const* box;

    assert(surface);
    box = &surface->drag;
    return box->box_w > 0 && box->box_h > 0 && x >= box->box_x && x < box->box_x + box->box_w &&
           y >= box->box_y && y < box->box_y + box->box_h;
}

void
RS_WorldMapSurface_ScreenToDisplay(
    struct RS_WorldMapSurface const* surface,
    int display_x,
    int display_y,
    int scale_fp,
    int screen_x,
    int screen_y,
    int* out_map_x,
    int* out_map_y)
{
    struct UIWorldMapDrag const* box;

    assert(surface);
    assert(scale_fp > 0);
    assert(out_map_x);
    assert(out_map_y);
    box = &surface->drag;
    *out_map_x =
        display_x + (screen_x - (box->box_x + box->box_w / 2)) * RS_WORLDMAP_ZOOM_SCALE_ONE / scale_fp;
    *out_map_y =
        display_y - (screen_y - (box->box_y + box->box_h / 2)) * RS_WORLDMAP_ZOOM_SCALE_ONE / scale_fp;
}
