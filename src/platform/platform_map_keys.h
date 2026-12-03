#ifndef PLATFORM_MAP_KEYS_H
#define PLATFORM_MAP_KEYS_H

/*
 * THE PLATFORM'S MAP KEY STORE: the loc keys of a cache whose map squares are
 * XTEA-encrypted (OldSchool below 237; RSCache_MapLocsEncrypted), owned by the
 * game thread's IO executor and served through the IO queue
 * (TORIRS_IOK_MAP_KEY, asyncio.h). Nothing above the queue holds a key: the
 * packet handler PUTS what a REBUILD carried (Platform_IO_MapKeyPut), the loc
 * load ASKS (ToriRS_IO_QueueMapKey) and passes the answer to its archive read
 * (ToriRS_IO_QueueCacheKeyed).
 *
 * WHERE A KEY COMES FROM, and which wins. Two sources, kept apart per square:
 *   LOADED  the lane's own key file, `xteas.json` beside the cache (staged at
 *           the same path in the browser), read when the executor is told the
 *           cache's identity;
 *   SENT    a server's REBUILD key block, and a key persisted in an earlier
 *           session (it was sent then, or warmed from a loaded one).
 * A LOADED key beats a SENT one: it is the key THIS cache's archive was
 * encrypted with, and Jagex re-keys a square whenever its locs change, so a
 * server older (or newer) than the cache sends a key that does not open it.
 * A key PROVEN wrong -- a keyed read whose bytes would not decrypt
 * (TORIRS_IO_ERR_BAD_KEY) -- is refused, whichever source it came from, and
 * the other source's key for the square is used from then on: the key that
 * opens the archive wins. An all-zero key means "no key" (what a server sends
 * for a square it has none for) and is never stored.
 *
 * PERSISTED, because a worker thread reads persisted data only
 * (platform_worker_io.h): the square's EFFECTIVE key (the one Get answers),
 * written whenever a SENT key changes it and when the client warms a square a
 * worker asked for (Platform_IO_MapKeyPersist), beside the cache's records:
 *   native   one file, `map_keys.bin` in the cache's derived directory
 *            (`<cache dir>.derived/`, or `<TORIRS_DERIVED_DIR>/<basename>/`:
 *            the derived-record rule, platform_io.h), rewritten whole and
 *            renamed into place;
 *   browser  the cache's own IndexedDB "groups" store, one record per square
 *            at (TORIPLATFORM_MAP_KEYS_TABLE, mapsquare, flags 0): the
 *            store the worker already reads, cleared with the cache.
 * A record is the key's four words, little-endian (16 bytes); an empty record
 * (browser) or a missing entry (native) is "no key".
 */

#include <stddef.h>
#include <stdint.h>

/* The persisted store's "table" for a square's key: outside every cache's
 * table range (0..255), so no group read can ever name it. */
#define TORIPLATFORM_MAP_KEYS_TABLE 65536
#define TORIPLATFORM_MAP_KEY_BYTES 16

enum ToriPlatform_MapKeySource
{
    TORIPLATFORM_MAP_KEY_NONE = 0,
    TORIPLATFORM_MAP_KEY_LOADED = 1,
    TORIPLATFORM_MAP_KEY_SENT = 2,
};

struct ToriPlatform_MapKeys;

struct ToriPlatform_MapKeys*
ToriPlatform_MapKeys_New(void);

/* NULL accepted. */
void
ToriPlatform_MapKeys_Free(struct ToriPlatform_MapKeys* keys);

/* The LOADED keys of `path` (an xteas.json). Returns how many, or -1: no such
 * file, or not a key list. */
int
ToriPlatform_MapKeys_LoadFile(
    struct ToriPlatform_MapKeys* keys,
    char const* path);

/* Square (map_x, map_z)'s key from `source` (LOADED or SENT). 1 when the
 * square's effective key changed (what a persisted copy must follow). */
int
ToriPlatform_MapKeys_Put(
    struct ToriPlatform_MapKeys* keys,
    int map_x,
    int map_z,
    int32_t const key[4],
    int source);

/* The square's effective key into `out`: 1 and its source in `*source` (NULL
 * accepted), or 0 when the store has none. */
int
ToriPlatform_MapKeys_Get(
    struct ToriPlatform_MapKeys const* keys,
    int map_x,
    int map_z,
    int32_t out[4],
    int* source);

/* `key` did not open the square's archive: refuse it in whichever source holds
 * it. 1 when the square's effective key changed. */
int
ToriPlatform_MapKeys_Refuse(
    struct ToriPlatform_MapKeys* keys,
    int map_x,
    int map_z,
    int32_t const key[4]);

/* How many squares the store holds a key for (refused ones aside). */
int
ToriPlatform_MapKeys_Count(struct ToriPlatform_MapKeys const* keys);

/* ---- the persisted form ---------------------------------------------------- */

static inline int
ToriPlatform_MapKeys_Square(
    int map_x,
    int map_z)
{
    return ((map_x & 0xff) << 8) | (map_z & 0xff);
}

/* A key as its persisted record (16 bytes, the four words little-endian). */
void
ToriPlatform_MapKeys_Encode(
    int32_t const key[4],
    uint8_t out[TORIPLATFORM_MAP_KEY_BYTES]);

/* A persisted record as a key: 1, or 0 when it is not one (empty: "no key"). */
int
ToriPlatform_MapKeys_Decode(
    uint8_t const* bytes,
    int size,
    int32_t out[4]);

/* Native: the persisted file of the cache at `cache_dir` (the derived-record
 * rule above). 0 when the cache has no derived directory ("." or empty). */
int
ToriPlatform_MapKeys_FilePath(
    char const* cache_dir,
    char* out,
    size_t cap);

/* Native: square `mapsquare`'s persisted key from the file at `path`: 1, or 0
 * when the file (or the square in it) is absent. Any thread; the file is only
 * ever replaced whole (rename), so a reader sees one version or the other. */
int
ToriPlatform_MapKeys_FileRead(
    char const* path,
    int mapsquare,
    int32_t out[4]);

/* Native: set square `mapsquare`'s persisted key in the file at `path` (NULL
 * key: remove it). Game thread only. 1 when written, 0 when the file could not
 * be written (said once). */
int
ToriPlatform_MapKeys_FileWrite(
    char const* path,
    int mapsquare,
    int32_t const* key);

#endif
