#include "tb_textures.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>

#define SIZE TB_TEXTURE_SIZE

static uint32_t
hash2(
    int a,
    int b)
{
    uint32_t q = (uint32_t)a * 73856093u ^ (uint32_t)b * 19349663u;
    q ^= q >> 13;
    q *= 0x5bd1e995u;
    return q ^ q >> 15;
}

static int
channel(int v)
{
    /* Never 0: an all-zero texel is a hole. */
    return v < 1 ? 1 : v > 255 ? 255 : v;
}

static int
rgb(int r,
    int g,
    int b)
{
    return channel(r) << 16 | channel(g) << 8 | channel(b);
}

static int
stone(
    int u,
    int v,
    int grain)
{
    int const row = v / 21, shifted = (u + row * 23) & 127, block = shifted / 32;
    int const tone = (int)(hash2(row, block) % 26) + grain;
    int const edge = v % 21 < 4 || shifted % 32 < 4 ? 16 : 0;
    int const shade = v % 21 > 18 ? 20 : 0;
    if( v % 21 < 2 || shifted % 32 < 2 )
        return rgb(88, 84, 78);
    return rgb(
        138 + tone + edge - shade, 132 + tone + edge - shade, 122 + tone * 3 / 4 + edge - shade);
}

static int
planks(
    int u,
    int v,
    int grain)
{
    int const plank = u / 18;
    float const wave = (float)v * 0.13f + (float)plank * 2.1f + 1.3f * sinf((float)u * 0.7f);
    int const tone = (int)(7.0f * sinf(wave)) + (int)(hash2(plank, 3) % 16);
    int const seam = v % 64 < 2 ? 26 : 0;
    if( u % 18 < 1 )
        return rgb(52, 34, 18);
    return rgb(
        128 + tone + grain - seam, 88 + tone * 3 / 4 + grain / 2 - seam, 46 + tone / 2 - seam);
}

static int
water(
    int u,
    int v)
{
    float const a = (float)u * 0.0491f, b = (float)v * 0.0491f;
    float const s = 13.0f * sinf(a + 2.2f * sinf(b)) + 12.0f * sinf(2 * b + 1.7f * sinf(2 * a));
    int const glint = s > 17.0f ? 26 : 0;
    return rgb(44 + (int)(s * 0.8f) + glint, 78 + (int)s + glint, 118 + (int)(s * 1.2f) + glint);
}

static int
roof(
    int u,
    int v,
    int grain)
{
    int const row = v / 16, shifted = (u + (row & 1) * 8) & 127, tile = shifted / 16;
    int const curve = (int)(9.0f * sinf((float)(shifted % 16) * 0.196f));
    int const tone = (int)(hash2(row, tile) % 22), lip = v % 16 < 5 ? 18 : 0;
    int const gap = shifted % 16 < 1 ? 26 : 0;
    if( v % 16 < 2 )
        return rgb(70, 30, 22);
    return rgb(
        126 + tone + curve - lip + grain / 2 - gap,
        58 + (tone + curve - lip) / 2 + grain / 3 - gap / 2,
        40 + (tone + curve) / 3 + grain / 3 - gap / 3);
}

/* Running water: slate blue, lighter in slow bands, flecked with white. */
static int
river(
    int u,
    int v)
{
    float const a = (float)u * 0.0491f, b = (float)v * 0.0491f;
    float const s = 7.0f * sinf(2 * a + 1.4f * sinf(b)) + 6.0f * sinf(b + 1.1f * sinf(3 * a));
    int const grain = (int)(hash2(u, v) % 9);
    uint32_t const q = hash2(u / 2 + 51, v / 2 + 17);
    int const fleck = q % 61 == 0 ? 74 : q % 23 == 0 ? 26 : 0;
    return rgb(66 + (int)s + grain + fleck, 92 + (int)s + grain + fleck, 122 + (int)s + grain + fleck);
}

/** The same, still and green. */
static int
marsh(
    int u,
    int v)
{
    int const w = river(u, v), light = ((w >> 8) & 255) - 92;
    return rgb(74 + light * 3 / 4, 118 + light, 106 + light * 3 / 4);
}

/* Cells round a jittered `across` x `across` grid of centres. Wraps. Gives the
 * cell's own random number and how near its edge the point is. */
static uint32_t
cells(
    int u,
    int v,
    int across,
    int seed,
    float* edge)
{
    float const size = (float)SIZE / (float)across;
    float nearest = 1e9f, second = 1e9f;
    uint32_t mine = 0;
    for( int a = -1; a <= 1; a++ )
        for( int b = -1; b <= 1; b++ )
        {
            int const gx = u * across / SIZE + a, gy = v * across / SIZE + b;
            uint32_t const q =
                hash2((gx + across) % across + seed, (gy + across) % across + seed * 3);
            float const dx = ((float)gx + 0.2f + (float)(q % 64) / 107) * size - (float)u;
            float const dy = ((float)gy + 0.2f + (float)((q >> 8) % 64) / 107) * size - (float)v;
            float const distance = sqrtf(dx * dx + dy * dy);
            if( distance < nearest )
            {
                second = nearest;
                nearest = distance;
                mine = q;
            }
            else if( distance < second )
                second = distance;
        }
    *edge = second - nearest;
    return mine;
}

static int
cobble(
    int u,
    int v,
    int grain)
{
    float edge;
    int const tone = (int)(cells(u, v, 7, 13, &edge) >> 16 & 31);
    if( edge < 2.2f )
        return rgb(66 + grain, 64 + grain, 60 + grain);
    return rgb(112 + tone + grain, 109 + tone + grain, 104 + tone + grain);
}

/* Crazy paving in cream, grey and rose. */
static int
mosaic(
    int u,
    int v,
    int grain)
{
    static const int stone_of[4][3] = {
        { 176, 162, 150 }, { 160, 124, 116 }, { 150, 146, 144 }, { 184, 172, 158 } };
    float edge;
    uint32_t const q = cells(u, v, 6, 29, &edge);
    const int* const c = stone_of[q >> 16 & 3];
    int const tone = (int)(q >> 20 & 15) + grain - 12;
    if( edge < 2.0f )
        return rgb(112 + grain, 98 + grain, 92 + grain);
    return rgb(c[0] + tone, c[1] + tone, c[2] + tone);
}

/* Irregular flagstones: the nearest of a jittered grid of centres, dark where
 * two are equally near. Wraps, so tiles join. */
static int
paving(
    int u,
    int v,
    int grain)
{
    float nearest = 1e9f, second = 1e9f;
    int tone = 0;
    for( int a = -1; a <= 1; a++ )
        for( int b = -1; b <= 1; b++ )
        {
            int const gx = u * 5 / SIZE + a, gy = v * 5 / SIZE + b;
            uint32_t const q = hash2((gx + 5) % 5 + 9, (gy + 5) % 5 + 31);
            float const dx = (float)gx * 25.6f + 5 + (float)(q % 16) - (float)u;
            float const dy = (float)gy * 25.6f + 5 + (float)((q >> 8) % 16) - (float)v;
            float const distance = sqrtf(dx * dx + dy * dy);
            if( distance < nearest )
            {
                second = nearest;
                nearest = distance;
                tone = (int)((q >> 16) % 24);
            }
            else if( distance < second )
                second = distance;
        }
    if( second - nearest < 2.4f )
        return rgb(98, 92, 80);
    return rgb(142 + tone + grain, 134 + tone + grain, 116 + tone + grain);
}

/* Overlapping leaves on nothing. About half of it is hole. */
static int
leaves(
    int u,
    int v)
{
    int colour = 0;
    for( int i = 0; i < 70; i++ )
    {
        uint32_t const q = hash2(i + 1, 77);
        int const cx = (int)(q & 127), cy = (int)(q >> 8 & 127);
        int dx = ((u - cx + 64) & 127) - 64, dy = ((v - cy + 64) & 127) - 64;
        if( q >> 16 & 1 )
        {
            int const swap = dx;
            dx = dy;
            dy = swap;
        }
        if( dx * dx * 4 + dy * dy * 16 < 380 )
        {
            int const tone = (int)(q >> 20 & 31) - (dy > 0 ? 14 : 0) + (dy == 0 ? 20 : 0);
            colour = rgb(48 + tone, 92 + tone, 22 + tone / 2);
        }
    }
    return colour;
}

static int
lattice(
    int u,
    int v,
    int grain)
{
    int const a = (u + v) & 31, b = (u - v) & 31;
    if( a < 6 )
        return rgb(120 + grain - a * 5, 84 + grain - a * 4, 46);
    if( b < 6 )
        return rgb(96 + grain - b * 4, 66 + grain - b * 3, 36);
    return 0;
}

bool
tb_texture_has_holes(int texture)
{
    return texture == TB_TEXTURE_LEAVES || texture == TB_TEXTURE_LATTICE;
}

struct TbTextures*
tb_textures_new(void)
{
    struct TbTextures* t = malloc(sizeof(*t));
    assert(t);
    for( int i = 0; i < TB_TEXTURE_TEXELS; i++ )
    {
        int const u = i % SIZE, v = i / SIZE, grain = (int)(hash2(u / 2, v / 2) % 9);
        int const picture[TB_TEXTURE_COUNT] = {
            [TB_TEXTURE_STONE] = stone(u, v, grain),
            [TB_TEXTURE_PLANKS] = planks(u, v, grain),
            [TB_TEXTURE_WATER] = water(u, v),
            [TB_TEXTURE_ROOF] = roof(u, v, grain),
            [TB_TEXTURE_PAVING] = paving(u, v, grain),
            [TB_TEXTURE_LEAVES] = leaves(u, v),
            [TB_TEXTURE_LATTICE] = lattice(u, v, grain),
            [TB_TEXTURE_RIVER] = river(u, v),
            [TB_TEXTURE_COBBLE] = cobble(u, v, grain),
            [TB_TEXTURE_MOSAIC] = mosaic(u, v, grain),
            [TB_TEXTURE_MARSH] = marsh(u, v),
        };
        for( int k = 0; k < TB_TEXTURE_COUNT; k++ )
        {
            int const solid = picture[k] ? picture[k] : rgb(30, 44, 16);
            /* The three gates get matched pictures. Pictures with no holes of
             * their own are given a regular set, so a keyed kernel has some. */
            bool const hole =
                tb_texture_has_holes(k) ? picture[k] == 0 : (u & 24) == 8 && (v & 24) == 8;
            t->base[k][i] = picture[k];
            t->opaque[k][i] = (int)(0xFF000000u | (unsigned)solid);
            t->keyed[k][i] = hole ? 0 : (int)(0xFF000000u | (unsigned)solid);
            t->alpha[k][i] =
                (int)((hole ? 0u : 0x60000000u + ((unsigned)(u ^ v) << 24)) | (unsigned)solid);
        }
    }
    return t;
}

void
tb_textures_free(struct TbTextures* textures)
{
    free(textures);
}
