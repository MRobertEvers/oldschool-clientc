#ifndef RSCACHE_REVISIONS_H
#define RSCACHE_REVISIONS_H

#include "rscache_profile.h"
#include "../../include/rscache_revs.h"

/*
 * Profiles from revision tables.
 *
 * A revision is data: `const struct RSCache_Rev RSCACHE_REV_<NAME>` in
 * src/revisions/tables/<name>.c, its identity (game, epoch, revision, quirks)
 * and, per datatype, the canonical form its bytes are laid out in. A profile
 * (`struct RSCache`) is that identity plus a pointer to the table, so every
 * profile of a listed revision is built the same way, by
 * RSCache_ProfileFromRev; there is no per-revision constructor code.
 *
 * The public ways in are RSCache_ProfileByName (the manifest / CLI
 * vocabulary) and RSCache_ProfileForIdentity (a manifest's stated
 * game/epoch/revision/quirks). Adding a revision: README.md "Adding a
 * revision".
 */

/**
 * The profile for `rev`: its identity fields, and `rev` itself.
 */
struct RSCache
RSCache_ProfileFromRev(const struct RSCache_Rev* rev);

/** OSRS 242 (`cache.osrs242`, the repo's default cache), for the cfgstore
 *  tests and benches that name it. RSCache_ProfileFromRev(&RSCACHE_REV_OSRS242). */
struct RSCache
RSCache_ProfileDat2Osrs242(void);

/** LostCity 254 (`cache254.lostcity`). RSCache_ProfileFromRev(&RSCACHE_REV_LC254). */
struct RSCache
RSCache_ProfileDat1Lc254(void);

/* --- lookup ------------------------------------------------------------- */

/**
 * Profile by name: every canonical table name ("lc254", "lc245_2",
 * "osrs1", "osrs184", "osrs184_kronos", "osrs230".."osrs243", "rs377", "rs530",
 * "rs634", "rs634_void", "rs643", "rs643_void", "rs727", ...) and the
 * manifest/CLI aliases ("kronos", "530", "558", "634", "void634", "643",
 * "727").
 * Returns false and leaves *out untouched when the name is unknown.
 */
bool
RSCache_ProfileByName(
    const char* name,
    struct RSCache* out);

/**
 * Profile from a fully stated identity.
 *
 * The four fields are authoritative and returned verbatim. `rev` is the table
 * listed for exactly that (game, epoch, revision, quirks), or NULL when none
 * is: there is no nearest-revision borrowing, and such a profile cannot
 * decode (RSCache_ProfileRev asserts).
 */
struct RSCache
RSCache_ProfileForIdentity(
    int game,
    int epoch,
    int revision,
    uint32_t quirks);

#endif
