#include "editor/editor_collision_draw.h"

#include "editor/editor_collision_view.h"
#include "editor/editor_view_state.h"
#include "world/map/collision_map.h"

#include <assert.h>
#include <string.h>

uint8_t
EditorCollDraw_TileClass(
    uint32_t cell,
    uint32_t layers)
{
    uint32_t const settings = (cell & EDITOR_COLL_CELL_SETTINGS) >> EDITOR_COLL_CELL_SETTINGS_SHIFT;

    /* Projectile before walk: a loc that blocks projectiles blocks walking
     * too (world_collision only sets LOC_PROJ_BLOCKER with LOC), so the
     * stronger class says more about the same tile. */
    if( (layers & EDITOR_VIEW_STATE_LAYER_COLL_PROJ_LOCS) && (cell & EDITOR_COLL_CELL_PROJ_LOC) )
        return EDITOR_COLL_DRAW_FILL_PROJ_LOC;
    if( (layers & EDITOR_VIEW_STATE_LAYER_COLL_SIGHT) && (cell & EDITOR_COLL_CELL_SIGHT) == EDITOR_COLL_CELL_SIGHT )
        return EDITOR_COLL_DRAW_FILL_SIGHT;
    if( (layers & EDITOR_VIEW_STATE_LAYER_COLL_WALK_LOCS) && (cell & EDITOR_COLL_CELL_WALK_LOC) )
        return EDITOR_COLL_DRAW_FILL_WALK_LOC;
    if( (layers & EDITOR_VIEW_STATE_LAYER_COLL_WALK_FLOOR) && (cell & EDITOR_COLL_CELL_WALK_FLOOR) )
        return EDITOR_COLL_DRAW_FILL_FLOOR;
    if( (layers & EDITOR_VIEW_STATE_LAYER_COLL_TILE_FLAGS) && settings )
        return (uint8_t)(EDITOR_COLL_DRAW_FILL_SETTINGS + settings);
    return EDITOR_COLL_DRAW_FILL_NONE;
}

int
EditorCollDraw_FillBlocks(uint8_t cls)
{
    return cls != EDITOR_COLL_DRAW_FILL_NONE && cls < EDITOR_COLL_DRAW_FILL_SETTINGS;
}

/* ---- helpers over the input --------------------------------------------- */

static int
cd_drawn(
    const struct EditorCollDrawIn* in,
    int x,
    int z)
{
    if( x < 0 || z < 0 || x >= in->w || z >= in->h )
        return 0;
    return !in->drawn || in->drawn[x * in->h + z];
}

static uint32_t
cd_cell(
    const struct EditorCollDrawIn* in,
    int x,
    int z)
{
    return cd_drawn(in, x, z) ? in->cells[x * in->h + z] : 0;
}

static int32_t
cd_height(
    const struct EditorCollDrawIn* in,
    int cx,
    int cz)
{
    return in->heights ? in->heights[cx * (in->h + 1) + cz] : 0;
}

static uint8_t
cd_tile_cls(
    const struct EditorCollDrawIn* in,
    const struct EditorCollDrawOut* out,
    int x,
    int z)
{
    if( x < 0 || z < 0 || x >= in->w || z >= in->h )
        return 0;
    return out->tile_cls[x * in->h + z];
}

/** Which line class an edge gets from the bits each side carries (`lo` the
 *  south / west tile's bit for this edge, `hi` the other's), and its side. */
static uint8_t
cd_edge_class(
    uint32_t layers,
    int walk_lo,
    int walk_hi,
    int proj_lo,
    int proj_hi,
    int8_t* out_side)
{
    int lo;
    int hi;
    uint8_t cls;

    if( (layers & (EDITOR_VIEW_STATE_LAYER_COLL_PROJ_WALLS | EDITOR_VIEW_STATE_LAYER_COLL_SIGHT))
        && (proj_lo || proj_hi) )
    {
        cls = (layers & EDITOR_VIEW_STATE_LAYER_COLL_PROJ_WALLS) ? EDITOR_COLL_DRAW_LINE_PROJ
                                                                  : EDITOR_COLL_DRAW_LINE_SIGHT;
        lo = proj_lo;
        hi = proj_hi;
    }
    else if( (layers & EDITOR_VIEW_STATE_LAYER_COLL_WALK_WALLS) && (walk_lo || walk_hi) )
    {
        cls = EDITOR_COLL_DRAW_LINE_WALK;
        lo = walk_lo;
        hi = walk_hi;
    }
    else
        return EDITOR_COLL_DRAW_LINE_NONE;
    *out_side = (int8_t)(lo && hi ? 0 : lo ? -1 : 1);
    return cls;
}

/** 1 when every corner of the rectangle of tiles [x, x + rw) x [z, z + rh)
 *  lies on the plane through its south-west, south-east and north-west
 *  corners, within the tolerance. Exact integer arithmetic: the plane's
 *  gradients are fractions. */
static int
cd_rect_planar(
    const struct EditorCollDrawIn* in,
    int x,
    int z,
    int rw,
    int rh)
{
    int64_t const h0 = cd_height(in, x, z);
    int64_t const dx = cd_height(in, x + rw, z) - h0;
    int64_t const dz = cd_height(in, x, z + rh) - h0;
    int64_t const den = (int64_t)rw * rh;
    int64_t const tol = (int64_t)in->plane_tolerance * den;

    for( int cx = x; cx <= x + rw; cx++ )
        for( int cz = z; cz <= z + rh; cz++ )
        {
            int64_t const off = (cd_height(in, cx, cz) - h0) * den - (cx - x) * dx * rh - (cz - z) * dz * rw;
            if( off > tol || off < -tol )
                return 0;
        }
    return 1;
}

/** 1 when the corners of a run of `n` unit edges from corner (cx, cz), along
 *  x or along z, lie on the straight line between its ends, within the
 *  tolerance. */
static int
cd_run_straight(
    const struct EditorCollDrawIn* in,
    int along_x,
    int cx,
    int cz,
    int n)
{
    int64_t const h0 = cd_height(in, cx, cz);
    int64_t const dn = cd_height(in, along_x ? cx + n : cx, along_x ? cz : cz + n) - h0;
    int64_t const tol = (int64_t)in->plane_tolerance * n;

    for( int k = 1; k < n; k++ )
    {
        int64_t const off = (cd_height(in, along_x ? cx + k : cx, along_x ? cz : cz + k) - h0) * n - k * dn;
        if( off > tol || off < -tol )
            return 0;
    }
    return 1;
}

/* ---- fills ---------------------------------------------------------------- */

static void
cd_fills(
    const struct EditorCollDrawIn* in,
    struct EditorCollDrawOut* out)
{
    static uint8_t used[EDITOR_COLL_DRAW_MAX * EDITOR_COLL_DRAW_MAX];
    int const w = in->w;
    int const h = in->h;

    memset(used, 0, sizeof(used));
    for( int z = 0; z < h; z++ )
    {
        for( int x = 0; x < w; x++ )
        {
            uint8_t const c = out->tile_cls[x * h + z];
            int rw = 1;
            int rh = 1;
            struct EditorCollDrawFillRect* r;

            if( c == EDITOR_COLL_DRAW_FILL_NONE || used[x * h + z] )
                continue;
            /* A twisted tile (its fourth corner off the plane of the other
             * three) is its own quad: nothing merges with it. */
            if( cd_rect_planar(in, x, z, 1, 1) )
            {
                while( x + rw < w && rw < EDITOR_COLL_DRAW_FILL_MERGE && out->tile_cls[(x + rw) * h + z] == c
                       && !used[(x + rw) * h + z] && cd_rect_planar(in, x, z, rw + 1, 1) )
                    rw++;
                for( ; z + rh < h && rh < EDITOR_COLL_DRAW_FILL_MERGE; rh++ )
                {
                    int same = 1;
                    for( int i = 0; i < rw && same; i++ )
                        same = out->tile_cls[(x + i) * h + z + rh] == c && !used[(x + i) * h + z + rh];
                    if( !same || !cd_rect_planar(in, x, z, rw, rh + 1) )
                        break;
                }
            }
            for( int i = 0; i < rw; i++ )
                for( int j = 0; j < rh; j++ )
                    used[(x + i) * h + z + j] = 1;
            assert(out->fill_count < (int)(sizeof(out->fills) / sizeof(out->fills[0])));
            r = &out->fills[out->fill_count++];
            r->x0 = (int16_t)x;
            r->z0 = (int16_t)z;
            r->x1 = (int16_t)(x + rw);
            r->z1 = (int16_t)(z + rh);
            r->cls = c;
        }
    }
}

/* ---- edges ---------------------------------------------------------------- */

/** 1 when any unit edge has (cx, cz) as an end. */
static int
cd_corner_touched(
    const struct EditorCollDrawIn* in,
    const struct EditorCollDrawOut* out,
    int cx,
    int cz)
{
    int const w = in->w;
    int const h = in->h;

    /* Along x at row cz: unit edges x = cx - 1 and x = cx. */
    if( cx - 1 >= 0 && out->hx_cls[(cx - 1) * (h + 1) + cz] )
        return 1;
    if( cx < w && out->hx_cls[cx * (h + 1) + cz] )
        return 1;
    /* Along z at column cx: unit edges z = cz - 1 and z = cz. */
    if( cz - 1 >= 0 && out->vz_cls[cx * h + cz - 1] )
        return 1;
    if( cz < h && out->vz_cls[cx * h + cz] )
        return 1;
    return 0;
}

/** 1 when an edge PERPENDICULAR to a run along x (`along_x`) or z touches
 *  corner (cx, cz): the run must break there so the two only share it. */
static int
cd_corner_crossed(
    const struct EditorCollDrawIn* in,
    const struct EditorCollDrawOut* out,
    int cx,
    int cz,
    int along_x)
{
    int const w = in->w;
    int const h = in->h;

    if( along_x )
        return (cz - 1 >= 0 && out->vz_cls[cx * h + cz - 1]) || (cz < h && out->vz_cls[cx * h + cz]);
    return (cx - 1 >= 0 && out->hx_cls[(cx - 1) * (h + 1) + cz]) || (cx < w && out->hx_cls[cx * (h + 1) + cz]);
}

static void
cd_push_edge(
    struct EditorCollDrawOut* out,
    int x0,
    int z0,
    int x1,
    int z1,
    uint8_t cls,
    int8_t side)
{
    struct EditorCollDrawEdge* e;

    assert(out->edge_count < (int)(sizeof(out->edges) / sizeof(out->edges[0])));
    e = &out->edges[out->edge_count++];
    e->x0 = (int16_t)x0;
    e->z0 = (int16_t)z0;
    e->x1 = (int16_t)x1;
    e->z1 = (int16_t)z1;
    e->cls = cls;
    e->side = side;
}

static void
cd_edges(
    const struct EditorCollDrawIn* in,
    struct EditorCollDrawOut* out)
{
    int const w = in->w;
    int const h = in->h;
    int const ps = EDITOR_COLL_CELL_PROJ_WALLS_SHIFT;

    memset(out->hx_cls, 0, sizeof(out->hx_cls));
    memset(out->hx_side, 0, sizeof(out->hx_side));
    memset(out->vz_cls, 0, sizeof(out->vz_cls));
    memset(out->vz_side, 0, sizeof(out->vz_side));

    /* Unit edges along x: corner row cz, between (x, cz - 1) below and
     * (x, cz) above. Each edge is decided once, from both tiles. */
    for( int x = 0; x < w; x++ )
    {
        for( int cz = 0; cz <= h; cz++ )
        {
            uint32_t const lo = cd_cell(in, x, cz - 1);
            uint32_t const hi = cd_cell(in, x, cz);
            int8_t side = 0;
            uint8_t cls = cd_edge_class(in->layers, (lo & COLL_FLAG_WALL_NORTH) != 0, (hi & COLL_FLAG_WALL_SOUTH) != 0,
                ((lo >> ps) & COLL_FLAG_WALL_NORTH) != 0, ((hi >> ps) & COLL_FLAG_WALL_SOUTH) != 0, &side);
            if( cls && EditorCollDraw_FillBlocks(cd_tile_cls(in, out, x, cz - 1))
                && EditorCollDraw_FillBlocks(cd_tile_cls(in, out, x, cz)) )
                cls = 0;
            out->hx_cls[x * (h + 1) + cz] = cls;
            out->hx_side[x * (h + 1) + cz] = (uint8_t)(side + 1);
        }
    }
    /* Along z: corner column cx, between (cx - 1, z) west and (cx, z) east. */
    for( int cx = 0; cx <= w; cx++ )
    {
        for( int z = 0; z < h; z++ )
        {
            uint32_t const lo = cd_cell(in, cx - 1, z);
            uint32_t const hi = cd_cell(in, cx, z);
            int8_t side = 0;
            uint8_t cls = cd_edge_class(in->layers, (lo & COLL_FLAG_WALL_EAST) != 0, (hi & COLL_FLAG_WALL_WEST) != 0,
                ((lo >> ps) & COLL_FLAG_WALL_EAST) != 0, ((hi >> ps) & COLL_FLAG_WALL_WEST) != 0, &side);
            if( cls && EditorCollDraw_FillBlocks(cd_tile_cls(in, out, cx - 1, z))
                && EditorCollDraw_FillBlocks(cd_tile_cls(in, out, cx, z)) )
                cls = 0;
            out->vz_cls[cx * h + z] = cls;
            out->vz_side[cx * h + z] = (uint8_t)(side + 1);
        }
    }

    /* Runs along x: same class and side, the ground straight along them,
     * broken where a perpendicular edge touches a corner. */
    for( int cz = 0; cz <= h; cz++ )
    {
        int x = 0;
        while( x < w )
        {
            uint8_t const c = out->hx_cls[x * (h + 1) + cz];
            uint8_t const s = out->hx_side[x * (h + 1) + cz];
            int n = 1;
            if( !c )
            {
                x++;
                continue;
            }
            while( x + n < w && n < EDITOR_COLL_DRAW_FILL_MERGE && out->hx_cls[(x + n) * (h + 1) + cz] == c
                   && out->hx_side[(x + n) * (h + 1) + cz] == s && !cd_corner_crossed(in, out, x + n, cz, 1)
                   && cd_run_straight(in, 1, x, cz, n + 1) )
                n++;
            cd_push_edge(out, x, cz, x + n, cz, c, (int8_t)(s - 1));
            x += n;
        }
    }
    for( int cx = 0; cx <= w; cx++ )
    {
        int z = 0;
        while( z < h )
        {
            uint8_t const c = out->vz_cls[cx * h + z];
            uint8_t const s = out->vz_side[cx * h + z];
            int n = 1;
            if( !c )
            {
                z++;
                continue;
            }
            while( z + n < h && n < EDITOR_COLL_DRAW_FILL_MERGE && out->vz_cls[cx * h + z + n] == c
                   && out->vz_side[cx * h + z + n] == s && !cd_corner_crossed(in, out, cx, z + n, 0)
                   && cd_run_straight(in, 0, cx, z, n + 1) )
                n++;
            cd_push_edge(out, cx, z, cx, z + n, c, (int8_t)(s - 1));
            z += n;
        }
    }
}

/* ---- dots ----------------------------------------------------------------- */

static void
cd_dots(
    const struct EditorCollDrawIn* in,
    struct EditorCollDrawOut* out)
{
    static uint8_t corner[(EDITOR_COLL_DRAW_MAX + 1) * (EDITOR_COLL_DRAW_MAX + 1)];
    /* Each corner bit and the corner it names, from the tile's south-west. */
    static const struct
    {
        int bit;
        int dx;
        int dz;
    } k_corners[4] = {
        { COLL_FLAG_WALL_NORTH_WEST, 0, 1 },
        { COLL_FLAG_WALL_NORTH_EAST, 1, 1 },
        { COLL_FLAG_WALL_SOUTH_EAST, 1, 0 },
        { COLL_FLAG_WALL_SOUTH_WEST, 0, 0 },
    };
    int const w = in->w;
    int const h = in->h;
    int const ps = EDITOR_COLL_CELL_PROJ_WALLS_SHIFT;

    memset(corner, 0, sizeof(corner));
    for( int x = 0; x < w; x++ )
    {
        for( int z = 0; z < h; z++ )
        {
            uint32_t const cell = cd_cell(in, x, z);
            for( int k = 0; k < 4; k++ )
            {
                int8_t side;
                uint8_t const cls = cd_edge_class(
                    in->layers, (cell & (uint32_t)k_corners[k].bit) != 0, 0, ((cell >> ps) & (uint32_t)k_corners[k].bit) != 0, 0, &side);
                uint8_t* slot = &corner[(x + k_corners[k].dx) * (h + 1) + z + k_corners[k].dz];
                /* Several tiles name one corner (a pillar sets it on both
                 * diagonal neighbours): the strongest class, once. */
                if( cls > *slot )
                    *slot = cls;
            }
        }
    }
    for( int cx = 0; cx <= w; cx++ )
    {
        for( int cz = 0; cz <= h; cz++ )
        {
            uint8_t const cls = corner[cx * (h + 1) + cz];
            struct EditorCollDrawDot* d;
            if( !cls || cd_corner_touched(in, out, cx, cz) )
                continue;
            if( EditorCollDraw_FillBlocks(cd_tile_cls(in, out, cx - 1, cz - 1))
                || EditorCollDraw_FillBlocks(cd_tile_cls(in, out, cx, cz - 1))
                || EditorCollDraw_FillBlocks(cd_tile_cls(in, out, cx - 1, cz))
                || EditorCollDraw_FillBlocks(cd_tile_cls(in, out, cx, cz)) )
                continue;
            assert(out->dot_count < (int)(sizeof(out->dots) / sizeof(out->dots[0])));
            d = &out->dots[out->dot_count++];
            d->x = (int16_t)cx;
            d->z = (int16_t)cz;
            d->cls = cls;
        }
    }
}

void
EditorCollDraw_Build(
    const struct EditorCollDrawIn* in,
    struct EditorCollDrawOut* out)
{
    assert(in);
    assert(out);
    assert(in->cells);
    assert(in->w >= 1);
    assert(in->w <= EDITOR_COLL_DRAW_MAX);
    assert(in->h >= 1);
    assert(in->h <= EDITOR_COLL_DRAW_MAX);

    out->fill_count = 0;
    out->edge_count = 0;
    out->dot_count = 0;
    for( int x = 0; x < in->w; x++ )
        for( int z = 0; z < in->h; z++ )
            out->tile_cls[x * in->h + z] = cd_drawn(in, x, z) ? EditorCollDraw_TileClass(cd_cell(in, x, z), in->layers)
                                                              : EDITOR_COLL_DRAW_FILL_NONE;
    cd_fills(in, out);
    cd_edges(in, out);
    cd_dots(in, out);
}
