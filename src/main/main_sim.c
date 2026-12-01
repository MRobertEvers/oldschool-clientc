#include "main/main_internal.h"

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
    host->harness.sim_ready_start_ms = PlatformWindow_Ticks64();
    host->harness.sim_next_frame_ms = 0;
    host->harness.frame_count = host->harness.sim_after_ready ? -1 : 0;
    {
        /* The logic pacer needs this too: a bounded run ticks once per
         * frame rather than on the wall clock, so `clientclock` lands on
         * the same cycle every run and an emit dump is reproducible. */
        extern long g_torirs_max_frames;
        /* A readiness-based native scenario uses the ordinary logic clock.
         * Only its synthetic actions and exit fence use scenario ticks. */
        g_torirs_max_frames = host->harness.sim_after_ready ? 0 : host->harness.max_frames;
    }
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
    host->harness.boot_stats = getenv("TORIRS_BOOT_STATS") ? 1 : 0;
    host->harness.boot_start_ms = PlatformWindow_Ticks64();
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
}

