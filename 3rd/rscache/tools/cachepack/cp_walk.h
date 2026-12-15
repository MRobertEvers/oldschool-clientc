#ifndef RSCACHE_TOOLS_CACHEPACK_CP_WALK_H
#define RSCACHE_TOOLS_CACHEPACK_CP_WALK_H

/*
 * Finding content by extension, the way LostCity's packer does
 * (`engine/tools/pack/config/PackShared.ts:89` `readDirTree`, then `findFiles`
 * per extension).
 *
 * **Declared roots, not the whole tree.** LostCity walks one root because its
 * content tree is small. Ours is not: models 61,615 files, sprites 20,266, maps
 * 17,599, scripts 12,654 — about 112,000 in total, and none of them is found this
 * way. Assets are addressed through their pack file and stay that way. The roots
 * that matter here are tiny by comparison: `configs/` is 40 files and
 * `server/scripts/` is 64.
 *
 * **The revision's files first, then by path.** A record is stated once, in
 * one file (cp_merge.h), so no file overrides another; the order is only the
 * order records are met in, and it is fixed: never `readdir` order, which is the
 * lesson `cp_assets.h` already records for archive members. A world's whole copy
 * of a revision file (server/scripts/<world>/replaces/<path>) is the revision's
 * file as the world states it, and sorts where the official file would.
 *
 * **Matching is last-dot equality, not a suffix test.** `all.npc` is a `.npc` file;
 * `all.npc.compack` is a `.compack` file and not a `.npc` one. A suffix test
 * happens to give the same answers for every name in this tree today — that was
 * checked, not assumed — but it says something weaker than what is meant, and the
 * coincidence is not worth depending on.
 */

#include <stdbool.h>
#include <stddef.h>

enum
{
    CP_WALK_MAX_ROOTS = 12,
    /** Longest path the walk will record. */
    CP_WALK_PATH = 1024,
};

struct CP_WalkFile
{
    char path[CP_WALK_PATH];
    /** Extension after the final `.`, without the dot. Empty when there is none. */
    char ext[32];
    /** 1 when it is a file of the revision's records: under the export's
     *  folder (`<rank0_root>/`), the revision's own folder of an organized type
     *  (server/scripts/<rev>/), or a world's copy of one of the latter's files
     *  (server/scripts/<world>/replaces/<path>). cp_walk_revision. */
    int revision;
    /** A copy's offset of `<path>` after `replaces/` (0 for any other file):
     *  it sorts as server/scripts/<rev>/<path>. */
    int copy_tail;
};

struct CP_Walk
{
    struct CP_WalkFile* files;
    int count;
    int capacity;
    /** `files` indices in order (the revision's first, then path), built by the
     *  first cp_walk_find. */
    int* order;
    int ordered;
    /** cp_walk_listed: the config types whose list names no export (one bit
     *  per CP_TypeId): their records are in the revision's own folder
     *  (cp_merge_organized_set). */
    unsigned organized_mask;
    /** `<srcdir>/server/scripts/<rev>/`: where a copy sorts. */
    char revision_root[CP_WALK_PATH];
};


/**
 * The record files a world's lists name (docs/PACK_REVCONFIG.md, "A pack's
 * sources"): `<listdir>/<type>.packsources` for every config type, and the
 * `.constant` lines of `<listdir>/script.packsources` (the `^constants`
 * records read). Nothing is walked. A file under `<srcdir>/<rank0_root>/` (the
 * revision's export folder, the first `[sources] configs` root), and, for an
 * organized type, one under server/scripts/<rev>/ or a world's copy of such a
 * file, is the revision's (CP_WalkFile.revision): cp_walk_find answers with the
 * revision's files first, then by path. Read by rscache_packsources.h's one
 * reader; 1, or 0 with one sentence in `why` (a list missing, a retired line, a
 * file named twice).
 */
int
cp_walk_listed(
    struct CP_Walk* walk,
    const char* srcdir,
    const char* listdir,
    const char* rank0_root,
    char* why,
    size_t why_size);

/**
 * Paths whose extension equals `ext`: the revision's files first, then by path.
 *
 * `out_paths` is filled with borrowed pointers into `walk`; the caller does not
 * free them. Returns how many matched.
 */
int
cp_walk_find(
    const struct CP_Walk* walk,
    const char* ext,
    const char** out_paths,
    int out_capacity);

/** Every cp_walk_find answer is handed to `observer` while one is set (NULL:
 *  none): torirspack's following build notes which files of a kind a config
 *  type found, so a file made for another type does not move it. */
/** 1 when `path`, a pointer cp_walk_find answered, is a file of the revision's
 *  records (CP_WalkFile.revision). */
int
cp_walk_revision(
    const struct CP_Walk* walk,
    const char* path);

/** 1 when `path`, a pointer cp_walk_find answered, is a world's whole copy of a
 *  revision file (server/scripts/<world>/replaces/<path>): the world's
 *  statement of the revision's records. */
int
cp_walk_copy(
    const struct CP_Walk* walk,
    const char* path);

void
cp_walk_observe(
    void (*observer)(void* user, const char* ext, const char* const* paths, int count),
    void* user);

void
cp_walk_free(struct CP_Walk* walk);

#endif
