/* Props and buildings. Buildings are assembled from one-tile pieces, as the
 * game's are, so the world painter has walls and roofs to order. */

#include "tb_models.h"

#include <assert.h>
#include <math.h>

#define WOOD TB_HUE(4, 3)
#define BOARD TB_HUE(5, 3)
#define GREY TB_HUE(8, 0)
#define IRON TB_HUE(36, 1)
#define GOLD TB_HUE(7, 6)
#define CRIMSON TB_HUE(0, 6)
#define PLASTER TB_HUE(7, 2)
#define GLASS TB_HUE(37, 4)
#define TAU 6.28318530718f

#define RINGS(rings) ((int)(sizeof(rings) / sizeof((rings)[0]))), (rings)

/* A box by its x, y and z ranges. */
static void
box(struct TbMesh* m,
    float x0,
    float x1,
    float y0,
    float y1,
    float z0,
    float z1,
    int hue,
    int light)
{
    tb_box(m, tb_vec(x0, y0, z0), tb_vec(x1, y1, z1), hue, light);
}

/* An upright panel facing -z. */
static void
front(
    struct TbMesh* m,
    float x0,
    float x1,
    float y0,
    float y1,
    float z,
    int hue,
    int light)
{
    tb_panel(
        m, tb_vec(x0, y0, z), tb_vec(x1, y0, z), tb_vec(x1, y1, z), tb_vec(x0, y1, z), hue, light);
}

/* The same, facing +z. */
static void
back(
    struct TbMesh* m,
    float x0,
    float x1,
    float y0,
    float y1,
    float z,
    int hue,
    int light)
{
    tb_panel(
        m, tb_vec(x1, y0, z), tb_vec(x0, y0, z), tb_vec(x0, y1, z), tb_vec(x1, y1, z), hue, light);
}

static void
textured_box(
    struct TbMesh* m,
    int texture,
    float x0,
    float x1,
    float y0,
    float y1,
    float z0,
    float z1)
{
    tb_mesh_texture(m, texture);
    box(m, x0, x1, y0, y1, z0, z1, 0, 0);
    tb_mesh_texture(m, -1);
}

/* ---- Props ------------------------------------------------------------- */

struct ToriDraw_Model*
tb_model_barrel(struct TbMesh* m)
{
    static const struct TbRing staves[] = {
        { -84, 0, 0, 25, 25 },
        { -66, 0, 0, 30, 30 },
        { -42, 0, 0, 32, 32 },
        { -18, 0, 0, 30, 30 },
        { 0,   0, 0, 25, 25 }
    };
    tb_loft(m, 10, RINGS(staves), TB_HUE(4, 4), 32, true);
    for( int k = 0; k < 2; k++ )
    {
        float const y = k ? -20 : -70;
        struct TbRing const hoop[] = {
            { y - 5, 0, 0, 31, 31 },
            { y + 4, 0, 0, 32, 32 }
        };
        tb_loft(m, 10, RINGS(hoop), IRON, 34, false);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_crate(struct TbMesh* m)
{
    textured_box(m, TB_TEXTURE_PLANKS, -38, 38, -76, 0, -38, 38);
    for( int s = -1; s <= 1; s += 2 )
    {
        float const e = (float)s * 38;
        for( int q = -1; q <= 1; q += 2 )
        {
            float const f = (float)q * 38;
            box(m, e - 5, e + 5, -78, 0, f - 5, f + 5, WOOD, 26);
        }
        box(m, -38, 38, -79, -68, e - 4, e + 4, WOOD, 30);
        box(m, e - 4, e + 4, -79, -68, -38, 38, WOOD, 30);
        box(m, -38, 38, -9, 0, e - 4, e + 4, WOOD, 24);
        box(m, e - 4, e + 4, -9, 0, -38, 38, WOOD, 24);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_hay(struct TbMesh* m)
{
    tb_tube(m, tb_vec(-46, -36, 0), tb_vec(46, -36, 0), 36, 36, 11, TB_HUE(8, 5), 50);
    for( int i = -1; i <= 1; i += 2 )
        tb_tube(
            m,
            tb_vec((float)i * 22 - 3, -36, 0),
            tb_vec((float)i * 22 + 3, -36, 0),
            37.5f,
            37.5f,
            11,
            TB_HUE(6, 4),
            28);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_fence(struct TbMesh* m)
{
    box(m, -62, -52, -84, 0, -5, 5, WOOD, 34);
    box(m, -2, 8, -80, 0, -5, 5, WOOD, 32);
    box(m, -64, 66, -70, -59, -3, 3, BOARD, 40);
    box(m, -64, 66, -42, -31, -3, 3, BOARD, 36);
    return tb_mesh_finish(m, false);
}

/* A garden trellis: one quad each side of a texture that is mostly holes. */
struct ToriDraw_Model*
tb_model_lattice(struct TbMesh* m)
{
    box(m, -64, -54, -150, 0, -5, 5, WOOD, 30);
    box(m, 54, 64, -150, 0, -5, 5, WOOD, 30);
    box(m, -64, 64, -156, -146, -6, 6, WOOD, 34);
    tb_mesh_texture(m, TB_TEXTURE_LATTICE);
    front(m, -54, 54, -146, 0, -1, 0, 0);
    back(m, -54, 54, -146, 0, 1, 0, 0);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_lamp(struct TbMesh* m)
{
    static const struct TbRing post[] = {
        { -196, 0, 0, 4,  4  },
        { -60,  0, 0, 5,  5  },
        { -40,  0, 0, 8,  8  },
        { -12,  0, 0, 9,  9  },
        { 0,    0, 0, 17, 17 }
    };
    static const struct TbRing pane[] = {
        { -240, 0, 0, 15, 15 },
        { -200, 0, 0, 10, 10 },
        { -196, 0, 0, 4,  4  }
    };
    static const struct TbRing lid[] = {
        { -266, 0, 0, 1,  1  },
        { -254, 0, 0, 8,  8  },
        { -244, 0, 0, 19, 19 },
        { -240, 0, 0, 18, 18 }
    };
    tb_loft(m, 7, RINGS(post), IRON, 20, true);
    tb_clump(m, tb_vec(0, -220, 0), tb_vec(6, 12, 6), 5, 4, TB_HUE(8, 7), 108, 0, 0);
    tb_mesh_transparency(m, 110);
    tb_loft(m, 4, RINGS(pane), TB_HUE(9, 5), 96, false);
    tb_mesh_transparency(m, 0);
    for( int i = 0; i < 4; i++ )
    {
        float const angle = ((float)i + 0.5f) * TAU / 4;
        float const c = cosf(angle), s = sinf(angle);
        tb_tube(
            m, tb_vec(15 * c, -240, 15 * s), tb_vec(10 * c, -200, 10 * s), 1.6f, 1.6f, 4, IRON, 16);
    }
    tb_loft(m, 4, RINGS(lid), IRON, 22, true);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_signpost(struct TbMesh* m)
{
    tb_tube(m, tb_vec(0, -176, 0), tb_vec(0, 0, 0), 6, 7, 6, WOOD, 32);
    for( int i = 0; i < 3; i++ )
    {
        float const y = -166 + (float)i * 30, s = i & 1 ? -1 : 1;
        int const light = 44 - i * 3;
        tb_sheet(
            m,
            tb_vec(s * -14, y, -8),
            tb_vec(s * 62, y + 3, -8),
            tb_vec(s * 62, y + 20, -8),
            tb_vec(s * -14, y + 22, -8),
            BOARD,
            light);
        tb_sheet(
            m,
            tb_vec(s * 62, y + 3, -8),
            tb_vec(s * 80, y + 11, -8),
            tb_vec(s * 80, y + 11, -8),
            tb_vec(s * 62, y + 20, -8),
            BOARD,
            light);
    }
    tb_clump(m, tb_vec(0, -180, 0), tb_vec(8, 7, 8), 6, 3, WOOD, 30, 0, 0);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_bench(struct TbMesh* m)
{
    textured_box(m, TB_TEXTURE_PLANKS, -56, 56, -46, -38, -18, 18);
    textured_box(m, TB_TEXTURE_PLANKS, -56, 56, -86, -52, 16, 20);
    for( int s = -1; s <= 1; s += 2 )
        box(m, (float)s * 46 - 5, (float)s * 46 + 5, -84, 0, -16, 18, IRON, 24);
    return tb_mesh_finish(m, false);
}

/* A quad between two radii of a twelve-sided drum. */
static void
drum_side(
    struct TbMesh* m,
    int i,
    int sides,
    float r0,
    float y0,
    float r1,
    float y1,
    int hue,
    int light)
{
    float const a = (float)i * TAU / (float)sides, b = (float)(i + 1) * TAU / (float)sides;
    tb_panel(
        m,
        tb_vec(r0 * cosf(a), y0, r0 * sinf(a)),
        tb_vec(r0 * cosf(b), y0, r0 * sinf(b)),
        tb_vec(r1 * cosf(b), y1, r1 * sinf(b)),
        tb_vec(r1 * cosf(a), y1, r1 * sinf(a)),
        hue,
        light);
}

static void
pool(
    struct TbMesh* m,
    float radius,
    float y,
    float ripple)
{
    int const sides = 12;
    int const centre = tb_vertex(m, 0, y - 1, 0);
    for( int i = 0; i < sides; i++ )
    {
        float const angle = (float)i * TAU / (float)sides;
        tb_vertex(m, radius * cosf(angle), y + (i & 1 ? ripple : 0), radius * sinf(angle));
    }
    for( int i = 0; i < sides; i++ )
        tb_face(
            m,
            centre,
            centre + 1 + (i + 1) % sides,
            centre + 1 + i,
            TB_HUE(36, 5),
            i & 1 ? 66 : 58);
}

struct ToriDraw_Model*
tb_model_fountain(struct TbMesh* m)
{
    static const struct TbRing pedestal[] = {
        { -176, 0, 0, 9,  9  },
        { -150, 0, 0, 11, 11 },
        { -128, 0, 0, 17, 17 },
        { -118, 0, 0, 13, 13 },
        { -70,  0, 0, 15, 15 },
        { -44,  0, 0, 20, 20 },
        { -34,  0, 0, 30, 30 },
        { -22,  0, 0, 32, 32 }
    };
    static const struct TbRing bowl[] = {
        { -136, 0, 0, 54, 54 },
        { -128, 0, 0, 56, 56 },
        { -116, 0, 0, 38, 38 },
        { -106, 0, 0, 14, 14 }
    };
    int const sides = 12, spray = TB_HUE(35, 3);
    for( int i = 0; i < sides; i++ )
    {
        drum_side(m, i, sides, 150, -14, 156, 0, GREY, 48);
        drum_side(m, i, sides, 136, -14, 150, -14, GREY, 60);
        drum_side(m, i, sides, 130, -50, 136, -14, GREY, 56);
        drum_side(m, i, sides, 110, -58, 138, -58, GREY, 74);
        drum_side(m, i, sides, 138, -58, 138, -50, GREY, 66);
        drum_side(m, i, sides, 110, -20, 110, -58, GREY, 40);
        drum_side(m, i, sides, 0, -22, 110, -22, TB_HUE(37, 3), 30);
    }
    tb_loft(m, 8, RINGS(pedestal), GREY, 62, true);
    tb_loft(m, 12, RINGS(bowl), GREY, 70, false);
    tb_mesh_transparency(m, 96);
    pool(m, 110, -43, 3);
    pool(m, 50, -133, 0);
    tb_mesh_transparency(m, 128);
    for( int i = 0; i < 8; i++ )
    {
        float const angle = ((float)i + 0.5f) * TAU / 8;
        float const c = cosf(angle), s = sinf(angle);
        tb_tube(m, tb_vec(c * 8, -178, s * 8), tb_vec(c * 22, -196, s * 22), 3, 4, 4, spray, 104);
        tb_tube(m, tb_vec(c * 22, -196, s * 22), tb_vec(c * 44, -136, s * 44), 4, 6, 4, spray, 100);
        tb_tube(m, tb_vec(c * 54, -134, s * 54), tb_vec(c * 74, -44, s * 74), 5, 8, 4, spray, 98);
    }
    tb_mesh_transparency(m, 0);
    tb_clump(m, tb_vec(0, -186, 0), tb_vec(9, 12, 9), 7, 5, GREY, 72, 0, 0);
    return tb_mesh_finish(m, false);
}

static void
stall_goods(
    struct TbMesh* m,
    int goods)
{
    struct TbRandom* random = tb_mesh_random(m);
    for( int row = 0; row < 3; row++ )
        for( int i = 0; i < 8; i++ )
        {
            float const x = -74 + (float)i * 21, z = -40 + (float)row * 24;
            if( goods == 0 )
            {
                float const jitter = tb_random_range(random, -2, 2);
                tb_clump(
                    m,
                    tb_vec(x + jitter, -95, z),
                    tb_vec(8, 8, 8),
                    6,
                    4,
                    i < 4 ? TB_HUE(0, 7) : TB_HUE(4, 7),
                    46,
                    0.03f,
                    0);
            }
            else if( goods == 1 )
                tb_tube(m, tb_vec(x - 7, -92, z - 8), tb_vec(x + 7, -92, z + 9), 5, 2, 5, IRON, 72);
            else if( goods == 2 && row < 2 )
                tb_tube(
                    m,
                    tb_vec(x, -104, z),
                    tb_vec(x, -88, z),
                    5,
                    7,
                    6,
                    i % 3 ? TB_HUE(i * 7 % 60, 6) : TB_HUE(8, 1),
                    44);
            else if( goods == 3 && row < 2 && i < 5 )
                tb_clump(
                    m,
                    tb_vec(-66 + (float)i * 33, -98, -32 + (float)row * 34),
                    tb_vec(14, 9, 9),
                    7,
                    4,
                    TB_HUE(5, 5),
                    46,
                    0,
                    6);
        }
}

struct ToriDraw_Model*
tb_model_stall(
    struct TbMesh* m,
    int goods)
{
    static const int dye[4] = { TB_HUE(0, 6), TB_HUE(42, 5), TB_HUE(21, 5), TB_HUE(8, 6) };
    assert(goods >= 0);
    assert(goods < 4);
    for( int s = -1; s <= 1; s += 2 )
        for( int q = -1; q <= 1; q += 2 )
        {
            float const x = (float)s * 84, z = (float)q * 48;
            box(m, x - 5, x + 5, q < 0 ? -196 : -232, 0, z - 5, z + 5, WOOD, 30);
        }
    textured_box(m, TB_TEXTURE_PLANKS, -92, 92, -88, -78, -58, 34);
    textured_box(m, TB_TEXTURE_PLANKS, -88, 88, -78, 0, -54, 30);
    for( int i = 0; i < 8; i++ )
    {
        float const x0 = -104 + (float)i * 26, x1 = x0 + 26, middle = x0 + 13;
        int const hue = i & 1 ? TB_HUE(8, 1) : dye[goods], light = i & 1 ? 96 : 40;
        tb_sheet(
            m,
            tb_vec(x0, -240, 60),
            tb_vec(x1, -240, 60),
            tb_vec(x1, -198, -74),
            tb_vec(x0, -198, -74),
            hue,
            light);
        tb_sheet(
            m,
            tb_vec(x0, -198, -74),
            tb_vec(x1, -198, -74),
            tb_vec(x1, -184, -76),
            tb_vec(x0, -184, -76),
            hue,
            light - 3);
        tb_sheet(
            m,
            tb_vec(x0, -184, -76),
            tb_vec(x1, -184, -76),
            tb_vec(middle, -174, -76),
            tb_vec(middle, -174, -76),
            hue,
            light - 3);
    }
    stall_goods(m, goods);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_bridge(
    struct TbMesh* m,
    int rail)
{
    for( int i = 0; i < 6; i++ )
    {
        float const x = -64 + (float)i * 21.4f;
        box(m, x + 1, x + 20, -8 + (float)(i & 1) * 2, 2, -64, 64, BOARD, 36 + i * 5 % 9);
    }
    if( rail )
    {
        float const z = rail > 0 ? 58 : -58;
        box(m, -64, 64, -76, -66, z - 4, z + 4, WOOD, 34);
        for( int s = -1; s <= 1; s += 2 )
            box(m, (float)s * 52 - 6, (float)s * 52 + 6, -88, 0, z - 6, z + 6, WOOD, 30);
    }
    return tb_mesh_finish(m, false);
}

/* ---- Houses ------------------------------------------------------------ */

#define WALL_TOP -240.0f
#define WALL_Z -62.0f

/* Face priorities for a wall: each thing nailed to it draws after it. */
enum
{
    LAYER_WALL,
    LAYER_RECESS,
    LAYER_GLASS,
    LAYER_FRAME,
    LAYER_TIMBER,
};

/* Two rows of panels, so a textured wall has the game's density of faces. */
static void
wall_skin(
    struct TbMesh* m,
    float x0,
    float x1,
    float y0,
    float y1,
    bool stone)
{
    float const middle = (y0 + y1) / 2;
    tb_mesh_texture(m, stone ? TB_TEXTURE_STONE : -1);
    if( stone && y1 - y0 > 100 )
    {
        front(m, x0, x1, y0, middle, WALL_Z, PLASTER, 82);
        front(m, x0, x1, middle, y1, WALL_Z, PLASTER, 82);
    }
    else
        front(m, x0, x1, y0, y1, WALL_Z, PLASTER, 82);
    tb_mesh_texture(m, -1);
}

static void
wall_window(
    struct TbMesh* m,
    bool stone)
{
    float const w = 30, top = -172, sill = -92, z = WALL_Z;
    int const hue = stone ? GREY : WOOD, light = stone ? 70 : 26;
    wall_skin(m, -64, 64, WALL_TOP, top, stone);
    wall_skin(m, -64, 64, sill, 0, stone);
    wall_skin(m, -64, -w, top, sill, stone);
    wall_skin(m, w, 64, top, sill, stone);
    tb_mesh_priority(m, LAYER_RECESS);
    front(m, -w, w, top, sill, z + 12, TB_HUE(38, 2), 14);
    tb_mesh_priority(m, LAYER_GLASS);
    tb_mesh_transparency(m, 90);
    for( int i = 0; i < 4; i++ )
        front(
            m,
            i & 1 ? 0 : -w,
            i & 1 ? w : 0,
            i & 2 ? -132 : top,
            i & 2 ? sill : -132,
            z + 4,
            GLASS,
            62 - i * 2);
    tb_mesh_transparency(m, 0);
    tb_mesh_priority(m, LAYER_FRAME);
    box(m, -w - 7, w + 7, top - 8, top, z - 6, z + 4, hue, light);
    box(m, -w - 9, w + 9, sill, sill + 8, z - 11, z + 4, hue, light + 4);
    box(m, -w - 7, -w, top, sill, z - 5, z + 4, hue, light);
    box(m, w, w + 7, top, sill, z - 5, z + 4, hue, light);
    box(m, -2, 2, top, sill, z - 1, z + 4, WOOD, 20);
    box(m, -w, w, -134, -130, z - 1, z + 4, WOOD, 20);
    if( !stone )
        for( int s = -1; s <= 1; s += 2 )
        {
            float const x = s > 0 ? w + 8 : -w - 24;
            box(m, x, x + 16, top, sill, z - 5, z, TB_HUE(22, 4), 26);
        }
}

static void
wall_door(
    struct TbMesh* m,
    bool stone)
{
    float const w = 38, top = -196, z = WALL_Z;
    wall_skin(m, -64, 64, WALL_TOP, top, stone);
    wall_skin(m, -64, -w, top, 0, stone);
    wall_skin(m, w, 64, top, 0, stone);
    tb_mesh_priority(m, LAYER_RECESS);
    tb_mesh_texture(m, TB_TEXTURE_PLANKS);
    front(m, -w, w, top, 0, z + 4, 0, 0);
    tb_mesh_texture(m, -1);
    tb_mesh_priority(m, LAYER_FRAME);
    box(m, -w - 8, -w, top - 8, 0, z - 6, z + 4, WOOD, 24);
    box(m, w, w + 8, top - 8, 0, z - 6, z + 4, WOOD, 24);
    box(m, -w - 8, w + 8, top - 10, top, z - 7, z + 4, WOOD, 28);
    for( int i = 0; i < 2; i++ )
        box(m, -w, w - 14, -160 + (float)i * 100, -150 + (float)i * 100, z, z + 4, IRON, 24);
    tb_clump(m, tb_vec(w - 10, -92, z), tb_vec(4, 4, 4), 5, 3, GOLD, 54, 0, 0);
    box(m, -w - 14, w + 14, -7, 0, z - 30, z, GREY, 56);
}

static void
wall_timbers(
    struct TbMesh* m,
    enum TbWall kind)
{
    float const z = WALL_Z;
    bool const door = kind == TB_WALL_DOOR;
    tb_mesh_priority(m, LAYER_TIMBER);
    if( !door )
    {
        tb_mesh_texture(m, TB_TEXTURE_STONE);
        front(m, -65, 65, -44, 0, z - 5, 0, 0);
        tb_mesh_texture(m, -1);
        box(m, -65, 65, -56, -44, z - 4, z + 2, WOOD, 25);
    }
    box(m, -65, 65, -242, -228, z - 5, z + 2, WOOD, 25);
    box(m, -66, -56, WALL_TOP, -44, z - 5, z + 2, WOOD, 23);
    box(m, 56, 66, WALL_TOP, -44, z - 5, z + 2, WOOD, 23);
    if( door || kind == TB_WALL_WINDOW )
        return;
    box(m, -56, 56, -146, -136, z - 3, z + 2, WOOD, 26);
    box(m, -5, 5, -228, -56, z - 3, z + 2, WOOD, 24);
    if( kind == TB_WALL_BRACE )
        for( int s = -1; s <= 1; s += 2 )
        {
            float const x0 = s > 0 ? 6 : -15, x1 = s > 0 ? 46 : -56;
            tb_panel(
                m,
                tb_vec(x0, -136, z - 2),
                tb_vec(x0 + 9, -136, z - 2),
                tb_vec(x1 + 10, -56, z - 2),
                tb_vec(x1, -56, z - 2),
                WOOD,
                27);
        }
}

struct ToriDraw_Model*
tb_model_wall(
    struct TbMesh* m,
    enum TbWall kind)
{
    bool const stone = kind >= TB_WALL_STONE;
    assert(kind < TB_WALL_COUNT);
    if( kind == TB_WALL_WINDOW || kind == TB_WALL_STONE_WINDOW )
        wall_window(m, stone);
    else if( kind == TB_WALL_DOOR || kind == TB_WALL_STONE_DOOR )
        wall_door(m, stone);
    else
        wall_skin(m, -64, 64, WALL_TOP, 0, stone);
    tb_mesh_priority(m, LAYER_WALL);
    back(m, -64, 64, WALL_TOP, 0, WALL_Z + 10, PLASTER, 44);
    if( !stone )
        wall_timbers(m, kind);
    return tb_mesh_finish(m, false);
}

/* Height of a ridge roof above the eaves, `at` tiles in from the front. */
static float
roof_rise(
    float at,
    float depth)
{
    return 92.0f * (at < depth / 2 ? at : depth - at);
}

#define ROOF_OVERHANG 26.0f

struct ToriDraw_Model*
tb_model_roof(
    struct TbMesh* m,
    int tile,
    int depth,
    bool west_end,
    bool east_end,
    bool thatched)
{
    struct TbRandom* random = tb_mesh_random(m);
    float const x0 = west_end ? -84 : -64, x1 = east_end ? 84 : 64;
    int const strips = thatched ? 5 : 2, trim = thatched ? TB_HUE(6, 4) : WOOD;
    assert(tile >= 0);
    assert(tile < depth);
    for( int half = 0; half < 2; half++ )
    {
        float const a = (float)tile + (float)half * 0.5f, b = a + 0.5f;
        bool const front_slope = b <= (float)depth / 2;
        float ya = WALL_TOP - 8 - roof_rise(a, (float)depth);
        float yb = WALL_TOP - 8 - roof_rise(b, (float)depth);
        float za = -64 + (float)half * 64, zb = za + 64;
        if( a <= 0 )
        {
            za -= ROOF_OVERHANG;
            ya += ROOF_OVERHANG * 92 / 128;
        }
        if( b >= (float)depth )
        {
            zb += ROOF_OVERHANG;
            yb += ROOF_OVERHANG * 92 / 128;
        }
        for( int i = 0; i < strips; i++ )
        {
            float const s0 = x0 + (x1 - x0) * (float)i / (float)strips;
            float const s1 = x0 + (x1 - x0) * (float)(i + 1) / (float)strips;
            int const light = 46 + (int)(tb_random(random) % 9);
            tb_mesh_texture(m, thatched ? -1 : TB_TEXTURE_ROOF);
            if( front_slope )
                tb_panel(
                    m,
                    tb_vec(s0, yb, zb),
                    tb_vec(s1, yb, zb),
                    tb_vec(s1, ya, za),
                    tb_vec(s0, ya, za),
                    TB_HUE(7, 4),
                    light);
            else
                tb_panel(
                    m,
                    tb_vec(s1, ya, za),
                    tb_vec(s0, ya, za),
                    tb_vec(s0, yb, zb),
                    tb_vec(s1, yb, zb),
                    TB_HUE(7, 4),
                    light);
            tb_mesh_texture(m, -1);
        }
        if( a <= 0 )
            front(m, x0, x1, ya, ya + 12, za, trim, 22);
        if( b >= (float)depth )
            back(m, x0, x1, yb, yb + 12, zb, trim, 22);
        if( west_end )
            tb_panel(
                m,
                tb_vec(x0, yb - 1, zb),
                tb_vec(x0, ya - 1, za),
                tb_vec(x0, ya + 15, za),
                tb_vec(x0, yb + 15, zb),
                WOOD,
                26);
        if( east_end )
            tb_panel(
                m,
                tb_vec(x1, ya - 1, za),
                tb_vec(x1, yb - 1, zb),
                tb_vec(x1, yb + 15, zb),
                tb_vec(x1, ya + 15, za),
                WOOD,
                26);
        if( fabsf(b - (float)depth / 2) < 0.01f )
            tb_tube(
                m,
                tb_vec(x0, yb - 2, zb),
                tb_vec(x1, yb - 2, zb),
                8,
                8,
                6,
                thatched ? trim : TB_HUE(2, 5),
                30);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_gable(
    struct TbMesh* m,
    int tile,
    int depth,
    bool west)
{
    for( int half = 0; half < 2; half++ )
    {
        float const a = (float)tile + (float)half * 0.5f, b = a + 0.5f;
        float const ya = WALL_TOP + 2 - roof_rise(a, (float)depth);
        float const yb = WALL_TOP + 2 - roof_rise(b, (float)depth);
        float const za = -64 + (float)half * 64, zb = za + 64, x = west ? -62 : 62;
        float const stud = west ? x - 3 : x + 3;
        tb_mesh_priority(m, LAYER_WALL);
        if( west )
            tb_panel(
                m,
                tb_vec(x, yb, zb),
                tb_vec(x, ya, za),
                tb_vec(x, WALL_TOP, za),
                tb_vec(x, WALL_TOP, zb),
                PLASTER,
                80);
        else
            tb_panel(
                m,
                tb_vec(x, ya, za),
                tb_vec(x, yb, zb),
                tb_vec(x, WALL_TOP, zb),
                tb_vec(x, WALL_TOP, za),
                PLASTER,
                80);
        tb_mesh_priority(m, LAYER_TIMBER);
        tb_sheet(
            m,
            tb_vec(stud, yb, zb - 4),
            tb_vec(stud, yb, zb + 4),
            tb_vec(stud, WALL_TOP, zb + 4),
            tb_vec(stud, WALL_TOP, zb - 4),
            WOOD,
            24);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_chimney(struct TbMesh* m)
{
    textured_box(m, TB_TEXTURE_STONE, -26, 26, -470, -236, -26, 26);
    box(m, -31, 31, -480, -468, -31, 31, GREY, 58);
    for( int s = -1; s <= 1; s += 2 )
    {
        float const x = (float)s * 13;
        struct TbRing const pot[] = {
            { -504, x, 0, 7, 7 },
            { -490, x, 0, 9, 9 },
            { -480, x, 0, 9, 9 }
        };
        tb_loft(m, 7, RINGS(pot), TB_HUE(3, 5), 34, true);
    }
    return tb_mesh_finish(m, false);
}

/* ---- The castle -------------------------------------------------------- */

static void
hanging_banner(
    struct TbMesh* m,
    float top,
    float z)
{
    int emblem;
    tb_sheet(
        m,
        tb_vec(-26, top, z),
        tb_vec(26, top, z),
        tb_vec(26, top + 158, z),
        tb_vec(-26, top + 158, z),
        CRIMSON,
        34);
    tb_sheet(
        m,
        tb_vec(-26, top + 158, z),
        tb_vec(26, top + 158, z),
        tb_vec(0, top + 188, z),
        tb_vec(0, top + 188, z),
        CRIMSON,
        34);
    box(m, -30, 30, top - 6, top + 2, z - 3, z + 3, GOLD, 50);
    tb_mesh_priority(m, 3);
    emblem = tb_vertex(m, 0, top + 50, z - 1);
    tb_vertex(m, 16, top + 76, z - 1);
    tb_vertex(m, 0, top + 106, z - 1);
    tb_vertex(m, -16, top + 76, z - 1);
    tb_quad(m, emblem, emblem + 1, emblem + 2, emblem + 3, GOLD, 60);
}

struct ToriDraw_Model*
tb_model_castle_wall(
    struct TbMesh* m,
    enum TbCastleWall kind)
{
    float const z = -64, top = -420, arch = -250;
    int const courses = 4;
    assert(kind < TB_CASTLE_COUNT);
    tb_mesh_texture(m, TB_TEXTURE_STONE);
    for( int i = 0; i < courses; i++ )
    {
        float const y0 = top * (float)(courses - i) / (float)courses;
        float const y1 = top * (float)(courses - 1 - i) / (float)courses;
        back(m, -64, 64, y0, y1, z + 56, 0, 0);
        if( kind != TB_CASTLE_GATE )
            front(m, -64, 64, y0, y1, z, 0, 0);
    }
    if( kind == TB_CASTLE_GATE )
        front(m, -64, 64, top, arch, z, 0, 0);
    box(m, -58, -14, top - 54, top, z - 8, z + 14, 0, 0);
    box(m, 14, 58, top - 54, top, z - 8, z + 14, 0, 0);
    tb_mesh_texture(m, -1);
    tb_mesh_priority(m, 1);
    box(m, -64, 64, top - 6, top + 10, z - 10, z + 58, GREY, 58);
    if( kind == TB_CASTLE_SLIT )
    {
        box(m, -6, 6, -300, -230, z - 1, z + 4, GREY, 8);
        box(m, -14, 14, -30, 0, z - 9, z, GREY, 46);
    }
    else if( kind == TB_CASTLE_BANNER )
    {
        tb_mesh_priority(m, 2);
        hanging_banner(m, -372, z - 7);
    }
    else
        for( int i = 0; i < 8; i++ )
        {
            float const x = -56 + (float)i * 16;
            tb_tube(m, tb_vec(x, arch, z + 20), tb_vec(x, -70, z + 20), 3, 3, 4, IRON, 24);
            if( i < 3 )
                box(m,
                    -64,
                    64,
                    -220 + (float)i * 50,
                    -213 + (float)i * 50,
                    z + 18,
                    z + 23,
                    IRON,
                    22);
        }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_tower(
    struct TbMesh* m,
    bool roofed)
{
    static const struct TbRing cone[] = {
        { -830, 0, 0, 2,   2   },
        { -720, 0, 0, 52,  52  },
        { -600, 0, 0, 112, 112 },
        { -574, 0, 0, 130, 130 }
    };
    int const sides = 12;
    float const r = 138, top = -560;
    for( int i = 0; i < sides; i++ )
    {
        tb_mesh_texture(m, TB_TEXTURE_STONE);
        for( int k = 0; k < 4; k++ )
            drum_side(m, i, sides, r, top * (float)(4 - k) / 4, r, top * (float)(3 - k) / 4, 0, 0);
        tb_mesh_texture(m, -1);
        drum_side(m, i, sides, r + 16, top - 10, r + 16, top + 16, GREY, 62);
        drum_side(m, i, sides, r + 16, top + 16, r, top + 40, GREY, 44);
        drum_side(m, i, sides, 20, top - 10, r + 16, top - 10, GREY, 50);
        if( i & 1 )
        {
            drum_side(m, i, sides, r + 16, top - 62, r + 16, top - 10, GREY, 60);
            drum_side(m, i, sides, r - 6, top - 62, r + 16, top - 62, GREY, 72);
            drum_side(m, i, sides, r - 6, top - 10, r - 6, top - 62, GREY, 40);
        }
        if( i % 3 == 0 )
        {
            float const angle = ((float)i + 0.5f) * TAU / (float)sides;
            float const c = cosf(angle), s = sinf(angle);
            float const out = r * cosf(TAU / 2 / (float)sides) + 2;
            tb_mesh_priority(m, 2);
            tb_panel(
                m,
                tb_vec(out * c + s * 7, -330, out * s - c * 7),
                tb_vec(out * c - s * 7, -330, out * s + c * 7),
                tb_vec(out * c - s * 7, -250, out * s + c * 7),
                tb_vec(out * c + s * 7, -250, out * s - c * 7),
                GREY,
                6);
            tb_mesh_priority(m, 0);
        }
    }
    if( roofed )
    {
        tb_loft(m, 12, RINGS(cone), TB_HUE(39, 4), 30, false);
        tb_tube(m, tb_vec(0, -900, 0), tb_vec(0, -822, 0), 3, 3, 5, WOOD, 30);
        for( int i = 0; i < 4; i++ )
        {
            float const x = (float)i * 24, k = (float)i * 3;
            float const w0 = 6 * sinf((float)i * 1.4f), w1 = 6 * sinf((float)(i + 1) * 1.4f);
            tb_sheet(
                m,
                tb_vec(x, -898 + k, w0),
                tb_vec(x + 24, -895 + k, w1),
                tb_vec(x + 24, -860 - k, w1),
                tb_vec(x, -857 - k, w0),
                CRIMSON,
                36);
        }
    }
    return tb_mesh_finish(m, false);
}

/* ---- Indoors ----------------------------------------------------------- */

struct ToriDraw_Model*
tb_model_pillar(struct TbMesh* m)
{
    static const struct TbRing base[] = {
        { -44, 0, 0, 34, 34 },
        { -30, 0, 0, 42, 42 },
        { 0,   0, 0, 48, 48 }
    };
    static const struct TbRing capital[] = {
        { -480, 0, 0, 56, 56 },
        { -456, 0, 0, 52, 52 },
        { -420, 0, 0, 32, 32 }
    };
    int const sides = 10;
    tb_mesh_texture(m, TB_TEXTURE_STONE);
    for( int i = 0; i < sides; i++ )
        for( int k = 0; k < 3; k++ )
            drum_side(m, i, sides, 32, -420 + (float)k * 126, 32, -294 + (float)k * 126, 0, 0);
    tb_mesh_texture(m, -1);
    tb_loft(m, 10, RINGS(base), GREY, 58, false);
    tb_loft(m, 10, RINGS(capital), GREY, 64, false);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_hall_wall(
    struct TbMesh* m,
    bool window)
{
    float const z = -62, top = -480;
    tb_mesh_texture(m, TB_TEXTURE_STONE);
    for( int i = 0; i < 4; i++ )
        front(m, -64, 64, top + (float)i * 120, top + 120 + (float)i * 120, z, 0, 0);
    tb_mesh_texture(m, -1);
    tb_mesh_priority(m, 1);
    box(m, -64, 64, top, top + 18, z - 10, z, WOOD, 26);
    textured_box(m, TB_TEXTURE_PLANKS, -64, 64, -110, 0, z - 6, z);
    tb_mesh_priority(m, 2);
    if( window )
    {
        /* Leaded glass: colour behind, a keyed lattice in front. */
        static const int pane[4] = { TB_HUE(0, 6), TB_HUE(41, 6), TB_HUE(8, 6), TB_HUE(21, 5) };
        for( int i = 0; i < 8; i++ )
        {
            float const x = i & 1 ? 0 : -34, y = -400 + (float)(i / 2) * 55;
            tb_mesh_transparency(m, i % 3 ? 40 : 0);
            front(m, x, x + 34, y, y + 55, z - 2, pane[(i * 3 + i / 2) % 4], 62);
        }
        tb_mesh_transparency(m, 0);
        tb_mesh_priority(m, 3);
        tb_mesh_texture(m, TB_TEXTURE_LATTICE);
        front(m, -34, 34, -400, -180, z - 3, 0, 0);
        tb_mesh_texture(m, -1);
        tb_mesh_priority(m, 4);
        box(m, -44, -34, -410, -170, z - 8, z, GREY, 66);
        box(m, 34, 44, -410, -170, z - 8, z, GREY, 66);
        box(m, -44, 44, -414, -400, z - 8, z, GREY, 70);
        box(m, -48, 48, -180, -166, z - 14, z, GREY, 72);
    }
    else
        hanging_banner(m, -400, z - 7);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_banquet_table(struct TbMesh* m)
{
    textured_box(m, TB_TEXTURE_PLANKS, -150, 150, -84, -74, -52, 52);
    for( int s = -1; s <= 1; s += 2 )
        for( int q = -1; q <= 1; q += 2 )
        {
            float const x = (float)s * 136, z = (float)q * 40;
            box(m, x - 8, x + 8, -74, 0, z - 8, z + 8, WOOD, 28);
        }
    tb_panel(
        m,
        tb_vec(-150, -85, 18),
        tb_vec(150, -85, 18),
        tb_vec(150, -85, -18),
        tb_vec(-150, -85, -18),
        CRIMSON,
        40);
    for( int i = 0; i < 7; i++ )
    {
        float const x = -120 + (float)i * 40;
        for( int s = -1; s <= 1; s += 2 )
        {
            struct TbRing const plate[] = {
                { -88, x, (float)s * 34, 14, 12 },
                { -84, x, (float)s * 34, 8,  7  }
            };
            tb_loft(m, 8, RINGS(plate), IRON, 78, true);
        }
        if( i % 3 == 1 )
        {
            tb_tube(m, tb_vec(x, -124, 0), tb_vec(x, -85, 0), 3, 5, 6, GOLD, 60);
            tb_tube(m, tb_vec(x, -140, 0), tb_vec(x, -124, 0), 3, 3, 5, TB_HUE(8, 1), 100);
        }
        else
            tb_clump(
                m, tb_vec(x, -94, 0), tb_vec(14, 10, 10), 7, 4, TB_HUE(5 + i, 5), 44, 0.05f, 6);
    }
    return tb_mesh_finish(m, false);
}

/*
 * An altar in HD materials. Its slab is mapped flat, its column as a cylinder,
 * its orb as a sphere and its blocks as cubes, so all four projections draw.
 * `variant` moves the materials round, which spreads gates and tints over them.
 */
struct ToriDraw_Model*
tb_model_shrine(
    struct TbMesh* m,
    int variant)
{
    static const struct TbRing column[] = {
        { -210, 0, 0, 30, 30 },
        { -130, 0, 0, 26, 26 },
        { -50,  0, 0, 34, 34 }
    };
    int const tint = TB_HUE((variant * 11 + 4) % 60, 5);
    int const material = variant * 4;
    tb_mesh_mapping(m, 2);
    tb_mesh_texture(m, (material + 0) % (TB_TEXTURE_LATTICE + 1));
    for( int s = -1; s <= 1; s += 2 )
        for( int q = -1; q <= 1; q += 2 )
        {
            float const x = (float)s * 78, z = (float)q * 78;
            box(m, x - 26, x + 26, -92, 0, z - 26, z + 26, tint, 70);
        }
    tb_mesh_mapping(m, 0);
    tb_mesh_texture(m, (material + 1) % (TB_TEXTURE_LATTICE + 1));
    box(m, -112, 112, -50, 0, -112, 112, tint, 70);
    tb_mesh_mapping(m, 1);
    tb_mesh_texture(m, (material + 2) % (TB_TEXTURE_LATTICE + 1));
    tb_loft(m, 14, RINGS(column), tint, 70, false);
    tb_mesh_mapping(m, 3);
    tb_mesh_texture(m, (material + 3) % (TB_TEXTURE_LATTICE + 1));
    tb_mesh_transparency(m, variant & 1 ? 80 : 0);
    tb_clump(m, tb_vec(0, -262, 0), tb_vec(62, 62, 62), 14, 9, tint, 78, 0, 0);
    tb_mesh_transparency(m, 0);
    tb_mesh_mapping(m, 0);
    tb_mesh_texture(m, -1);
    for( int i = 0; i < 6; i++ )
    {
        float const angle = (float)i * TAU / 6;
        tb_tube(
            m,
            tb_vec(92 * cosf(angle), -150, 92 * sinf(angle)),
            tb_vec(92 * cosf(angle), -92, 92 * sinf(angle)),
            2,
            9,
            6,
            GOLD,
            60);
    }
    return tb_mesh_finish(m, true);
}
