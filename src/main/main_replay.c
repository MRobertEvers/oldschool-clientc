#include "main/main_internal.h"
#include "rscache_rev.h"


/*
 * --replay-digest (rsprox_replay.digest): what `make -C src replay-seek-check`
 * compares between a full simulation and a fast seek.
 */
#define RSPROX_REPLAY_DIGEST_AFTER 64
#define RSPROX_REPLAY_DIGEST_SETTLE_FRAMES 3
/* A seek's cycles a frame (rsprox_replay.seek). */
#define RSPROX_REPLAY_SEEK_CYCLES_PER_FRAME 30

/*
 * A replay's unlock, followed every frame. --unlocked or the page
 * (torirs_replay_set_unlocked) sets it on the transport, and the client's own
 * clock follows: one logic cycle a frame and no frame cap
 * (GAME_CLOCK_LOCK_UNLOCKED) while it is set, the wall clock again when it is
 * not. The transport plays by the game clock's world, so the recording's gaps
 * are kept in cycles whenever the client's are.
 */
/*
 * A seek from a client that is not in a session: the recording finished, its
 * LOGOUT put the title screen up, and the automatic login was spent on the
 * session that ended. The seek restarts from the login, so the title's
 * prefill is armed once more with the throwaway credentials the replay booted
 * with (MainReplay_Open). A link that is being re-established
 * (app_net_link_watch) needs nothing.
 */
#if defined(__EMSCRIPTEN__)
void
MainReplay_Relogin(struct MainHost* host)
{
    assert(host);
    if( !host->app.net || host->app.net->state != TORIRS_NET_DISCONNECTED || NetLinkWatch_Lost(&host->app.net_link) )
        return;
    if( host->app.title_session.autologin_spent )
        TORIRS_REPORT("replay: the session has ended; logging in again for the seek\n");
    host->app.title_session.autologin_spent = false;
}
#endif

/* --replay-digest's frames (rsprox_replay.digest above). */
static void
main_rsprox_replay_digest_frame(struct MainHost* host, int seeking)
{
    assert(host);
    struct NetTransportReplayStatus st;

    if( !host->rsprox_replay.digest.on || host->rsprox_replay.digest.stage >= 4 || seeking || host->rsprox_replay.at ||
        !host->rsprox_replay.digest.seek_issued )
        return;
    NetTransport_ReplayGetStatus(host->sock, &st);
    if( strcmp(st.phase, "playing") != 0 || !st.held )
        return;
    if( host->rsprox_replay.digest.stage == 0 )
    {
        host->rsprox_replay.digest.stage = 1;
        host->rsprox_replay.digest.tick = st.tick;
        host->rsprox_replay.digest.settle = 0;
    }
    if( host->rsprox_replay.digest.stage == 2 )
    {
        if( RS_ServerTick_Serial(&host->app.server_tick) - host->rsprox_replay.digest.serial_at < RSPROX_REPLAY_DIGEST_AFTER )
            return;
        host->rsprox_replay.digest.stage = 3;
        host->rsprox_replay.digest.settle = 0;
    }
    /* Settled: the tick's scripts have run and nothing is parked. */
    if( !App_FrameSettled(&host->app) || TaskRunner_HadWork(&host->app.packet_runner) )
    {
        host->rsprox_replay.digest.settle = 0;
        return;
    }
    if( ++host->rsprox_replay.digest.settle < RSPROX_REPLAY_DIGEST_SETTLE_FRAMES )
        return;
    {
        struct ReplayDigest d;
        char const* dump = getenv("TORIRS_REPLAY_DIGEST_DUMP");

        if( dump && dump[0] )
        {
            char path[1024];

            snprintf(path, sizeof(path), "%s.%d.txt", dump, host->rsprox_replay.digest.tick);
            ReplayDigest_TakeDumping(&host->app, &d, path);
        }
        else
            ReplayDigest_Take(&host->app, &d);
        ReplayDigest_Print(&d, host->rsprox_replay.digest.tick);
    }
    if( host->rsprox_replay.digest.stage == 1 &&
        host->rsprox_replay.digest.tick + RSPROX_REPLAY_DIGEST_AFTER <= st.tick_count )
    {
        host->rsprox_replay.digest.stage = 2;
        host->rsprox_replay.digest.serial_at = RS_ServerTick_Serial(&host->app.server_tick);
        host->rsprox_replay.digest.tick += RSPROX_REPLAY_DIGEST_AFTER;
        NetTransport_ReplayHoldAt(host->sock, host->rsprox_replay.digest.tick);
        return;
    }
    /* Both printed: the run is over. */
    host->rsprox_replay.digest.stage = 4;
    host->harness.max_frames = host->harness.frame_count;
}

/* One line per landed seek: where its milliseconds went, phase by phase, on
 * the transport's wall clock. Printed the frame after it landed, so the
 * present (the first frame drawn again) is in it. */
static void
main_rsprox_replay_seek_report(struct MainHost* host)
{
    assert(host);
    struct ReplaySeekTimes t;
    uint64_t const now = PlatformWindow_Ticks64(); /* wall-clock: the seek report's spans */
    uint64_t chase_from;
    uint64_t preroll_from;

    static unsigned printed;

    NetTransport_ReplaySeekTimes(host->sock, &t);
    if( t.serial == 0 || t.serial == printed )
        return;
    printed = t.serial;
#define RSPROX_SPAN(a, b) ((a) && (b) && (b) >= (a) ? (double)((b) - (a)) : 0.0)
    if( !t.fast )
    {
        TORIRS_REPORT("replay: seek breakdown to tick %d from %d (full simulation): restart+login "
                      "%.0f ms, simulate %.0f ms, present %.0f ms, total %.0f ms\n",
                      t.target, t.from, RSPROX_SPAN(t.start_ms, t.session_ms),
                      RSPROX_SPAN(t.session_ms ? t.session_ms : t.start_ms, t.landed_ms),
                      RSPROX_SPAN(t.landed_ms, now), RSPROX_SPAN(t.start_ms, now));
        return;
    }
    chase_from = t.session_ms ? t.session_ms : t.start_ms;
    preroll_from = t.world_built_ms ? t.world_built_ms : t.world_ms;
    if( t.restore_tick >= 0 && t.restored_ms )
    {
        /* From a session checkpoint (replay/replay_checkpoint.h): the tick in
         * hand finished, then the restore, then the chase from there. */
        TORIRS_REPORT("replay: seek breakdown to tick %d from %d (fast, checkpoint at %d): finish tick %.0f ms, "
                      "restore %.2f ms, chase %.0f ms (%d ticks), keyframe %s %.0f ms, pre-roll %.0f ms, "
                      "present %.0f ms, total %.0f ms\n",
                      t.target, t.from, t.restore_tick, RSPROX_SPAN(t.start_ms, t.restored_ms), t.restore_cost_ms,
                      RSPROX_SPAN(t.restored_ms, t.world_ms), t.chase_ticks,
                      t.world_rebuilt ? "scene build" : "(scene kept)", RSPROX_SPAN(t.world_ms, preroll_from),
                      RSPROX_SPAN(preroll_from, t.landed_ms), RSPROX_SPAN(t.landed_ms, now),
                      RSPROX_SPAN(t.start_ms, now));
        return;
    }
    TORIRS_REPORT("replay: seek breakdown to tick %d from %d (fast): restart+login %.0f ms, "
                  "chase %.0f ms (%d ticks), keyframe %s %.0f ms, pre-roll %.0f ms, present "
                  "%.0f ms, total %.0f ms\n",
                  t.target, t.from, RSPROX_SPAN(t.start_ms, t.session_ms),
                  RSPROX_SPAN(chase_from, t.world_ms), t.chase_ticks,
                  t.world_rebuilt ? "scene build" : "(scene kept)",
                  RSPROX_SPAN(t.world_ms, preroll_from), RSPROX_SPAN(preroll_from, t.landed_ms),
                  RSPROX_SPAN(t.landed_ms, now), RSPROX_SPAN(t.start_ms, now));
#undef RSPROX_SPAN
}

static void
main_rsprox_replay_seek_frame(struct MainHost* host)
{
    assert(host);
    int const seeking = NetTransport_ReplaySeeking(host->sock);

    if( seeking && !host->rsprox_replay.seek.active )
    {
        host->rsprox_replay.seek.active = 1;
        host->rsprox_replay.seek.cycles_per_frame = GameClock_SeekCyclesPerFrame(&host->clock);
        host->rsprox_replay.seek.master_volume = host->app.audio.master_volume;
        host->rsprox_replay.seek.device_present = host->app.audio.device_present;
        RS_Audio_SetDevicePresent(&host->app.audio, false);
        GameClock_SetSeekCyclesPerFrame(&host->clock, RSPROX_REPLAY_SEEK_CYCLES_PER_FRAME);
        App_RenderSkipHold(&host->app, 1);
    }
    else if( !seeking && host->rsprox_replay.seek.present_pending )
    {
        host->rsprox_replay.seek.present_pending = 0;
        main_rsprox_replay_seek_report(host);
    }
    if( !seeking && host->rsprox_replay.seek.active )
    {
        host->rsprox_replay.seek.active = 0;
        host->rsprox_replay.seek.present_pending = 1;
        GameClock_SetSeekCyclesPerFrame(&host->clock, host->rsprox_replay.seek.cycles_per_frame);
        App_RenderSkipHold(&host->app, 0);
        RS_Audio_SetDevicePresent(&host->app.audio, host->rsprox_replay.seek.device_present);
        RS_Audio_SetMasterVolume(&host->app.audio, host->rsprox_replay.seek.master_volume, &host->app.audio_out);
    }
    /* Silent every frame of it: a setting the replay's own packets move
     * (RS_CS2Host_SyncAudioVarp) is kept for the end of the seek instead. */
    if( host->rsprox_replay.seek.active && host->app.audio.master_volume != 0 )
    {
        host->rsprox_replay.seek.master_volume = host->app.audio.master_volume;
        RS_Audio_SetMasterVolume(&host->app.audio, 0, &host->app.audio_out);
    }
    /* --replay-at: the next tick in the list, once the session plays and the
     * seek before it has landed. */
    if( host->rsprox_replay.at && !seeking )
    {
        struct NetTransportReplayStatus st;

        NetTransport_ReplayGetStatus(host->sock, &st);
        if( strcmp(st.phase, "playing") == 0 )
        {
            char* end = NULL;
            long const tick = strtol(host->rsprox_replay.at, &end, 10);

            if( end == host->rsprox_replay.at )
            {
                TORIRS_ERR("replay: --replay-at: '%s' is not a tick\n", host->rsprox_replay.at);
                host->rsprox_replay.at = NULL;
            }
            else
            {
                host->rsprox_replay.at = *end == ',' ? end + 1 : NULL;
                NetTransport_ReplayHold(host->sock);
                NetTransport_ReplaySeek(host->sock, (int)tick);
                host->rsprox_replay.digest.seek_issued = 1;
                return;
            }
        }
    }
    /* --replay-from: the seek has landed and the client holds there; play on. */
    if( host->rsprox_replay.run_after_seek && !host->rsprox_replay.at && !seeking &&
        host->rsprox_replay.digest.seek_issued )
    {
        struct NetTransportReplayStatus st;

        NetTransport_ReplayGetStatus(host->sock, &st);
        if( strcmp(st.phase, "playing") == 0 && st.held )
        {
            host->rsprox_replay.run_after_seek = 0;
            NetTransport_ReplayRun(host->sock);
        }
    }
    main_rsprox_replay_digest_frame(host, seeking);
    /* TORIRS_REPLAY_CHECKPOINT_CHECK (replay/replay_checkpoint_check.h). */
    if( ReplayCheckpointCheck_Frame(&host->app, host->sock, seeking) )
        host->harness.max_frames = host->harness.frame_count;
}

void
MainReplay_Frame(struct MainHost* host)
{
    assert(host);
    int unlocked;

    /* What the client has executed, before the seek's edge is read: a seek
     * lands on it. */
    NetTransport_ReplayClientTicks(host->sock, RS_ServerTick_Serial(&host->app.server_tick));
    /* A pipeline held on a scene build or a cache read is not a stalled seek.
     * App_WorldSettled, not WorldLoadState_Inflight: a background world job sets
     * no load in flight while it gathers and stages, and the packet pump pops
     * nothing until it commits (app_world_job.c). */
    NetTransport_ReplayClientBusy(host->sock, !App_WorldSettled(&host->app) || TaskRunner_HadWork(&host->app.packet_runner));
    /* Session checkpoints: take one at a clean boundary, restore one for a
     * seek (replay/replay_checkpoint_play.h). */
    ReplayCheckpointPlay_Frame(&host->app, host->sock);
    main_rsprox_replay_seek_frame(host);
    /* The speed limit (NetTransport_ReplaySetSpeed): the client runs its
     * cycles at that multiple of the wall clock, which the transport then
     * plays the recording off. The speed moves WALL only: an unlocked or
     * frame-locked client's time is its cycles' (clock/game_clock.h). */
    if( NetTransport_ReplaySpeed(host->sock) != GameClock_Speed(&host->clock) )
        GameClock_SetSpeed(&host->clock, NetTransport_ReplaySpeed(host->sock));
    unlocked = NetTransport_ReplayUnlocked(host->sock);
    if( unlocked != GameClock_Unlocked(&host->clock) )
    {
        GameClock_Lock(&host->clock, GAME_CLOCK_LOCK_UNLOCKED, unlocked);
        host->pacing.uncapped = unlocked ? 1 : host->rsprox_replay.uncapped;
    }
    /*
     * A client frame-locked from boot (TORIRS_MAX_FRAMES, which the browser's
     * fast-forward recipe sets beside TORIRS_LOGIC_CYCLES_PER_FRAME=k) never
     * goes back to the wall clock: releasing the unlock leaves its bounded
     * lock on, and it keeps paying k cycles a frame. Locked, the replay plays
     * off those cycles too (the game clock's world is the cycles under any
     * lock), so a lock does not slow such a run: hold and step it instead.
     * It is not slowed to one cycle a frame on purpose: game time keeps the
     * env's k stretch, and at one cycle a frame the link watch's 15 s
     * silence rule read that clock and dropped the session between two
     * ticks. The world clock itself is handed over before the poll
     * (main_frame.c, NetTransport_ReplayClock).
     */
    NetTransport_ReplayClientFrameLocked(host->sock, !unlocked && GameClock_FrameLocked(&host->clock));
}

/*
 * --replay: open the recording and shape the boot around it.
 *
 * The protocol is the recording's, because its packets are that revision's
 * prots: it replaces whatever the manifest or --rev named (the replay manifest
 * is rev 241's, for its cache). The "server" is the replay transport, and the
 * credentials are throwaway: the title screen's autologin submits them and the
 * transport answers whatever it is sent. Returns 0 to stop the boot.
 */
int
MainReplay_Open(struct MainHost* host)
{
    assert(host);
    char err[256];
    char const* rev_name;

    if( RsproxRecording_OpenFile(&host->rsprox_replay.rec, host->rsprox_replay.path, err, sizeof(err)) != 0 )
    {
        TORIRS_ERR("replay: %s: %s\n", host->rsprox_replay.path, err);
        return 0;
    }
    rev_name = RsproxRecording_RevName(&host->rsprox_replay.rec);
    if( !rev_name )
    {
        TORIRS_ERR("replay: %s is a revision %d recording; this client has no executor for "
                   "it (src/net/rev/revisions.ini)\n",
                   host->rsprox_replay.path, host->rsprox_replay.rec.revision);
        return 0;
    }
    /* Its packets name that revision's cache ids, so it reads that revision's
     * cache when the manifest says where one lives (torirs_host.js makes the
     * same swap for the browser's database and JS5 handshake). */
    if( host->cfg.replay.cache_dir_for_revision && host->cfg.cache_identity_set &&
        host->cfg.cache_revision != host->rsprox_replay.rec.revision )
    {
        static char replay_cache_dir[512];
        char const* hole = strstr(host->cfg.replay.cache_dir_for_revision, "{revision}");

        assert(hole);
        snprintf(replay_cache_dir, sizeof(replay_cache_dir), "%.*s%d%s",
                 (int)(hole - host->cfg.replay.cache_dir_for_revision), host->cfg.replay.cache_dir_for_revision,
                 host->rsprox_replay.rec.revision, hole + strlen("{revision}"));
#if !defined(TORIRS_PLATFORM_WEB)
        {
            char probe_path[600];
            FILE* probe;

            snprintf(probe_path, sizeof(probe_path), "%s/main_file_cache.dat2", replay_cache_dir);
            probe = fopen(probe_path, "rb");
            if( !probe )
            {
                TORIRS_ERR("replay: %s is a revision %d recording and there is no cache at %s "
                           "(tools/fetch_cache_osrs.sh %d)\n",
                           host->rsprox_replay.path, host->rsprox_replay.rec.revision, replay_cache_dir,
                           host->rsprox_replay.rec.revision);
                return 0;
            }
            fclose(probe);
        }
#endif
        /* Every decoder reads its layouts from that revision's rscache table:
         * without one the boot reads through a NULL table (a 227 recording ran
         * off the registry's end in PlatformX_IO_InitCacheId, 2026-12-18), so
         * it is refused here, by name, as a missing cache is. */
        if( !RSCache_RevForIdentity(host->cfg.cache_game, host->cfg.cache_epoch, host->rsprox_replay.rec.revision,
                                    host->cfg.cache_quirks) )
        {
            TORIRS_ERR("replay: %s is a revision %d recording and rscache has no table for it "
                       "(3rd/rscache/README.md, \"Adding a revision\")\n",
                       host->rsprox_replay.path, host->rsprox_replay.rec.revision);
            return 0;
        }
        TORIRS_REPORT("replay: the recording is %s; it boots its own cache, %s\n", rev_name,
                      replay_cache_dir);
        host->cfg.cache_dir = replay_cache_dir;
        host->cfg.cache_revision = host->rsprox_replay.rec.revision;
    }
    else if( host->cfg.net.rev_name && host->cfg.net.rev_name[0] && strcmp(host->cfg.net.rev_name, rev_name) != 0 )
        TORIRS_REPORT("replay: the recording is %s; it replaces the boot's %s (the cache stays "
                      "the manifest's)\n",
                      rev_name, host->cfg.net.rev_name);
    host->cfg.net.rev_name = rev_name;
    /* A replay plays in the mode it was recorded in, whatever device watches
     * it: the packets were written for the recorder's client, so the cache's
     * scripts are told they are that client. A phone's server opens the
     * mobile toplevel (601), and run as the desktop client its scripts lay
     * the chatbox out as the desktop's and the plugin rail stands up beside
     * it (CS2VM2_Runtime.on_mobile); a desktop recording watched on a phone is the
     * same mismatch the other way round. TORIRS_CLIENTTYPE /
     * TORIRS_ON_MOBILE still outrank it. */
    host->cfg.clienttype = host->rsprox_replay.rec.client_type;
    host->cfg.on_mobile = RsproxRecording_Mobile(&host->rsprox_replay.rec) ? 1 : -1;
    /* Framed with the client's own prot tables for that revision (the table
     * App_Init picks by cfg.net.rev_name), so a table that cannot frame the
     * recording is found here, before anything boots or plays. */
    if( RsproxRecording_Index(&host->rsprox_replay.rec, RsproxRecording_Rev(&host->rsprox_replay.rec), err,
                              sizeof(err)) != 0 )
    {
        TORIRS_ERR("replay: %s: %s\n", host->rsprox_replay.path, err);
        return 0;
    }
    /* And in the window class the recorder's client was in. It is the
     * client's own, so only the recorder's WINDOW_STATUS says it; without
     * this the watcher's saved class lays the recorder's toplevel out (a
     * fixed watcher, a resizable recording: the chatbox in pieces). The
     * transport restates it where the recording changes it and where a seek
     * lands (REPLAY_WINDOW). --windowmode outranks it. A phone's is not its
     * class: it runs resizable (app_boot.c). */
    if( !RsproxRecording_Mobile(&host->rsprox_replay.rec) && !host->cfg.window_mode )
    {
        int const mode = RsproxRecording_WindowModeBefore(
            &host->rsprox_replay.rec, RsproxRecording_Rev(&host->rsprox_replay.rec), 0);

        if( mode )
        {
            host->cfg.window_mode = mode;
            TORIRS_REPORT("replay: the recorder's client was %s\n",
                          mode == CS2VM_WINDOW_MODE_FIXED ? "fixed" : "resizable");
        }
    }
    host->cfg.net.connect_target = "replay";
    if( !host->cfg.net.connect_user || !host->cfg.net.connect_user[0] )
        host->cfg.net.connect_user = "replay";
    if( !host->cfg.net.connect_pass || !host->cfg.net.connect_pass[0] )
        host->cfg.net.connect_pass = "replay";
    TORIRS_REPORT("replay: %s: revision %d.%d, world %d (%s), %s, player %d\n",
                  host->rsprox_replay.path, host->rsprox_replay.rec.revision, host->rsprox_replay.rec.sub_revision,
                  host->rsprox_replay.rec.world_id, host->rsprox_replay.rec.world_host,
                  host->rsprox_replay.rec.client_name, host->rsprox_replay.rec.local_player_index);
    return 1;
}

