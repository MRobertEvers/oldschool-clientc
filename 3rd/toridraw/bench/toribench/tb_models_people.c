/* People and animals. A person is a stack of lofted rings with tube limbs,
 * about 190 units tall and facing -z. */

#include "tb_models.h"

#include <assert.h>
#include <math.h>

#define LEATHER TB_HUE(4, 3)
#define SKIN TB_HUE(5, 4)
#define STEEL TB_HUE(36, 1)
#define GOLD TB_HUE(7, 6)
#define CRIMSON TB_HUE(0, 6)
#define ROBE_BLUE TB_HUE(41, 5)
#define WHITE TB_HUE(8, 0)

#define RINGS(rings) ((int)(sizeof(rings) / sizeof((rings)[0]))), (rings)

static void
boots(
    struct TbMesh* m,
    int hue,
    int light)
{
    for( int side = -1; side <= 1; side += 2 )
    {
        float const x = (float)side * 12.0f;
        struct TbRing const r[] = {
            { -26, x, 1,  9,  10 },
            { -14, x, 0,  9,  10 },
            { -6,  x, -4, 9,  15 },
            { 0,   x, -5, 10, 17 }
        };
        tb_loft(m, 6, RINGS(r), hue, light, false);
    }
}

static void
legs(
    struct TbMesh* m,
    int hue,
    int light,
    float stride)
{
    for( int side = -1; side <= 1; side += 2 )
    {
        float const s = (float)side;
        struct TbVec const hip = tb_vec(s * 11, -98, 0);
        struct TbVec const knee = tb_vec(s * 12, -58, -2 + s * stride);
        struct TbVec const ankle = tb_vec(s * 12, -22, 1 + s * stride * 0.5f);
        tb_tube(m, hip, knee, 13, 11, 7, hue, light);
        tb_tube(m, knee, ankle, 11, 8, 7, hue, light);
    }
}

static void
torso(
    struct TbMesh* m,
    int hue,
    int light)
{
    static const struct TbRing r[] = {
        { -166, 0, 1, 11, 9  },
        { -161, 0, 1, 26, 13 },
        { -148, 0, 0, 28, 17 },
        { -126, 0, 1, 21, 14 },
        { -108, 0, 1, 21, 14 },
        { -94,  0, 1, 24, 16 }
    };
    tb_loft(m, 9, RINGS(r), hue, light, true);
}

static void
arms(
    struct TbMesh* m,
    int hue,
    int light,
    int hands,
    float swing)
{
    for( int side = -1; side <= 1; side += 2 )
    {
        float const s = (float)side;
        struct TbVec const shoulder = tb_vec(s * 30, -156, 1);
        struct TbVec const elbow = tb_vec(s * 37, -128, 3 - s * swing);
        struct TbVec const wrist = tb_vec(s * 35, -104, -10 - s * swing);
        tb_clump(m, tb_vec(s * 29, -156, 1), tb_vec(11, 11, 11), 6, 4, hue, light, 0, 0);
        tb_tube(m, shoulder, elbow, 10, 8, 6, hue, light);
        tb_tube(m, elbow, wrist, 8, 6, 6, hue, light - 3);
        tb_clump(m, tb_vec(s * 35, -98, -13 - s * swing), tb_vec(7, 8, 7), 5, 4, hands, 62, 0, 0);
    }
}

static void
face_features(struct TbMesh* m)
{
    int const eye = TB_HUE(5, 1);
    tb_panel(
        m,
        tb_vec(-7, -192, -14.5f),
        tb_vec(-3, -192, -15),
        tb_vec(-3, -189, -15),
        tb_vec(-7, -189, -14.5f),
        eye,
        12);
    tb_panel(
        m,
        tb_vec(3, -192, -15),
        tb_vec(7, -192, -14.5f),
        tb_vec(7, -189, -14.5f),
        tb_vec(3, -189, -15),
        eye,
        12);
    tb_panel(
        m,
        tb_vec(-2, -190, -15),
        tb_vec(2, -190, -15),
        tb_vec(3, -182, -18),
        tb_vec(-3, -182, -18),
        SKIN,
        58);
}

/** `hair` -1 leaves the head bare, for a hat or helmet to cover. */
static void
head(
    struct TbMesh* m,
    int hair,
    int hair_light,
    bool beard)
{
    static const struct TbRing skull[] = {
        { -207, 0, 1,  9,  10 },
        { -200, 0, 1,  13, 14 },
        { -188, 0, 0,  13, 14 },
        { -178, 0, -1, 11, 12 },
        { -171, 0, 0,  7,  8  },
        { -162, 0, 2,  7,  7  }
    };
    static const struct TbRing cut[] = {
        { -214, 0, 4, 8,  9  },
        { -208, 0, 3, 14, 15 },
        { -196, 0, 6, 15, 14 },
        { -181, 0, 8, 13, 10 }
    };
    static const struct TbRing chin[] = {
        { -183, 0, -3, 11, 12 },
        { -174, 0, -6, 9,  10 },
        { -164, 0, -7, 3,  4  }
    };
    tb_loft(m, 8, RINGS(skull), SKIN, 64, true);
    face_features(m);
    if( hair >= 0 )
        tb_loft(m, 8, RINGS(cut), hair, hair_light, true);
    if( beard )
        tb_loft(m, 7, RINGS(chin), hair, hair_light, false);
}

static void
belt(
    struct TbMesh* m,
    float y,
    float width,
    float depth,
    int hue,
    int light)
{
    struct TbRing const r[] = {
        { y,     0, 1, width, depth },
        { y + 7, 0, 1, width, depth }
    };
    tb_loft(m, 10, RINGS(r), hue, light, false);
}

static void
brimmed_hat(
    struct TbMesh* m,
    int crown_count,
    const struct TbRing* crown,
    int hue,
    int light)
{
    const struct TbRing* brim = &crown[crown_count - 1];
    struct TbRing const under[] = {
        *brim, { brim->y + 3, brim->x, brim->z, 12, 12 }
    };
    tb_loft(m, 10, crown_count, crown, hue, light, true);
    tb_loft(m, 10, RINGS(under), hue, light / 2, false);
}

static void
guard(struct TbMesh* m)
{
    static const struct TbRing helmet[] = {
        { -219, 0, 1, 4,  5  },
        { -212, 0, 1, 14, 15 },
        { -196, 0, 2, 16, 17 },
        { -190, 0, 2, 18, 20 }
    };
    static const struct TbRing tabard[] = {
        { -160, 0, 1, 15, 14.5f },
        { -148, 0, 0, 18, 19    },
        { -126, 0, 1, 18, 16    },
        { -108, 0, 1, 19, 16    },
        { -72,  0, 1, 24, 20    }
    };
    static const struct TbRing point[] = {
        { -256, 35, -20, 0.5f, 0.5f },
        { -238, 35, -20, 5,    2    },
        { -226, 35, -20, 2,    2    }
    };
    legs(m, TB_HUE(0, 1), 30, 4);
    boots(m, LEATHER, 18);
    torso(m, STEEL, 56);
    arms(m, STEEL, 50, SKIN, 3);
    head(m, -1, 0, false);
    tb_loft(m, 8, RINGS(helmet), STEEL, 70, true);
    tb_loft(m, 9, RINGS(tabard), CRIMSON, 34, false);
    belt(m, -112, 23, 17, LEATHER, 20);
    tb_tube(m, tb_vec(35, -226, -20), tb_vec(35, 0, -14), 2.6f, 2.6f, 5, LEATHER, 32);
    tb_loft(m, 4, RINGS(point), STEEL, 86, false);
    {
        static const struct TbVec rim[5] = {
            { -46, -146, -24 },
            { -46, -146, 6   },
            { -46, -112, 8   },
            { -44, -82,  -9  },
            { -46, -112, -26 }
        };
        int const first = tb_vertex(m, rim[0].x, rim[0].y, rim[0].z);
        int boss;
        for( int i = 1; i < 5; i++ )
            tb_vertex(m, rim[i].x, rim[i].y, rim[i].z);
        boss = tb_vertex(m, -53, -122, -9);
        for( int i = 0; i < 5; i++ )
        {
            bool const gilt = i == 0 || i == 3;
            tb_face(m, boss, first + (i + 1) % 5, first + i, gilt ? GOLD : CRIMSON, gilt ? 52 : 36);
        }
        for( int i = 1; i < 4; i++ )
            tb_face(m, first, first + i, first + i + 1, LEATHER, 22);
    }
}

static void
wizard(struct TbMesh* m)
{
    static const struct TbRing robe[] = {
        { -166, 0, 1, 12, 10 },
        { -160, 0, 1, 27, 14 },
        { -126, 0, 1, 22, 16 },
        { -100, 0, 1, 24, 19 },
        { -40,  0, 2, 32, 29 },
        { -2,   0, 3, 38, 35 }
    };
    static const struct TbRing hat[] = {
        { -268, 3, 9, 1,  1  },
        { -240, 1, 4, 8,  8  },
        { -206, 0, 2, 17, 17 },
        { -201, 0, 2, 34, 34 }
    };
    static const struct TbRing band[] = {
        { -213, 0, 2, 17.5f, 17.5f },
        { -206, 0, 2, 18.5f, 18.5f }
    };
    tb_loft(m, 10, RINGS(robe), ROBE_BLUE, 32, true);
    arms(m, ROBE_BLUE, 36, SKIN, 8);
    head(m, WHITE, 84, true);
    belt(m, -115, 25, 19, GOLD, 54);
    brimmed_hat(m, RINGS(hat), ROBE_BLUE, 30);
    tb_loft(m, 10, RINGS(band), GOLD, 58, false);
    tb_tube(m, tb_vec(36, -232, -20), tb_vec(37, 0, -16), 3, 3, 5, LEATHER, 28);
    tb_clump(m, tb_vec(36, -242, -20), tb_vec(10, 11, 10), 6, 5, TB_HUE(32, 6), 66, 0.05f, 8);
}

static void
farmhand(struct TbMesh* m)
{
    static const struct TbRing waistcoat[] = {
        { -150, 0, 0, 20, 18.5f },
        { -126, 0, 1, 17, 15.5f },
        { -92,  0, 1, 25, 17.5f }
    };
    static const struct TbRing straw[] = {
        { -224, 0, 2, 11, 12 },
        { -207, 0, 2, 16, 17 },
        { -203, 0, 2, 34, 36 }
    };
    int const linen = TB_HUE(7, 2);
    legs(m, TB_HUE(6, 3), 30, 9);
    boots(m, LEATHER, 16);
    torso(m, linen, 62);
    arms(m, linen, 62, SKIN, 12);
    head(m, TB_HUE(6, 5), 40, false);
    tb_loft(m, 9, RINGS(waistcoat), TB_HUE(38, 3), 30, false);
    brimmed_hat(m, RINGS(straw), TB_HUE(8, 4), 62);
    tb_tube(m, tb_vec(36, -190, -22), tb_vec(36, 0, -12), 2.4f, 2.4f, 5, LEATHER, 38);
    for( int tine = -1; tine <= 1; tine++ )
        tb_tube(
            m,
            tb_vec(36.0f + (float)tine * 6, -222, -23),
            tb_vec(36.0f + (float)tine * 4, -190, -22),
            1,
            1.6f,
            4,
            STEEL,
            56);
}

static void
townswoman(struct TbMesh* m)
{
    static const struct TbRing dress[] = {
        { -164, 0, 1,  10, 8  },
        { -158, 0, 1,  22, 12 },
        { -146, 0, -1, 23, 17 },
        { -124, 0, 1,  16, 12 },
        { -104, 0, 1,  23, 17 },
        { -50,  0, 1,  33, 30 },
        { -3,   0, 2,  40, 37 }
    };
    static const struct TbRing locks[] = {
        { -208, 0, 6,  12, 11 },
        { -194, 0, 11, 16, 9  },
        { -172, 0, 13, 15, 7  },
        { -150, 0, 14, 10, 5  },
        { -140, 0, 14, 3,  2  }
    };
    static const struct TbRing basket[] = {
        { -86, -36, -14, 15, 11 },
        { -78, -36, -14, 15, 11 },
        { -66, -36, -14, 10, 8  }
    };
    int const auburn = TB_HUE(3, 6);
    tb_loft(m, 10, RINGS(dress), TB_HUE(50, 4), 36, true);
    arms(m, TB_HUE(8, 1), 76, SKIN, 6);
    head(m, auburn, 36, false);
    tb_loft(m, 7, RINGS(locks), auburn, 36, false);
    tb_panel(
        m,
        tb_vec(-14, -122, -14),
        tb_vec(14, -122, -14),
        tb_vec(20, -44, -33),
        tb_vec(-20, -44, -33),
        TB_HUE(8, 1),
        80);
    tb_tube(m, tb_vec(-46, -88, -14), tb_vec(-24, -88, -14), 3, 3, 5, LEATHER, 30);
    tb_loft(m, 8, RINGS(basket), TB_HUE(7, 4), 44, false);
}

static void
cape(
    struct TbMesh* m,
    int hue,
    int light)
{
    static const float edge[5][2] = {
        { -20, -160 },
        { -24, -120 },
        { -28, -80  },
        { -33, -40  },
        { -37, -8   }
    };
    for( int i = 0; i < 4; i++ )
    {
        float const z0 = 14.0f + (float)i * 5, z1 = z0 + 5;
        for( int side = -1; side <= 1; side += 2 )
        {
            struct TbVec const outer0 = tb_vec(-(float)side * edge[i][0], edge[i][1], z0);
            struct TbVec const outer1 = tb_vec(-(float)side * edge[i + 1][0], edge[i + 1][1], z1);
            struct TbVec const spine0 = tb_vec(0, edge[i][1], z0 + 4);
            struct TbVec const spine1 = tb_vec(0, edge[i + 1][1], z1 + 5);
            if( side > 0 )
                tb_sheet(m, spine0, outer0, outer1, spine1, hue, light + 4);
            else
                tb_sheet(m, outer0, spine0, spine1, outer1, hue, light);
        }
    }
}

static void
knight(struct TbMesh* m)
{
    static const struct TbRing helm[] = {
        { -220, 0, 0,  4,  6  },
        { -213, 0, 1,  13, 15 },
        { -198, 0, 0,  16, 17 },
        { -184, 0, -2, 15, 17 },
        { -172, 0, -1, 12, 13 },
        { -164, 0, 1,  10, 10 }
    };
    legs(m, STEEL, 72, 6);
    boots(m, STEEL, 58);
    torso(m, STEEL, 84);
    arms(m, STEEL, 78, STEEL, 5);
    for( int side = -1; side <= 1; side += 2 )
        tb_clump(m, tb_vec((float)side * 31, -159, 1), tb_vec(16, 12, 15), 7, 4, STEEL, 88, 0, 0);
    tb_loft(m, 8, RINGS(helm), STEEL, 84, true);
    tb_panel(
        m,
        tb_vec(-12, -196, -15.5f),
        tb_vec(12, -196, -15.5f),
        tb_vec(12, -192, -16.5f),
        tb_vec(-12, -192, -16.5f),
        STEEL,
        6);
    for( int i = 0; i < 4; i++ )
    {
        float const k = (float)i;
        tb_tube(
            m,
            tb_vec(0, -226 + k * 3, -4 + k * 7),
            tb_vec(0, -214 + k * 3, -2 + k * 7),
            3,
            5,
            5,
            CRIMSON,
            42);
    }
    cape(m, CRIMSON, 34);
    tb_tube(m, tb_vec(35, -98, -8), tb_vec(35, -98, -22), 2.5f, 2.5f, 5, LEATHER, 22);
    tb_box(m, tb_vec(31, -104, -25), tb_vec(39, -92, -22), GOLD, 56);
    tb_sheet(
        m,
        tb_vec(32, -99, -25),
        tb_vec(34, -97, -88),
        tb_vec(35, -96, -92),
        tb_vec(38, -97, -25),
        STEEL,
        96);
}

static void
monk(struct TbMesh* m)
{
    static const struct TbRing habit[] = {
        { -168, 0, 1, 13, 11 },
        { -160, 0, 1, 27, 15 },
        { -126, 0, 1, 24, 18 },
        { -100, 0, 1, 25, 20 },
        { -40,  0, 2, 30, 27 },
        { -2,   0, 2, 34, 31 }
    };
    int const wool = TB_HUE(4, 4);
    tb_loft(m, 10, RINGS(habit), wool, 28, true);
    arms(m, wool, 30, SKIN, 4);
    head(m, TB_HUE(4, 3), 24, false);
    tb_clump(m, tb_vec(0, -211, 1), tb_vec(8, 5, 8), 7, 3, SKIN, 66, 0, 0);
    belt(m, -114, 26, 20, TB_HUE(8, 2), 70);
    tb_tube(m, tb_vec(8, -108, -20), tb_vec(9, -62, -25), 2, 2, 4, TB_HUE(8, 2), 70);
}

struct ToriDraw_Model*
tb_model_person(
    struct TbMesh* mesh,
    enum TbPerson kind)
{
    static void (*const build[TB_PERSON_COUNT])(struct TbMesh*) = {
        [TB_PERSON_GUARD] = guard,       [TB_PERSON_WIZARD] = wizard,
        [TB_PERSON_FARMHAND] = farmhand, [TB_PERSON_TOWNSWOMAN] = townswoman,
        [TB_PERSON_KNIGHT] = knight,     [TB_PERSON_MONK] = monk,
    };
    assert(mesh);
    assert(kind < TB_PERSON_COUNT);
    build[kind](mesh);
    return tb_mesh_finish(mesh, false);
}

struct ToriDraw_Model*
tb_model_cow(
    struct TbMesh* m,
    bool brown)
{
    int const hide = brown ? TB_HUE(5, 4) : WHITE, light = brown ? 34 : 86;
    int const patch = brown ? WHITE : TB_HUE(5, 2), patch_light = brown ? 80 : 20;
    int const pink = TB_HUE(2, 3);
    struct TbRandom* random = tb_mesh_random(m);

    tb_tube(m, tb_vec(0, -92, -66), tb_vec(0, -92, -40), 24, 37, 9, hide, light);
    tb_tube(m, tb_vec(0, -92, -40), tb_vec(0, -90, 34), 37, 39, 9, hide, light);
    tb_tube(m, tb_vec(0, -90, 34), tb_vec(0, -98, 72), 39, 20, 9, hide, light);
    tb_tube(m, tb_vec(0, -104, -60), tb_vec(0, -124, -92), 19, 15, 7, hide, light);
    tb_tube(m, tb_vec(0, -128, -86), tb_vec(0, -108, -124), 17, 11, 7, hide, light);
    /* Patches lie on the hide: shallow clumps pushed just through it. */
    for( int i = 0; i < 5; i++ )
    {
        float const angle = tb_random_range(random, 0.4f, 2.7f);
        float const z = tb_random_range(random, -34, 40);
        float const size = tb_random_range(random, 12, 20);
        tb_clump(
            m,
            tb_vec(31 * cosf(angle), -91 - 29 * sinf(angle), z),
            tb_vec(size * 0.8f, size, size),
            6,
            4,
            patch,
            patch_light,
            0.1f,
            0);
    }
    tb_tube(m, tb_vec(0, -107, -120), tb_vec(0, -104, -131), 12, 10, 7, pink, 62);
    for( int side = -1; side <= 1; side += 2 )
    {
        float const s = (float)side;
        tb_tube(m, tb_vec(s * 13, -138, -88), tb_vec(s * 24, -152, -92), 4, 1, 5, TB_HUE(8, 2), 88);
        tb_tube(m, tb_vec(s * 14, -131, -84), tb_vec(s * 30, -129, -80), 5, 2, 4, hide, light - 10);
        tb_tube(m, tb_vec(s * 20, -76, -46), tb_vec(s * 20, -6, -48), 12, 7, 6, hide, light - 6);
        tb_tube(m, tb_vec(s * 21, -76, 44), tb_vec(s * 21, -6, 48), 13, 7, 6, hide, light - 6);
        tb_tube(m, tb_vec(s * 20, -8, -48), tb_vec(s * 20, 0, -49), 8, 9, 6, LEATHER, 12);
        tb_tube(m, tb_vec(s * 21, -8, 48), tb_vec(s * 21, 0, 47), 8, 9, 6, LEATHER, 12);
    }
    tb_clump(m, tb_vec(0, -56, 30), tb_vec(15, 10, 15), 6, 4, pink, 66, 0, 0);
    tb_tube(m, tb_vec(0, -108, 71), tb_vec(0, -52, 86), 3, 2, 4, hide, light - 10);
    tb_clump(m, tb_vec(0, -46, 87), tb_vec(5, 9, 5), 5, 4, LEATHER, 16, 0, 0);
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_chicken(struct TbMesh* m)
{
    int const feathers = TB_HUE(6, 5);
    tb_clump(m, tb_vec(0, -26, 2), tb_vec(13, 13, 18), 7, 5, feathers, 50, 0.05f, 8);
    tb_tube(m, tb_vec(0, -30, -10), tb_vec(0, -46, -15), 8, 6, 6, feathers, 56);
    tb_clump(m, tb_vec(0, -49, -16), tb_vec(7, 7, 7), 6, 4, feathers, 58, 0, 0);
    tb_tube(m, tb_vec(0, -48, -21), tb_vec(0, -47, -29), 3, 0.5f, 4, GOLD, 62);
    tb_tube(m, tb_vec(0, -57, -15), tb_vec(0, -52, -19), 2, 3, 4, TB_HUE(0, 7), 44);
    for( int i = -1; i <= 1; i++ )
        tb_tube(
            m,
            tb_vec((float)i * 3, -30, 14),
            tb_vec((float)i * 7, -48, 28),
            6,
            2,
            4,
            TB_HUE(4, 5),
            30);
    for( int side = -1; side <= 1; side += 2 )
        tb_tube(
            m,
            tb_vec((float)side * 5, -15, 2),
            tb_vec((float)side * 5, 0, 0),
            1.5f,
            1.5f,
            4,
            GOLD,
            54);
    return tb_mesh_finish(m, false);
}

/* A long, coiled body that passes through itself, its own wings and the ground.
 * No order of whole faces draws it correctly, which is what it is for. */
struct ToriDraw_Model*
tb_model_dragon(struct TbMesh* m)
{
    int const scales = TB_HUE(1, 6), belly = TB_HUE(8, 4), horn = TB_HUE(8, 1);
    struct TbVec at = tb_vec(300, -40, 220);
    int const segments = 30;
    for( int i = 1; i <= segments; i++ )
    {
        float const t = (float)i / (float)segments;
        float const angle = t * 8.2f;
        float const reach = 330.0f - 250.0f * t;
        struct TbVec const next =
            tb_vec(reach * cosf(angle), -60 - 300 * t * t, reach * 0.8f * sinf(angle));
        float const girth = 16.0f + 60.0f * sinf(t * 2.7f);
        tb_tube(m, at, next, girth, girth + 3, 12, i % 2 ? scales : TB_HUE(1, 5), 30 + i % 3 * 3);
        if( i % 2 == 0 )
            tb_tube(
                m,
                tb_vec(next.x, next.y - girth * 0.7f, next.z),
                tb_vec(next.x + 4, next.y - girth * 1.7f, next.z + 6),
                9,
                1,
                5,
                horn,
                70);
        at = next;
    }
    /* Neck, head and jaw. */
    {
        struct TbVec const crown = tb_vec(at.x - 60, at.y - 150, at.z - 130);
        struct TbVec const snout = tb_vec(crown.x - 20, crown.y + 40, crown.z - 130);
        tb_tube(m, at, crown, 52, 40, 12, scales, 34);
        tb_tube(m, crown, snout, 46, 22, 9, scales, 38);
        tb_tube(
            m,
            tb_vec(crown.x, crown.y + 34, crown.z),
            tb_vec(snout.x, snout.y + 44, snout.z + 14),
            26,
            12,
            8,
            belly,
            48);
        for( int side = -1; side <= 1; side += 2 )
        {
            float const s = (float)side;
            tb_tube(
                m,
                tb_vec(crown.x + s * 26, crown.y - 24, crown.z),
                tb_vec(crown.x + s * 60, crown.y - 104, crown.z + 80),
                13,
                1,
                6,
                horn,
                74);
            tb_clump(
                m,
                tb_vec(crown.x + s * 32, crown.y - 8, crown.z - 34),
                tb_vec(9, 9, 9),
                6,
                4,
                GOLD,
                96,
                0,
                0);
        }
        for( int i = 0; i < 10; i++ )
        {
            float const t = (float)(i / 2) / 5.0f, s = i % 2 ? 1.0f : -1.0f;
            float const z = crown.z - 40 - 80 * t, y = crown.y + 26 + 28 * t;
            tb_tube(
                m,
                tb_vec(crown.x - 20 * t + s * (24 - 8 * t), y, z),
                tb_vec(crown.x - 20 * t + s * (22 - 8 * t), y + 22, z),
                4,
                0.5f,
                4,
                horn,
                90);
        }
    }
    /* Wings: four membranes between five fingers, each cut by the body. */
    for( int side = -1; side <= 1; side += 2 )
    {
        float const s = (float)side;
        struct TbVec const root = tb_vec(s * 30, -300, 10);
        struct TbVec last = tb_vec(s * 120, -560, 60);
        for( int finger = 1; finger <= 5; finger++ )
        {
            float const angle = 1.9f - (float)finger * 0.42f;
            struct TbVec const tip = tb_vec(
                s * (120 + 470 * cosf(angle)), -300 - 330 * sinf(angle), 60 + (float)finger * 34);
            tb_tube(m, root, tip, 9, 3, 5, scales, 26);
            tb_mesh_transparency(m, finger % 2 ? 0 : 70);
            tb_sheet(
                m,
                root,
                last,
                tip,
                tb_vec(root.x, root.y + 30, root.z + 20),
                TB_HUE(2, 5),
                24 + finger * 2);
            tb_mesh_transparency(m, 0);
            last = tip;
        }
    }
    return tb_mesh_finish(m, false);
}
