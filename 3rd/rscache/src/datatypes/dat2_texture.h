#ifndef RSCACHE_DATATYPES_DAT2_TEXTURE_H
#define RSCACHE_DATATYPES_DAT2_TEXTURE_H

#include "../rscache_profile.h"

#include <stdbool.h>

enum RSCache_Dat2TextureDirection
{
    RSCACHE_TEXTURE_DIRECTION_NONE = 0,
    RSCACHE_TEXTURE_DIRECTION_V_DOWN = 1,
    RSCACHE_TEXTURE_DIRECTION_U_DOWN = 2,
    RSCACHE_TEXTURE_DIRECTION_V_UP = 3,
    RSCACHE_TEXTURE_DIRECTION_U_UP = 4,
};

static const int RSCache_Dat2TextureUDirection[] = { 0, 0, -1, 0, 1 };

static const int RSCache_Dat2TextureVDirection[] = { 0, -1, 0, 1, 0 };

struct RSCache_Dat2Texture
{
    int _id;

    int average_hsl;
    bool opaque;

    int* sprite_ids;
    int sprite_ids_count;

    int* sprite_types;
    int* transforms;
    /** texture_v1: the `count - 1` bytes after the sprite types that the
     *  client reads and ignores, kept so the record writes back byte for
     *  byte. NULL for count <= 1, from texture_v2, or in a hand-built record
     *  (written as zeros). */
    int* sprite_unread;

    // See direction above.
    int animation_direction;

    // Pixels per time unit
    int animation_speed;
};

/*
 * Record layouts are canonical forms (src/forms/gfx/gfx_forms.h):
 *
 *  texture_v1  the multi-sprite definition: sprite ids, types and transforms.
 *  texture_v2  modern OSRS (rev >= 233) simplified single-sprite record — spriteId u16,
 *              averageHsl u16, opaque u8, animationDirection u8, animationSpeed u8
 *              (xrsps SpriteTextureLoader.decodeSimplified). Seven bytes, fixed.
 *
 * A cache's revision table names its form (`rev->gfx.texture`).
 */

#define RSCACHE_TEXTURE_V2_LENGTH 7

/**
 * Encode a texture record in the form the profile's revision table names.
 *
 * Every decoded record re-encodes byte for byte: texture_v1 keeps the run of
 * `count - 1` bytes after the sprite types that the client ignores
 * (`sprite_unread`; a hand-built record without it writes zeros there).
 *
 * Returns 0 for a texture the layout cannot hold: a field past its byte width,
 * a negative sprite count, or (texture_v2) a sprite count other than 1.
 */
uint32_t
RSCache_Dat2TextureEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2Texture* texture,
    uint8_t* out,
    uint32_t out_capacity);

/** NULL for a record shorter than its layout. */
struct RSCache_Dat2Texture*
RSCache_Dat2TextureNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int length);

void
RSCache_Dat2TextureFree(struct RSCache_Dat2Texture* texture);
void
RSCache_Dat2TextureFreeInplace(struct RSCache_Dat2Texture* texture);
/** Decode a texture_v1 record into a zeroed `texture`. NULL for a record
 *  shorter than its layout, with nothing left allocated in `texture`. */
struct RSCache_Dat2Texture*
RSCache_Dat2TextureDecodeInplace(
    struct RSCache_Dat2Texture* texture,
    char* buffer,
    int buffer_size);

#endif
