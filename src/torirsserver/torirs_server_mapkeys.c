/*
 * The REBUILD key block's keys (torirs_server_mapkeys.h).
 */
#include "torirs_server_mapkeys.h"

#include "torirs_server.h"
#include "torirs_server_wire.h"

#include <rscache.h>

#include "datatypes/maps.h"
#include "xtea_config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The key file of the served cache, read once, on the first rebuild of a
 * revision that encrypts. `g_tried` says it was looked for, found or not. */
static struct RSCache_XteaTable* g_table;
static int g_tried;

const char*
ToriRSServer_MapKeysServedCacheDir(void)
{
    const char* dir = getenv("TORIRSSERVER_JS5_CACHE");

    if( !dir )
        dir = getenv("TORIRSSERVER_CACHE");
    if( !dir )
        dir = TORIRSSERVER_CACHE_DIR_DEFAULT;
    return dir;
}

int
ToriRSServer_MapKeysServedRevision(const struct ToriRSServerWire* wire)
{
    const char* want = getenv("TORIRSSERVER_JS5_REV");

    assert(wire);
    return want ? atoi(want) : wire->revision;
}

static int
served_revision_encrypts(const struct ToriRSServerWire* wire)
{
    /* Any served revision, listed or not: the map-key question reads the
     * identity, never a revision table. */
    struct RSCache profile = RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL,
                                                        RSCACHE_EPOCH_DAT2,
                                                        ToriRSServer_MapKeysServedRevision(wire),
                                                        RSCACHE_QUIRK_NONE);

    return RSCache_MapLocsEncrypted(&profile);
}

static struct RSCache_XteaTable*
served_keys(void)
{
    char path[1024];

    if( g_tried )
        return g_table;
    g_tried = 1;
    snprintf(path, sizeof(path), "%s/xteas.json", ToriRSServer_MapKeysServedCacheDir());
    g_table = RSCache_XteaTableLoad(path);
    if( !g_table )
        fprintf(stderr,
                "torirsserver: no map keys at %s: every REBUILD key is zero, so a client "
                "without its own keys sees no scenery\n",
                path);
    else
        fprintf(stderr, "torirsserver: %d map keys from %s go out in REBUILD\n",
                RSCache_XteaTableCount(g_table), path);
    return g_table;
}

void
ToriRSServer_MapKeysFill(
    const struct ToriRSServerWire* wire,
    int const* squares,
    int count,
    int32_t* keys)
{
    struct RSCache_XteaTable* table = NULL;

    assert(wire);
    assert(count >= 0);
    if( count == 0 )
        return;
    assert(squares);
    assert(keys);
    memset(keys, 0, (size_t)count * 4 * sizeof(*keys));
    if( !served_revision_encrypts(wire) )
        return;
    table = served_keys();
    if( !table )
        return;
    for( int i = 0; i < count; i++ )
        RSCache_XteaTableSquareKey(table, squares[i * 2], squares[i * 2 + 1], &keys[i * 4]);
}

void
ToriRSServer_MapKeysRelease(void)
{
    RSCache_XteaTableFree(g_table);
    g_table = NULL;
    g_tried = 0;
}
