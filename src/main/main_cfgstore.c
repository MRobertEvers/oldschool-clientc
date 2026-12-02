#include "main/main_internal.h"

#include "cfgstore/cfgstore_disk.h"
#include "engine/cache_provider.h"
#include "log/torirs_log.h"

#include <rscache.h>
#include "dat2disk.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/*
 * TORIRS_CFGSTORE=1: build the CS2 config store (cfgstore/cfgstore.h) at boot
 * and print what it cost. Nothing reads it yet: this is the switch the
 * measurement round asked for, so a run with it on must behave exactly as a
 * run without it. Native dat2 caches only; the web's boot would build it from
 * the containers its resident store already holds (DESIGN.md).
 */

static double
cfgstore_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

void
MainBoot_CfgStore(struct MainHost* host)
{
    struct RSCache_Dat2Disk* disk;
    struct CfgStore_Containers containers;
    struct CfgStore_DiskInput in;
    struct CfgStore_BuildStats st;
    double t0, t1, t2, t3;
    const char* on = getenv("TORIRS_CFGSTORE");

    assert(host);
    if( !on || !on[0] || on[0] == '0' )
        return;
#if defined(__EMSCRIPTEN__)
    TORIRS_LOG("cfgstore: not built at boot on the web in this round\n");
    return;
#else
    if( host->cfg.cache_kind != APP_CACHE_DAT2 || !host->cfg.cache_dir || !host->app.provider )
    {
        TORIRS_LOG("cfgstore: needs a local dat2 cache; not built\n");
        return;
    }
    t0 = cfgstore_now_ms();
    disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(host->cfg.cache_dir);
    if( !disk )
    {
        TORIRS_LOG("cfgstore: no dat2 cache at %s; not built\n", host->cfg.cache_dir);
        return;
    }
    /* The disk reads with the host's own copy of the profile, which the
     * store's input needs for as long as the build runs. */
    host->cfgstore_profile = *CacheProvider_Profile(host->app.provider);
    RSCache_Dat2DiskSetProfile(disk, &host->cfgstore_profile);
    CfgStore_ContainersRead(&containers, disk);
    t1 = cfgstore_now_ms();
    CfgStore_DiskInputFromContainers(&in, &containers, &host->cfgstore_profile);
    t2 = cfgstore_now_ms();
    host->cfgstore = CfgStore_Build(&in.input, &st);
    t3 = cfgstore_now_ms();
    printf("cfgstore: %u bytes (strings %u, obj %u, npc %u, enum %u, db %u) from %llu stored / %llu raw; "
           "read %.1f ms, decompress %.1f ms, build %.1f ms; staging peak %.1f MB; digest %08x\n",
        st.bytes_total, st.bytes_strings, st.bytes_obj, st.bytes_npc, st.bytes_enum, st.bytes_db,
        (unsigned long long)in.bytes_compressed, (unsigned long long)in.bytes_raw, t1 - t0, t2 - t1, t3 - t2,
        (double)st.peak_staging_bytes / 1048576.0, host->cfgstore->digest);
    CfgStore_DiskInputFree(&in);
    CfgStore_ContainersFree(&containers);
    RSCache_Dat2DiskFree(disk);
#endif
}
