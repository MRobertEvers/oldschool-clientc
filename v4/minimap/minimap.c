#include "minimap/minimap.h"

#include "game/rs_minimap_state.h"
#include "mem/torirs_mem.h"
#include "render/minimap_bake.h"
#include "toridraw_alloc.h"
#include "toridraw_math.h"
#include "toridraw_sprite.h"
#include "ui/uitree_emit.h"
#include "world/map/minimap.h"

#include <assert.h>
#include <rscache.h>
#include <stddef.h>
#include <string.h>

enum
{
    PIXELS_PER_TILE = 4, /* a tile's side in the picture */
    /* Columns of the map: 0.05 ms here, 0.5 ms on a slow phone. */
    COLUMNS_PER_STEP = 8,
    RIM_WIDTH = 25 /* the arrow stands so far inside it */
};

void
MiniMap_Free(struct MiniMap* m)
{
    if( !m )
        return;
    for( int i = 0; i < m->loc_sprite_count; i++ )
        ToriDraw_SpriteFree(m->loc_sprites[i]);
    TORIDRAW_FREE(m->loc_sprites);
    TORIDRAW_FREE(m->new_pixels);
    ToriMem_Free(ToriMem_Ui(), m->icons);
    memset(m, 0, sizeof(*m));
}

static void
clear_icons(struct MiniMap* m)
{
    m->icon_count = 0;
    m->icons_known = 0;
    m->icons_measured = 0;
    m->icons_to_measure = 0;
}

/* The one that comes is dropped. */
static void
discard_new_image(struct MiniMap* m)
{
    TORIDRAW_FREE(m->new_pixels);
    m->new_pixels = NULL;
    m->new_is_complete = false;
}

/* The sprite that is shown goes. */
static void
release_image(struct MiniMap* m)
{
    assert(!m->sprite_to_free);
    m->sprite_to_free = m->image_sprite;
    m->image_sprite = 0;
    m->image_pixels = NULL;
}

void
MiniMap_Reset(struct MiniMap* m)
{
    assert(m);
    MinimapView_Reset(&m->view);
    MinimapDots_Reset(&m->dots);
    discard_new_image(m);
    release_image(m);
    clear_icons(m);
}

void
MiniMap_SetLocSprites(
    struct MiniMap* m,
    struct ToriDraw_Sprite** drawings,
    int count)
{
    assert(m);
    assert(!m->loc_sprites);
    assert(drawings);
    m->loc_sprites = drawings;
    m->loc_sprite_count = count;
}

/* ---- its requests, and the answers ---- */

bool
MiniMap_NextRequest(
    struct MiniMap* m,
    struct MiniMapRequest* request)
{
    assert(m);
    assert(request);
    *request = (struct MiniMapRequest){ 0 };
    if( m->new_pixels && m->new_is_complete && m->image_sprite )
        release_image(m); /* its place is taken in the same breath */
    if( m->sprite_to_free )
    {
        request->kind = MINIMAP_FREE_SPRITE;
        request->sprite = m->sprite_to_free;
        m->sprite_to_free = 0;
        return true;
    }
    if( m->new_pixels && m->new_is_complete )
    {
        request->kind = MINIMAP_MAKE_SPRITE;
        request->pixels = m->new_pixels;
        request->width = m->new_width * PIXELS_PER_TILE;
        request->height = m->new_height * PIXELS_PER_TILE;
        return true;
    }
    for( ; m->icons_measured < m->icons_to_measure; m->icons_measured++ )
        if( m->icons[m->icons_measured].sprite && !m->icons[m->icons_measured].width )
        {
            request->kind = MINIMAP_MEASURE_SPRITE;
            request->sprite = m->icons[m->icons_measured].sprite;
            return true;
        }
    if( m->new_pixels )
    {
        request->kind = m->next_column < m->new_width ? MINIMAP_DRAW_COLUMNS : MINIMAP_DRAW_LOCS;
        return true;
    }
    while( m->icons_known < m->icon_count && m->icons[m->icons_known].known )
        m->icons_known++;
    if( m->icons_known == m->icon_count )
        return false;
    request->kind = MINIMAP_FIND_ICON;
    request->id = m->icons[m->icons_known].element;
    return true;
}

void
MiniMap_SetImage(
    struct MiniMap* m,
    int sprite)
{
    assert(m);
    assert(m->new_pixels);
    assert(m->new_is_complete);
    assert(sprite > 0);
    m->image_sprite = sprite;
    m->image_pixels = m->new_pixels;
    m->new_pixels = NULL;
    m->new_is_complete = false;
    m->image_is_outdated = false;
    m->image_tile_x = 0;
    m->image_tile_z = 0;
    m->view.map_w = m->new_width * PIXELS_PER_TILE;
    m->view.map_h = m->new_height * PIXELS_PER_TILE;
    m->view.map_level = m->new_level;
}

void
MiniMap_SetIconSize(
    struct MiniMap* m,
    int width,
    int height)
{
    assert(m);
    assert(m->icons_measured < m->icons_to_measure);
    m->icons[m->icons_measured].width = width;
    m->icons[m->icons_measured].height = height;
    m->icons_measured++;
}

void
MiniMap_SetIconSprite(
    struct MiniMap* m,
    int element,
    int sprite)
{
    assert(m);
    assert(element >= 0);
    assert(sprite >= 0);
    for( int i = 0; i < m->icon_count; i++ )
        if( m->icons[i].element == element )
        {
            m->icons[i].known = true;
            m->icons[i].sprite = sprite;
        }
}

/* ---- the picture ---- */

/* It, where it is in the part of the picture from `x`, `y` on. */
static void
draw_loc_sprite(
    struct ToriDraw_Sprite const* drawing,
    struct MiniMapGround const* ground,
    struct MiniMapLoc const* thing,
    uint32_t* pixels,
    int x,
    int y,
    int width,
    int height)
{
    minimap_plot_mapscene_clipped(
        pixels,
        ground->walls->width * PIXELS_PER_TILE,
        ground->walls->height * PIXELS_PER_TILE,
        drawing->pixels_argb,
        drawing->width,
        drawing->height,
        drawing->crop_x,
        drawing->crop_y,
        thing->x,
        thing->z,
        ground->walls->height,
        thing->width,
        thing->length,
        x,
        y,
        x + width,
        y + height);
}

void
MiniMap_DrawLoc(
    struct MiniMap const* m,
    struct MiniMapGround const* ground,
    struct MiniMapLoc const* thing,
    bool coming)
{
    struct Minimap const* const lines = ground->walls;
    int const level = coming ? m->new_level : m->view.map_level;
    struct ToriDraw_Sprite const* drawing;

    assert(thing);
    if( thing->sprite_index < 0 || thing->sprite_index >= m->loc_sprite_count ||
        !minimap_mapscene_draws_at_level(
            ground->flags, ground->size, lines->levels, level, thing->level, thing->x, thing->z) )
        return;
    drawing = m->loc_sprites[thing->sprite_index];
    if( !drawing || !drawing->pixels_argb || drawing->width <= 0 || drawing->height <= 0 )
        return;
    if( coming )
        draw_loc_sprite(
            drawing,
            ground,
            thing,
            m->new_pixels,
            0,
            0,
            lines->width * PIXELS_PER_TILE,
            lines->height * PIXELS_PER_TILE);
    else if( m->image_pixels && !m->image_is_outdated )
        for( int i = 0; i < minimap_dirty_count(lines); i++ )
            draw_loc_sprite(
                drawing,
                ground,
                thing,
                m->image_pixels,
                lines->dirty_x[i] * PIXELS_PER_TILE,
                (lines->height - lines->dirty_z[i]) * PIXELS_PER_TILE,
                PIXELS_PER_TILE,
                PIXELS_PER_TILE);
}

static void
draw_tile(
    struct MiniMapGround const* ground,
    uint32_t* pixels,
    int level,
    int x,
    int z)
{
    minimap_bake_redraw_tile(
        ground->walls,
        pixels,
        ground->walls->width * PIXELS_PER_TILE,
        ground->walls->height * PIXELS_PER_TILE,
        level,
        ground->flags,
        x,
        z);
}

void
MiniMap_BeginImage(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int level)
{
    assert(m);
    assert(ground);
    discard_new_image(m);
    m->new_pixels = minimap_bake_blank(ground->walls);
    m->new_level = level;
    m->new_width = ground->walls->width;
    m->new_height = ground->walls->height;
    m->next_column = 0;
    minimap_dirty_clear(ground->walls);
}

void
MiniMap_DrawColumns(
    struct MiniMap* m,
    struct MiniMapGround const* ground)
{
    assert(m);
    assert(m->new_pixels);
    assert(ground);
    assert(ground->walls->width == m->new_width);
    for( int until = m->next_column + COLUMNS_PER_STEP;
         m->next_column < until && m->next_column < m->new_width;
         m->next_column++ )
        for( int z = 0; z < m->new_height; z++ )
            draw_tile(ground, m->new_pixels, m->new_level, m->next_column, z);
}

void
MiniMap_FinishImage(struct MiniMap* m)
{
    assert(m);
    assert(m->new_pixels);
    assert(m->next_column == m->new_width);
    m->new_is_complete = true;
}

/* As v3's builder draws them (world_scenery.u.c, scenery_minimap_wall_flags). */
static int
get_wall_flags(struct MiniMapWall const* line)
{
    static int const sides[4] = {
        MINIMAP_WALL_WEST, MINIMAP_WALL_NORTH, MINIMAP_WALL_EAST, MINIMAP_WALL_SOUTH
    };
    static int const corners[4] = { MINIMAP_WALL_CORNER_NORTHWEST,
                                    MINIMAP_WALL_CORNER_NORTHEAST,
                                    MINIMAP_WALL_CORNER_SOUTHEAST,
                                    MINIMAP_WALL_CORNER_SOUTHWEST };
    static int const diagonals[2] = { MINIMAP_WALL_NORTHEAST_SOUTHWEST,
                                      MINIMAP_WALL_NORTHWEST_SOUTHEAST };
    int const angle = line->angle & 3;
    int bits = 0;

    if( line->shape == RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE )
        bits = sides[angle];
    else if( line->shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES )
        bits = sides[angle] | sides[(angle + 1) & 3];
    else if( line->shape == RSCACHE_LOC_SHAPE_WALL_RECT_CORNER )
        bits = corners[angle];
    else if( line->shape == RSCACHE_LOC_SHAPE_WALL_DIAGONAL )
        bits = diagonals[angle & 1];
    return line->is_door ? bits << MINIMAP_DOOR_SHIFT : bits;
}

void
MiniMap_ReplaceWall(
    struct MiniMapGround const* ground,
    int x,
    int z,
    int level,
    struct MiniMapWall const* was,
    struct MiniMapWall const* now)
{
    int const old_bits = was ? get_wall_flags(was) : 0;
    int const bits = now ? get_wall_flags(now) : 0;

    assert(ground);
    if( old_bits )
        minimap_del_tile_wall(ground->walls, x, z, level, (enum MinimapWallFlag)old_bits);
    if( bits )
        minimap_add_tile_wall(ground->walls, x, z, level, (enum MinimapWallFlag)bits);
}

bool
MiniMap_DrawChangedTiles(
    struct MiniMap* m,
    struct MiniMapGround const* ground)
{
    struct Minimap* const lines = ground->walls;
    int const count = minimap_dirty_count(lines);

    assert(m);
    for( int i = 0; i < count; i++ )
    {
        int const x = lines->dirty_x[i];
        int const z = lines->dirty_z[i];

        /* One that comes is drawn there once more, if it was not yet; and it gets all the things at
         * its end. */
        if( m->new_pixels )
            draw_tile(ground, m->new_pixels, m->new_level, x, z);
        if( !m->image_pixels || m->image_is_outdated )
            continue;
        draw_tile(ground, m->image_pixels, m->view.map_level, x, z);
    }
    return count >= 0;
}

void
MiniMap_ClearChangedTiles(struct MiniMapGround const* ground)
{
    assert(ground);
    minimap_dirty_clear(ground->walls);
}

int
MiniMap_GetLevel(struct MiniMap const* m)
{
    assert(m);
    return m->new_pixels                              ? m->new_level
           : m->image_pixels && !m->image_is_outdated ? m->view.map_level
                                                      : -1;
}

/* ---- what the server says ---- */

void
MiniMap_MoveToMap(
    struct MiniMap* m,
    int tiles_x,
    int tiles_z,
    int size)
{
    assert(m);
    if( MinimapView_HasFlag(&m->view) )
        (void)MinimapView_RebaseFlag(&m->view, tiles_x, tiles_z, size);
    m->image_is_outdated = true;
    m->image_tile_x -= tiles_x;
    m->image_tile_z -= tiles_z;
    discard_new_image(m);
    clear_icons(m);
}

void
MiniMap_AddIcon(
    struct MiniMap* m,
    int element,
    int x,
    int z,
    int level)
{
    assert(m);
    if( m->icon_count == m->icon_cap )
    {
        m->icon_cap = m->icon_cap ? m->icon_cap * 2 : 128;
        m->icons = ToriMem_Realloc(ToriMem_Ui(), m->icons, (size_t)m->icon_cap * sizeof(*m->icons));
        assert(m->icons);
    }
    m->icons[m->icon_count++] = (struct MiniMapIcon){
        .element = element, .x = x, .z = z, .level = level, .known = element < 0
    };
}

bool
MiniMap_IsMapVisible(struct MiniMap const* m)
{
    assert(m);
    return (RS_MinimapPermissions(MinimapView_ToggleState(&m->view)) & RS_MINIMAP_DRAW_MAP) != 0;
}

bool
MiniMap_IsCompassVisible(struct MiniMap const* m)
{
    assert(m);
    return (RS_MinimapPermissions(MinimapView_ToggleState(&m->view)) & RS_MINIMAP_DRAW_COMPASS) !=
           0;
}

/* ---- a picture of the client ---- */

void
MiniMap_BeginDots(
    struct MiniMap* m,
    int x,
    int z,
    int yaw)
{
    assert(m);
    MinimapDots_Reset(&m->dots);
    m->icons_measured = 0;
    m->icons_to_measure = m->icon_count;
    m->x = x;
    m->z = z;
    m->yaw = ToriDraw_NormalizeAngle(yaw);
    m->rotation =
        (struct MinimapRotation){ .sin = ToriDraw_Sin(m->yaw), .cos = ToriDraw_Cos(m->yaw) };
}

/* Past v3's most, the rest is left out. */
static void
push_dot(
    struct MiniMap* m,
    struct MiniMapDot const* mark,
    int dx,
    int dy,
    int turn)
{
    struct UITreeMinimapDot* const dot = MinimapDots_Push(&m->dots);

    if( dot )
        *dot = (struct UITreeMinimapDot){ .dx = dx,
                                          .dy = dy,
                                          .w = mark->width,
                                          .h = mark->height,
                                          .scene_id = mark->sprite,
                                          .atlas_index = mark->frame,
                                          .rotate = turn };
}

void
MiniMap_AddDot(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapDot const* mark)
{
    int dx;
    int dy;

    assert(m);
    assert(mark);
    assert(mark->sprite > 0);
    if( MinimapView_PlaceDot(
            &m->rotation, x - m->x, z - m->z, mark->width, mark->height, &dx, &dy) )
        push_dot(m, mark, dx, dy, mark->rotation);
}

void
MiniMap_AddIconDots(
    struct MiniMap* m,
    int level)
{
    assert(m);
    for( int i = 0; i < m->icon_count; i++ )
    {
        struct MiniMapIcon const* const icon = &m->icons[i];

        if( icon->level == level && icon->width > 0 )
            MiniMap_AddDot(
                m,
                icon->x * 128 + 64,
                icon->z * 128 + 64,
                &(struct MiniMapDot){
                    .sprite = icon->sprite, .width = icon->width, .height = icon->height });
    }
}

void
MiniMap_AddHintArrow(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapDot const* mark,
    struct MiniMapDot const* edge,
    int width)
{
    enum MinimapHintBand const band = MinimapView_HintBand(x - m->x, z - m->z);
    int const radius = width / 2 - RIM_WIDTH;
    int dx;
    int dy;
    int turn;

    assert(m);
    if( band == MINIMAP_HINT_ON_MAP )
        MiniMap_AddDot(m, x, z, mark);
    if( band != MINIMAP_HINT_ON_RIM || radius <= 0 )
        return;
    MinimapView_PlaceRimMarker(
        &m->rotation,
        x - m->x,
        z - m->z,
        edge->width,
        edge->height,
        radius,
        radius,
        &dx,
        &dy,
        &turn);
    push_dot(m, edge, dx, dy, turn);
}

void
MiniMap_AddPlayerDot(struct MiniMap* m)
{
    struct UITreeMinimapDot* const dot = MinimapDots_Push(&m->dots);

    if( dot )
        *dot =
            (struct UITreeMinimapDot){ .dx = -1, .dy = -1, .w = 3, .h = 3, .color = 0xffffffffu };
}

bool
MiniMap_FindPoint(
    struct MiniMap const* m,
    int dx,
    int dz,
    int* canvas_x,
    int* canvas_y)
{
    struct MinimapView const* const box = &m->view;
    struct MinimapRotation rotation;
    int from_middle_x = 0;
    int from_middle_y = 0;

    assert(canvas_x);
    assert(canvas_y);
    if( !box->valid )
        return false;
    rotation = (struct MinimapRotation){ .sin = ToriDraw_Sin(MinimapView_Yaw(box)),
                                         .cos = ToriDraw_Cos(MinimapView_Yaw(box)) };
    if( !MinimapView_PlaceDot(&rotation, dx, dz, 0, 0, &from_middle_x, &from_middle_y) )
        return false;
    *canvas_x = box->x + box->w / 2 + from_middle_x;
    *canvas_y = box->y + box->h / 2 + from_middle_y;
    return *canvas_x >= box->x && *canvas_x < box->x + box->w && *canvas_y >= box->y &&
           *canvas_y < box->y + box->h;
}

void
MiniMap_FillDrawEntry(
    struct MiniMap* m,
    struct UITreeEmitDesc* entry)
{
    assert(m);
    assert(entry);
    entry->rotation_r2pi2048 = m->yaw;
    if( entry->kind == UITREE_EMIT_COMPASS )
        return;
    assert(entry->kind == UITREE_EMIT_MINIMAP);
    MinimapView_Publish(
        &m->view, entry->x, entry->y, entry->w, entry->h, m->yaw); /* where a click on it is */
    entry->scene_id = m->image_sprite;
    entry->minimap_dots = m->dots.dots;
    entry->minimap_dot_count = m->dots.count;
    if( m->image_pixels )
        minimap_compute_camera_src_anchor(
            m->x - m->image_tile_x * 128,
            m->z - m->image_tile_z * 128,
            m->view.map_w,
            m->view.map_h,
            m->view.map_w / PIXELS_PER_TILE,
            m->view.map_h / PIXELS_PER_TILE,
            &entry->src_anchor_x,
            &entry->src_anchor_y);
}
