#include "main/main_internal.h"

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

