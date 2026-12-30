#include "main/main_internal.h"
#include "ui/torirs_chrome_exec_native.h"
#if defined(TORIRS_PLATFORM_WEB)
#include "platform/platform_web_items.h"
#endif
#include "ui/torirs_chrome_bake.h"
#include "ui/uitree_debug_overlay.h"

/** Every exit from main goes through here: the app frees what it owns, then
 *  ToriMem ends every group still live and reports what was not freed. */
void
MainTeardown_Shutdown(struct MainHost* host, struct App* a)
{
    assert(host);
#if defined(TORIRS_PLATFORM_WEB)
    PlatformWebItems_Close();
#endif
    App_Shutdown(a);
    /* The App and its side-apps borrowed the config's binding arrays. */
    BootManifest_ConfigRelease(&host->cfg);
#if MAIN_LAUNCH_SERVICE
    /* Before the exit walk: its atexit twin ran after ToriMem_Shutdown. */
    MainLaunch_Free();
#endif
    ToriRSInkwell_Shutdown();
#if defined(TORIRS_CHROME_EXEC_BROWSER_AVAILABLE)
    ToriRSChromeExec_BrowserShutdown();
#endif
#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
    ToriRSChromeExec_NativeShutdown();
#endif
#if defined(TORIRS_CHROME_SURFACE_SDL)
    ToriRSChromeExec_SdlSurfaceShutdown();
#endif
    /* Every chrome is gone: the bake's scales and the advance tables, made
     * the first time each scale was drawn or measured at. */
    ToriRSChromeBake_Shutdown();
    ToriRSChrome_AdvanceTablesFree();
    ToriDraw_NormalsPoolDrain();
    ToriMem_Free(ToriMem_Process(), host->harness.sim_pixels);
    host->harness.sim_pixels = NULL;
    host->harness.sim_pixel_count = 0;
    MainSim_InputFree();
    ToriMem_Shutdown();
}

/** Everything after the loop: final dumps, then release the platform. */
void
MainTeardown_FrameLoop(struct MainHost* host)
{
    assert(host);
    MainTrace_LoopFlush(host, 1);
    /* The agent control server goes first: its connections are told nothing
     * more, and its port file stops naming a port nobody listens on. */
    AgentServer_Stop(host->agent_server, &host->bus);
    host->agent_server = NULL;

    MainExitReport_Run(host);

    if( host->cmd_replay )
    {
        fclose(host->cmd_replay);
        /* TORIRS_REPLAY_BMP=path: dump the final replayed frame for golden
         * comparison against the recorded session. */
        if( getenv("TORIRS_REPLAY_BMP") )
        {
            int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
            assert(pixels);
            App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            bmp_write_file(
                getenv("TORIRS_REPLAY_BMP"), pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            TORIRS_LOG("wrote %s\n", getenv("TORIRS_REPLAY_BMP"));
            ToriMem_Free(ToriMem_Process(), pixels);
        }
    }
    CmdBus_RecordClose(&host->bus);

    /* Where a replay stood at exit: what --replay-at under TORIRS_MAX_FRAMES
     * is read for. */
    if( host->sock && NetTransport_IsReplay(host->sock) )
    {
        struct NetTransportReplayStatus st;

        NetTransport_ReplayGetStatus(host->sock, &st);
        TORIRS_REPORT("replay: at exit %s, tick %d of %d, clock %.1f s, held %d, seeking %d, "
                      "%llu server ticks executed\n",
                      st.phase, st.tick, st.tick_count, (double)st.clock_ms / 1000.0, st.held,
                      st.seeking, (unsigned long long)RS_ServerTick_Serial(&host->app.server_tick));
    }
    NetTransport_Free(host->sock);
    ReplayNpcTypes_Free(host->rsprox_replay.npc_types);
    host->rsprox_replay.npc_types = NULL;
    /*
     * The audio ledger, and the leak check the retained API makes possible.
     *
     * `assets_live` at exit is how many clips the backend still holds. A
     * session that played sounds ends with a few, because the scene keeps them
     * until it is torn down and that happens after this line -- so what this
     * catches is not "> 0" but a count that keeps *climbing* across a run, which
     * is the signature of ids being reloaded rather than reused. Everything else
     * here is the one place to see whether the mixer was starved, saturated or
     * muted.
     */
    if( ToriRS_AudioTraceEnabled() )
    {
        struct PlatformAudioStats stats = PlatformAudio_Stats(host->audio);
        TORIRS_ERR(
            "audio: %d commands, %d voices started (%d stolen, %d rejected), "
            "%d frames played, stream %d dropped / %d starved, %d assets still live\n",
            stats.commands,
            stats.voices_started,
            stats.voices_stolen,
            stats.voices_rejected,
            stats.frames_played,
            stats.stream_dropped_frames,
            stats.stream_starved_frames,
            stats.assets_live);
        TORIRS_LOG(
            "audio: bus gains effects/music/area %d/%d/%d\n",
            stats.bus_volume[TORIRS_AUDIO_BUS_EFFECTS],
            stats.bus_volume[TORIRS_AUDIO_BUS_MUSIC],
            stats.bus_volume[TORIRS_AUDIO_BUS_AREA]);
        /* "callbacks" is wrong on a lane whose schedule is fed from the frame
         * loop, where the count is Updates. The device period is the tell:
         * only a callback lane has one. */
        TORIRS_LOG(
            "audio: %d %s, %d underruns, period %.2f ms, "
            "interval %.2f/%.2f/%.2f ms, jitter peak %.2f ms, render peak %.2f ms\n",
            stats.updates,
            stats.callback_period_ms > 0.0 ? "callbacks" : "updates",
            stats.underruns,
            stats.callback_period_ms,
            stats.update_interval_min_ms,
            stats.update_interval_mean_ms,
            stats.update_interval_max_ms,
            stats.callback_jitter_max_ms,
            stats.render_max_ms);
        TORIRS_LOG(
            "audio: %s %d/%.1f/%d frames (now %d), capture dropped %d frames\n",
            stats.callback_period_ms > 0.0 ? "stream ring" : "schedule depth",
            stats.queue_min_frames,
            stats.queue_mean_frames,
            stats.queue_max_frames,
            stats.queue_current_frames,
            stats.capture_dropped_frames);
    }
    PlatformAudio_Free(host->audio);
    /*
     * The music player still holds the exclusion the backend handed it -- a
     * pointer into the backend just freed, mutex and all -- and App_Shutdown
     * (MainTeardown_Shutdown, after this) frees the player under it. With the device
     * closed there is no callback thread left to exclude, so the empty
     * exclusion (a no-op, torirs_audio.h) is the true one now. Locking the
     * destroyed mutex instead waited forever on Android's libc: every exit
     * hung in ToriRS_Music_Free, and a renderer restart's nativeStop with it
     * (an ANR on the phone, 2026-11-17).
     */
    {
        struct ToriRS_AudioExclusion const none = { 0 };
        ToriRS_Music_SetExclusion(&host->app.audio.music, none);
    }
    host->audio = NULL;
    MainRenderer_Stop(host);
    PlatformWindow_Free(host->platform);
}

