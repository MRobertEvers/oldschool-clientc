#ifndef CFGSTORE_TEST_CFGSTORE_TEST_STORE_H
#define CFGSTORE_TEST_CFGSTORE_TEST_STORE_H

/*
 * For a test whose host runs script ops that read a value: the CS2 config
 * store built from a real cache, as the boot builds it (a provider without one
 * asserts, CacheProvider_CfgStore). The cache is CFGSTORE_CACHE=<dat2 dir>,
 * else ../cache.osrs242 (a test runs from src/); NULL when it is not there,
 * and the test says it skipped. Hand the store to the provider
 * (provider->cfgstore), which frees it.
 */

#include "cfgstore/cfgstore.h"
#include "cfgstore/cfgstore_disk.h"

#include <rscache.h>
#include "dat2disk.h"
#include "revisions/revisions.h"

#include <stdlib.h>

static inline struct CfgStore*
CfgStoreTest_BuildFromCache(void)
{
    static struct RSCache profile;
    char const* dir = getenv("CFGSTORE_CACHE") ? getenv("CFGSTORE_CACHE") : "../cache.osrs242";
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    struct CfgStore_Containers containers;
    struct CfgStore_DiskInput in;
    struct CfgStore* store;

    if( !disk )
        return NULL;
    profile = RSCache_ProfileDat2Osrs242();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CfgStore_ContainersRead(&containers, disk);
    CfgStore_DiskInputFromContainers(&in, &containers, &profile);
    store = CfgStore_Build(&in.input, NULL);
    CfgStore_DiskInputFree(&in);
    CfgStore_ContainersFree(&containers);
    RSCache_Dat2DiskFree(disk);
    return store;
}

#endif
