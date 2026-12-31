#include "worldmap/worldmap.h"

#include "game/rs_worldmap_view.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <limits.h>
#include <string.h>

/* v3's: white, in a yellow ring. */
#define DISC_SIDE 30
#define DISC_WHITE 7

enum
{
    /* So many bytes of squares that nobody sees may stay, for who scrolls back. */
    CACHE_LIMIT_BYTES = 16 << 20,
    /* An icon may reach into the box from outside. */
    ICON_MARGIN = 32
};

/* A GPU's renderer keeps all sprites of a picture in one sheet of 2048 x 2048 pixels. What does not
 * fit is not drawn, and that is the rest of the interface: so the squares of one picture have no
 * more of it than this. */
#define SQUARE_PIXELS_MOST (5 * 512 * 1024)

/* WorldMapRequest::sprite of a WORLDMAP_MAKE_SPRITE: whose it will be. */
enum
{
    SPRITE_FOR_SQUARE,
    SPRITE_FOR_OVERVIEW,
    SPRITE_FOR_DISC,
    SPRITE_FOR_HEATMAP
};

/* ---- its sprites ---- */

static void
add_unused_sprite(
    struct WorldMap* m,
    int sprite)
{
    if( !sprite )
        return;
    if( m->sprites_to_free_count == m->sprites_to_free_capacity )
    {
        m->sprites_to_free_capacity =
            m->sprites_to_free_capacity ? m->sprites_to_free_capacity * 2 : 64;
        m->sprites_to_free = ToriMem_Realloc(
            ToriMem_Ui(),
            m->sprites_to_free,
            (size_t)m->sprites_to_free_capacity * sizeof(*m->sprites_to_free));
        assert(m->sprites_to_free);
    }
    m->sprites_to_free[m->sprites_to_free_count++] = sprite;
}

static void
draw_disc(struct WorldMap* m)
{
    m->disc_pixels =
        ToriMem_Calloc(ToriMem_Ui(), (size_t)DISC_SIDE * DISC_SIDE, sizeof(*m->disc_pixels));
    assert(m->disc_pixels);
    for( int i = 0; i < DISC_SIDE * DISC_SIDE; i++ )
    {
        int const x = i % DISC_SIDE - DISC_SIDE / 2;
        int const y = i / DISC_SIDE - DISC_SIDE / 2;

        if( x * x + y * y <= DISC_WHITE * DISC_WHITE )
            m->disc_pixels[i] = 0xFFFFFFFFu;
        else if( x * x + y * y <= DISC_SIDE / 2 * (DISC_SIDE / 2) )
            m->disc_pixels[i] = 0x80FFFF00u;
    }
}

/* ---- its squares ---- */

static int
count_square_pixels(int scale)
{
    return scale * SQUARE_TILES * scale * SQUARE_TILES;
}

/* `scale`, or less, so that all squares that the box can show fit into the sheet. At the zooms that
 * there are, a square is shown at least three quarters as large as it is drawn. */
static int
limit_scale(
    struct WorldMap const* m,
    int scale)
{
    for( ; scale > 1; scale /= 2 )
    {
        int const side = scale * SQUARE_TILES * 3 / 4;
        int const count = (m->box.width / side + 2) * (m->box.height / side + 2);

        if( count <= SQUARE_PIXELS_MOST / count_square_pixels(scale) )
            break;
    }
    return scale;
}

static size_t
measure_square_bytes(struct WorldMapSquare const* square)
{
    return square->sprite ? (size_t)count_square_pixels(square->scale) * 4 : 0;
}

static void
remove_square(
    struct WorldMap* m,
    int at)
{
    add_unused_sprite(m, m->squares[at].sprite);
    m->squares_bytes -= measure_square_bytes(&m->squares[at]);
    ToriMem_Free(ToriMem_Ui(), m->squares[at].marks);
    m->squares[at] = m->squares[--m->square_count];
}

/* Those that the last picture did not show, if they are many. */
static void
remove_old_squares(struct WorldMap* m)
{
    while( m->squares_bytes > CACHE_LIMIT_BYTES )
    {
        int oldest = -1;

        for( int i = 0; i < m->square_count; i++ )
            if( m->squares[i].last_frame != m->frame_count &&
                (oldest < 0 || m->squares[i].last_frame < m->squares[oldest].last_frame) )
                oldest = i;
        if( oldest < 0 )
            return;
        remove_square(m, oldest);
    }
}

/* `coming` is one of them. */
static void
store_new_square(struct WorldMap* m)
{
    m->new_square.last_frame = m->frame_count;
    if( m->square_count == m->square_cap )
    {
        m->square_cap = m->square_cap ? m->square_cap * 2 : 64;
        m->squares =
            ToriMem_Realloc(ToriMem_Ui(), m->squares, (size_t)m->square_cap * sizeof(*m->squares));
        assert(m->squares);
    }
    m->squares[m->square_count++] = m->new_square;
    m->squares_bytes += measure_square_bytes(&m->new_square);
    /* So that the next one is not this one again. */
    for( int i = 0;
         m->has_area && m->view.area == m->new_square.area && i < m->visible_places->count;
         i++ )
        if( m->visible_places->items[i].region_x == m->new_square.x &&
            m->visible_places->items[i].region_y == m->new_square.y )
            m->visible_squares[i] = m->square_count - 1;
}

/* Which square is there for each that the box shows: drawn for this zoom, or else the finest. */
static void
find_visible_squares(struct WorldMap* m)
{
    int const count = m->visible_places->count;

    if( count > m->visible_square_capacity )
    {
        m->visible_square_capacity = count;
        m->visible_squares = ToriMem_Realloc(
            ToriMem_Ui(), m->visible_squares, (size_t)count * sizeof(*m->visible_squares));
        assert(m->visible_squares);
    }
    for( int i = 0; i < count; i++ )
        m->visible_squares[i] = -1;
    for( int at = 0; at < m->square_count; at++ )
    {
        struct WorldMapSquare* const square = &m->squares[at];

        for( int i = 0; square->area == m->view.area && i < count; i++ )
        {
            int const other = m->visible_squares[i];

            if( m->visible_places->items[i].region_x != square->x ||
                m->visible_places->items[i].region_y != square->y )
                continue;
            if( other < 0 || square->scale == m->view.scale ||
                (m->squares[other].scale != m->view.scale &&
                 m->squares[other].scale < square->scale) )
                m->visible_squares[i] = at;
            break;
        }
    }
    for( int i = 0; i < count; i++ )
        if( m->visible_squares[i] >= 0 )
            m->squares[m->visible_squares[i]].last_frame = m->frame_count;
}

/* Of the visits, the first whose square is to be drawn. -1: none. */
static int
find_missing_square(struct WorldMap const* m)
{
    for( int i = 0; m->has_area && i < m->visible_places->count; i++ )
        if( m->visible_squares[i] < 0 ||
            (m->squares[m->visible_squares[i]].scale != m->view.scale &&
             m->squares[m->visible_squares[i]].sprite) )
            return i;
    return -1;
}

/* ---- what it asks for ---- */

static struct HeatmapView
make_heatmap_view(struct WorldMap const* m)
{
    return (struct HeatmapView){
        m->box.width, m->box.height, m->view.center_x, m->view.center_y, m->square_size
    };
}

static bool
needs_overview(struct WorldMap const* m)
{
    return m->has_overview_box && m->has_area && m->view.overview && !m->overview_sprite;
}

/* What takes no time. */
static bool
next_quick_request(
    struct WorldMap* m,
    struct WorldMapRequest* request)
{
    if( m->sprites_to_free_count > 0 )
    {
        request->kind = WORLDMAP_FREE_SPRITE;
        request->sprite = m->sprites_to_free[--m->sprites_to_free_count];
        if( m->sprites_to_free_count == 0 && !m->visible_places )
        {
            ToriMem_Free(ToriMem_Ui(), m->sprites_to_free); /* closed: that was all it had */
            m->sprites_to_free = NULL;
            m->sprites_to_free_capacity = 0;
        }
        return true;
    }
    if( m->tiles_to_free )
    {
        m->tiles_to_free = false;
        request->kind = WORLDMAP_FREE_TILES;
        request->area = m->new_square.area;
        request->x = m->new_square.x;
        request->y = m->new_square.y;
        return true;
    }
    if( m->players_requested )
    {
        request->kind = WORLDMAP_LIST_PLAYERS;
        request->area = m->view.area;
        return true;
    }
    if( m->new_square_is_drawn || needs_overview(m) || (m->disc_is_needed && !m->disc_sprite) ||
        m->heatmap.pixels )
    {
        request->kind = WORLDMAP_MAKE_SPRITE;
        if( m->new_square_is_drawn )
        {
            request->sprite = SPRITE_FOR_SQUARE;
            request->pixels = m->drawing.pixels;
            request->width = request->height = m->new_square.scale * SQUARE_TILES;
        }
        else if( needs_overview(m) )
        {
            request->sprite = SPRITE_FOR_OVERVIEW;
            request->pixels = m->view.overview;
            request->width = m->view.overview_width;
            request->height = m->view.overview_height;
        }
        else if( m->heatmap.pixels )
        {
            request->sprite = SPRITE_FOR_HEATMAP;
            request->pixels = m->heatmap.pixels;
            request->width = m->heatmap.place.box_width;
            request->height = m->heatmap.place.box_height;
        }
        else
        {
            if( !m->disc_pixels )
                draw_disc(m);
            request->sprite = SPRITE_FOR_DISC;
            request->pixels = m->disc_pixels;
            request->width = request->height = DISC_SIDE;
        }
        return true;
    }
    if( m->has_area && m->has_box && !m->has_icons )
    {
        request->kind = WORLDMAP_LIST_ICONS;
        request->area = m->view.area;
        return true;
    }
    for( ; m->elements_updated < m->elements_to_update; m->elements_updated++ )
    {
        int const id = m->element_ids[m->elements_updated];
        struct WorldMapElement const* const element = &m->elements[id];

        if( !element->sprite )
            continue;
        request->kind = WORLDMAP_UPDATE_ELEMENT;
        request->id = id;
        request->category = element->category;
        request->sprite = element->sprite;
        return true;
    }
    return false;
}

bool
WorldMap_NextRequest(
    struct WorldMap* m,
    struct WorldMapRequest* request)
{
    bool overlay;
    int at;

    assert(m);
    assert(request);
    *request = (struct WorldMapRequest){ 0 };
    if( next_quick_request(m, request) )
        return true;
    /* The square that is begun, before anything else. */
    if( m->drawing.tiles )
    {
        if( SquareDrawing_NextMissingFloor(&m->drawing, &overlay, &request->id) )
            request->kind = overlay ? WORLDMAP_FIND_OVERLAY : WORLDMAP_FIND_UNDERLAY;
        else if( (request->id = SquareDrawing_NextMissingLoc(&m->drawing)) >= 0 )
            request->kind = WORLDMAP_FIND_LOC;
        else
            request->kind = WORLDMAP_DRAW_COLUMNS;
        return true;
    }
    while( m->elements_known < m->element_count &&
           m->elements[m->element_ids[m->elements_known]].is_known )
        m->elements_known++;
    if( m->elements_known < m->element_count )
    {
        request->kind = WORLDMAP_FIND_ELEMENT;
        request->id = m->element_ids[m->elements_known];
        return true;
    }
    if( (at = find_missing_square(m)) < 0 )
        return false;
    request->kind = WORLDMAP_FIND_TILES;
    request->area = m->view.area;
    request->x = m->visible_places->items[at].region_x;
    request->y = m->visible_places->items[at].region_y;
    request->scale = m->view.scale;
    request->background = m->view.background;
    return true;
}

/* ---- the answers ---- */

void
WorldMap_SetSprite(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    int sprite)
{
    assert(m);
    assert(asked);
    assert(asked->kind == WORLDMAP_MAKE_SPRITE);
    assert(sprite > 0);
    if( asked->sprite == SPRITE_FOR_SQUARE )
    {
        m->new_square.sprite = sprite;
        store_new_square(m);
        m->new_square_is_drawn = false;
    }
    else if( asked->sprite == SPRITE_FOR_OVERVIEW )
    {
        m->overview_sprite = sprite;
        m->overview_area = m->view.area;
    }
    else if( asked->sprite == SPRITE_FOR_HEATMAP )
    {
        add_unused_sprite(m, m->heatmap.sprite);
        m->heatmap.sprite = sprite;
        Heatmap_FreePixels(&m->heatmap);
    }
    else
    {
        m->disc_sprite = sprite;
        ToriMem_Free(ToriMem_Ui(), m->disc_pixels);
        m->disc_pixels = NULL;
    }
}

void
WorldMap_SetPlayers(
    struct WorldMap* m,
    struct HeatmapPoint const* people,
    int count)
{
    struct HeatmapView const place = make_heatmap_view(m);

    assert(m->players_requested);
    m->players_requested = false;
    Heatmap_DrawImage(&m->heatmap, &place, m->view.step, people, count);
}

bool
WorldMap_FindPoint(
    struct WorldMapBox const* map,
    int scale_256,
    int tiles_east,
    int tiles_north,
    int* canvas_x,
    int* canvas_y)
{
    /* The pixels of a square of 64 tiles. */
    int const pixels = 64 * (scale_256 > 0 ? scale_256 : 256) / 256;
    int const square = pixels > 0 ? pixels : 1;
    int64_t x;
    int64_t y;

    assert(map);
    assert(canvas_x);
    assert(canvas_y);
    x = map->x + map->width / 2 + ((int64_t)tiles_east * 2 + 1) * square / 128;
    y = map->y + map->height / 2 - ((int64_t)tiles_north * 2 + 1) * square / 128;
    if( x < INT_MIN || x > INT_MAX || y < INT_MIN || y > INT_MAX )
        return false;
    *canvas_x = (int)x;
    *canvas_y = (int)y;
    return true;
}

void
WorldMap_SetHeatmapOn(
    struct WorldMap* m,
    bool on)
{
    assert(m);
    m->heatmap.is_on = on;
    m->heatmap.is_drawn = false;
}

void
WorldMap_SetIcons(
    struct WorldMap* m,
    struct WorldMapIcon const* icons,
    int count)
{
    assert(m);
    assert(icons || count == 0);
    m->icons = ToriMem_Realloc(ToriMem_Ui(), m->icons, (size_t)(count + 1) * sizeof(*m->icons));
    assert(m->icons);
    if( count > 0 )
        memcpy(m->icons, icons, (size_t)count * sizeof(*icons));
    m->icon_count = count;
    m->has_icons = true;
}

static struct WorldMapElement*
get_element(
    struct WorldMap* m,
    int id)
{
    assert(id >= 0);
    if( id >= m->element_cap )
    {
        int const cap = id * 2 > 1024 ? id * 2 : 1024;

        m->elements =
            ToriMem_Realloc(ToriMem_Ui(), m->elements, (size_t)cap * sizeof(*m->elements));
        assert(m->elements);
        memset(
            m->elements + m->element_cap, 0, (size_t)(cap - m->element_cap) * sizeof(*m->elements));
        m->element_cap = cap;
    }
    return &m->elements[id];
}

void
WorldMap_SetElement(
    struct WorldMap* m,
    int id,
    int category,
    int sprite)
{
    struct WorldMapElement* element;

    assert(m);
    assert(sprite >= 0);
    element = get_element(m, id);
    element->is_known = true;
    element->category = category;
    element->sprite = sprite;
}

void
WorldMap_UpdateElement(
    struct WorldMap* m,
    int id,
    bool visible,
    bool flashes,
    int width,
    int height)
{
    struct WorldMapElement* element;

    assert(m);
    assert(m->elements_updated < m->elements_to_update);
    assert(m->element_ids[m->elements_updated] == id);
    element = get_element(m, id);
    element->is_visible = visible;
    element->is_flashing = flashes;
    element->width = width;
    element->height = height;
    m->disc_is_needed |= visible && flashes;
    m->elements_updated++;
}

void
WorldMap_SetTiles(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    struct RSCache_WorldMapGeography const* tiles)
{
    assert(m);
    assert(asked);
    assert(asked->kind == WORLDMAP_FIND_TILES);
    m->new_square = (struct WorldMapSquare){
        .area = asked->area, .x = asked->x, .y = asked->y, .scale = asked->scale
    };
    if( tiles )
        SquareDrawing_Begin(&m->drawing, tiles, asked->scale, asked->background);
    else
        store_new_square(m);
}

void
WorldMap_SetFloorColour(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    int rgb)
{
    assert(m);
    assert(asked);
    assert(asked->kind == WORLDMAP_FIND_UNDERLAY || asked->kind == WORLDMAP_FIND_OVERLAY);
    SquareDrawing_SetFloorColour(&m->drawing, asked->kind == WORLDMAP_FIND_OVERLAY, asked->id, rgb);
}

void
WorldMap_AddLocType(
    struct WorldMap* m,
    struct WorldMapLoc const* loc)
{
    assert(m);
    SquareDrawing_AddLocType(&m->drawing, loc);
}

void
WorldMap_DrawColumns(
    struct WorldMap* m,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    assert(m);
    /* It was closed since that was asked. */
    if( !m->drawing.tiles || SquareDrawing_DrawColumns(&m->drawing, drawings, drawing_count) )
        return;
    m->drawing.tiles = NULL;
    m->tiles_to_free = true;
    m->new_square_is_drawn = true;
    m->new_square.marks = m->drawing.marks;
    m->new_square.mark_count = m->drawing.mark_count;
    m->drawing.marks = NULL;
    m->drawing.mark_count = m->drawing.mark_cap = 0;
}

/* ---- a picture ---- */

void
WorldMap_SetBoxes(
    struct WorldMap* m,
    struct WorldMapBox const* map,
    struct WorldMapBox const* overview)
{
    assert(m);
    if( !map )
        m->has_area = false; /* no square is missing */
    m->has_box = map != NULL;
    m->has_overview_box = overview != NULL;
    m->box = map ? *map : (struct WorldMapBox){ 0 };
    m->overview_box = overview ? *overview : (struct WorldMapBox){ 0 };
}

bool
WorldMap_IsShown(struct WorldMap const* m)
{
    assert(m);
    return m->has_box || m->has_overview_box;
}

static bool
is_in_box(
    struct WorldMap const* m,
    int x,
    int y)
{
    return x >= m->box.x - ICON_MARGIN && x <= m->box.x + m->box.width + ICON_MARGIN &&
           y >= m->box.y - ICON_MARGIN && y <= m->box.y + m->box.height + ICON_MARGIN;
}

/* Of a tile of the map, its south-west corner; so that squares that are neighbours touch. */
static int
to_canvas_x(
    struct WorldMap const* m,
    int x)
{
    return m->box.x + m->box.width / 2 + (x - m->view.center_x) * m->square_size / SQUARE_TILES;
}

static int
to_canvas_y(
    struct WorldMap const* m,
    int y)
{
    return m->box.y + m->box.height / 2 - (y - m->view.center_y) * m->square_size / SQUARE_TILES;
}

/* False: nothing of it can be drawn yet. */
static bool
is_ready_to_draw(struct WorldMap const* m)
{
    return m->has_area && m->has_box && m->view.center_x >= 0 && m->view.center_y >= 0;
}

static bool
is_hint_in_box(struct WorldMap const* m)
{
    return m->view.has_hint &&
           is_in_box(m, to_canvas_x(m, m->view.hint_x), to_canvas_y(m, m->view.hint_y));
}

void
WorldMap_BeginFrame(
    struct WorldMap* m,
    struct WorldMapView const* view)
{
    struct HeatmapView place;

    assert(m);
    if( !m->has_area || !view || view->area != m->view.area )
        m->has_icons = false;
    remove_old_squares(m);
    m->frame_count++;
    m->tile_count = 0;
    m->has_area = view != NULL;
    if( !m->visible_places )
    {
        m->visible_places = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*m->visible_places));
        assert(m->visible_places);
    }
    m->visible_places->count = 0;
    m->elements_updated = 0;
    m->elements_to_update = m->has_box ? m->element_count : 0;
    m->disc_is_needed = m->players_requested = false;
    if( m->overview_sprite && m->has_overview_box && (!view || view->area != m->overview_area) )
    {
        add_unused_sprite(m, m->overview_sprite);
        m->overview_sprite = 0;
    }
    if( !view )
        return;
    m->view = *view;
    m->view.scale = view->scale < 1 ? 1 : view->scale > 8 ? 8 : view->scale;
    m->square_size = SQUARE_TILES * view->scale_256 / 256;
    m->square_size = m->square_size < 1 ? 1 : m->square_size;
    if( !is_ready_to_draw(m) )
        return;
    m->view.scale = limit_scale(m, m->view.scale);
    (void)RS_WorldMapVisits_Build(
        m->visible_places,
        &(struct RS_WorldMapRegionBounds){
            view->min_square_x, view->min_square_y, view->max_square_x, view->max_square_y },
        &(struct RS_WorldMapViewport){
            view->center_x, view->center_y, m->box.width, m->box.height, m->square_size });
    find_visible_squares(m);
    m->disc_is_needed = is_hint_in_box(m);
    place = make_heatmap_view(m);
    m->players_requested = m->heatmap.is_on && m->box.width > 0 && m->box.height > 0 &&
                           Heatmap_IsStale(&m->heatmap, &place, view->step);
}

static void
add_tile(
    struct WorldMap* m,
    struct UITreeWorldMapTile const* tile)
{
    assert(tile->scene_id > 0);
    if( m->tile_count == m->tile_cap )
    {
        m->tile_cap = m->tile_cap ? m->tile_cap * 2 : 128;
        m->tiles = ToriMem_Realloc(ToriMem_Ui(), m->tiles, (size_t)m->tile_cap * sizeof(*m->tiles));
        assert(m->tiles);
    }
    m->tiles[m->tile_count++] = *tile;
}

/* `pixels`: those of the squares before it in this picture. One outside of the box is not drawn: it
 * was made for when the map is dragged. One of a finer zoom than this may not fit any more. */
static void
add_square(
    struct WorldMap* m,
    struct WorldMapSquare const* square,
    int* pixels)
{
    int const x = to_canvas_x(m, square->x * SQUARE_TILES);
    int const y = to_canvas_y(m, (square->y + 1) * SQUARE_TILES);

    if( !square->sprite || x >= m->box.x + m->box.width || x + m->square_size <= m->box.x ||
        y >= m->box.y + m->box.height || y + m->square_size <= m->box.y ||
        *pixels + count_square_pixels(square->scale) > SQUARE_PIXELS_MOST )
        return;
    *pixels += count_square_pixels(square->scale);
    add_tile(
        m,
        &(struct UITreeWorldMapTile){ .scene_id = square->sprite,
                                      .x = x,
                                      .y = y,
                                      .w = m->square_size,
                                      .h = m->square_size,
                                      .scaled = 1 });
}

/* Its middle there. */
static void
add_sprite(
    struct WorldMap* m,
    int sprite,
    int width,
    int height,
    int x,
    int y)
{
    add_tile(
        m,
        &(struct UITreeWorldMapTile){
            .scene_id = sprite, .x = x - width / 2, .y = y - height / 2, .w = width, .h = height });
}

/* An element that no picture had before is asked for. */
static void
add_icon(
    struct WorldMap* m,
    int id,
    int map_x,
    int map_y)
{
    int const x = to_canvas_x(m, map_x);
    int const y = to_canvas_y(m, map_y);
    struct WorldMapElement* element;

    if( !is_in_box(m, x, y) )
        return;
    element = get_element(m, id);
    if( !element->is_requested )
    {
        element->is_requested = true;
        if( m->element_count == m->element_id_cap )
        {
            m->element_id_cap = m->element_id_cap ? m->element_id_cap * 2 : 64;
            m->element_ids = ToriMem_Realloc(
                ToriMem_Ui(), m->element_ids, (size_t)m->element_id_cap * sizeof(*m->element_ids));
            assert(m->element_ids);
        }
        m->element_ids[m->element_count++] = id;
    }
    if( !element->is_visible || element->width <= 0 )
        return;
    if( element->is_flashing )
        add_sprite(m, m->disc_sprite, DISC_SIDE, DISC_SIDE, x, y);
    add_sprite(m, element->sprite, element->width, element->height, x, y);
}

static void
fill_overview(struct WorldMap* m)
{
    m->overview_tile = (struct UITreeWorldMapTile){ .scene_id = m->overview_sprite,
                                                    .x = m->overview_box.x,
                                                    .y = m->overview_box.y,
                                                    .w = m->overview_box.width,
                                                    .h = m->overview_box.height,
                                                    .scaled = 1 };
}

/* The squares; over them the locs' icons of one square after another, then the cache's own: of two
 * at one place the later one is seen. */
void
WorldMap_EndFrame(struct WorldMap* m)
{
    int square_pixels = 0;

    assert(m);
    assert(m->elements_updated == m->elements_to_update);
    m->view.overview = NULL;
    fill_overview(m);
    if( !is_ready_to_draw(m) )
        return;
    for( int i = 0; i < m->visible_places->count; i++ )
        if( m->visible_squares[i] >= 0 )
            add_square(m, &m->squares[m->visible_squares[i]], &square_pixels);
    if( m->heatmap.is_on && m->heatmap.sprite )
        add_tile(
            m,
            &(struct UITreeWorldMapTile){ .scene_id = m->heatmap.sprite,
                                          .x = m->box.x,
                                          .y = m->box.y,
                                          .w = m->box.width,
                                          .h = m->box.height });
    for( int i = 0; i < m->visible_places->count; i++ )
    {
        struct WorldMapSquare const* const square =
            m->visible_squares[i] < 0 ? NULL : &m->squares[m->visible_squares[i]];

        for( int k = 0; square && k < square->mark_count; k++ )
            add_icon(
                m,
                square->marks[k].element,
                square->x * SQUARE_TILES + square->marks[k].x,
                square->y * SQUARE_TILES + square->marks[k].y);
    }
    for( int i = 0; i < m->icon_count; i++ )
        add_icon(m, m->icons[i].element, m->icons[i].x, m->icons[i].y);
    if( is_hint_in_box(m) )
        add_sprite(
            m,
            m->disc_sprite,
            DISC_SIDE,
            DISC_SIDE,
            to_canvas_x(m, m->view.hint_x),
            to_canvas_y(m, m->view.hint_y));
}

void
WorldMap_Close(struct WorldMap* m)
{
    assert(m);
    while( m->square_count > 0 )
        remove_square(m, m->square_count - 1);
    add_unused_sprite(m, m->overview_sprite);
    add_unused_sprite(m, m->disc_sprite);
    add_unused_sprite(m, m->heatmap.sprite);
    Heatmap_FreePixels(&m->heatmap);
    ToriMem_Free(ToriMem_Ui(), m->squares);
    ToriMem_Free(ToriMem_Ui(), m->elements);
    ToriMem_Free(ToriMem_Ui(), m->element_ids);
    ToriMem_Free(ToriMem_Ui(), m->disc_pixels);
    ToriMem_Free(ToriMem_Ui(), m->visible_places);
    ToriMem_Free(ToriMem_Ui(), m->visible_squares);
    ToriMem_Free(ToriMem_Ui(), m->icons);
    ToriMem_Free(ToriMem_Ui(), m->tiles);
    if( m->new_square_is_drawn )
        ToriMem_Free(ToriMem_Ui(), m->new_square.marks);
    SquareDrawing_Free(&m->drawing);
    *m = (struct WorldMap){ .has_box = m->has_box,
                            .box = m->box,
                            .has_overview_box = m->has_overview_box,
                            .overview_box = m->overview_box,
                            .drag = m->drag,
                            .heatmap.is_on = m->heatmap.is_on,
                            .sprites_to_free = m->sprites_to_free,
                            .sprites_to_free_count = m->sprites_to_free_count,
                            .sprites_to_free_capacity = m->sprites_to_free_capacity };
}

/* ---- the mouse on it ---- */

/* As v3 (game/rs_worldmap_drag.c). While it is dragged, the map is where it was plus the whole way
 * of the mouse since: with one step after another the parts of a tile would be lost. */
enum WorldMapMouseResult
WorldMap_HandleMouse(
    struct WorldMap* m,
    struct WorldMapView const* view,
    struct WorldMapMouse const* mouse,
    int* out_x,
    int* out_y)
{
    assert(m);
    assert(mouse);
    assert(out_x);
    assert(out_y);
    if( !view || m->box.width <= 0 || m->box.height <= 0 )
    {
        m->drag.active = false;
        return WORLDMAP_MOUSE_NOTHING;
    }
    if( !m->drag.active )
    {
        if( !mouse->pressed || mouse->is_blocked || view->center_x < 0 || view->center_y < 0 ||
            mouse->x < m->box.x || mouse->x >= m->box.x + m->box.width || mouse->y < m->box.y ||
            mouse->y >= m->box.y + m->box.height )
            return WORLDMAP_MOUSE_NOTHING;
        m->drag.active = true;
        m->drag.moved = false;
        m->drag.from_x = mouse->x;
        m->drag.from_y = mouse->y;
        m->drag.middle_x = view->center_x;
        m->drag.middle_y = view->center_y;
    }
    if( !mouse->held || mouse->released )
    {
        m->drag.active = false;
        if( m->drag.moved || view->center_x < 0 || view->center_y < 0 )
            return WORLDMAP_MOUSE_NOTHING;
        *out_x =
            view->center_x + (mouse->x - (m->box.x + m->box.width / 2)) * 256 / view->scale_256;
        *out_y =
            view->center_y - (mouse->y - (m->box.y + m->box.height / 2)) * 256 / view->scale_256;
        return WORLDMAP_MOUSE_CLICKED;
    }
    *out_x = m->drag.middle_x - (mouse->x - m->drag.from_x) * 256 / view->scale_256;
    *out_y = m->drag.middle_y + (mouse->y - m->drag.from_y) * 256 / view->scale_256;
    if( *out_x == view->center_x && *out_y == view->center_y )
        return WORLDMAP_MOUSE_NOTHING;
    m->drag.moved = true;
    return WORLDMAP_MOUSE_DRAGGED;
}
