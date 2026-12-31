#include "platform/platform_renderer_soft3d_check.h"

#include "mem/torirs_mem.h"
#include "platform/platform_renderer_soft3d.h"
#include "render/torirs_render.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* ---- A mesh being made --------------------------------------------------- *
 *
 * The game's units: 128 to a tile, y up is negative, colours HSL16. Every shape is
 * convex and turns its faces away from a point inside it, so no caller has to think
 * about winding.
 */

#define MESH_VERTICES_MAX 1024
#define MESH_FACES_MAX 1024
#define TILE 128
#define TAU 6.2831853f

struct CheckVec
{
    float x, y, z;
};

struct CheckMesh
{
    struct CheckVec vertices[MESH_VERTICES_MAX];
    int vertex_count;
    struct
    {
        int corner[3];
        int light[3];
        int texture;
        int hue;
        uint8_t alpha;
        uint8_t priority;
        bool flat;
    } faces[MESH_FACES_MAX];
    int face_count;
    /* What the faces added next carry. */
    struct CheckVec inside;
    int texture;
    int hue;
    int light;
    uint8_t alpha;
    uint8_t priority;
    bool flat;
};

/* The hue and saturation bits of an HSL16. */
#define HUE(hue, saturation) ((hue) << 3 | (saturation))

enum
{
    TEXTURE_NONE = -1,
    TEXTURE_STONE,
    TEXTURE_PLANKS,
    TEXTURE_COBBLE,
    TEXTURE_LEAVES,
    TEXTURE_COUNT
};
#define TEXTURE_SIZE 128

struct CheckItem
{
    int model;
    int x, y, z;
    int yaw;
};

#define MODELS_MAX 1200
#define ITEMS_MAX 1600

struct Check
{
    struct ToriDraw_Scene* scene;
    struct ToriPlatform_Renderer_Soft3D* soft;
    struct ToriDraw_Model* models[MODELS_MAX];
    int model_count;
    struct CheckItem items[ITEMS_MAX];
    int item_count;
    int* texels[TEXTURE_COUNT];
    uint32_t random;
};

/* Over the village's south edge, looking down the street. */
static struct CheckVec const g_eye = { 40, -760, -900 };
#define EYE_PITCH 230
#define EYE_YAW 40

static uint32_t
check_random(struct Check* check)
{
    check->random ^= check->random << 13;
    check->random ^= check->random >> 17;
    check->random ^= check->random << 5;
    return check->random;
}

static int
check_between(
    struct Check* check,
    int low,
    int high)
{
    return low + (int)(check_random(check) % (uint32_t)(high - low + 1));
}

static struct CheckVec
vec_normal(
    struct CheckVec a,
    struct CheckVec b,
    struct CheckVec c)
{
    struct CheckVec const u = { b.x - a.x, b.y - a.y, b.z - a.z };
    struct CheckVec const v = { c.x - a.x, c.y - a.y, c.z - a.z };
    struct CheckVec n = { u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x };
    float const length = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z) + 1e-3f;

    n.x /= length;
    n.y /= length;
    n.z /= length;
    return n;
}

static void
mesh_begin(struct CheckMesh* mesh)
{
    memset(mesh, 0, sizeof(*mesh));
    mesh->texture = TEXTURE_NONE;
    mesh->light = 70;
}

static void
mesh_look(
    struct CheckMesh* mesh,
    int texture,
    int hue,
    int light,
    bool flat)
{
    mesh->texture = texture;
    mesh->hue = hue;
    mesh->light = light;
    mesh->flat = flat;
}

static int
mesh_vertex(
    struct CheckMesh* mesh,
    float x,
    float y,
    float z)
{
    assert(mesh->vertex_count < MESH_VERTICES_MAX);
    mesh->vertices[mesh->vertex_count] = (struct CheckVec){ x, y, z };
    return mesh->vertex_count++;
}

/* The light a surface facing `n` gets, the sun being up and to the south-west. */
static int
mesh_lit(
    struct CheckMesh const* mesh,
    struct CheckVec n)
{
    float const facing = -(n.x * 0.50f + n.y * 0.62f + n.z * 0.60f);
    /* A textured face stores light alone, 0..127; a solid one a colour's. */
    int const light = mesh->texture != TEXTURE_NONE
                          ? 74 + (int)(36.0f * facing)
                          : (int)((float)mesh->light * (0.70f + 0.46f * facing));

    return light < 2 ? 2 : light > 124 ? 124 : light;
}

static void
mesh_face(
    struct CheckMesh* mesh,
    int a,
    int b,
    int c)
{
    struct CheckVec const* v = mesh->vertices;
    struct CheckVec n = vec_normal(v[a], v[b], v[c]);
    float const out = n.x * (v[a].x - mesh->inside.x) + n.y * (v[a].y - mesh->inside.y) +
                      n.z * (v[a].z - mesh->inside.z);
    int const f = mesh->face_count;

    assert(f < MESH_FACES_MAX);
    if( out < 0 )
    {
        int const swap = b;

        b = c;
        c = swap;
        n = (struct CheckVec){ -n.x, -n.y, -n.z };
    }
    mesh->faces[f].corner[0] = a;
    mesh->faces[f].corner[1] = b;
    mesh->faces[f].corner[2] = c;
    mesh->faces[f].texture = mesh->texture;
    mesh->faces[f].hue = mesh->hue;
    mesh->faces[f].alpha = mesh->alpha;
    mesh->faces[f].priority = mesh->priority;
    mesh->faces[f].flat = mesh->flat;
    for( int k = 0; k < 3; k++ )
    {
        struct CheckVec const p = v[mesh->faces[f].corner[k]];
        struct CheckVec round = { p.x - mesh->inside.x, p.y - mesh->inside.y, p.z - mesh->inside.z };
        float const length = sqrtf(round.x * round.x + round.y * round.y + round.z * round.z) + 1e-3f;

        round.x /= length;
        round.y /= length;
        round.z /= length;
        mesh->faces[f].light[k] = mesh_lit(mesh, mesh->flat ? n : round);
    }
    mesh->face_count++;
}

/* Corners in turn round the edge. */
static void
mesh_quad(
    struct CheckMesh* mesh,
    int a,
    int b,
    int c,
    int d)
{
    mesh_face(mesh, a, b, d);
    mesh_face(mesh, c, d, b);
}

static void
mesh_box(
    struct CheckMesh* mesh,
    struct CheckVec low,
    struct CheckVec high)
{
    static uint8_t const side[6][4] = { { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 },
                                        { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 } };
    int const first = mesh->vertex_count;

    mesh->inside =
        (struct CheckVec){ (low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2 };
    for( int i = 0; i < 8; i++ )
        mesh_vertex(mesh, i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z);
    for( int i = 0; i < 6; i++ )
        mesh_quad(
            mesh, first + side[i][0], first + side[i][1], first + side[i][2], first + side[i][3]);
}

/* A ball of `sides` by `bands`: a limb, a head, a tree's crown, a boulder. */
static void
mesh_ball(
    struct CheckMesh* mesh,
    struct CheckVec centre,
    struct CheckVec radius,
    int sides,
    int bands)
{
    int const top = mesh_vertex(mesh, centre.x, centre.y - radius.y, centre.z);
    int const first = mesh->vertex_count;
    int bottom;

    mesh->inside = centre;
    for( int j = 1; j < bands; j++ )
        for( int i = 0; i < sides; i++ )
        {
            float const round = ((float)i + (float)(j & 1) * 0.5f) * TAU / (float)sides;
            float const tilt = (float)j * (TAU / 2) / (float)bands;

            mesh_vertex(
                mesh, centre.x + radius.x * sinf(tilt) * cosf(round),
                centre.y - radius.y * cosf(tilt), centre.z + radius.z * sinf(tilt) * sinf(round));
        }
    bottom = mesh_vertex(mesh, centre.x, centre.y + radius.y, centre.z);
    for( int i = 0; i < sides; i++ )
    {
        int const next = (i + 1) % sides;
        int const last = first + (bands - 2) * sides;

        mesh_face(mesh, top, first + i, first + next);
        for( int j = 0; j < bands - 2; j++ )
            mesh_quad(
                mesh, first + j * sides + i, first + j * sides + next, first + (j + 1) * sides + next,
                first + (j + 1) * sides + i);
        mesh_face(mesh, bottom, last + i, last + next);
    }
}

/* ---- Models ---------------------------------------------------------------- */

static void*
model_array(
    int count,
    size_t size)
{
    /* The vertex kernels read in eights, past the end. */
    void* const array = ToriMem_Calloc(ToriMem_Render(), (size_t)count + 16, size);

    assert(array);
    return array;
}

/* The mesh as a model of the check's; its number. */
static int
check_model(
    struct Check* check,
    struct CheckMesh const* mesh)
{
    struct ToriDraw_Model* const m = model_array(1, sizeof(*m));
    int const nv = mesh->vertex_count;
    int const nf = mesh->face_count;
    bool textured = false;
    bool translucent = false;
    bool prioritised = false;

    assert(nf > 0);
    assert(check->model_count < MODELS_MAX);
    for( int i = 0; i < nf; i++ )
    {
        textured |= mesh->faces[i].texture != TEXTURE_NONE;
        translucent |= mesh->faces[i].alpha != 0;
        prioritised |= mesh->faces[i].priority != 0;
    }
    m->vertex_count = nv;
    m->face_count = nf;
    m->vertices_x = model_array(nv, sizeof(*m->vertices_x));
    m->vertices_y = model_array(nv, sizeof(*m->vertices_y));
    m->vertices_z = model_array(nv, sizeof(*m->vertices_z));
    m->face_indices_a = model_array(nf, sizeof(*m->face_indices_a));
    m->face_indices_b = model_array(nf, sizeof(*m->face_indices_b));
    m->face_indices_c = model_array(nf, sizeof(*m->face_indices_c));
    m->face_colors_a = model_array(nf, sizeof(*m->face_colors_a));
    m->face_colors_b = model_array(nf, sizeof(*m->face_colors_b));
    m->face_colors_c = model_array(nf, sizeof(*m->face_colors_c));
    if( textured )
    {
        m->face_textures = model_array(nf, sizeof(*m->face_textures));
        /* A frame for every face, its own corners, though a plain face has no use for it. */
        m->textured_face_count = nf;
        m->face_texture_coords = model_array(nf, sizeof(*m->face_texture_coords));
        m->textured_p_coordinate = model_array(nf, sizeof(*m->textured_p_coordinate));
        m->textured_m_coordinate = model_array(nf, sizeof(*m->textured_m_coordinate));
        m->textured_n_coordinate = model_array(nf, sizeof(*m->textured_n_coordinate));
    }
    if( translucent )
        m->face_alphas = model_array(nf, sizeof(*m->face_alphas));
    if( prioritised )
        m->face_priorities = model_array(nf / 2 + 1, sizeof(*m->face_priorities));
    for( int i = 0; i < nv; i++ )
    {
        m->vertices_x[i] = (vertexint_t)lrintf(mesh->vertices[i].x);
        m->vertices_y[i] = (vertexint_t)lrintf(mesh->vertices[i].y);
        m->vertices_z[i] = (vertexint_t)lrintf(mesh->vertices[i].z);
    }
    for( int i = 0; i < nf; i++ )
    {
        int const colour = mesh->faces[i].texture != TEXTURE_NONE ? 0 : mesh->faces[i].hue << 7;

        m->face_indices_a[i] = (faceint_t)mesh->faces[i].corner[0];
        m->face_indices_b[i] = (faceint_t)mesh->faces[i].corner[1];
        m->face_indices_c[i] = (faceint_t)mesh->faces[i].corner[2];
        m->face_colors_a[i] = (hsl16_t)(colour | mesh->faces[i].light[0]);
        m->face_colors_b[i] = (hsl16_t)(colour | mesh->faces[i].light[1]);
        m->face_colors_c[i] = mesh->faces[i].flat ? TORIDRAWHSL16_FLAT
                                                  : (hsl16_t)(colour | mesh->faces[i].light[2]);
        if( textured )
        {
            bool const plain = mesh->faces[i].texture == TEXTURE_NONE;

            m->face_textures[i] = (faceint_t)mesh->faces[i].texture;
            m->face_texture_coords[i] = (faceint_t)(plain ? -1 : i);
            m->textured_p_coordinate[i] = (faceint_t)mesh->faces[i].corner[0];
            m->textured_m_coordinate[i] = (faceint_t)mesh->faces[i].corner[1];
            m->textured_n_coordinate[i] = (faceint_t)mesh->faces[i].corner[2];
        }
        if( translucent )
            m->face_alphas[i] = (alphaint_t)mesh->faces[i].alpha;
        if( prioritised )
            m->face_priorities[i >> 1] |= (uint8_t)(mesh->faces[i].priority << ((i & 1) * 4));
    }
    ToriDraw_ModelSetBoundsCylinder(m);
    check->models[check->model_count] = m;
    return check->model_count++;
}

static void
check_model_free(struct ToriDraw_Model* m)
{
    void* const arrays[] = { m->vertices_x,     m->vertices_y,     m->vertices_z,
                             m->face_indices_a, m->face_indices_b, m->face_indices_c,
                             m->face_colors_a,  m->face_colors_b,  m->face_colors_c,
                             m->face_textures,  m->face_alphas,    m->face_priorities, m->face_texture_coords,
                             m->textured_p_coordinate, m->textured_m_coordinate,
                             m->textured_n_coordinate };

    for( size_t i = 0; i < sizeof(arrays) / sizeof(arrays[0]); i++ )
        ToriMem_Free(ToriMem_Render(), arrays[i]);
    ToriMem_Free(ToriMem_Render(), m);
}

static void
check_place(
    struct Check* check,
    int model,
    int x,
    int y,
    int z,
    int yaw)
{
    assert(check->item_count < ITEMS_MAX);
    check->items[check->item_count++] = (struct CheckItem){ model, x, y, z, yaw & 2047 };
}

/* ---- The village ------------------------------------------------------------ */

static int
ground_height(
    int tile_x,
    int tile_z)
{
    /* Level where the houses are, rolling beyond. */
    int const away = abs(tile_x) > 9 ? abs(tile_x) - 9 : 0;

    return -(away * 14 + (int)(10 * sinf((float)tile_x * 1.3f) * cosf((float)tile_z * 0.9f)));
}

static bool
is_street(
    int tile_x,
    int tile_z)
{
    return abs(tile_x) <= 1 || tile_z == 5 || tile_z == 6;
}

static void
make_ground(
    struct Check* check,
    struct CheckMesh* mesh)
{
    for( int tz = -5; tz < 24; tz++ )
        for( int tx = -15; tx < 15; tx++ )
        {
            int corner[4];

            mesh_begin(mesh);
            if( is_street(tx, tz) )
                mesh_look(mesh, TEXTURE_COBBLE, 0, 0, false);
            else
                mesh_look(mesh, TEXTURE_NONE, HUE(17, 5), 46, false);
            for( int i = 0; i < 4; i++ )
            {
                int const dx = i == 1 || i == 2, dz = i >= 2;

                corner[i] = mesh_vertex(
                    mesh, (float)(dx * TILE), (float)ground_height(tx + dx, tz + dz),
                    (float)(dz * TILE));
            }
            mesh->inside = (struct CheckVec){ TILE / 2, 4000, TILE / 2 };
            mesh_quad(mesh, corner[0], corner[1], corner[2], corner[3]);
            /* The light the terrain has: a patch of its own at every corner. */
            for( int f = 0; f < mesh->face_count && !is_street(tx, tz); f++ )
                for( int k = 0; k < 3; k++ )
                {
                    int const c = mesh->faces[f].corner[k];
                    int const cx = tx + (c == 1 || c == 2), cz = tz + (c >= 2);

                    mesh->faces[f].light[k] = 40 + ((cx * 7 + cz * 13) & 15);
                }
            check_place(check, check_model(check, mesh), tx * TILE, 0, tz * TILE, 0);
        }
}

/* A tile's length of wall along x, standing on z = 0, and a tile of roof. */
static void
make_house_parts(
    struct Check* check,
    struct CheckMesh* mesh,
    int* wall,
    int* window,
    int* roof)
{
    for( int with_window = 0; with_window < 2; with_window++ )
    {
        mesh_begin(mesh);
        mesh_look(mesh, with_window ? TEXTURE_PLANKS : TEXTURE_STONE, 0, 0, true);
        mesh_box(mesh, (struct CheckVec){ -64, -240, -8 }, (struct CheckVec){ 64, 0, 8 });
        mesh_look(mesh, TEXTURE_NONE, HUE(5, 3), 34, true);
        mesh_box(mesh, (struct CheckVec){ -68, -240, -12 }, (struct CheckVec){ -56, 0, 12 });
        mesh_box(mesh, (struct CheckVec){ -64, -250, -12 }, (struct CheckVec){ 64, -232, 12 });
        if( with_window )
        {
            /* Over the wall they are set in, whichever is nearer by its middle. */
            mesh->priority = 1;
            mesh_box(mesh, (struct CheckVec){ -30, -180, -12 }, (struct CheckVec){ 30, -172, 12 });
            mesh_box(mesh, (struct CheckVec){ -30, -96, -14 }, (struct CheckVec){ 30, -88, 14 });
            mesh_look(mesh, TEXTURE_NONE, HUE(36, 3), 80, true);
            mesh_box(mesh, (struct CheckVec){ -26, -172, -10 }, (struct CheckVec){ 26, -96, 10 });
        }
        *(with_window ? window : wall) = check_model(check, mesh);
    }
    mesh_begin(mesh);
    mesh_look(mesh, TEXTURE_PLANKS, 0, 0, true);
    mesh_box(mesh, (struct CheckVec){ -64, -12, -64 }, (struct CheckVec){ 64, 0, 64 });
    /* A slope of one in two along z: the ridge is at the far side. */
    for( int i = 0; i < mesh->vertex_count; i++ )
        mesh->vertices[i].y -= mesh->vertices[i].z * 0.5f;
    *roof = check_model(check, mesh);
}

static void
make_house(
    struct Check* check,
    int wall,
    int window,
    int roof,
    int tile_x,
    int tile_z)
{
    enum
    {
        SIDE = 4
    };
    int const x = tile_x * TILE, z = tile_z * TILE;

    for( int i = 0; i < SIDE; i++ )
    {
        int const along = i * TILE + TILE / 2;
        int const part = i & 1 ? window : wall;

        check_place(check, part, x + along, 0, z, 0);
        check_place(check, part, x + along, 0, z + SIDE * TILE, 0);
        check_place(check, part, x, 0, z + along, 512);
        check_place(check, part, x + SIDE * TILE, 0, z + along, 512);
        for( int j = 0; j < SIDE; j++ )
        {
            bool const far_side = j >= SIDE / 2;
            int const up = far_side ? SIDE - 1 - j : j;

            check_place(
                check, roof, x + along, -272 - up * 64, z + j * TILE + TILE / 2, far_side ? 1024 : 0);
        }
    }
}

static int
make_tree(
    struct Check* check,
    struct CheckMesh* mesh)
{
    int const tall = check_between(check, 200, 300);

    mesh_begin(mesh);
    mesh_look(mesh, TEXTURE_NONE, HUE(5, 3), 30, false);
    mesh_ball(
        mesh, (struct CheckVec){ 0, (float)-tall / 2, 0 },
        (struct CheckVec){ 18, (float)tall / 2, 18 }, 7, 6);
    for( int i = 0; i < 4; i++ )
    {
        float const x = (float)check_between(check, -40, 40), z = (float)check_between(check, -40, 40);
        float const y = (float)(-tall - i * 26 + 20);

        mesh_look(mesh, TEXTURE_NONE, HUE(17 + i % 2, 6), 38 + i * 5, false);
        mesh_ball(
            mesh, (struct CheckVec){ x, y, z }, (struct CheckVec){ 74.0f - (float)i * 9, 46, 70 }, 9, 5);
    }
    /* Sprays of leaves at the edge of the crown: a texture with holes. */
    mesh_look(mesh, TEXTURE_LEAVES, 0, 0, true);
    for( int i = 0; i < 6; i++ )
    {
        float const round = (float)i * TAU / 6;
        float const x = 80 * cosf(round), z = 80 * sinf(round);
        int corner[4];

        for( int k = 0; k < 4; k++ )
        {
            float const side = k == 1 || k == 2 ? 34.0f : -34.0f;

            corner[k] = mesh_vertex(
                mesh, x - side * sinf(round), (float)-tall + (k >= 2 ? 40.0f : -30.0f),
                z + side * cosf(round));
        }
        mesh->inside = (struct CheckVec){ 0, (float)-tall, 0 };
        mesh_quad(mesh, corner[0], corner[1], corner[2], corner[3]);
    }
    return check_model(check, mesh);
}

static int
make_person(
    struct Check* check,
    struct CheckMesh* mesh)
{
    /* Where it is, how big, how round, its priority: a player's parts. */
    static struct
    {
        struct CheckVec at, size;
        int sides, bands, colour, priority;
    } const part[] = {
        { { 0, -176, 0 }, { 13, 17, 14 }, 9, 7, 0, 7 },   { { 0, -188, 4 }, { 15, 13, 15 }, 8, 5, 1, 9 },
        { { 0, -128, 0 }, { 24, 34, 15 }, 10, 7, 2, 3 },  { { 0, -96, 0 }, { 21, 14, 15 }, 9, 5, 3, 4 },
        { { -28, -130, 0 }, { 9, 24, 9 }, 7, 6, 2, 5 },   { { 28, -130, 0 }, { 9, 24, 9 }, 7, 6, 2, 5 },
        { { -31, -96, -6 }, { 7, 18, 8 }, 7, 5, 0, 6 },   { { 31, -96, -6 }, { 7, 18, 8 }, 7, 5, 0, 6 },
        { { -11, -52, 0 }, { 11, 44, 12 }, 8, 7, 3, 2 },  { { 11, -52, 0 }, { 11, 44, 12 }, 8, 7, 3, 2 },
        { { -11, -6, -8 }, { 10, 8, 18 }, 7, 4, 4, 1 },   { { 11, -6, -8 }, { 10, 8, 18 }, 7, 4, 4, 1 },
        { { 34, -110, -26 }, { 3, 52, 6 }, 5, 4, 5, 10 }, { { 0, -120, 17 }, { 26, 46, 5 }, 9, 6, 6, 1 },
    };
    int hue[7] = { HUE(5, 4), HUE(4, 3) };

    for( int i = 2; i < 7; i++ )
        hue[i] = HUE(check_between(check, 0, 63), check_between(check, 1, 6));
    mesh_begin(mesh);
    for( size_t i = 0; i < sizeof(part) / sizeof(part[0]); i++ )
    {
        mesh_look(mesh, TEXTURE_NONE, hue[part[i].colour], part[i].colour ? 58 : 84, false);
        mesh->priority = (uint8_t)part[i].priority;
        mesh_ball(mesh, part[i].at, part[i].size, part[i].sides, part[i].bands);
    }
    return check_model(check, mesh);
}

/* Boxes with corner posts, a barrel, a boulder, and a pool that is seen through. */
static void
make_scenery(
    struct Check* check,
    struct CheckMesh* mesh,
    int out[4])
{
    mesh_begin(mesh);
    mesh_look(mesh, TEXTURE_PLANKS, 0, 0, true);
    mesh_box(mesh, (struct CheckVec){ -36, -68, -36 }, (struct CheckVec){ 36, 0, 36 });
    mesh_look(mesh, TEXTURE_NONE, HUE(6, 4), 44, true);
    for( int i = 0; i < 4; i++ )
    {
        float const x = i & 1 ? 32.0f : -40.0f, z = i & 2 ? 32.0f : -40.0f;

        mesh_box(mesh, (struct CheckVec){ x, -72, z }, (struct CheckVec){ x + 8, 0, z + 8 });
    }
    out[0] = check_model(check, mesh);

    mesh_begin(mesh);
    mesh_look(mesh, TEXTURE_NONE, HUE(5, 4), 46, false);
    mesh_ball(mesh, (struct CheckVec){ 0, -44, 0 }, (struct CheckVec){ 32, 52, 32 }, 11, 7);
    out[1] = check_model(check, mesh);

    mesh_begin(mesh);
    mesh_look(mesh, TEXTURE_NONE, HUE(8, 1), 60, true);
    mesh_ball(mesh, (struct CheckVec){ 0, -18, 0 }, (struct CheckVec){ 44, 38, 36 }, 8, 5);
    out[2] = check_model(check, mesh);

    mesh_begin(mesh);
    mesh_look(mesh, TEXTURE_NONE, HUE(8, 1), 56, true);
    for( int i = 0; i < 4; i++ )
    {
        bool const across = i & 1;
        float const at = i & 2 ? 104.0f : -120.0f;

        mesh_box(
            mesh, (struct CheckVec){ across ? -120 : at, -44, across ? at : -120 },
            (struct CheckVec){ across ? 120 : at + 16, 0, across ? at + 16 : 120 });
    }
    mesh_look(mesh, TEXTURE_NONE, HUE(35, 5), 70, false);
    mesh->alpha = 110;
    mesh_box(mesh, (struct CheckVec){ -106, -32, -106 }, (struct CheckVec){ 106, -4, 106 });
    mesh_ball(mesh, (struct CheckVec){ 0, -70, 0 }, (struct CheckVec){ 22, 60, 22 }, 9, 6);
    out[3] = check_model(check, mesh);
}

static void
make_textures(struct Check* check)
{
    for( int t = 0; t < TEXTURE_COUNT; t++ )
    {
        struct ToriDraw_Texture* const texture =
            TORIDRAW_CALLOC(1, sizeof(*texture));
        int* const texels =
            ToriMem_Calloc(ToriMem_Render(), TEXTURE_SIZE * TEXTURE_SIZE, sizeof(*texels));

        assert(texture);
        assert(texels);
        for( int v = 0; v < TEXTURE_SIZE; v++ )
            for( int u = 0; u < TEXTURE_SIZE; u++ )
            {
                int const grain = (int)(check_random(check) & 15);
                int const row = v / 32;
                int const joint = t == TEXTURE_PLANKS ? v % 32 < 2 : v % 32 < 3 || (u + row * 32) % 64 < 3;
                int const light = (joint ? 60 : 130 + (row * 37 + (u + row * 32) / 64 * 23) % 30) + grain;
                int red = light, green = light, blue = light;

                if( t == TEXTURE_PLANKS )
                {
                    green = light * 3 / 4;
                    blue = light / 2;
                }
                if( t == TEXTURE_LEAVES )
                {
                    red = light / 3;
                    blue = light / 4;
                }
                texels[v * TEXTURE_SIZE + u] = red << 16 | green << 8 | blue;
                /* Black is a hole. */
                if( t == TEXTURE_LEAVES && ((u / 12 + v / 12) & 1) )
                    texels[v * TEXTURE_SIZE + u] = 0;
            }
        texture->texels = texels;
        texture->borrowed_texels = true;
        texture->width = TEXTURE_SIZE;
        texture->height = TEXTURE_SIZE;
        texture->opaque = t != TEXTURE_LEAVES;
        check->texels[t] = texels;
        /* The scene owns the header from here. */
        ToriDraw_SceneSetTexture(check->scene, t, texture);
    }
}

/* Far to near, the painter's order, with what lies on the ground after the ground. */
static int
item_order(
    void const* left,
    void const* right)
{
    struct CheckItem const* const a = left;
    struct CheckItem const* const b = right;
    float const ax = (float)a->x - g_eye.x, az = (float)a->z - g_eye.z;
    float const bx = (float)b->x - g_eye.x, bz = (float)b->z - g_eye.z;
    float const far_a = ax * ax + az * az, far_b = bx * bx + bz * bz;

    return far_a > far_b ? -1 : far_a < far_b ? 1 : a->model - b->model;
}

static struct Check*
check_new(void)
{
    static int const house[][2] = { { -7, 0 }, { 3, 0 }, { -8, 8 }, { 3, 8 }, { -7, 15 }, { 4, 15 } };
    struct Check* const check = ToriMem_Calloc(ToriMem_Render(), 1, sizeof(*check));
    struct CheckMesh* const mesh = ToriMem_Calloc(ToriMem_Render(), 1, sizeof(*mesh));
    int wall, window, roof, ground;
    int trees[4], people[6], scenery[4];

    assert(check);
    assert(mesh);
    check->random = 0x2545F491u;
    ToriDraw_Init();
    /* The scene the client makes (app.c), at the tier that holds these models. */
    check->scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(check->scene);
    check->soft = ToriPlatform_Renderer_Soft3D_New();
    make_textures(check);

    make_ground(check, mesh);
    ground = check->item_count;
    make_house_parts(check, mesh, &wall, &window, &roof);
    for( size_t i = 0; i < sizeof(house) / sizeof(house[0]); i++ )
        make_house(check, wall, window, roof, house[i][0], house[i][1]);
    for( int i = 0; i < 4; i++ )
        trees[i] = make_tree(check, mesh);
    for( int i = 0; i < 6; i++ )
        people[i] = make_person(check, mesh);
    make_scenery(check, mesh, scenery);
    for( int i = 0; i < 44; i++ )
    {
        /* Down both sides, and across the end of the street. */
        int const side = i & 1 ? 1 : -1;
        int const tx = i < 36 ? side * check_between(check, 9, 14) : check_between(check, -9, 9);
        int const tz = i < 36 ? i * 23 / 36 : 21 + i % 2;

        check_place(
            check, trees[i % 4], tx * TILE, ground_height(tx, tz), tz * TILE,
            check_between(check, 0, 2047));
    }
    for( int i = 0; i < 18; i++ )
        check_place(
            check, people[i % 6], check_between(check, -TILE * 5 / 2, TILE * 5 / 2), 0,
            check_between(check, -2 * TILE, 14 * TILE), check_between(check, 0, 2047));
    for( int i = 0; i < 40; i++ )
    {
        int const tz = i * 18 / 40;

        check_place(
            check, scenery[i % 3], (i & 1 ? 5 : -5) * TILE / 2 + check_between(check, -20, 20), 0,
            tz * TILE + check_between(check, 0, 90), check_between(check, 0, 2047));
    }
    check_place(check, scenery[3], 0, 0, 11 * TILE / 2, 0);

    qsort(check->items, (size_t)ground, sizeof(check->items[0]), item_order);
    qsort(
        check->items + ground, (size_t)(check->item_count - ground), sizeof(check->items[0]),
        item_order);
    ToriMem_Free(ToriMem_Render(), mesh);
    return check;
}

static void
check_free(struct Check* check)
{
    ToriPlatform_Renderer_Soft3D_Free(check->soft);
    ToriDraw_SceneFree(check->scene);
    for( int i = 0; i < check->model_count; i++ )
        check_model_free(check->models[i]);
    for( int i = 0; i < TEXTURE_COUNT; i++ )
        ToriMem_Free(ToriMem_Render(), check->texels[i]);
    ToriMem_Free(ToriMem_Render(), check);
}

/* ---- Frames ----------------------------------------------------------------- */

static void
check_frame(
    struct Check* check,
    enum ToriRS_RendererKind kind,
    int* pixels,
    int width,
    int height)
{
    struct ToriRS_RenderCommand cmd;

    /* As App_Render sets one up, and clears it (RenderFrame). */
    ToriPlatform_Renderer_Soft3D_Init(check->soft, check->scene, pixels, width, height);
    ToriPlatform_Renderer_Soft3D_SetDepth(check->soft, kind == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH);
    ToriPlatform_Renderer_Soft3D_SetRsZBuffer(
        check->soft, kind == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF);
    for( int i = 0; i < width * height; i++ )
        pixels[i] = (int)TORIRS_SOFT3D_BG;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = TORIRSRC_BEGIN_3D;
    cmd.u.begin_3d.view_port.width = width;
    cmd.u.begin_3d.view_port.height = height;
    cmd.u.begin_3d.view_port.x_center = width / 2;
    cmd.u.begin_3d.view_port.y_center = height / 2;
    cmd.u.begin_3d.view_port.clip_right = width;
    cmd.u.begin_3d.view_port.clip_bottom = height;
    cmd.u.begin_3d.camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    cmd.u.begin_3d.camera.projection_scale = 512 * width / 765;
    cmd.u.begin_3d.camera.near_plane_z = 50;
    cmd.u.begin_3d.camera.pitch = EYE_PITCH;
    cmd.u.begin_3d.camera.yaw = EYE_YAW;
    ToriPlatform_Renderer_Soft3D_Execute(check->soft, &cmd);

    for( int i = 0; i < check->item_count; i++ )
    {
        struct CheckItem const* const item = &check->items[i];

        memset(&cmd, 0, sizeof(cmd));
        cmd.kind = TORIRSRC_DRAW_MODEL;
        cmd.u.model.model.kind = TORIDRAWMK_MODEL;
        cmd.u.model.model.u.model.model = check->models[item->model];
        cmd.u.model.position.x = item->x - (int)g_eye.x;
        cmd.u.model.position.y = item->y - (int)g_eye.y;
        cmd.u.model.position.z = item->z - (int)g_eye.z;
        cmd.u.model.position.yaw = item->yaw;
        cmd.u.model.element_id = i;
        ToriPlatform_Renderer_Soft3D_Execute(check->soft, &cmd);
    }
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = TORIRSRC_END_3D;
    ToriPlatform_Renderer_Soft3D_Execute(check->soft, &cmd);
}

void
ToriPlatform_Soft3D_CheckDraw(
    enum ToriRS_RendererKind kind,
    int* pixels,
    int width,
    int height)
{
    struct Check* check;

    assert(pixels);
    assert(width > 0);
    assert(height > 0);
    check = check_new();
    check_frame(check, kind, pixels, width, height);
    check_free(check);
}

/* ---- Times ------------------------------------------------------------------ */

enum
{
    /* A slow phone still draws this many of each, and a fast desktop no more than that. */
    ROUNDS_MIN = 5,
    ROUNDS_MAX = 101,
    /* Frames that are not counted: the caches, and a phone's clock coming up. */
    WARMUP_MS = 200,
};

static int
time_order(
    void const* left,
    void const* right)
{
    int const a = *(int const*)left, b = *(int const*)right;

    return (a > b) - (a < b);
}

enum ToriRS_RendererKind
ToriPlatform_Soft3D_CheckBest(
    struct ToriPlatform_Soft3D_CheckTime const* times,
    int count)
{
    int painter = -1;
    int fastest = 0;

    assert(times);
    assert(count > 0);
    for( int i = 0; i < count; i++ )
    {
        if( times[i].kind == TORIRS_RENDERER_KIND_SOFTWARE )
            painter = i;
        if( times[i].frame_us < times[fastest].frame_us )
            fastest = i;
    }
    assert(painter >= 0);
    return (int64_t)times[fastest].frame_us * 10 < (int64_t)times[painter].frame_us * 9
               ? times[fastest].kind
               : TORIRS_RENDERER_KIND_SOFTWARE;
}

void
ToriPlatform_Soft3D_Check(
    int width,
    int height,
    int budget_ms,
    uint64_t (*clock_us)(void),
    struct ToriPlatform_Soft3D_CheckResult* out)
{
    static enum ToriRS_RendererKind const kinds[TORIPLATFORM_SOFT3D_CHECK_KINDS] = {
        TORIRS_RENDERER_KIND_SOFTWARE,
        TORIRS_RENDERER_KIND_SOFTWARE_DEPTH,
        TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF,
    };
    struct Check* check;
    int* pixels;
    int(*times)[ROUNDS_MAX];
    int rounds = 0;
    uint64_t start;

    assert(width > 0);
    assert(height > 0);
    assert(clock_us);
    assert(out);
    memset(out, 0, sizeof(*out));
    /* The RS z-buffer is the last. */
    out->count = TORIPIXEL_IS_XRGB8888 ? TORIPLATFORM_SOFT3D_CHECK_KINDS
                                       : TORIPLATFORM_SOFT3D_CHECK_KINDS - 1;
    check = check_new();
    pixels = ToriMem_Calloc(ToriMem_Render(), (size_t)width * (size_t)height, sizeof(*pixels));
    assert(pixels);
    times = ToriMem_Calloc(ToriMem_Render(), TORIPLATFORM_SOFT3D_CHECK_KINDS, sizeof(*times));
    assert(times);

    start = clock_us();
    do
    {
        for( int k = 0; k < out->count; k++ )
            check_frame(check, kinds[k], pixels, width, height);
    } while( clock_us() - start < WARMUP_MS * 1000u );

    /* Turn about, so that a machine that warms up or gets busy does it to all of them. */
    start = clock_us();
    while( rounds < ROUNDS_MIN ||
           (rounds < ROUNDS_MAX && clock_us() - start < (uint64_t)budget_ms * 1000u) )
    {
        for( int i = 0; i < out->count; i++ )
        {
            int const k = (i + rounds) % out->count;
            uint64_t const from = clock_us();

            check_frame(check, kinds[k], pixels, width, height);
            times[k][rounds] = (int)(clock_us() - from);
        }
        rounds++;
    }
    for( int k = 0; k < out->count; k++ )
    {
        qsort(times[k], (size_t)rounds, sizeof(times[k][0]), time_order);
        out->times[k].kind = kinds[k];
        out->times[k].frame_us = times[k][rounds / 2];
    }
    out->best = ToriPlatform_Soft3D_CheckBest(out->times, out->count);

    ToriMem_Free(ToriMem_Render(), times);
    ToriMem_Free(ToriMem_Render(), pixels);
    check_free(check);
}
