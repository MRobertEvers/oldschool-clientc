#ifndef SRC_TORIRSSERVER_TEST_TEST_SERVER_CACHE_H
#define SRC_TORIRSSERVER_TEST_TEST_SERVER_CACHE_H

/*
 * A test's own cache handle, opened the way the server opens its one
 * (ToriRSServer_CacheOpen in torirs_server_world.c): read-only, `cache_dir`
 * or `../cache_dir`, the server's profile, the map keys beside it. For tests
 * that link the scene, the map-instance pool or the chat split without the
 * world, and so pass the handle themselves. NULL when there is no cache there.
 */

#include "torirs_server.h"

#include <rscache.h>
#include <xtea_config.h>

#include <stdio.h>

static inline struct RSCache_Dat2Disk*
TestServerCache_Open(const char* cache_dir)
{
    struct RSCache profile = RSCache_ProfileZero();
    struct RSCache_Dat2Disk* disk;
    char resolved[1024];
    char keys[1100];

    snprintf(resolved, sizeof(resolved), "%s", cache_dir);
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
    if( !disk )
    {
        snprintf(resolved, sizeof(resolved), "../%s", cache_dir);
        disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(resolved);
    }
    if( !disk )
        return NULL;
    profile.game = RSCACHE_GAME_OLDSCHOOL;
    profile.epoch = RSCACHE_EPOCH_DAT2;
    profile.revision = TORIRSSERVER_CACHE_REVISION;
    RSCache_Dat2DiskSetProfile(disk, &profile);
    snprintf(keys, sizeof(keys), "%s/xteas.json", resolved);
    RSCache_XteaConfigLoadKeys(keys);
    return disk;
}

#endif
