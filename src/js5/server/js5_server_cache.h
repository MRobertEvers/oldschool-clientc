#ifndef SRC_JS5_SERVER_JS5_SERVER_CACHE_H
#define SRC_JS5_SERVER_JS5_SERVER_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct Js5ServerCache;

enum Js5ServerCacheResult
{
    JS5_SERVER_CACHE_ERROR = -1,
    JS5_SERVER_CACHE_NOT_FOUND = 0,
    JS5_SERVER_CACHE_OK = 1,
};

struct Js5ServerBlob
{
    uint8_t* data;
    size_t size;
};

/*
 * Open and validate a complete cache for read-only serving. Startup fails when
 * DAT2/idx255 is absent, no reference tables exist, or any physical idxN has
 * no decodable reference table. The generated 255/255 master is retained in
 * memory for the lifetime of the store.
 */
struct Js5ServerCache*
Js5ServerCacheOpen(const char* cache_dir);

void
Js5ServerCacheFree(struct Js5ServerCache* cache);

/*
 * Reload the store when the cache directory has changed underneath it.
 *
 * Everything this store answers with is a snapshot taken at open: the master
 * index, the CRC and version each archive is validated against, and the decoded
 * reference tables. Repack the cache while the server runs and that snapshot
 * describes a file that is no longer there — the server would then hand out a
 * master its own dat2 disagrees with, and every group read would fail its CRC
 * with nothing saying why.
 *
 * Cheap enough to call from the reactor loop: two stat() calls unless something
 * actually moved. Returns 1 when the store was reloaded, 0 when it was already
 * current, and -1 when the directory changed but does not yet re-validate — a
 * repack in progress — in which case the previous contents keep being served
 * and the next call tries again.
 *
 * Sessions keep their pointer to the store across a reload; blobs they already
 * hold are owned copies.
 */
int
Js5ServerCacheRefreshIfStale(struct Js5ServerCache* cache);

/*
 * Pin the store: Js5ServerCacheRefreshIfStale no longer looks at the
 * directory, and only Js5ServerCacheReload changes what is served. For a
 * server that serves the client half of a cache pair (torirsserver's
 * TORIRSSERVER_SERVER_CACHE): a build that replaces the directory must not be
 * served before the world has reloaded the server half.
 */
void
Js5ServerCacheSetPinned(
    struct Js5ServerCache* cache,
    bool pinned);

/*
 * Rebuild the store from its directory now, whatever its stamp says: 1 when
 * it was reloaded, -1 when the directory does not validate (the previous
 * contents keep being served).
 */
int
Js5ServerCacheReload(struct Js5ServerCache* cache);

/*
 * Rebuild the store from ANOTHER directory and serve that one from now on: 1
 * when it was opened and swapped in (every handle into the old directory is
 * closed), -1 when it does not validate (the old directory keeps being
 * served, still open). A game server's live reload switches its pinned store
 * to the folder a new build wrote this way.
 */
int
Js5ServerCacheReloadFrom(
    struct Js5ServerCache* cache,
    const char* cache_dir);

/*
 * The same switch in two halves, so the slow half runs off the thread that
 * serves: `prepared` is a store Js5ServerCacheOpen made for the new directory
 * (on any thread); Take moves its disk, master and tables into `cache` in
 * place (a session keeps its pointer) and frees `prepared`. Never fails.
 */
void
Js5ServerCacheTake(
    struct Js5ServerCache* cache,
    struct Js5ServerCache* prepared);

/* Load an owned exact container. Local u16/u32 version trailers are removed. */
enum Js5ServerCacheResult
Js5ServerCacheLoad(
    struct Js5ServerCache* cache,
    uint8_t archive,
    uint16_t group,
    struct Js5ServerBlob* blob);

void
Js5ServerBlobFree(struct Js5ServerBlob* blob);

/*
 * Convenience helper used by tests and the game server's JS5 requests
 * (torirs_server_session.c).
 * It allocates the complete 512-byte-block-framed wire response. The caller
 * owns `*out` on success.
 */
enum Js5ServerCacheResult
Js5ServerCacheBuildResponse(
    struct Js5ServerCache* cache,
    uint8_t archive,
    uint16_t group,
    uint8_t** out,
    size_t* out_size);

size_t
Js5ServerCacheMasterSize(const struct Js5ServerCache* cache);

#ifdef __cplusplus
}
#endif

#endif
