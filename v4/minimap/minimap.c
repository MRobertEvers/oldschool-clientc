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
    PIXELS = 4, /* a tile's side in the picture */
    /* Columns of the map: 0.05 ms here, 0.5 ms on a slow phone. */
    COLUMNS_A_PIECE = 8,
    RIM = 25 /* the arrow stands so far inside it */
};

void
MiniMap_Free(struct MiniMap* m)
{
    if( !m )
        return;
    for( int i = 0; i < m->drawing_count; i++ )
        ToriDraw_SpriteFree(m->drawings[i]);
    TORIDRAW_FREE(m->drawings);
    TORIDRAW_FREE(m->coming);
    ToriMem_Free(ToriMem_Ui(), m->icons);
    memset(m, 0, sizeof(*m));
}

static void
forget_icons(struct MiniMap* m)
{
    m->icon_count = 0;
    m->found = 0;
    m->measured = 0;
    m->to_measure = 0;
}

/* The one that comes is dropped. */
static void
drop_coming(struct MiniMap* m)
{
    TORIDRAW_FREE(m->coming);
    m->coming = NULL;
    m->finished = false;
}

/* The sprite that is shown goes. */
static void
drop_picture(struct MiniMap* m)
{
    assert(!m->unused);
    m->unused = m->picture;
    m->picture = 0;
    m->shown = NULL;
}

void
MiniMap_Clear(struct MiniMap* m)
{
    assert(m);
    MinimapView_Reset(&m->view);
    MinimapDots_Reset(&m->marks);
    drop_coming(m);
    drop_picture(m);
    forget_icons(m);
}

void
MiniMap_SetDrawings(
    struct MiniMap* m,
    struct ToriDraw_Sprite** drawings,
    int count)
{
    assert(m);
    assert(!m->drawings);
    assert(drawings);
    m->drawings = drawings;
    m->drawing_count = count;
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
    if( m->coming && m->finished && m->picture )
        drop_picture(m); /* its place is taken in the same breath */
    if( m->unused )
    {
        request->kind = MINIMAP_FREE_SPRITE;
        request->sprite = m->unused;
        m->unused = 0;
        return true;
    }
    if( m->coming && m->finished )
    {
        request->kind = MINIMAP_MAKE_SPRITE;
        request->pixels = m->coming;
        request->width = m->coming_width * PIXELS;
        request->height = m->coming_height * PIXELS;
        return true;
    }
    for( ; m->measured < m->to_measure; m->measured++ )
        if( m->icons[m->measured].sprite && !m->icons[m->measured].width )
        {
            request->kind = MINIMAP_MEASURE_SPRITE;
            request->sprite = m->icons[m->measured].sprite;
            return true;
        }
    if( m->coming )
    {
        request->kind = m->column < m->coming_width ? MINIMAP_DRAW_PIECE : MINIMAP_DRAW_THINGS;
        return true;
    }
    while( m->found < m->icon_count && m->icons[m->found].known )
        m->found++;
    if( m->found == m->icon_count )
        return false;
    request->kind = MINIMAP_FIND_ICON;
    request->id = m->icons[m->found].element;
    return true;
}

void
MiniMap_SetSprite(
    struct MiniMap* m,
    int sprite)
{
    assert(m);
    assert(m->coming);
    assert(m->finished);
    assert(sprite > 0);
    m->picture = sprite;
    m->shown = m->coming;
    m->coming = NULL;
    m->finished = false;
    m->outdated = false;
    m->west = 0;
    m->south = 0;
    m->view.map_w = m->coming_width * PIXELS;
    m->view.map_h = m->coming_height * PIXELS;
    m->view.map_level = m->coming_level;
}

void
MiniMap_SetIconSize(
    struct MiniMap* m,
    int width,
    int height)
{
    assert(m);
    assert(m->measured < m->to_measure);
    m->icons[m->measured].width = width;
    m->icons[m->measured].height = height;
    m->measured++;
}

void
MiniMap_SetIcon(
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
draw_thing(
    struct ToriDraw_Sprite const* drawing,
    struct MiniMapGround const* ground,
    struct MiniMapThing const* thing,
    uint32_t* pixels,
    int x,
    int y,
    int width,
    int height)
{
    minimap_plot_mapscene_clipped(
        pixels,
        ground->lines->width * PIXELS,
        ground->lines->height * PIXELS,
        drawing->pixels_argb,
        drawing->width,
        drawing->height,
        drawing->crop_x,
        drawing->crop_y,
        thing->x,
        thing->z,
        ground->lines->height,
        thing->width,
        thing->length,
        x,
        y,
        x + width,
        y + height);
}

void
MiniMap_DrawThing(
    struct MiniMap const* m,
    struct MiniMapGround const* ground,
    struct MiniMapThing const* thing,
    bool coming)
{
    struct Minimap const* const lines = ground->lines;
    int const level = coming ? m->coming_level : m->view.map_level;
    struct ToriDraw_Sprite const* drawing;

    assert(thing);
    if( thing->drawing < 0 || thing->drawing >= m->drawing_count ||
        !minimap_mapscene_draws_at_level(
            ground->flags, ground->size, lines->levels, level, thing->level, thing->x, thing->z) )
        return;
    drawing = m->drawings[thing->drawing];
    if( !drawing || !drawing->pixels_argb || drawing->width <= 0 || drawing->height <= 0 )
        return;
    if( coming )
        draw_thing(
            drawing, ground, thing, m->coming, 0, 0, lines->width * PIXELS, lines->height * PIXELS);
    else if( m->shown && !m->outdated )
        for( int i = 0; i < minimap_dirty_count(lines); i++ )
            draw_thing(
                drawing,
                ground,
                thing,
                m->shown,
                lines->dirty_x[i] * PIXELS,
                (lines->height - lines->dirty_z[i]) * PIXELS,
                PIXELS,
                PIXELS);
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
        ground->lines,
        pixels,
        ground->lines->width * PIXELS,
        ground->lines->height * PIXELS,
        level,
        ground->flags,
        x,
        z);
}

void
MiniMap_BeginPicture(
    struct MiniMap* m,
    struct MiniMapGround const* ground,
    int level)
{
    assert(m);
    assert(ground);
    drop_coming(m);
    m->coming = minimap_bake_blank(ground->lines);
    m->coming_level = level;
    m->coming_width = ground->lines->width;
    m->coming_height = ground->lines->height;
    m->column = 0;
    minimap_dirty_clear(ground->lines);
}

void
MiniMap_DrawPiece(
    struct MiniMap* m,
    struct MiniMapGround const* ground)
{
    assert(m);
    assert(m->coming);
    assert(ground);
    assert(ground->lines->width == m->coming_width);
    for( int until = m->column + COLUMNS_A_PIECE; m->column < until && m->column < m->coming_width;
         m->column++ )
        for( int z = 0; z < m->coming_height; z++ )
            draw_tile(ground, m->coming, m->coming_level, m->column, z);
}

void
MiniMap_FinishPicture(struct MiniMap* m)
{
    assert(m);
    assert(m->coming);
    assert(m->column == m->coming_width);
    m->finished = true;
}

/* As v3's builder draws them (world_scenery.u.c, scenery_minimap_wall_flags). */
static int
bits_of(struct MiniMapLine const* line)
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
    return line->door ? bits << MINIMAP_DOOR_SHIFT : bits;
}

void
MiniMap_ChangeLine(
    struct MiniMapGround const* ground,
    int x,
    int z,
    int level,
    struct MiniMapLine const* was,
    struct MiniMapLine const* now)
{
    int const old_bits = was ? bits_of(was) : 0;
    int const bits = now ? bits_of(now) : 0;

    assert(ground);
    if( old_bits )
        minimap_del_tile_wall(ground->lines, x, z, level, (enum MinimapWallFlag)old_bits);
    if( bits )
        minimap_add_tile_wall(ground->lines, x, z, level, (enum MinimapWallFlag)bits);
}

bool
MiniMap_DrawChanged(
    struct MiniMap* m,
    struct MiniMapGround const* ground)
{
    struct Minimap* const lines = ground->lines;
    int const count = minimap_dirty_count(lines);

    assert(m);
    for( int i = 0; i < count; i++ )
    {
        int const x = lines->dirty_x[i];
        int const z = lines->dirty_z[i];

        /* One that comes is drawn there once more, if it was not yet; and it gets all the things at
         * its end. */
        if( m->coming )
            draw_tile(ground, m->coming, m->coming_level, x, z);
        if( !m->shown || m->outdated )
            continue;
        draw_tile(ground, m->shown, m->view.map_level, x, z);
    }
    return count >= 0;
}

void
MiniMap_FinishChanges(struct MiniMapGround const* ground)
{
    assert(ground);
    minimap_dirty_clear(ground->lines);
}

int
MiniMap_Level(struct MiniMap const* m)
{
    assert(m);
    return m->coming ? m->coming_level : m->shown && !m->outdated ? m->view.map_level : -1;
}

/* ---- what the server says ---- */

void
MiniMap_Shift(
    struct MiniMap* m,
    int tiles_x,
    int tiles_z,
    int size)
{
    assert(m);
    if( MinimapView_HasFlag(&m->view) )
        (void)MinimapView_RebaseFlag(&m->view, tiles_x, tiles_z, size);
    m->outdated = true;
    m->west -= tiles_x;
    m->south -= tiles_z;
    drop_coming(m);
    forget_icons(m);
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
MiniMap_ShowsMap(struct MiniMap const* m)
{
    assert(m);
    return (RS_MinimapPermissions(MinimapView_ToggleState(&m->view)) & RS_MINIMAP_DRAW_MAP) != 0;
}

bool
MiniMap_ShowsCompass(struct MiniMap const* m)
{
    assert(m);
    return (RS_MinimapPermissions(MinimapView_ToggleState(&m->view)) & RS_MINIMAP_DRAW_COMPASS) !=
           0;
}

/* ---- a picture of the client ---- */

void
MiniMap_BeginMarks(
    struct MiniMap* m,
    int x,
    int z,
    int yaw)
{
    assert(m);
    MinimapDots_Reset(&m->marks);
    m->measured = 0;
    m->to_measure = m->icon_count;
    m->x = x;
    m->z = z;
    m->yaw = ToriDraw_NormalizeAngle(yaw);
    m->turned =
        (struct MinimapRotation){ .sin = ToriDraw_Sin(m->yaw), .cos = ToriDraw_Cos(m->yaw) };
}

/* Past v3's most, the rest is left out. */
static void
put(
    struct MiniMap* m,
    struct MiniMapMark const* mark,
    int dx,
    int dy,
    int turn)
{
    struct UITreeMinimapDot* const dot = MinimapDots_Push(&m->marks);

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
MiniMap_AddMark(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapMark const* mark)
{
    int dx;
    int dy;

    assert(m);
    assert(mark);
    assert(mark->sprite > 0);
    if( MinimapView_PlaceDot(&m->turned, x - m->x, z - m->z, mark->width, mark->height, &dx, &dy) )
        put(m, mark, dx, dy, mark->turn);
}

void
MiniMap_AddIconMarks(
    struct MiniMap* m,
    int level)
{
    assert(m);
    for( int i = 0; i < m->icon_count; i++ )
    {
        struct MiniMapIcon const* const icon = &m->icons[i];

        if( icon->level == level && icon->width > 0 )
            MiniMap_AddMark(
                m,
                icon->x * 128 + 64,
                icon->z * 128 + 64,
                &(struct MiniMapMark){
                    .sprite = icon->sprite, .width = icon->width, .height = icon->height });
    }
}

void
MiniMap_AddHintArrow(
    struct MiniMap* m,
    int x,
    int z,
    struct MiniMapMark const* mark,
    struct MiniMapMark const* edge,
    int width)
{
    enum MinimapHintBand const band = MinimapView_HintBand(x - m->x, z - m->z);
    int const radius = width / 2 - RIM;
    int dx;
    int dy;
    int turn;

    assert(m);
    if( band == MINIMAP_HINT_ON_MAP )
        MiniMap_AddMark(m, x, z, mark);
    if( band != MINIMAP_HINT_ON_RIM || radius <= 0 )
        return;
    MinimapView_PlaceRimMarker(
        &m->turned, x - m->x, z - m->z, edge->width, edge->height, radius, radius, &dx, &dy, &turn);
    put(m, edge, dx, dy, turn);
}

void
MiniMap_AddPlayerMark(struct MiniMap* m)
{
    struct UITreeMinimapDot* const dot = MinimapDots_Push(&m->marks);

    if( dot )
        *dot =
            (struct UITreeMinimapDot){ .dx = -1, .dy = -1, .w = 3, .h = 3, .color = 0xffffffffu };
}

void
MiniMap_FillEntry(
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
    entry->scene_id = m->picture;
    entry->minimap_dots = m->marks.dots;
    entry->minimap_dot_count = m->marks.count;
    if( m->shown )
        minimap_compute_camera_src_anchor(
            m->x - m->west * 128,
            m->z - m->south * 128,
            m->view.map_w,
            m->view.map_h,
            m->view.map_w / PIXELS,
            m->view.map_h / PIXELS,
            &entry->src_anchor_x,
            &entry->src_anchor_y);
}
