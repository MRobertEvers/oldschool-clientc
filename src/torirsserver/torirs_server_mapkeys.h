#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_MAPKEYS_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_MAPKEYS_H

/*
 * The map squares' loc keys a REBUILD carries, as Jagex's server sent them.
 *
 * OldSchool stored each map square's loc archive (lX_Z) XTEA-encrypted below
 * revision 237, and the client got the key of every square a rebuild named
 * from the rebuild itself: REBUILD_NORMAL / REBUILD_REGION (and
 * REBUILD_WORLDENTITY_V2/V3) end in a key block, one four-word key per
 * square, in the order the client walks the squares. Whether a revision's
 * packet HAS that block is its layout's business (the RSProt tables,
 * 3rd/rsprot/spec/packets/rebuild_*.ini: present in REBUILD_NORMAL and
 * REBUILD_REGION for 222..236 and REBUILD_NORMAL_V1 / REBUILD_REGION_V1 at
 * 237, absent from the V2 forms at 237 on); every writer is handed the keys
 * and its layout writes them or does not.
 *
 * WHICH KEYS. The keys of the cache this server serves -- the one its clients
 * hold the archives of: TORIRSSERVER_JS5_CACHE, else TORIRSSERVER_CACHE, else
 * TORIRSSERVER_CACHE_DIR_DEFAULT (the JS5 service's own rule), at the
 * revision that cache holds (TORIRSSERVER_JS5_REV, else the wire's revision:
 * again the JS5 service's rule). Only when that revision encrypts its map locs
 * (RSCache_MapLocsEncrypted) is a key file read at all: `xteas.json` beside
 * that cache. A revision that does not encrypt gets zero keys, which is what
 * every REBUILD carried before this file existed, so its bytes do not change.
 * A square the file has no key for gets a zero key (its loc archive is not
 * encrypted, or the server cannot open it either), and the file missing is
 * said once.
 */

#include <stdint.h>

struct ToriRSServerWire;

/* The revision of the cache the server serves (see above). */
int
ToriRSServer_MapKeysServedRevision(const struct ToriRSServerWire* wire);

/* The directory of the cache the server serves (see above). */
const char*
ToriRSServer_MapKeysServedCacheDir(void);

/*
 * `keys` (count * 4 words) for the `count` squares in `squares` (map x, map z
 * pairs), in the same order. Zero keys unless the served revision encrypts
 * its map locs and its key file has the square.
 */
void
ToriRSServer_MapKeysFill(
    const struct ToriRSServerWire* wire,
    int const* squares,
    int count,
    int32_t* keys);

/* Forget the loaded key file (a test that changes the environment, teardown). */
void
ToriRSServer_MapKeysRelease(void);

#endif
