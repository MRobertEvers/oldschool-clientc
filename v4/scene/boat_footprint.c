/*
 * What a boat that lies flat is drawn as: the patch of water that it covers, in one colour. As v3
 * makes it (wev_flat_outline.c), so that the two draw the same: every face is laid on a grid of
 * cells, and the cells that it touches are joined to rectangles.
 */
#include "mem/torirs_mem.h"
#include "scene/scene_internal.h"
#include "toridraw_alloc.h"
#include "toridraw_math.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"

#include <assert.h>
#include <limits.h>
#include <string.h>

enum
{
    CELL_SIZE = 16, /* an eighth of a tile */
    /* Twice the area of a face that is seen from its edge, and leaves nothing. */
    MIN_DOUBLE_AREA = CELL_SIZE * CELL_SIZE / 2
};

struct FaceTriangle
{
    int64_t x[3];
    int64_t z[3];
    int lowest_y; /* the lowest of its corners: down is more */
};

struct FaceWalk
{
    struct Scene const* scene;
    SceneId const* instances;
    int count;
    int at;
    int face;
};

/* The next face that can be seen, where it stands. */
static bool
next_visible_face(
    struct FaceWalk* f,
    struct FaceTriangle* out)
{
    for( ; f->at < f->count; f->at++, f->face = 0 )
    {
        struct SceneSlot const* const thing = SceneSlot_GetById(f->scene, f->instances[f->at]);
        struct ToriDraw_Position const* const place = &thing->u.instance.place;
        int const turn_cos = ToriDraw_Cos(place->yaw & 0x7ff);
        int const turn_sin = ToriDraw_Sin(place->yaw & 0x7ff);
        struct ToriDraw_Model const* m;

        assert(thing->use == SLOT_INSTANCE);
        if( thing->u.instance.model.kind == TORIDRAWMK_NONE )
            continue;
        m = ToriDraw_ModelRead(thing->u.instance.model);
        while( f->face < m->face_count && m->face_colors_c &&
               m->face_colors_c[f->face] == TORIDRAWHSL16_HIDDEN )
            f->face++;
        if( f->face >= m->face_count )
            continue;
        out->lowest_y = INT_MIN;
        for( int i = 0; i < 3; i++ )
        {
            int const v = i == 0   ? m->face_indices_a[f->face]
                          : i == 1 ? m->face_indices_b[f->face]
                                   : m->face_indices_c[f->face];
            int const x = m->vertices_x[v];
            int const z = m->vertices_z[v];
            int const y = m->vertices_y[v] + place->y;

            out->x[i] = ((x * turn_cos + z * turn_sin) >> 16) + place->x;
            out->z[i] = ((z * turn_cos - x * turn_sin) >> 16) + place->z;
            out->lowest_y = y > out->lowest_y ? y : out->lowest_y;
        }
        f->face++;
        return true;
    }
    return false;
}

/* It does, unless one of its edges has all of the cell on its outer side. */
static bool
touches_cell(
    struct FaceTriangle const* t,
    int64_t x,
    int64_t z)
{
    for( int i = 0; i < 3; i++ )
    {
        int const next = (i + 1) % 3;
        int const other = (i + 2) % 3;
        int64_t const along_x = t->x[next] - t->x[i];
        int64_t const along_z = t->z[next] - t->z[i];
        bool const left = along_x * (t->z[other] - t->z[i]) - along_z * (t->x[other] - t->x[i]) > 0;
        bool any = false;

        for( int corner = 0; corner < 4; corner++ )
        {
            int64_t const side = along_x * (z + corner / 2 * CELL_SIZE - t->z[i]) -
                                 along_z * (x + corner % 2 * CELL_SIZE - t->x[i]);

            any |= left ? side >= 0 : side <= 0;
        }
        if( !any )
            return false;
    }
    return true;
}

struct CellGrid
{
    uint8_t* cells;
    int x; /* its corner */
    int z;
    int width;
    int height;
    int lowest_y;
};

static int64_t
min_of_three(int64_t const v[3])
{
    return v[0] < v[1] ? (v[0] < v[2] ? v[0] : v[2]) : (v[1] < v[2] ? v[1] : v[2]);
}

static int64_t
max_of_three(int64_t const v[3])
{
    return v[0] > v[1] ? (v[0] > v[2] ? v[0] : v[2]) : (v[1] > v[2] ? v[1] : v[2]);
}

static void
mark_covered_cells(
    struct CellGrid* g,
    struct FaceTriangle const* t)
{
    int64_t const area =
        (t->x[1] - t->x[0]) * (t->z[2] - t->z[0]) - (t->z[1] - t->z[0]) * (t->x[2] - t->x[0]);
    int const first_x = (int)(min_of_three(t->x) - g->x) / CELL_SIZE;
    int const last_x = (int)(max_of_three(t->x) - g->x) / CELL_SIZE;
    int const last_z = (int)(max_of_three(t->z) - g->z) / CELL_SIZE;

    if( area < MIN_DOUBLE_AREA && area > -MIN_DOUBLE_AREA )
        return;
    for( int z = (int)(min_of_three(t->z) - g->z) / CELL_SIZE; z <= last_z; z++ )
        for( int x = first_x; x <= last_x; x++ )
            if( touches_cell(t, g->x + x * CELL_SIZE, g->z + z * CELL_SIZE) )
                g->cells[z * g->width + x] = 1;
}

/* The next rectangle of cells that are filled, as wide as can be; they are taken. */
static bool
take_next_rectangle(
    struct CellGrid* g,
    int out[4])
{
    int const count = g->width * g->height;
    uint8_t const* const first = memchr(g->cells, 1, (size_t)count);
    int const at = first ? (int)(first - g->cells) : 0;
    int const x = at % g->width;
    int const z = at / g->width;
    int width = 0;
    int height = 0;

    if( !first )
        return false;
    while( x + width < g->width && first[width] )
        width++;
    for( bool whole = true; whole; )
    {
        memset(g->cells + (z + height) * g->width + x, 0, (size_t)width);
        height++;
        whole = z + height < g->height;
        for( int i = 0; whole && i < width; i++ )
            whole = g->cells[(z + height) * g->width + x + i];
    }
    out[0] = x * CELL_SIZE;
    out[1] = z * CELL_SIZE;
    out[2] = (x + width) * CELL_SIZE;
    out[3] = (z + height) * CELL_SIZE;
    return true;
}

/* ToriDraw frees them. */
static void*
new_model_array(
    int count,
    size_t size)
{
    void* const made = TORIDRAW_CALLOC((size_t)count, size);

    assert(made);
    return made;
}

static struct ToriDraw_Model*
new_rectangles_model(
    int const (*rectangles)[4],
    int count,
    int middle_x,
    int middle_z,
    int colour)
{
    struct ToriDraw_Model* const m = ToriDraw_ModelNew(count * 4, count * 2, 0);

    assert(m);
    assert(count * 4 <= INT16_MAX);
    m->vertices_x = new_model_array(count * 4, sizeof(*m->vertices_x));
    m->vertices_y = new_model_array(count * 4, sizeof(*m->vertices_y));
    m->vertices_z = new_model_array(count * 4, sizeof(*m->vertices_z));
    m->face_indices_a = new_model_array(count * 2, sizeof(*m->face_indices_a));
    m->face_indices_b = new_model_array(count * 2, sizeof(*m->face_indices_b));
    m->face_indices_c = new_model_array(count * 2, sizeof(*m->face_indices_c));
    m->face_colors_a = new_model_array(count * 2, sizeof(*m->face_colors_a));
    m->face_colors_b = new_model_array(count * 2, sizeof(*m->face_colors_b));
    m->face_colors_c = new_model_array(count * 2, sizeof(*m->face_colors_c));
    for( int i = 0; i < count * 4; i++ )
    {
        int const corner = i % 4;

        m->vertices_x[i] =
            (vertexint_t)(rectangles[i / 4][corner == 1 || corner == 2 ? 2 : 0] - middle_x);
        m->vertices_z[i] = (vertexint_t)(rectangles[i / 4][corner >= 2 ? 3 : 1] - middle_z);
    }
    for( int i = 0; i < count * 2; i++ )
    {
        m->face_indices_a[i] = (faceint_t)(i / 2 * 4);
        m->face_indices_b[i] = (faceint_t)(i / 2 * 4 + 1 + i % 2);
        m->face_indices_c[i] = (faceint_t)(i / 2 * 4 + 2 + i % 2);
        m->face_colors_a[i] = (hsl16_t)colour;
        m->face_colors_b[i] = (hsl16_t)colour;
        m->face_colors_c[i] = TORIDRAWHSL16_FLAT;
    }
    ToriDraw_ModelSetBoundsCylinder(m);
    return m;
}

SceneId
Scene_AddFootprint(
    struct Scene* s,
    SceneId group,
    SceneId const* things,
    int count,
    int colour)
{
    struct FaceWalk faces = { .scene = s, .instances = things, .count = count };
    struct FaceTriangle t;
    struct CellGrid grid = { .x = INT_MAX, .z = INT_MAX, .lowest_y = INT_MIN };
    int last_x = INT_MIN;
    int last_z = INT_MIN;
    int (*rectangles)[4] = NULL;
    int found = 0;
    struct ToriDraw_Position place;
    struct ToriDraw_ModelHandle model;

    assert(s);
    while( next_visible_face(&faces, &t) )
    {
        grid.x = min_of_three(t.x) < grid.x ? (int)min_of_three(t.x) : grid.x;
        grid.z = min_of_three(t.z) < grid.z ? (int)min_of_three(t.z) : grid.z;
        last_x = max_of_three(t.x) > last_x ? (int)max_of_three(t.x) : last_x;
        last_z = max_of_three(t.z) > last_z ? (int)max_of_three(t.z) : last_z;
        grid.lowest_y = t.lowest_y > grid.lowest_y ? t.lowest_y : grid.lowest_y;
    }
    if( grid.lowest_y == INT_MIN )
        return 0;
    grid.x &= ~(CELL_SIZE - 1);
    grid.z &= ~(CELL_SIZE - 1);
    grid.width = (last_x - grid.x) / CELL_SIZE + 1;
    grid.height = (last_z - grid.z) / CELL_SIZE + 1;
    grid.cells = ToriMem_Calloc(ToriMem_Scene(), (size_t)(grid.width * grid.height), 1);
    assert(grid.cells);
    faces.at = 0;
    faces.face = 0;
    while( next_visible_face(&faces, &t) )
        mark_covered_cells(&grid, &t);
    for( int cap = 0;; found++ )
    {
        if( found == cap )
        {
            cap = cap ? cap * 2 : 64;
            rectangles =
                ToriMem_Realloc(ToriMem_Scene(), rectangles, (size_t)cap * sizeof(*rectangles));
            assert(rectangles);
        }
        if( !take_next_rectangle(&grid, rectangles[found]) )
            break;
    }
    ToriMem_Free(ToriMem_Scene(), grid.cells);
    place = (struct ToriDraw_Position){ .x = grid.x + grid.width * CELL_SIZE / 2,
                                        .y = grid.lowest_y,
                                        .z = grid.z + grid.height * CELL_SIZE / 2 };
    if( found > 0 )
        model = ToriDraw_ModelHandleOwned(new_rectangles_model(
            (int const(*)[4])rectangles,
            found,
            grid.width * CELL_SIZE / 2,
            grid.height * CELL_SIZE / 2,
            colour));
    ToriMem_Free(ToriMem_Scene(), rectangles);
    return found > 0 ? Scene_AddToGroup(s, group, model, &place) : 0;
}
