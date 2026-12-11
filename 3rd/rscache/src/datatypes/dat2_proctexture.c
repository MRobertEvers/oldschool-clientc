#include "dat2_proctexture.h"
#include "../rscache_alloc.h"

#include "../rscache_rev.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The texture graph and the materials table are canonical forms
 * (src/forms/gfx/proctex_v*.c, material_v*.c, proctex_parts.c); the profile's
 * revision table names the ones its cache stores, and whether its textures are
 * procedural at all.
 */

static const struct RSCache_GfxSlots*
proctex_slots_for_profile(const struct RSCache* cache)
{
    return &RSCache_ProfileRev(cache)->gfx;
}

bool
RSCache_Dat2UsesProcTextures(
    const struct RSCache* cache,
    bool materials_table_present)
{
    const struct RSCache_GfxSlots* slots = proctex_slots_for_profile(cache);

    /* The reference gates on the materials index existing, not on the revision alone. Keep
     * that: a cache can be new enough and still ship no table 26, and guessing would swap in
     * a decoder that rejects every record. */
    if( !materials_table_present )
        return false;
    return slots->procedural;
}

/* --- operation signature table -------------------------------------------------------- */

struct proctex_op_info
{
    const char* name;
    uint8_t input_count;
    bool is_monochrome;
    bool known;
};

/* Input counts and monochrome-ness come from each operation's constructor in
 * rs-map-viewer (`super(inputCount, isMonochrome)`). They are part of the *format*, not a
 * rendering choice: the input count decides how many wiring bytes follow the fields, so
 * getting one wrong desyncs the rest of the graph. */
static const struct proctex_op_info PROCTEX_OPS[RSCACHE_PROCTEX_OP_COUNT] = {
    [RSCACHE_PROCTEX_CONST_MONO] = { "const_mono", 0, true, true },
    [RSCACHE_PROCTEX_CONST_COLOUR] = { "const_colour", 0, false, true },
    [RSCACHE_PROCTEX_H_GRADIENT] = { "h_gradient", 0, true, true },
    [RSCACHE_PROCTEX_V_GRADIENT] = { "v_gradient", 0, true, true },
    [RSCACHE_PROCTEX_BRICKS] = { "bricks", 0, true, true },
    [RSCACHE_PROCTEX_BLUR] = { "blur", 1, false, true },
    [RSCACHE_PROCTEX_CLAMP] = { "clamp", 1, false, true },
    [RSCACHE_PROCTEX_ARITHMETIC] = { "arithmetic", 2, false, true },
    [RSCACHE_PROCTEX_CURVE] = { "curve", 1, true, true },
    [RSCACHE_PROCTEX_MIRROR] = { "mirror", 1, false, true },
    [RSCACHE_PROCTEX_GRADIENT] = { "gradient", 1, false, true },
    [RSCACHE_PROCTEX_COLOUR_STRIP] = { "colour_strip", 1, false, true },
    [RSCACHE_PROCTEX_DIAGONAL_GRADIENT] = { "diagonal_gradient", 0, true, true },
    [RSCACHE_PROCTEX_PSEUDO_RANDOM_NOISE] = { "pseudo_random_noise", 0, true, true },
    [RSCACHE_PROCTEX_WEAVE] = { "weave", 0, true, true },
    [RSCACHE_PROCTEX_VORONOI_NOISE] = { "voronoi_noise", 0, true, true },
    [RSCACHE_PROCTEX_HERRINGBONE] = { "herringbone", 0, true, true },
    [RSCACHE_PROCTEX_HSL] = { "hsl", 1, false, true },
    [RSCACHE_PROCTEX_TILING_SPRITE] = { "tiling_sprite", 0, false, true },
    [RSCACHE_PROCTEX_TRIG_WARP] = { "trig_warp", 3, false, true },
    [RSCACHE_PROCTEX_TILING] = { "tiling", 1, false, true },
    [RSCACHE_PROCTEX_MIXER] = { "mixer", 3, false, true },
    [RSCACHE_PROCTEX_INVERT] = { "invert", 1, false, true },
    [RSCACHE_PROCTEX_KALEIDOSCOPE] = { "kaleidoscope", 1, false, true },
    [RSCACHE_PROCTEX_GRAYSCALE] = { "grayscale", 1, true, true },
    [RSCACHE_PROCTEX_BRIGHTNESS] = { "brightness", 1, false, true },
    [RSCACHE_PROCTEX_BINARY] = { "binary", 1, true, true },
    [RSCACHE_PROCTEX_SQUARE_WAVEFORM] = { "square_waveform", 0, true, true },
    [RSCACHE_PROCTEX_IRREGULAR_BRICKS] = { "irregular_bricks", 0, true, true },
    [RSCACHE_PROCTEX_RASTERIZER] = { "rasterizer", 0, true, true },
    [RSCACHE_PROCTEX_RANGE] = { "range", 1, false, true },
    [RSCACHE_PROCTEX_MANDELBROT] = { "mandelbrot", 0, true, true },
    [RSCACHE_PROCTEX_EMBOSS] = { "emboss", 1, true, true },
    [RSCACHE_PROCTEX_COLOUR_EDGE_DETECT] = { "colour_edge_detect", 1, false, true },
    [RSCACHE_PROCTEX_PERLIN_NOISE] = { "perlin_noise", 0, true, true },
    [RSCACHE_PROCTEX_MONO_EDGE_DETECT] = { "mono_edge_detect", 1, true, true },
    [RSCACHE_PROCTEX_TEXTURE_SOURCE] = { "texture_source", 0, false, true },
    [RSCACHE_PROCTEX_OP37] = { "op37", 0, true, true },
    [RSCACHE_PROCTEX_LINE_NOISE] = { "line_noise", 0, true, true },
    [RSCACHE_PROCTEX_SPRITE_SOURCE] = { "sprite_source", 0, false, true },
};

bool
RSCache_ProcTexOpSignature(
    int op_type,
    int* out_input_count,
    bool* out_is_monochrome)
{
    if( op_type < 0 || op_type >= RSCACHE_PROCTEX_OP_COUNT || !PROCTEX_OPS[op_type].known )
        return false;
    if( out_input_count )
        *out_input_count = PROCTEX_OPS[op_type].input_count;
    if( out_is_monochrome )
        *out_is_monochrome = PROCTEX_OPS[op_type].is_monochrome;
    return true;
}

const char*
RSCache_ProcTexOpName(int op_type)
{
    if( op_type < 0 || op_type >= RSCACHE_PROCTEX_OP_COUNT || !PROCTEX_OPS[op_type].name )
        return "unknown";
    return PROCTEX_OPS[op_type].name;
}

/* --- materials ------------------------------------------------------------------------ */

struct RSCache_Dat2MaterialTable*
RSCache_Dat2MaterialTableNewDecodeProfile(
    const struct RSCache* cache,
    const char* data,
    int data_size)
{
    const struct RSCache_MaterialForm* form = proctex_slots_for_profile(cache)->materials;
    assert(form);
    return form->new_decode((const uint8_t*)data, data_size);
}

void
RSCache_Dat2MaterialTableFree(struct RSCache_Dat2MaterialTable* table)
{
    if( !table )
        return;
    RSCACHE_FREE(table->materials);
    RSCACHE_FREE(table);
}

/* --- texture graph -------------------------------------------------------------------- */

struct RSCache_Dat2ProcTexture*
RSCache_Dat2ProcTextureNewDecodeProfile(
    const struct RSCache* cache,
    const char* data,
    int data_size,
    int texture_id)
{
    const struct RSCache_ProcTexForm* form = proctex_slots_for_profile(cache)->proctex;
    assert(form);
    return form->new_decode((const uint8_t*)data, data_size, texture_id);
}

void
RSCache_Dat2ProcTextureFree(struct RSCache_Dat2ProcTexture* texture)
{
    int i;

    if( !texture )
        return;

    if( texture->operations )
    {
        for( i = 0; i < texture->_alloc_count; i++ )
            if( texture->operations[i].type == RSCACHE_PROCTEX_RASTERIZER )
                RSCACHE_FREE(texture->operations[i].u.rasterizer.shapes);
        RSCACHE_FREE(texture->operations);
    }
    RSCACHE_FREE(texture->sprite_dependencies);
    RSCACHE_FREE(texture->texture_dependencies);
    RSCACHE_FREE(texture);
}
