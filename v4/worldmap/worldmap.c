#include "worldmap/worldmap.h"

#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"
#include "game/rs_worldmap.h"
#include "game/rs_worldmap_render.h"
#include "game/rs_worldmap_view.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <rscache.h>
#include <string.h>

enum
{
    /* So many bytes of squares that nobody sees may stay, for who scrolls back. */
    KEEPS = 16 << 20,
    /* An icon may reach into the box from outside. */
    ICON_REACH = 32,
    /* A square is put together from at most 8 x 8 pieces. */
    SOURCES_MOST = 64
};

/* ---- its squares ---- */

static size_t
bytes_of(struct WorldMapSquare const* square)
{
    size_t const side = (size_t)(square->scale * SQUARE_TILES);

    return square->sprite ? side * side * 4 : 0;
}

void
WorldMap_Init(
    struct WorldMap* m,
    struct RS_WorldMapState* said,
    struct CacheProvider* provider)
{
    assert(m);
    assert(said);
    assert(provider);
    memset(m, 0, sizeof(*m));
    m->said = said;
    m->provider = provider;
}

static int
drop(
    struct WorldMap* m,
    int at)
{
    int const sprite = m->squares[at].sprite;

    m->bytes -= bytes_of(&m->squares[at]);
    ToriMem_Free(ToriMem_Ui(), m->squares[at].marks);
    m->squares[at] = m->squares[--m->square_count];
    return sprite;
}

int
WorldMap_TakeUnusedSquare(struct WorldMap* m)
{
    assert(m);
    while( m->bytes > KEEPS )
    {
        int oldest = -1;
        int sprite;

        for( int i = 0; i < m->square_count; i++ )
            if( m->squares[i].seen != m->pictures &&
                (oldest < 0 || m->squares[i].seen < m->squares[oldest].seen) )
                oldest = i;
        if( oldest < 0 )
            return 0;
        if( (sprite = drop(m, oldest)) )
            return sprite;
    }
    return 0;
}

int
WorldMap_TakeAnySquare(struct WorldMap* m)
{
    int sprite = 0;

    assert(m);
    while( m->square_count > 0 && !sprite )
        sprite = drop(m, 0);
    if( sprite )
        return sprite;
    m->area = NULL;
    ToriMem_Free(ToriMem_Ui(), m->squares);
    ToriMem_Free(ToriMem_Ui(), m->visits);
    ToriMem_Free(ToriMem_Ui(), m->shown);
    ToriMem_Free(ToriMem_Ui(), m->icons);
    ToriMem_Free(ToriMem_Ui(), m->tiles);
    m->squares = NULL;
    m->visits = NULL;
    m->shown = NULL;
    m->icons = NULL;
    m->tiles = NULL;
    m->square_cap = m->shown_cap = m->tile_cap = 0;
    m->icon_count = m->tile_count = 0;
    return 0;
}

void
WorldMap_Free(struct WorldMap* m)
{
    assert(m);
    while( WorldMap_TakeAnySquare(m) )
        ;
    Square_Reset(&m->drawing);
}

/* ---- a picture ---- */

/* The cache says where in the world they are; that is somewhere else on the map. */
static void
list_icons(struct WorldMap* m)
{
    struct ToriRS_WorldMapArea const* const area = m->area;

    m->icon_count = 0;
    m->icons =
        ToriMem_Realloc(ToriMem_Ui(), m->icons, (size_t)(area->icon_count + 1) * sizeof(*m->icons));
    assert(m->icons);
    for( int i = 0; i < area->icon_count; i++ )
    {
        struct WorldMapIcon* const icon = &m->icons[m->icon_count];
        int level;
        int x;
        int z;

        ToriRS_WorldMapUnpackCoord(area->icons[i].coord, &level, &x, &z);
        icon->element = area->icons[i].element;
        if( !area->icons[i].hidden &&
            ToriRS_WorldMapArea_Position(area, level, x, z, &icon->x, &icon->y) )
            m->icon_count++;
    }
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

        for( int i = 0; square->area == m->area->id && i < count; i++ )
        {
            int const other = m->shown[i];

            if( m->visits->items[i].region_x != square->x ||
                m->visits->items[i].region_y != square->y )
                continue;
            if( other < 0 || square->scale == m->scale ||
                (m->squares[other].scale != m->scale && m->squares[other].scale < square->scale) )
                m->shown[i] = at;
            break;
        }
    }
    for( int i = 0; i < count; i++ )
        if( m->shown[i] >= 0 )
            m->squares[m->shown[i]].seen = m->pictures;
}

void
WorldMap_Hide(struct WorldMap* m)
{
    assert(m);
    m->area = NULL;
}

bool
WorldMap_SetView(
    struct WorldMap* m,
    struct WorldMapBox const* box)
{
    struct ToriRS_WorldMapArea const* const before = m->area;

    assert(box);
    m->pictures++;
    m->tile_count = 0;
    m->box = *box;
    m->area = RS_WorldMap_Sync(m->said) ? RS_WorldMap_CurrentArea(m->said) : NULL;
    if( !m->visits )
    {
        m->visits = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*m->visits));
        assert(m->visits);
    }
    m->visits->count = 0;
    if( !m->area )
        return false;
    if( m->area != before )
        list_icons(m);
    RS_WorldMap_DisplayPosition(m->said, &m->middle_x, &m->middle_y);
    if( m->middle_x < 0 || m->middle_y < 0 )
        return false;
    m->scale = RS_WorldMap_ZoomScale(m->said);
    m->scale = m->scale < 1 ? 1 : m->scale > 8 ? 8 : m->scale;
    m->square_px = SQUARE_TILES * RS_WorldMap_ZoomScaleFp(m->said) / RS_WORLDMAP_ZOOM_SCALE_ONE;
    m->square_px = m->square_px < 1 ? 1 : m->square_px;
    (void)RS_WorldMapVisits_Build(
        m->visits,
        &(struct RS_WorldMapRegionBounds){ m->area->region_low_x,
                                           m->area->region_low_y,
                                           m->area->region_high_x,
                                           m->area->region_high_y },
        &(struct RS_WorldMapViewport){
            m->middle_x, m->middle_y, box->width, box->height, m->square_px });
    find_squares(m);
    return true;
}

int
WorldMap_Background(struct WorldMap const* m)
{
    assert(m);
    return m->area ? m->area->background_colour & 0xFFFFFF : 0;
}

/* Of a tile of the map, its south-west corner; so that squares that are neighbours touch. */
static int
canvas_x(
    struct WorldMap const* m,
    int x)
{
    return m->box.x + m->box.width / 2 + (x - m->middle_x) * m->square_px / SQUARE_TILES;
}

static int
canvas_y(
    struct WorldMap const* m,
    int y)
{
    return m->box.y + m->box.height / 2 - (y - m->middle_y) * m->square_px / SQUARE_TILES;
}

void
WorldMap_AddEntry(
    struct WorldMap* m,
    int sprite,
    struct WorldMapBox const* box,
    bool stretched)
{
    assert(m);
    assert(sprite > 0);
    assert(box);
    if( m->tile_count == m->tile_cap )
    {
        m->tile_cap = m->tile_cap ? m->tile_cap * 2 : 128;
        m->tiles = ToriMem_Realloc(ToriMem_Ui(), m->tiles, (size_t)m->tile_cap * sizeof(*m->tiles));
        assert(m->tiles);
    }
    m->tiles[m->tile_count++] = (struct UITreeWorldMapTile){ .scene_id = sprite,
                                                             .x = box->x,
                                                             .y = box->y,
                                                             .w = box->width,
                                                             .h = box->height,
                                                             .scaled = stretched };
}

void
WorldMap_PutSquares(struct WorldMap* m)
{
    assert(m);
    for( int i = 0; i < m->visits->count; i++ )
    {
        struct WorldMapSquare const* const square =
            m->shown[i] < 0 ? NULL : &m->squares[m->shown[i]];

        if( square && square->sprite )
            WorldMap_AddEntry(
                m,
                square->sprite,
                &(struct WorldMapBox){ canvas_x(m, square->x * SQUARE_TILES),
                                       canvas_y(m, (square->y + 1) * SQUARE_TILES),
                                       m->square_px,
                                       m->square_px },
                true);
    }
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

/* The locs' of one square after another, then the cache's own: of two at one place the later one is
 * seen. */
bool
WorldMap_NextIcon(
    struct WorldMap* m,
    int at[2],
    struct WorldMapIcon* icon)
{
    assert(m);
    assert(at);
    assert(icon);
    while( at[0] <= m->visits->count )
    {
        bool const own = at[0] == m->visits->count;
        struct WorldMapSquare const* const square =
            own || m->shown[at[0]] < 0 ? NULL : &m->squares[m->shown[at[0]]];

        if( at[1] >= (own ? m->icon_count : square ? square->mark_count : 0) )
        {
            at[0]++;
            at[1] = 0;
            continue;
        }
        if( own )
            *icon = m->icons[at[1]];
        else
            *icon = (struct WorldMapIcon){ square->marks[at[1]].element,
                                           square->x * SQUARE_TILES + square->marks[at[1]].x,
                                           square->y * SQUARE_TILES + square->marks[at[1]].y };
        at[1]++;
        icon->x = canvas_x(m, icon->x);
        icon->y = canvas_y(m, icon->y);
        if( is_in_box(m, icon->x, icon->y) )
            return true;
    }
    return false;
}

bool
WorldMap_TileToCanvas(
    struct WorldMap const* m,
    int level,
    int x,
    int z,
    int* out_x,
    int* out_y)
{
    assert(m);
    assert(out_x);
    assert(out_y);
    if( !m->area || !ToriRS_WorldMapArea_Position(m->area, level, x, z, out_x, out_y) )
        return false;
    *out_x = canvas_x(m, *out_x);
    *out_y = canvas_y(m, *out_y);
    return is_in_box(m, *out_x, *out_y);
}

/* ---- a square ---- */

static int
missing(struct WorldMap const* m)
{
    for( int i = 0; m->area && i < m->visits->count; i++ )
        if( m->shown[i] < 0 ||
            (m->squares[m->shown[i]].scale != m->scale && m->squares[m->shown[i]].sprite) )
            return i;
    return -1;
}

bool
WorldMap_IsComplete(struct WorldMap const* m)
{
    assert(m);
    return missing(m) < 0;
}

bool
WorldMap_BeginSquare(struct WorldMap* m)
{
    int const at = missing(m);

    assert(!m->drawing.pixels);
    if( at < 0 )
        return false;
    m->coming = (struct WorldMapSquare){
        .area = m->area->id,
        .x = m->visits->items[at].region_x,
        .y = m->visits->items[at].region_y,
        .scale = m->scale,
    };
    Square_Reset(&m->drawing);
    m->drawing = (struct SquareDrawing){ .provider = m->provider,
                                         .background = WorldMap_Background(m),
                                         .scale = m->scale,
                                         .asked_id = -1 };
    return true;
}

static int
tiles_key(struct WorldMap const* m)
{
    return CacheProvider_WorldMapGeographyKey(m->coming.area, m->coming.x, m->coming.y);
}

struct ToriRS_Task*
WorldMap_LoadTiles(struct WorldMap* m)
{
    struct ToriRS_WorldMapRegionSource sources[SOURCES_MOST];
    int const count =
        RS_WorldMapRender_RegionSources(m->area, m->coming.x, m->coming.y, sources, SOURCES_MOST);

    return CreateTask_WorldMapGeographyLoad(m->provider, tiles_key(m), sources, count);
}

static bool
is_to_load(
    struct WorldMap* m,
    struct AssetKey key,
    struct ToriRS_Task** load)
{
    struct SquareDrawing* const d = &m->drawing;
    int const kind = key.kind * ASSET_CONFIG_SCRIPTS_END + key.variant;

    if( d->asked_kind == kind && d->asked_id == key.id )
        return false;
    *load = AssetCache_LoadTask(m->provider, key, NULL);
    if( !*load )
        return false;
    d->asked_kind = kind;
    d->asked_id = key.id;
    return true;
}

/* First come the underlays, then the overlays of each plane, each of them with its texture, which
 * says its colour. */
bool
WorldMap_NextFloor(
    struct WorldMap* m,
    struct ToriRS_Task** load)
{
    struct SquareDrawing* const d = &m->drawing;
    struct ToriRS_Flotype const* overlay;
    int known = -1;

    assert(load);
    d->of = CacheProvider_WorldMapGeographyGet(m->provider, tiles_key(m));
    for( ; d->of &&
           d->floor < SQUARE_TILES * SQUARE_TILES * (1 + (d->of->planes > 0 ? d->of->planes : 1));
         d->floor++ )
    {
        int const plane = d->floor / (SQUARE_TILES * SQUARE_TILES) - 1;
        int const index = d->floor % (SQUARE_TILES * SQUARE_TILES);
        int const id = (plane < 0 ? d->of->underlay[index] : d->of->overlay[plane][index]) - 1;

        known = index ? known : -1;
        if( id < 0 || id == known )
            continue;
        if( is_to_load(
                m,
                AssetKey_Make(
                    ASSET_KIND_CONFIG,
                    id,
                    plane < 0 ? ASSET_CONFIG_UNDERLAY : ASSET_CONFIG_FLOTYPE),
                load) )
            return true;
        overlay = plane < 0 ? NULL : CacheProvider_FlotypeGet(m->provider, id);
        if( overlay && overlay->texture >= 0 &&
            is_to_load(m, AssetKey_Make(ASSET_KIND_TEXTURE, overlay->texture, 0), load) )
            return true;
        known = id;
    }
    if( d->of )
        Square_Begin(d);
    return false;
}

int
WorldMap_NextLoc(
    struct WorldMap const* m,
    int* at)
{
    assert(m);
    return m->drawing.of ? Square_NextLoc(&m->drawing, at) : -1;
}

bool
WorldMap_DrawPiece(
    struct WorldMap* m,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    assert(m);
    return m->drawing.of && Square_DrawPiece(&m->drawing, drawings, drawing_count);
}

uint32_t*
WorldMap_TakeSquare(
    struct WorldMap* m,
    int* side)
{
    uint32_t* const pixels = m->drawing.pixels;

    assert(side);
    *side = m->drawing.scale * SQUARE_TILES;
    m->drawing.pixels = NULL;
    if( m->drawing.of )
        CacheProvider_WorldMapGeographyRelease(
            m->provider, tiles_key(m)); /* a quarter of a megabyte */
    m->drawing.of = NULL;
    m->coming.marks = m->drawing.marks;
    m->coming.mark_count = m->drawing.mark_count;
    m->drawing.marks = NULL;
    return pixels;
}

void
WorldMap_SetSquare(
    struct WorldMap* m,
    int sprite)
{
    assert(m);
    m->coming.sprite = sprite;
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
    for( int i = 0; m->area && m->area->id == m->coming.area && i < m->visits->count; i++ )
        if( m->visits->items[i].region_x == m->coming.x &&
            m->visits->items[i].region_y == m->coming.y )
            m->shown[i] = m->square_count - 1;
}
