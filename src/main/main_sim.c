#include "telemetry/telemetry.h"
#include "main/main_internal.h"
#if defined(TORIRS_EMBED_SERVER)
#include "torirsserver/torirs_server_embed.h"
#endif

/* Render one frame into a BMP for the CS2 harness. Same path TORIRS_EXIT_BMP
 * uses, so a harness frame and an exit frame are the same picture. */
void
MainSim_HarnessShot(
    void* user,
    char const* path)
{
    struct App* app = (struct App*)user;
    int* pixels = (int*)ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
    assert(pixels);
    App_Render(app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    bmp_write_file(path, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
    ToriMem_Free(ToriMem_Process(), pixels);
}

/* Run the script the CS2 harness posted: the main queue's one drain. */
void
MainSim_HarnessDrain(void* user)
{
    struct App* app = (struct App*)user;
    assert(app);
    (void)App_DrainMain(app, 0);
}


void
MainSim_RenderFrame(struct MainHost* host, struct App* app)
{
    assert(host);
    size_t const want = (size_t)UITREE_LAYOUT_ROOT_W * (size_t)UITREE_LAYOUT_ROOT_H;

    /* Reallocated on growth: the canvas is no longer fixed for the life of the
     * process, and App_Render writes exactly want ints. */
    if( !host->harness.sim_pixels || host->harness.sim_pixel_count < want )
    {
        int* grown = ToriMem_Realloc(ToriMem_Process(), host->harness.sim_pixels, want * sizeof(int));
        assert(grown);
        host->harness.sim_pixels = grown;
        host->harness.sim_pixel_count = want;
    }
    App_Render(app, host->harness.sim_pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
}

void
MainSim_BootAudio(struct MainHost* host)
{
    assert(host);
    /* TORIRS_SIM_SONG / TORIRS_SIM_JINGLE=<id>: start a music track or a
     * jingle once the client is up. The only way to hear the synth without
     * a server, and the check that "music plays" means a speaker rather
     * than a counter. */
    if( getenv("TORIRS_SIM_SONG") )
        host->harness.sim_song_id = atoi(getenv("TORIRS_SIM_SONG"));
    if( getenv("TORIRS_SIM_JINGLE") )
        host->harness.sim_jingle_id = atoi(getenv("TORIRS_SIM_JINGLE"));

    if( getenv("TORIRS_SIM_SOUND") )
    {
        int parsed_id = -1;
        int parsed_loops = 1;
        int parsed_every = 0;
        int fields = sscanf(
            getenv("TORIRS_SIM_SOUND"), "%d,%d,%d", &parsed_id, &parsed_loops, &parsed_every);
        if( fields >= 1 && parsed_id >= 0 )
        {
            host->harness.sim_sound_id = parsed_id;
            host->harness.sim_sound_loops = fields >= 2 && parsed_loops > 0 ? parsed_loops : 1;
            host->harness.sim_sound_every = fields >= 3 && parsed_every > 0 ? parsed_every : 0;
        }
        else
        {
            TORIRS_ERR("TORIRS_SIM_SOUND: expected id[,loops[,every_frames]]\n");
        }
    }
}

int
MainSim_BootCmdReplay(struct MainHost* host)
{
    assert(host);
    /* TORIRS_CMD_RECORD=file: tee every pushed command to a replayable
     * .trscmd file. TORIRS_CMD_REPLAY=file: drive the loop from a prior
     * recording instead of SDL events, timestamps included. */
    if( getenv("TORIRS_CMD_RECORD") )
    {
        if( !CmdBus_RecordOpen(&host->bus, getenv("TORIRS_CMD_RECORD")) )
            TORIRS_ERR("cmdbus: cannot record to %s\n", getenv("TORIRS_CMD_RECORD"));
    }
    if( getenv("TORIRS_CMD_REPLAY") )
    {
        host->cmd_replay = CmdReplay_Open(getenv("TORIRS_CMD_REPLAY"));
        if( !host->cmd_replay )
        {
            TORIRS_ERR("cmdbus: cannot replay %s\n", getenv("TORIRS_CMD_REPLAY"));
            PlatformWindow_Free(host->platform);
            MainTeardown_Shutdown(host, &host->app);
            return 1;
        }
        /* A recording carries its own clock (GAME_CLOCK_RECORDED). */
        GameClock_SetSource(&host->clock, GAME_CLOCK_RECORDED);
    }
    return MAIN_CONTINUE;
}

void
MainSim_BootSeedChat(struct MainHost* host)
{
    assert(host);
    /* TORIRS_SEED_CHAT=N: inject N game chat lines (scroll-clipped) for
     * Soft3D / GL3 smoke comparison. */
    if( getenv("TORIRS_SEED_CHAT") )
    {
        long n = atol(getenv("TORIRS_SEED_CHAT"));
        if( n < 1 )
            n = 12;
        if( n > 40 )
            n = 40;
        for( long i = 0; i < n; i++ )
        {
            char line[96];
            snprintf(
                line, sizeof(line), "Seed chat line %ld — scroll container text check", i + 1);
            RS_CS2Host_ChatAdd(&host->app.host, RS_CHAT_TYPE_GAME, NULL, NULL, line);
        }
    }
}

void
MainSim_BootLoopCaps(struct MainHost* host)
{
    assert(host);
    /* TORIRS_MAX_FRAMES=N: exit after N loop iterations (headless smoke
     * runs under SDL_VIDEODRIVER=dummy, where no quit event ever comes). */
    host->harness.max_frames = getenv("TORIRS_MAX_FRAMES") ? atol(getenv("TORIRS_MAX_FRAMES")) : 0;
    host->harness.sim_after_ready =
        getenv("TORIRS_SIM_AFTER_READY") && atoi(getenv("TORIRS_SIM_AFTER_READY"));
    host->harness.sim_ready = host->harness.sim_ready_failed = 0;
    host->harness.sim_ready_start_ms = PlatformWindow_Ticks64(); /* wall-clock: harness timing */
    host->harness.sim_next_frame_ms = 0;
    host->harness.frame_count = host->harness.sim_after_ready ? -1 : 0;
    /* The game clock needs this too: a bounded run ticks once per frame
     * rather than on the wall clock (GAME_CLOCK_LOCK_BOUNDED), so `clientclock`
     * lands on the same cycle every run and an emit dump is reproducible. A
     * readiness-based native scenario uses the ordinary logic clock. Only its
     * synthetic actions and exit fence use scenario ticks. */
    GameClock_Lock(&host->clock, GAME_CLOCK_LOCK_BOUNDED,
                   !host->harness.sim_after_ready && host->harness.max_frames > 0);
}

void
MainSim_BootClock(struct MainHost* host)
{
    assert(host);
    char const* step_knob = getenv("TORIRS_EMBED_CLOCK_MS");
    int step_ms = step_knob && step_knob[0] ? atoi(step_knob) : 0;
    int k;

    /*
     * TORIRS_LOGIC_CYCLES_PER_FRAME=k (headless only; raid seam21). A bounded
     * headless frame (TORIRS_MAX_FRAMES) pays k 20 ms logic cycles in a row
     * instead of one, and the world's clock moves k x 20 ms a frame, so a
     * 600 ms server tick is still 30 client cycles -- every clientscript
     * clock, animation and timer sees the same 50 Hz -- while the frame loop
     * runs 30/k times per tick instead of 30. k must divide 30. The embedded
     * server reads the same knob (its party seats carry it), so an embed build
     * takes its answer.
     */
#ifdef TORIRS_EMBED_SERVER
    k = ToriRSServer_EmbedLogicCyclesPerFrame();
#else
    {
        char const* env = getenv("TORIRS_LOGIC_CYCLES_PER_FRAME");

        k = env && env[0] ? atoi(env) : 1;
        if( k < 1 || k > GAME_CLOCK_CYCLES_PER_TICK || GAME_CLOCK_CYCLES_PER_TICK % k != 0 )
        {
            fprintf(stderr, "app: TORIRS_LOGIC_CYCLES_PER_FRAME=%s must divide 30\n", env ? env : "");
            abort();
        }
    }
#endif
    GameClock_SetCyclesPerFrame(&host->clock, k);
    /* A content test keeps its own virtual clock (content_test.c). */
    if( ContentTest_Enabled() )
        GameClock_SetSource(&host->clock, GAME_CLOCK_VIRTUAL);
    /* TORIRS_EMBED_CLOCK_MS=<ms>: the in-process server's world steps this
     * many ms a frame instead of following the wall clock, so a bounded
     * headless run of a live world comes out the same every time (two runs
     * of the Zuk encounter put the glyph in different places on the wall
     * clock). 20 matches the client's cycle: 30 frames make one tick. A
     * replay's world is its recording's, which the knob never moved. */
    if( step_ms < 0 )
        step_ms = 0;
    if( !host->rsprox_replay.path )
        GameClock_SetWorldStep(&host->clock, step_ms);
    /* A replay's world on the wall clock: a stall (a hidden tab, a
     * synchronous load) is not recorded time. */
    if( host->rsprox_replay.path )
        GameClock_SetWorldStallCap(&host->clock, NET_TRANSPORT_REPLAY_MAX_STEP_MS);
    /* A WATCHED client (TORIRS_DRIVE_ON_DEMAND=1, raid seam23) hands its
     * world the watched rule a content test's driver would have had. */
    GameClock_SetWorldWatched(&host->clock, PluginDrive_OnDemand() && !ContentTest_Enabled());
    host->cfg.game_clock = &host->clock;
}

/* The offline scenario knobs the frame loop acts on once the client is up:
 * the interfaces to open, boot stats, and the IF_SETHIDE / varp / IF_SETTAB
 * replays. */
void
MainSim_BootScenario(struct MainHost* host)
{
    assert(host);
    /* TORIRS_SIM_OPENMAIN=<iface>: once the gameframe is up, mount an
     * interface into the main-modal slot exactly as an IF_OPENMAIN packet
     * would. Offline repro for server-driven modals (player design 3559). */
    host->harness.sim_openmain = getenv("TORIRS_SIM_OPENMAIN")
                       ? (int)strtol(getenv("TORIRS_SIM_OPENMAIN"), NULL, 0)
                       : -1;
    host->harness.sim_openmain_done = 0;

    /* TORIRS_SIM_OPENSIDE=<iface>: the same for the side-panel slot. The
     * main-modal slot refuses a side interface ("no mount region"), so the
     * sidebar panels — settings_side 116 and friends — are only reachable
     * offline through here. */
    host->harness.sim_openside = getenv("TORIRS_SIM_OPENSIDE")
                       ? (int)strtol(getenv("TORIRS_SIM_OPENSIDE"), NULL, 0)
                       : -1;
    host->harness.sim_openside_done = 0;

    /* TORIRS_SIM_OPENCHAT=<iface>: same, for the chatback dialog slot
     * (reference IF_OPENCHAT / chatComId). Offline repro for the
     * server-driven chat dialogs (option menus 2459.., npc/player chat). */
    host->harness.sim_openchat = getenv("TORIRS_SIM_OPENCHAT")
                       ? (int)strtol(getenv("TORIRS_SIM_OPENCHAT"), NULL, 0)
                       : -1;
    host->harness.sim_openchat_done = 0;

    /* TORIRS_BOOT_STATS=1: how long the gameframe took to come up, and
     * whether the frame loop or the work itself is the limit. `capped` is
     * the number of boot frames that used their whole per-frame scheduler
     * budget — those are frames that had more work ready and were stopped. */
    /* Telemetry's boot source at a level (alias TORIRS_BOOT_STATS). */
    host->harness.boot_stats = ToriTelemetry_Level(TORI_TELEM_SRC_BOOT) > 0;
    host->harness.boot_start_ms = PlatformWindow_Ticks64(); /* wall-clock: harness timing */
    host->harness.boot_reported = 0;
    host->harness.world_reported = 0;
    ToriRS_BootTelemetry_Mark("frame_loop");

    host->harness.sim_sethide = getenv("TORIRS_SIM_SETHIDE");
    host->harness.sim_sethide_done = 0;

    /* TORIRS_SIM_SETVARP="id:value,...": drive the varps the IF1 "active"
     * scripts read (spec energy 300/301, attack style, ...) without a
     * server, so widgets whose whole behaviour is getIfActive can be seen
     * offline. Applied every frame — a re-bake would otherwise reset them. */
    host->harness.sim_setvarp = getenv("TORIRS_SIM_SETVARP");

    /* TORIRS_SIM_SETTAB="tabno:iface": replay IF_SETTAB offline, so the
     * sidebar panels the server assigns (combat tab 3796, stats, ...) can
     * be inspected without a session. */
    host->harness.sim_settab = getenv("TORIRS_SIM_SETTAB");
    host->harness.sim_settab_done = 0;

    MainSim_InjectBoot(host);
}

/* Counted whether or not a cap is set: the TORIRS_SIM_* harness knobs
 * address frames by this number, and an uncapped run -- the only one
 * whose logic ticks are wall-clock, so the only one that behaves like a
 * player's -- used to leave it at zero and never fire them. */
int
MainSim_FrameGate(struct MainHost* host)
{
    assert(host);
    if( host->harness.sim_after_ready )
    {
        uint64_t const simulation_now = PlatformWindow_Ticks64(); /* wall-clock: a readiness scenario's pace */
        if( !host->harness.sim_ready )
        {
            if( RS_ClientPhase_Ready(&host->app.phase) && RS_ClientPhase_Screen(&host->app.phase) == APP_SCREEN_GAME &&
                !App_AsyncPending(&host->app) &&
                (!host->app.net || (host->app.net->state == TORIRS_NET_GAME && RS_RebuildRegion_CentreX(&host->app.rebuild_region) >= 0)) )
            {
                host->harness.sim_ready = 1;
                host->harness.frame_count = 0;
                host->harness.sim_next_frame_ms = simulation_now;
                TORIRS_REPORT(
                    "SIM_READY elapsed_ms=%llu tree_generation=%u\n",
                    (unsigned long long)(simulation_now - host->harness.sim_ready_start_ms),
                    host->app.tree ? host->app.tree->generation : 0);
            }
            else if( simulation_now - host->harness.sim_ready_start_ms > 60000 )
            {
                TORIRS_ERR("SIM_READY failed: gameplay did not become ready within 60 seconds\n");
                host->harness.sim_ready_failed = 1;
                return 0;
            }
        }
        /* Loading spins drain real IO; they are not scenario time. Advancing
         * this clock at most once per 20 ms also prevents a later async mount
         * from consuming the whole test before its server can answer. */
        if( host->harness.sim_ready && simulation_now >= host->harness.sim_next_frame_ms )
        {
            host->harness.frame_count++;
            host->harness.sim_next_frame_ms = simulation_now + 20;
        }
    }
    else
        host->harness.frame_count++;
    if( host->harness.max_frames > 0 && host->harness.frame_count > host->harness.max_frames )
    {
        ToriDraw_EipSampleStop("frames");
        ToriDraw_FrameAbDump("frames");
        return 0;
    }
    /* t.finish(code): same branch as TORIRS_MAX_FRAMES above, so a quest
     * script's own verdict stops the loop exactly the way a bounded smoke
     * run does. PluginDrive_Finished answers 0 (never finished) outside a
     * quest run and in every build without EMBED_SERVER -- see
     * torirs_plugin_drive.h. */
    {
        int code = 0;
        if( PluginDrive_Finished(&code) )
        {
            host->quest.quest_exit_pending = 1;
            host->quest.quest_exit_code = code;
            ToriDraw_EipSampleStop("frames");
            ToriDraw_FrameAbDump("frames");
            return 0;
        }
    }
    return 1;
}

/* TORIRS_BMP_SERIES=dir,start,step,count: write a numbered App_Render frame
 * every `step` loop iterations from `start` on — a film strip of a live
 * sequence. Single frames (TORIRS_EXIT_BMP) cannot catch a two-tick
 * animation whose start jitters with login time; a strip through the whole
 * window can. */
void
MainSim_BeforeInput(struct MainHost* host)
{
    assert(host);
    {
        static char series_dir[512];
        static long series_start = -1, series_step = 1, series_count = 0, series_written = 0;
        static int series_parsed = 0;
        if( !series_parsed )
        {
            char const* env = getenv("TORIRS_BMP_SERIES");
            series_parsed = 1;
            if( env )
                sscanf(
                    env,
                    "%511[^,],%ld,%ld,%ld",
                    series_dir,
                    &series_start,
                    &series_step,
                    &series_count);
        }
        if( App_FrameSettled(&host->app) && series_start >= 0 && series_written < series_count &&
            host->harness.frame_count >= series_start &&
            (host->harness.frame_count - series_start) % (series_step > 0 ? series_step : 1) == 0 )
        {
            int* pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)UITREE_LAYOUT_ROOT_W * UITREE_LAYOUT_ROOT_H, sizeof(int));
            assert(pixels);
            char path[600];
            if( torirs_env_anim_debug() )
                TORIRS_LOG("bmp_series: frame_count=%ld\n", host->harness.frame_count);
            extern int g_torirs_painter_force;
            /* TORIRS_PAINTER_ALT=1: write frame_N.bmp painted by world3d AND
             * frame_N_bucket.bmp painted by the bucket painter, from the SAME
             * frame — same scene, same camera, same animation phase, so a
             * pixel diff is the painter alone. Without it, frame_N.bmp is the
             * default painter. */
            int alt = getenv("TORIRS_PAINTER_ALT") != NULL;
            g_torirs_painter_force = alt ? 1 : 0;
            App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            snprintf(path, sizeof(path), "%s/frame_%05ld.bmp", series_dir, host->harness.frame_count);
            bmp_write_file(path, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            if( alt )
            {
                char path_b[600];
                g_torirs_painter_force = 2;
                App_Render(&host->app, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
                snprintf(
                    path_b, sizeof(path_b), "%s/frame_%05ld_bucket.bmp", series_dir, host->harness.frame_count);
                bmp_write_file(path_b, pixels, UITREE_LAYOUT_ROOT_W, UITREE_LAYOUT_ROOT_H);
            }
            g_torirs_painter_force = 0;
            ToriMem_Free(ToriMem_Process(), pixels);
            series_written++;
        }
    }

    if( host->harness.boot_stats && !host->harness.boot_reported && RS_ClientPhase_Ready(&host->app.phase) )
    {
        host->harness.boot_reported = 1;
        TORIRS_ERR(
            "boot: %llums  frames=%d steps=%ld capped=%d\n",
            (unsigned long long)(PlatformWindow_Ticks64() - host->harness.boot_start_ms), /* wall-clock: boot stats */
            BootPumpStats_BootFrames(&host->app.pump_stats),
            BootPumpStats_BootSteps(&host->app.pump_stats),
            BootPumpStats_BootFramesCapped(&host->app.pump_stats));
        ToriRS_BootTelemetry_Report(stderr, &host->app.frame_runner, &host->app.packet_runner);
    }
    /* The whole startup, once the world is in: the title's report above ends
     * before login, and the marks after it (login, world load) are what a
     * networked boot is mostly made of. */
    if( host->harness.boot_stats && !host->harness.world_reported && RS_ClientPhase_Ready(&host->app.phase) && WorldLoadState_Active(&host->app.world_load) )
    {
        host->harness.world_reported = 1;
        TORIRS_ERR("boot: world ready\n");
        ToriRS_BootTelemetry_Report(stderr, &host->app.frame_runner, &host->app.packet_runner);
    }
    if( host->harness.boot_stats && host->harness.frame_count == host->harness.max_frames - 1 )
        TORIRS_ERR(
            "post-boot: busy_frames=%d busy_steps=%ld (frames that used the "
            "whole budget with work still queued)\n",
            BootPumpStats_BusyFrames(&host->app.pump_stats),
            BootPumpStats_BusySteps(&host->app.pump_stats));

    if( host->harness.sim_openmain > 0 && !host->harness.sim_openmain_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        TORIRS_LOG("sim_openmain: opening main modal iface=%d\n", host->harness.sim_openmain);
        RS_UISlots_OpenMain(&host->app, host->harness.sim_openmain);
        host->harness.sim_openmain_done = 1;
    }

    if( host->harness.sim_openside > 0 && !host->harness.sim_openside_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        TORIRS_LOG("sim_openside: opening side panel iface=%d\n", host->harness.sim_openside);
        RS_UISlots_OpenSide(&host->app, host->harness.sim_openside);
        host->harness.sim_openside_done = 1;
    }

    if( host->harness.sim_openchat > 0 && !host->harness.sim_openchat_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        TORIRS_LOG("sim_openchat: opening chat dialog iface=%d\n", host->harness.sim_openchat);
        RS_UISlots_OpenChat(&host->app, host->harness.sim_openchat);
        host->harness.sim_openchat_done = 1;
    }

    if( host->harness.sim_settab && !host->harness.sim_settab_done && RS_ClientPhase_Ready(&host->app.phase) )
    {
        char* tab_sep = NULL;
        int tabno = (int)strtol(host->harness.sim_settab, &tab_sep, 0);
        int tab_iface = tab_sep && *tab_sep == ':' ? (int)strtol(tab_sep + 1, NULL, 0) : -1;
        TORIRS_LOG("sim_settab: tab=%d iface=%d\n", tabno, tab_iface);
        RS_UISlots_SetTab(&host->app, tabno, tab_iface);
        RS_UISlots_SetSideTab(&host->app, tabno);
        host->harness.sim_settab_done = 1;
    }

    if( host->harness.sim_setvarp && RS_ClientPhase_Ready(&host->app.phase) )
    {
        char const* cur = host->harness.sim_setvarp;
        while( *cur )
        {
            char* sep = NULL;
            long varp = strtol(cur, &sep, 0);
            long value = sep && *sep == ':' ? strtol(sep + 1, &sep, 0) : 0;
            VarPManager_SetVarpOptimistic(&host->app.varps, (int)varp, (int)value);
            while( sep && *sep && *sep != ',' )
                sep++;
            cur = sep && *sep == ',' ? sep + 1 : "";
        }
    }

    /* TORIRS_SIM_SETHIDE="com:0|1,...": replay IF_SETHIDE offline. The
     * chat dialogs ship both a narrow and a wide decoration layer and
     * the server picks one, so without this there is no way to see the
     * unhidden variant without a live session. */
    if( host->harness.sim_sethide && !host->harness.sim_sethide_done && RS_ClientPhase_Ready(&host->app.phase) && host->app.tree &&
        (host->harness.sim_openchat <= 0 || host->harness.sim_openchat_done) && (!host->harness.sim_settab || host->harness.sim_settab_done) )
    {
        char const* cur = host->harness.sim_sethide;
        while( *cur )
        {
            char* sep = NULL;
            long com = strtol(cur, &sep, 0);
            int hide = sep && *sep == ':' ? (int)strtol(sep + 1, &sep, 0) : 1;
            TORIRS_LOG("sim_sethide: com=%ld hide=%d\n", com, hide);
            App_IfHideSet(&host->app, (int)com, hide);
            while( sep && *sep && *sep != ',' )
                sep++;
            cur = sep && *sep == ',' ? sep + 1 : "";
        }
        App_RefreshAfterTreeMutation(&host->app);
        host->harness.sim_sethide_done = 1;
    }

    if( (host->harness.sim_song_id >= 0 || host->harness.sim_jingle_id >= 0) && RS_ClientPhase_Ready(&host->app.phase) &&
        !host->harness.sim_music_done )
    {
        if( host->harness.sim_song_id >= 0 )
        {
            TORIRS_LOG("sim_music: playing track %d\n", host->harness.sim_song_id);
            App_PlaySong(&host->app, host->harness.sim_song_id, true, 0, 0);
        }
        if( host->harness.sim_jingle_id >= 0 )
        {
            TORIRS_LOG("sim_music: playing jingle %d\n", host->harness.sim_jingle_id);
            App_PlayJingle(&host->app, host->harness.sim_jingle_id, 0);
        }
        host->harness.sim_music_done = 1;
    }

    /* TORIRS_SIM_SOUND=id[,loops[,every_ticks]]: queue a sound effect
     * once the client is up, and again every `every_ticks` ticks. The
     * only way to hear the audio path without a server, so it is the
     * check that "the sound plays" means a speaker and not a counter. */
    if( host->harness.sim_sound_id >= 0 && RS_ClientPhase_Ready(&host->app.phase) )
    {
        if( host->harness.sim_sound_next == 0 || (host->harness.sim_sound_every > 0 && host->harness.frame_count >= host->harness.sim_sound_next) )
        {
            TORIRS_LOG("sim_sound: queueing effect %d loops=%d\n", host->harness.sim_sound_id, host->harness.sim_sound_loops);
            App_PlaySound(&host->app, host->harness.sim_sound_id, host->harness.sim_sound_loops, 0);
            host->harness.sim_sound_next = host->harness.sim_sound_every > 0 ? host->harness.frame_count + host->harness.sim_sound_every : -1;
        }
    }
}

/* ---- the per-frame injectors ---------------------------------------------
 *
 * Each TORIRS_SIM_* lever that acts inside the frame loop is one function in
 * main_sim_input.c, main_sim_game.c or main_sim_window.c, keeping its own
 * schedule. This is the order they run in each frame -- before the drain,
 * so what they push lands in this frame's input edges -- and the variables
 * that turn each on. Nothing sets the environment while the client runs, so
 * MainSim_InjectBoot reads it once: an ordinary run steps an empty list.
 */
/*
 * TORIRS_MEM_DUMP_FRAMES="f1,f2,...": ToriMem's group tree and every large
 * group's allocation sites (ToriMem_DumpSites; run with TORIRS_MEM_SITES=1 to
 * name them) on stderr at each listed main-loop frame. What a memory budget
 * is spent on, at the moments a session's script says it peaks: a dump at exit
 * shows only what was left.
 */
static void
main_sim_mem_dump(struct MainHost* host)
{
    static char const* cursor = NULL;
    static int init = 0;

    assert(host);
    if( !init )
    {
        init = 1;
        cursor = getenv("TORIRS_MEM_DUMP_FRAMES");
    }
    while( cursor && *cursor )
    {
        char* end = NULL;
        long const at = strtol(cursor, &end, 0);
        if( end == cursor )
        {
            cursor = NULL;
            break;
        }
        if( host->harness.frame_count < at )
            break;
        fprintf(stderr, "torimem-dump: frame %ld\n", host->harness.frame_count);
        ToriMem_DumpTree(stderr);
        ToriMem_DumpSites(stderr, (intptr_t)256 * 1024);
        cursor = *end == ',' ? end + 1 : end;
    }
}

struct MainSimKnob
{
    /* Any of these set turns the knob on; NULL-terminated. */
    char const* env[8];
    void (*step)(struct MainHost* host);
};

static struct MainSimKnob const main_sim_knobs[] = {
    { { "TORIRS_SIM_PLUGIN_CONFIG" }, MainSim_PluginConfig },
    { { "TORIRS_SIM_PLUGIN_TOGGLE" }, MainSim_PluginToggle },
    { { "TORIRS_SIM_DRAG" }, MainSim_Drag },
    { { "TORIRS_SIM_WHEEL" }, MainSim_Wheel },
    { { "TORIRS_SIM_PINCH" }, MainSim_Pinch },
    { { "TORIRS_SIM_SCROLL" }, MainSim_Scroll },
    { { "TORIRS_SIM_HOOK" }, MainSim_Hook },
    { { "TORIRS_SIM_OPLOC" }, MainSim_OpLoc },
    { { "TORIRS_SIM_OPNPC", "TORIRS_SIM_OPNPC_EVERY" }, MainSim_OpNpc },
    { { "TORIRS_SIM_RUNSCRIPT", "TORIRS_SCREENSHOT_FRAME", "TORIRS_SCREENSHOT_DIR", "TORIRS_CS2_HARNESS_FRAME", "TORIRS_CS2_HARNESS_OUT", "TORIRS_SCREENSHOT", "TORIRS_CS2_HARNESS" }, MainSim_RunScript },
    { { "TORIRS_SIM_VARBIT" }, MainSim_Varbit },
    { { "TORIRS_SIM_TYPE" }, MainSim_Type },
    { { "TORIRS_SIM_HOTKEY" }, MainSim_Hotkey },
    { { "TORIRS_SIM_GESTURE" }, MainSim_Gesture },
    { { "TORIRS_SIM_CMD" }, MainSim_Cmd },
    { { "TORIRS_SIM_SAFE_AREA" }, MainSim_SafeArea },
    { { "TORIRS_SIM_SONG" }, MainSim_Song },
    { { "TORIRS_SIM_RENDERER" }, MainSim_Renderer },
    { { "TORIRS_SIM_KEYHOLD_FRAME", "TORIRS_SIM_KEYHOLD" }, MainSim_KeyHold },
    { { "TORIRS_SIM_CAMERA_YAW_FRAME", "TORIRS_SIM_CAMERA_YAW" }, MainSim_CameraYaw },
    { { "TORIRS_SIM_CLICK_AT" }, MainSim_ClickAt },
    { { "TORIRS_SIM_CLICK_NPC" }, MainSim_ClickNpc },
    { { "TORIRS_SIM_MENU_ROW" }, MainSim_MenuRow },
    { { "TORIRS_SIM_MOVE_AT" }, MainSim_MoveAt },
    { { "TORIRS_SIM_RESIZE" }, MainSim_Resize },
    { { "TORIRS_SIM_WINDOW" }, MainSim_Window },
    { { "TORIRS_MEM_DUMP_FRAMES" }, main_sim_mem_dump },
};

void
MainSim_InjectBoot(struct MainHost* host)
{
    assert(host);
    _Static_assert(
        sizeof(main_sim_knobs) / sizeof(main_sim_knobs[0]) <= MAIN_SIM_KNOBS_MAX, "MAIN_SIM_KNOBS_MAX");
    host->harness.inject_count = 0;
    for( size_t i = 0; i < sizeof(main_sim_knobs) / sizeof(main_sim_knobs[0]); i++ )
    {
        struct MainSimKnob const* knob = &main_sim_knobs[i];
        for( int e = 0; e < 8 && knob->env[e]; e++ )
        {
            if( getenv(knob->env[e]) )
            {
                host->harness.inject[host->harness.inject_count++] = knob->step;
                break;
            }
        }
    }
}

void
MainSim_Inject(struct MainHost* host)
{
    assert(host);
    for( int i = 0; i < host->harness.inject_count; i++ )
        host->harness.inject[i](host);
}
