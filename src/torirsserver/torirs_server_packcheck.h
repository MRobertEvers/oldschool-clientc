#ifndef TORIRS_SERVER_PACKCHECK_H
#define TORIRS_SERVER_PACKCHECK_H

/*
 * Is a pack still what its tree says? Answered per unit, from the manifest the
 * build wrote beside it (docs/serverpack.md, "Staleness").
 *
 * The check this replaces was all-or-nothing: one source anywhere newer than the
 * pack (the script pack), or a hash of the whole content tree (the server pack),
 * refused the boot. Several sessions edit one tree, so a run was refused for
 * another session's unrelated edit between its build and its boot. Now every
 * input the build recorded is stat'd — and hashed only when its size or mtime
 * moved — the source roots are walked for files the build never saw, and each
 * stale unit is NAMED. The pack still runs unless TORIRSSERVER_STALE=refuse.
 *
 * A pack with no manifest (built before the incremental builds) is checked the
 * old way by the caller.
 */

/* The build lock (`<pack_dir>/.pack.lock`, ToriRSServer_PackLockShared) is
 * torirs_pack_lock.h's. */
#include "torirs_pack_lock.h"

#include <stddef.h>

enum
{
    TORIRSSERVER_PACKCHECK_NO_MANIFEST = -1,
};

/**
 * Check the manifest at `<pack_dir>/pack.manifest` against `content_dir`.
 *
 * Returns TORIRSSERVER_PACKCHECK_NO_MANIFEST when there is none, else the number
 * of stale entries, each already printed in one banner headed by `label`
 * ("script pack", "server pack"). Never refuses by itself; see
 * ToriRSServer_PackStaleRefuses.
 */
int
ToriRSServer_PackCheck(
    const char* label,
    const char* pack_dir,
    const char* content_dir);

struct ToriRSServerCache;

/**
 * The server cache's freshness (TORIRSSERVER_SERVER_CACHE): its `inputs`
 * group against `content_dir`. File 0, the build's input manifest
 * (torirs_pack_inputs.h): every record source, name table, layout file,
 * `.spawn` file, blob and scripts.info, each edited, removed or new one named.
 * File 1, sscompile's manifest of the script sources the cache's scripts were
 * compiled from, checked as ToriRSServer_PackCheck checks a script pack's.
 *
 * Returns the number of stale entries, each named in one banner (or a line
 * saying the cache is fresh), or -1 after a report when the group is not a
 * manifest. Never refuses by itself; see ToriRSServer_PackStaleRefuses.
 */
int
ToriRSServer_ServCacheInputsCheck(
    const struct ToriRSServerCache* cache,
    const char* content_dir);

/**
 * Whether the ids of ours a pack was built with are the ones this server has:
 * the `ids` rows of `<pack_dir>/pack.manifest` (rscache_nameids.h,
 * RSCache_NameIdsManifestRow) against the name tables loaded now. 1 when they
 * are, or when the pack has no manifest or states no ids (said once: it was
 * built before they were written). 0 with a report naming each table: a script
 * or record of such a pack writes ids that name something else here, and a
 * player's save holds their names, so the caller refuses it, whatever
 * TORIRSSERVER_STALE says. Call after the tables are loaded.
 */
int
ToriRSServer_PackIdsCheck(
    const char* label,
    const char* pack_dir);

/** TORIRSSERVER_STALE=refuse: a stale unit stops the boot. */
int
ToriRSServer_PackStaleRefuses(void);

#endif
