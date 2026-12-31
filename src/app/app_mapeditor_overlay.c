/*
 * The map editor's world overlay: what the next click will touch (the brush
 * footprint, the Place and spawn ghosts, a Place drag's run, a Path drag),
 * the squares' void and tile grids, the region and areas, the camera path,
 * the move gizmo and the selection.
 *
 * Drawn through the map editor side-app's world_overlay hook
 * (app_mapeditor_app.c), at the point of the overlay pass the side-apps' marks
 * go (app_build_entity_overlays): after the hover footprint's, so the two can
 * be on at once without one drawing over the other's meaning. The primitives
 * and the outline helpers it shares with the game's overlays stay in
 * app_overlay.c (app/app_internal.h).
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "app/app_world_overlay_verts.h"
#include "app/app_editor_campath.h"
#include "app/app_mapeditor_state.h"
#include "editor/editor_doc.h"
#include "editor/editor_collision_draw.h"
#include "editor/editor_collision_view.h"
#include "editor/editor_view_state.h"
#include "editor/editor_view.h"
#include "editor/loc_editor_selection.h"
#include "editor/builder/builder_panels.h"
#include "editor/panels/edpanel_common.h"
#include "editor/panels/edpanel_ops.h"
#include "torirsmaped/torirs_maped_catalog.h"
#include "editor/panels/edpanels.h"
#include "mem/torirs_mem.h"
#include "engine/world_builder/scenery_element.h"

#include <math.h>

/* ---- the editor's previews: what the next click will touch ----------------- */

/* The brush footprint's colour (a cyan apart from the select green and the
 * footprint red), the spawn ghost's and the move destinations'. */
#define APP_EDITOR_BRUSH_COLOR 0xFF3CC8FFu
#define APP_EDITOR_GHOST_COLOR 0xFFFFC040u
/* The Height brush's grid: a pale cyan apart from the footprint's, so the
 * plane the ground is pulled to reads apart from the ground it marks. */
#define APP_EDITOR_HEIGHT_GRID_COLOR 0xFFC8F4FFu
/* The Place player tool's marker: the tile the play account would land on
 * (a magenta no other editor overlay uses). */
#define APP_EDITOR_PLAYER_COLOR 0xFFE060E0u
/* The wander preview (Editor_Spawns_WanderRects): an npc's wanderrange square
 * filled and outlined, its maxrange leash a fainter outline only. */
#define APP_EDITOR_WANDER_COLOR 0xFF50E070u
#define APP_EDITOR_LEASH_COLOR 0xFF2C8C46u
/* A patrol route (docs/archive/2026-11/NPC_EDITOR_DESIGN.md 3.4): waypoints and the walked
 * legs in amber, the closing leg back to waypoint 1 dimmer, a leg the
 * server would teleport (another level, no path) in the footprint red; a
 * nomove npc's pin in orange. */
#define APP_EDITOR_ROUTE_COLOR 0xFFFFB040u
#define APP_EDITOR_ROUTE_CLOSING_COLOR 0xFFA87A30u
#define APP_EDITOR_ROUTE_TELEPORT_COLOR 0xFFE05050u
#define APP_EDITOR_PIN_COLOR 0xFFFF8040u
/* The NPC editor's own route (Builder_RouteWorldRects): the waypoint a click
 * would lay and the legs to it in a pale amber, Play's walker in magenta,
 * washed: a cyan walker was the scripted spawns' marker colour and read as
 * one more spawn standing on the route. */
#define APP_EDITOR_ROUTE_PREVIEW_COLOR 0xFFFFE0A0u
#define APP_EDITOR_ROUTE_WALKER_COLOR 0xFFFF40E0u
#define APP_EDITOR_ROUTE_WALKER_FILL 120
/* The spawn preview's tile markers, by which file the row is in. */
#define APP_EDITOR_SPAWN_EDITED_COLOR 0xFF50E070u
#define APP_EDITOR_SPAWN_GENERATED_COLOR 0xFFFFE070u
#define APP_EDITOR_SPAWN_SUPPRESSED_COLOR 0xFFE05050u
#define APP_EDITOR_SPAWN_SCRIPTED_COLOR 0xFF50D8F0u
/* Brushes up to this many tiles draw every tile (radius 5); larger ones
 * draw nested washes, so a radius-16 brush stays inside the overlay budget
 * (OVERLAY_STAGE_WORLD_MAX). Up to the smaller count each tile is outlined
 * too (radius 3). */
#define APP_EDITOR_BRUSH_TILE_FILLS 121
#define APP_EDITOR_BRUSH_TILE_EDGES 49

/** One tile at its own four corner heights (it is the terrain being edited,
 *  so it bends with it), filled at `trans` (-1 none) and outlined at
 *  `line_width` (0 none). */
static void
app_overlay_editor_tile(
    struct App* app,
    int scene_x,
    int scene_z,
    int level,
    uint32_t color,
    int trans,
    int line_width)
{
    static const int corner[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    int px[4];
    int py[4];
    int hx[4];
    int hy[4];
    int n = 0;
    int hull;

    for( int c = 0; c < 4; c++ )
    {
        int const fx = (scene_x + corner[c][0]) * 128;
        int const fz = (scene_z + corner[c][1]) * 128;
        if( app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &px[n], &py[n]) )
            n++;
    }
    if( n == 0 )
        return;
    hull = ToriDraw_ConvexHull(px, py, n, hx, hy);
    if( trans >= 0 )
        app_overlay_push_polygon_filled(app, hx, hy, hull, color, trans);
    if( line_width > 0 )
        app_overlay_push_polygon(app, hx, hy, hull, color, line_width);
}

/**
 * The hull of a set of whole tiles -- the outer corners of each row's first
 * and last tile, which for a disc or a rectangle is every hull vertex -- at
 * each corner's own height, filled at `trans` (-1 none) and outlined at
 * `line_width` (0 none). `row_x0/row_x1` per row (z0 + i), -1 for an empty
 * row.
 */
static void
app_overlay_editor_rows_hull(
    struct App* app,
    int z0,
    int rows,
    const int* row_x0,
    const int* row_x1,
    int level,
    uint32_t color,
    int trans,
    int line_width)
{
    int px[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int py[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int hx[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int hy[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int n = 0;
    int hull;

    for( int i = 0; i < rows; i++ )
    {
        int const xs[2] = { row_x0[i], row_x1[i] + 1 };
        if( row_x0[i] < 0 )
            continue;
        for( int e = 0; e < 2; e++ )
            for( int dz = 0; dz < 2; dz++ )
            {
                int const fx = xs[e] * 128;
                int const fz = (z0 + i + dz) * 128;
                if( n < TORIDRAW_CONVEX_HULL_MAX_POINTS
                    && app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &px[n], &py[n]) )
                    n++;
            }
    }
    if( n == 0 )
        return;
    hull = ToriDraw_ConvexHull(px, py, n, hx, hy);
    if( trans >= 0 )
        app_overlay_push_polygon_filled(app, hx, hy, hull, color, trans);
    if( line_width > 0 )
        app_overlay_push_polygon(app, hx, hy, hull, color, line_width);
}

/** A size_x x size_z block of tiles from its SW corner (a spawn's footprint,
 *  a move destination). */
static void
app_overlay_editor_block(
    struct App* app,
    int scene_x,
    int scene_z,
    int size_x,
    int size_z,
    int level,
    uint32_t color,
    int trans)
{
    int x0[EDITOR_BRUSH_RADIUS_MAX * 2 + 1];
    int x1[EDITOR_BRUSH_RADIUS_MAX * 2 + 1];

    if( size_z > EDITOR_BRUSH_RADIUS_MAX * 2 + 1 )
        size_z = EDITOR_BRUSH_RADIUS_MAX * 2 + 1;
    for( int i = 0; i < size_z; i++ )
    {
        x0[i] = scene_x;
        x1[i] = scene_x + size_x - 1;
    }
    app_overlay_editor_rows_hull(
        app, scene_z, size_z, x0, x1, level, color, trans, APP_OVERLAY_SEGMENT_WIDTH);
}

/**
 * The Height brush's grid: a FLAT plane at the brush's target height (the
 * hovered ground's while none is set) over the tiles the footprint covers --
 * every tile edge as a line at that one height, the plane washed at the
 * Terrain panel's fill, and a post from the ground at the centre up (or
 * down) to it, so the gap between the ground and where the brush will take
 * it reads at a glance. `row_x0/row_x1` are the footprint's rows (z0 + i),
 * -1 for an empty row, exactly as the rim was drawn.
 */
static void
app_overlay_build_height_grid(
    struct App* app,
    struct EditorUi const* ui,
    struct MapEditorHover const* hover,
    int z0,
    int rows,
    const int* row_x0,
    const int* row_x1)
{
    int px[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int py[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int hx[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int hy[TORIDRAW_CONVEX_HULL_MAX_POINTS];
    int const cx = hover->scene_x * 128 + 64;
    int const cz = hover->scene_z * 128 + 64;
    int const ground = app_world_height(app, cx, cz, hover->level);
    int const y = ui->tools.height_valid ? ui->tools.height_target : ground;
    int x_min = -1;
    int x_max = -1;
    int n = 0;

    for( int i = 0; i < rows; i++ )
    {
        if( row_x0[i] < 0 )
            continue;
        if( x_min < 0 || row_x0[i] < x_min )
            x_min = row_x0[i];
        if( row_x1[i] > x_max )
            x_max = row_x1[i];
        /* The plane's hull: each row's outer corners, all at one height. */
        for( int e = 0; e < 2; e++ )
            for( int dz = 0; dz < 2; dz++ )
                if( n < TORIDRAW_CONVEX_HULL_MAX_POINTS
                    && app_world_project_at(app, (e ? row_x1[i] + 1 : row_x0[i]) * 128, (z0 + i + dz) * 128, y,
                        &px[n], &py[n]) )
                    n++;
    }
    if( x_min < 0 )
        return;
    if( n > 0 && ui->tools.height_grid_opacity > 0 )
    {
        int const hull = ToriDraw_ConvexHull(px, py, n, hx, hy);
        app_overlay_push_polygon_filled(
            app, hx, hy, hull, APP_EDITOR_HEIGHT_GRID_COLOR, 255 - ui->tools.height_grid_opacity * 255 / 100);
    }
    /* Lines along z = const: the boundary under row i spans both rows it
     * separates. */
    for( int i = 0; i <= rows; i++ )
    {
        int a = -1;
        int b = -1;
        int sx0;
        int sy0;
        int sx1;
        int sy1;
        for( int r = i - 1; r <= i; r++ )
        {
            if( r < 0 || r >= rows || row_x0[r] < 0 )
                continue;
            if( a < 0 || row_x0[r] < a )
                a = row_x0[r];
            if( row_x1[r] + 1 > b )
                b = row_x1[r] + 1;
        }
        if( a >= 0 && app_world_project_at(app, a * 128, (z0 + i) * 128, y, &sx0, &sy0)
            && app_world_project_at(app, b * 128, (z0 + i) * 128, y, &sx1, &sy1) )
            app_overlay_push_segment(app, sx0, sy0, sx1, sy1, APP_EDITOR_HEIGHT_GRID_COLOR, 1);
    }
    /* Lines along x = const: the column of tiles either side of it. */
    for( int x = x_min; x <= x_max + 1; x++ )
    {
        int first = -1;
        int last = -1;
        int sx0;
        int sy0;
        int sx1;
        int sy1;
        for( int i = 0; i < rows; i++ )
        {
            if( row_x0[i] < 0 || row_x0[i] > x || row_x1[i] + 1 < x )
                continue;
            if( first < 0 )
                first = i;
            last = i;
        }
        if( first >= 0 && app_world_project_at(app, x * 128, (z0 + first) * 128, y, &sx0, &sy0)
            && app_world_project_at(app, x * 128, (z0 + last + 1) * 128, y, &sx1, &sy1) )
            app_overlay_push_segment(app, sx0, sy0, sx1, sy1, APP_EDITOR_HEIGHT_GRID_COLOR, 1);
    }
    /* The post: the hovered ground to the plane, while they differ. */
    if( y != ground )
    {
        int sx0;
        int sy0;
        int sx1;
        int sy1;
        if( app_world_project_at(app, cx, cz, ground, &sx0, &sy0) && app_world_project_at(app, cx, cz, y, &sx1, &sy1) )
            app_overlay_push_segment(app, sx0, sy0, sx1, sy1, APP_EDITOR_HEIGHT_GRID_COLOR, APP_OVERLAY_SEGMENT_WIDTH);
    }
}

/**
 * The tiles the next brush application touches, around the hovered tile on
 * the edit level -- the same list the stroke walks
 * (Editor_Terrain_BrushFootprint, Editor_BrushWeight), so the preview and
 * the edit cannot disagree. The falloff is the wash's strength: the centre
 * strongest, the rim faintest; flat, flatten and the paint brushes alike.
 * A tile whose square is not open is left out: the stroke skips it too.
 * During a drag it follows the pointer like the stroke does.
 */
static void
app_overlay_build_brush_footprint(struct App* app)
{
    static struct Editor_BrushTile tiles[EDITOR_BRUSH_TILES_MAX];
    struct EditorUi* ui = app_map_editor_of(app)->editor_panel.ui;
    struct MapEditorHover const* hover = &app_map_editor_of(app)->map_ghost.hover;
    int row_x0[EDITOR_BRUSH_RADIUS_MAX * 2 + 1];
    int row_x1[EDITOR_BRUSH_RADIUS_MAX * 2 + 1];
    int count;
    int falloff;
    int radius;

    if( !ui || !hover->valid || !app->world || !App_MapEditorOpen(app) || !Editor_ToolIsBrush(ui->tools.tool) )
        return;
    radius = ui->tools.brush.radius;
    count = Editor_Terrain_BrushFootprint(&ui->tools.brush, tiles, EDITOR_BRUSH_TILES_MAX);
    falloff = Editor_Terrain_ToolUsesFalloff((int)ui->tools.tool)
              && ui->tools.brush.falloff != EDITOR_BRUSH_FALLOFF_FLAT;
    for( int i = 0; i < 2 * radius + 1; i++ )
        row_x0[i] = row_x1[i] = -1;

    for( int i = 0; i < count; i++ )
    {
        int const sx = hover->scene_x + tiles[i].dx;
        int const sz = hover->scene_z + tiles[i].dz;
        int const wx = app->world->_base_tile_x + sx;
        int const wz = app->world->_base_tile_z + sz;
        struct Editor_Square* square;
        double const weight = falloff ? tiles[i].weight : 1.0;
        int const row = tiles[i].dz + radius;

        if( sx < 0 || sz < 0 || sx >= app->world->_scene_size || sz >= app->world->_scene_size )
            continue;
        square = Editor_DocFindSquare(&app_map_editor_of(app)->session->doc, wx / EDITOR_SQUARE_X, wz / EDITOR_SQUARE_Z);
        if( !square || !square->loaded )
            continue;
        if( row_x0[row] < 0 || sx < row_x0[row] )
            row_x0[row] = sx;
        if( row_x1[row] < 0 || sx > row_x1[row] )
            row_x1[row] = sx;
        if( count <= APP_EDITOR_BRUSH_TILE_FILLS )
            /* 0 opaque .. 255 clear: the centre at 95, a weight-0.1 rim
             * near 230. */
            app_overlay_editor_tile(app, sx, sz, hover->level, APP_EDITOR_BRUSH_COLOR,
                245 - (int)(weight * 150.0), count <= APP_EDITOR_BRUSH_TILE_EDGES && tiles[i].dx == 0 && tiles[i].dz == 0
                                                ? APP_OVERLAY_SEGMENT_WIDTH
                                                : count <= APP_EDITOR_BRUSH_TILE_EDGES ? 1 : 0);
    }
    if( count > APP_EDITOR_BRUSH_TILE_FILLS )
    {
        /* Nested discs, each a light wash: where they overlap -- the centre
         * -- reads strongest. One band for an even brush. */
        static const double k_bands[4] = { 0.0, 0.25, 0.5, 0.75 };
        int const bands = falloff ? 4 : 1;
        for( int b = 0; b < bands; b++ )
        {
            int bx0[EDITOR_BRUSH_RADIUS_MAX * 2 + 1];
            int bx1[EDITOR_BRUSH_RADIUS_MAX * 2 + 1];
            for( int i = 0; i < 2 * radius + 1; i++ )
                bx0[i] = bx1[i] = -1;
            for( int i = 0; i < count; i++ )
            {
                int const sx = hover->scene_x + tiles[i].dx;
                int const row = tiles[i].dz + radius;
                if( tiles[i].weight <= k_bands[b] || row_x0[row] < 0 || sx < row_x0[row] || sx > row_x1[row] )
                    continue;
                if( bx0[row] < 0 || sx < bx0[row] )
                    bx0[row] = sx;
                if( bx1[row] < 0 || sx > bx1[row] )
                    bx1[row] = sx;
            }
            app_overlay_editor_rows_hull(app, hover->scene_z - radius, 2 * radius + 1, bx0, bx1, hover->level,
                APP_EDITOR_BRUSH_COLOR, falloff ? 215 : 160, 0);
        }
    }
    /* The rim: one outline round everything the stroke will touch. */
    app_overlay_editor_rows_hull(app, hover->scene_z - radius, 2 * radius + 1, row_x0, row_x1, hover->level,
        APP_EDITOR_BRUSH_COLOR, -1, APP_OVERLAY_SEGMENT_WIDTH);
    if( ui->tools.tool == EDITOR_TOOL_HEIGHT && ui->tools.height_grid )
        app_overlay_build_height_grid(app, ui, hover, hover->scene_z - radius, 2 * radius + 1, row_x0, row_x1);

    /* A headless shot (TORIRS_EDITOR_HOVER) says once what it drew, so a
     * photograph with no footprint in it is explained by its log. */
    {
        static int reported = -1;
        int drawn = 0;
        int sx = -1;
        int sy = -1;
        if( reported < 0 )
            reported = getenv("TORIRS_EDITOR_HOVER") ? 0 : 1;
        for( int i = 0; i < 2 * radius + 1; i++ )
            drawn += row_x0[i] >= 0 ? row_x1[i] - row_x0[i] + 1 : 0;
        if( !reported )
        {
            reported = 1;
            (void)app_world_project_at(app, hover->scene_x * 128 + 64, hover->scene_z * 128 + 64,
                app_world_height(app, hover->scene_x * 128 + 64, hover->scene_z * 128 + 64, hover->level), &sx, &sy);
            TORIRS_REPORT("editor: brush footprint %d of %d tiles at scene %d,%d level %d (screen %d,%d)\n", drawn,
                count, hover->scene_x, hover->scene_z, hover->level, sx, sy);
        }
    }
}

/**
 * The spawn ghost's footprint (the npc's size x size tiles, an obj's one),
 * and, while the Move tool aims a multi-selection, where every other
 * selected loc would land -- the primary's own ghost and footprint are the
 * loc ghost's. Nothing here is in the document yet.
 */
static void
app_overlay_editor_ground_segment(
    struct App* app,
    int fx0,
    int fz0,
    int fx1,
    int fz1,
    int level,
    uint32_t color,
    int width);

/** A patrol leg as a ground line between two tile centres, one piece per
 *  tile so it follows the terrain. */
static void
app_overlay_editor_route_leg(
    struct App* app,
    int sx0,
    int sz0,
    int sx1,
    int sz1,
    int level,
    uint32_t color,
    int width)
{
    int const dx = sx1 - sx0;
    int const dz = sz1 - sz0;
    int const steps = (dx < 0 ? -dx : dx) > (dz < 0 ? -dz : dz) ? (dx < 0 ? -dx : dx) : (dz < 0 ? -dz : dz);
    int const fx0 = sx0 * 128 + 64;
    int const fz0 = sz0 * 128 + 64;
    int const fx1 = sx1 * 128 + 64;
    int const fz1 = sz1 * 128 + 64;

    if( steps <= 0 )
        return;
    for( int k = 0; k < steps; k++ )
    {
        int const ax = fx0 + (fx1 - fx0) * k / steps;
        int const az = fz0 + (fz1 - fz0) * k / steps;
        int const bx = fx0 + (fx1 - fx0) * (k + 1) / steps;
        int const bz = fz0 + (fz1 - fz0) * (k + 1) / steps;
        app_overlay_editor_ground_segment(app, ax, az, bx, bz, level, color, width);
    }
}

/** A waypoint's number above its tile. */
static void
app_overlay_editor_route_number(
    struct App* app,
    int sx,
    int sz,
    int level,
    int index,
    uint32_t color)
{
    int const font_id = app_minimenu_font_scene_id(app);
    int const fx = sx * 128 + 64;
    int const fz = sz * 128 + 64;
    int px;
    int py;
    struct UITreeEntityOverlay text;

    if( font_id < 0 || !app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &px, &py) )
        return;
    memset(&text, 0, sizeof(text));
    text.kind = UITREE_ENTITY_OVERLAY_TEXT;
    text.font_id = font_id;
    text.x = px + 1;
    text.y = py - 6 + 1;
    text.color = 0xFF000000u;
    snprintf(text.text, sizeof(text.text), "%d", index);
    app_overlay_push(app, &text);
    text.x -= 1;
    text.y -= 1;
    text.color = color;
    app_overlay_push(app, &text);
}

static void
app_overlay_build_editor_ghosts(struct App* app)
{
    struct Editor_Panel const* panel = &app_map_editor_of(app)->editor_panel;
    struct MapEditorSpawnGhost const* spawn = &app_map_editor_of(app)->map_ghost.spawn;
    struct MapEditorHover const* hover = &app_map_editor_of(app)->map_ghost.hover;

    if( !app->world )
        return;
    /* Place player: the hovered tile, filled and outlined thicker, so it
     * reads as a standing spot rather than a brush. */
    if( panel->ui && hover->valid && panel->ui->tools.tool == EDITOR_TOOL_PLACE_PLAYER )
    {
        app_overlay_editor_block(app, hover->scene_x, hover->scene_z, 1, 1, hover->level, APP_EDITOR_PLAYER_COLOR,
            APP_OUTLINE_FILL_TRANS);
        app_overlay_editor_tile(app, hover->scene_x, hover->scene_z, hover->level, APP_EDITOR_PLAYER_COLOR, -1,
            APP_OVERLAY_SEGMENT_WIDTH + 1);
    }
    if( spawn->active && spawn->entity >= 0 && spawn->load_seq == app->world->load_seq )
    {
        if( spawn->spec.kind == MAP_EDITOR_SPAWN_NPC )
        {
            struct WorldEntity_NPC* npc = World_EntityPoolGet(&app->world->entities.npc, spawn->entity);
            if( npc && npc->element_id >= 0 )
                app_overlay_outline_element_model(app, npc->element_id, APP_EDITOR_GHOST_COLOR);
        }
        app_overlay_editor_block(app, spawn->spec.scene_x, spawn->spec.scene_z, spawn->size, spawn->size,
            spawn->spec.level, APP_EDITOR_GHOST_COLOR, APP_OUTLINE_FILL_TRANS);
    }
    /* The spawn preview: the active level's tile markers, and the selected
     * spawns picked out on any level. */
    {
        struct MapEditorSpawnPreview const* preview = app_map_editor_spawn_preview(app);
        struct Editor_SpawnRow selected[64];
        int const markers = Editor_Spawns_PreviewMarkers(panel->ui);
        int const marker_level = Editor_PanelEditLevel(panel, app);
        int picked = Editor_Spawns_SelectionCount(panel->ui) > 0 ? Editor_Spawns_Selection(panel->ui, selected, 64) : 0;

        if( picked > 64 )
            picked = 64;
        for( int i = 0; i < preview->count; i++ )
        {
            struct MapEditorSpawnPreviewItem const* item = &preview->items[i];
            struct Editor_SpawnRow const* row = &item->want.row;
            int const x = row->abs_x - app->world->_base_tile_x;
            int const z = row->abs_z - app->world->_base_tile_z;
            int chosen = 0;

            if( x < 0 || z < 0 || x >= app->world->_scene_size || z >= app->world->_scene_size )
                continue;
            for( int s = 0; s < picked && !chosen; s++ )
                chosen = selected[s].is_obj == row->is_obj && selected[s].abs_x == row->abs_x
                         && selected[s].abs_z == row->abs_z && selected[s].level == row->level
                         && strcmp(selected[s].name, row->name) == 0;
            if( chosen )
            {
                if( item->element_id >= 0 )
                    app_overlay_outline_element_model(app, item->element_id, APP_OUTLINE_COLOR_EDITOR_SELECT);
                app_overlay_editor_block(app, x, z, item->size, item->size, row->level, APP_OUTLINE_COLOR_EDITOR_SELECT,
                    APP_OUTLINE_FILL_TRANS);
            }
            else if( markers && row->level == marker_level )
                app_overlay_editor_block(app, x, z, item->size, item->size, row->level,
                    item->want.suppressed ? APP_EDITOR_SPAWN_SUPPRESSED_COLOR
                    : item->want.edited   ? APP_EDITOR_SPAWN_EDITED_COLOR
                    : item->want.scripted ? APP_EDITOR_SPAWN_SCRIPTED_COLOR
                                          : APP_EDITOR_SPAWN_GENERATED_COLOR,
                    -1);
        }
    }
    /* The active player, in the Place player colour. */
    {
        int scene_x;
        int scene_z;
        int level;
        int element_id;
        int selected;
        if( app_map_editor_player_preview_view(app, &scene_x, &scene_z, &level, &element_id, &selected) )
        {
            if( selected )
                app_overlay_outline_element_model(app, element_id, APP_OUTLINE_COLOR_EDITOR_SELECT);
            if( selected || (Editor_Spawns_PreviewMarkers(panel->ui) && level == Editor_PanelEditLevel(panel, app)) )
                app_overlay_editor_block(app, scene_x, scene_z, 1, 1, level,
                    selected ? APP_OUTLINE_COLOR_EDITOR_SELECT : APP_EDITOR_PLAYER_COLOR, selected ? APP_OUTLINE_FILL_TRANS : -1);
        }
    }
    /* The wander preview: every selected npc spawn's wanderrange square and
     * maxrange leash, the spawn ghost's, a pending spawn move's destination.
     * Absolute tiles from the Spawns panel, drawn in scene tiles; a rectangle's
     * hull is its first and last rows' corners, so only those rows are set. */
    if( panel->ui )
    {
        static struct MapEditorWanderRect rects[MAP_EDITOR_WANDER_RECTS_MAX];
        static int row_x0[2 * MAP_EDITOR_WANDER_RANGE_MAX + 2];
        static int row_x1[2 * MAP_EDITOR_WANDER_RANGE_MAX + 2];
        int const bx = app->world->_base_tile_x;
        int const bz = app->world->_base_tile_z;
        int const ghost_npc = spawn->active && spawn->spec.kind == MAP_EDITOR_SPAWN_NPC ? spawn->spec.id : -1;
        /* Two passes over one drawing: the Spawns panel's preview, then the
         * route the NPC editor has open (over it). While the editor draws
         * its route -- each leg along the tiles the walk steps on -- the
         * selection's straight-leg copy of a route is left out: two lines
         * for one route read as two routes. */
        int const route_n = Builder_RouteWorldRects(panel->ui, rects, MAP_EDITOR_WANDER_RECTS_MAX);

        for( int pass = 0; pass < 2; pass++ )
        {
        int const n = pass == 0 ? Editor_Spawns_WanderRects(panel->ui, hover->valid, hover->scene_x + bx,
                                      hover->scene_z + bz, hover->level, ghost_npc, rects, MAP_EDITOR_WANDER_RECTS_MAX)
                                : Builder_RouteWorldRects(panel->ui, rects, MAP_EDITOR_WANDER_RECTS_MAX);

        for( int i = 0; i < n; i++ )
        {
            const struct MapEditorWanderRect* r = &rects[i];
            int const x0 = r->x0 - bx < 0 ? 0 : r->x0 - bx;
            int const z0 = r->z0 - bz < 0 ? 0 : r->z0 - bz;
            int const x1 = r->x1 - bx;
            int rows = r->z1 - bz - z0 + 1;

            if( pass == 0 && route_n > 0
                && (r->kind == MAP_EDITOR_WANDER_LEG || r->kind == MAP_EDITOR_WANDER_WAYPOINT) )
                continue;
            if( r->kind == MAP_EDITOR_WANDER_LEG )
            {
                /* A route leg: the walked line, amber; the closing leg dim;
                 * a teleport (another level, no path) red; one that is not
                 * in the document yet pale. */
                uint32_t const color = (r->flags & (MAP_EDITOR_WANDER_FLAG_TELEPORT | MAP_EDITOR_WANDER_FLAG_UNREACHABLE))
                                           ? APP_EDITOR_ROUTE_TELEPORT_COLOR
                                       : (r->flags & MAP_EDITOR_WANDER_FLAG_PREVIEW) ? APP_EDITOR_ROUTE_PREVIEW_COLOR
                                       : (r->flags & MAP_EDITOR_WANDER_FLAG_CLOSING) ? APP_EDITOR_ROUTE_CLOSING_COLOR
                                                                                     : APP_EDITOR_ROUTE_COLOR;
                app_overlay_editor_route_leg(app, r->x0 - bx, r->z0 - bz, r->x1 - bx, r->z1 - bz, r->level, color,
                    APP_OVERLAY_SEGMENT_WIDTH + 1);
                continue;
            }
            if( r->kind == MAP_EDITOR_WANDER_WAYPOINT )
            {
                int const extent = app->world->_scene_size;
                int const sx = r->x0 - bx;
                int const sz = r->z0 - bz;
                if( sx < 0 || sz < 0 || sx >= extent || sz >= extent )
                    continue;
                if( r->flags & MAP_EDITOR_WANDER_FLAG_PREVIEW )
                {
                    /* Not laid yet: an outline, no wash. */
                    app_overlay_editor_tile(app, sx, sz, r->level, APP_EDITOR_ROUTE_PREVIEW_COLOR, -1,
                        APP_OVERLAY_SEGMENT_WIDTH + 1);
                    app_overlay_editor_route_number(app, sx, sz, r->level, r->index, APP_EDITOR_ROUTE_PREVIEW_COLOR);
                }
                else if( r->flags & MAP_EDITOR_WANDER_FLAG_SELECTED )
                {
                    app_overlay_editor_tile(app, sx, sz, r->level, APP_OUTLINE_COLOR_EDITOR_SELECT, APP_OUTLINE_FILL_TRANS,
                        APP_OVERLAY_SEGMENT_WIDTH + 2);
                    app_overlay_editor_route_number(app, sx, sz, r->level, r->index, APP_OUTLINE_COLOR_EDITOR_SELECT);
                }
                else
                {
                    app_overlay_editor_tile(app, sx, sz, r->level, APP_EDITOR_ROUTE_COLOR, APP_OUTLINE_FILL_TRANS,
                        APP_OVERLAY_SEGMENT_WIDTH);
                    app_overlay_editor_route_number(app, sx, sz, r->level, r->index, APP_EDITOR_ROUTE_COLOR);
                }
                continue;
            }
            if( r->kind == MAP_EDITOR_WANDER_STALL || r->kind == MAP_EDITOR_WANDER_WALKER )
            {
                /* Where a leg stops dead (red, thick), and Play's walker. */
                int const extent = app->world->_scene_size;
                uint32_t const color = r->kind == MAP_EDITOR_WANDER_STALL
                                               || (r->flags & MAP_EDITOR_WANDER_FLAG_UNREACHABLE)
                                           ? APP_EDITOR_ROUTE_TELEPORT_COLOR
                                           : APP_EDITOR_ROUTE_WALKER_COLOR;
                int const fill = r->kind == MAP_EDITOR_WANDER_WALKER ? APP_EDITOR_ROUTE_WALKER_FILL
                                                                     : APP_OUTLINE_FILL_TRANS;
                for( int tz = r->z0; tz <= r->z1; tz++ )
                    for( int tx = r->x0; tx <= r->x1; tx++ )
                    {
                        int const sx = tx - bx;
                        int const sz = tz - bz;
                        if( sx < 0 || sz < 0 || sx >= extent || sz >= extent )
                            continue;
                        app_overlay_editor_tile(app, sx, sz, r->level, color, fill, APP_OVERLAY_SEGMENT_WIDTH + 2);
                    }
                continue;
            }
            if( x1 < x0 || rows <= 0 )
                continue;
            if( rows > (int)(sizeof(row_x0) / sizeof(row_x0[0])) )
                rows = (int)(sizeof(row_x0) / sizeof(row_x0[0]));
            for( int k = 0; k < rows; k++ )
                row_x0[k] = row_x1[k] = -1;
            row_x0[0] = row_x0[rows - 1] = x0;
            row_x1[0] = row_x1[rows - 1] = x1;
            if( r->kind == MAP_EDITOR_WANDER_PIN )
                app_overlay_editor_rows_hull(app, z0, rows, row_x0, row_x1, r->level, APP_EDITOR_PIN_COLOR,
                    APP_OUTLINE_FILL_TRANS, APP_OVERLAY_SEGMENT_WIDTH + 1);
            else if( r->kind == MAP_EDITOR_WANDER_FOOTPRINT )
                app_overlay_editor_rows_hull(app, z0, rows, row_x0, row_x1, r->level, APP_EDITOR_GHOST_COLOR,
                    APP_OUTLINE_FILL_TRANS, APP_OVERLAY_SEGMENT_WIDTH);
            else if( r->kind == MAP_EDITOR_WANDER_LEASH )
                app_overlay_editor_rows_hull(app, z0, rows, row_x0, row_x1, r->level, APP_EDITOR_LEASH_COLOR, -1,
                    APP_OVERLAY_SEGMENT_WIDTH);
            else
                app_overlay_editor_rows_hull(app, z0, rows, row_x0, row_x1, r->level, APP_EDITOR_WANDER_COLOR,
                    APP_OUTLINE_FILL_TRANS, APP_OVERLAY_SEGMENT_WIDTH);
        }
        }
    }
    /* The encounter builder's rings (Editor_Encounter_Rings, workbench 6.7):
     * each set's wander squares washed and its hunt squares outlined in the
     * set's colour, the shown set's brighter; drawn as the wander preview is. */
    if( panel->ui )
    {
        static struct Editor_EncounterRing rings[EDITOR_ENCOUNTER_RINGS_MAX];
        static int row_x0[2 * MAP_EDITOR_WANDER_RANGE_MAX + 2];
        static int row_x1[2 * MAP_EDITOR_WANDER_RANGE_MAX + 2];
        int const bx = app->world->_base_tile_x;
        int const bz = app->world->_base_tile_z;
        int const n = Editor_Encounter_Rings(panel->ui, rings, EDITOR_ENCOUNTER_RINGS_MAX);

        for( int i = 0; i < n; i++ )
        {
            const struct Editor_EncounterRing* r = &rings[i];
            uint32_t const color = 0xFF000000u | (r->current ? r->rgb : ((r->rgb >> 1) & 0x7F7F7Fu) + 0x404040u);
            int const x0 = r->x0 - bx < 0 ? 0 : r->x0 - bx;
            int const z0 = r->z0 - bz < 0 ? 0 : r->z0 - bz;
            int const x1 = r->x1 - bx;
            int rows = r->z1 - bz - z0 + 1;

            if( x1 < x0 || rows <= 0 )
                continue;
            if( rows > (int)(sizeof(row_x0) / sizeof(row_x0[0])) )
                rows = (int)(sizeof(row_x0) / sizeof(row_x0[0]));
            for( int k = 0; k < rows; k++ )
                row_x0[k] = row_x1[k] = -1;
            row_x0[0] = row_x0[rows - 1] = x0;
            row_x1[0] = row_x1[rows - 1] = x1;
            app_overlay_editor_rows_hull(app, z0, rows, row_x0, row_x1, r->level, color,
                r->hunt ? -1 : APP_OUTLINE_FILL_TRANS, APP_OVERLAY_SEGMENT_WIDTH + (r->hunt && r->current ? 1 : 0));
        }
    }
    if( panel->ui && hover->valid && panel->ui->tools.tool == EDITOR_TOOL_LOC_MOVE
        && panel->sel_kind == EDITOR_SELECTION_LOC && panel->ui->tools.loc_count > 1 )
    {
        const struct Editor_LocRef* first = &panel->ui->tools.locs[0];
        int const dx = hover->scene_x - (first->map_x * 64 + first->x - app->world->_base_tile_x);
        int const dz = hover->scene_z - (first->map_z * 64 + first->z - app->world->_base_tile_z);

        if( dx == 0 && dz == 0 )
            return;
        for( int i = 1; i < panel->ui->tools.loc_count; i++ )
        {
            const struct Editor_LocRef* ref = &panel->ui->tools.locs[i];
            int const sx = ref->map_x * 64 + ref->x - app->world->_base_tile_x;
            int const sz = ref->map_z * 64 + ref->z - app->world->_base_tile_z;
            int const idx = World_SceneryFindAt(app->world, sx, sz, ref->level, ref->shape);
            struct WorldEntity_Scenery* other =
                idx >= 0 ? World_EntityPoolGet(&app->world->entities.scenery, idx) : NULL;
            int const size_x = other && other->draw_size_x > 0 ? other->draw_size_x : 1;
            int const size_z = other && other->draw_size_z > 0 ? other->draw_size_z : 1;
            app_overlay_editor_block(
                app, sx + dx, sz + dz, size_x, size_z, ref->level, APP_EDITOR_GHOST_COLOR, APP_OUTLINE_FILL_TRANS);
        }
    }
}

/* A run tile the release would not fill (its square closed, its key another
 * loc's): drawn in the footprint red. */
#define APP_EDITOR_REFUSED_COLOR APP_OUTLINE_COLOR_FOOTPRINT
/* A run's wall line, thick enough to read as the wall it will be. */
#define APP_EDITOR_RUN_LINE_WIDTH (APP_OVERLAY_SEGMENT_WIDTH + 1)
/* A corner post's half-width, fine units (a tile is 128). */
#define APP_EDITOR_RUN_POST_HALF 20

/** A segment between two fine points on the ground of `level`. */
static void
app_overlay_editor_ground_segment(
    struct App* app,
    int fx0,
    int fz0,
    int fx1,
    int fz1,
    int level,
    uint32_t color,
    int width)
{
    int sx0;
    int sy0;
    int sx1;
    int sy1;

    if( !app_world_project_at(app, fx0, fz0, app_world_height(app, fx0, fz0, level), &sx0, &sy0) )
        return;
    if( !app_world_project_at(app, fx1, fz1, app_world_height(app, fx1, fz1, level), &sx1, &sy1) )
        return;
    app_overlay_push_segment(app, sx0, sy0, sx1, sy1, color, width);
}

/** A wall edge of scene tile (sx, sz): 0 west, 1 north, 2 east, 3 south. */
static void
app_overlay_editor_wall_edge(
    struct App* app,
    int sx,
    int sz,
    int edge,
    int level,
    uint32_t color)
{
    /* Each edge's two corners, in tile units from the SW corner. */
    static const int k_edge[4][4] = { { 0, 0, 0, 1 }, { 0, 1, 1, 1 }, { 1, 0, 1, 1 }, { 0, 0, 1, 0 } };
    int const* e = k_edge[edge & 3];

    app_overlay_editor_ground_segment(app, (sx + e[0]) * 128, (sz + e[1]) * 128, (sx + e[2]) * 128,
        (sz + e[3]) * 128, level, color, APP_EDITOR_RUN_LINE_WIDTH);
}

/**
 * The Place run in progress (Editor_Panel::run): every footprint of the plan
 * at the pose the release will place -- a wall run's straight pieces as the
 * edge they stand on, its L as both edges, its corner post as a square on
 * the corner; any other run's pose as the loc's footprint block -- and a
 * tile the release would not fill in red. The same plan the release commits
 * (edp_run_end re-plans it against the document), so they cannot disagree.
 */
/* The Path drag's plan (Editor_PanelPathPreview): the tiles the release will
 * pave, edge-shaped ones stronger so the edge the planner chose reads. At
 * most this many washes; a longer path shows its edge tiles first. */
#define APP_EDITOR_PATH_PREVIEW_TILES 240

static void
app_overlay_build_editor_path(struct App* app)
{
    enum
    {
        PATH_TILES = EDITOR_PATH_SPAN_MAX * 8
    };
    /* Made on the first Path drag and kept (redrawn every frame of a drag):
     * not a ~40 KB static a process that never paves carries. */
    static struct Editor_PathTile* tiles;
    struct Editor_Panel const* panel = &app_map_editor_of(app)->editor_panel;
    int count;
    int drawn = 0;

    if( !app->world || !panel->path.active )
        return;
    if( !tiles )
    {
        tiles = ToriMem_Alloc(ToriMem_Editor(), PATH_TILES * sizeof(*tiles));
        assert(tiles);
    }
    count = Editor_PanelPathPreview(panel, tiles, PATH_TILES);
    for( int pass = 0; pass < 2; pass++ )
        for( int i = 0; i < count && drawn < APP_EDITOR_PATH_PREVIEW_TILES; i++ )
        {
            int const edge = tiles[i].shape != 0;
            int const sx = tiles[i].world_x - app->world->_base_tile_x;
            int const sz = tiles[i].world_z - app->world->_base_tile_z;
            /* Edges first, then the whole tiles while the budget lasts. */
            if( edge != (pass == 0) )
                continue;
            if( sx < 0 || sz < 0 || sx >= app->world->_scene_size || sz >= app->world->_scene_size )
                continue;
            app_overlay_editor_tile(app, sx, sz, panel->path.level, APP_EDITOR_BRUSH_COLOR, edge ? 150 : 200, 0);
            drawn++;
        }
}

/* The void grid: lines this many tiles apart, bent to the height field in
 * runs of APP_EDITOR_VOID_GRID_RUN tiles (at most ~290 segments a square). */
#define APP_EDITOR_VOID_GRID_TILES 8
#define APP_EDITOR_VOID_GRID_RUN 4
#define APP_EDITOR_VOID_GRID_COLOR 0xFF55606Au
#define APP_EDITOR_VOID_GRID_EDGE_COLOR 0xFFA0B4C4u

/** Whether square-local tile (x, z) of level 0 has no floor; a line on the
 *  square's far edge asks about the last tile. */
static int
app_overlay_void_tile(
    struct Editor_Square const* square,
    int x,
    int z)
{
    struct Editor_Tile const* tile = &square->tiles[Editor_TileIndex(
        x < EDITOR_SQUARE_X ? x : EDITOR_SQUARE_X - 1, z < EDITOR_SQUARE_Z ? z : EDITOR_SQUARE_Z - 1, 0)];

    return !tile->has_overlay && !tile->underlay_id;
}

/**
 * One line of the void grid along an axis of `square`: `across` tiles in on
 * the other axis, `along_x` for a line running in x. Interior lines are drawn
 * only over tiles with no floor; the square's edge always.
 */
static void
app_overlay_void_grid_line(
    struct App* app,
    struct Editor_Square const* square,
    int across,
    int along_x)
{
    int const base_x = square->map_x * EDITOR_SQUARE_X - app->world->_base_tile_x;
    int const base_z = square->map_z * EDITOR_SQUARE_Z - app->world->_base_tile_z;
    int const size = app->world->_scene_size;
    int const edge = across == 0 || across == EDITOR_SQUARE_X;

    for( int a = 0; a < EDITOR_SQUARE_X; a += APP_EDITOR_VOID_GRID_RUN )
    {
        int const x0 = along_x ? a : across;
        int const z0 = along_x ? across : a;
        int const x1 = along_x ? a + APP_EDITOR_VOID_GRID_RUN : across;
        int const z1 = along_x ? across : a + APP_EDITOR_VOID_GRID_RUN;

        if( base_x + x0 < 0 || base_z + z0 < 0 || base_x + x1 >= size || base_z + z1 >= size )
            continue;
        if( !edge && !app_overlay_void_tile(square, x0, z0) )
            continue;
        app_overlay_editor_ground_segment(app, (base_x + x0) * 128, (base_z + z0) * 128, (base_x + x1) * 128,
            (base_z + z1) * 128, 0, edge ? APP_EDITOR_VOID_GRID_EDGE_COLOR : APP_EDITOR_VOID_GRID_COLOR,
            edge ? APP_OVERLAY_SEGMENT_WIDTH : 1);
    }
}

/**
 * A scratch square, or any square still blank, gets a grid where it has no
 * floor: without one an Empty square is a black view with no way to tell
 * where it is, and the tools act on it (app_map_editor_void_hover) at tiles
 * nothing shows. A placed square's void is left alone: it is the map's.
 */
static void
app_overlay_build_editor_void_grid(struct App* app)
{
    struct Editor_Doc const* doc;

    if( !app->world || !App_MapEditorOpen(app) )
        return;
    doc = &app_map_editor_of(app)->session->doc;
    for( int i = 0; i < doc->square_count; i++ )
    {
        struct Editor_Square const* square = &doc->squares[i];

        if( !square->loaded )
            continue;
        if( !Editor_DocStorageIsScratch(Editor_DocSquareStorage(doc, square)) && !Editor_SquareIsBlank(square) )
            continue;
        for( int across = 0; across <= EDITOR_SQUARE_X; across += APP_EDITOR_VOID_GRID_TILES )
        {
            app_overlay_void_grid_line(app, square, across, 1);
            app_overlay_void_grid_line(app, square, across, 0);
        }
    }
}

/* The tile grid (EditorUi::tile_grid, edp_tile_grid_shows): the tiles within
 * this many of the pointer's, one segment a tile edge so the lines bend with
 * the ground like the Height brush's footprint does (13 x 13 tiles is 364
 * segments, well inside OVERLAY_STAGE_WORLD_MAX); a line on a multiple of 8
 * is a zone's edge and drawn brighter. A square's border in runs of
 * APP_EDITOR_VOID_GRID_RUN tiles, 64 segments a square. */
#define APP_EDITOR_TILE_GRID_RADIUS 6
#define APP_EDITOR_TILE_GRID_COLOR 0xFF6C7A86u
#define APP_EDITOR_TILE_GRID_ZONE_COLOR 0xFFA0B4C4u
#define APP_EDITOR_TILE_GRID_BORDER_COLOR 0xFFE8F0F8u
#define APP_EDITOR_TILE_GRID_NORTH_COLOR 0xFFFFD060u

/** Whether the grid is drawn on `square`: its mode says so, and the square
 *  is in this window's world. The mirror keeps every square it ever opened,
 *  and one the world no longer shows can still fall inside the scene's box,
 *  where a border would stand on nothing. */
static int
app_overlay_tile_grid_on(
    struct App* app,
    struct EditorUi const* ui,
    struct Editor_Square const* square)
{
    if( !square->loaded || !edp_tile_grid_shows(ui, square->loc_count) )
        return 0;
    return app_world_has_square(app, square->map_x, square->map_z);
}

/** The open square holding scene tile (sx, sz) when the grid shows on it,
 *  else NULL. */
static struct Editor_Square const*
app_overlay_tile_grid_square(
    struct App* app,
    struct EditorUi const* ui,
    int sx,
    int sz)
{
    struct Editor_Square const* square;
    int const wx = app->world->_base_tile_x + sx;
    int const wz = app->world->_base_tile_z + sz;

    if( sx < 0 || sz < 0 || sx >= app->world->_scene_size || sz >= app->world->_scene_size || wx < 0 || wz < 0 )
        return NULL;
    square = Editor_DocFindSquare(&app_map_editor_of(app)->session->doc, wx / EDITOR_SQUARE_X, wz / EDITOR_SQUARE_Z);
    if( !square || !app_overlay_tile_grid_on(app, ui, square) )
        return NULL;
    return square;
}

/** A ground segment between two scene tile corners, the far ones pulled a
 *  fine unit inside the scene: the last tile's far corner is the scene's
 *  edge, where there is no height to read. */
static void
app_overlay_tile_grid_segment(
    struct App* app,
    int cx0,
    int cz0,
    int cx1,
    int cz1,
    int level,
    uint32_t color,
    int width)
{
    int const limit = app->world->_scene_size * 128 - 1;
    int fx0 = cx0 * 128;
    int fz0 = cz0 * 128;
    int fx1 = cx1 * 128;
    int fz1 = cz1 * 128;

    if( fx0 < 0 || fz0 < 0 || fx1 < 0 || fz1 < 0 || fx0 > limit + 1 || fz0 > limit + 1 || fx1 > limit + 1
        || fz1 > limit + 1 )
        return;
    if( fx0 > limit )
        fx0 = limit;
    if( fz0 > limit )
        fz0 = limit;
    if( fx1 > limit )
        fx1 = limit;
    if( fz1 > limit )
        fz1 = limit;
    app_overlay_editor_ground_segment(app, fx0, fz0, fx1, fz1, level, color, width);
}

/**
 * The tile grid and the open squares' borders (design: N1, 2026-11-09). A
 * new flat square is one green plane to the horizon; this is what says where
 * a tile is, where the square ends and which way north is:
 *
 *   the grid     every edge of the tiles within APP_EDITOR_TILE_GRID_RADIUS
 *                of the hovered tile -- of the tile the camera looks at
 *                while the pointer is off the world -- on the edit level,
 *                each edge at its own ground height (the Height brush's
 *                grid is the same lines on one flat plane); zone edges
 *                (every 8 tiles) brighter
 *   the border   each open square's four edges, and a chevron on its north
 *                edge pointing north
 *
 * Drawn for a square while edp_tile_grid_shows says so: by default one that
 * holds no loc yet.
 */
static void
app_overlay_build_editor_tile_grid(struct App* app)
{
    struct EditorUi const* ui = app_map_editor_of(app)->editor_panel.ui;
    struct MapEditorHover const* hover = &app_map_editor_of(app)->map_ghost.hover;
    struct Editor_Doc const* doc;
    int const r = APP_EDITOR_TILE_GRID_RADIUS;
    int centre_x;
    int centre_z;
    int level;
    int centred = 0;

    if( !ui || !app->world || !App_MapEditorOpen(app) || ui->tile_grid == EDITOR_TILE_GRID_OFF )
        return;
    doc = &app_map_editor_of(app)->session->doc;

    /* The borders, and north. */
    for( int i = 0; i < doc->square_count; i++ )
    {
        struct Editor_Square const* square = &doc->squares[i];
        int base_x;
        int base_z;

        if( !app_overlay_tile_grid_on(app, ui, square) )
            continue;
        base_x = square->map_x * EDITOR_SQUARE_X - app->world->_base_tile_x;
        base_z = square->map_z * EDITOR_SQUARE_Z - app->world->_base_tile_z;
        for( int a = 0; a < EDITOR_SQUARE_X; a += APP_EDITOR_VOID_GRID_RUN )
        {
            int const b = a + APP_EDITOR_VOID_GRID_RUN;
            app_overlay_tile_grid_segment(app, base_x + a, base_z, base_x + b, base_z, 0,
                APP_EDITOR_TILE_GRID_BORDER_COLOR, APP_OVERLAY_SEGMENT_WIDTH);
            app_overlay_tile_grid_segment(app, base_x + a, base_z + EDITOR_SQUARE_Z, base_x + b,
                base_z + EDITOR_SQUARE_Z, 0, APP_EDITOR_TILE_GRID_BORDER_COLOR, APP_OVERLAY_SEGMENT_WIDTH);
            app_overlay_tile_grid_segment(app, base_x, base_z + a, base_x, base_z + b, 0,
                APP_EDITOR_TILE_GRID_BORDER_COLOR, APP_OVERLAY_SEGMENT_WIDTH);
            app_overlay_tile_grid_segment(app, base_x + EDITOR_SQUARE_X, base_z + a, base_x + EDITOR_SQUARE_X,
                base_z + b, 0, APP_EDITOR_TILE_GRID_BORDER_COLOR, APP_OVERLAY_SEGMENT_WIDTH);
        }
        /* North is +z: an arrow standing on the middle of the north edge,
         * its head on the edge. */
        {
            int const mid = base_x + EDITOR_SQUARE_X / 2;
            int const top = base_z + EDITOR_SQUARE_Z;
            app_overlay_tile_grid_segment(app, mid, top - 6, mid, top, 0, APP_EDITOR_TILE_GRID_NORTH_COLOR,
                APP_OVERLAY_SEGMENT_WIDTH + 1);
            app_overlay_tile_grid_segment(app, mid - 2, top - 2, mid, top, 0, APP_EDITOR_TILE_GRID_NORTH_COLOR,
                APP_OVERLAY_SEGMENT_WIDTH + 1);
            app_overlay_tile_grid_segment(app, mid + 2, top - 2, mid, top, 0, APP_EDITOR_TILE_GRID_NORTH_COLOR,
                APP_OVERLAY_SEGMENT_WIDTH + 1);
        }
    }

    /* The grid's centre: the hovered tile, else the tile the camera looks
     * at (the pointer is over a panel). */
    if( hover->valid )
    {
        centre_x = hover->scene_x;
        centre_z = hover->scene_z;
        level = hover->level;
        centred = 1;
    }
    else
    {
        struct EditorViewCamera pose;
        level = ui->tools.edit_level < 0 ? 0 : ui->tools.edit_level;
        centre_x = 0;
        centre_z = 0;
        if( EditorView_AppWorldCamera(app, level, &pose) )
        {
            centre_x = pose.x / 128 - app->world->_base_tile_x;
            centre_z = pose.z / 128 - app->world->_base_tile_z;
            centred = 1;
        }
    }
    if( !centred || level < 0 || level >= EDITOR_SQUARE_LEVELS )
        return;

    /* Each tile's west and south edge, and the east / north edge of a tile
     * whose neighbour that way draws none: every edge once. */
    for( int dz = -r; dz <= r; dz++ )
        for( int dx = -r; dx <= r; dx++ )
        {
            int const sx = centre_x + dx;
            int const sz = centre_z + dz;
            int const wx = app->world->_base_tile_x + sx;
            int const wz = app->world->_base_tile_z + sz;

            if( !app_overlay_tile_grid_square(app, ui, sx, sz) )
                continue;
            app_overlay_tile_grid_segment(app, sx, sz, sx, sz + 1, level,
                wx % 8 == 0 ? APP_EDITOR_TILE_GRID_ZONE_COLOR : APP_EDITOR_TILE_GRID_COLOR, 1);
            app_overlay_tile_grid_segment(app, sx, sz, sx + 1, sz, level,
                wz % 8 == 0 ? APP_EDITOR_TILE_GRID_ZONE_COLOR : APP_EDITOR_TILE_GRID_COLOR, 1);
            if( dx == r || !app_overlay_tile_grid_square(app, ui, sx + 1, sz) )
                app_overlay_tile_grid_segment(app, sx + 1, sz, sx + 1, sz + 1, level,
                    (wx + 1) % 8 == 0 ? APP_EDITOR_TILE_GRID_ZONE_COLOR : APP_EDITOR_TILE_GRID_COLOR, 1);
            if( dz == r || !app_overlay_tile_grid_square(app, ui, sx, sz + 1) )
                app_overlay_tile_grid_segment(app, sx, sz + 1, sx + 1, sz + 1, level,
                    (wz + 1) % 8 == 0 ? APP_EDITOR_TILE_GRID_ZONE_COLOR : APP_EDITOR_TILE_GRID_COLOR, 1);
        }
}

/* The Region tools' preview (Editor_PanelRegionPreview): every tile the
 * release (or Tidy's click) would write, in the shape the fitter chose --
 * the client's own overlay faces, so the preview cannot disagree with the
 * ground it makes -- edge shapes first while the budget lasts; a tile whose
 * best shape still misses the region is outlined red, a tile losing its
 * overlay is outlined in the take-off colour. Then the outline: the brush's
 * disc round the pointer, the lasso's loop with its rubber band. */
#define APP_EDITOR_REGION_TRIANGLES 1800
#define APP_EDITOR_REGION_OUTLINE 256
#define APP_EDITOR_REGION_TAKE_OFF 0xFFFF7A3Cu

/** One triangle of a tile in tile units (0..1), on `level`'s ground. */
static int
app_overlay_editor_region_triangle(
    struct App* app,
    int scene_x,
    int scene_z,
    const double tri[3][2],
    int level,
    uint32_t color,
    int trans)
{
    int px[3];
    int py[3];

    for( int k = 0; k < 3; k++ )
    {
        int const fx = scene_x * 128 + (int)(tri[k][0] * 128.0);
        int const fz = scene_z * 128 + (int)(tri[k][1] * 128.0);
        if( !app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &px[k], &py[k]) )
            return 0;
    }
    app_overlay_push_polygon_filled(app, px, py, 3, color, trans);
    return 1;
}

static void
app_overlay_build_editor_region(struct App* app)
{
    struct Editor_Panel* panel = &app_map_editor_of(app)->editor_panel;
    struct EditorUi* ui = panel->ui;
    const struct Editor_RegionTile* tiles = NULL;
    struct Editor_RegionStats stats;
    double xs[APP_EDITOR_REGION_OUTLINE];
    double zs[APP_EDITOR_REGION_OUTLINE];
    int const level = panel->region.active ? panel->region.level : panel->region.hover_level;
    int const take_off = panel->region.active && panel->region.subtract;
    int closed = 0;
    int count;
    int drawn = 0;
    int n;

    if( !app->world || !ui )
        return;
    if( ui->tools.tool != EDITOR_TOOL_REGION && ui->tools.tool != EDITOR_TOOL_LASSO && ui->tools.tool != EDITOR_TOOL_TIDY
        && !panel->region.active )
        return;
    count = Editor_PanelRegionPreview(panel, app, &tiles, &stats);
    for( int pass = 0; pass < 2 && tiles; pass++ )
        for( int i = 0; i < count && drawn < APP_EDITOR_REGION_TRIANGLES; i++ )
        {
            int const sx = tiles[i].world_x - app->world->_base_tile_x;
            int const sz = tiles[i].world_z - app->world->_base_tile_z;
            int const edge = tiles[i].shape != 0;
            double tri[EDITOR_REGION_SHAPE_TRIANGLES][3][2];
            int t;
            if( edge != (pass == 0) )
                continue;
            if( sx < 0 || sz < 0 || sx >= app->world->_scene_size || sz >= app->world->_scene_size )
                continue;
            if( tiles[i].shape < 0 )
            {
                app_overlay_editor_tile(app, sx, sz, level, APP_EDITOR_REGION_TAKE_OFF, 200, 1);
                drawn += 2;
                continue;
            }
            t = Editor_RegionShapeTriangles(tiles[i].shape, tiles[i].rotation, tri);
            for( int k = 0; k < t; k++ )
                drawn += app_overlay_editor_region_triangle(
                    app, sx, sz, (const double(*)[2])tri[k], level, take_off ? APP_EDITOR_REGION_TAKE_OFF : APP_EDITOR_BRUSH_COLOR,
                    edge ? 120 : 170);
            if( tiles[i].misfit > EDITOR_REGION_POOR_FIT )
                app_overlay_editor_tile(app, sx, sz, level, APP_OUTLINE_COLOR_FOOTPRINT, -1, 1);
        }

    n = Editor_PanelRegionOutline(panel, xs, zs, APP_EDITOR_REGION_OUTLINE, &closed);
    for( int i = 0; i + 1 < n + (closed ? 1 : 0); i++ )
    {
        int const j = (i + 1) % n;
        app_overlay_editor_ground_segment(app, (int)((xs[i] - app->world->_base_tile_x) * 128.0),
            (int)((zs[i] - app->world->_base_tile_z) * 128.0), (int)((xs[j] - app->world->_base_tile_x) * 128.0),
            (int)((zs[j] - app->world->_base_tile_z) * 128.0), level,
            take_off ? APP_EDITOR_REGION_TAKE_OFF : APP_EDITOR_GHOST_COLOR, APP_OVERLAY_SEGMENT_WIDTH);
    }
}

static void
app_overlay_build_editor_run(struct App* app)
{
    struct Editor_Panel const* panel = &app_map_editor_of(app)->editor_panel;
    struct Editor_LocRunPlan const* plan = &panel->run.plan;
    int size_x = 1;
    int size_z = 1;

    if( !app->world || !panel->run.active || panel->run.path.count < 2 || plan->count < 2 )
        return;
    if( !plan->wall && app->provider && (plan->pieces[0].shape == 10 || plan->pieces[0].shape == 11) )
    {
        struct ToriRS_Location* cfg = CacheProvider_LocationGet(app->provider, plan->loc_id);
        if( cfg )
        {
            size_x = cfg->size_x;
            size_z = cfg->size_z;
        }
    }
    for( int i = 0; i < plan->count; i++ )
    {
        struct Editor_LocRunPiece const* piece = &plan->pieces[i];
        int const sx = piece->world_x - app->world->_base_tile_x;
        int const sz = piece->world_z - app->world->_base_tile_z;
        int const refused = piece->state == EDITOR_LOC_RUN_CLOSED || piece->state == EDITOR_LOC_RUN_TAKEN;
        uint32_t const color = refused ? APP_EDITOR_REFUSED_COLOR : APP_EDITOR_GHOST_COLOR;

        if( piece->state == EDITOR_LOC_RUN_NONE )
            continue;
        if( sx < 0 || sz < 0 || sx >= app->world->_scene_size || sz >= app->world->_scene_size )
            continue;
        if( refused )
            app_overlay_editor_tile(app, sx, sz, plan->level, color, APP_OUTLINE_FILL_TRANS, APP_OVERLAY_SEGMENT_WIDTH);
        if( !plan->wall )
        {
            int w;
            int h;
            Editor_LocFootprint(piece->shape, piece->rotation, size_x, size_z, &w, &h);
            if( !refused )
                app_overlay_editor_block(app, sx, sz, w, h, plan->level, color, APP_OUTLINE_FILL_TRANS);
            continue;
        }
        if( piece->shape == 0 )
            app_overlay_editor_wall_edge(app, sx, sz, piece->rotation, plan->level, color);
        else if( piece->shape == 2 )
        {
            app_overlay_editor_wall_edge(app, sx, sz, piece->rotation, plan->level, color);
            app_overlay_editor_wall_edge(app, sx, sz, piece->rotation + 1, plan->level, color);
        }
        else
        {
            /* A corner post: a small square on its corner (rotation 0 NW,
             * 1 NE, 2 SE, 3 SW). */
            static const int k_corner[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
            int const cx = (sx + k_corner[piece->rotation & 3][0]) * 128;
            int const cz = (sz + k_corner[piece->rotation & 3][1]) * 128;
            int const r = APP_EDITOR_RUN_POST_HALF;
            app_overlay_editor_ground_segment(app, cx - r, cz - r, cx + r, cz - r, plan->level, color,
                APP_EDITOR_RUN_LINE_WIDTH);
            app_overlay_editor_ground_segment(app, cx + r, cz - r, cx + r, cz + r, plan->level, color,
                APP_EDITOR_RUN_LINE_WIDTH);
            app_overlay_editor_ground_segment(app, cx + r, cz + r, cx - r, cz + r, plan->level, color,
                APP_EDITOR_RUN_LINE_WIDTH);
            app_overlay_editor_ground_segment(app, cx - r, cz + r, cx - r, cz - r, plan->level, color,
                APP_EDITOR_RUN_LINE_WIDTH);
        }
    }
}

/* Named areas (Editor_Areas_Overlay): a wash this translucent over the
 * ground, the selected area's stronger and its outline thicker. */
#define APP_EDITOR_AREA_FILL_TRANS 214
#define APP_EDITOR_AREA_FILL_TRANS_SELECTED 176
/* Samples per rectangle edge at most: the outline follows the ground between
 * them without spending the overlay budget on a big area. */
#define APP_EDITOR_AREA_EDGE_SAMPLES 8
#define APP_EDITOR_AREAS_MAX 96

/** One edge of an area's rectangle from fine (fx0, fz0) to (fx1, fz1), at the
 *  ground's height on `level`, in up to APP_EDITOR_AREA_EDGE_SAMPLES
 *  segments. */
static void
app_overlay_area_edge(
    struct App* app,
    int fx0,
    int fz0,
    int fx1,
    int fz1,
    int level,
    uint32_t color,
    int line_width)
{
    int const tiles = (abs(fx1 - fx0) + abs(fz1 - fz0)) / 128;
    int const steps = tiles < 1 ? 1 : tiles < APP_EDITOR_AREA_EDGE_SAMPLES ? tiles : APP_EDITOR_AREA_EDGE_SAMPLES;
    int px = 0;
    int py = 0;
    int have = 0;

    for( int i = 0; i <= steps; i++ )
    {
        int const fx = fx0 + (fx1 - fx0) * i / steps;
        int const fz = fz0 + (fz1 - fz0) * i / steps;
        int sx;
        int sy;
        if( !app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &sx, &sy) )
        {
            have = 0;
            continue;
        }
        if( have )
            app_overlay_push_segment(app, px, py, sx, sy, color, line_width);
        px = sx;
        py = sy;
        have = 1;
    }
}

/** A rectangle of scene tiles [x0..x1] x [z0..z1] washed at `trans`: the
 *  hull of its four outer corners, each at its own ground height. */
static void
app_overlay_area_fill(
    struct App* app,
    int x0,
    int z0,
    int x1,
    int z1,
    int level,
    uint32_t color,
    int trans)
{
    int const fx[4] = { x0 * 128, (x1 + 1) * 128, (x1 + 1) * 128, x0 * 128 };
    int const fz[4] = { z0 * 128, z0 * 128, (z1 + 1) * 128, (z1 + 1) * 128 };
    int px[4];
    int py[4];
    int hx[4];
    int hy[4];
    int n = 0;
    int hull;

    for( int c = 0; c < 4; c++ )
        if( app_world_project_at(app, fx[c], fz[c], app_world_height(app, fx[c], fz[c], level), &px[n], &py[n]) )
            n++;
    if( n < 3 )
        return;
    hull = ToriDraw_ConvexHull(px, py, n, hx, hy);
    app_overlay_push_polygon_filled(app, hx, hy, hull, color, trans);
}

/**
 * Every named area the Areas panel shows (Editor_Areas_Overlay): each
 * rectangle washed in its colour on its level and outlined along the ground,
 * the area's name at the top-left (north-west) corner of its first
 * rectangle; the selected area brighter. Absolute tiles from the panel,
 * clipped to the loaded scene and projected through app->world_views.emit_desc
 * like the ghosts, so it follows the World panel. An area on every level
 * (-1) is drawn on the edit level (0 when it follows the pick).
 */
static void
app_overlay_build_editor_areas(struct App* app)
{
    struct Editor_Panel const* panel = &app_map_editor_of(app)->editor_panel;
    static struct Editor_AreaOverlay areas[APP_EDITOR_AREAS_MAX];
    int font_id;
    int n;
    int extent;
    int bx;
    int bz;

    if( !app->world || !panel->ui )
        return;
    n = Editor_Areas_Overlay(panel->ui, areas, APP_EDITOR_AREAS_MAX);
    if( n <= 0 )
        return;
    bx = app->world->_base_tile_x;
    bz = app->world->_base_tile_z;
    extent = app->world->_scene_size;
    font_id = app_minimenu_font_scene_id(app);
    for( int i = 0; i < n; i++ )
    {
        const struct Editor_AreaOverlay* a = &areas[i];
        int const level = a->level >= 0 ? a->level
                          : panel->ui->tools.edit_level >= 0 ? panel->ui->tools.edit_level : 0;
        int const x0 = a->x0 - bx < 0 ? 0 : a->x0 - bx;
        int const z0 = a->z0 - bz < 0 ? 0 : a->z0 - bz;
        int const x1 = a->x1 - bx >= extent ? extent - 1 : a->x1 - bx;
        int const z1 = a->z1 - bz >= extent ? extent - 1 : a->z1 - bz;
        uint32_t const color = 0xFF000000u | (a->selected ? a->rgb : ((a->rgb >> 1) & 0x7F7F7Fu) + 0x404040u);
        int const width = a->selected ? APP_OVERLAY_SEGMENT_WIDTH + 1 : APP_OVERLAY_SEGMENT_WIDTH;

        if( x1 < x0 || z1 < z0 )
            continue;
        /* The wash: the rectangle's hull at its corners' heights. */
        app_overlay_area_fill(app, x0, z0, x1, z1, level, color,
            a->selected ? APP_EDITOR_AREA_FILL_TRANS_SELECTED : APP_EDITOR_AREA_FILL_TRANS);
        /* The outline, along the ground. */
        app_overlay_area_edge(app, x0 * 128, z0 * 128, (x1 + 1) * 128, z0 * 128, level, color, width);
        app_overlay_area_edge(app, (x1 + 1) * 128, z0 * 128, (x1 + 1) * 128, (z1 + 1) * 128, level, color, width);
        app_overlay_area_edge(app, (x1 + 1) * 128, (z1 + 1) * 128, x0 * 128, (z1 + 1) * 128, level, color, width);
        app_overlay_area_edge(app, x0 * 128, (z1 + 1) * 128, x0 * 128, z0 * 128, level, color, width);
        /* The name at the north-west corner of the loaded part; when that
         * corner is off screen (a square loading beside the view showed its
         * outline and no label), the first of the part's centre and a 3x3
         * grid of points in it that is on screen. */
        if( a->first && a->label[0] && font_id >= 0 )
        {
            int sx = 0;
            int sy = 0;
            int found = 0;
            int text_w = app_measure_text_cb(app, font_id, a->label);
            if( text_w <= 0 )
                text_w = (int)strlen(a->label) * 7;
            for( int k = 0; k < 11 && !found; k++ )
            {
                /* k 0: the corner; 1: the centre; 2..10: the grid. */
                int const tx = k == 0 ? x0 : k == 1 ? (x0 + x1 + 1) / 2 : x0 + (x1 + 1 - x0) * (1 + (k - 2) % 3) / 4;
                int const tz = k == 0 ? z1 + 1 : k == 1 ? (z0 + z1 + 1) / 2 : z0 + (z1 + 1 - z0) * (1 + (k - 2) / 3) / 4;
                int const fx = tx * 128;
                int const fz = tz * 128;
                if( !app_world_project_at(app, fx, fz, app_world_height(app, fx, fz, level), &sx, &sy) )
                    continue;
                found = sx >= app->world_views.emit_desc.x
                        && sx + 8 + text_w <= app->world_views.emit_desc.x + app->world_views.emit_desc.w
                        && sy - 16 >= app->world_views.emit_desc.y
                        && sy <= app->world_views.emit_desc.y + app->world_views.emit_desc.h;
            }
            if( found )
            {
                struct UITreeEntityOverlay text = {
                    .kind = UITREE_ENTITY_OVERLAY_TEXT,
                    .font_id = font_id,
                };
                /* The overlay centres text on x: put its left edge just
                 * inside the corner, above it. */
                text.x = sx + 4 + text_w / 2 + 1;
                text.y = sy - 4 + 1;
                text.color = 0xFF000000u;
                snprintf(text.text, sizeof(text.text), "%s", a->label);
                app_overlay_push(app, &text);
                text.x -= 1;
                text.y -= 1;
                text.color = 0xFF000000u | a->rgb;
                app_overlay_push(app, &text);
            }
        }
    }
}

/**
 * The map editor SELECT tool's latch (editor_panel.sel_kind) -- distinct from
 * the hover footprint above: hover follows the mouse every frame, this stays
 * on what was latched even after the cursor moves off it, matching what
 * panel_refresh (editor_panel.c) is reading for the readout at the same time.
 */
void
app_overlay_build_editor_selection(struct App* app);

/* ---- the move gizmo and the multi-piece ghost (workbench 6.3) ---------------
 *
 * What app_map_editor.c computed this frame, drawn: the multi-piece ghost's
 * footprints (an armed stamp at the hover, a gizmo drag's destinations),
 * yellow, orange where the key is taken; and the gizmo on the primary
 * selected loc -- the N/S arrows green, W/E red, the ring and the centre
 * yellow, the handle under the pointer (or being dragged) white and wider.
 * The points are App_MapEditorGizmoScreen's, the same the click tests, so
 * what is drawn is what a press hits.
 */
#define APP_GIZMO_COLOR_NS 0xFF40D040u
#define APP_GIZMO_COLOR_WE 0xFFE04040u
#define APP_GIZMO_COLOR_RING 0xFFFFD040u
#define APP_GIZMO_COLOR_HOT 0xFFFFFFFFu
#define APP_GIZMO_COLOR_TAKEN 0xFFFF8020u

static void
app_overlay_build_editor_gizmo(struct App* app)
{
    struct MapEditorPieceGhost const* ghost = &app_map_editor_of(app)->map_ghost.pieces;
    struct LocEditorGizmoScreen screen;
    int hot;

    for( int i = 0; i < ghost->count; i++ )
    {
        struct MapEditorPieceGhostPiece const* p = &ghost->pieces[i];
        app_overlay_editor_block(app, p->scene_x, p->scene_z, p->size_x, p->size_z, p->level,
            p->taken ? APP_GIZMO_COLOR_TAKEN : APP_OUTLINE_COLOR_EDITOR_SELECT, APP_OUTLINE_FILL_TRANS);
    }
    if( !App_MapEditorGizmoScreen(app, &screen, &hot) )
        return;
    for( int a = 0; a < 4; a++ )
    {
        int const handle = LOC_EDITOR_GIZMO_ARROW_N + a;
        uint32_t const color = hot == handle ? APP_GIZMO_COLOR_HOT : a < 2 ? APP_GIZMO_COLOR_NS : APP_GIZMO_COLOR_WE;
        int const width = hot == handle ? APP_OVERLAY_SEGMENT_WIDTH + 2 : APP_OVERLAY_SEGMENT_WIDTH + 1;
        int const dx = screen.arrow_x1[a] - screen.arrow_x0[a];
        int const dy = screen.arrow_y1[a] - screen.arrow_y0[a];
        if( !screen.arrow_ok[a] )
            continue;
        app_overlay_push_segment(
            app, screen.arrow_x0[a], screen.arrow_y0[a], screen.arrow_x1[a], screen.arrow_y1[a], color, width);
        /* The head: two strokes back from the tip, a third of the shaft,
         * turned out either side. */
        app_overlay_push_segment(app, screen.arrow_x1[a], screen.arrow_y1[a],
            screen.arrow_x1[a] - dx / 3 - dy / 4, screen.arrow_y1[a] - dy / 3 + dx / 4, color, width);
        app_overlay_push_segment(app, screen.arrow_x1[a], screen.arrow_y1[a],
            screen.arrow_x1[a] - dx / 3 + dy / 4, screen.arrow_y1[a] - dy / 3 - dx / 4, color, width);
    }
    app_overlay_push_polygon(app, screen.ring_x, screen.ring_y, screen.ring_count,
        hot == LOC_EDITOR_GIZMO_RING ? APP_GIZMO_COLOR_HOT : APP_GIZMO_COLOR_RING,
        hot == LOC_EDITOR_GIZMO_RING ? APP_OVERLAY_SEGMENT_WIDTH + 1 : APP_OVERLAY_SEGMENT_WIDTH);
    {
        int const r = hot == LOC_EDITOR_GIZMO_CENTRE ? 6 : 4;
        int const cx[4] = { screen.centre_x - r, screen.centre_x + r, screen.centre_x + r, screen.centre_x - r };
        int const cy[4] = { screen.centre_y - r, screen.centre_y - r, screen.centre_y + r, screen.centre_y + r };
        uint32_t const color = hot == LOC_EDITOR_GIZMO_CENTRE ? APP_GIZMO_COLOR_HOT : APP_GIZMO_COLOR_RING;
        app_overlay_push_polygon_filled(app, cx, cy, 4, color, 64);
        app_overlay_push_polygon(app, cx, cy, 4, color, APP_OVERLAY_SEGMENT_WIDTH);
    }
}

void
app_overlay_build_editor_selection(struct App* app)
{
    struct Editor_Panel const* panel;

    /* Whatever tool is active: the selection is tool-independent (pick with
     * Select, then rotate/move/reshape with the others), so its highlight
     * must not vanish the moment the tool that will act on it is chosen --
     * the Move tool with an invisible subject is aiming blind. The old
     * SELECT-only gate predates select-then-operate. */
    if( !app_map_editor_panel_shown(app) )
        return;
    panel = &app_map_editor_of(app)->editor_panel;

    /* Under everything else: where a floorless square's tiles are. */
    app_overlay_build_editor_void_grid(app);
    /* What the next click touches: the brush's tiles, the spawn ghost, the
     * move destinations. */
    app_overlay_build_brush_footprint(app);
    app_overlay_build_editor_ghosts(app);
    /* A Place drag's run: every footprint it will place, before release. */
    app_overlay_build_editor_run(app);
    /* A Path drag: the tiles the release will pave. */
    app_overlay_build_editor_path(app);
    app_overlay_build_editor_region(app);
    /* The named areas (Areas panel). */
    app_overlay_build_editor_areas(app);
    /* The shown camera path (Camera path panel; app_editor_campath.c). */
    app_overlay_build_editor_campath(app);
    /* The move gizmo and the multi-piece ghost (workbench 6.3). */
    app_overlay_build_editor_gizmo(app);
    /* The tile grid and the squares' borders. After the previews, not under
     * them: the overlay stage drops what is pushed past its budget, and it
     * is the grid's thin lines that may go, never a tile the next click
     * would touch. */
    app_overlay_build_editor_tile_grid(app);

    /* The Place-loc ghost's FOOTPRINT: the translucent model says what it
     * looks like, this says which tiles it will own -- the question that
     * decides whether it fits beside the wall. Same silhouette the hover
     * footprint draws, fed by the ghost's own scenery entity, so a 3x2 loc
     * shows 3x2 here without anything re-deriving sizes. Before the
     * selection early-out: a ghost exists with or without a selection. */
    if( app_map_editor_of(app)->map_ghost.active && app->world )
    {
        int const idx = World_SceneryFindAt(
            app->world,
            app_map_editor_of(app)->map_ghost.spec.scene_x,
            app_map_editor_of(app)->map_ghost.spec.scene_z,
            app_map_editor_of(app)->map_ghost.spec.level,
            app_map_editor_of(app)->map_ghost.spec.shape);
        if( idx >= 0 )
        {
            struct WorldEntity_Scenery* ghost =
                World_EntityPoolGet(&app->world->entities.scenery, idx);
            if( ghost )
                app_overlay_outline_scenery(app, ghost);
        }
    }

    /* The rest of the loc multi-selection (the first is the primary latch
     * below) and the rectangle tool's tiles. Both are held by document
     * address (absolute tiles), turned into scene tiles here. */
    if( app->world && panel->ui )
    {
        for( int i = 1; i < panel->ui->tools.loc_count; i++ )
        {
            const struct Editor_LocRef* ref = &panel->ui->tools.locs[i];
            int const sx = ref->map_x * 64 + ref->x - app->world->_base_tile_x;
            int const sz = ref->map_z * 64 + ref->z - app->world->_base_tile_z;
            int const idx = World_SceneryFindAt(app->world, sx, sz, ref->level, ref->shape);
            struct WorldEntity_Scenery* other =
                idx >= 0 ? World_EntityPoolGet(&app->world->entities.scenery, idx) : NULL;
            if( other )
            {
                app_overlay_outline_element_model(
                    app, other->element_id, APP_OUTLINE_COLOR_EDITOR_SELECT);
                app_overlay_outline_scenery(app, other);
            }
        }
        if( panel->ui->tools.rect.valid )
        {
            /* The same project-and-hull as the terrain latch below, over the
             * rectangle's four outer corners (absolute -> scene). */
            const struct Editor_TileRect* r = &panel->ui->tools.rect;
            int const x0 = (r->x0 < r->x1 ? r->x0 : r->x1) - app->world->_base_tile_x;
            int const x1 = (r->x0 < r->x1 ? r->x1 : r->x0) - app->world->_base_tile_x + 1;
            int const z0 = (r->z0 < r->z1 ? r->z0 : r->z1) - app->world->_base_tile_z;
            int const z1 = (r->z0 < r->z1 ? r->z1 : r->z0) - app->world->_base_tile_z + 1;
            int const cx[4] = { x0, x1, x1, x0 };
            int const cz[4] = { z0, z0, z1, z1 };
            int px[4];
            int py[4];
            int hx[4];
            int hy[4];
            int n = 0;
            int const plane_y = app_world_height(app, x0 * 128, z0 * 128, r->level);
            for( int c = 0; c < 4; c++ )
                if( app_world_project_at(app, cx[c] * 128, cz[c] * 128, plane_y, &px[n], &py[n]) )
                    n++;
            if( n > 0 )
            {
                int const hull = ToriDraw_ConvexHull(px, py, n, hx, hy);
                app_overlay_push_polygon(
                    app, hx, hy, hull, APP_OUTLINE_COLOR_EDITOR_SELECT, APP_OVERLAY_SEGMENT_WIDTH);
            }
        }
    }

    if( panel->sel_kind == EDITOR_SELECTION_NONE || !app->world )
        return;

    if( panel->sel_kind == EDITOR_SELECTION_LOC )
    {
        struct WorldEntity_Scenery* scenery =
            SceneryElement_Get(app->world, panel->sel_element_id);

        /* A reshape/swap deleted the element this selection pointed at (a loc
         * change is delete + add, and the add is async). Re-find the NEW
         * element by tile and shape, and heal the selection -- transiently
         * absent while the add is still in flight, which draws no highlight
         * for a frame or two rather than the wrong one forever. */
        if( !scenery )
        {
            int const idx = World_SceneryFindAt(
                app->world,
                panel->sel_scene_x,
                panel->sel_scene_z,
                panel->sel_level,
                panel->sel_shape);
            if( idx >= 0 )
                scenery = World_EntityPoolGet(&app->world->entities.scenery, idx);
            if( scenery )
                app_map_editor_of(app)->editor_panel.sel_element_id = scenery->element_id;
        }
        if( !scenery )
            return;
        app_overlay_outline_element_model(
            app, panel->sel_element_id, APP_OUTLINE_COLOR_EDITOR_SELECT);
        app_overlay_outline_scenery(app, scenery);
        return;
    }

    /* Terrain: the same single-plane, hulled-corners outline
     * app_overlay_outline_scenery draws for a loc's footprint, for the one
     * latched tile -- there is no WorldEntity_Scenery here to read a size
     * from, so the four corners are built directly instead of looped per
     * tile. */
    {
        int const base_x = panel->sel_scene_x;
        int const base_z = panel->sel_scene_z;
        static int const corner[4][2] = {
            { 0, 0 },
            { 1, 0 },
            { 1, 1 },
            { 0, 1 }
        };
        int px[4];
        int py[4];
        int hull_x[4];
        int hull_y[4];
        int count = 0;
        int hull_size;
        int const plane_y = app_world_height(app, base_x * 128, base_z * 128, panel->sel_level);

        for( int c = 0; c < 4; c++ )
        {
            int screen_x;
            int screen_y;

            if( !app_world_project_at(
                    app,
                    (base_x + corner[c][0]) * 128,
                    (base_z + corner[c][1]) * 128,
                    plane_y,
                    &screen_x,
                    &screen_y) )
                continue;
            px[count] = screen_x;
            py[count] = screen_y;
            count++;
        }
        if( count == 0 )
            return;

        hull_size = ToriDraw_ConvexHull(px, py, count, hull_x, hull_y);
        app_overlay_push_polygon_filled(
            app,
            hull_x,
            hull_y,
            hull_size,
            APP_OUTLINE_COLOR_EDITOR_SELECT,
            APP_OUTLINE_FILL_TRANS);
        app_overlay_push_polygon(
            app,
            hull_x,
            hull_y,
            hull_size,
            APP_OUTLINE_COLOR_EDITOR_SELECT,
            APP_OVERLAY_SEGMENT_WIDTH);
    }
}

/* ==== the shared view state and the collision layers ======================
 *
 * editor/editor_view_state.h is the state and its one writer path;
 * editor/editor_collision_view.h the rasters and the inspector;
 * editor/editor_collision_draw.h what of them is drawn. What is the App's:
 * reading the World camera into focus and footprint, keeping the Vis row and
 * the tile grid in step with the state, the painter's level mask and kind
 * filter, and projecting and pushing the layers.
 *
 * WHY OVERLAY ITEMS. The renderer offers no texture or per-tile tint over
 * terrain: every world overlay item is a flat screen-space primitive (a line,
 * a filled convex polygon), and the only per-draw recolour hook
 * (torirs_frame_flat.u.h) replaces a model's colours outright and would put
 * terrain back on the dynamic path on every GPU lane. So the layers are
 * drawn the same way under every renderer, over the scene, and the geometry
 * step makes them read as part of the ground instead: one translucent fill
 * per blocked tile, merged only over one plane of ground (so each quad lies
 * on the terrain); one thin line per blocked edge, runs that meet only at
 * tile corners; a dot per pillar. Each tile corner is projected once a frame
 * (s_coll_corner) so the items that share it share the screen point.
 *
 * WHY A DISTANCE ORDER. The stage holds OVERLAY_STAGE_WORLD_MAX items. Items
 * are pushed nearest the focus first, and fills fade out toward the draw
 * distance; if the stage still runs out it is the far ring that goes, all of
 * it, and the legend says from where -- never holes that move with the
 * camera.
 */

enum
{
    /** Items the stage keeps free for what is drawn after the layers (the
     *  previews, the selection, the readout). */
    APP_COLL_RESERVE = 600,
    /** Fill transparency (0 opaque, 255 invisible) near the focus, and how
     *  far out (percent of the draw distance) it starts to fade to nothing. */
    APP_COLL_FILL_TRANS = 178,
    /** A region (a river, a whole interior: editor_collision_draw.h) is a
     *  faint wash with its edge drawn; tile settings, map data rather than
     *  collision, are fainter still. */
    APP_COLL_REGION_TRANS = 222,
    APP_COLL_SETTINGS_TRANS = 228,
    APP_COLL_FADE_FROM_PCT = 55,
    /** How far (height units; a tile is 128 wide) a corner may sit off the
     *  plane of a merged fill or run: less than a pixel at any zoom the view
     *  allows, and it spares gently rolling ground (river banks) a quad per
     *  tile, whose shared edges the fill rasteriser blends twice. */
    APP_COLL_PLANE_TOLERANCE = 6,
    /** A one-sided edge's offset toward the tile that blocks, fine units. */
    APP_COLL_INSET = 12,
    /** The chunk grid's reach round the focus, tiles. */
    APP_CHUNK_GRID_REACH = 32,
};

#define APP_CHUNK_GRID_COLOR 0xFF90F090u
#define APP_COLL_LEGEND_BG 0xFF101010u

static struct AppCollOverlayStats s_coll_stats = { .inspect_x = -1, .inspect_z = -1, .inspect_level = -1 };

/* What the frame last saw of the panels' level and grid state, and of the
 * world, so only an edge on one side is written to the other. One World per
 * process, so file statics. */
static struct
{
    int valid;
    int edit_level;
    int vis_level;
    int vis_solo;
    int tile_grid;
    uint32_t serial;
    uint32_t layers;
    struct World const* world;
    int base_x;
    int base_z;
    uint32_t load_seq;
    /* The focus the state held after this view last wrote it. */
    int focus_valid;
    int focus_x;
    int focus_z;
} s_view_seen;

struct EditorViewStateLink*
app_map_editor_view_link(struct App const* app)
{
    assert(app);
    if( !app->map_editor || !app->map_editor->session || !app->map_editor->session->view_state.initialised )
        return NULL;
    return &app->map_editor->session->view_state;
}

int
app_map_editor_view_roof_top(struct App* app)
{
    struct EditorViewStateLink const* link = app_map_editor_view_link(app);
    struct World* world = app->world;
    int level;
    int fx;
    int fz;
    int top = WORLD_ROOF_LEVEL_SHOW_ALL;

    if( !link || !world || !world->tile_flags || !app->world_views.frame )
        return WORLD_ROOF_LEVEL_SHOW_ALL;
    level = link->state.active_level;
    /* app_world_roof_check, line for line, with the focus tile as the player:
     * the "Hide roofs" option first, then the sightline at low pitch, then
     * the tile itself. */
    if( RS_CS2Host_GetOption(&app->host, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS) )
        return level;
    fx = link->state.focus_x - world->_base_tile_x;
    fz = link->state.focus_z - world->_base_tile_z;
    if( app->world_views.frame->world_camera.pitch < 310 )
        top = World_RoofLevelAlongLine(world,
            level,
            app->world_views.frame->world_camera_pos.x >> 7,
            app->world_views.frame->world_camera_pos.z >> 7,
            fx,
            fz);
    if( World_TileFlagGet(world, fx, fz, level) & RSCACHE_FLOFLAG_REMOVE_ROOF )
        top = level;
    return top;
}

unsigned
app_map_editor_view_state_mask(struct App* app)
{
    struct EditorViewStateLink const* link = app_map_editor_view_link(app);

    if( !link )
        return 0;
    return EditorViewState_LevelMask(&link->state, app_map_editor_view_roof_top(app));
}

void
app_map_editor_view_filter_paint(
    struct App* app,
    struct PaintersBuffer* buffer)
{
    struct EditorViewStateLink const* link = app_map_editor_view_link(app);
    uint32_t layers;
    int hide_terrain;
    int hide_locs;
    int hide_npcs;
    int hide_objs;

    assert(buffer);
    if( !link )
        return;
    layers = link->state.layers;
    hide_terrain = !(layers & EDITOR_VIEW_STATE_LAYER_TERRAIN);
    hide_locs = !(layers & EDITOR_VIEW_STATE_LAYER_LOCS);
    hide_npcs = !(layers & EDITOR_VIEW_STATE_LAYER_NPCS);
    hide_objs = !(layers & EDITOR_VIEW_STATE_LAYER_OBJS);
    if( !hide_terrain && !hide_locs && !hide_npcs && !hide_objs )
        return;
    /* Rewritten in place, never removed: the tile-mark stage keys on command
     * indices. Hidden terrain stays as PICK_ONLY, so a click still finds the
     * tile under it; a hidden element becomes INVALID, which the frame skips. */
    for( int i = 0; i < buffer->command_count; i++ )
    {
        struct PaintersElementCommand* c = &buffer->commands[i];
        if( c->_bf_kind == PNTR_CMD_TERRAIN )
        {
            if( hide_terrain )
                c->_bf_kind = PNTR_CMD_TERRAIN_PICK_ONLY;
            continue;
        }
        if( c->_bf_kind != PNTR_CMD_ELEMENT )
            continue;
        switch( (enum ToriDraw_ElementKind)c->_entity._bf_entity_kind )
        {
        case TORIDRAW_ELEMENT_KIND_SCENERY:
            if( hide_locs )
                c->_bf_kind = PNTR_CMD_INVALID;
            break;
        case TORIDRAW_ELEMENT_KIND_NPC:
            if( hide_npcs )
                c->_bf_kind = PNTR_CMD_INVALID;
            break;
        case TORIDRAW_ELEMENT_KIND_OBJSTACK:
            if( hide_objs )
                c->_bf_kind = PNTR_CMD_INVALID;
            break;
        default:
            break;
        }
    }
}

/* The box the layers are drawn over this frame: its cells, which of its
 * tiles the painter draws, its corner heights, and each corner's screen point
 * (projected at most once a frame, so two items that share a corner share the
 * pixel). */
struct AppCollBox
{
    /** Scene tile of the box's (0, 0). */
    int x0;
    int z0;
    int w;
    int h;
    int level;
    uint32_t cells[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    uint8_t drawn[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    int32_t heights[(EDITOR_COLL_DRAW_MAX + 1) * (EDITOR_COLL_DRAW_MAX + 1)];
    int sx[(EDITOR_COLL_DRAW_MAX + 1) * (EDITOR_COLL_DRAW_MAX + 1)];
    int sy[(EDITOR_COLL_DRAW_MAX + 1) * (EDITOR_COLL_DRAW_MAX + 1)];
    /** 0 not projected yet, 1 projected, 2 not projectable. */
    uint8_t projected[(EDITOR_COLL_DRAW_MAX + 1) * (EDITOR_COLL_DRAW_MAX + 1)];
};

/** One item of the frame's draw list: a fill, an edge or a dot, and how far
 *  (tiles x 16) its centre is from the camera. */
struct AppCollItem
{
    int dist16;
    uint8_t kind;
    int index;
};

/* What the collision view has, over 2 MB: there from its first frame on, until its layer is
 * off again or the editor closes. A client that never opens it has none. */
struct AppCollView
{
    struct EditorCollCache cache;
    struct AppCollBox box;
    struct EditorCollDrawOut draw;
    struct AppCollItem* items;
    int item_capacity;
};
/* One World view per process. */
static struct AppCollView* s_coll_view;

static struct AppCollView*
app_coll_view(void)
{
    if( !s_coll_view )
    {
        s_coll_view = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*s_coll_view));
        assert(s_coll_view);
    }
    return s_coll_view;
}

void
app_coll_view_close(void)
{
    if( !s_coll_view )
        return;
    ToriMem_Free(ToriMem_Editor(), s_coll_view->items);
    ToriMem_Free(ToriMem_Editor(), s_coll_view);
    s_coll_view = NULL;
}

struct EditorCollCache*
app_coll_view_cache(void)
{
    return &app_coll_view()->cache;
}

void
app_map_editor_collision_mark_square(
    int map_x,
    int map_z)
{
    if( s_coll_view )
        EditorCollCache_MarkSquare(&s_coll_view->cache, map_x, map_z);
}

/** The World camera's focus tile and the chunks the painter draws round it,
 *  into `next` (absolute). 0 when there is no camera or world to read. */
static int
app_view_camera_focus(
    struct App* app,
    struct EditorViewState* next)
{
    struct World* world = app->world;
    struct App_WorldView const* frame = app->world_views.frame;
    struct EditorViewCamera pose;
    int extent;
    int radius = 25;
    int cam_x;
    int cam_z;
    int chunk_max;

    if( !world || !frame || world->_scene_size <= 0 )
        return 0;
    extent = world->_scene_size * 128;
    if( frame->world_camera_pos.x < 0 || frame->world_camera_pos.z < 0 || frame->world_camera_pos.x >= extent
        || frame->world_camera_pos.z >= extent )
        return 0;
    EditorView_PoseFromEye(&frame->world_camera_pos,
        frame->world_camera.yaw,
        frame->world_camera.pitch,
        app_world_height(app, frame->world_camera_pos.x, frame->world_camera_pos.z, next->active_level),
        world->_base_tile_x * 128,
        world->_base_tile_z * 128,
        next->active_level,
        1200,
        &pose);
    next->focus_x = pose.x >> 7;
    next->focus_z = pose.z >> 7;
    /* Inside the loaded window: the orbit point of a camera looking past the
     * edge is still "here" for the minimap and the roof rule. */
    if( next->focus_x < world->_base_tile_x )
        next->focus_x = world->_base_tile_x;
    if( next->focus_z < world->_base_tile_z )
        next->focus_z = world->_base_tile_z;
    if( next->focus_x >= world->_base_tile_x + world->_scene_size )
        next->focus_x = world->_base_tile_x + world->_scene_size - 1;
    if( next->focus_z >= world->_base_tile_z + world->_scene_size )
        next->focus_z = world->_base_tile_z + world->_scene_size - 1;
    if( app->world_builder && app->world_builder->paint && app->world_builder->paint->painter )
        radius = painter_get_draw_distance(app->world_builder->paint->painter);
    cam_x = (frame->world_camera_pos.x >> 7) + world->_base_tile_x;
    cam_z = (frame->world_camera_pos.z >> 7) + world->_base_tile_z;
    chunk_max = (world->_scene_size >> 3) - 1;
    next->footprint_x0 = (cam_x - radius) >> 3;
    next->footprint_z0 = (cam_z - radius) >> 3;
    next->footprint_x1 = (cam_x + radius) >> 3;
    next->footprint_z1 = (cam_z + radius) >> 3;
    if( next->footprint_x0 < (world->_base_tile_x >> 3) )
        next->footprint_x0 = world->_base_tile_x >> 3;
    if( next->footprint_z0 < (world->_base_tile_z >> 3) )
        next->footprint_z0 = world->_base_tile_z >> 3;
    if( next->footprint_x1 > (world->_base_tile_x >> 3) + chunk_max )
        next->footprint_x1 = (world->_base_tile_x >> 3) + chunk_max;
    if( next->footprint_z1 > (world->_base_tile_z >> 3) + chunk_max )
        next->footprint_z1 = (world->_base_tile_z >> 3) + chunk_max;
    return 1;
}

static int64_t
app_view_now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void
app_map_editor_view_frame(struct App* app)
{
    struct EditorViewStateLink* link = app_map_editor_view_link(app);
    struct EditorUi* ui;
    struct EditorViewState next;

    assert(app);
    if( !link )
        return;
    ui = app->map_editor->editor_panel.ui;
    next = link->state;

    /* The panels' side, edges only: the pinned edit plane is the active
     * level; the Vis row is the level mode; the tile grid's On/Off its bit. */
    if( ui && s_view_seen.valid )
    {
        if( ui->tools.edit_level != s_view_seen.edit_level && ui->tools.edit_level >= 0 )
            next.active_level = ui->tools.edit_level;
        if( ui->tools.vis_level != s_view_seen.vis_level || ui->tools.vis_solo != s_view_seen.vis_solo )
        {
            if( ui->tools.vis_level < 0 )
                next.level_mode = EDITOR_VIEW_LEVEL_ALL;
            else
            {
                next.active_level = ui->tools.vis_level;
                next.level_mode =
                    ui->tools.vis_solo ? EDITOR_VIEW_LEVEL_ACTIVE_ONLY : EDITOR_VIEW_LEVEL_ACTIVE_AND_BELOW;
            }
        }
        if( ui->tile_grid != s_view_seen.tile_grid )
        {
            if( ui->tile_grid == EDITOR_TILE_GRID_ON )
                next.layers |= EDITOR_VIEW_STATE_LAYER_TILE_GRID;
            else
                next.layers &= ~(uint32_t)EDITOR_VIEW_STATE_LAYER_TILE_GRID;
        }
    }
    /* Focus and footprint: the World view's camera. A viewer window's own
     * camera is its business (it broadcasts it separately). A focus this
     * view did not write -- the Minimap view leading, here or in a viewer
     * window through the relay -- moves the camera there first, keeping its
     * yaw, pitch and distance (editor_minimap.h "WHO OWNS FOCUS"). */
    if( !app_mapeditor_state(app)->view.live )
    {
        int const led = s_view_seen.focus_valid
                        && (link->state.focus_x != s_view_seen.focus_x || link->state.focus_z != s_view_seen.focus_z)
                        && app_map_editor_camera_to_tile(
                            app, link->state.focus_x, link->state.focus_z, link->state.active_level, 0);
        (void)app_view_camera_focus(app, &next);
        /* The tile asked for, not the camera's reading of it a tile off. */
        if( led )
        {
            next.focus_x = link->state.focus_x;
            next.focus_z = link->state.focus_z;
        }
    }
    (void)EditorViewStateLink_Set(link, &next);
    s_view_seen.focus_x = link->state.focus_x;
    s_view_seen.focus_z = link->state.focus_z;
    s_view_seen.focus_valid = 1;

    /* The state's side: whatever changed it (a hotkey, another window, the
     * agent API) shows in the Vis row and the tile grid. */
    if( ui && (!s_view_seen.valid || link->serial != s_view_seen.serial) )
    {
        struct EditorViewState const* st = &link->state;
        if( st->level_mode == EDITOR_VIEW_LEVEL_ALL || st->level_mode == EDITOR_VIEW_LEVEL_AS_IN_GAME )
            ui->tools.vis_level = -1;
        else
        {
            ui->tools.vis_level = st->active_level;
            ui->tools.vis_solo = st->level_mode == EDITOR_VIEW_LEVEL_ACTIVE_ONLY;
        }
        if( s_view_seen.valid
            && ((st->layers ^ s_view_seen.layers) & EDITOR_VIEW_STATE_LAYER_TILE_GRID) )
            edp_tile_grid_set(ui,
                (st->layers & EDITOR_VIEW_STATE_LAYER_TILE_GRID) ? EDITOR_TILE_GRID_ON : EDITOR_TILE_GRID_OFF);
    }
    if( ui )
    {
        s_view_seen.edit_level = ui->tools.edit_level;
        s_view_seen.vis_level = ui->tools.vis_level;
        s_view_seen.vis_solo = ui->tools.vis_solo;
        s_view_seen.tile_grid = ui->tile_grid;
        s_view_seen.valid = 1;
    }
    s_view_seen.serial = link->serial;
    s_view_seen.layers = link->state.layers;
    (void)EditorViewStateLink_Tick(link, app->map_editor->session, app_view_now_ms());
    if( !(link->state.layers & EDITOR_VIEW_STATE_LAYER_COLLISION) )
        app_coll_view_close();

    /* Stale rasters: a window made whole or one that moved invalidates them all; an
     * edit marked its own squares (app_map_editor_collision_mark_square). */
    if( app->world )
    {
        uint32_t const made = app->world->load_seq;
        if( app->world != s_view_seen.world || app->world->_base_tile_x != s_view_seen.base_x
            || app->world->_base_tile_z != s_view_seen.base_z || made != s_view_seen.load_seq )
            if( s_coll_view )
                EditorCollCache_MarkAll(&s_coll_view->cache);
        s_view_seen.world = app->world;
        s_view_seen.base_x = app->world->_base_tile_x;
        s_view_seen.base_z = app->world->_base_tile_z;
        s_view_seen.load_seq = made;
    }
}

/** EditorCollTileFn over the App's world: the collision word on `level` and
 *  the settings of the cache level drawn there (one up under a bridge). The
 *  Minimap view reads the same rasters through it (app_editor_minimap.c). */
int
app_coll_tile(
    void* user,
    int abs_x,
    int abs_z,
    int level,
    int* out_flags,
    int* out_settings)
{
    struct App* app = user;
    struct World* world = app->world;
    struct CollisionMap* cm;
    int sx;
    int sz;
    int cache_level = level;

    if( !world || level < 0 || level >= COLLISION_LEVELS )
        return 0;
    sx = abs_x - world->_base_tile_x;
    sz = abs_z - world->_base_tile_z;
    cm = world->collision_maps[level];
    if( !cm || sx < 0 || sz < 0 || sx >= cm->size_x || sz >= cm->size_z || sx >= world->_scene_size
        || sz >= world->_scene_size )
        return 0;
    if( (World_TileFlagGet(world, sx, sz, 1) & RSCACHE_FLOFLAG_LINK_BELOW) && level < 3 )
        cache_level = level + 1;
    *out_flags = collision_map_tile(cm, sx, sz);
    /* The window's outer ring is collision_map_reset's COLL_FLAG_BOUNDS
     * sentinel, every bit set: drawn, it put a wall and a fill on each ring
     * tile, which is why one open square counted 1493 walk walls and the
     * 4x4 window 1320 over the same castle. It is not the map's; not drawn. */
    if( sx == 0 || sz == 0 || sx == cm->size_x - 1 || sz == cm->size_z - 1 )
        *out_flags = 0;
    *out_settings = World_TileFlagGet(world, sx, sz, cache_level);
    return 1;
}

/** 1 when every one of the `n` projected points is past the same edge of
 *  the World view: the item draws nothing, so it is not pushed (the stage's
 *  budget is for what can be seen). */
static int
app_coll_off_view(
    struct App* app,
    const int* px,
    const int* py,
    int n)
{
    int const x0 = app->world_views.emit_desc.x;
    int const y0 = app->world_views.emit_desc.y;
    int const x1 = x0 + app->world_views.emit_desc.w;
    int const y1 = y0 + app->world_views.emit_desc.h;
    int left = 1;
    int right = 1;
    int above = 1;
    int below = 1;

    for( int i = 0; i < n; i++ )
    {
        left &= px[i] < x0;
        right &= px[i] >= x1;
        above &= py[i] < y0;
        below &= py[i] >= y1;
    }
    if( !(left | right | above | below) )
        return 0;
    s_coll_stats.culled++;
    return 1;
}

/** A stroke between two fine points on `level`'s ground (the chunk grid). */
static void
app_coll_segment(
    struct App* app,
    int fx0,
    int fz0,
    int fx1,
    int fz1,
    int level,
    uint32_t color,
    int width)
{
    int xs[2];
    int ys[2];

    if( !app_world_project_at(app, fx0, fz0, app_world_height(app, fx0, fz0, level), &xs[0], &ys[0]) )
        return;
    if( !app_world_project_at(app, fx1, fz1, app_world_height(app, fx1, fz1, level), &xs[1], &ys[1]) )
        return;
    if( app_coll_off_view(app, xs, ys, 2) )
        return;
    app_overlay_push_segment(app, xs[0], ys[0], xs[1], ys[1], color, width);
}

/** Box corner (cx, cz) on screen; 0 when it cannot be projected. */
static int
app_coll_corner(
    struct App* app,
    int cx,
    int cz,
    int* out_x,
    int* out_y)
{
    struct AppCollBox* const box = &s_coll_view->box;
    int const i = cx * (box->h + 1) + cz;

    if( box->projected[i] == 0 )
        box->projected[i] = app_world_project_at(app, (box->x0 + cx) * 128, (box->z0 + cz) * 128,
                                      box->heights[i], &box->sx[i], &box->sy[i])
                                      ? 1
                                      : 2;
    *out_x = box->sx[i];
    *out_y = box->sy[i];
    return box->projected[i] == 1;
}

/** A fill class's colour (0xRRGGBB): the layer's legend colour, and for the
 *  settings classes one muted tint per settings byte, mixed where bits meet. */
static uint32_t
app_coll_fill_rgb(uint8_t cls)
{
    switch( cls )
    {
    case EDITOR_COLL_DRAW_FILL_FLOOR: return EditorColl_LayerColor(EDITOR_COLL_LAYER_WALK_FLOOR);
    case EDITOR_COLL_DRAW_FILL_WALK_LOC: return EditorColl_LayerColor(EDITOR_COLL_LAYER_WALK_LOCS);
    case EDITOR_COLL_DRAW_FILL_PROJ_LOC: return EditorColl_LayerColor(EDITOR_COLL_LAYER_PROJ_LOCS);
    case EDITOR_COLL_DRAW_FILL_SIGHT: return EditorColl_LayerColor(EDITOR_COLL_LAYER_SIGHT);
    default: break;
    }
    {
        int const v = cls - EDITOR_COLL_DRAW_FILL_SETTINGS;
        int r = 0;
        int g = 0;
        int b = 0;
        int n = 0;
        /* Greens and yellows only: blue is projectile's, red walk's, violet
         * sight's, so a settings tint never reads as a blocking layer. */
        if( v & RSCACHE_FLOFLAG_BLOCK )
            r += 0x98, g += 0xB0, b += 0x70, n++;
        if( v & RSCACHE_FLOFLAG_LINK_BELOW )
            r += 0x58, g += 0xC0, b += 0x58, n++;
        if( v & RSCACHE_FLOFLAG_REMOVE_ROOF )
            r += 0x40, g += 0xB0, b += 0x90, n++;
        if( v & RSCACHE_FLOFLAG_VIS_BELOW )
            r += 0x70, g += 0xA0, b += 0xA0, n++;
        if( n == 0 )
            return EditorColl_LayerColor(EDITOR_COLL_LAYER_TILE_FLAGS);
        return (uint32_t)((r / n) << 16 | (g / n) << 8 | (b / n));
    }
}

static uint32_t
app_coll_line_rgb(uint8_t cls)
{
    if( cls >= EDITOR_COLL_DRAW_LINE_REGION )
        return app_coll_fill_rgb((uint8_t)(cls - EDITOR_COLL_DRAW_LINE_REGION));
    switch( cls )
    {
    case EDITOR_COLL_DRAW_LINE_PROJ: return EditorColl_LayerColor(EDITOR_COLL_LAYER_PROJ_WALLS);
    case EDITOR_COLL_DRAW_LINE_SIGHT: return EditorColl_LayerColor(EDITOR_COLL_LAYER_SIGHT);
    default: return EditorColl_LayerColor(EDITOR_COLL_LAYER_WALK_WALLS);
    }
}

/** A line's colour with its alpha: a region's edge a little see-through,
 *  a wall's solid. */
static uint32_t
app_coll_line_argb(uint8_t cls)
{
    uint32_t const alpha = cls >= EDITOR_COLL_DRAW_LINE_REGION ? 0x70u : 0xFFu;
    return alpha << 24 | app_coll_line_rgb(cls);
}

/** A fill's transparency (0 opaque .. 255 none): an isolated blocked tile
 *  readable, a region a faint wash, settings fainter, all fading out over
 *  the far part of the draw distance. */
static int
app_coll_fill_trans(
    uint8_t cls,
    int region,
    int dist16,
    int fade_from16,
    int fade_to16)
{
    int const base = cls >= EDITOR_COLL_DRAW_FILL_SETTINGS ? APP_COLL_SETTINGS_TRANS
                     : region                              ? APP_COLL_REGION_TRANS
                                                           : APP_COLL_FILL_TRANS;
    if( dist16 <= fade_from16 )
        return base;
    return base + (255 - base) * (dist16 - fade_from16) / (fade_to16 - fade_from16 + 1);
}

static int
app_coll_item_cmp(
    const void* a,
    const void* b)
{
    struct AppCollItem const* x = a;
    struct AppCollItem const* y = b;
    if( x->dist16 != y->dist16 )
        return x->dist16 < y->dist16 ? -1 : 1;
    if( x->kind != y->kind )
        return x->kind < y->kind ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

static int
app_coll_item_fills_first(
    const void* a,
    const void* b)
{
    struct AppCollItem const* x = a;
    struct AppCollItem const* y = b;
    if( (x->kind == 2) != (y->kind == 2) )
        return x->kind == 2 ? -1 : 1;
    return app_coll_item_cmp(a, b);
}

static int
app_coll_dist16(
    int cam_x,
    int cam_z,
    int x16,
    int z16)
{
    double const dx = (double)x16 - cam_x * 16 - 8;
    double const dz = (double)z16 - cam_z * 16 - 8;
    return (int)sqrt(dx * dx + dz * dz);
}

/* The collision layers as WORLD geometry, for a renderer that depth-tests
 * END_3D's world overlay (App_SetRendererWorldOverlay): built in the overlay
 * phase, handed to the frame once by app_map_editor_world_overlay. */
enum
{
    APP_COLL_WORLD_VERTS_MAX = 6 * 24000,
    /** How far above the ground the overlay lies, height units (negative is
     *  up): with the device's depth bias, what keeps it off the ground's own
     *  depth without lifting it visibly. */
    APP_COLL_WORLD_LIFT = 3,
};
static struct AppWorldOverlayVerts s_world_verts;
/** Where the lines start: fills before, lines and dots after. */
static int s_world_line_first;

struct ToriRS_WorldOverlayVertex const*
app_map_editor_world_overlay(
    struct App* app,
    int* out_count,
    int* out_line_first)
{
    struct ToriRS_WorldOverlayVertex const* mark_fills;
    struct ToriRS_WorldOverlayVertex const* mark_lines;
    int mark_fill_count;
    int mark_line_count;
    int line_first;

    assert(app);
    assert(out_count);
    assert(out_line_first);
    (void)app;
    line_first = s_world_line_first < s_world_verts.count ? s_world_line_first : s_world_verts.count;
    /* The plugins' in-scene tile markers (app_world_overlay_mark_tile) join
     * it: their washes after the collision fills, their borders after the
     * collision lines, so the renderer's covered-lines pass treats them alike.
     * They stand until the overlay list is emptied, a retained frame
     * included; the collision part is this frame's only. */
    app_world_overlay_marks(&mark_fills, &mark_fill_count, &mark_lines, &mark_line_count);
    if( mark_fill_count + mark_line_count > 0 )
    {
        int const lines = s_world_verts.count - line_first;
        struct ToriRS_WorldOverlayVertex* at;

        (void)AppWorldOverlayVerts_Add(&s_world_verts, mark_fill_count + mark_line_count);
        at = s_world_verts.at + line_first;
        memmove(at + mark_fill_count, at, (size_t)lines * sizeof(*at));
        if( mark_fill_count > 0 )
            memcpy(at, mark_fills, (size_t)mark_fill_count * sizeof(*at));
        if( mark_line_count > 0 )
            memcpy(at + mark_fill_count + lines, mark_lines, (size_t)mark_line_count * sizeof(*at));
        line_first += mark_fill_count;
    }
    /* Once: a frame whose overlay phase built nothing hands nothing on. */
    *out_count = s_world_verts.count;
    *out_line_first = line_first;
    s_world_line_first = 0;
    if( *out_count == 0 )
        AppWorldOverlayVerts_Free(&s_world_verts);
    s_world_verts.count = 0;
    return s_world_verts.at;
}

/** One world-space quad (two triangles), corners in order round it. */
static void
app_coll_world_quad(
    const float* x,
    const float* y,
    const float* z,
    uint32_t argb)
{
    static const int k_order[6] = { 0, 1, 2, 0, 2, 3 };

    struct ToriRS_WorldOverlayVertex* v;

    if( s_world_verts.count + 6 > APP_COLL_WORLD_VERTS_MAX )
    {
        s_coll_stats.truncated++;
        return;
    }
    v = AppWorldOverlayVerts_Add(&s_world_verts, 6);
    for( int i = 0; i < 6; i++, v++ )
    {
        v->x = x[k_order[i]];
        v->y = y[k_order[i]];
        v->z = z[k_order[i]];
        v->argb = argb;
    }
}

/** The ground at fine (fx, fz) on `level`, lifted. */
static float
app_coll_world_y(
    struct App* app,
    int fx,
    int fz,
    int level)
{
    return (float)(World_HeightAt(app->world, fx, fz, level) - APP_COLL_WORLD_LIFT);
}

/** A line's half width on the ground, fine units, for one `dist` fine units
 *  from the eye: about a pixel and a half at every distance. */
static float
app_coll_world_half_width(
    struct App* app,
    int fx,
    int fz)
{
    double const dx = fx - app->world_views.frame->world_camera_pos.x;
    double const dz = fz - app->world_views.frame->world_camera_pos.z;
    double const hw = sqrt(dx * dx + dz * dz) / 380.0;
    return (float)(hw < 3.0 ? 3.0 : hw > 18.0 ? 18.0 : hw);
}

/**
 * Draw the layers `layers` on `level` over the scene-tile box round the
 * camera (`cam_x`, `cam_z`, draw distance `radius`): read the cells, build
 * the geometry, push nearest first.
 */
static void
app_coll_draw(
    struct App* app,
    uint32_t layers,
    int level,
    int cam_x,
    int cam_z,
    int radius)
{
    struct World* world = app->world;
    struct AppCollView* const view = app_coll_view();
    struct AppCollBox* const box = &view->box;
    struct EditorCollDrawOut* const draw = &view->draw;
    struct AppCollItem* items;
    struct EditorCollDrawIn in;
    int const scene = world->_scene_size;
    int bx0 = cam_x - radius;
    int bz0 = cam_z - radius;
    int bx1 = cam_x + radius;
    int bz1 = cam_z + radius;
    int count = 0;
    int limit;
    int width = 1;
    int const fade_from16 = radius * 16 * APP_COLL_FADE_FROM_PCT / 100;
    int const fade_to16 = radius * 16;

    /* Not the scene's outer ring: collision_map_reset's sentinel, never the
     * map's (app_coll_tile), and the heightmap has no corner past it. */
    if( bx0 < 1 )
        bx0 = 1;
    if( bz0 < 1 )
        bz0 = 1;
    if( bx1 > scene - 2 )
        bx1 = scene - 2;
    if( bz1 > scene - 2 )
        bz1 = scene - 2;
    if( bx1 - bx0 + 1 > EDITOR_COLL_DRAW_MAX )
        bx1 = bx0 + EDITOR_COLL_DRAW_MAX - 1;
    if( bz1 - bz0 + 1 > EDITOR_COLL_DRAW_MAX )
        bz1 = bz0 + EDITOR_COLL_DRAW_MAX - 1;
    if( bx1 < bx0 || bz1 < bz0 )
        return;
    box->x0 = bx0;
    box->z0 = bz0;
    box->w = bx1 - bx0 + 1;
    box->h = bz1 - bz0 + 1;
    box->level = level;

    /* The 2D overlay is drawn over the finished scene, so under a shown roof
     * it would lie across the roof: with planes above this one drawn (and
     * not x-ray), the tiles a roof covers (Remove roof, the client's own
     * "indoors" bit) are left out. The depth path needs none of this: the
     * roof covers them by depth. */
    int const roof_cull = !(layers & EDITOR_VIEW_STATE_LAYER_COLL_XRAY) && !app->render_mode.renderer_world_overlay
                          && (app_map_editor_view_state_mask(app) >> (level + 1)) != 0;

    /* Cells from the rasters of the squares the box touches (one grid across
     * square borders, so an edge on a border is still decided once), and the
     * painter's round draw distance as the drawn mask: no line over tiles
     * the painter left out. */
    {
        const struct EditorCollRaster* rasters[16];
        int keys[16][2];
        int n = 0;
        for( int mx = (bx0 + world->_base_tile_x) >> 6; mx <= (bx1 + world->_base_tile_x) >> 6; mx++ )
            for( int mz = (bz0 + world->_base_tile_z) >> 6; mz <= (bz1 + world->_base_tile_z) >> 6 && n < 16; mz++ )
            {
                keys[n][0] = mx;
                keys[n][1] = mz;
                rasters[n] = EditorCollCache_Get(&view->cache, mx, mz, level, app_coll_tile, app);
                s_coll_stats.rasters++;
                n++;
            }
        for( int x = 0; x < box->w; x++ )
        {
            for( int z = 0; z < box->h; z++ )
            {
                int const ax = bx0 + x + world->_base_tile_x;
                int const az = bz0 + z + world->_base_tile_z;
                int const dx = bx0 + x - cam_x;
                int const dz = bz0 + z - cam_z;
                uint32_t c = 0;
                for( int r = 0; r < n; r++ )
                    if( keys[r][0] == ax >> 6 && keys[r][1] == az >> 6 )
                    {
                        c = rasters[r]->cells[(ax & 63) * EDITOR_COLL_SQUARE + (az & 63)];
                        break;
                    }
                box->cells[x * box->h + z] = c;
                box->drawn[x * box->h + z] =
                    dx * dx + dz * dz <= radius * radius
                    && !(roof_cull && (World_TileFlagGet(world, bx0 + x, bz0 + z, level) & RSCACHE_FLOFLAG_REMOVE_ROOF));
            }
        }
    }
    for( int cx = 0; cx <= box->w; cx++ )
        for( int cz = 0; cz <= box->h; cz++ )
        {
            int const i = cx * (box->h + 1) + cz;
            box->heights[i] = World_HeightAt(world, (bx0 + cx) * 128, (bz0 + cz) * 128, level);
            box->projected[i] = 0;
        }

    memset(&in, 0, sizeof(in));
    in.w = box->w;
    in.h = box->h;
    in.cells = box->cells;
    in.drawn = box->drawn;
    in.heights = box->heights;
    in.layers = layers;
    in.plane_tolerance = APP_COLL_PLANE_TOLERANCE;
    EditorCollDraw_Build(&in, draw);
    count = draw->fill_count + draw->edge_count + draw->dot_count;
    if( count > view->item_capacity )
    {
        view->items = ToriMem_Realloc(ToriMem_Editor(), view->items, (size_t)count * sizeof(*view->items));
        assert(view->items);
        view->item_capacity = count;
    }
    items = view->items;
    count = 0;

    /* Line width by how big a tile is on screen at the camera: 2 px close
     * in, 1 px further out. */
    {
        int ax;
        int ay;
        int bx;
        int by;
        int const tx = cam_x - bx0 < 0 ? 0 : cam_x - bx0 >= box->w ? box->w - 1 : cam_x - bx0;
        int const tz = cam_z - bz0 < 0 ? 0 : cam_z - bz0 >= box->h ? box->h - 1 : cam_z - bz0;
        if( app_coll_corner(app, tx, tz, &ax, &ay) && app_coll_corner(app, tx + 1, tz, &bx, &by) )
            width = abs(bx - ax) + abs(by - ay) >= 40 ? 2 : 1;
    }

    for( int i = 0; i < draw->fill_count; i++ )
    {
        struct EditorCollDrawFillRect const* r = &draw->fills[i];
        items[count].kind = 2;
        items[count].index = i;
        items[count].dist16 = app_coll_dist16(cam_x - bx0, cam_z - bz0, (r->x0 + r->x1) * 8, (r->z0 + r->z1) * 8);
        count++;
    }
    for( int i = 0; i < draw->edge_count; i++ )
    {
        struct EditorCollDrawEdge const* e = &draw->edges[i];
        items[count].kind = 0;
        items[count].index = i;
        items[count].dist16 = app_coll_dist16(cam_x - bx0, cam_z - bz0, (e->x0 + e->x1) * 8, (e->z0 + e->z1) * 8);
        count++;
    }
    for( int i = 0; i < draw->dot_count; i++ )
    {
        struct EditorCollDrawDot const* d = &draw->dots[i];
        items[count].kind = 1;
        items[count].index = i;
        items[count].dist16 = app_coll_dist16(cam_x - bx0, cam_z - bz0, d->x * 16, d->z * 16);
        count++;
    }
    qsort(items, (size_t)count, sizeof(items[0]), app_coll_item_cmp);

    /* Under a depth renderer, unless x-ray is on: world geometry, depth
     * tested, so locs, walls and roofs in front cover it. No stage budget
     * applies; the vertex array is the cap. */
    if( app->render_mode.renderer_world_overlay && !(layers & EDITOR_VIEW_STATE_LAYER_COLL_XRAY) )
    {
        /* Fills first, then the lines (the renderer draws those a second
         * time, faintly, where something covers them). */
        qsort(items, (size_t)count, sizeof(items[0]), app_coll_item_fills_first);
        int line_first = -1;
        for( int k = 0; k < count; k++ )
        {
            struct AppCollItem const* it = &items[k];
            float x[4];
            float y[4];
            float z[4];
            if( it->kind != 2 && line_first < 0 )
                line_first = s_world_verts.count;
            if( it->kind == 2 )
            {
                struct EditorCollDrawFillRect const* r = &draw->fills[it->index];
                int const trans = app_coll_fill_trans(r->cls, draw->fill_region[it->index], it->dist16,
                    fade_from16, fade_to16);
                int const cx[4] = { r->x0, r->x1, r->x1, r->x0 };
                int const cz[4] = { r->z0, r->z0, r->z1, r->z1 };
                if( trans >= 248 )
                    continue;
                for( int c = 0; c < 4; c++ )
                {
                    x[c] = (float)((bx0 + cx[c]) * 128);
                    z[c] = (float)((bz0 + cz[c]) * 128);
                    y[c] = (float)(box->heights[cx[c] * (box->h + 1) + cz[c]] - APP_COLL_WORLD_LIFT);
                }
                app_coll_world_quad(x, y, z, (uint32_t)(255 - trans) << 24 | app_coll_fill_rgb(r->cls));
                s_coll_stats.fills++;
            }
            else if( it->kind == 0 )
            {
                struct EditorCollDrawEdge const* e = &draw->edges[it->index];
                int const along_x = e->z0 == e->z1;
                int const off = e->side * APP_COLL_INSET;
                int const fx0 = (bx0 + e->x0) * 128 + (along_x ? 0 : off);
                int const fz0 = (bz0 + e->z0) * 128 + (along_x ? off : 0);
                int const fx1 = (bx0 + e->x1) * 128 + (along_x ? 0 : off);
                int const fz1 = (bz0 + e->z1) * 128 + (along_x ? off : 0);
                float const hw = app_coll_world_half_width(app, (fx0 + fx1) / 2, (fz0 + fz1) / 2);
                /* A ribbon on the ground, the run's two ends its middle line. */
                x[0] = (float)fx0 - (along_x ? 0.0f : hw);
                z[0] = (float)fz0 - (along_x ? hw : 0.0f);
                x[1] = (float)fx1 - (along_x ? 0.0f : hw);
                z[1] = (float)fz1 - (along_x ? hw : 0.0f);
                x[2] = (float)fx1 + (along_x ? 0.0f : hw);
                z[2] = (float)fz1 + (along_x ? hw : 0.0f);
                x[3] = (float)fx0 + (along_x ? 0.0f : hw);
                z[3] = (float)fz0 + (along_x ? hw : 0.0f);
                for( int c = 0; c < 4; c++ )
                    y[c] = app_coll_world_y(app, c == 0 || c == 3 ? fx0 : fx1, c == 0 || c == 3 ? fz0 : fz1, level);
                app_coll_world_quad(x, y, z, app_coll_line_argb(e->cls));
                s_coll_stats.strokes++;
            }
            else
            {
                struct EditorCollDrawDot const* d = &draw->dots[it->index];
                int const fx = (bx0 + d->x) * 128;
                int const fz = (bz0 + d->z) * 128;
                float const r = 2.0f * app_coll_world_half_width(app, fx, fz);
                float const gy = app_coll_world_y(app, fx, fz, level);
                x[0] = (float)fx - r, z[0] = (float)fz;
                x[1] = (float)fx, z[1] = (float)fz - r;
                x[2] = (float)fx + r, z[2] = (float)fz;
                x[3] = (float)fx, z[3] = (float)fz + r;
                y[0] = y[1] = y[2] = y[3] = gy;
                app_coll_world_quad(x, y, z, app_coll_line_argb(d->cls));
                s_coll_stats.dots++;
            }
        }
        s_world_line_first = line_first < 0 ? s_world_verts.count : line_first;
        s_coll_stats.items = s_world_verts.count / 3;
        s_coll_stats.world_vertices = s_world_verts.count;
        return;
    }

    /* Where the stage runs out, nearest first: everything past it is as far
     * or further, so what goes is a ring, not holes. */
    limit = OVERLAY_STAGE_WORLD_MAX - APP_COLL_RESERVE - app->overlays.world_count;
    s_coll_stats.simplified_beyond = -1;
    {
        int spent = 0;
        int k = 0;
        for( ; k < count; k++ )
        {
            spent += items[k].kind == 0 ? 1 : 6;
            if( spent > limit )
                break;
        }
        if( k < count )
        {
            s_coll_stats.truncated = count - k;
            s_coll_stats.simplified_beyond = items[k].dist16 / 16;
        }
        count = k;
    }
    /* Fills first, then the lines and dots over them: a fill never tints
     * the line on its own edge. */
    qsort(items, (size_t)count, sizeof(items[0]), app_coll_item_fills_first);
    for( int k = 0; k < count; k++ )
    {
        struct AppCollItem const* it = &items[k];
        if( it->kind == 2 )
        {
            struct EditorCollDrawFillRect const* r = &draw->fills[it->index];
            int const cx[4] = { r->x0, r->x1, r->x1, r->x0 };
            int const cz[4] = { r->z0, r->z0, r->z1, r->z1 };
            int px[4];
            int py[4];
            int const trans = app_coll_fill_trans(r->cls, draw->fill_region[it->index], it->dist16,
                fade_from16, fade_to16);
            int ok = 1;
            if( trans >= 248 )
                continue;
            for( int c = 0; c < 4 && ok; c++ )
                ok = app_coll_corner(app, cx[c], cz[c], &px[c], &py[c]);
            if( !ok || app_coll_off_view(app, px, py, 4) )
                continue;
            app_overlay_push_polygon_filled(app, px, py, 4, 0xFF000000u | app_coll_fill_rgb(r->cls), trans);
            s_coll_stats.fills++;
            s_coll_stats.items += 6;
        }
        else if( it->kind == 0 )
        {
            struct EditorCollDrawEdge const* e = &draw->edges[it->index];
            int xs[2];
            int ys[2];
            if( e->side == 0 )
            {
                if( !app_coll_corner(app, e->x0, e->z0, &xs[0], &ys[0])
                    || !app_coll_corner(app, e->x1, e->z1, &xs[1], &ys[1]) )
                    continue;
            }
            else
            {
                /* One side blocks: the line sits a little inside that tile,
                 * on its own ground, so which side it is shows. */
                int const along_x = e->z0 == e->z1;
                int const off = e->side * APP_COLL_INSET;
                int fx[2] = { (bx0 + e->x0) * 128, (bx0 + e->x1) * 128 };
                int fz[2] = { (bz0 + e->z0) * 128, (bz0 + e->z1) * 128 };
                int ok = 1;
                for( int p = 0; p < 2; p++ )
                {
                    if( along_x )
                        fz[p] += off;
                    else
                        fx[p] += off;
                    ok = ok
                         && app_world_project_at(
                             app, fx[p], fz[p], World_HeightAt(world, fx[p], fz[p], level), &xs[p], &ys[p]);
                }
                if( !ok )
                    continue;
            }
            if( app_coll_off_view(app, xs, ys, 2) )
                continue;
            {
                /* A 2D line has no alpha: a region's edge is drawn darker
                 * instead, so it stays quieter than a wall. */
                uint32_t rgb = app_coll_line_rgb(e->cls);
                if( e->cls >= EDITOR_COLL_DRAW_LINE_REGION )
                    rgb = ((rgb >> 16 & 0xFFu) * 5 / 10) << 16 | ((rgb >> 8 & 0xFFu) * 5 / 10) << 8
                          | ((rgb & 0xFFu) * 5 / 10);
                app_overlay_push_segment(app, xs[0], ys[0], xs[1], ys[1], 0xFF000000u | rgb, width);
            }
            s_coll_stats.strokes++;
            s_coll_stats.items++;
        }
        else
        {
            struct EditorCollDrawDot const* d = &draw->dots[it->index];
            int const rd = width + 2;
            int x;
            int y;
            int px[4];
            int py[4];
            if( !app_coll_corner(app, d->x, d->z, &x, &y) )
                continue;
            px[0] = x - rd, py[0] = y;
            px[1] = x, py[1] = y - rd;
            px[2] = x + rd, py[2] = y;
            px[3] = x, py[3] = y + rd;
            if( app_coll_off_view(app, px, py, 4) )
                continue;
            app_overlay_push_polygon_filled(app, px, py, 4, 0xFF000000u | app_coll_line_rgb(d->cls), 0);
            s_coll_stats.dots++;
            s_coll_stats.items += 6;
        }
    }
}

/** The face the legend and the readout are drawn in: the editor chrome's
 *  small UI face (Inter, the panels' own), else the minimenu's bitmap face
 *  in a session whose chrome names no UI face. */
static int
app_view_font(
    struct App* app,
    struct ToriDraw_Font const** out_font)
{
    int ids[TORIRS_CHROME_FONT_SLOT_COUNT];
    int id = -1;

    if( app->tree )
    {
        UITreeSceneBridge_EnsureDebugFonts(&app->bridge, ids);
        id = ids[TORIRS_CHROME_FONT_UI_SMALL] >= 0 ? ids[TORIRS_CHROME_FONT_UI_SMALL] : ids[TORIRS_CHROME_FONT_UI];
    }
    if( id < 0 )
        id = app_minimenu_font_scene_id(app);
    *out_font = id >= 0 ? ToriDraw_SceneFontGet(app->scene, id) : NULL;
    return id;
}

/** `text`'s width in `font` (7 px a character when the face is not
 *  resident yet). */
static int
app_view_text_width(
    struct ToriDraw_Font const* font,
    const char* text)
{
    int w = 0;

    if( !font )
        return (int)strlen(text) * 7;
    for( const unsigned char* c = (const unsigned char*)text; *c; c++ )
        w += font->draw_width[*c];
    return w;
}

/** A line of legend or readout text, left-aligned at `x` (or right-aligned
 *  to `x` when `right`), baseline `y`. TEXT items are centred on their x, so
 *  the text is measured in the face it is drawn in. */
static void
app_view_text_at(
    struct App* app,
    int x,
    int y,
    uint32_t color,
    const char* text,
    int right)
{
    struct UITreeEntityOverlay item;
    struct ToriDraw_Font const* font;
    int const font_id = app_view_font(app, &font);
    int w;

    if( font_id < 0 )
        return;
    w = app_view_text_width(font, text);
    memset(&item, 0, sizeof(item));
    item.kind = UITREE_ENTITY_OVERLAY_TEXT;
    item.font_id = font_id;
    item.x = (right ? x - w : x) + w / 2;
    item.y = y;
    item.color = color;
    snprintf(item.text, sizeof(item.text), "%s", text);
    app_overlay_push(app, &item);
}

static void
app_view_text(
    struct App* app,
    int x,
    int y,
    uint32_t color,
    const char* text)
{
    app_view_text_at(app, x, y, color, text, 0);
}

/** `n` with thousands separators ("12,345"). */
static void
app_view_count_text(
    int n,
    char* out,
    size_t size)
{
    if( n >= 1000000 )
        snprintf(out, size, "%d,%03d,%03d", n / 1000000, n / 1000 % 1000, n % 1000);
    else if( n >= 1000 )
        snprintf(out, size, "%d,%03d", n / 1000, n % 1000);
    else
        snprintf(out, size, "%d", n);
}

static void
app_view_rect(
    struct App* app,
    int x,
    int y,
    int w,
    int h,
    uint32_t color,
    int trans)
{
    struct UITreeEntityOverlay item;

    memset(&item, 0, sizeof(item));
    item.kind = UITREE_ENTITY_OVERLAY_RECT;
    item.x = x;
    item.y = y;
    item.w = w;
    item.h = h;
    item.color = color;
    item.trans = trans;
    app_overlay_push(app, &item);
}

/** The settings byte as letters: B block, L link below, R remove roof, V
 *  visible below. */
static void
app_view_settings_text(
    int settings,
    char* out,
    size_t size)
{
    snprintf(out, size, "%s%s%s%s%s", settings & RSCACHE_FLOFLAG_BLOCK ? "B" : "",
        settings & RSCACHE_FLOFLAG_LINK_BELOW ? "L" : "", settings & RSCACHE_FLOFLAG_REMOVE_ROOF ? "R" : "",
        settings & RSCACHE_FLOFLAG_VIS_BELOW ? "V" : "",
        (settings & (RSCACHE_FLOFLAG_BLOCK | RSCACHE_FLOFLAG_LINK_BELOW | RSCACHE_FLOFLAG_REMOVE_ROOF
                        | RSCACHE_FLOFLAG_VIS_BELOW))
            ? ""
            : "-");
}

/** Ask for loc record `loc_id` (the provider keeps a bounded set and drops
 *  ones a bake no longer needs): the inspector's next look lists it. Recent
 *  asks are remembered so a readout drawn every frame asks once. */
static void
app_coll_request_loc(
    struct App* app,
    int loc_id)
{
    static int s_asked[64];
    static int s_next;
    struct ToriRS_Task* task;

    for( int i = 0; i < 64; i++ )
        if( s_asked[i] == loc_id + 1 )
            return;
    s_asked[s_next] = loc_id + 1;
    s_next = (s_next + 1) % 64;
    task = CreateTask_LocLoad(app->provider, loc_id);
    if( task )
        App_WorkLater(app, task);
}

int
app_map_editor_collision_inspect(
    struct App* app,
    int x,
    int z,
    int level,
    struct EditorCollInspect* out)
{
    enum
    {
        LOCS_MAX = 1024
    };
    struct EditorCollLocIn* locs;
    struct World* world = app->world;
    int count = 0;
    int loading = 0;
    int dropped = 0;
    int settings[4] = { 0, 0, 0, 0 };
    int flags = -1;
    int sx;
    int sz;

    assert(app);
    assert(out);
    if( !world || !app->map_editor || level < 0 || level > 3 )
        return 0;
    sx = x - world->_base_tile_x;
    sz = z - world->_base_tile_z;
    if( sx < 0 || sz < 0 || sx >= world->_scene_size || sz >= world->_scene_size )
        return 0;
    locs = ToriMem_Alloc(ToriMem_Editor(), LOCS_MAX * sizeof(*locs));
    assert(locs);
    for( int c = 0; c < 4; c++ )
        settings[c] = World_TileFlagGet(world, sx, sz, c);
    if( world->collision_maps[level] )
        flags = collision_map_tile(world->collision_maps[level], sx, sz);

    /* Every loc the documents place within reach: the collision the editor
     * computes comes from these, so these are what can explain it. */
    for( int mx = (x - EDITOR_COLL_INSPECT_REACH) >> 6; mx <= (x + EDITOR_COLL_INSPECT_REACH) >> 6; mx++ )
    {
        for( int mz = (z - EDITOR_COLL_INSPECT_REACH) >> 6; mz <= (z + EDITOR_COLL_INSPECT_REACH) >> 6; mz++ )
        {
            struct Editor_Square const* square = Editor_DocFindSquare(&app->map_editor->session->doc, mx, mz);
            if( !square || !square->loaded )
                continue;
            for( int i = 0; i < square->loc_count; i++ )
            {
                struct Editor_Loc const* l = &square->locs[i];
                int const ax = mx * 64 + l->x;
                int const az = mz * 64 + l->z;
                struct ToriRS_Location* cfg;
                struct EditorCollLocIn* in;
                if( ax < x - EDITOR_COLL_INSPECT_REACH || ax > x + 1 || az < z - EDITOR_COLL_INSPECT_REACH
                    || az > z + 1 )
                    continue;
                /* Only the cache levels that can collide on `level` (itself,
                 * or the one above under a bridge). The loop stopped at the
                 * array's 256 before: in Lumbridge castle's dense square the
                 * locs of all four levels within reach passed it, and the
                 * chairs (chair_redseat, 5614) late in the .jl2 were never
                 * looked at -- the 22 "unexplained" tiles. */
                if( l->level != level && l->level != level + 1 )
                    continue;
                if( count >= LOCS_MAX )
                {
                    dropped++;
                    continue;
                }
                struct ToriRS_Location* child;
                int resolved = l->loc_id;
                int hidden = 0;
                if( !app->provider )
                    continue;
                cfg = CacheProvider_LocationGet(app->provider, l->loc_id);
                if( !cfg )
                {
                    /* Not resident (the provider let it go after the bake):
                     * asked for and counted, never silently skipped. */
                    app_coll_request_loc(app, l->loc_id);
                    loading++;
                    continue;
                }
                /* A var-driven (multiloc) loc collides as the child its vars
                 * pick (world_collision.u.c is handed the resolved record),
                 * not as its shell: the shell's blockwalk is what left 28
                 * Lumbridge-castle tiles unexplained. A chain that hides it
                 * stamps nothing. */
                child = cfg;
                if( app->world_builder )
                {
                    resolved = WorldBuilder_ResolveLocId(app->world_builder, l->loc_id);
                    if( resolved == -1 )
                    {
                        /* -1 is also "a child is not resident": the provider
                         * let the variants go after the bake, so the chain
                         * cannot be walked now. Ask for them and count it,
                         * rather than read the loc as hidden: that was the
                         * rest of Lumbridge castle's unexplained tiles (the
                         * 5614 pillars, the 12349 / 12350 walls). */
                        int asked = 0;
                        for( int t = 0; t < cfg->transform_count && cfg->transforms; t++ )
                            if( cfg->transforms[t] >= 0 && !CacheProvider_LocationGet(app->provider, cfg->transforms[t]) )
                            {
                                app_coll_request_loc(app, cfg->transforms[t]);
                                asked = 1;
                            }
                        loading += asked;
                        if( asked )
                            continue;
                        /* Every variant is resident and the chain still says
                         * none: hidden by its vars now. Listed (resolved -1,
                         * stamping nothing) so the inspection shows it. */
                        hidden = 1;
                        resolved = l->loc_id;
                    }
                    if( resolved >= 0 && resolved != l->loc_id )
                        child = CacheProvider_LocationGet(app->provider, resolved);
                    if( !child )
                    {
                        app_coll_request_loc(app, resolved);
                        loading++;
                        continue;
                    }
                    if( resolved < 0 )
                        resolved = l->loc_id;
                }
                in = &locs[count++];
                memset(in, 0, sizeof(*in));
                in->loc_id = l->loc_id;
                in->resolved_id = resolved;
                in->shape = l->shape;
                in->rotation = l->rotation;
                in->cache_level = l->level;
                in->x = ax;
                in->z = az;
                in->size_x = cfg->size_x;
                in->size_z = cfg->size_z;
                in->blockwalk = child->blocks_walk;
                in->blockrange = child->blocks_projectiles;
                in->active = child->is_interactive;
                if( hidden )
                {
                    in->resolved_id = -1;
                    in->blockwalk = 0;
                    in->blockrange = 0;
                }
                /* The client's record arrives with breakroutefinding already
                 * folded in (dat2_config_loc.h declared_blocks_*); the field
                 * itself is the server's. */
                in->breakroutefinding = -1;
                in->link_below = (World_TileFlagGet(world, ax - world->_base_tile_x, az - world->_base_tile_z, 1)
                                     & RSCACHE_FLOFLAG_LINK_BELOW)
                                 != 0;
                snprintf(in->name, sizeof(in->name), "%s", cfg->name);
            }
        }
    }
    EditorColl_Inspect(x, z, level, settings, flags, locs, count, out);
    ToriMem_Free(ToriMem_Editor(), locs);
    out->records_loading = loading;
    out->dropped += dropped;
    /* The loaded window's outer ring holds collision_map_reset's sentinel,
     * not the map: say so instead of calling every bit unexplained. */
    if( world->collision_maps[level]
        && (sx == 0 || sz == 0 || sx == world->collision_maps[level]->size_x - 1
            || sz == world->collision_maps[level]->size_z - 1) )
    {
        out->window_edge = 1;
        out->unexplained = 0;
    }
    return 1;
}

/** The legend (bottom left): one row per layer that is on, its swatch drawn
 *  the way the layer is (a line for walls, a fill for the rest), the Tile
 *  inspector's name, and how many tiles of the loaded window it holds on
 *  the active level. */
static void
app_view_legend(
    struct App* app,
    uint32_t layers,
    int level)
{
    static const int k_line_layer[EDITOR_COLL_LAYER_COUNT] = { 1, 0, 0, 1, 0, 0, 0 };
    struct World* world = app->world;
    struct EditorCollCache* const cache = app_coll_view_cache();
    int const vx = app->world_views.emit_desc.x;
    int const vy = app->world_views.emit_desc.y;
    int const vh = app->world_views.emit_desc.h;
    int const row = 15;
    int counts[EDITOR_COLL_LAYER_COUNT];
    int rows = 1;
    int both;
    int y;
    char line[UITREE_ENTITY_OVERLAY_TEXT_LEN];

    memset(counts, 0, sizeof(counts));
    /* Every square of the loaded window on this level (16 at most; a raster
     * is rebuilt only when an edit or a rebake dirtied it). */
    for( int mx = world->_base_tile_x >> 6; mx <= (world->_base_tile_x + world->_scene_size - 1) >> 6; mx++ )
        for( int mz = world->_base_tile_z >> 6; mz <= (world->_base_tile_z + world->_scene_size - 1) >> 6; mz++ )
        {
            const struct EditorCollRaster* r = EditorCollCache_Get(cache, mx, mz, level, app_coll_tile, app);
            for( int l = 0; l < EDITOR_COLL_LAYER_COUNT; l++ )
                counts[l] += r->counts[l];
        }
    for( int l = 0; l < EDITOR_COLL_LAYER_COUNT; l++ )
        rows += (layers & EditorColl_LayerBit((enum EditorCollLayer)l)) != 0;
    /* Walk and projectile both on: say which colour a tile in both takes. */
    both = (layers & (EDITOR_VIEW_STATE_LAYER_COLL_PROJ_WALLS | EDITOR_VIEW_STATE_LAYER_COLL_PROJ_LOCS
                         | EDITOR_VIEW_STATE_LAYER_COLL_SIGHT))
           && (layers & (EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS | EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS));
    rows += both + (s_coll_stats.simplified_beyond >= 0) + app->render_mode.renderer_world_overlay;
    y = vy + vh - 10 - rows * row;
    app_view_rect(app, vx + 6, y - 4, 236, rows * row + 6, APP_COLL_LEGEND_BG, 70);
    snprintf(line, sizeof(line), "Collision, level %d", level);
    app_view_text(app, vx + 12, y + 10, 0xFFFFFFFFu, line);
    y += row;
    for( int l = 0; l < EDITOR_COLL_LAYER_COUNT; l++ )
    {
        uint32_t const rgb = EditorColl_LayerColor((enum EditorCollLayer)l);
        if( !(layers & EditorColl_LayerBit((enum EditorCollLayer)l)) )
            continue;
        if( k_line_layer[l] )
            app_view_rect(app, vx + 12, y + 5, 14, 2, 0xFF000000u | rgb, 0);
        else
            app_view_rect(app, vx + 13, y + 1, 12, 10, 0xFF000000u | rgb, 90);
        snprintf(line, sizeof(line), "%s", EditorColl_LayerName((enum EditorCollLayer)l));
        app_view_text(app, vx + 32, y + 10, 0xFFE0E0E0u, line);
        app_view_count_text(counts[l], line, sizeof(line));
        app_view_text_at(app, vx + 230, y + 10, 0xFFA8A8A8u, line, 1);
        y += row;
    }
    if( both )
    {
        app_view_text(app, vx + 12, y + 10, 0xFFA0A0A0u, "both: projectile colour wins");
        y += row;
    }
    if( app->render_mode.renderer_world_overlay )
    {
        struct EditorViewStateLink const* link = app_map_editor_view_link(app);
        int const xray = link && (link->state.layers & EDITOR_VIEW_STATE_LAYER_COLL_XRAY);
        app_view_text(app, vx + 12, y + 10, 0xFFA0A0A0u,
            xray ? "x-ray: drawn through walls (View menu)" : "on the ground; x-ray in the View menu");
        y += row;
    }
    if( s_coll_stats.simplified_beyond >= 0 )
    {
        snprintf(line, sizeof(line), "simplified beyond %d tiles", s_coll_stats.simplified_beyond);
        app_view_text(app, vx + 12, y + 10, 0xFFE0C080u, line);
    }
}

static void
app_view_inspector_readout(
    struct App* app,
    int level)
{
    struct EditorCollInspect inspect;
    struct App_WorldView const* frame = app->world_views.frame;
    struct Editor_Panel const* panel = &app->map_editor->editor_panel;
    int sx = -1;
    int sz = -1;
    int const vx = app->world_views.emit_desc.x;
    int const vy = app->world_views.emit_desc.y;
    int const vw = app->world_views.emit_desc.w;
    int const row = 14;
    int lines;
    int y;
    char line[UITREE_ENTITY_OVERLAY_TEXT_LEN];
    char s[4][8];

    /* The selected tile, else the tile under the pointer. */
    if( panel->sel_kind == EDITOR_SELECTION_TERRAIN )
    {
        sx = panel->sel_scene_x;
        sz = panel->sel_scene_z;
    }
    else if( frame->world_hover_tile_x >= 0 )
    {
        sx = frame->world_hover_tile_x;
        sz = frame->world_hover_tile_z;
    }
    if( sx < 0
        || !app_map_editor_collision_inspect(
            app, sx + app->world->_base_tile_x, sz + app->world->_base_tile_z, level, &inspect) )
    {
        s_coll_stats.inspect_x = -1;
        return;
    }
    s_coll_stats.inspect_x = inspect.x;
    s_coll_stats.inspect_z = inspect.z;
    s_coll_stats.inspect_level = level;
    lines = 3 + (inspect.terrain_block_levels ? 1 : 0) + (inspect.contributor_count < 6 ? inspect.contributor_count : 6)
            + (inspect.unexplained || inspect.window_edge ? 1 : 0);
    y = vy + 8;
    app_view_rect(app, vx + vw - 440, y - 2, 432, lines * row + 6, APP_COLL_LEGEND_BG, 80);
    snprintf(line, sizeof(line), "Tile %d,%d level %d: flags 0x%x (Why blocked)", inspect.x, inspect.z, level,
        inspect.flags < 0 ? 0 : inspect.flags);
    app_view_text(app, vx + vw - 434, y + 10, 0xFFFFFFFFu, line);
    y += row;
    for( int c = 0; c < 4; c++ )
        app_view_settings_text(inspect.settings[c], s[c], sizeof(s[c]));
    snprintf(line, sizeof(line), "settings c0 %s c1 %s c2 %s c3 %s%s", s[0], s[1], s[2], s[3],
        inspect.link_below ? " (bridge)" : "");
    app_view_text(app, vx + vw - 434, y + 10, 0xFFE0E0E0u, line);
    y += row;
    snprintf(line, sizeof(line), "cache level %d, drawn %d, collision %d", inspect.cache_level, level, level);
    app_view_text(app, vx + vw - 434, y + 10, 0xFFE0E0E0u, line);
    y += row;
    if( inspect.terrain_block_levels )
    {
        snprintf(line, sizeof(line), "terrain Block setting (cache levels mask 0x%x) -> FLOOR",
            inspect.terrain_block_levels);
        app_view_text(app, vx + vw - 434, y + 10, 0xFFFFE040u, line);
        y += row;
    }
    for( int i = 0; i < inspect.contributor_count && i < 6; i++ )
    {
        struct EditorCollContributor const* c = &inspect.contributors[i];
        snprintf(line, sizeof(line), "%.20s #%d sh%d r%d walk%d range%d act%d -> 0x%x", c->loc.name, c->loc.loc_id,
            c->loc.shape, c->loc.rotation, c->loc.blockwalk, c->loc.blockrange, c->loc.active, c->bits);
        app_view_text(app, vx + vw - 434, y + 10, 0xFFFFC080u, line);
        y += row;
    }
    if( inspect.window_edge )
        app_view_text(app, vx + vw - 434, y + 10, 0xFFFFA0A0u, "edge of the loaded window: its word is not the map's");
    else if( inspect.unexplained )
    {
        snprintf(line, sizeof(line), "unexplained bits 0x%x%s", inspect.unexplained,
            inspect.records_loading ? " (loc records loading)" : " (no listed cause)");
        app_view_text(app, vx + vw - 434, y + 10, 0xFFFFA0A0u, line);
    }
}

/** The chunk grid: every 8th tile line within APP_CHUNK_GRID_REACH of the
 *  focus, a segment per chunk so it follows the ground. */
static void
app_view_chunk_grid(
    struct App* app,
    const struct EditorViewState* st)
{
    struct World* world = app->world;
    int const fx = st->focus_x - world->_base_tile_x;
    int const fz = st->focus_z - world->_base_tile_z;
    int x0 = ((fx - APP_CHUNK_GRID_REACH) >> 3) << 3;
    int z0 = ((fz - APP_CHUNK_GRID_REACH) >> 3) << 3;
    int x1 = fx + APP_CHUNK_GRID_REACH;
    int z1 = fz + APP_CHUNK_GRID_REACH;

    if( x0 < 0 )
        x0 = 0;
    if( z0 < 0 )
        z0 = 0;
    if( x1 > world->_scene_size )
        x1 = world->_scene_size;
    if( z1 > world->_scene_size )
        z1 = world->_scene_size;
    for( int x = x0; x <= x1; x += 8 )
        for( int z = z0; z + 8 <= z1; z += 8 )
            app_coll_segment(app, x * 128, z * 128, x * 128, (z + 8) * 128, st->active_level, APP_CHUNK_GRID_COLOR, 1);
    for( int z = z0; z <= z1; z += 8 )
        for( int x = x0; x + 8 <= x1; x += 8 )
            app_coll_segment(app, x * 128, z * 128, (x + 8) * 128, z * 128, st->active_level, APP_CHUNK_GRID_COLOR, 1);
}

void
app_overlay_build_editor_view_layers(struct App* app)
{
    struct EditorViewStateLink const* link = app_map_editor_view_link(app);
    struct EditorViewState const* st;
    struct World* world = app->world;
    struct timespec t0;
    struct timespec t1;
    uint32_t coll;

    assert(app);
    if( !link || !world || !app->world_views.frame || !app->world_views.emit_valid )
        return;
    st = &link->state;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    s_coll_stats.items = 0;
    s_coll_stats.fills = 0;
    s_coll_stats.strokes = 0;
    s_coll_stats.rasters = 0;
    s_coll_stats.truncated = 0;
    s_coll_stats.culled = 0;
    s_coll_stats.dots = 0;
    s_coll_stats.world_vertices = 0;
    /* A frame whose layers are off hands the renderer nothing. */
    s_world_verts.count = 0;
    s_world_line_first = 0;

    coll = (st->layers & EDITOR_VIEW_STATE_LAYER_COLLISION) ? (st->layers & EDITOR_VIEW_STATE_LAYER_COLL_ALL) : 0;
    s_coll_stats.simplified_beyond = -1;
    if( coll )
    {
        int radius = 25;

        if( app->world_builder && app->world_builder->paint && app->world_builder->paint->painter )
            radius = painter_get_draw_distance(app->world_builder->paint->painter);
        app_coll_draw(app, coll | (st->layers & EDITOR_VIEW_STATE_LAYER_COLL_XRAY), st->active_level,
            app->world_views.frame->world_camera_pos.x >> 7,
            app->world_views.frame->world_camera_pos.z >> 7, radius);
        s_coll_stats.builds = app_coll_view_cache()->builds;
    }
    if( st->layers & EDITOR_VIEW_STATE_LAYER_CHUNK_GRID )
        app_view_chunk_grid(app, st);
    if( coll )
    {
        app_view_legend(app, coll, st->active_level);
        app_view_inspector_readout(app, st->active_level);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    s_coll_stats.frame_us = (int)((t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000);
}

const struct AppCollOverlayStats*
app_map_editor_collision_stats(void)
{
    return &s_coll_stats;
}

int
app_map_editor_collision_action(
    struct App* app,
    int action,
    int x,
    int z,
    int level,
    int index,
    char* message,
    size_t message_size)
{
    struct EditorCollInspect inspect;
    struct EditorUi* ui;

    assert(app);
    assert(message);
    assert(message_size > 0);
    message[0] = '\0';
    if( !app->map_editor || !(ui = app->map_editor->editor_panel.ui) )
    {
        snprintf(message, message_size, "no editor panels in this window");
        return 0;
    }
    if( !app_map_editor_collision_inspect(app, x, z, level, &inspect) )
    {
        /* Its square is on its way (asked, its document coming, or the load
         * that shows it in flight): an action that waits for it. */
        int in_set = 0;
        struct Editor_OpenSet const* adds = &app->map_editor->editor_panel.sq_adds;
        for( int i = 0; i < adds->count; i++ )
            in_set |= adds->refs[i].map_x == (x >> 6) && adds->refs[i].map_z == (z >> 6);
        if( in_set || Editor_SquarePending(app->map_editor->session, x >> 6, z >> 6)
            || WorldLoadState_Inflight(&app->world_load) )
        {
            Editor_HostMapEdNoteActionWaited();
            snprintf(message, message_size, "m%d_%d is still on its way", x >> 6, z >> 6);
            return 0;
        }
        snprintf(message, message_size, "tile %d,%d is not loaded", x, z);
        return 0;
    }
    if( action == APP_COLLISION_ACTION_TOGGLE_BLOCK )
    {
        /* The Block setting that lands on this level: the cache level drawn
         * here (one up under a bridge). A normal tile edit: undoable, saved
         * with the square. */
        int const cache_level = inspect.cache_level;
        struct Editor_Square* square = Editor_DocFindSquare(&app->map_editor->session->doc, x >> 6, z >> 6);
        struct Editor_Cmd cmd;
        if( (!square || !square->loaded) && Editor_SquarePending(app->map_editor->session, x >> 6, z >> 6) )
        {
            /* Its document is on its way: an action that waits for it (the
             * agent server asks the verb again when it is in). */
            Editor_HostMapEdNoteActionWaited();
            snprintf(message, message_size, "m%d_%d is still on its way from the editor server", x >> 6, z >> 6);
            return 0;
        }
        if( cache_level < 0 || !square || !square->loaded )
        {
            snprintf(message, message_size, "tile %d,%d level %d has no editable square", x, z, level);
            return 0;
        }
        Editor_CmdInitSquare(&cmd, EDITOR_CMD_TILE, x >> 6, z >> 6);
        cmd.u.tile.level = cache_level;
        cmd.u.tile.x = x & 63;
        cmd.u.tile.z = z & 63;
        cmd.u.tile.before = square->tiles[Editor_TileIndex(x & 63, z & 63, cache_level)];
        cmd.u.tile.after = cmd.u.tile.before;
        cmd.u.tile.after.settings ^= RSCACHE_FLOFLAG_BLOCK;
        if( !edp_apply(ui, &cmd, 1, "toggle Block flag") )
        {
            snprintf(message, message_size, "the edit was refused");
            return 0;
        }
        snprintf(message, message_size, "Block %s on %d,%d cache level %d",
            (cmd.u.tile.after.settings & RSCACHE_FLOFLAG_BLOCK) ? "set" : "cleared", x, z, cache_level);
        return 1;
    }
    if( index < 0 || index >= inspect.contributor_count )
    {
        snprintf(message, message_size, "no contributing loc %d (the tile has %d)", index, inspect.contributor_count);
        return 0;
    }
    {
        struct EditorCollLocIn const* loc = &inspect.contributors[index].loc;
        if( action == APP_COLLISION_ACTION_SELECT_LOC )
        {
            struct Editor_LocRef ref;
            Editor_LocRefAt(&ref, loc->x, loc->z, loc->cache_level, loc->shape, loc->loc_id, loc->rotation);
            Editor_UiSelectLoc(ui, &ref);
            snprintf(message, message_size, "selected %s (%d) at %d,%d", loc->name, loc->loc_id, loc->x, loc->z);
            return 1;
        }
        if( action == APP_COLLISION_ACTION_OPEN_RECORD )
        {
            char name[96];
            if( !Editor_Catalog_RecordName(ui, TORIRSMAPED_CATALOG_LOC, loc->loc_id, name, sizeof(name)) )
            {
                snprintf(message, message_size, "loc %d has no record name in the catalog", loc->loc_id);
                return 0;
            }
            if( !Editor_Record_Open(ui, TORIRSMAPED_CATALOG_LOC, name) )
            {
                snprintf(message, message_size, "the Record panel could not open %s", name);
                return 0;
            }
            snprintf(message, message_size, "opened %s in the Record panel", name);
            return 1;
        }
    }
    snprintf(message, message_size, "unknown action %d", action);
    return 0;
}

/* ---- the Tile panel's services (editor_ui.h) ---------------------------- */

/** The tile the readout describes: the selected tile, else the one under the
 *  World view's pointer; 0 when neither. Scene coordinates. */
static int
app_view_inspected_tile(
    struct App* app,
    int* out_sx,
    int* out_sz)
{
    struct Editor_Panel const* panel = &app->map_editor->editor_panel;
    struct App_WorldView const* frame = app->world_views.frame;

    if( panel->sel_kind == EDITOR_SELECTION_TERRAIN )
    {
        *out_sx = panel->sel_scene_x;
        *out_sz = panel->sel_scene_z;
        return 1;
    }
    if( frame && frame->world_hover_tile_x >= 0 )
    {
        *out_sx = frame->world_hover_tile_x;
        *out_sz = frame->world_hover_tile_z;
        return 1;
    }
    return 0;
}

int
app_tile_inspect_service(
    void* user_data,
    int* out_x,
    int* out_z,
    int* out_level,
    struct EditorCollInspect* out)
{
    struct App* app = user_data;
    struct EditorViewStateLink const* link;
    int sx;
    int sz;

    assert(app);
    assert(out_x);
    assert(out_z);
    assert(out_level);
    assert(out);
    link = app_map_editor_view_link(app);
    if( !link || !app->world || !app_view_inspected_tile(app, &sx, &sz) )
        return 0;
    *out_x = sx + app->world->_base_tile_x;
    *out_z = sz + app->world->_base_tile_z;
    *out_level = link->state.active_level;
    return app_map_editor_collision_inspect(app, *out_x, *out_z, *out_level, out);
}

int
app_tile_inspect_at_service(
    void* user_data,
    int x,
    int z,
    int level,
    struct EditorCollInspect* out)
{
    struct App* app = user_data;
    assert(app);
    assert(out);
    return app_map_editor_collision_inspect(app, x, z, level, out);
}

int
app_tile_action_service(
    void* user_data,
    int action,
    int x,
    int z,
    int level,
    int index,
    char* message,
    size_t message_size)
{
    struct App* app = user_data;
    assert(app);
    return app_map_editor_collision_action(app, action, x, z, level, index, message, message_size);
}

/* ---- the public half (app.h), for the agent API ------------------------- */

struct EditorViewStateLink*
App_MapEditorViewLink(struct App const* app)
{
    return app_map_editor_view_link(app);
}

int
App_MapEditorViewRoofTop(struct App* app)
{
    return app_map_editor_view_roof_top(app);
}

unsigned
App_MapEditorViewMask(struct App* app)
{
    return app_map_editor_view_state_mask(app);
}

int
App_MapEditorCollisionInspect(
    struct App* app,
    int x,
    int z,
    int level,
    struct EditorCollInspect* out)
{
    return app_map_editor_collision_inspect(app, x, z, level, out);
}

int
App_MapEditorCollisionAction(
    struct App* app,
    int action,
    int x,
    int z,
    int level,
    int index,
    char* message,
    size_t message_size)
{
    return app_map_editor_collision_action(app, action, x, z, level, index, message, message_size);
}

const struct AppCollOverlayStats*
App_MapEditorCollisionStats(void)
{
    return app_map_editor_collision_stats();
}
