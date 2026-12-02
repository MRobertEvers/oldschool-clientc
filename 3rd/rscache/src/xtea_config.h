#ifndef RSCACHE_XTEA_CONFIG_H
#define RSCACHE_XTEA_CONFIG_H

#include <stdint.h>

int
RSCache_XteaConfigLoadKeys(const char* filename);

int32_t*
RSCache_XteaConfigFindKey(
    int archive,
    int group);

/* A map square's loc key as a server sent it (REBUILD_* below rev 237), for a
 * square the loaded keys lack. A loaded key wins: it is the one THIS cache's
 * archive was encrypted with, and Jagex re-keys a square whenever its locs
 * change, so a server older than the cache sends a key that no longer opens
 * it. Keyed by square until BindSquare names its group. */
void
RSCache_XteaConfigPutSquareKey(
    int map_x,
    int map_z,
    const int32_t key[4]);

/* Name the (archive, group) a square's loc key decrypts, once the reference
 * table has resolved it, so FindKey answers for it. 0: no key for the square. */
int
RSCache_XteaConfigBindSquare(
    int map_x,
    int map_z,
    int archive,
    int group);

/* The keys the table holds for a square, for a reader that cannot ask this
 * table (a worker thread): each with the group FindKey answers it for, or -1
 * while the square is not bound to one yet. Writes up to `max`; returns how
 * many. */
struct RSCache_XteaSquareKey
{
    int32_t group;
    int32_t key[4];
};

int
RSCache_XteaConfigKeysForSquare(
    int map_x,
    int map_z,
    struct RSCache_XteaSquareKey* out,
    int max);

void
RSCache_XteaConfigCleanupKeys(void);

/*
 * A PLAIN key table: the same xteas.json, parsed into a table its owner holds,
 * with no process-global state. For a reader that serves one cache's keys
 * beside another table (the server's REBUILD keys,
 * torirsserver/torirs_server_mapkeys.c; the client platform's key store,
 * src/platform/platform_map_keys.c), so that loading one never replaces the
 * other.
 *
 * WHO STILL USES THE PROCESS-GLOBAL TABLE ABOVE: tools (cachepack, map_port),
 * the server's own scene build (torirs_server_scene.c) and rscache's direct
 * map loads (maps.c, RSCache_Dat2DiskArchiveXteaKey), the tests that load a
 * cache directly, and -- as a MIRROR, not the client's source of truth -- the
 * world rebuild conversation's OPEN message (app_world_job.c), until the
 * worker's harness serves the keys to it.
 *
 * Load: NULL when there is no such file or it is not a key list. Parse: the
 * same from text. SquareKey: 1 and the four words of map square (x, z)'s loc
 * key, or 0 when the table has none. Entry: the index'th square and key (0
 * past the end), for a reader that copies the table into its own store.
 */
struct RSCache_XteaTable;

struct RSCache_XteaTable*
RSCache_XteaTableLoad(const char* filename);

struct RSCache_XteaTable*
RSCache_XteaTableParse(const char* json);

int
RSCache_XteaTableCount(const struct RSCache_XteaTable* table);

int
RSCache_XteaTableSquareKey(
    const struct RSCache_XteaTable* table,
    int map_x,
    int map_z,
    int32_t out[4]);

int
RSCache_XteaTableEntry(
    const struct RSCache_XteaTable* table,
    int index,
    int* map_x,
    int* map_z,
    int32_t key[4]);

void
RSCache_XteaTableFree(struct RSCache_XteaTable* table);

#endif
