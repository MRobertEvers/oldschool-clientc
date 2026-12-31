#ifndef RSCACHE_FORMS_GFX_FORMS_H
#define RSCACHE_FORMS_GFX_FORMS_H

/*
 * Graphics canonical forms: sprite-backed textures, procedural textures and
 * their materials table, sprite packs, font metrics.
 *
 * OWNED BY THE GFX AREA AGENT (src/forms/README.md).
 *
 *   form              layout
 *   texture_v1        the multi-sprite record: hsl u16, opaque i8, count u8,
 *                     sprite ids, types, an unread run, transforms, animation
 *                     (everything but OldSchool 233+)
 *   texture_v2        the simplified seven-byte single-sprite record
 *                     (OldSchool 233+; xrsps SpriteTextureLoader.decodeSimplified)
 *
 *   proctex_v1        an operation graph, then the colour and alpha output
 *                     selectors, then the tail (RS2 before 537)
 *   proctex_v2        as v1 with a third, monochrome ("mod") output selector
 *                     after the alpha one (RS2 537+)
 *
 *   material_v1       the column-major materials table with the `alpha` column,
 *                     and an extended block without combine/alpha-mode columns
 *                     (RS2 before 582)
 *   material_v2       no `alpha` column; the extended block ends with
 *                     combine_mode, shader_param2 and alpha_mode columns
 *                     (RS2 629+; 582..628 would be a third layout with both
 *                     the alpha and the combine columns, and has no table)
 *
 *   sprite_pack_v1    a sprite pack; a stored alpha plane is used as stored
 *   sprite_pack_v2    the same bytes; a stored alpha plane is then forced
 *                     opaque wherever the palette index is non-zero
 *                     (OldSchool 232+, RuneLite's dropped `else`)
 *
 *   font_metrics_v1   257 bytes: advance[256], ascent (OldSchool, dat1)
 *   font_metrics_v2   263 bytes: 2 reserved, advance[256], ascent, 4 trailing
 *                     vertical-metric bytes (RS2 dat2)
 */

#include <stdbool.h>
#include <stdint.h>

struct RSCache_Dat2Texture;
struct RSCache_Dat2ProcTexture;
struct RSCache_Dat2MaterialTable;
struct RSCache_Dat2SpritePack;
struct RSCache_Dat2FontMetrics;

/** One sprite-backed texture record layout. */
struct RSCache_TextureForm
{
    const char* name;
    /** Fill a zeroed `def` from `length` bytes. Returns `def`, or NULL for a
     *  record shorter than its layout (nothing left allocated in `def`). */
    struct RSCache_Dat2Texture* (*decode)(
        struct RSCache_Dat2Texture* def,
        const uint8_t* data,
        int length);
    /** Bytes written; 0 for a texture the layout cannot hold. Asserts
     *  (through the buffer) when `out` is too small. */
    uint32_t (*encode)(
        const struct RSCache_Dat2Texture* texture,
        uint8_t* out,
        uint32_t out_capacity);
};

/** One procedural texture (operation graph) layout. */
struct RSCache_ProcTexForm
{
    const char* name;
    /** NULL for a record with no operations or a bad count, and for one
     *  whose reads run past its end (a truncated record). A graph that
     *  reaches an operation type or field it does not know stops there and is
     *  returned with a short `_consumed`. */
    struct RSCache_Dat2ProcTexture* (*new_decode)(
        const uint8_t* data,
        int data_size,
        int texture_id);
};

/** One materials-table layout. */
struct RSCache_MaterialForm
{
    const char* name;
    /** NULL for fewer than two bytes, and for a table whose columns run past
     *  its end (a truncated table). */
    struct RSCache_Dat2MaterialTable* (*new_decode)(
        const uint8_t* data,
        int data_size);
};

/** One sprite-pack reading. Both forms share the byte layout and encoder; they
 *  differ in what a stored alpha plane means. */
struct RSCache_SpritePackForm
{
    const char* name;
    /** NULL for fewer than seven bytes, or a pack whose sprite sizes do not fit
     *  an int. Not normalised (RSCache_Dat2SpritePackNewDecode does that). */
    struct RSCache_Dat2SpritePack* (*new_decode)(
        const uint8_t* data,
        int length);
    uint32_t (*encode)(
        const struct RSCache_Dat2SpritePack* pack,
        uint8_t* out,
        uint32_t out_capacity);
    uint32_t (*encode_bound)(const struct RSCache_Dat2SpritePack* pack);
};

/** One font-metrics blob layout. */
struct RSCache_FontMetricsForm
{
    const char* name;
    /** False when the blob is shorter than the layout (an expected miss). */
    bool (*decode)(
        const uint8_t* data,
        int data_size,
        struct RSCache_Dat2FontMetrics* out);
    /** Write the layout's bytes to `out` (room for the layout's size); 0
     *  for a value a byte cannot carry. */
    uint32_t (*encode)(
        const struct RSCache_Dat2FontMetrics* metrics,
        uint8_t* out);
};

extern const struct RSCache_TextureForm RSCACHE_TEXTURE_V1;
extern const struct RSCache_TextureForm RSCACHE_TEXTURE_V2;
extern const struct RSCache_ProcTexForm RSCACHE_PROCTEX_V1;
extern const struct RSCache_ProcTexForm RSCACHE_PROCTEX_V2;
extern const struct RSCache_MaterialForm RSCACHE_MATERIAL_V1;
extern const struct RSCache_MaterialForm RSCACHE_MATERIAL_V2;
extern const struct RSCache_SpritePackForm RSCACHE_SPRITE_PACK_V1;
extern const struct RSCache_SpritePackForm RSCACHE_SPRITE_PACK_V2;
extern const struct RSCache_FontMetricsForm RSCACHE_FONT_METRICS_V1;
extern const struct RSCache_FontMetricsForm RSCACHE_FONT_METRICS_V2;

#endif
