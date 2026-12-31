#include "worldmap/worldmap.h"

#include "game/rs_worldmap_view.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* v3's: white, in a yellow ring. */
#define DISC_SIDE 30
#define DISC_WHITE 7

enum
{
    /* So many bytes of squares that nobody sees may stay, for who scrolls back. */
    KEEPS = 16 << 20,
    /* An icon may reach into the box from outside. */
    ICON_REACH = 32
};

/* WorldMapRequest::sprite of a WORLDMAP_MAKE_SPRITE: whose it will be. */
enum
{
    OF_SQUARE,
    OF_OVERVIEW,
    OF_DISC,
    OF_HEAT
};

/* ---- its sprites ---- */

static void
free_later(
    struct WorldMap* m,
    int sprite)
{
    if( !sprite )
        return;
    if( m->unused_count == m->unused_cap )
    {
        m->unused_cap = m->unused_cap ? m->unused_cap * 2 : 64;
        m->unused =
            ToriMem_Realloc(ToriMem_Ui(), m->unused, (size_t)m->unused_cap * sizeof(*m->unused));
        assert(m->unused);
    }
    m->unused[m->unused_count++] = sprite;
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

static size_t
bytes_of(struct WorldMapSquare const* square)
{
    size_t const side = (size_t)(square->scale * SQUARE_TILES);

    return square->sprite ? side * side * 4 : 0;
}

static void
drop_square(
    struct WorldMap* m,
    int at)
{
    free_later(m, m->squares[at].sprite);
    m->bytes -= bytes_of(&m->squares[at]);
    ToriMem_Free(ToriMem_Ui(), m->squares[at].marks);
    m->squares[at] = m->squares[--m->square_count];
}

/* Those that the last picture did not show, if they are many. */
static void
drop_unseen_squares(struct WorldMap* m)
{
    while( m->bytes > KEEPS )
    {
        int oldest = -1;

        for( int i = 0; i < m->square_count; i++ )
            if( m->squares[i].seen != m->pictures &&
                (oldest < 0 || m->squares[i].seen < m->squares[oldest].seen) )
                oldest = i;
        if( oldest < 0 )
            return;
        drop_square(m, oldest);
    }
}

/* `coming` is one of them. */
static void
keep_square(struct WorldMap* m)
{
    m->coming.seen = m->pictures;
    if( m->square_count == m->square_cap )
    {
        m->square_cap = m->square_cap ? m->square_cap * 2 : 64;
        m->squares =
            ToriMem_Realloc(ToriMem_Ui(), m->squares, (size_t)m->square_cap * sizeof(*m->squares));
        assert(m->squares);
    }
    m->squares[m->square_count++] = m->coming;
    m->bytes += bytes_of(&m->coming);
    /* So that the next one is not this one again. */
    for( int i = 0; m->has_area && m->view.area == m->coming.area && i < m->visits->count; i++ )
        if( m->visits->items[i].region_x == m->coming.x &&
            m->visits->items[i].region_y == m->coming.y )
            m->shown[i] = m->square_count - 1;
}

/* Which square is there for each that the box shows: drawn for this zoom, or else the finest. */
static void
find_squares(struct WorldMap* m)
{
    int const count = m->visits->count;

    if( count > m->shown_cap )
    {
        m->shown_cap = count;
        m->shown = ToriMem_Realloc(ToriMem_Ui(), m->shown, (size_t)count * sizeof(*m->shown));
        assert(m->shown);
    }
    for( int i = 0; i < count; i++ )
        m->shown[i] = -1;
    for( int at = 0; at < m->square_count; at++ )
    {
        struct WorldMapSquare* const square = &m->squares[at];

        for( int i = 0; square->area == m->view.area && i < count; i++ )
        {
            int const other = m->shown[i];

            if( m->visits->items[i].region_x != square->x ||
                m->visits->items[i].region_y != square->y )
                continue;
            if( other < 0 || square->scale == m->view.scale ||
                (m->squares[other].scale != m->view.scale &&
                 m->squares[other].scale < square->scale) )
                m->shown[i] = at;
            break;
        }
    }
    for( int i = 0; i < count; i++ )
        if( m->shown[i] >= 0 )
            m->squares[m->shown[i]].seen = m->pictures;
}

/* Of the visits, the first whose square is to be drawn. -1: none. */
static int
missing_square(struct WorldMap const* m)
{
    for( int i = 0; m->has_area && i < m->visits->count; i++ )
        if( m->shown[i] < 0 ||
            (m->squares[m->shown[i]].scale != m->view.scale && m->squares[m->shown[i]].sprite) )
            return i;
    return -1;
}

/* ---- what it asks for ---- */

static struct HeatPlace
heat_place(struct WorldMap const* m)
{
    return (struct HeatPlace){
        m->box.width, m->box.height, m->view.middle_x, m->view.middle_y, m->square_px
    };
}

static bool
wants_overview(struct WorldMap const* m)
{
    return m->has_overview_box && m->has_area && m->view.overview && !m->overview;
}

/* What takes no time. */
static bool
next_quick_request(
    struct WorldMap* m,
    struct WorldMapRequest* request)
{
    if( m->unused_count > 0 )
    {
        request->kind = WORLDMAP_FREE_SPRITE;
        request->sprite = m->unused[--m->unused_count];
        if( m->unused_count == 0 && !m->visits )
        {
            ToriMem_Free(ToriMem_Ui(), m->unused); /* closed: that was all it had */
            m->unused = NULL;
            m->unused_cap = 0;
        }
        return true;
    }
    if( m->tiles_unused )
    {
        m->tiles_unused = false;
        request->kind = WORLDMAP_FREE_TILES;
        request->area = m->coming.area;
        request->x = m->coming.x;
        request->y = m->coming.y;
        return true;
    }
    if( m->people_wanted )
    {
        request->kind = WORLDMAP_LIST_PEOPLE;
        request->area = m->view.area;
        return true;
    }
    if( m->drawn || wants_overview(m) || (m->disc_wanted && !m->disc) || m->heat.pixels )
    {
        request->kind = WORLDMAP_MAKE_SPRITE;
        if( m->drawn )
        {
            request->sprite = OF_SQUARE;
            request->pixels = m->drawing.pixels;
            request->width = request->height = m->coming.scale * SQUARE_TILES;
        }
        else if( wants_overview(m) )
        {
            request->sprite = OF_OVERVIEW;
            request->pixels = m->view.overview;
            request->width = m->view.overview_width;
            request->height = m->view.overview_height;
        }
        else if( m->heat.pixels )
        {
            request->sprite = OF_HEAT;
            request->pixels = m->heat.pixels;
            request->width = m->heat.place.box_width;
            request->height = m->heat.place.box_height;
        }
        else
        {
            if( !m->disc_pixels )
                draw_disc(m);
            request->sprite = OF_DISC;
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
    for( ; m->updated < m->to_update; m->updated++ )
    {
        int const id = m->element_ids[m->updated];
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
        if( Square_NextFloor(&m->drawing, &overlay, &request->id) )
            request->kind = overlay ? WORLDMAP_FIND_OVERLAY : WORLDMAP_FIND_UNDERLAY;
        else if( (request->id = Square_NextLoc(&m->drawing)) >= 0 )
            request->kind = WORLDMAP_FIND_LOC;
        else
            request->kind = WORLDMAP_DRAW_PIECE;
        return true;
    }
    while( m->found < m->element_count && m->elements[m->element_ids[m->found]].known )
        m->found++;
    if( m->found < m->element_count )
    {
        request->kind = WORLDMAP_FIND_ELEMENT;
        request->id = m->element_ids[m->found];
        return true;
    }
    if( (at = missing_square(m)) < 0 )
        return false;
    request->kind = WORLDMAP_FIND_TILES;
    request->area = m->view.area;
    request->x = m->visits->items[at].region_x;
    request->y = m->visits->items[at].region_y;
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
    if( asked->sprite == OF_SQUARE )
    {
        m->coming.sprite = sprite;
        keep_square(m);
        m->drawn = false;
    }
    else if( asked->sprite == OF_OVERVIEW )
    {
        m->overview = sprite;
        m->overview_area = m->view.area;
    }
    else if( asked->sprite == OF_HEAT )
    {
        free_later(m, m->heat.sprite);
        m->heat.sprite = sprite;
        Heat_FreePixels(&m->heat);
    }
    else
    {
        m->disc = sprite;
        ToriMem_Free(ToriMem_Ui(), m->disc_pixels);
        m->disc_pixels = NULL;
    }
}

void
WorldMap_SetPeople(
    struct WorldMap* m,
    struct HeatPoint const* people,
    int count)
{
    struct HeatPlace const place = heat_place(m);

    assert(m->people_wanted);
    m->people_wanted = false;
    Heat_Draw(&m->heat, &place, m->view.step, people, count);
}

void
WorldMap_SetHeat(
    struct WorldMap* m,
    bool on)
{
    assert(m);
    m->heat.is_on = on;
    m->heat.is_drawn = false;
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
element_of(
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
    element = element_of(m, id);
    element->known = true;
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
    assert(m->updated < m->to_update);
    assert(m->element_ids[m->updated] == id);
    element = element_of(m, id);
    element->visible = visible;
    element->flashes = flashes;
    element->width = width;
    element->height = height;
    m->disc_wanted |= visible && flashes;
    m->updated++;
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
    m->coming = (struct WorldMapSquare){
        .area = asked->area, .x = asked->x, .y = asked->y, .scale = asked->scale
    };
    if( tiles )
        Square_Begin(&m->drawing, tiles, asked->scale, asked->background);
    else
        keep_square(m);
}

void
WorldMap_SetFloor(
    struct WorldMap* m,
    struct WorldMapRequest const* asked,
    int rgb)
{
    assert(m);
    assert(asked);
    assert(asked->kind == WORLDMAP_FIND_UNDERLAY || asked->kind == WORLDMAP_FIND_OVERLAY);
    Square_SetFloor(&m->drawing, asked->kind == WORLDMAP_FIND_OVERLAY, asked->id, rgb);
}

void
WorldMap_AddLoc(
    struct WorldMap* m,
    struct WorldMapLoc const* loc)
{
    assert(m);
    Square_AddLoc(&m->drawing, loc);
}

void
WorldMap_DrawPiece(
    struct WorldMap* m,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    assert(m);
    /* It was closed since that was asked. */
    if( !m->drawing.tiles || Square_DrawPiece(&m->drawing, drawings, drawing_count) )
        return;
    m->drawing.tiles = NULL;
    m->tiles_unused = true;
    m->drawn = true;
    m->coming.marks = m->drawing.marks;
    m->coming.mark_count = m->drawing.mark_count;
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
    return x >= m->box.x - ICON_REACH && x <= m->box.x + m->box.width + ICON_REACH &&
           y >= m->box.y - ICON_REACH && y <= m->box.y + m->box.height + ICON_REACH;
}

/* Of a tile of the map, its south-west corner; so that squares that are neighbours touch. */
static int
canvas_x(
    struct WorldMap const* m,
    int x)
{
    return m->box.x + m->box.width / 2 + (x - m->view.middle_x) * m->square_px / SQUARE_TILES;
}

static int
canvas_y(
    struct WorldMap const* m,
    int y)
{
    return m->box.y + m->box.height / 2 - (y - m->view.middle_y) * m->square_px / SQUARE_TILES;
}

/* False: nothing of it can be drawn yet. */
static bool
has_middle(struct WorldMap const* m)
{
    return m->has_area && m->has_box && m->view.middle_x >= 0 && m->view.middle_y >= 0;
}

static bool
is_hint_in_box(struct WorldMap const* m)
{
    return m->view.has_hint &&
           is_in_box(m, canvas_x(m, m->view.hint_x), canvas_y(m, m->view.hint_y));
}

void
WorldMap_BeginPicture(
    struct WorldMap* m,
    struct WorldMapView const* view)
{
    struct HeatPlace place;

    assert(m);
    if( !m->has_area || !view || view->area != m->view.area )
        m->has_icons = false;
    drop_unseen_squares(m);
    m->pictures++;
    m->tile_count = 0;
    m->has_area = view != NULL;
    if( !m->visits )
    {
        m->visits = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*m->visits));
        assert(m->visits);
    }
    m->visits->count = 0;
    m->updated = 0;
    m->to_update = m->has_box ? m->element_count : 0;
    m->disc_wanted = m->people_wanted = false;
    if( m->overview && m->has_overview_box && (!view || view->area != m->overview_area) )
    {
        free_later(m, m->overview);
        m->overview = 0;
    }
    if( !view )
        return;
    m->view = *view;
    m->view.scale = view->scale < 1 ? 1 : view->scale > 8 ? 8 : view->scale;
    m->square_px = SQUARE_TILES * view->scale_256 / 256;
    m->square_px = m->square_px < 1 ? 1 : m->square_px;
    if( !has_middle(m) )
        return;
    (void)RS_WorldMapVisits_Build(
        m->visits,
        &(struct RS_WorldMapRegionBounds){ view->low_x, view->low_y, view->high_x, view->high_y },
        &(struct RS_WorldMapViewport){
            view->middle_x, view->middle_y, m->box.width, m->box.height, m->square_px });
    find_squares(m);
    m->disc_wanted = is_hint_in_box(m);
    place = heat_place(m);
    m->people_wanted = m->heat.is_on && m->box.width > 0 && m->box.height > 0 &&
                       Heat_IsStale(&m->heat, &place, view->step);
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

static void
add_square(
    struct WorldMap* m,
    struct WorldMapSquare const* square)
{
    if( square->sprite )
        add_tile(
            m,
            &(struct UITreeWorldMapTile){ .scene_id = square->sprite,
                                          .x = canvas_x(m, square->x * SQUARE_TILES),
                                          .y = canvas_y(m, (square->y + 1) * SQUARE_TILES),
                                          .w = m->square_px,
                                          .h = m->square_px,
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
    int const x = canvas_x(m, map_x);
    int const y = canvas_y(m, map_y);
    struct WorldMapElement* element;

    if( !is_in_box(m, x, y) )
        return;
    element = element_of(m, id);
    if( !element->asked )
    {
        element->asked = true;
        if( m->element_count == m->element_id_cap )
        {
            m->element_id_cap = m->element_id_cap ? m->element_id_cap * 2 : 64;
            m->element_ids = ToriMem_Realloc(
                ToriMem_Ui(), m->element_ids, (size_t)m->element_id_cap * sizeof(*m->element_ids));
            assert(m->element_ids);
        }
        m->element_ids[m->element_count++] = id;
    }
    if( !element->visible || element->width <= 0 )
        return;
    if( element->flashes )
        add_sprite(m, m->disc, DISC_SIDE, DISC_SIDE, x, y);
    add_sprite(m, element->sprite, element->width, element->height, x, y);
}

static void
fill_overview(struct WorldMap* m)
{
    m->overview_tile = (struct UITreeWorldMapTile){ .scene_id = m->overview,
                                                    .x = m->overview_box.x,
                                                    .y = m->overview_box.y,
                                                    .w = m->overview_box.width,
                                                    .h = m->overview_box.height,
                                                    .scaled = 1 };
}

/* The squares; over them the locs' icons of one square after another, then the cache's own: of two
 * at one place the later one is seen. */
void
WorldMap_EndPicture(struct WorldMap* m)
{
    assert(m);
    assert(m->updated == m->to_update);
    m->view.overview = NULL;
    fill_overview(m);
    if( !has_middle(m) )
        return;
    for( int i = 0; i < m->visits->count; i++ )
        if( m->shown[i] >= 0 )
            add_square(m, &m->squares[m->shown[i]]);
    if( m->heat.is_on && m->heat.sprite )
        add_tile(
            m,
            &(struct UITreeWorldMapTile){ .scene_id = m->heat.sprite,
                                          .x = m->box.x,
                                          .y = m->box.y,
                                          .w = m->box.width,
                                          .h = m->box.height });
    for( int i = 0; i < m->visits->count; i++ )
    {
        struct WorldMapSquare const* const square =
            m->shown[i] < 0 ? NULL : &m->squares[m->shown[i]];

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
            m->disc,
            DISC_SIDE,
            DISC_SIDE,
            canvas_x(m, m->view.hint_x),
            canvas_y(m, m->view.hint_y));
}

void
WorldMap_Close(struct WorldMap* m)
{
    assert(m);
    while( m->square_count > 0 )
        drop_square(m, m->square_count - 1);
    free_later(m, m->overview);
    free_later(m, m->disc);
    free_later(m, m->heat.sprite);
    Heat_FreePixels(&m->heat);
    ToriMem_Free(ToriMem_Ui(), m->squares);
    ToriMem_Free(ToriMem_Ui(), m->elements);
    ToriMem_Free(ToriMem_Ui(), m->element_ids);
    ToriMem_Free(ToriMem_Ui(), m->disc_pixels);
    ToriMem_Free(ToriMem_Ui(), m->visits);
    ToriMem_Free(ToriMem_Ui(), m->shown);
    ToriMem_Free(ToriMem_Ui(), m->icons);
    ToriMem_Free(ToriMem_Ui(), m->tiles);
    if( m->drawn )
        ToriMem_Free(ToriMem_Ui(), m->coming.marks);
    Square_Free(&m->drawing);
    *m = (struct WorldMap){ .has_box = m->has_box,
                            .box = m->box,
                            .has_overview_box = m->has_overview_box,
                            .overview_box = m->overview_box,
                            .drag = m->drag,
                            .heat.is_on = m->heat.is_on,
                            .unused = m->unused,
                            .unused_count = m->unused_count,
                            .unused_cap = m->unused_cap };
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
        if( !mouse->pressed || mouse->taken || view->middle_x < 0 || view->middle_y < 0 ||
            mouse->x < m->box.x || mouse->x >= m->box.x + m->box.width || mouse->y < m->box.y ||
            mouse->y >= m->box.y + m->box.height )
            return WORLDMAP_MOUSE_NOTHING;
        m->drag.active = true;
        m->drag.moved = false;
        m->drag.from_x = mouse->x;
        m->drag.from_y = mouse->y;
        m->drag.middle_x = view->middle_x;
        m->drag.middle_y = view->middle_y;
    }
    if( !mouse->held || mouse->released )
    {
        m->drag.active = false;
        if( m->drag.moved || view->middle_x < 0 || view->middle_y < 0 )
            return WORLDMAP_MOUSE_NOTHING;
        *out_x =
            view->middle_x + (mouse->x - (m->box.x + m->box.width / 2)) * 256 / view->scale_256;
        *out_y =
            view->middle_y - (mouse->y - (m->box.y + m->box.height / 2)) * 256 / view->scale_256;
        return WORLDMAP_MOUSE_CLICKED;
    }
    *out_x = m->drag.middle_x - (mouse->x - m->drag.from_x) * 256 / view->scale_256;
    *out_y = m->drag.middle_y + (mouse->y - m->drag.from_y) * 256 / view->scale_256;
    if( *out_x == view->middle_x && *out_y == view->middle_y )
        return WORLDMAP_MOUSE_NOTHING;
    m->drag.moved = true;
    return WORLDMAP_MOUSE_DRAGGED;
}
