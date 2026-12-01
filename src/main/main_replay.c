#include "main/main_internal.h"

/*
 * --replay FILE (or TORIRS_RSPROX_REPLAY): an RSProx recording this client
 * plays as its server (platform/net_transport_replay.c), with its --replay-at
 * seek list, --replay-digest stage machine and seek state
 * (replay/replay_viewer.h).
 */
struct ReplayViewer rsprox_replay;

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
 * clock follows: one logic cycle a frame and no frame cap (App_SpeedUnlock)
 * while it is set, the wall clock again when it is not. The transport reads
 * the cycles, so the recording's gaps are kept in cycles either way.
 */
/*
 * A seek from a client that is not in a session: the recording finished, its
 * LOGOUT put the title screen up, and the automatic login was spent on the
 * session that ended. The seek restarts from the login, so the title's
 * prefill is armed once more with the throwaway credentials the replay booted
 * with (main_rsprox_replay_open). A link that is being re-established
 * (app_net_link_watch) needs nothing.
 */
#if defined(__EMSCRIPTEN__)
void
main_rsprox_replay_relogin(void)
{
    if( !app.net || app.net->state != TORIRS_NET_DISCONNECTED || NetLinkWatch_Lost(&app.net_link) )
        return;
    if( app.title_session.autologin_spent )
        TORIRS_REPORT("replay: the session has ended; logging in again for the seek\n");
    app.title_session.autologin_spent = false;
}
#endif

/* --replay-digest's frames (rsprox_replay.digest above). */
static void
main_rsprox_replay_digest_frame(int seeking)
{
    struct NetTransportReplayStatus st;

    if( !rsprox_replay.digest.on || rsprox_replay.digest.stage >= 4 || seeking || rsprox_replay.at ||
        !rsprox_replay.digest.seek_issued )
        return;
    NetTransport_ReplayGetStatus(sock, &st);
    if( strcmp(st.phase, "playing") != 0 || !st.held )
        return;
    if( rsprox_replay.digest.stage == 0 )
    {
        rsprox_replay.digest.stage = 1;
        rsprox_replay.digest.tick = st.tick;
        rsprox_replay.digest.settle = 0;
    }
    if( rsprox_replay.digest.stage == 2 )
    {
        if( RS_ServerTick_Serial(&app.server_tick) - rsprox_replay.digest.serial_at < RSPROX_REPLAY_DIGEST_AFTER )
            return;
        rsprox_replay.digest.stage = 3;
        rsprox_replay.digest.settle = 0;
    }
    /* Settled: the tick's scripts have run and nothing is parked. */
    if( !App_FrameSettled(&app) || TaskRunner_HadWork(&app.packet_runner) )
    {
        rsprox_replay.digest.settle = 0;
        return;
    }
    if( ++rsprox_replay.digest.settle < RSPROX_REPLAY_DIGEST_SETTLE_FRAMES )
        return;
    {
        struct ReplayDigest d;
        char const* dump = getenv("TORIRS_REPLAY_DIGEST_DUMP");

        if( dump && dump[0] )
        {
            char path[1024];

            snprintf(path, sizeof(path), "%s.%d.txt", dump, rsprox_replay.digest.tick);
            ReplayDigest_TakeDumping(&app, &d, path);
        }
        else
            ReplayDigest_Take(&app, &d);
        ReplayDigest_Print(&d, rsprox_replay.digest.tick);
    }
    if( rsprox_replay.digest.stage == 1 &&
        rsprox_replay.digest.tick + RSPROX_REPLAY_DIGEST_AFTER <= st.tick_count )
    {
        rsprox_replay.digest.stage = 2;
        rsprox_replay.digest.serial_at = RS_ServerTick_Serial(&app.server_tick);
        rsprox_replay.digest.tick += RSPROX_REPLAY_DIGEST_AFTER;
        NetTransport_ReplayHoldAt(sock, rsprox_replay.digest.tick);
        return;
    }
    /* Both printed: the run is over. */
    rsprox_replay.digest.stage = 4;
    main_harness.max_frames = main_harness.frame_count;
}

/* One line per landed seek: where its milliseconds went, phase by phase, on
 * the transport's wall clock. Printed the frame after it landed, so the
 * present (the first frame drawn again) is in it. */
static void
main_rsprox_replay_seek_report(void)
{
    struct ReplaySeekTimes t;
    uint64_t const now = PlatformWindow_Ticks64();
    uint64_t chase_from;
    uint64_t preroll_from;

    static unsigned printed;

    NetTransport_ReplaySeekTimes(sock, &t);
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
main_rsprox_replay_seek_frame(void)
{
    int const seeking = NetTransport_ReplaySeeking(sock);

    if( seeking && !rsprox_replay.seek.active )
    {
        rsprox_replay.seek.active = 1;
        rsprox_replay.seek.cycles_per_frame = App_LogicCyclesPerFrameSet();
        rsprox_replay.seek.master_volume = app.audio.master_volume;
        rsprox_replay.seek.device_present = app.audio.device_present;
        RS_Audio_SetDevicePresent(&app.audio, false);
        App_SetLogicCyclesPerFrame(RSPROX_REPLAY_SEEK_CYCLES_PER_FRAME);
        App_RenderSkipHold(&app, 1);
    }
    else if( !seeking && rsprox_replay.seek.present_pending )
    {
        rsprox_replay.seek.present_pending = 0;
        main_rsprox_replay_seek_report();
    }
    if( !seeking && rsprox_replay.seek.active )
    {
        rsprox_replay.seek.active = 0;
        rsprox_replay.seek.present_pending = 1;
        App_SetLogicCyclesPerFrame(rsprox_replay.seek.cycles_per_frame);
        App_RenderSkipHold(&app, 0);
        RS_Audio_SetDevicePresent(&app.audio, rsprox_replay.seek.device_present);
        RS_Audio_SetMasterVolume(&app.audio, rsprox_replay.seek.master_volume, &app.audio_out);
    }
    /* Silent every frame of it: a setting the replay's own packets move
     * (RS_CS2Host_SyncAudioVarp) is kept for the end of the seek instead. */
    if( rsprox_replay.seek.active && app.audio.master_volume != 0 )
    {
        rsprox_replay.seek.master_volume = app.audio.master_volume;
        RS_Audio_SetMasterVolume(&app.audio, 0, &app.audio_out);
    }
    /* Held, or seeking past a quiet stretch, the replay sends nothing for as
     * long as the page likes; that is not a server gone quiet
     * (NET_LINK_TIMEOUT_MS). */
    if( (seeking || NetTransport_ReplayHeld(sock)) && app.net_link.last_recv_ms &&
        !NetLinkWatch_Lost(&app.net_link) &&
        FrameClockSerial_LastFrameMs(&app.frame_clock.serial) > app.net_link.last_recv_ms )
        NetLinkWatch_NotePacket(
            &app.net_link, FrameClockSerial_LastFrameMs(&app.frame_clock.serial));

    /* --replay-at: the next tick in the list, once the session plays and the
     * seek before it has landed. */
    if( rsprox_replay.at && !seeking )
    {
        struct NetTransportReplayStatus st;

        NetTransport_ReplayGetStatus(sock, &st);
        if( strcmp(st.phase, "playing") == 0 )
        {
            char* end = NULL;
            long const tick = strtol(rsprox_replay.at, &end, 10);

            if( end == rsprox_replay.at )
            {
                TORIRS_ERR("replay: --replay-at: '%s' is not a tick\n", rsprox_replay.at);
                rsprox_replay.at = NULL;
            }
            else
            {
                rsprox_replay.at = *end == ',' ? end + 1 : NULL;
                NetTransport_ReplayHold(sock);
                NetTransport_ReplaySeek(sock, (int)tick);
                rsprox_replay.digest.seek_issued = 1;
                return;
            }
        }
    }
    /* --replay-from: the seek has landed and the client holds there; play on. */
    if( rsprox_replay.run_after_seek && !rsprox_replay.at && !seeking &&
        rsprox_replay.digest.seek_issued )
    {
        struct NetTransportReplayStatus st;

        NetTransport_ReplayGetStatus(sock, &st);
        if( strcmp(st.phase, "playing") == 0 && st.held )
        {
            rsprox_replay.run_after_seek = 0;
            NetTransport_ReplayRun(sock);
        }
    }
    main_rsprox_replay_digest_frame(seeking);
    /* TORIRS_REPLAY_CHECKPOINT_CHECK (replay/replay_checkpoint_check.h). */
    if( ReplayCheckpointCheck_Frame(&app, sock, seeking) )
        main_harness.max_frames = main_harness.frame_count;
}

void
main_rsprox_replay_frame(void)
{
    int unlocked;

    /* What the client has executed, before the seek's edge is read: a seek
     * lands on it. */
    NetTransport_ReplayClientTicks(sock, RS_ServerTick_Serial(&app.server_tick));
    /* A pipeline held on a scene build or a cache read is not a stalled seek.
     * App_WorldSettled, not WorldLoadState_Inflight: a background world job sets
     * no load in flight while it gathers and stages, and the packet pump pops
     * nothing until it commits (app_world_job.c). */
    NetTransport_ReplayClientBusy(sock, !App_WorldSettled(&app) || TaskRunner_HadWork(&app.packet_runner));
    /* Session checkpoints: take one at a clean boundary, restore one for a
     * seek (replay/replay_checkpoint_play.h). */
    ReplayCheckpointPlay_Frame(&app, sock);
    main_rsprox_replay_seek_frame();
    /* The speed limit (NetTransport_ReplaySetSpeed): the client runs its
     * cycles at that multiple of the wall clock, which the transport then
     * plays the recording off. */
    if( NetTransport_ReplaySpeed(sock) != App_SpeedScale() )
        App_SpeedScaleSet(NetTransport_ReplaySpeed(sock));
    unlocked = NetTransport_ReplayUnlocked(sock);
    if( unlocked != App_SpeedUnlocked() )
    {
        if( unlocked )
            App_SpeedUnlock();
        else
            App_SpeedRelock();
        main_pacing.uncapped = unlocked ? 1 : rsprox_replay.uncapped;
    }
    /*
     * A client frame-locked from boot (TORIRS_MAX_FRAMES, which the browser's
     * fast-forward recipe sets beside TORIRS_LOGIC_CYCLES_PER_FRAME=k) never
     * goes back to the wall clock: App_SpeedRelock leaves its frame lock on,
     * and it keeps paying k cycles a frame. Locked, the replay plays off those
     * cycles too (NetTransport_ReplayClientFrameLocked), so a lock does not
     * slow such a run: hold and step it instead. It is not slowed to one cycle
     * a frame on purpose: the frame clock keeps the env's k stretch
     * (app_frame.c app_frame_clock), and at one cycle a frame the link watch's
     * 15 s silence rule read that clock and dropped the session between two
     * ticks.
     */
    NetTransport_ReplayClientFrameLocked(sock, !unlocked && App_FrameLocked());
    NetTransport_ReplayClock(sock, App_LogicCyclesRun());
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
main_rsprox_replay_open(void)
{
    char err[256];
    char const* rev_name;

    if( RsproxRecording_OpenFile(&rsprox_replay.rec, rsprox_replay.path, err, sizeof(err)) != 0 )
    {
        TORIRS_ERR("replay: %s: %s\n", rsprox_replay.path, err);
        return 0;
    }
    rev_name = RsproxRecording_RevName(&rsprox_replay.rec);
    if( !rev_name )
    {
        TORIRS_ERR("replay: %s is a revision %d recording; this client has no executor for "
                   "it (src/net/rev/revisions.ini)\n",
                   rsprox_replay.path, rsprox_replay.rec.revision);
        return 0;
    }
    /* Its packets name that revision's cache ids, so it reads that revision's
     * cache when the manifest says where one lives (torirs_host.js makes the
     * same swap for the browser's database and JS5 handshake). */
    if( cfg.replay.cache_dir_for_revision && cfg.cache_identity_set &&
        cfg.cache_revision != rsprox_replay.rec.revision )
    {
        static char replay_cache_dir[512];
        char const* hole = strstr(cfg.replay.cache_dir_for_revision, "{revision}");

        assert(hole);
        snprintf(replay_cache_dir, sizeof(replay_cache_dir), "%.*s%d%s",
                 (int)(hole - cfg.replay.cache_dir_for_revision), cfg.replay.cache_dir_for_revision,
                 rsprox_replay.rec.revision, hole + strlen("{revision}"));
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
                           rsprox_replay.path, rsprox_replay.rec.revision, replay_cache_dir,
                           rsprox_replay.rec.revision);
                return 0;
            }
            fclose(probe);
        }
#endif
        TORIRS_REPORT("replay: the recording is %s; it boots its own cache, %s\n", rev_name,
                      replay_cache_dir);
        cfg.cache_dir = replay_cache_dir;
        cfg.cache_revision = rsprox_replay.rec.revision;
    }
    else if( cfg.net.rev_name && cfg.net.rev_name[0] && strcmp(cfg.net.rev_name, rev_name) != 0 )
        TORIRS_REPORT("replay: the recording is %s; it replaces the boot's %s (the cache stays "
                      "the manifest's)\n",
                      rev_name, cfg.net.rev_name);
    cfg.net.rev_name = rev_name;
    /* A replay plays in the mode it was recorded in, whatever device watches
     * it: the packets were written for the recorder's client, so the cache's
     * scripts are told they are that client. A phone's server opens the
     * mobile toplevel (601), and run as the desktop client its scripts lay
     * the chatbox out as the desktop's and the plugin rail stands up beside
     * it (CS2VM2_OnMobile); a desktop recording watched on a phone is the
     * same mismatch the other way round. TORIRS_CLIENTTYPE /
     * TORIRS_ON_MOBILE still outrank it. */
    cfg.clienttype = rsprox_replay.rec.client_type;
    cfg.on_mobile = RsproxRecording_Mobile(&rsprox_replay.rec) ? 1 : -1;
    /* Framed with the client's own prot tables for that revision (the table
     * App_Init picks by cfg.net.rev_name), so a table that cannot frame the
     * recording is found here, before anything boots or plays. */
    if( RsproxRecording_Index(&rsprox_replay.rec, RsproxRecording_Rev(&rsprox_replay.rec), err,
                              sizeof(err)) != 0 )
    {
        TORIRS_ERR("replay: %s: %s\n", rsprox_replay.path, err);
        return 0;
    }
    /* And in the window class the recorder's client was in. It is the
     * client's own, so only the recorder's WINDOW_STATUS says it; without
     * this the watcher's saved class lays the recorder's toplevel out (a
     * fixed watcher, a resizable recording: the chatbox in pieces). The
     * transport restates it where the recording changes it and where a seek
     * lands (REPLAY_WINDOW). --windowmode outranks it. A phone's is not its
     * class: it runs resizable (app_boot.c). */
    if( !RsproxRecording_Mobile(&rsprox_replay.rec) && !cfg.window_mode )
    {
        int const mode = RsproxRecording_WindowModeBefore(
            &rsprox_replay.rec, RsproxRecording_Rev(&rsprox_replay.rec), 0);

        if( mode )
        {
            cfg.window_mode = mode;
            TORIRS_REPORT("replay: the recorder's client was %s\n",
                          mode == CS2VM_WINDOW_MODE_FIXED ? "fixed" : "resizable");
        }
    }
    cfg.net.connect_target = "replay";
    if( !cfg.net.connect_user || !cfg.net.connect_user[0] )
        cfg.net.connect_user = "replay";
    if( !cfg.net.connect_pass || !cfg.net.connect_pass[0] )
        cfg.net.connect_pass = "replay";
    TORIRS_REPORT("replay: %s: revision %d.%d, world %d (%s), %s, player %d\n",
                  rsprox_replay.path, rsprox_replay.rec.revision, rsprox_replay.rec.sub_revision,
                  rsprox_replay.rec.world_id, rsprox_replay.rec.world_host,
                  rsprox_replay.rec.client_name, rsprox_replay.rec.local_player_index);
    return 1;
}

