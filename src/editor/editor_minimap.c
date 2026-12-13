/*
 * The Minimap view's model: the well's mapping, Follow and the edits'
 * sentences (editor_minimap.h). No App, no chrome.
 */

#include "editor/editor_minimap.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

void
EditorMinimap_TileToWell(
    const struct EditorMinimapView* view,
    int tile_x,
    int tile_z,
    int* out_x,
    int* out_y)
{
    assert(view);
    assert(out_x);
    assert(out_y);
    assert(view->zoom > 0);
    /* North up: the tile's NW corner is its top edge, z + 1. The first
     * pixel whose span starts inside the tile (ceil), so a centre between
     * pixels still maps every pixel back to the tile it was drawn for. */
    *out_x = (int)ceil(((double)tile_x - view->center_x) * view->zoom) + view->well_w / 2;
    *out_y = (int)ceil((view->center_z - (double)(tile_z + 1)) * view->zoom) + view->well_h / 2;
}

void
EditorMinimap_WellToTile(
    const struct EditorMinimapView* view,
    int x,
    int y,
    int* out_tile_x,
    int* out_tile_z)
{
    assert(view);
    assert(out_tile_x);
    assert(out_tile_z);
    assert(view->zoom > 0);
    *out_tile_x = (int)floor(view->center_x + (double)(x - view->well_w / 2) / view->zoom);
    /* A pixel's span runs south from its top: the tile it starts in. */
    *out_tile_z = (int)ceil(view->center_z - (double)(y - view->well_h / 2) / view->zoom) - 1;
}

void
EditorMinimap_ZoomAbout(
    struct EditorMinimapView* view,
    int x,
    int y,
    int zoom)
{
    double tx;
    double tz;

    assert(view);
    assert(view->zoom > 0);
    if( zoom < EDITOR_MINIMAP_ZOOM_MIN )
        zoom = EDITOR_MINIMAP_ZOOM_MIN;
    if( zoom > EDITOR_MINIMAP_ZOOM_MAX )
        zoom = EDITOR_MINIMAP_ZOOM_MAX;
    /* The continuous point under (x, y) stays under it. */
    tx = view->center_x + (double)(x - view->well_w / 2) / view->zoom;
    tz = view->center_z - (double)(y - view->well_h / 2) / view->zoom;
    view->zoom = zoom;
    view->center_x = tx - (double)(x - view->well_w / 2) / zoom;
    view->center_z = tz + (double)(y - view->well_h / 2) / zoom;
}

void
EditorMinimap_Pan(
    struct EditorMinimapView* view,
    int dx,
    int dy)
{
    assert(view);
    assert(view->zoom > 0);
    view->center_x -= (double)dx / view->zoom;
    view->center_z += (double)dy / view->zoom;
}

void
EditorMinimap_Clamp(
    struct EditorMinimapView* view,
    int base_x,
    int base_z,
    int size)
{
    assert(view);
    if( size <= 0 )
        return;
    if( view->center_x < base_x )
        view->center_x = base_x;
    if( view->center_z < base_z )
        view->center_z = base_z;
    if( view->center_x > base_x + size )
        view->center_x = base_x + size;
    if( view->center_z > base_z + size )
        view->center_z = base_z + size;
}

int
EditorMinimap_Follow(
    struct EditorMinimapView* view,
    int focus_x,
    int focus_z,
    int foot_x0,
    int foot_z0,
    int foot_x1,
    int foot_z1)
{
    double half_w;
    double half_h;
    double x0;
    double z0;
    double x1;
    double z1;
    double const m = EDITOR_MINIMAP_FOLLOW_MARGIN;

    assert(view);
    assert(view->zoom > 0);
    half_w = (double)view->well_w / 2.0 / view->zoom;
    half_h = (double)view->well_h / 2.0 / view->zoom;
    if( foot_x0 > foot_x1 || foot_z0 > foot_z1 )
    {
        /* No footprint yet: the focus alone. */
        x0 = focus_x;
        z0 = focus_z;
        x1 = focus_x + 1;
        z1 = focus_z + 1;
    }
    else
    {
        x0 = foot_x0 * 8;
        z0 = foot_z0 * 8;
        x1 = (foot_x1 + 1) * 8;
        z1 = (foot_z1 + 1) * 8;
    }
    /* A footprint wider than the well cannot fit: the focus then has to be
     * in view, with the margin. */
    if( x1 - x0 + 2 * m > 2 * half_w || z1 - z0 + 2 * m > 2 * half_h )
    {
        x0 = focus_x;
        z0 = focus_z;
        x1 = focus_x + 1;
        z1 = focus_z + 1;
    }
    if( x0 - m >= view->center_x - half_w && x1 + m <= view->center_x + half_w && z0 - m >= view->center_z - half_h
        && z1 + m <= view->center_z + half_h )
        return 0;
    view->center_x = focus_x + 0.5;
    view->center_z = focus_z + 0.5;
    return 1;
}

static const char* const k_tools[EDITOR_MINIMAP_TOOL_COUNT] = { "look", "paint", "icon", "recolour" };

const char*
EditorMinimap_ToolName(int tool)
{
    if( tool < 0 || tool >= EDITOR_MINIMAP_TOOL_COUNT )
        return "";
    return k_tools[tool];
}

int
EditorMinimap_ToolByName(const char* name)
{
    assert(name);
    for( int i = 0; i < EDITOR_MINIMAP_TOOL_COUNT; i++ )
        if( strcmp(name, k_tools[i]) == 0 )
            return i;
    return -1;
}

void
EditorMinimap_LabelledText(
    const char* label,
    char* out,
    size_t out_size)
{
    assert(label);
    assert(out);
    snprintf(out, out_size,
        "Minimap edits refused: %s is a labelled revision (Jagex's cache byte for byte) and takes no client-side "
        "edit; New from... makes a world of it you can edit",
        label);
}

void
EditorMinimap_PaintText(
    int underlay_id,
    int overlay_id,
    int overlay_none,
    int tiles,
    char* out,
    size_t out_size)
{
    char under[32];
    char over[32];

    assert(out);
    if( underlay_id > 0 )
        snprintf(under, sizeof(under), "u%d", underlay_id);
    else
        snprintf(under, sizeof(under), "underlay kept");
    if( overlay_none )
        snprintf(over, sizeof(over), "overlay off");
    else if( overlay_id > 0 )
        snprintf(over, sizeof(over), "o%d", overlay_id);
    else
        snprintf(over, sizeof(over), "overlay kept");
    snprintf(out, out_size,
        "Paint floor (%s, %s): writes the floor ids of %s in the .jm2; reach: these tiles only; reloads live on RUN",
        under, over, tiles == 1 ? "this tile" : tiles > 1 ? "these tiles" : "each tile pressed");
}

void
EditorMinimap_IconText(
    int loc_id,
    int element,
    int tile_x,
    int tile_z,
    int level,
    char* out,
    size_t out_size)
{
    assert(out);
    if( loc_id < 0 )
    {
        snprintf(out, out_size,
            "Place icon: choose a marker loc (a loc type with mapfunction=) first: minimap_icon loc=<id>, or "
            "pick one in the Catalog");
        return;
    }
    snprintf(out, out_size,
        "Place icon (loc %d, mapelement %d): adds a shape-22 ground decoration at %d,%d L%d to the .jl2; reach: "
        "this tile; reloads live on RUN; Delete removes it",
        loc_id, element, tile_x, tile_z, level);
}

void
EditorMinimap_RecolourText(
    int is_overlay,
    int id,
    const char* world,
    int tiles_here,
    int tiles_world,
    char* out,
    size_t out_size)
{
    char world_part[64];

    assert(world);
    assert(out);
    if( tiles_world >= 0 )
        snprintf(world_part, sizeof(world_part), "%d tiles of this world", tiles_world);
    else
        snprintf(world_part, sizeof(world_part), "every other tile of this world that uses it");
    snprintf(out, out_size,
        "Recolour %s %c%d (.jm2 id): writes %s= in configs/%s/ (the world's copy of the record); reach: %d tile%s "
        "in the loaded window and %s; needs a server restart to apply",
        is_overlay ? "overlay" : "underlay", is_overlay ? 'o' : 'u', id, is_overlay ? "blendcolour" : "colour",
        world[0] ? world : "<tree>",
        tiles_here, tiles_here == 1 ? "" : "s", world_part);
}
