#include "tb_scene.h"

#include "painter/painters.h"
#include "tb_models.h"
#include "toridraw_model.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TILE 128
#define TAU 6.28318530718f
#define GROUND_MAX 104

enum TbGround
{
    GROUND_GRASS,
    GROUND_PATH,
    GROUND_PAVING,
    GROUND_WATER,
    GROUND_SAND,
    GROUND_SOIL,
    GROUND_ASH,
};

/* What a scene is made with; gone once it is built. */
struct TbBuilder
{
    struct TbScene* scene;
    struct TbMesh* mesh;
    struct TbRandom* random;
    uint8_t ground[GROUND_MAX][GROUND_MAX];
    bool taken[GROUND_MAX][GROUND_MAX];
    int height[GROUND_MAX + 1][GROUND_MAX + 1];
};

/* ---- Bookkeeping ------------------------------------------------------- */

static struct ToriDraw_Model*
keep(
    struct TbBuilder* b,
    struct ToriDraw_Model* model)
{
    struct TbScene* s = b->scene;
    assert(model);
    if( s->model_count == s->model_capacity )
    {
        s->model_capacity = s->model_capacity ? s->model_capacity * 2 : 256;
        s->models = realloc(s->models, (size_t)s->model_capacity * sizeof(*s->models));
        assert(s->models);
    }
    s->models[s->model_count++] = model;
    return model;
}

static struct TbItem*
add_item(
    struct TbBuilder* b,
    struct ToriDraw_Model* model,
    enum TbItemKind kind)
{
    struct TbScene* s = b->scene;
    struct TbItem* item;
    assert(model);
    if( s->item_count == s->item_capacity )
    {
        s->item_capacity = s->item_capacity ? s->item_capacity * 2 : 1024;
        s->items = realloc(s->items, (size_t)s->item_capacity * sizeof(*s->items));
        assert(s->items);
    }
    item = &s->items[s->item_count++];
    memset(item, 0, sizeof(*item));
    item->model = model;
    item->kind = kind;
    item->size = 1;
    return item;
}

static int
height_at(
    const struct TbBuilder* b,
    float x,
    float z)
{
    int const tx = (int)floorf(x), tz = (int)floorf(z);
    float const fx = x - (float)tx, fz = z - (float)tz;
    float const south = (float)b->height[tx][tz] * (1 - fx) + (float)b->height[tx + 1][tz] * fx;
    float const north =
        (float)b->height[tx][tz + 1] * (1 - fx) + (float)b->height[tx + 1][tz + 1] * fx;
    return (int)lrintf(south * (1 - fz) + north * fz);
}

/** Stand a model on the ground at a position in tiles. */
static struct TbItem*
place(
    struct TbBuilder* b,
    struct ToriDraw_Model* model,
    float x,
    float z,
    int yaw)
{
    struct TbItem* item = add_item(b, model, TB_ITEM_SCENERY);
    assert(x >= 0);
    assert(z >= 0);
    assert(x < (float)b->scene->tiles);
    assert(z < (float)b->scene->tiles);
    item->x = (int)lrintf(x * TILE);
    item->z = (int)lrintf(z * TILE);
    item->y = height_at(b, x, z);
    item->yaw = yaw & 2047;
    item->tile_x = (int)floorf(x);
    item->tile_z = (int)floorf(z);
    return item;
}

static struct TbItem*
place_mover(
    struct TbBuilder* b,
    struct ToriDraw_Model* model,
    float x,
    float z,
    int yaw)
{
    struct TbItem* item = place(b, model, x, z, yaw);
    item->kind = TB_ITEM_MOVER;
    return item;
}

/** A wall piece on edge `direction` of a tile: 0 south, 1 west, 2 north, 3 east. */
static struct TbItem*
place_wall(
    struct TbBuilder* b,
    struct ToriDraw_Model* model,
    int tile_x,
    int tile_z,
    int direction,
    int y,
    int level)
{
    static const int side[4] = { WALL_SIDE_SOUTH, WALL_SIDE_WEST, WALL_SIDE_NORTH, WALL_SIDE_EAST };
    struct TbItem* item =
        place(b, model, (float)tile_x + 0.5f, (float)tile_z + 0.5f, direction * 512);
    item->kind = TB_ITEM_WALL;
    item->y = y;
    item->level = level;
    item->wall_side = side[direction];
    for( int i = 0; i < b->scene->item_count - 1; i++ )
    {
        const struct TbItem* other = &b->scene->items[i];
        if( other->kind == TB_ITEM_WALL && other->tile_x == tile_x && other->tile_z == tile_z &&
            other->level == level )
            item->second_wall = true;
    }
    return item;
}

static void
reserve(
    struct TbBuilder* b,
    int x0,
    int z0,
    int width,
    int depth)
{
    for( int x = x0 - 1; x < x0 + width + 1; x++ )
        for( int z = z0 - 1; z < z0 + depth + 1; z++ )
            if( x >= 0 && z >= 0 && x < b->scene->tiles && z < b->scene->tiles )
                b->taken[x][z] = true;
}

static float
between(
    struct TbBuilder* b,
    float low,
    float high)
{
    return tb_random_range(b->random, low, high);
}

static int
pick(
    struct TbBuilder* b,
    int count)
{
    return (int)(tb_random(b->random) % (uint32_t)count);
}

/* ---- The ground -------------------------------------------------------- */

static int
corner_light(
    const struct TbBuilder* b,
    int x,
    int z)
{
    int const n = b->scene->tiles;
    uint32_t q = (uint32_t)x * 73856093u ^ (uint32_t)z * 19349663u;
    int const x0 = x > 0 ? x - 1 : 0, x1 = x < n ? x + 1 : n;
    int const z0 = z > 0 ? z - 1 : 0, z1 = z < n ? z + 1 : n;
    int const slope = b->height[x1][z] - b->height[x0][z] + b->height[x][z1] - b->height[x][z0];
    q ^= q >> 13;
    q *= 0x5bd1e995u;
    q ^= q >> 15;
    return 27 + (int)(5.0f * sinf((float)x * 0.5f) * cosf((float)z * 0.43f)) + (int)(q % 5) - 2 +
           slope * 4 / 25;
}

static bool
is_grass(
    const struct TbBuilder* b,
    int x,
    int z)
{
    int const n = b->scene->tiles;
    return x >= 0 && z >= 0 && x < n && z < n && b->ground[x][z] == GROUND_GRASS;
}

/*
 * One tile: four corners, two triangles, as every tile in the game is. Where a
 * path turns, the corner between two grass neighbours is cut off in grass, which
 * is what gives the game's paths their diagonal edges.
 */
static void
add_ground_tile(
    struct TbBuilder* b,
    int x,
    int z)
{
    static const int dx[4] = { 0, 1, 1, 0 }, dz[4] = { 1, 1, 0, 0 };
    static const int overlay[][3] = {
        [GROUND_GRASS] = { 0, 0, 0 },
        [GROUND_PATH] = { TB_HUE(6, 3), 14, 1 },
        [GROUND_PAVING] = { 0, 0, 0 },
        [GROUND_WATER] = { 0, 0, 0 },
        [GROUND_SAND] = { TB_HUE(7, 3), 26, 1 },
        [GROUND_SOIL] = { TB_HUE(4, 3), -3, 0 },
        [GROUND_ASH] = { TB_HUE(3, 1), -9, 0 },
    };
    enum TbGround const type = b->ground[x][z];
    float const colony = sinf((float)x * 0.31f + 2) * cosf((float)z * 0.27f) +
                         0.6f * sinf((float)x * 0.11f - (float)z * 0.16f);
    int const grass = TB_HUE(colony > 0.55f ? 13 : colony < -0.6f ? 16 : 15, colony > 0.7f ? 4 : 5);
    int const base = b->height[x][z];
    int const texture = type == GROUND_WATER    ? TB_TEXTURE_WATER
                        : type == GROUND_PAVING ? TB_TEXTURE_PAVING
                                                : -1;
    bool const flat = type == GROUND_PATH && (x * 7 + z * 5) % 6 == 0;
    int light[4], cut = -1, order[6] = { 0, 1, 2, 0, 2, 3 };
    struct ToriDraw_Model* m;
    struct TbItem* item;

    for( int i = 0; i < 4; i++ )
    {
        int const cx = x + dx[i], cz = z + dz[i];
        tb_vertex(
            b->mesh,
            ((float)dx[i] - 0.5f) * TILE,
            (float)((type == GROUND_WATER ? 26 : b->height[cx][cz]) - base),
            ((float)dz[i] - 0.5f) * TILE);
        light[i] = corner_light(b, cx, cz);
    }
    if( overlay[type][2] )
    {
        bool const edge[4] = { is_grass(b, x - 1, z),
                               is_grass(b, x, z + 1),
                               is_grass(b, x + 1, z),
                               is_grass(b, x, z - 1) };
        for( int i = 0; i < 4; i++ )
            if( edge[i] && edge[(i + 1) % 4] )
                cut = i;
    }
    tb_mesh_texture(b->mesh, texture);
    if( texture >= 0 )
        tb_quad(b->mesh, 0, 1, 2, 3, 0, 0);
    else
    {
        if( cut >= 0 )
        {
            int const split[6] = { cut,           (cut + 1) % 4, (cut + 3) % 4,
                                   (cut + 1) % 4, (cut + 2) % 4, (cut + 3) % 4 };
            memcpy(order, split, sizeof(order));
        }
        else if( ((x + z) & 1) == 0 )
        {
            static const int other[6] = { 0, 1, 3, 1, 2, 3 };
            memcpy(order, other, sizeof(order));
        }
        for( int f = 0; f < 2; f++ )
        {
            bool const plain = type == GROUND_GRASS || (cut >= 0 && f == 0);
            tb_face(
                b->mesh,
                order[f * 3],
                order[f * 3 + 1],
                order[f * 3 + 2],
                plain ? grass : overlay[type][0],
                40);
        }
    }
    m = keep(b, tb_mesh_finish(b->mesh, false));
    /* Ground takes its light from the corner, not the face, so that it runs
     * smoothly from tile to tile. */
    for( int f = 0; texture < 0 && f < 2; f++ )
    {
        bool const plain = type == GROUND_GRASS || (cut >= 0 && f == 0);
        int const add = plain ? 0 : overlay[type][1];
        hsl16_t* const colour[3] = { m->face_colors_a, m->face_colors_b, m->face_colors_c };
        faceint_t* const corner[3] = { m->face_indices_a, m->face_indices_b, m->face_indices_c };
        for( int k = 0; k < 3; k++ )
        {
            int l = light[corner[k][f]] + add;
            l = l < 4 ? 4 : l > 110 ? 110 : l;
            colour[k][f] = (hsl16_t)((colour[k][f] & ~127) | l);
        }
        if( flat )
            m->face_colors_c[f] = TORIDRAWHSL16_FLAT;
    }
    item = add_item(b, m, TB_ITEM_GROUND);
    item->x = x * TILE + TILE / 2;
    item->z = z * TILE + TILE / 2;
    item->y = base;
    item->tile_x = x;
    item->tile_z = z;
}

static void
add_ground(struct TbBuilder* b)
{
    struct TbScene* s = b->scene;
    int const n = s->tiles, corners = n + 1;
    for( int z = 0; z < n; z++ )
        for( int x = 0; x < n; x++ )
            add_ground_tile(b, x, z);
    s->heights = malloc((size_t)(corners * corners * TB_SCENE_LEVELS) * sizeof(*s->heights));
    assert(s->heights);
    for( int level = 0; level < TB_SCENE_LEVELS; level++ )
        for( int z = 0; z < corners; z++ )
            for( int x = 0; x < corners; x++ )
                s->heights[(level * corners + z) * corners + x] =
                    (int16_t)(b->height[x][z] - 240 * level);
}

/* ---- Buildings --------------------------------------------------------- */

struct TbKit
{
    struct ToriDraw_Model* wall[TB_WALL_COUNT];
    struct ToriDraw_Model* castle[TB_CASTLE_COUNT];
    struct ToriDraw_Model* person[TB_PERSON_COUNT];
    struct ToriDraw_Model* oak[6];
    struct ToriDraw_Model* pine[3];
    struct ToriDraw_Model* bush[4];
    struct ToriDraw_Model* fern[4];
    struct ToriDraw_Model* flowers[4];
    struct ToriDraw_Model* rock[3];
    struct ToriDraw_Model* tuft;
    struct ToriDraw_Model* reeds;
    struct ToriDraw_Model* lamp;
    struct ToriDraw_Model* barrel;
    struct ToriDraw_Model* crate;
};

static void
make_kit(
    struct TbBuilder* b,
    struct TbKit* k)
{
    static const int petals[4] = { TB_HUE(0, 7), TB_HUE(8, 7), TB_HUE(46, 5), TB_HUE(56, 4) };
    struct TbMesh* m = b->mesh;
    for( int i = 0; i < TB_WALL_COUNT; i++ )
        k->wall[i] = keep(b, tb_model_wall(m, (enum TbWall)i));
    for( int i = 0; i < TB_CASTLE_COUNT; i++ )
        k->castle[i] = keep(b, tb_model_castle_wall(m, (enum TbCastleWall)i));
    for( int i = 0; i < TB_PERSON_COUNT; i++ )
        k->person[i] = keep(b, tb_model_person(m, (enum TbPerson)i));
    for( int i = 0; i < 6; i++ )
        k->oak[i] = keep(b, tb_model_oak(m, i));
    for( int i = 0; i < 3; i++ )
    {
        k->pine[i] = keep(b, tb_model_pine(m, i));
        k->rock[i] = keep(b, tb_model_rock(m));
    }
    for( int i = 0; i < 4; i++ )
    {
        k->bush[i] = keep(b, tb_model_bush(m));
        k->fern[i] = keep(b, tb_model_fronds(m, TB_HUE(17, 5), 8, 30, 28));
        k->flowers[i] = keep(b, tb_model_flowers(m, petals[i]));
    }
    k->tuft = keep(b, tb_model_fronds(m, TB_HUE(15, 5), 6, 20, 32));
    k->reeds = keep(b, tb_model_fronds(m, TB_HUE(13, 4), 9, 92, 34));
    k->lamp = keep(b, tb_model_lamp(m));
    k->barrel = keep(b, tb_model_barrel(m));
    k->crate = keep(b, tb_model_crate(m));
}

struct TbHouse
{
    int x;
    int z;
    int width;
    int depth;
    bool stone;
    bool thatched;
    int door;
};

static enum TbWall
house_wall(
    const struct TbHouse* h,
    int seed,
    bool door)
{
    if( h->stone )
        return door ? TB_WALL_STONE_DOOR : seed & 1 ? TB_WALL_STONE_WINDOW : TB_WALL_STONE;
    if( door )
        return TB_WALL_DOOR;
    return seed % 3 == 0 ? TB_WALL_WINDOW : seed % 3 == 1 ? TB_WALL_BRACE : TB_WALL_BEAM;
}

static void
add_house(
    struct TbBuilder* b,
    const struct TbKit* k,
    struct TbHouse h)
{
    int const y = b->height[h.x + h.width / 2][h.z + h.depth / 2];
    struct TbItem* chimney;
    for( int i = 0; i < h.width; i++ )
        for( int j = 0; j < h.depth; j++ )
        {
            int const x = h.x + i, z = h.z + j;
            bool const west = i == 0, east = i == h.width - 1;
            struct TbItem* top;
            if( j == 0 )
                place_wall(b, k->wall[house_wall(&h, i + 1, i == h.door)], x, z, 0, y, 0);
            if( j == h.depth - 1 )
                place_wall(b, k->wall[house_wall(&h, i, false)], x, z, 2, y, 0);
            if( west )
                place_wall(b, k->wall[house_wall(&h, j, false)], x, z, 1, y, 0);
            if( east )
                place_wall(b, k->wall[house_wall(&h, j + 2, false)], x, z, 3, y, 0);
            for( int end = 0; end < 2; end++ )
                if( end ? east : west )
                {
                    struct ToriDraw_Model* gable =
                        keep(b, tb_model_gable(b->mesh, j, h.depth, end == 0));
                    struct TbItem* item = place_wall(b, gable, x, z, end ? 3 : 1, y, 1);
                    /* The piece is already modelled on its own side. */
                    item->yaw = 0;
                }
            top = place(
                b,
                keep(b, tb_model_roof(b->mesh, j, h.depth, west, east, h.thatched)),
                (float)x + 0.5f,
                (float)z + 0.5f,
                0);
            top->y = y;
            top->level = 1;
        }
    chimney = place(
        b,
        keep(b, tb_model_chimney(b->mesh)),
        (float)(h.x + h.width) - 0.6f,
        (float)h.z + (float)h.depth * 0.5f + 0.55f,
        0);
    chimney->y = y;
    chimney->level = 1;
    reserve(b, h.x, h.z, h.width, h.depth);
}

static void
add_castle(
    struct TbBuilder* b,
    const struct TbKit* k)
{
    static const float towers[][3] = {
        { 26.2f, 44.9f, 1 },
        { 29.8f, 44.9f, 1 },
        { 14.6f, 44.9f, 0 },
        { 44.0f, 44.9f, 0 },
        { 24.0f, 54.0f, 1 },
        { 33.0f, 55.0f, 1 }
    };
    struct ToriDraw_Model* roofed = keep(b, tb_model_tower(b->mesh, true));
    struct ToriDraw_Model* open = keep(b, tb_model_tower(b->mesh, false));
    /* Towers stand on tiles of their own, against the wall and not in it: a
     * near wall is drawn after whatever shares its tile. */
    int const y = b->height[28][47];
    for( int x = 15; x < 44; x++ )
    {
        enum TbCastleWall const kind = x == 27 || x == 28                         ? TB_CASTLE_GATE
                                       : x == 24 || x == 31 || x == 20 || x == 35 ? TB_CASTLE_BANNER
                                                                                  : TB_CASTLE_SLIT;
        place_wall(b, k->castle[kind], x, 46, 0, y, 0);
    }
    for( int z = 47; z < 60; z++ )
        place_wall(b, k->castle[TB_CASTLE_SLIT], 15, z, 1, y, 0);
    for( int i = 0; i < 6; i++ )
    {
        struct TbItem* item =
            place(b, towers[i][2] > 0 ? roofed : open, towers[i][0], towers[i][1], 0);
        item->y = y - (i == 4 ? 120 : i == 5 ? 200 : 0);
        item->tile_x -= 1;
        item->tile_z -= 1;
        item->size = 3;
    }
    reserve(b, 13, 42, 33, 18);
}

/* ---- Cameras ----------------------------------------------------------- */

static void
add_camera(
    struct TbBuilder* b,
    float focus_x,
    float focus_z,
    int yaw,
    int pitch,
    float distance)
{
    struct TbScene* s = b->scene;
    float const turn = (float)yaw * TAU / 2048, tilt = (float)pitch * TAU / 2048;
    struct TbCamera* c;
    assert(s->camera_count < TB_CAMERAS_MAX);
    c = &s->cameras[s->camera_count++];
    c->yaw = yaw & 2047;
    c->pitch = pitch;
    c->x = (int)lrintf(focus_x * TILE + distance * cosf(tilt) * sinf(turn));
    c->z = (int)lrintf(focus_z * TILE - distance * cosf(tilt) * cosf(turn));
    c->y = height_at(b, focus_x, focus_z) - 70 - (int)lrintf(distance * sinf(tilt));
    c->tile_x = c->x / TILE;
    c->tile_z = c->z / TILE;
    assert(c->tile_x >= 0);
    assert(c->tile_z >= 0);
    assert(c->tile_x < s->tiles);
    assert(c->tile_z < s->tiles);
}

/** Eight stations round a focus, near and far, high and low. */
static void
orbit(
    struct TbBuilder* b,
    float focus_x,
    float focus_z,
    int first_yaw,
    int pitch,
    float distance)
{
    for( int i = 0; i < TB_CAMERAS_MAX; i++ )
        add_camera(
            b,
            focus_x,
            focus_z,
            first_yaw + i * 256,
            pitch + (i % 3) * 24 - 16,
            distance * (i & 1 ? 0.72f : 1.0f));
}

/* ---- Scenes ------------------------------------------------------------ */

static void
rolling_ground(
    struct TbBuilder* b,
    float centre_x,
    float centre_z,
    float level_radius,
    float scale)
{
    for( int x = 0; x <= b->scene->tiles; x++ )
        for( int z = 0; z <= b->scene->tiles; z++ )
        {
            float const fx = (float)x, fz = (float)z;
            float const v = 58 * sinf(fx * 0.19f + 1) * cosf(fz * 0.15f) +
                            34 * sinf(fx * 0.08f + fz * 0.12f) +
                            10 * sinf(fx * 0.9f) * cosf(fz * 0.8f);
            float const dx = fx - centre_x, dz = fz - centre_z;
            float const r = sqrtf(dx * dx + dz * dz);
            float const calm = r < level_radius        ? 0.12f
                               : r < level_radius + 13 ? 0.12f + 0.55f * (r - level_radius) / 13
                                                       : 0.67f;
            b->height[x][z] = (int)lrintf(v * calm * scale);
        }
}

static float
river_centre(int z)
{
    return 11 + 2.6f * sinf((float)z * 0.17f);
}

static void
carve_river(struct TbBuilder* b)
{
    for( int x = 0; x <= b->scene->tiles; x++ )
        for( int z = 0; z <= b->scene->tiles; z++ )
        {
            float const away = fabsf((float)x - 0.5f - river_centre(z));
            if( away < 4.4f )
            {
                float const t = away < 2.4f ? 1.0f : (4.4f - away) / 2;
                b->height[x][z] = (int)lrintf((float)b->height[x][z] * (1 - t) + 58 * t);
            }
        }
}

/** Scatter plants over free grass; `tree` and so on are chances in a hundred. */
static void
scatter(
    struct TbBuilder* b,
    const struct TbKit* k,
    int tree,
    int bush,
    int fern,
    int tuft)
{
    int const n = b->scene->tiles;
    for( int z = 0; z < n; z++ )
        for( int x = 0; x < n; x++ )
        {
            float const px = (float)x + between(b, 0.25f, 0.75f);
            float const pz = (float)z + between(b, 0.25f, 0.75f);
            int const roll = pick(b, 100), which = pick(b, 12), yaw = pick(b, 2048);
            bool clear = false;
            if( b->ground[x][z] == GROUND_SAND && roll < 33 )
                place(b, which & 3 ? k->reeds : k->rock[which % 3], px, pz, yaw);
            if( b->ground[x][z] != GROUND_GRASS || b->taken[x][z] )
                continue;
            /* No trunk in front of a lens. */
            for( int c = 0; c < b->scene->camera_count; c++ )
            {
                int const dx = b->scene->cameras[c].tile_x - x;
                int const dz = b->scene->cameras[c].tile_z - z;
                clear |= dx * dx + dz * dz < 30;
            }
            if( roll < tree )
            {
                if( !clear )
                    place(b, which % 3 ? k->oak[which % 6] : k->pine[which / 4], px, pz, yaw);
            }
            else if( roll < tree + bush )
                place(b, k->bush[which & 3], px, pz, yaw);
            else if( roll < tree + bush + fern )
                place(b, which & 1 ? k->fern[which & 3] : k->flowers[which & 3], px, pz, yaw);
            else if( roll < tree + bush + fern + 2 )
                place(b, k->rock[which % 3], px, pz, yaw);
            else if( roll < tree + bush + fern + 2 + tuft )
                place(b, k->tuft, px, pz, yaw);
        }
}

static void
village_ground(struct TbBuilder* b)
{
    for( int z = 0; z < b->scene->tiles; z++ )
        for( int x = 0; x < b->scene->tiles; x++ )
        {
            float const away = fabsf((float)x - river_centre(z));
            float const dx = (float)x - 27.6f, dz = (float)z - 25.6f;
            int type = GROUND_GRASS;
            if( (x == 28 || (x == 27 && z < 44)) && z < 46 )
                type = GROUND_PATH;
            if( (z == 26 || z == 25) && x > 14 )
                type = GROUND_PATH;
            if( (z == 36 && x >= 17 && x <= 28) || (x == 17 && z > 26 && z <= 36) )
                type = GROUND_PATH;
            if( z == 17 && x >= 28 && x < 40 )
                type = GROUND_PATH;
            if( dx * dx + dz * dz < 27 )
                type = GROUND_PAVING;
            if( x >= 46 && x <= 51 && z >= 16 && z <= 21 )
                type = GROUND_SOIL;
            if( away < 2.4f )
                type = GROUND_WATER;
            else if( away < 3.6f && type == GROUND_GRASS )
                type = GROUND_SAND;
            b->ground[x][z] = (uint8_t)type;
        }
}

static void
village_market(
    struct TbBuilder* b,
    const struct TbKit* k)
{
    static const float lamps[][2] = {
        { 25.6f, 24.2f },
        { 30.4f, 24.2f },
        { 25.6f, 30.3f },
        { 30.4f, 30.5f },
        { 26.4f, 36.5f },
        { 29.6f, 41.5f },
        { 34.5f, 24.4f },
        { 21.5f, 24.4f }
    };
    static const float cargo[][3] = {
        { 25.6f, 29.5f, 0 },
        { 26.1f, 29.9f, 1 },
        { 33.2f, 28.6f, 1 },
        { 33.5f, 29.3f, 0 },
        { 22.7f, 21.6f, 1 },
        { 22.3f, 22.3f, 0 },
        { 38.6f, 29.5f, 0 },
        { 24.6f, 33.5f, 1 },
        { 24.7f, 32.7f, 0 },
        { 33.4f, 36.4f, 1 },
        { 40.5f, 23.5f, 0 },
        { 40.7f, 22.8f, 1 },
        { 21.6f, 20.4f, 0 },
        { 33.6f, 22.2f, 1 }
    };
    static const float stalls[][3] = {
        { 24.6f, 28.6f, 0    },
        { 31.6f, 28.4f, 0    },
        { 24.2f, 22.6f, 1536 },
        { 32.4f, 23.4f, 512  }
    };
    struct TbItem* fountain = place(b, keep(b, tb_model_fountain(b->mesh)), 28, 26, 0);
    struct ToriDraw_Model* bench = keep(b, tb_model_bench(b->mesh));
    fountain->tile_x = 27;
    fountain->tile_z = 25;
    fountain->size = 2;
    for( int i = 0; i < 4; i++ )
        place(
            b, keep(b, tb_model_stall(b->mesh, i)), stalls[i][0], stalls[i][1], (int)stalls[i][2]);
    for( int i = 0; i < 8; i++ )
        place(b, k->lamp, lamps[i][0], lamps[i][1], i * 300);
    for( int i = 0; i < 14; i++ )
        place(b, cargo[i][2] > 0 ? k->crate : k->barrel, cargo[i][0], cargo[i][1], i * 170);
    place(b, keep(b, tb_model_signpost(b->mesh)), 30.2f, 21.6f, 200);
    place(b, bench, 26.4f, 23.4f, 1024);
    place(b, bench, 29.8f, 23.2f, 1024);
    place(b, bench, 26.0f, 33.4f, 512);
    reserve(b, 23, 22, 3, 8);
    reserve(b, 31, 22, 3, 8);
}

static void
village_farm(
    struct TbBuilder* b,
    const struct TbKit* k)
{
    struct ToriDraw_Model* fence = keep(b, tb_model_fence(b->mesh));
    struct ToriDraw_Model* lattice = keep(b, tb_model_lattice(b->mesh));
    struct ToriDraw_Model* cabbages = keep(b, tb_model_cabbages(b->mesh));
    struct ToriDraw_Model* hay = keep(b, tb_model_hay(b->mesh));
    struct ToriDraw_Model* chicken = keep(b, tb_model_chicken(b->mesh));
    struct ToriDraw_Model* cows[2] = { keep(b, tb_model_cow(b->mesh, false)),
                                       keep(b, tb_model_cow(b->mesh, true)) };
    (void)k;
    for( int x = 42; x < 51; x++ )
    {
        place(b, fence, (float)x + 0.5f, 27.1f, 0);
        place(b, fence, (float)x + 0.5f, 35.0f, 0);
    }
    for( int z = 27; z < 35; z++ )
    {
        place(b, fence, 42.0f, (float)z + 0.5f, 512);
        place(b, fence, 51.0f, (float)z + 0.5f, 512);
    }
    for( int i = 0; i < 8; i++ )
    {
        float const x = 43.3f + (float)(i % 3) * 2.6f + between(b, -0.4f, 0.4f);
        float const z = 28.5f + (float)(i / 3) * 2.3f + between(b, -0.5f, 0.5f);
        place_mover(b, cows[i & 1], x, z, pick(b, 2048));
    }
    for( int z = 16; z < 22; z++ )
        for( int x = 47; x < 52; x += 2 )
            place(b, cabbages, (float)x + 0.5f, (float)z + 0.5f, pick(b, 2048));
    for( int x = 46; x < 52; x++ )
        place(b, lattice, (float)x + 0.5f, 22.4f, 0);
    for( int i = 0; i < 4; i++ )
        place(b, hay, 40.6f + (float)(i & 1) * 0.9f, 33.2f + (float)(i / 2) * 0.9f, i * 140);
    for( int i = 0; i < 8; i++ )
    {
        float const x = 38.7f + between(b, 0, 2.6f), z = 30.5f + between(b, 0, 2.4f);
        place_mover(b, chicken, x, z, pick(b, 2048));
    }
    reserve(b, 42, 27, 9, 8);
    reserve(b, 45, 15, 8, 8);
    reserve(b, 38, 30, 4, 5);
}

static void
village_folk(
    struct TbBuilder* b,
    const struct TbKit* k)
{
    static const float folk[][4] = {
        { 27.4f, 22.6f, 0, 1024 },
        { 28.9f, 22.9f, 3, 300  },
        { 25.7f, 26.1f, 1, 1500 },
        { 30.6f, 26.4f, 4, 600  },
        { 26.9f, 30.5f, 2, 100  },
        { 28.7f, 31.3f, 5, 900  },
        { 24.6f, 29.3f, 2, 0    },
        { 31.6f, 29.1f, 3, 0    },
        { 23.6f, 22.7f, 5, 1536 },
        { 33.0f, 23.4f, 2, 512  },
        { 26.4f, 20.4f, 4, 1300 },
        { 28.4f, 19.4f, 2, 200  },
        { 27.2f, 41.8f, 0, 0    },
        { 29.4f, 42.0f, 0, 0    },
        { 31.5f, 25.5f, 1, 400  },
        { 25.3f, 24.9f, 3, 1700 },
        { 36.5f, 28.4f, 3, 1200 },
        { 39.8f, 31.6f, 2, 700  },
        { 20.0f, 26.3f, 4, 1536 },
        { 16.8f, 30.6f, 5, 1000 },
        { 30.6f, 29.8f, 0, 150  },
        { 27.0f, 17.2f, 3, 1100 },
        { 35.6f, 25.9f, 5, 512  },
        { 47.4f, 18.5f, 2, 100  },
        { 13.0f, 25.6f, 1, 1536 },
        { 29.6f, 34.5f, 4, 20   }
    };
    for( int i = 0; i < (int)(sizeof(folk) / sizeof(folk[0])); i++ )
        place_mover(b, k->person[(int)folk[i][2]], folk[i][0], folk[i][1], (int)folk[i][3]);
}

static void
build_village(struct TbBuilder* b)
{
    static const struct TbHouse houses[] = {
        { 19, 31, 5, 4, false, false, 2 },
        { 33, 30, 5, 4, false, true,  1 },
        { 18, 37, 4, 4, true,  false, 1 },
        { 34, 37, 6, 4, false, false, 2 },
        { 36, 20, 4, 4, true,  false, 1 },
        { 17, 18, 4, 4, false, true,  2 },
    };
    struct TbKit kit;
    b->scene->tiles = 64;
    rolling_ground(b, 28.5f, 26.5f, 9, 1);
    carve_river(b);
    village_ground(b);
    add_camera(b, 28.3f, 28, 150, 215, 2100);
    add_camera(b, 28.3f, 26, 1900, 235, 1700);
    add_camera(b, 27, 27, 420, 200, 1500);
    add_camera(b, 34, 29, 700, 230, 1900);
    add_camera(b, 28, 38, 60, 175, 1300);
    add_camera(b, 44, 28, 1750, 240, 1600);
    add_camera(b, 16, 26, 1200, 220, 1700);
    add_camera(b, 27, 24, 960, 250, 1100);
    make_kit(b, &kit);
    add_ground(b);
    for( int i = 0; i < (int)(sizeof(houses) / sizeof(houses[0])); i++ )
        add_house(b, &kit, houses[i]);
    add_castle(b, &kit);
    village_market(b, &kit);
    village_farm(b, &kit);
    for( int x = 7; x < 15; x++ )
        for( int rail = -1; rail <= 1; rail += 2 )
            place(
                b,
                keep(b, tb_model_bridge(b->mesh, rail)),
                (float)x + 0.5f,
                rail > 0 ? 26.5f : 25.5f,
                0)
                ->y = -6;
    reserve(b, 7, 25, 8, 2);
    village_folk(b, &kit);
    scatter(b, &kit, 7, 5, 13, 26);
}

static void
build_forest(struct TbBuilder* b)
{
    struct TbKit kit;
    b->scene->tiles = 64;
    rolling_ground(b, 32, 32, 2, 1.3f);
    for( int i = 0; i < 64; i++ )
    {
        int const x = 32 + (int)lrintf(4 * sinf((float)i * 0.16f));
        b->ground[x][i] = GROUND_PATH;
        b->ground[x + 1][i] = GROUND_PATH;
    }
    orbit(b, 32, 32, 100, 200, 1700);
    make_kit(b, &kit);
    add_ground(b);
    scatter(b, &kit, 34, 16, 24, 20);
    for( int i = 0; i < 9; i++ )
        place_mover(
            b,
            kit.person[i % TB_PERSON_COUNT],
            32.8f + 4 * sinf((float)(12 + i * 5) * 0.16f),
            (float)(12 + i * 5),
            i * 700);
}

static void
build_vista(struct TbBuilder* b)
{
    struct TbKit kit;
    b->scene->tiles = 104;
    rolling_ground(b, 52, 52, 0, 3.4f);
    orbit(b, 52, 52, 40, 120, 3000);
    make_kit(b, &kit);
    add_ground(b);
    scatter(b, &kit, 2, 2, 3, 6);
}

static void
build_hall(struct TbBuilder* b)
{
    struct TbKit kit;
    struct ToriDraw_Model *pillar, *table, *plain, *window;
    b->scene->tiles = 24;
    for( int x = 0; x < 24; x++ )
        for( int z = 0; z < 24; z++ )
            b->ground[x][z] = x == 11 || x == 12 ? GROUND_SOIL : GROUND_PAVING;
    /* Close and low: large faces, some through the near plane. */
    add_camera(b, 12, 12, 0, 130, 900);
    add_camera(b, 12, 16, 256, 110, 700);
    add_camera(b, 10, 12, 512, 120, 600);
    add_camera(b, 12, 8, 1024, 130, 800);
    add_camera(b, 14, 14, 1700, 140, 700);
    add_camera(b, 8, 16, 1900, 100, 500);
    add_camera(b, 12, 12, 700, 180, 1000);
    add_camera(b, 16, 10, 1300, 110, 560);
    make_kit(b, &kit);
    add_ground(b);
    pillar = keep(b, tb_model_pillar(b->mesh));
    table = keep(b, tb_model_banquet_table(b->mesh));
    plain = keep(b, tb_model_hall_wall(b->mesh, false));
    window = keep(b, tb_model_hall_wall(b->mesh, true));
    for( int i = 3; i < 21; i++ )
    {
        struct ToriDraw_Model* piece = i % 3 == 1 ? window : plain;
        /* Inside faces point into the room: each wall stands on the far tile. */
        place_wall(b, piece, i, 21, 0, 0, 0);
        place_wall(b, piece, i, 2, 2, 0, 0);
        place_wall(b, piece, 21, i, 1, 0, 0);
        place_wall(b, piece, 2, i, 3, 0, 0);
    }
    for( int i = 0; i < 5; i++ )
    {
        place(b, pillar, 7.5f, 4.5f + (float)i * 3.6f, 0);
        place(b, pillar, 16.5f, 4.5f + (float)i * 3.6f, 0);
        place(b, table, 5.0f, 5.5f + (float)i * 3.2f, 512);
        place(b, table, 19.0f, 5.5f + (float)i * 3.2f, 512);
        place(b, kit.lamp, 9.4f, 5.5f + (float)i * 3.2f, 0);
    }
    for( int i = 0; i < 26; i++ )
    {
        float const x = i & 1 ? 6.2f : 17.8f, z = 4.6f + (float)(i / 2) * 1.2f;
        place_mover(b, kit.person[(i * 5) % TB_PERSON_COUNT], x, z, i & 1 ? 512 : 1536);
    }
}

static void
build_marsh(struct TbBuilder* b)
{
    struct TbKit kit;
    struct ToriDraw_Model *mist, *lattice, *deck[2];
    b->scene->tiles = 64;
    for( int x = 0; x <= 64; x++ )
        for( int z = 0; z <= 64; z++ )
        {
            float const v = sinf((float)x * 0.42f) * cosf((float)z * 0.37f) +
                            0.6f * sinf((float)(x + z) * 0.23f);
            b->height[x][z] = (int)lrintf(22 - 34 * v);
        }
    for( int x = 0; x < 64; x++ )
        for( int z = 0; z < 64; z++ )
        {
            int const h = (b->height[x][z] + b->height[x + 1][z + 1]) / 2;
            b->ground[x][z] = h > 24 ? GROUND_WATER : h > 12 ? GROUND_SAND : GROUND_GRASS;
        }
    orbit(b, 32, 32, 180, 180, 1600);
    make_kit(b, &kit);
    add_ground(b);
    mist = keep(b, tb_model_mist(b->mesh));
    lattice = keep(b, tb_model_lattice(b->mesh));
    deck[0] = keep(b, tb_model_bridge(b->mesh, -1));
    deck[1] = keep(b, tb_model_bridge(b->mesh, 1));
    for( int x = 18; x < 48; x++ )
        for( int row = 0; row < 2; row++ )
            place(b, deck[row], (float)x + 0.5f, 31.5f + (float)row, 0)->y = -6;
    reserve(b, 18, 31, 30, 2);
    for( int i = 0; i < 260; i++ )
    {
        float const x = between(b, 4, 60), z = between(b, 4, 60);
        place(b, mist, x, z, pick(b, 2048));
    }
    for( int i = 0; i < 60; i++ )
    {
        float const x = between(b, 14, 50), z = between(b, 14, 50);
        place(b, lattice, x, z, pick(b, 4) * 512);
    }
    scatter(b, &kit, 16, 10, 26, 20);
    for( int i = 0; i < 10; i++ )
        place_mover(
            b, kit.person[i % TB_PERSON_COUNT], 20.0f + (float)i * 2.7f, 32.0f, i & 1 ? 512 : 1536);
}

static void
build_crowd(struct TbBuilder* b)
{
    struct TbKit kit;
    b->scene->tiles = 48;
    for( int x = 0; x < 48; x++ )
        for( int z = 0; z < 48; z++ )
        {
            int const dx = x - 24, dz = z - 24;
            b->ground[x][z] = dx * dx + dz * dz < 200 ? GROUND_PAVING : GROUND_GRASS;
        }
    orbit(b, 24, 24, 220, 205, 1500);
    make_kit(b, &kit);
    add_ground(b);
    for( int i = 0; i < 4; i++ )
        place(
            b,
            keep(b, tb_model_stall(b->mesh, i)),
            24 + 9 * cosf((float)i * TAU / 4),
            24 + 9 * sinf((float)i * TAU / 4),
            i * 512);
    reserve(b, 12, 12, 24, 24);
    for( int z = 0; z < 20; z++ )
        for( int x = 0; x < 20; x++ )
        {
            float const px = 17.2f + (float)x * 0.72f + between(b, -0.18f, 0.18f);
            float const pz = 17.2f + (float)z * 0.72f + between(b, -0.18f, 0.18f);
            int const who = pick(b, TB_PERSON_COUNT), yaw = pick(b, 2048);
            place_mover(b, kit.person[who], px, pz, yaw);
        }
    scatter(b, &kit, 6, 5, 12, 20);
}

static void
build_shrine(struct TbBuilder* b)
{
    struct TbKit kit;
    struct ToriDraw_Model* altar[8];
    b->scene->tiles = 40;
    b->scene->mode = TB_SCENE_HD;
    for( int x = 0; x < 40; x++ )
        for( int z = 0; z < 40; z++ )
        {
            int const dx = x - 20, dz = z - 20;
            b->ground[x][z] = dx * dx + dz * dz < 110 ? GROUND_PAVING : GROUND_GRASS;
        }
    orbit(b, 20, 20, 90, 190, 1300);
    make_kit(b, &kit);
    add_ground(b);
    for( int i = 0; i < 8; i++ )
        altar[i] = keep(b, tb_model_shrine(b->mesh, i));
    for( int i = 0; i < 25; i++ )
    {
        float const x = 20 + (float)(i % 5 - 2) * 3.1f, z = 20 + (float)(i / 5 - 2) * 3.1f;
        struct TbItem* item = place(b, altar[i % 8], x, z, i * 256);
        item->tile_x -= 1;
        item->tile_z -= 1;
        item->size = 2;
    }
    reserve(b, 9, 9, 22, 22);
    scatter(b, &kit, 8, 6, 12, 14);
}

static void
build_lair(struct TbBuilder* b)
{
    struct TbKit kit;
    struct ToriDraw_Model *dragon, *crystal[4];
    b->scene->tiles = 40;
    rolling_ground(b, 20, 20, 6, 0.8f);
    for( int x = 0; x < 40; x++ )
        for( int z = 0; z < 40; z++ )
            b->ground[x][z] = GROUND_ASH;
    orbit(b, 20, 20, 60, 180, 1700);
    make_kit(b, &kit);
    add_ground(b);
    dragon = keep(b, tb_model_dragon(b->mesh));
    for( int i = 0; i < 4; i++ )
        crystal[i] = keep(b, tb_model_crystal(b->mesh, TB_HUE(28 + i * 9, 6)));
    /* Near enough together that wings, coils and shards pass through. */
    for( int i = 0; i < 3; i++ )
    {
        struct TbItem* item = place(
            b,
            dragon,
            20 + 2.6f * cosf((float)i * TAU / 3),
            20 + 2.6f * sinf((float)i * TAU / 3),
            i * 683);
        item->depth_tested = true;
        item->tile_x -= 2;
        item->tile_z -= 2;
        item->size = 5;
    }
    for( int i = 0; i < 46; i++ )
    {
        float const angle = between(b, 0, TAU), r = between(b, 2, 12);
        struct TbItem* item =
            place(b, crystal[i & 3], 20 + r * cosf(angle), 20 + r * sinf(angle), pick(b, 2048));
        item->depth_tested = true;
    }
    for( int i = 0; i < 60; i++ )
    {
        float const x = between(b, 3, 37), z = between(b, 3, 37);
        place(b, kit.rock[i % 3], x, z, pick(b, 2048));
    }
    for( int i = 0; i < 12; i++ )
    {
        float const angle = (float)i * TAU / 12;
        place_mover(
            b,
            kit.person[i % 3 ? TB_PERSON_KNIGHT : TB_PERSON_WIZARD],
            20 + 7 * cosf(angle),
            20 + 7 * sinf(angle),
            512 - (int)(angle * 2048 / TAU));
    }
}

static void
build_editor(struct TbBuilder* b)
{
    build_village(b);
    b->scene->mode = TB_SCENE_PARALLEL;
}

static void
build_icons(struct TbBuilder* b)
{
    struct TbKit kit;
    struct TbMesh* m = b->mesh;
    b->scene->tiles = 1;
    b->scene->mode = TB_SCENE_ICONS;
    add_camera(b, 0.5f, 0.5f, 0, 160, 0);
    make_kit(b, &kit);
    keep(b, tb_model_fountain(m));
    keep(b, tb_model_signpost(m));
    keep(b, tb_model_hay(m));
    keep(b, tb_model_cow(m, true));
    keep(b, tb_model_chicken(m));
    keep(b, tb_model_dragon(m));
    for( int i = 0; i < 4; i++ )
    {
        keep(b, tb_model_stall(m, i));
        keep(b, tb_model_crystal(m, TB_HUE(i * 14, 6)));
    }
    /* Every model at six turns, one to a cell. */
    for( int turn = 0; turn < 6; turn++ )
        for( int i = 0; i < b->scene->model_count; i++ )
            add_item(b, b->scene->models[i], TB_ITEM_SCENERY)->yaw = turn * 341;
}

#include "tb_scene_places.u.c"

static const struct
{
    const char* name;
    const char* stresses;
    bool realistic;
    void (*build)(struct TbBuilder*);
} g_scenes[TB_SCENE_COUNT] = {
    { "village", "the everyday mix",                              true,  build_village },
    { "forest",  "small gouraud and keyed faces, mid-size sorts", false, build_forest  },
    { "vista",   "four-vertex models: fixed cost per model",      false, build_vista   },
    { "hall",    "large textured walls, near-plane clipping",     false, build_hall    },
    { "marsh",   "keyed textures and translucent faces",          false, build_marsh   },
    { "crowd",   "characters: large sorts, one-pixel spans",      true,  build_crowd   },
    { "shrine",  "HD materials, all four mappings",               false, build_shrine  },
    { "lair",    "models passing through each other",             false, build_lair    },
    { "editor",  "parallel projection",                           false, build_editor  },
    { "icons",   "single models at icon size",                    false, build_icons   },
    { "falls",     "translucent foam over textured water",        true,  build_falls     },
    { "fortis",    "a market: bricks one by one, long sorts",     true,  build_fortis    },
    { "fortis2",   "streets of the same, walls hiding walls",     true,  build_fortis2   },
    { "ardougne",  "timber fronts, stalls, a market crowd",       true,  build_ardougne  },
    { "elven",     "very large models, clear crystal",            true,  build_elven     },
    { "courtyard", "stone textures close to the lens",            true,  build_courtyard },
    { "swamp",     "small smooth organic shapes",                 true,  build_swamp     },
};

const char*
tb_scene_name(int index)
{
    assert(index >= 0);
    assert(index < TB_SCENE_COUNT);
    return g_scenes[index].name;
}

int
tb_scene_find(const char* name)
{
    assert(name);
    for( int i = 0; i < TB_SCENE_COUNT; i++ )
        if( strcmp(name, g_scenes[i].name) == 0 )
            return i;
    return -1;
}

static void
make_materials(
    struct TbScene* s,
    const struct TbTextures* textures)
{
    for( int i = 0; i < TB_TEXTURE_COUNT; i++ )
    {
        struct ToriDraw_HDMaterial* m = &s->materials[i];
        m->gate = tb_texture_has_holes(i) ? TORIDRAW_HD_GATE_TRANS
                  : i % 3 == 2            ? TORIDRAW_HD_GATE_ALPHA
                                          : TORIDRAW_HD_GATE_OPAQUE;
        m->texels = m->gate == TORIDRAW_HD_GATE_TRANS   ? textures->keyed[i]
                    : m->gate == TORIDRAW_HD_GATE_ALPHA ? textures->alpha[i]
                                                        : textures->opaque[i];
        m->width = TB_TEXTURE_SIZE;
        m->modulate = i & 1;
        m->texture_neutral = 128;
    }
}

struct TbScene*
tb_scene_new(
    int index,
    const struct TbTextures* textures)
{
    struct TbBuilder* b;
    struct TbScene* s;
    assert(textures);
    assert(index >= 0);
    assert(index < TB_SCENE_COUNT);
    b = calloc(1, sizeof(*b));
    assert(b);
    s = calloc(1, sizeof(*s));
    assert(s);
    s->name = g_scenes[index].name;
    s->stresses = g_scenes[index].stresses;
    s->realistic = g_scenes[index].realistic;
    b->scene = s;
    b->mesh = tb_mesh_new(0x1234567u);
    b->random = tb_mesh_random(b->mesh);
    g_scenes[index].build(b);
    make_materials(s, textures);
    tb_mesh_free(b->mesh);
    free(b);
    return s;
}

void
tb_scene_free(struct TbScene* scene)
{
    if( !scene )
        return;
    for( int i = 0; i < scene->model_count; i++ )
        tb_model_free(scene->models[i]);
    free(scene->models);
    free(scene->items);
    free(scene->heights);
    free(scene);
}

static int
compare_ints(
    const void* a,
    const void* b)
{
    int const x = *(const int*)a, y = *(const int*)b;
    return (x > y) - (x < y);
}

void
tb_scene_stats(
    const struct TbScene* scene,
    struct TbSceneStats* out)
{
    int* vertices;
    assert(scene);
    assert(out);
    assert(scene->item_count > 0);
    memset(out, 0, sizeof(*out));
    vertices = malloc((size_t)scene->item_count * sizeof(*vertices));
    assert(vertices);
    for( int i = 0; i < scene->item_count; i++ )
    {
        const struct ToriDraw_Model* m = scene->items[i].model;
        vertices[i] = m->vertex_count;
        out->models++;
        out->faces += m->face_count;
        out->four_vertex_models += m->vertex_count == 4;
        for( int f = 0; f < m->face_count; f++ )
        {
            bool const textured = m->face_textures && m->face_textures[f] >= 0;
            if( m->face_alphas && m->face_alphas[f] )
                out->translucent_faces++;
            if( textured )
                out->textured_faces++;
            else if( m->face_colors_c[f] == TORIDRAWHSL16_FLAT )
                out->flat_faces++;
            else
                out->gouraud_faces++;
        }
    }
    qsort(vertices, (size_t)scene->item_count, sizeof(*vertices), compare_ints);
    out->median_vertices = vertices[scene->item_count / 2];
    out->p99_vertices = vertices[scene->item_count - 1 - scene->item_count / 100];
    free(vertices);
}

static uint64_t
hash_bytes(
    uint64_t h,
    const void* data,
    size_t bytes)
{
    const uint8_t* p = data;
    for( size_t i = 0; i < bytes; i++ )
        h = (h ^ p[i]) * 1099511628211ULL;
    return h;
}

uint64_t
tb_scene_fingerprint(const struct TbScene* scene)
{
    uint64_t h = 14695981039346656037ULL;
    assert(scene);
    for( int i = 0; i < scene->model_count; i++ )
    {
        const struct ToriDraw_Model* m = scene->models[i];
        size_t const nv = (size_t)m->vertex_count, nf = (size_t)m->face_count;
        h = hash_bytes(h, m->vertices_x, nv * sizeof(*m->vertices_x));
        h = hash_bytes(h, m->vertices_y, nv * sizeof(*m->vertices_y));
        h = hash_bytes(h, m->vertices_z, nv * sizeof(*m->vertices_z));
        h = hash_bytes(h, m->face_indices_a, nf * sizeof(*m->face_indices_a));
        h = hash_bytes(h, m->face_colors_a, nf * sizeof(*m->face_colors_a));
        h = hash_bytes(h, m->face_colors_b, nf * sizeof(*m->face_colors_b));
        h = hash_bytes(h, m->face_colors_c, nf * sizeof(*m->face_colors_c));
    }
    for( int i = 0; i < scene->item_count; i++ )
    {
        const struct TbItem* it = &scene->items[i];
        int const place_[4] = { it->x, it->y, it->z, it->yaw };
        h = hash_bytes(h, place_, sizeof(place_));
    }
    return h;
}
