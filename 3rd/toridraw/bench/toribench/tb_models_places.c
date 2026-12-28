/*
 * Models for the scenes after real places (tb_scene_places.u.c). As with the
 * rest of the kit they are drawn from code: nothing here comes from the game's
 * files. What was taken from the game is proportion only: how many triangles
 * such a model has, and how they are shaded.
 */

#include "tb_models.h"

#include <assert.h>
#include <math.h>

#define TAU 6.28318530718f
#define RINGS(r) (int)(sizeof(r) / sizeof((r)[0])), (r)

#define MARBLE TB_HUE(44, 1)
#define LIMESTONE TB_HUE(7, 1)
#define BRICK TB_HUE(3, 1)
#define MORTAR TB_HUE(4, 1)
#define TIMBER TB_HUE(4, 3)
#define SCARLET TB_HUE(0, 6)
#define GOLD TB_HUE(7, 7)
#define LAPIS TB_HUE(37, 3)
#define BOTTLE TB_HUE(23, 5)
#define OCHRE TB_HUE(2, 4)
#define CRYSTAL TB_HUE(33, 3)
#define MIRE TB_HUE(26, 3)

static void
block(
    struct TbMesh* m, float x0, float x1, float y0, float y1, float z0, float z1, int hue,
    int light)
{
    tb_box(m, tb_vec(x0, y0, z0), tb_vec(x1, y1, z1), hue, light);
}

/** The same box, smooth-shaded: most of the game's masonry is, although each
 *  face is one colour, because its corners are its own. */
static void
slab(
    struct TbMesh* m, float x0, float x1, float y0, float y1, float z0, float z1, int hue,
    int light)
{
    float const c[5][4][3] = {
        { { x0, y0, z0 }, { x1, y0, z0 }, { x1, y1, z0 }, { x0, y1, z0 } },
        { { x0, y0, z1 }, { x0, y0, z0 }, { x0, y1, z0 }, { x0, y1, z1 } },
        { { x1, y0, z0 }, { x1, y0, z1 }, { x1, y1, z1 }, { x1, y1, z0 } },
        { { x0, y0, z1 }, { x1, y0, z1 }, { x1, y0, z0 }, { x0, y0, z0 } },
        { { x0, y1, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x0, y1, z1 } },
    };
    for( int f = 0; f < 5; f++ )
    {
        int v[4];
        for( int k = 0; k < 4; k++ )
            v[k] = tb_vertex(m, c[f][k][0], c[f][k][1], c[f][k][2]);
        tb_quad(m, v[0], v[1], v[2], v[3], hue, light);
    }
}

/** A flat triangle facing -z. */
static void
pennant(struct TbMesh* m, float x0, float x1, float top, float tip, float z, int hue, int light)
{
    float const middle = (x0 + x1) / 2;
    tb_sheet(
        m, tb_vec(x0, top, z), tb_vec(x1, top, z), tb_vec(middle, tip, z - 3),
        tb_vec(middle, tip, z - 3), hue, light);
}

/* ---- Fortis ------------------------------------------------------------ */

/** Brick by brick: that is what makes this city what it is to draw. */
static void
bricks(struct TbMesh* m, float x0, float x1, float top, float bottom, int hue, int light)
{
    struct TbRandom* const random = tb_mesh_random(m);
    int const courses = (int)((bottom - top) / 23);
    float const high = (bottom - top) / (float)courses;
    for( int c = 0; c < courses; c++ )
    {
        float const y = top + (float)c * high;
        float x = x0 - (c & 1 ? 17 : 0);
        while( x < x1 - 2 )
        {
            float const end = x + 34 < x1 ? x + 34 : x1;
            float const start = x < x0 ? x0 : x;
            /* One random number to a statement, throughout: the order arguments
             * are evaluated in is the compiler's, and scenes must not be. */
            float const out = tb_random_range(random, 0, 3);
            int const tone = (int)tb_random_range(random, -9, 9);
            if( end - start > 3 )
                slab(
                    m, start + 1, end - 1, y + 1, y + high - 1, -66 - out, -60, hue, light + tone);
            x += 34;
        }
    }
}

static void
shutters(struct TbMesh* m, float x, float top, float bottom)
{
    tb_mesh_priority(m, 2);
    block(m, x - 26, x + 26, top - 8, top, -72, -58, TIMBER, 26);
    block(m, x - 26, x + 26, bottom, bottom + 8, -76, -58, LIMESTONE, 84);
    tb_panel(
        m, tb_vec(x - 20, top, -61), tb_vec(x + 20, top, -61), tb_vec(x + 20, bottom, -61),
        tb_vec(x - 20, bottom, -61), LAPIS, 14);
    tb_mesh_priority(m, 3);
    for( int side = -1; side <= 1; side += 2 )
        for( int i = 0; i < 6; i++ )
        {
            float const y = top + (bottom - top) * (float)i / 6;
            float const a = x + (float)side * 13;
            block(m, a - 7, a + 7, y + 1, y + (bottom - top) / 6 - 2, -68, -62, TIMBER, 34 + i % 2 * 6);
        }
    tb_mesh_priority(m, 1);
}

struct ToriDraw_Model*
tb_model_fortis_wall(struct TbMesh* m, enum TbFortisWall kind)
{
    bool const plaster = kind == TB_FORTIS_PLASTER;
    float const top = -240;
    assert(kind < TB_FORTIS_COUNT);
    /* The backing is one big face behind many small ones, and faces are sorted by
     * their middles. Priorities settle it, as they do in the game's models: the
     * outside builds up from the backing, and the inside covers all of it. */
    tb_mesh_priority(m, 5);
    tb_panel(
        m, tb_vec(64, top, -52), tb_vec(-64, top, -52), tb_vec(-64, 0, -52), tb_vec(64, 0, -52),
        LIMESTONE, 58);
    tb_mesh_priority(m, 0);
    tb_panel(
        m, tb_vec(-64, top, -60), tb_vec(64, top, -60), tb_vec(64, 0, -60), tb_vec(-64, 0, -60),
        plaster ? OCHRE : MORTAR, plaster ? 26 : 52);
    tb_mesh_priority(m, 1);
    if( plaster )
    {
        /* Red clay: broad slabs, stepped at the top, with beam ends. */
        for( int i = 0; i < 4; i++ )
            for( int k = 0; k < 4; k++ )
                slab(
                    m, -64 + (float)k * 32, -33 + (float)k * 32, top + 24 + (float)i * 54,
                    top + 76 + (float)i * 54, -65 - (float)((i + k) % 3), -58, OCHRE,
                    27 + (i * 3 + k * 5) % 9);
        for( int i = 0; i < 5; i++ )
            tb_tube(
                m, tb_vec(-52 + (float)i * 26, top + 40, -86),
                tb_vec(-52 + (float)i * 26, top + 40, -56), 5, 5, 6, TIMBER, 30);
    }
    else
    {
        bool const door = kind == TB_FORTIS_DOOR, window = kind == TB_FORTIS_WINDOW;
        float const gap = door ? 30 : window ? 28 : 0;
        if( gap > 0 )
        {
            float const lintel = door ? -170.0f : -160.0f;
            bricks(m, -64, -gap, top + 52, -18, BRICK, 84);
            bricks(m, gap, 64, top + 52, -18, BRICK, 84);
            bricks(m, -gap, gap, top + 52, lintel, BRICK, 84);
            if( door )
            {
                for( int i = 0; i < 5; i++ )
                    block(
                        m, -28 + (float)i * 11.4f, -18 + (float)i * 11.4f, lintel, 0, -64, -58,
                        TIMBER, 28 + i % 2 * 7);
                block(m, -30, 30, -120, -110, -68, -62, TB_HUE(7, 2), 24);
                block(m, -30, 30, -44, -34, -68, -62, TB_HUE(7, 2), 24);
            }
            else
            {
                bricks(m, -gap, gap, -70, -18, BRICK, 84);
                shutters(m, 0, -156, -78);
            }
        }
        else
            bricks(m, -64, 64, top + 52, -18, BRICK, 84);
        block(m, -64, 64, -18, 0, -74, -58, LIMESTONE, 66);
        block(m, -64, 64, -24, -18, -70, -58, LIMESTONE, 76);
        /* The painted frieze: a wave and a zigzag. */
        tb_mesh_priority(m, 2);
        tb_panel(
            m, tb_vec(-64, top + 22, -69), tb_vec(64, top + 22, -69), tb_vec(64, top + 48, -69),
            tb_vec(-64, top + 48, -69), LAPIS, 50);
        tb_mesh_priority(m, 3);
        for( int i = 0; i < 8; i++ )
        {
            float const x = -64 + (float)i * 16;
            pennant(m, x, x + 16, top + 48, top + 32, -71, TB_HUE(3, 5), 48);
            pennant(m, x + 4, x + 12, top + 22, top + 32, -71, GOLD, 58);
        }
    }
    tb_mesh_priority(m, 6);
    block(m, -64, 64, top + 12, top + 22, -80, -52, LIMESTONE, 82);
    block(m, -64, 64, top, top + 12, -88, -50, LIMESTONE, 92);
    return tb_mesh_finish(m, false);
}

/** A tile of flat roof, tiled in half-round pantiles. */
struct ToriDraw_Model*
tb_model_fortis_roof(struct TbMesh* m, bool garden)
{
    for( int i = 0; i < 8; i++ )
    {
        float const x = -64 + (float)i * 16;
        struct TbVec const a = tb_vec(x, -240, 64), ridge = tb_vec(x + 8, -250, 64);
        struct TbVec const b = tb_vec(x + 16, -240, 64);
        tb_panel(
            m, a, ridge, tb_vec(x + 8, -250, -64), tb_vec(x, -240, -64), OCHRE, 34 + i % 3 * 3);
        tb_panel(
            m, ridge, b, tb_vec(x + 16, -240, -64), tb_vec(x + 8, -250, -64), OCHRE,
            44 + i % 2 * 4);
    }
    if( garden )
        for( int i = 0; i < 4; i++ )
            tb_clump(
                m, tb_vec(-36 + (float)(i % 2) * 70, -268, -30 + (float)(i / 2) * 64),
                tb_vec(24, 20, 24), 8, 5, TB_HUE(14, 5), 28, 0.2f, 10);
    return tb_mesh_finish(m, false);
}

/** Scalloped red cloth over a timber frame, edged with pennants. */
struct ToriDraw_Model*
tb_model_awning(struct TbMesh* m, int hue)
{
    int const across = 8, down = 5;
    float const half = 118;
    for( int side = -1; side <= 1; side += 2 )
        for( int end = -1; end <= 1; end += 2 )
        {
            float const x = (float)side * (half - 12), z = (float)end * 84;
            tb_tube(m, tb_vec(x, -196, z), tb_vec(x, 0, z), 8, 10, 8, SCARLET, 24);
            tb_tube(m, tb_vec(x, -204, z), tb_vec(x, -190, z), 13, 13, 8, BOTTLE, 22);
            tb_tube(m, tb_vec(x, -12, z), tb_vec(x, 0, z), 15, 17, 8, LIMESTONE, 70);
            tb_tube(
                m, tb_vec(x, -150, z), tb_vec(x - (float)side * 46, -196, z), 5, 5, 5, TIMBER, 28);
        }
    for( int i = 0; i <= 4; i++ )
        block(
            m, -half + 10 + (float)i * 54 - 4, -half + 10 + (float)i * 54 + 4, -206, -198, -92, 92,
            TIMBER, 26);
    for( int face = -1; face <= 1; face += 2 )
        for( int i = 0; i < across; i++ )
            for( int k = 0; k < down; k++ )
            {
                float const x0 = -half + 2 * half * (float)i / (float)across;
                float const x1 = -half + 2 * half * (float)(i + 1) / (float)across;
                float const t0 = (float)k / (float)down, t1 = (float)(k + 1) / (float)down;
                float const sag0 = 14 * sinf(t0 * TAU / 2), sag1 = 14 * sinf(t1 * TAU / 2);
                float const f = (float)face;
                tb_sheet(
                    m, tb_vec(x0, -268 + 62 * t0 + sag0, f * 104 * t0),
                    tb_vec(x1, -268 + 62 * t0 + sag0, f * 104 * t0),
                    tb_vec(x1, -268 + 62 * t1 + sag1, f * 104 * t1),
                    tb_vec(x0, -268 + 62 * t1 + sag1, f * 104 * t1), hue, 30 + k * 3 + i % 2 * 2);
            }
    tb_mesh_priority(m, 1);
    for( int i = 0; i < 9; i++ )
    {
        float const x = -half + (float)i * half * 2 / 9;
        pennant(m, x, x + half * 2 / 9, -206, -172, -106, GOLD, 62);
        pennant(m, x, x + half * 2 / 9, -206, -172, 106, GOLD, 56);
    }
    return tb_mesh_finish(m, false);
}

/** Laid out on trestles under an awning: jars, fruit, bolts of cloth. */
struct ToriDraw_Model*
tb_model_wares(struct TbMesh* m, int variant)
{
    struct TbRandom* const random = tb_mesh_random(m);
    static const int hues[5] = { TB_HUE(2, 6), TB_HUE(8, 6), TB_HUE(14, 6), TB_HUE(38, 5),
                                 TB_HUE(54, 4) };
    block(m, -92, 92, -66, -58, -34, 34, TIMBER, 36);
    for( int i = 0; i < 4; i++ )
        block(
            m, i & 1 ? 78 : -88, i & 1 ? 88 : -78, -58, 0, i & 2 ? 20 : -30, i & 2 ? 30 : -20,
            TIMBER, 24);
    for( int i = 0; i < 14; i++ )
    {
        float const x = -80 + (float)(i % 7) * 27, z = i < 7 ? -16.0f : 16.0f;
        int const hue = hues[(i + variant) % 5];
        if( (i + variant) % 3 == 0 )
        {
            struct TbRing const jar[] = {
                { -104, x, z, 6, 6 },  { -98, x, z, 5, 5 },   { -90, x, z, 11, 11 },
                { -78, x, z, 11, 11 }, { -66, x, z, 7, 7 },
            };
            tb_loft(m, 8, RINGS(jar), hue, 42, true);
        }
        else
            for( int k = 0; k < 3; k++ )
            {
                float const px = x + tb_random_range(random, -7, 7);
                float const pz = z + tb_random_range(random, -7, 7);
                tb_clump(
                    m, tb_vec(px, -72 - (float)k * 3, pz), tb_vec(7, 7, 7), 6, 4, hue, 46, 0, 6);
            }
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_cypress(struct TbMesh* m, int variant)
{
    float const s = 1 + 0.12f * (float)variant;
    struct TbRing const trunk[] = { { -80, 0, 0, 9, 9 }, { -20, 0, 0, 11, 11 }, { 0, 0, 0, 20, 19 } };
    tb_loft(m, 7, RINGS(trunk), TB_HUE(4, 3), 32, false);
    for( int i = 0; i < 6; i++ )
    {
        float const t = (float)i / 5;
        float const r = (44 - 26 * t) * s;
        tb_clump(
            m, tb_vec(0, -96 - 74 * (float)i * s, 0), tb_vec(r, 62 * s, r), 9, 5,
            TB_HUE(12 + (i & 1), 3), 24 + i * 2, 0.24f, 9);
    }
    return tb_mesh_finish(m, false);
}

/** Fluted, with a leafy capital. */
struct ToriDraw_Model*
tb_model_column(struct TbMesh* m, float height)
{
    int const flutes = 16;
    for( int i = 0; i < flutes; i++ )
    {
        float const a = (float)i * TAU / (float)flutes, b = (float)(i + 1) * TAU / (float)flutes;
        float const r0 = i & 1 ? 21.0f : 24.0f, r1 = i & 1 ? 24.0f : 21.0f;
        for( int k = 0; k < 4; k++ )
        {
            float const y0 = -height + (height - 26) * (float)k / 4;
            float const y1 = -height + (height - 26) * (float)(k + 1) / 4;
            tb_panel(
                m, tb_vec(r1 * cosf(b), y0, r1 * sinf(b)), tb_vec(r0 * cosf(a), y0, r0 * sinf(a)),
                tb_vec(r0 * cosf(a), y1, r0 * sinf(a)), tb_vec(r1 * cosf(b), y1, r1 * sinf(b)),
                LIMESTONE, 78 + i % 2 * 8);
        }
        if( i % 2 == 0 )
            tb_sheet(
                m, tb_vec(38 * cosf(b), -height - 34, 38 * sinf(b)),
                tb_vec(38 * cosf(a), -height - 34, 38 * sinf(a)),
                tb_vec(24 * cosf(a), -height + 4, 24 * sinf(a)),
                tb_vec(24 * cosf(b), -height + 4, 24 * sinf(b)), BOTTLE, 26);
    }
    block(m, -40, 40, -height - 48, -height - 34, -40, 40, LIMESTONE, 90);
    block(m, -34, 34, -26, -12, -34, 34, LIMESTONE, 84);
    block(m, -42, 42, -12, 0, -42, 42, LIMESTONE, 74);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_balustrade(struct TbMesh* m)
{
    block(m, -64, 64, -88, -76, -12, 12, LIMESTONE, 84);
    block(m, -64, 64, -14, 0, -14, 14, LIMESTONE, 70);
    for( int i = 0; i < 5; i++ )
    {
        float const x = -51 + (float)i * 25.5f;
        struct TbRing const post[] = {
            { -76, x, 0, 8, 8 },  { -68, x, 0, 5, 5 },  { -48, x, 0, 6, 6 },
            { -32, x, 0, 10, 10 }, { -22, x, 0, 6, 6 }, { -14, x, 0, 9, 9 },
        };
        tb_loft(m, 8, RINGS(post), LIMESTONE, 78, false);
    }
    return tb_mesh_finish(m, false);
}

/* ---- Prifddinas -------------------------------------------------------- */

/** A six-sided shard, clear enough to see through. */
static void
shard(
    struct TbMesh* m, struct TbVec foot, struct TbVec lean, float radius, float height, int hue,
    int light, int transparency)
{
    struct TbRing const rings[] = {
        { foot.y - height, foot.x + lean.x, foot.z + lean.z, 1, 1 },
        { foot.y - height * 0.62f, foot.x + lean.x * 0.62f, foot.z + lean.z * 0.62f, radius,
          radius },
        { foot.y - height * 0.2f, foot.x + lean.x * 0.2f, foot.z + lean.z * 0.2f, radius * 0.86f,
          radius * 0.86f },
        { foot.y, foot.x, foot.z, radius * 0.34f, radius * 0.34f },
    };
    tb_mesh_transparency(m, transparency);
    tb_loft(m, 6, RINGS(rings), hue, light, false);
    tb_mesh_transparency(m, 0);
}

/** The tree at the middle of the city, with a stair of slabs winding up it. */
struct ToriDraw_Model*
tb_model_crystal_tree(struct TbMesh* m)
{
    struct TbRing const trunk[] = {
        { -1500, 30, 10, 104, 100 }, { -1200, 24, 8, 112, 108 }, { -900, 14, 4, 122, 118 },
        { -600, 6, 0, 134, 130 },    { -340, 0, 0, 156, 150 },   { -150, 0, 0, 204, 196 },
        { -40, 0, 0, 268, 260 },     { 4, 0, 0, 330, 322 },
    };
    tb_loft(m, 18, RINGS(trunk), TB_HUE(5, 2), 44, false);
    for( int i = 0; i < 9; i++ )
    {
        float const a = (float)i * TAU / 9;
        tb_tube(
            m, tb_vec(150 * cosf(a), -170, 150 * sinf(a)), tb_vec(390 * cosf(a), 6, 390 * sinf(a)),
            40, 14, 7, TB_HUE(5, 2), 38);
    }
    for( int i = 0; i < 30; i++ )
    {
        float const a = (float)i * 0.42f, y = -60 - (float)i * 44;
        float const c = cosf(a), s = sinf(a);
        float const r0 = 150 + 30000 / (300 - y), r1 = r0 + 132;
        float const w0 = 0.2f * r0, w1 = 0.2f * r1;
        struct TbVec const in_a = tb_vec(r0 * c + s * w0, y, r0 * s - c * w0);
        struct TbVec const in_b = tb_vec(r0 * c - s * w0, y, r0 * s + c * w0);
        struct TbVec const out_a = tb_vec(r1 * c + s * w1, y, r1 * s - c * w1);
        struct TbVec const out_b = tb_vec(r1 * c - s * w1, y, r1 * s + c * w1);
        struct TbVec const down = tb_vec(0, 26, 0);
#define LOWER(v) tb_vec((v).x + down.x, (v).y + down.y, (v).z + down.z)
        tb_panel(m, in_a, in_b, out_b, out_a, MARBLE, 106);
        tb_panel(m, out_a, out_b, LOWER(out_b), LOWER(out_a), MARBLE, 88);
        tb_panel(m, in_a, out_a, LOWER(out_a), LOWER(in_a), MARBLE, 78);
        tb_panel(m, out_b, in_b, LOWER(in_b), LOWER(out_b), MARBLE, 94);
        tb_panel(m, LOWER(in_b), LOWER(in_a), LOWER(out_a), LOWER(out_b), MARBLE, 60);
#undef LOWER
        shard(
            m, tb_vec((r0 + 66) * c, y - 2, (r0 + 66) * s), tb_vec(18 * c, 0, 18 * s), 19, 74,
            CRYSTAL, 92, i % 3 ? 90 : 0);
    }
    for( int i = 0; i < 16; i++ )
    {
        float const a = (float)i * 1.9f, y = -260 - (float)i * 70;
        float const r = 120 + 9000 / (200 - y);
        shard(
            m, tb_vec(r * cosf(a), y, r * sinf(a)), tb_vec(46 * cosf(a), 0, 46 * sinf(a)), 24, 150,
            CRYSTAL, 98, 70);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_elven_wall(struct TbMesh* m, bool arch)
{
    float const top = -300;
    tb_mesh_priority(m, 5);
    tb_panel(
        m, tb_vec(64, top, -40), tb_vec(-64, top, -40), tb_vec(-64, 0, -40), tb_vec(64, 0, -40),
        MARBLE, 60);
    tb_mesh_priority(m, 0);
    tb_panel(
        m, tb_vec(-64, top, -46), tb_vec(64, top, -46), tb_vec(64, 0, -46), tb_vec(-64, 0, -46),
        MARBLE, 58);
    tb_mesh_priority(m, 2);
    for( int side = -1; side <= 1; side += 2 )
    {
        float const x = (float)side * 52;
        struct TbRing const pilaster[] = {
            { top + 20, x, -58, 14, 12 }, { top + 40, x, -58, 9, 9 },  { -150, x, -58, 11, 10 },
            { -50, x, -58, 10, 10 },      { -28, x, -58, 14, 13 },     { 0, x, -58, 16, 14 },
        };
        tb_loft(m, 8, RINGS(pilaster), MARBLE, 88, false);
    }
    tb_mesh_priority(m, 1);
    for( int i = 0; i < 5; i++ )
        for( int k = 0; k < 3; k++ )
        {
            if( arch && k == 1 && i > 1 )
                continue;
            slab(
                m, -42 + (float)k * 28.5f, -15 + (float)k * 28.5f, top + 34 + (float)i * 50,
                top + 81 + (float)i * 50, -56, -46, MARBLE, 78 + (i + k) % 3 * 5);
        }
    tb_mesh_priority(m, 3);
    if( arch )
        for( int i = 0; i < 3; i++ )
            shard(
                m, tb_vec(-9 + (float)i * 9, -6, -54), tb_vec(0, 0, 0), 9, 130 + (float)(i & 1) * 40,
                TB_HUE(34 + i * 8, 5), 72, 80);
    tb_mesh_priority(m, 6);
    block(m, -64, 64, top + 8, top + 26, -70, -38, MARBLE, 84);
    block(m, -64, 64, top - 6, top + 8, -78, -36, MARBLE, 94);
    block(m, -64, 64, -24, 0, -70, -38, MARBLE, 84);
    for( int i = 0; i < 4; i++ )
        shard(
            m, tb_vec(-48 + (float)i * 32, top - 4, -56), tb_vec(0, 0, 0), 7,
            30 + (float)(i & 1) * 18, CRYSTAL, 96, 60);
    return tb_mesh_finish(m, false);
}

/** A clan banner in crystal: a tall hood round a glowing stone. */
struct ToriDraw_Model*
tb_model_elven_banner(struct TbMesh* m, int hue)
{
    struct TbRing const hood[] = {
        { -330, 0, 0, 6, 4 },    { -300, 0, 0, 34, 14 }, { -230, 0, 0, 44, 17 },
        { -130, 0, 0, 30, 14 },  { -60, 0, 0, 20, 12 },  { -26, 0, 0, 34, 24 },
        { 0, 0, 0, 44, 34 },
    };
    tb_loft(m, 10, RINGS(hood), hue, 60, true);
    tb_mesh_priority(m, 2);
    shard(m, tb_vec(0, -190, -17), tb_vec(0, 0, 0), 15, 92, hue, 96, 40);
    shard(m, tb_vec(0, -190, 17), tb_vec(0, 0, 0), 15, 92, hue, 96, 40);
    shard(m, tb_vec(0, -58, -14), tb_vec(0, 0, -4), 10, 46, CRYSTAL, 98, 40);
    return tb_mesh_finish(m, false);
}

/** A white planter with a shard standing in the leaves. */
struct ToriDraw_Model*
tb_model_planter(struct TbMesh* m, int variant)
{
    struct TbRandom* const random = tb_mesh_random(m);
    struct TbRing const pot[] = {
        { -104, 0, 0, 58, 58 }, { -92, 0, 0, 60, 60 }, { -84, 0, 0, 50, 50 },
        { -34, 0, 0, 44, 44 },  { -14, 0, 0, 52, 52 }, { 0, 0, 0, 54, 54 },
    };
    tb_loft(m, 8, RINGS(pot), MARBLE, 98, true);
    for( int i = 0; i < 18; i++ )
    {
        float const a = (float)i * TAU / 18 + tb_random_range(random, -0.2f, 0.2f);
        float const q = tb_random_range(random, 0.7f, 1.25f), c = cosf(a), s = sinf(a);
        struct TbVec const l = tb_vec(c * 42 * q - s * 13, -156 * q, s * 42 * q + c * 13);
        struct TbVec const r = tb_vec(c * 42 * q + s * 13, -156 * q, s * 42 * q - c * 13);
        tb_sheet(
            m, l, r, tb_vec(c * 8 + s * 4, -104, s * 8 - c * 4), tb_vec(c * 8 - s * 4, -104, s * 8 + c * 4),
            TB_HUE(13 + i % 3, 4), 26);
        tb_sheet(
            m, tb_vec(c * 88 * q, -118 * q, s * 88 * q), tb_vec(c * 88 * q, -118 * q, s * 88 * q), r, l,
            TB_HUE(13 + i % 3, 4), 33);
    }
    shard(m, tb_vec(0, -100, 0), tb_vec(6, 0, 4), 22, 210 + (float)variant * 30, CRYSTAL, 94, 70);
    shard(m, tb_vec(20, -100, 14), tb_vec(20, 0, 12), 13, 104, CRYSTAL, 98, 70);
    return tb_mesh_finish(m, false);
}

/** A tall house of the clans: a waisted drum under crystal petals. */
struct ToriDraw_Model*
tb_model_elven_tower(struct TbMesh* m, int hue)
{
    struct TbRing const drum[] = {
        { -900, 0, 0, 120, 120 }, { -860, 0, 0, 158, 158 }, { -820, 0, 0, 142, 142 },
        { -560, 0, 0, 126, 126 }, { -320, 0, 0, 138, 138 }, { -90, 0, 0, 158, 158 },
        { -60, 0, 0, 182, 182 },  { 0, 0, 0, 188, 188 },
    };
    tb_loft(m, 20, RINGS(drum), MARBLE, 88, true);
    for( int i = 0; i < 10; i++ )
    {
        float const a = (float)i * TAU / 10, c = cosf(a), s = sinf(a);
        tb_tube(
            m, tb_vec(146 * c, -830, 146 * s), tb_vec(172 * c, -60, 172 * s), 10, 15, 7, MARBLE, 88);
        shard(
            m, tb_vec(150 * c, -880, 150 * s), tb_vec(70 * c, 0, 70 * s), 34, 300, hue, 88, 80);
        shard(
            m, tb_vec(150 * c, -420, 150 * s), tb_vec(14 * c, 0, 14 * s), 20, 170, CRYSTAL, 90, 40);
    }
    shard(m, tb_vec(0, -900, 0), tb_vec(0, 0, 0), 80, 460, CRYSTAL, 98, 90);
    return tb_mesh_finish(m, false);
}

/* ---- Lumbridge --------------------------------------------------------- */

/** Courses of real stones over the texture, a wall walk and merlons. */
struct ToriDraw_Model*
tb_model_battlement(struct TbMesh* m, bool door)
{
    float const top = -400;
    tb_mesh_texture(m, TB_TEXTURE_STONE);
    for( int i = 0; i < 4; i++ )
    {
        float const y0 = top * (float)(4 - i) / 4, y1 = top * (float)(3 - i) / 4;
        if( !door || i < 2 )
            tb_panel(
                m, tb_vec(-64, y0, -64), tb_vec(64, y0, -64), tb_vec(64, y1, -64),
                tb_vec(-64, y1, -64), 0, 0);
        tb_panel(
            m, tb_vec(64, y0, -12), tb_vec(-64, y0, -12), tb_vec(-64, y1, -12), tb_vec(64, y1, -12),
            0, 0);
    }
    tb_panel(
        m, tb_vec(-64, top, -12), tb_vec(64, top, -12), tb_vec(64, top, -64), tb_vec(-64, top, -64),
        0, 0);
    tb_box(m, tb_vec(-60, top - 46, -66), tb_vec(-10, top, -50), 0, 0);
    tb_box(m, tb_vec(10, top - 46, -66), tb_vec(60, top, -50), 0, 0);
    tb_mesh_texture(m, -1);
    if( door )
    {
        tb_mesh_texture(m, TB_TEXTURE_PLANKS);
        tb_panel(
            m, tb_vec(-50, -200, -56), tb_vec(50, -200, -56), tb_vec(50, 0, -56), tb_vec(-50, 0, -56), 0,
            0);
        tb_mesh_texture(m, -1);
        for( int i = 0; i < 2; i++ )
            block(m, -50, 50, -170 + (float)i * 110, -158 + (float)i * 110, -62, -54, TB_HUE(6, 1), 20);
        block(m, -64, -50, -210, 0, -72, -40, LIMESTONE, 40);
        block(m, 50, 64, -210, 0, -72, -40, LIMESTONE, 40);
        block(m, -64, 64, -222, -200, -74, -40, LIMESTONE, 46);
    }
    else
    {
        block(m, -7, 7, -290, -210, -67, -60, LIMESTONE, 8);
        block(m, -18, 18, -266, -250, -67, -60, LIMESTONE, 8);
    }
    block(m, -64, 64, -20, 0, -74, -60, LIMESTONE, 38);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_gravestone(struct TbMesh* m, int variant)
{
    struct TbRing const mound[] = { { -12, 0, -40, 24, 50 }, { 0, 0, -40, 36, 64 } };
    tb_loft(m, 8, RINGS(mound), TB_HUE(8, 3), 26, true);
    if( variant & 1 )
    {
        block(m, -6, 6, -96, 0, 12, 24, LIMESTONE, 48);
        block(m, -26, 26, -76, -64, 12, 24, LIMESTONE, 54);
    }
    else
        for( int i = 0; i < 6; i++ )
        {
            float const a = (float)i * TAU / 12, b = (float)(i + 1) * TAU / 12;
            block(
                m, -24 * cosf(a / 2), 24 * cosf(a / 2), -58 - 24 * sinf(b), -58 - 24 * sinf(a), 12, 24,
                LIMESTONE, 46 + i);
        }
    block(m, -26, 26, -58, 0, 12, 24, LIMESTONE, 46);
    return tb_mesh_finish(m, false);
}

/* ---- The swamp --------------------------------------------------------- */

/** Bent and mossy, with a spray of long leaves at each branch's end. */
struct ToriDraw_Model*
tb_model_swamp_tree(struct TbMesh* m, int variant)
{
    struct TbRandom* const random = tb_mesh_random(m);
    float const bend = 34 + 14 * (float)(variant % 3);
    struct TbVec const fork = tb_vec(bend, -176, bend * 0.3f);
    tb_tube(m, tb_vec(bend * 0.4f, -84, 0), tb_vec(0, 6, 0), 17, 32, 9, MIRE, 16);
    tb_tube(m, fork, tb_vec(bend * 0.4f, -80, 0), 12, 18, 9, MIRE, 18);
    for( int i = 0; i < 5; i++ )
    {
        float const a = (float)i * TAU / 5 + (float)variant, c = cosf(a), s = sinf(a);
        tb_tube(m, tb_vec(c * 22, -26, s * 22), tb_vec(c * 84, 8, s * 84), 12, 5, 6, MIRE, 15);
    }
    for( int i = 0; i < 4; i++ )
    {
        float const a = (float)i * TAU / 4 + (float)variant * 0.7f;
        struct TbVec const end = tb_vec(
            fork.x + 78 * cosf(a), -250 - 34 * (float)(i & 1), fork.z + 78 * sinf(a));
        tb_tube(m, end, fork, 5, 10, 6, MIRE, 19);
        for( int k = 0; k < 9; k++ )
        {
            float const b = (float)k * TAU / 9 + tb_random_range(random, -0.2f, 0.2f);
            float const q = tb_random_range(random, 0.8f, 1.3f), c = cosf(b), s = sinf(b);
            struct TbVec const l =
                tb_vec(end.x + c * 40 * q - s * 11, end.y - 22, end.z + s * 40 * q + c * 11);
            struct TbVec const r =
                tb_vec(end.x + c * 40 * q + s * 11, end.y - 22, end.z + s * 40 * q - c * 11);
            struct TbVec const tip = tb_vec(end.x + c * 98 * q, end.y + 22, end.z + s * 98 * q);
            tb_sheet(m, l, r, end, end, TB_HUE(29, 4), 26);
            tb_sheet(m, tip, tip, r, l, TB_HUE(29, 4), 33);
        }
    }
    return tb_mesh_finish(m, false);
}

/** Roots that arch out of the water and back into it. */
struct ToriDraw_Model*
tb_model_swamp_roots(struct TbMesh* m, int variant)
{
    for( int r = 0; r < 4; r++ )
    {
        float const turn = (float)r * 1.7f + (float)variant, c = cosf(turn), s = sinf(turn);
        float const x = 30 * cosf((float)r * 2.2f), z = 30 * sinf((float)r * 2.2f);
        float const span = 58 + 12 * (float)r, high = 74 - 9 * (float)r;
        for( int i = 0; i < 6; i++ )
        {
            float const a = (float)i * TAU / 12, b = (float)(i + 1) * TAU / 12;
            tb_tube(
                m, tb_vec(x - c * span * cosf(b), 14 - high * sinf(b), z - s * span * cosf(b)),
                tb_vec(x - c * span * cosf(a), 14 - high * sinf(a), z - s * span * cosf(a)), 9, 9, 7,
                MIRE, 17);
        }
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_lilies(struct TbMesh* m)
{
    for( int i = 0; i < 7; i++ )
    {
        float const a = (float)i * 2.4f, r = 10 + (float)i * 7, x = r * cosf(a), z = r * sinf(a);
        for( int k = 0; k < 7; k++ )
        {
            float const p = (float)k * TAU / 8, q = (float)(k + 1) * TAU / 8;
            tb_panel(
                m, tb_vec(x, -4, z), tb_vec(x, -4, z), tb_vec(x + 15 * cosf(q), -3, z + 15 * sinf(q)),
                tb_vec(x + 15 * cosf(p), -3, z + 15 * sinf(p)), TB_HUE(15, 5), 36);
        }
        if( i % 3 == 0 )
            tb_clump(m, tb_vec(x, -10, z), tb_vec(7, 7, 7), 6, 4, TB_HUE(58, 4), 70, 0.2f, 8);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_frog(struct TbMesh* m)
{
    int const skin = TB_HUE(19, 6);
    tb_clump(m, tb_vec(0, -30, 6), tb_vec(34, 26, 42), 11, 7, skin, 26, 0.05f, 5);
    tb_clump(m, tb_vec(0, -42, -34), tb_vec(27, 17, 24), 10, 6, skin, 31, 0.04f, 4);
    for( int side = -1; side <= 1; side += 2 )
    {
        float const f = (float)side;
        tb_clump(m, tb_vec(f * 15, -58, -38), tb_vec(8, 8, 8), 7, 5, TB_HUE(9, 6), 52, 0, 0);
        tb_clump(m, tb_vec(f * 34, -20, 26), tb_vec(17, 18, 28), 8, 5, skin, 24, 0.05f, 4);
        tb_tube(m, tb_vec(f * 40, -16, 34), tb_vec(f * 58, 0, 4), 9, 5, 6, skin, 22);
        tb_tube(m, tb_vec(f * 24, -26, -26), tb_vec(f * 38, 0, -44), 8, 5, 6, skin, 26);
        for( int k = -1; k <= 1; k++ )
            tb_tube(
                m, tb_vec(f * 38, -1, -44), tb_vec(f * 38 + (float)k * 9, 0, -60), 3, 2, 4, skin, 28);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_rat(struct TbMesh* m)
{
    int const fur = TB_HUE(5, 2);
    tb_clump(m, tb_vec(0, -36, 14), tb_vec(27, 28, 48), 10, 7, fur, 34, 0.06f, 5);
    tb_clump(m, tb_vec(0, -36, -40), tb_vec(17, 16, 28), 9, 6, fur, 38, 0.04f, 5);
    for( int side = -1; side <= 1; side += 2 )
    {
        float const f = (float)side;
        tb_clump(m, tb_vec(f * 13, -54, -28), tb_vec(8, 9, 4), 6, 4, TB_HUE(1, 3), 50, 0, 0);
        tb_tube(m, tb_vec(f * 17, -22, -20), tb_vec(f * 22, 0, -26), 6, 5, 5, fur, 32);
        tb_tube(m, tb_vec(f * 19, -22, 36), tb_vec(f * 24, 0, 40), 9, 6, 5, fur, 30);
    }
    for( int i = 0; i < 5; i++ )
        tb_tube(
            m, tb_vec(14 * sinf((float)(i + 1)), -14, 78 + (float)i * 17),
            tb_vec(14 * sinf((float)i), -16, 60 + (float)i * 17), 3, 4, 5, TB_HUE(1, 3), 46);
    return tb_mesh_finish(m, false);
}

/* ---- The falls --------------------------------------------------------- */

/** Spray where a fall lands: bubbles, each seen through the others. */
struct ToriDraw_Model*
tb_model_foam(struct TbMesh* m, int count)
{
    struct TbRandom* const random = tb_mesh_random(m);
    for( int i = 0; i < count; i++ )
    {
        float const x = tb_random_range(random, -78, 78);
        float const rise = tb_random_range(random, 0, 1);
        float const r = tb_random_range(random, 5, 17) * (1.15f - rise * 0.5f);
        tb_mesh_transparency(m, 90 + (int)(rise * 100));
        tb_clump(
            m, tb_vec(x, -6 - rise * rise * 120, tb_random_range(random, -40, 40)), tb_vec(r, r, r), 7,
            5, TB_HUE(36, 1), 104, 0.05f, 6);
    }
    tb_mesh_transparency(m, 0);
    return tb_mesh_finish(m, false);
}

/** A tile's width of falling water: a sheet that bends over the lip, and loose
 *  white strands before it. */
struct ToriDraw_Model*
tb_model_falls(struct TbMesh* m, float height, int variant)
{
    struct TbRandom* const random = tb_mesh_random(m);
    int const down = 8;
    tb_mesh_texture(m, TB_TEXTURE_RIVER);
    for( int k = 0; k < down; k++ )
        for( int i = 0; i < 2; i++ )
        {
            float const t0 = (float)k / (float)down, t1 = (float)(k + 1) / (float)down;
            float const x0 = -64 + (float)i * 64;
            float const y0 = -height * (1 - t0 * t0), y1 = -height * (1 - t1 * t1);
            float const z0 = 18 - 58 * t0, z1 = 18 - 58 * t1;
            tb_panel(
                m, tb_vec(x0, y0, z0), tb_vec(x0 + 64, y0, z0), tb_vec(x0 + 64, y1, z1),
                tb_vec(x0, y1, z1), 0, 0);
        }
    tb_mesh_texture(m, -1);
    tb_mesh_priority(m, 1);
    for( int i = 0; i < 16; i++ )
    {
        /* Thin, broken, wider as they fall. */
        float const x = -62 + (float)((i * 37 + variant * 13) % 124);
        float const wide = tb_random_range(random, 0.8f, 2.6f);
        float const from = tb_random_range(random, 0, 0.7f);
        float const length = tb_random_range(random, 0.16f, 0.42f);
        float const to = from + length > 1 ? 1 : from + length;
        float const sway = tb_random_range(random, -3, 3);
        tb_mesh_transparency(m, 120 + i * 7 % 90);
        for( int k = 0; k < 2; k++ )
        {
            float const t0 = from + (to - from) * (float)k / 2;
            float const t1 = from + (to - from) * (float)(k + 1) / 2;
            float const y0 = -height * (1 - t0 * t0), y1 = -height * (1 - t1 * t1);
            float const z0 = 14 - 60 * t0, z1 = 14 - 60 * t1;
            float const w0 = k ? wide * 1.6f : wide * 0.3f, w1 = k ? wide * 0.6f : wide * 1.6f;
            float const x0 = x + sway * (float)k, x1 = x + sway * (float)(k + 1);
            tb_panel(
                m, tb_vec(x0 - w0, y0, z0), tb_vec(x0 + w0, y0, z0), tb_vec(x1 + w1, y1, z1),
                tb_vec(x1 - w1, y1, z1), TB_HUE(37, 1), 100);
        }
    }
    tb_mesh_transparency(m, 0);
    return tb_mesh_finish(m, false);
}

/** A heap of boulders. */
struct ToriDraw_Model*
tb_model_boulders(struct TbMesh* m, int count, float reach)
{
    struct TbRandom* const random = tb_mesh_random(m);
    for( int i = 0; i < count; i++ )
    {
        float const a = tb_random_range(random, 0, TAU), d = reach * sqrtf(tb_random_range(random, 0, 1));
        float const r = tb_random_range(random, 14, 36) * (1.3f - d / reach * 0.6f);
        tb_clump(
            m, tb_vec(d * cosf(a), -r * 0.4f, d * sinf(a)), tb_vec(r * 1.2f, r, r), 7, 5, TB_HUE(5, 4),
            25, 0.22f, 8);
    }
    return tb_mesh_finish(m, false);
}

/* ---- On the ground ----------------------------------------------------- */

/** Scuffs, chips and pebbles: the little marks the game scatters on bare
 *  ground. Flat, and a shade off the ground's own colour. */
struct ToriDraw_Model*
tb_model_scuffs(struct TbMesh* m, int hue, int light)
{
    struct TbRandom* const random = tb_mesh_random(m);
    for( int i = 0; i < 9; i++ )
    {
        float const x = tb_random_range(random, -52, 52);
        float const z = tb_random_range(random, -52, 52);
        float const size = tb_random_range(random, 3, 9);
        float const turn = tb_random_range(random, 0, TAU);
        float const c = size * cosf(turn), s = size * sinf(turn);
        int const a = tb_vertex(m, x + c, -1, z + s);
        int const b = tb_vertex(m, x + s, -1, z - c);
        int const d = tb_vertex(m, x - c * 0.6f, -1 - (float)(i & 1) * 3, z - s);
        tb_face(m, a, b, d, hue, light + i % 3 * 3);
    }
    return tb_mesh_finish(m, false);
}

/** Blades of grass, standing. */
struct ToriDraw_Model*
tb_model_grass(struct TbMesh* m, int hue, int light)
{
    struct TbRandom* const random = tb_mesh_random(m);
    for( int i = 0; i < 12; i++ )
    {
        float const x = tb_random_range(random, -44, 44);
        float const z = tb_random_range(random, -44, 44);
        float const high = tb_random_range(random, 16, 38);
        float const lean = tb_random_range(random, -11, 11);
        tb_sheet(
            m, tb_vec(x + lean, -high, z), tb_vec(x + lean + 1, -high, z), tb_vec(x + 3, 0, z),
            tb_vec(x - 3, 0, z), hue, light + i % 4 * 2);
    }
    return tb_mesh_finish(m, false);
}

/** A long banner on a wall: outside facing -z, like the walls. */
struct ToriDraw_Model*
tb_model_wall_banner(struct TbMesh* m, int hue)
{
    tb_tube(m, tb_vec(-22, -214, -74), tb_vec(22, -214, -74), 3, 3, 6, TIMBER, 26);
    tb_sheet(
        m, tb_vec(-17, -210, -76), tb_vec(17, -210, -76), tb_vec(17, -140, -78),
        tb_vec(-17, -140, -78), hue, 40);
    pennant(m, -17, 17, -140, -116, -78, hue, 36);
    tb_mesh_priority(m, 1);
    pennant(m, -10, 10, -192, -160, -80, GOLD, 62);
    return tb_mesh_finish(m, false);
}
