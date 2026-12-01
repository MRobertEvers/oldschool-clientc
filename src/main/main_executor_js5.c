#include "main/main_internal.h"

int
parse_executor_cli_int(
    char const* flag,
    char const* value,
    int min,
    int max,
    int* out)
{
    char* end = NULL;
    long parsed = strtol(value, &end, 10);

    if( end == value || *end != '\0' || parsed < min || parsed > max )
    {
        TORIRS_LOG("torirs: %s takes an integer in %d..%d\n", flag, min, max);
        return -1;
    }
    *out = (int)parsed;
    return 0;
}

int
set_executor_js5_host(char const* value)
{
    size_t len = strlen(value);
    if( len == 0 || len >= sizeof(executor_cfg.js5_host) )
    {
        TORIRS_LOG(
            "torirs: --js5-host must contain 1..%zu characters\n",
            sizeof(executor_cfg.js5_host) - 1);
        return -1;
    }
    memcpy(executor_cfg.js5_host, value, len + 1);
    return 0;
}

#if !defined(TORIRS_PLATFORM_WEB)
static void
executor_js5_config(struct Js5Config* js5)
{
    Js5ConfigInit(js5);
    js5->host = executor_cfg.js5_host;
    js5->primary_port = (uint16_t)executor_cfg.js5_port;
    js5->fallback_port = (uint16_t)executor_cfg.js5_fallback_port;
    js5->revision = (uint32_t)executor_cfg.js5_revision;
}

/*
 * Bring every reference table to a server-validated state on disk.
 *
 * This has to happen before App_Init, not with the attached producer after it.
 * App_Init decodes reference tables itself, and a decode is not a tolerant
 * read: a torn or corrupt 255/N container reaches bzip as a short buffer and
 * takes the process down ("bzip error: Unexpected input EOF") before the
 * producer that exists to repair it has been attached. An absent table is
 * survivable and a corrupt one is not, which is the wrong way round for a cache
 * whose first boot writes all 23 of them.
 *
 * The client attached after App_Init then re-validates the same tables against
 * the same master index. That second pass is a local CRC check, not a second
 * download -- measured at 208 bytes against a warm cache -- so the ordering
 * costs one extra connection and nothing else.
 */
static int
executor_prime_js5_reference_tables(struct RSCache_Dat2Disk* sparse)
{
    struct PlatformXIOJs5Cache* prime;
    struct Js5Config js5;
    int status = 0;

    executor_js5_config(&js5);
    prime = PlatformXIOJs5Cache_New(sparse, &js5);
    if( !prime )
    {
        TORIRS_ERR("torirs: failed to attach JS5 reference-table primer\n");
        return -1;
    }

    while( status == 0 )
    {
        if( PlatformXIOJs5Cache_Tick(prime, PlatformWindow_Ticks64()) < 0 )
            status = -1;
        else if( PlatformXIOJs5Cache_MetadataReady(prime) )
            status = 1;
        else
            PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1u);
    }

    {
        struct Js5Progress progress;
        PlatformXIOJs5Cache_GetProgress(prime, &progress);
        if( status < 0 )
            TORIRS_ERR(
                "torirs: JS5 reference-table prime failed (error=%d state=%d "
                "status=%u port=%u)\n",
                (int)progress.last_error,
                (int)progress.state,
                (unsigned)progress.handshake_status,
                (unsigned)progress.current_port);
        else
            /* Report here as well as after App_Init: this pass is the one that
             * actually downloads on a cold cache, so without it a first boot
             * reports the second pass's local-validation cost and looks free. */
            TORIRS_LOG(
                "torirs: JS5 reference tables primed (%u references, %llu network bytes)\n",
                (unsigned)progress.references_ready,
                (unsigned long long)progress.bytes_received);
    }
    PlatformXIOJs5Cache_Free(prime);
    return status < 0 ? -1 : 0;
}

int
executor_prepare_js5_cache(void)
{
    struct RSCache_Dat2Disk* sparse;
    int status;

    if( !executor_cfg.js5_enabled )
        return 0;
    sparse = RSCache_Dat2DiskNewSparseFromDirectory(cfg.cache_dir);
    if( !sparse )
    {
        TORIRS_ERR(
            "torirs: cannot create/open incremental dat2 cache at %s "
            "(the directory must already exist)\n",
            cfg.cache_dir);
        return -1;
    }
    status = executor_prime_js5_reference_tables(sparse);
    RSCache_Dat2DiskFree(sparse);
    return status;
}

int
executor_attach_and_prime_js5(void)
{
    struct Js5Config js5;
    int status;

    if( !executor_cfg.js5_enabled )
        return 0;

    executor_js5_config(&js5);
    if( PlatformXIO_Js5Enable(app.frame_runner.px, &js5) != 0 )
    {
        TORIRS_ERR("torirs: failed to attach JS5 cache producer\n");
        return -1;
    }

    /*
     * The master index is always requested from the server. Valid local
     * reference tables may satisfy the subsequent checks, but no core task is
     * stepped until all server-authoritative metadata is installed.
     */
    while( (status = PlatformXIO_Js5Pump(app.frame_runner.px, PlatformWindow_Ticks64())) == 0 )
        PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1u);
    if( status < 0 )
    {
        struct Js5Progress progress;
        PlatformXIO_Js5GetProgress(app.frame_runner.px, &progress);
        TORIRS_ERR(
            "torirs: JS5 metadata prime failed (error=%d state=%d status=%u port=%u)\n",
            (int)progress.last_error,
            (int)progress.state,
            (unsigned)progress.handshake_status,
            (unsigned)progress.current_port);
        return -1;
    }

    {
        struct Js5Progress progress;
        PlatformXIO_Js5GetProgress(app.frame_runner.px, &progress);
        TORIRS_LOG(
            "torirs: JS5 metadata ready (%u references, %llu network bytes)\n",
            (unsigned)progress.references_ready,
            (unsigned long long)progress.bytes_received);
    }
    return 0;
}
#endif

