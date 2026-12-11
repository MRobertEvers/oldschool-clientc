#ifndef CP_SPRITE_H
#define CP_SPRITE_H

/*
 * The decode half of cachepack's sprite codec (cp_decode.c, `sprites`): which
 * reading of a pack's bytes the BMPs show.
 *
 * A stored alpha plane means different things by era -- sprite_pack_v1 keeps
 * it, sprite_pack_v2 (OldSchool 232+) forces every non-zero palette index
 * opaque after it -- and the library answers that through the profile's
 * revision table (`rev->gfx.sprites`, src/revisions/slots/slots_gfx.h). These
 * go through the same entry point, so the BMP of a sprite is what the client
 * built from that cache draws, never a second rule kept here.
 *
 * In its own file, not cp_decode.c, so the rscache test suite can link it
 * (test/test_contract_fixes.c) without the rest of cachepack.
 */

struct RSCache;
struct RSCache_Dat2SpritePack;

/** Decode a pack as `profile`'s revision table reads it, not normalised (the
 *  pack's geometry is written to pack.meta as stored). NULL when the library
 *  refuses the bytes. Release with RSCache_Dat2SpritePackFree. */
struct RSCache_Dat2SpritePack*
cp_sprite_pack_decode(
    const struct RSCache* profile,
    const unsigned char* payload,
    int size);

/**
 * Sprite `sprite_index` as the BMP holds it: crop_width * crop_height pixels of
 * (alpha << 24) | rgb into `out`. The alpha is the decoded pack's -- the form's
 * reading -- and an index-0 pixel keeps its colour and alpha (the read-back
 * needs them to find the index again). A palette index past the palette is
 * colour 0.
 */
void
cp_sprite_bmp_pixels(
    const struct RSCache_Dat2SpritePack* pack,
    int sprite_index,
    int* out);

#endif
