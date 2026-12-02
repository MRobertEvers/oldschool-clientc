#ifndef TORIRS_FONT_FROM_RSCACHE_H
#define TORIRS_FONT_FROM_RSCACHE_H

#include <stdbool.h>

struct RSCache;
struct RSCache_Dat2DiskArchive;
struct ToriRS_Font;

/**
 * Takes ownership of both archives (frees them).
 * Font glyphs come from the fonts table; pixel data from the sprites table (same id).
 * `profile` selects the metrics blob layout (OldSchool 257-byte vs RS2 263-byte).
 */
struct ToriRS_Font*
ToriRS_FontFromDat2Archives(
    const struct RSCache* profile,
    struct RSCache_Dat2DiskArchive* font_archive,
    struct RSCache_Dat2DiskArchive* sprite_archive,
    int font_id);

/**
 * The widths a dat2 font measures text with (ToriRS_Font::draw_width), from
 * its metrics alone (the fonts table's record; no glyph sprites): what
 * parawidth and paraheight need, as the reference measures with the metrics it
 * holds resident from boot (deob Statics.java 54355-54380, class3). A glyph
 * whose metrics state no advance takes 4 where a full font would take its
 * sprite's width + 2. Takes ownership of `font_archive`. False when the
 * record does not decode.
 */
bool
ToriRS_FontDrawWidthsFromDat2Metrics(
    const struct RSCache* profile,
    struct RSCache_Dat2DiskArchive* font_archive,
    int out_draw_width[256]);

struct RSCache_FileListDat;

/**
 * Decode a dat1 title-jagfile font ("<font_name>.dat" + "index.dat", e.g. "b12").
 * Does not free the jagfile.
 *
 * The stem also selects the GLYPH LAYOUT, because in this cache family that is
 * what a stem is for. LostCity's 2004 builds ship "b12" -- 94 glyph records in
 * CHARSET order -- and its 2005 builds ship "b12_full" beside it: 256 records
 * indexed by character code. Two names, two layouts, one archive; the client
 * that asks for "b12_full" is asking for the second, and the `_full` suffix is
 * the cache's own name for it rather than a heuristic invented here. Which
 * stem a world uses is stated in its revconfig (`[font:b12] font_name=`), so
 * the choice is data, not detection.
 */
struct ToriRS_Font*
ToriRS_FontFromDat1Jagfile(
    struct RSCache_FileListDat* title_jagfile,
    char const* font_name);

#endif
