/* Trees, plants, rocks and weather. */

#include "tb_models.h"

#include <assert.h>
#include <math.h>

#define BARK TB_HUE(5, 3)
#define GREY TB_HUE(8, 0)
#define TAU 6.28318530718f

#define RINGS(rings) ((int)(sizeof(rings) / sizeof((rings)[0]))), (rings)

/* Every other oak is leafy: its outer clumps carry a texture with holes, over
 * a plain core, as the game's leafier trees do. */
struct ToriDraw_Model*
tb_model_oak(
    struct TbMesh* m,
    int variant)
{
    struct TbRandom* random = tb_mesh_random(m);
    float const s = 1.0f + 0.13f * (float)(variant % 4);
    float const bend = tb_random_range(random, -12, 12);
    bool const leafy = variant & 1;
    int const branches = 5;
    struct TbRing const trunk[] = {
        { -196 * s, bend,        4, 12, 12 },
        { -150 * s, bend * 0.7f, 2, 14, 14 },
        { -80,      bend * 0.2f, 0, 17, 16 },
        { -26,      0,           0, 20, 19 },
        { -8,       0,           0, 28, 26 },
        { 2,        0,           0, 39, 37 }
    };
    tb_loft(m, 8, RINGS(trunk), BARK, 30, false);
    for( int i = 0; i < branches; i++ )
    {
        float const angle = (float)i * TAU / (float)branches + (float)variant;
        float const x = bend + 66 * s * cosf(angle), z = 66 * s * sinf(angle);
        float const y = -232 * s - (float)(i & 1) * 30;
        tb_tube(
            m,
            tb_vec(x * 0.8f, y + 16, z * 0.8f),
            tb_vec(bend * 0.7f, -150 * s, 0),
            4,
            9,
            5,
            BARK,
            28);
        tb_clump(
            m,
            tb_vec(x, y, z),
            tb_vec(62 * s, 44 * s, 60 * s),
            8,
            5,
            TB_HUE(15 + (i & 1), 5),
            23 + (i * 3) % 8,
            0.15f,
            9);
        if( leafy )
        {
            tb_mesh_texture(m, TB_TEXTURE_LEAVES);
            tb_clump(
                m,
                tb_vec(x * 1.05f, y - 4, z * 1.05f),
                tb_vec(76 * s, 56 * s, 74 * s),
                8,
                5,
                0,
                0,
                0.12f,
                0);
            tb_mesh_texture(m, -1);
        }
    }
    tb_clump(
        m,
        tb_vec(bend, -300 * s, 0),
        tb_vec(74 * s, 54 * s, 72 * s),
        9,
        5,
        TB_HUE(15, 5),
        32,
        0.14f,
        10);
    tb_clump(
        m,
        tb_vec(bend + 14, -244 * s, -20),
        tb_vec(72 * s, 46 * s, 66 * s),
        8,
        5,
        TB_HUE(16, 5),
        25,
        0.15f,
        9);
    if( leafy )
    {
        tb_mesh_texture(m, TB_TEXTURE_LEAVES);
        tb_clump(
            m, tb_vec(bend, -304 * s, 0), tb_vec(90 * s, 66 * s, 88 * s), 9, 5, 0, 0, 0.12f, 0);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_pine(
    struct TbMesh* m,
    int variant)
{
    struct TbRandom* random = tb_mesh_random(m);
    float const s = 1.0f + 0.16f * (float)variant;
    int const points = 11, needles = TB_HUE(19, 4);
    tb_tube(m, tb_vec(0, -90, 0), tb_vec(0, 2, 0), 11, 17, 7, TB_HUE(4, 3), 24);
    for( int tier = 0; tier < 6; tier++ )
    {
        float const y = (-60.0f - (float)tier * 46) * s;
        float const radius = (92.0f - (float)tier * 13.5f) * s;
        float const lean_x = tb_random_range(random, -3, 3);
        float const lean_z = tb_random_range(random, -3, 3);
        int const top = tb_vertex(m, lean_x, y - 84 * s, lean_z);
        int first = -1, under;
        for( int i = 0; i < points; i++ )
        {
            float const angle = ((float)i + (float)tier * 0.4f) * TAU / (float)points;
            float const r = radius * (i & 1 ? 0.70f : 1.06f);
            float const droop = (i & 1 ? -8.0f : 9.0f) + tb_random_range(random, -4, 4);
            int const v = tb_vertex(m, r * cosf(angle), y + droop, r * sinf(angle));
            first = first < 0 ? v : first;
        }
        under = tb_vertex(m, 0, y - 24, 0);
        for( int i = 0; i < points; i++ )
        {
            int const next = (i + 1) % points;
            int const light = 17 + tier * 2 + (int)(tb_random(random) % 6);
            tb_face(m, top, first + next, first + i, needles, light);
            tb_face(m, under, first + i, first + next, needles, 9);
        }
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_bush(struct TbMesh* m)
{
    struct TbRandom* random = tb_mesh_random(m);
    for( int i = 0; i < 4; i++ )
    {
        float const x = tb_random_range(random, -26, 26);
        float const y = -24 - tb_random_range(random, 0, 14);
        float const z = tb_random_range(random, -26, 26);
        tb_mesh_texture(m, i == 3 ? TB_TEXTURE_LEAVES : -1);
        tb_clump(m, tb_vec(x, y, z), tb_vec(32, 26, 31), 7, 4, TB_HUE(16, 5), 22 + i * 3, 0.18f, 8);
    }
    tb_mesh_texture(m, -1);
    if( tb_random(random) & 1 )
        for( int i = 0; i < 9; i++ )
        {
            float const x = tb_random_range(random, -40, 40);
            float const y = -tb_random_range(random, 30, 56);
            float const z = tb_random_range(random, -40, 40);
            tb_clump(m, tb_vec(x, y, z), tb_vec(4, 4, 4), 4, 3, TB_HUE(0, 7), 48, 0, 0);
        }
    return tb_mesh_finish(m, false);
}

/* Ferns, reeds and grass tufts: leaves that rise, then bend over. */
struct ToriDraw_Model*
tb_model_fronds(
    struct TbMesh* m,
    int hue,
    int count,
    float height,
    int light)
{
    struct TbRandom* random = tb_mesh_random(m);
    for( int i = 0; i < count; i++ )
    {
        float const angle = (float)i * TAU / (float)count + tb_random_range(random, -0.3f, 0.3f);
        float const q = tb_random_range(random, 0.75f, 1.2f);
        float const dx = cosf(angle), dz = sinf(angle), w = 6 * q;
        struct TbVec const root_a = tb_vec(-dz * 2, 0, dx * 2);
        struct TbVec const root_b = tb_vec(dz * 2, 0, -dx * 2);
        struct TbVec const bend_a = tb_vec(dx * 22 * q - dz * w, -height * q, dz * 22 * q + dx * w);
        struct TbVec const bend_b = tb_vec(dx * 22 * q + dz * w, -height * q, dz * 22 * q - dx * w);
        struct TbVec const tip = tb_vec(dx * 46 * q, -height * q * 0.62f, dz * 46 * q);
        tb_sheet(m, bend_a, bend_b, root_b, root_a, hue, light);
        tb_sheet(m, tip, tip, bend_b, bend_a, hue, light + 6);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_flowers(
    struct TbMesh* m,
    int hue)
{
    struct TbRandom* random = tb_mesh_random(m);
    for( int i = 0; i < 9; i++ )
    {
        float const x = tb_random_range(random, -46, 46);
        float const z = tb_random_range(random, -46, 46);
        float const h = tb_random_range(random, 18, 34);
        tb_tube(m, tb_vec(x, -h, z), tb_vec(x, 0, z), 1.2f, 1.4f, 3, TB_HUE(17, 5), 26);
        tb_clump(m, tb_vec(x, -h - 3, z), tb_vec(6.5f, 4, 6.5f), 5, 3, hue, 56, 0, 0);
        tb_clump(m, tb_vec(x, -h - 7, z), tb_vec(2.6f, 2, 2.6f), 4, 3, TB_HUE(7, 6), 66, 0, 0);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_rock(struct TbMesh* m)
{
    struct TbRandom* random = tb_mesh_random(m);
    for( int i = 0; i < 3; i++ )
    {
        float const x = tb_random_range(random, -24, 24);
        float const z = tb_random_range(random, -24, 24);
        float const width = tb_random_range(random, 22, 38);
        float const height = tb_random_range(random, 16, 34);
        float const depth = tb_random_range(random, 20, 36);
        tb_clump(m, tb_vec(x, -12, z), tb_vec(width, height, depth), 6, 4, GREY, 44, 0.2f, 14);
    }
    return tb_mesh_finish(m, false);
}

struct ToriDraw_Model*
tb_model_cabbages(struct TbMesh* m)
{
    for( int k = 0; k < 4; k++ )
    {
        float const x = k & 1 ? 30 : -30, z = k & 2 ? 30 : -30;
        tb_clump(m, tb_vec(x, -9, z), tb_vec(17, 8, 17), 7, 3, TB_HUE(18, 5), 30, 0.12f, 8);
        tb_clump(m, tb_vec(x, -15, z), tb_vec(10, 9, 10), 6, 4, TB_HUE(17, 4), 50, 0.05f, 6);
    }
    return tb_mesh_finish(m, false);
}

/* Shards that cross one another, half of them see-through. */
struct ToriDraw_Model*
tb_model_crystal(
    struct TbMesh* m,
    int hue)
{
    struct TbRandom* random = tb_mesh_random(m);
    for( int i = 0; i < 9; i++ )
    {
        float const lean_x = tb_random_range(random, -130, 130);
        float const lean_z = tb_random_range(random, -130, 130);
        float const height = tb_random_range(random, 160, 420);
        float const girth = tb_random_range(random, 16, 38);
        struct TbVec const waist = tb_vec(lean_x * 0.7f, -height * 0.7f, lean_z * 0.7f);
        tb_mesh_transparency(m, i & 1 ? 90 : 0);
        tb_tube(
            m, waist, tb_vec(-lean_x * 0.3f, 10, -lean_z * 0.3f), girth, girth * 0.7f, 6, hue, 62);
        tb_tube(m, tb_vec(lean_x, -height, lean_z), waist, 1, girth, 6, hue, 84);
    }
    return tb_mesh_finish(m, false);
}

/* Layered translucent sheets, a tile and a half wide. */
struct ToriDraw_Model*
tb_model_mist(struct TbMesh* m)
{
    struct TbRandom* random = tb_mesh_random(m);
    tb_mesh_transparency(m, 200);
    for( int i = 0; i < 5; i++ )
    {
        float const angle = tb_random_range(random, 0, TAU / 2);
        float const x = 96 * cosf(angle), z = 96 * sinf(angle);
        float const top = -tb_random_range(random, 60, 130);
        float const bottom = top + 54;
        tb_sheet(
            m,
            tb_vec(-x, top, -z),
            tb_vec(x, top - 8, z),
            tb_vec(x, bottom, z),
            tb_vec(-x, bottom + 8, -z),
            TB_HUE(30, 1),
            92);
    }
    return tb_mesh_finish(m, false);
}
