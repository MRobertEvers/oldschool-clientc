#include "main/main_internal.h"
#include "cs2vm2/cs2vm2_runtime.h"

#include <time.h>

/*
 * A world pair's server half, for a client booted on its client half.
 *
 * `torirspack build` writes a world as two caches side by side,
 * `<pair>/client` and `<pair>/server`, stamped as one build; the server
 * refuses a client cache from any other build (`torirspack stamp-check`).
 * So a manifest that boots `dir=<pair>/client` with the in-process server
 * means that pair's server half, and saying it twice is a second place for
 * the two to disagree. Writes "<pair>/server" when `cache_dir` is a pair's
 * client half (its sibling `server` holds a cache), else nothing.
 */
static int
main_boot_pair_server_half(
    const char* cache_dir,
    char* out,
    size_t out_size)
{
    char probe[1200];
    size_t len;
    FILE* f;

    assert(cache_dir);
    assert(out);
    len = strlen(cache_dir);
    while( len > 0 && (cache_dir[len - 1] == '/' || cache_dir[len - 1] == '\\') )
        len--;
    if( len < 7 || strncmp(cache_dir + len - 6, "client", 6) != 0 ||
        (cache_dir[len - 7] != '/' && cache_dir[len - 7] != '\\') )
        return 0;
    if( snprintf(out, out_size, "%.*sserver", (int)(len - 6), cache_dir) >= (int)out_size )
        return 0;
    snprintf(probe, sizeof(probe), "%s/main_file_cache.dat2", out);
    f = fopen(probe, "rb");
    if( !f )
        return 0;
    fclose(f);
    return 1;
}

void
MainBoot_Net(struct MainHost* host)
{
    assert(host);
        /* Socket transport is created only when --connect enabled networking;
         * it bridges the net subsystem's out ring to a TCP socket and pushes
         * received bytes onto the bus as NET_RECV commands. */
        /*
         * The revision decides the transport, unless the manifest overrides it.
         *
         * A rev table describes a *protocol*, so its `transport_kind` is the
         * right default and the only thing that knew about transports until
         * now — `[net:boot] transport=` was parsed into the manifest and then
         * read by nothing but its own unit test. It is honoured here.
         *
         * `embed` is the one value a revision could never supply, because it is
         * not a protocol but a deployment: the server runs in this process and
         * the two ends trade bytes through a queue pair instead of a socket.
         *
         * TORIRS_TRANSPORT=embed|tcp|ws wins over the manifest — run-live.sh
         * uses that to force the in-process server without rewriting INIs.
         */
        {
            int transport_kind = host->app.net ? host->app.net->rev->transport_kind : 0;
            const char* transport_name =
                host->boot_manifest.transport[0] ? host->boot_manifest.transport : NULL;
            const char* env_transport = getenv("TORIRS_TRANSPORT");

            if( env_transport && env_transport[0] )
                transport_name = env_transport;

            if( transport_name )
            {
                if( strcmp(transport_name, "embed") == 0 )
                    transport_kind = NET_TRANSPORT_EMBED;
                else if( strcmp(transport_name, "ws") == 0 )
                    transport_kind = NET_TRANSPORT_WS;
                else if( strcmp(transport_name, "tcp") == 0 )
                    transport_kind = NET_TRANSPORT_TCP;
                else
                    TORIRS_ERR(
                        "torirs: unknown transport=%s — using the revision's\n", transport_name);
            }

            /* One process must not quietly use two caches. The client and its
             * JS5 reader already use the manifest-resolved `cfg.cache_dir`; pass
             * that same directory through ToriRSServer's existing deployment knob
             * before the embedded world starts. An explicit TORIRSSERVER_CACHE still
             * wins, which preserves the diagnostic override. This matters for
             * isolated cache overlays: their minted npc/loc ids do not exist in
             * the pristine cache. */
            if( transport_kind == NET_TRANSPORT_EMBED && !getenv("TORIRSSERVER_CACHE") )
                setenv("TORIRSSERVER_CACHE", host->cfg.cache_dir, 0);
            /* ...and a pair's client half boots the world from its server
             * half (main_boot_pair_server_half). An explicit
             * TORIRSSERVER_SERVER_CACHE still wins. */
            if( transport_kind == NET_TRANSPORT_EMBED && !getenv("TORIRSSERVER_SERVER_CACHE") )
            {
                char server_half[1024];

                if( main_boot_pair_server_half(
                        host->cfg.cache_dir, server_half, sizeof(server_half)) )
                    setenv("TORIRSSERVER_SERVER_CACHE", server_half, 0);
            }
            if( transport_kind == NET_TRANSPORT_EMBED && host->cfg.net.server_scripts &&
                host->cfg.net.server_scripts[0] && !getenv("TORIRSSERVER_SCRIPTS") )
                setenv("TORIRSSERVER_SCRIPTS", host->cfg.net.server_scripts, 0);

            if( host->rsprox_replay.path && host->app.net )
            {
                /* Indexed with this revision's table by MainReplay_Open
                 * (cfg.net.rev_name is the recording's). */
                assert(strcmp(host->app.net->rev->name, RsproxRecording_RevName(&host->rsprox_replay.rec)) == 0);
                /* The index each RECONNECT continues under, which a world hop
                 * changes and the recording does not state. Found with the
                 * data-driven table for the recording; it shares the session's
                 * player table, which the login resets before anything plays. */
                rsprox_recording_resolve_reconnects(RsproxRecording_Rev(&host->rsprox_replay.rec),
                                                    &host->rsprox_replay.rec);
                host->sock = NetTransport_NewReplay(&host->rsprox_replay.rec, host->app.net->rev);
                /* Its world ledger reads a typed npc customisation by the
                 * npc's type, from this cache's npc configs (read once). */
                host->rsprox_replay.npc_types =
                    ReplayNpcTypes_NewFromCacheDir(host->cfg.cache_dir, CacheProvider_Profile(host->app.provider));
                if( host->rsprox_replay.npc_types )
                    NetTransport_ReplaySetNpcTypeLengths(host->sock, ReplayNpcTypes_Lengths, host->rsprox_replay.npc_types);
                /* --replay-speed (or the page's ?speed=): the locked pace. */
                if( host->rsprox_replay.speed_milli )
                    NetTransport_ReplaySetSpeed(host->sock, host->rsprox_replay.speed_milli);
                /* Its control frames are expected (net/torirs_control.h). */
                ToriRS_Network_MarkReplay(host->app.net);
            }
            else
                host->sock = host->app.net ? NetTransport_New(
                                     transport_kind,
                                     host->cfg.net.connect_port > 0 ? host->cfg.net.connect_port : 43594,
                                     host->app.net->rev->name)
                               : NULL;
            /* Whether the link watch's timers apply (NetTransport_PeerRemote). */
            if( host->sock )
                host->app.net->peer_remote = NetTransport_PeerRemote(host->sock);

            /*
             * THE UNLOCKED CLOCK: `--unlocked`, TORIRS_UNLOCKED=1, or
             * `[net:boot] clock=unlocked` (the flag wins, then the env, as
             * for the pacer and the transport).
             *
             * The client stops pacing itself and runs as fast as the machine
             * allows: every frame pays exactly one logic cycle (the frame
             * lock, GameClock_FrameLocked) and the frame-cap wait is skipped
             * (--uncapped). The ONE invariant is the ratio -- 30 client cycles
             * to one 600 ms server tick -- so the server has to be unlocked
             * with it: the embedded server's tick is clocked off the cycles
             * the client has run (the game clock's world, NetTransport_WorldClock).
             * A server across a socket ticks on its own wall clock; a client
             * running faster than it would play its animations and timers
             * ahead of the world, so that is refused. No transport at all (an
             * offline client) has no tick to keep step with.
             */
            {
                char const* env_unlocked = getenv("TORIRS_UNLOCKED");
                int unlocked = host->boot_manifest.clock_unlocked;

                if( env_unlocked && env_unlocked[0] )
                    unlocked = atoi(env_unlocked) != 0;
                if( host->pacing.unlocked_opt )
                    unlocked = 1;
                host->rsprox_replay.uncapped = host->pacing.uncapped;
                if( unlocked && host->rsprox_replay.path )
                {
                    /* A replay's clock is its own, so the unlock is its too,
                     * in a browser as well: set on the transport and followed
                     * every frame (MainReplay_Frame), and switchable
                     * from the page at run time. */
                    assert(host->sock);
                    NetTransport_ReplaySetUnlocked(host->sock, 1);
                }
                else if( unlocked )
                {
#if defined(TORIRS_PLATFORM_WEB)
                    /* requestAnimationFrame paces every frame; there is no
                     * wait here to drop, so "unlocked" would be the display's
                     * refresh rate in cycles -- a faster clock, not a free one. */
                    fprintf(stderr, "torirs: the unlocked clock is not available in a browser "
                                    "(requestAnimationFrame paces the frame)\n");
                    exit(2);
#else
                    if( host->sock && transport_kind != NET_TRANSPORT_EMBED )
                    {
                        fprintf(stderr,
                                "torirs: the unlocked clock needs the in-process server "
                                "(transport=embed): a server across a socket ticks on its "
                                "own clock, and 30 client cycles must stay one tick\n");
                        exit(2);
                    }
                    GameClock_Lock(&host->clock, GAME_CLOCK_LOCK_UNLOCKED, 1);
                    host->pacing.uncapped = 1;
                    TORIRS_REPORT("clock: unlocked (one logic cycle a frame, no frame cap; "
                                  "the embedded server ticks every 30 cycles)\n");
#endif
                }
            }
        }
}

/*
 * What the scripts' random numbers start from (the bank PIN's keypad is dealt
 * with them): new every launch. A run that has to repeat keeps the runtime's own
 * seed: a frame-locked one, a recording's replay, a command recording and its
 * replay. After MainBoot_Net, which is the last to lock the clock.
 */
void
MainBoot_ScriptSeed(struct MainHost* host)
{
    struct timespec now;
    uint64_t seed;

    assert(host);
    assert(host->app.host.vms);
    if( GameClock_FrameLocked(&host->clock) || host->rsprox_replay.path || host->cmd_replay ||
        getenv("TORIRS_CMD_RECORD") )
        return;
    /* Spread: java.util.Random's first numbers are near each other for seeds
     * that are, and two clients may be started together. */
    clock_gettime(CLOCK_REALTIME, &now);
    seed = ((uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec) * 0x9E3779B97F4A7C15ull;
    CS2VM2_RandomSeed(&host->app.host.vms->random, (int64_t)(seed >> 16));
}
