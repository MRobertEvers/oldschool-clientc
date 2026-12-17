#ifndef RSCACHE_PACKSOURCES_H
#define RSCACHE_PACKSOURCES_H

/*
 * A pack's sources: `pack/<world>/<kind>.packsources` (docs/PACK_REVCONFIG.md,
 * "Sources and includes"). Every file the pack is built from, one path from the
 * content root per line; lines starting `//`, `;` or `#` are comments. Nothing
 * is found by walking a folder or by matching an extension: a file is built
 * when a pack's sources name it, and only then.
 *
 * script.packsources   the .rs2 and .constant files sscompile compiles
 * spawn.packsources    the .spawn files of the mapspawns index, in load order
 * <type>.packsources   the record files of one config type (dbtable, varp, ...)
 *
 * The one reader every C consumer shares (sscompile, torirspack, cachepack).
 * It refuses, naming `<list>:<line>`:
 *   - a folder line (`scripts/areas/torirs/`) and an `<official> -> <copy>`
 *     line: the retired forms (one line per file is what a list writes instead);
 *   - a file whose extension is not one the list takes;
 *   - a file named twice.
 * Whether each listed file exists is the consumer's to say (it opens it).
 */

#include <stddef.h>

struct RSCache_PackSources
{
    /** Each listed path as written (relative to the content root), in order. */
    char** paths;
    /** Its 1-based line in the list. */
    int* lines;
    /** Which of the reader's `tails` it ends with. */
    int* kinds;
    int count;
};

/**
 * Read `list`. `tails` are the extensions the list takes (".rs2", ...).
 * Returns 1, or 0 with one sentence in `why` (the list missing included).
 */
int
RSCache_PackSourcesRead(
    const char* list,
    const char* const* tails,
    int tail_count,
    struct RSCache_PackSources* out,
    char* why,
    size_t why_size);

void
RSCache_PackSourcesFree(struct RSCache_PackSources* sources);

#endif
