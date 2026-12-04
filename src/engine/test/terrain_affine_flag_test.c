/*
 * A textured terrain tile asks for the affine texture kernels; an untextured
 * one asks for nothing.
 *
 * world_decode_tile is the one place that knows a ToriDraw_Model is terrain,
 * so it is where TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES is set -- and the raster
 * reads the flag per model (toridraw_affine_flag_test.c proves that half).
 * This pins the other half: the tile decoder sets exactly that bit, on exactly
 * the tiles that carry a texture, and no other render flag but
 * TORIDRAW_MODEL_FLAG_TERRAIN, which every tile carries. An untextured tile
 * carrying TERRAIN alone is the negative control; it is also the z-buffer
 * regression guard's concern (bit 0 must never leak onto terrain).
 *
 * Build and run:
 *   make -C src test-terrain-affine-flag
 */
#include "engine/world_builder/world_decode_tile.h"
#include "toridraw_model.h"
#include "toridraw_types.h"

#include <stdio.h>

static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            failures++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fputc('\n', stderr);                                                                   \
        }                                                                                          \
    } while( 0 )

static struct ToriDraw_Model*
decode(int shape, int rotation, int texture_id)
{
    /* Flat, evenly lit, an underlay and an overlay colour: every shape builds
     * with these, and nothing about the flag depends on them. */
    return world_decode_tile(shape, rotation, texture_id, 0, 0, 0, 0, 96, 96, 96, 96, 1000, 2000);
}

int
main(void)
{
    /* Every shape, every rotation: the textured branch is shared, but the
     * shapes differ in which faces exist, and a decoder that set the flag in
     * a shape-specific arm would pass on shape 0 alone. */
    for( int shape = 0; shape < 13; shape++ )
        for( int rotation = 0; rotation < 4; rotation++ )
        {
            struct ToriDraw_Model* textured = decode(shape, rotation, 5);
            struct ToriDraw_Model* plain = decode(shape, rotation, -1);

            CHECK(textured, "shape %d rot %d: textured tile did not build", shape, rotation);
            CHECK(plain, "shape %d rot %d: untextured tile did not build", shape, rotation);
            if( textured )
            {
                CHECK(
                    textured->face_textures != NULL,
                    "shape %d rot %d: textured tile carries no face textures",
                    shape,
                    rotation);
                CHECK(
                    textured->flags ==
                        (TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES | TORIDRAW_MODEL_FLAG_TERRAIN),
                    "shape %d rot %d: textured tile flags are 0x%02x, expected only "
                    "TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES | TORIDRAW_MODEL_FLAG_TERRAIN (0x%02x)",
                    shape,
                    rotation,
                    textured->flags,
                    TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES | TORIDRAW_MODEL_FLAG_TERRAIN);
                ToriDraw_ModelFree(textured);
            }
            if( plain )
            {
                CHECK(
                    plain->face_textures == NULL,
                    "shape %d rot %d: untextured tile carries face textures",
                    shape,
                    rotation);
                CHECK(
                    plain->flags == TORIDRAW_MODEL_FLAG_TERRAIN,
                    "shape %d rot %d: untextured tile flags are 0x%02x, expected only "
                    "TORIDRAW_MODEL_FLAG_TERRAIN",
                    shape,
                    rotation,
                    plain->flags);
                ToriDraw_ModelFree(plain);
            }
        }

    /*
     * The low-memory ground (world_decode_tile_untextured): the textured
     * overlay drawn gouraud -- no texture, no affine flag -- every overlay
     * face in the ground colour at the lightness the reference blends:
     * light 96 x (39248 & 0x7F = 80) / 160 = 48 (World.method93), / 128 = 60
     * (deob class112.method3919). The underlay keeps its own colour.
     */
    CHECK(terrain_lowmem_ground_colour(39248, 96, 160) == (39248 & 0xFF80) + 48, "2004 blend");
    CHECK(terrain_lowmem_ground_colour(39248, 96, 128) == (39248 & 0xFF80) + 60, "OSRS blend");
    CHECK(terrain_lowmem_ground_colour(39248, 0, 160) == (39248 & 0xFF80) + 2, "dark clamps to 2");
    CHECK(terrain_lowmem_ground_colour(127, 127, 128) == 126, "bright clamps to 126");
    for( int shape = 0; shape < 13; shape++ )
        for( int rotation = 0; rotation < 4; rotation++ )
        {
            int overlay_faces = 0;
            struct ToriDraw_Model* flat = world_decode_tile_untextured(
                shape, rotation, 0, 0, 0, 0, 96, 96, 96, 96, 1000, 39248, 160);

            CHECK(flat, "shape %d rot %d: low-memory tile did not build", shape, rotation);
            if( !flat )
                continue;
            CHECK(flat->face_textures == NULL, "shape %d rot %d: low-memory tile textured", shape, rotation);
            CHECK(
                flat->flags == TORIDRAW_MODEL_FLAG_TERRAIN,
                "shape %d rot %d: low-memory tile flags 0x%02x",
                shape,
                rotation,
                flat->flags);
            for( int f = 0; f < flat->face_count; f++ )
            {
                if( (flat->face_colors_a[f] & 0xFF80) != (39248 & 0xFF80) )
                    continue;
                overlay_faces++;
                CHECK(
                    flat->face_colors_a[f] == (39248 & 0xFF80) + 48 &&
                        flat->face_colors_b[f] == (39248 & 0xFF80) + 48,
                    "shape %d rot %d face %d: ground colour %d/%d",
                    shape,
                    rotation,
                    f,
                    flat->face_colors_a[f],
                    flat->face_colors_b[f]);
            }
            /* Shape 0 is the plain underlay; every other has overlay faces. */
            CHECK(shape == 0 || overlay_faces > 0, "shape %d rot %d: no ground face", shape, rotation);
            ToriDraw_ModelFree(flat);
        }

    if( failures )
    {
        fprintf(stderr, "terrain affine flag: %d failure(s)\n", failures);
        return 1;
    }
    printf("terrain affine flag: all checks passed\n");
    return 0;
}
