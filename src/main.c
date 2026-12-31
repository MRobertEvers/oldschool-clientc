#include "main/main_internal.h"
#include "main/main_renderer_check.h"
#include "editor/editor_server_child.h"

/* Zero but for these. Set by main() itself, not by an initialiser: Android
 * runs main() again in the same process (activity recreation, the renderer
 * switch's restart), and the second run must not start from the first run's
 * leftovers. */
struct MainHost* main_host;

static void
main_host_defaults(struct MainHost* host)
{
    assert(host);
    memset(host, 0, sizeof(*host));
    GameClock_Init(&host->clock);
    host->cfg.cache_dir = NULL; /* resolved from cache_kind below */
    host->cfg.config_dir = CONFIG_DIR;
    host->cfg.script_dir = SCRIPT_DIR;
    host->cfg.viewer.interface_id = INTERFACE_ID_UNSET;
    host->cfg.cache_kind = APP_CACHE_DAT1;
    /* -1 = no manifest spawn; app_world_load_begin falls back to the client default. */
    host->cfg.spawn_x = -1;
    host->cfg.spawn_z = -1;
#if defined(TORIRS_PLATFORM_WEB)
    host->pacing.paced_mode = -1;
    host->pacing.paced_value = -1;
    host->pacing.prev_paced_mode = -1;
#endif
    host->harness.sim_sound_id = -1;
    host->harness.sim_song_id = -1;
    host->harness.sim_jingle_id = -1;
    host->harness.sim_sound_loops = 1;
    host->harness.sim_openmain = -1;
    host->harness.sim_openside = -1;
    host->harness.sim_openchat = -1;
    host->args.use_opengl3 = TORIRS_GPU_DEFAULT;
    host->args.use_d3d9 = TORIRS_D3D9_DEFAULT;
}

/* ---- memory growth, named ------------------------------------------------
 *
 * The two ways memory grows that a crash report has to name. ToriMem's big
 * blocks (the first from a site, and a site's second: churn) and trspk's
 * paged buffers passing another TRSPK_VBO_REPORT_PAGES. On the web each goes
 * into the page's black box, which adds the wasm stack of the call
 * (src/web/torirs_telemetry.js: big_block, cpu_storage); natively ToriMem
 * prints its own lines and a storage step prints under TORIRS_MEM_STATS.
 * Both are called inside an allocation: nothing here allocates.
 */
static void
main_json_text(
    char* out,
    size_t cap,
    char const* text)
{
    size_t n = 0;
    assert(out);
    assert(cap > 0);
    for( ; text && *text && n + 1 < cap; text++ )
        out[n++] = (*text == '"' || *text == '\\' || (unsigned char)*text < 0x20) ? '_' : *text;
    out[n] = '\0';
}

static void
main_big_block_seen(
    char const* group,
    size_t bytes,
    char const* site,
    int churn)
{
    char g[160];
    char where[200];

    /* ToriMem's own line, said by the client's telemetry (source `mem`). */
    if( !TORI_TELEM_ON(MEM) )
        return;
    TORI_TELEM_LINE(MEM, churn ? TORIMEM_BIG_BLOCK_CHURN_LINE : TORIMEM_BIG_BLOCK_LINE, (unsigned long)bytes, group,
        site);
    main_json_text(g, sizeof(g), group);
    main_json_text(where, sizeof(where), site);
    TORI_TELEM_EVENT(
        MEM,
        "big_block",
        "{\"group\":\"%s\",\"bytes\":%llu,\"site\":\"%s\",\"churn\":%d}",
        g,
        (unsigned long long)bytes,
        where,
        churn);
}

static void
main_storage_grew(
    char const* label,
    enum TRSPK_VertexFormat format,
    uint32_t pages,
    size_t bytes)
{
    if( !TORI_TELEM_ON(MEM) )
        return;
    /* TORIRS_MEM_STATS (the mem source's level) says it on stderr too. */
    if( ToriTelemetry_Level(TORI_TELEM_SRC_MEM) > 0 )
        TORI_TELEM_LINE(
            MEM,
            "trspk: %s holds %u pages, %.1f MB\n",
            label,
            pages,
            (double)bytes / (1024.0 * 1024.0));
    TORI_TELEM_EVENT(
        MEM,
        "cpu_storage",
        "{\"label\":\"%s\",\"format\":%d,\"pages\":%u,\"bytes\":%llu}",
        label,
        (int)format,
        pages,
        (unsigned long long)bytes);
}

#if defined(_WIN32)
/* TORIRS_STDERR_UNBUFFERED on Windows (see the setvbuf in main): the buffered
 * diagnostics leave before the default action of an abort or a crash runs. */
static void
main_stderr_flush_on_signal(int sig)
{
    fflush(stderr);
    /* Back to the default and return: abort() goes on to end the process, and
     * a faulting instruction faults again with no handler, as it would have. */
    signal(sig, SIG_DFL);
}
#endif

static int
main_run(
    struct MainHost* host,
    int argc,
    char** argv)
{
    int preview_width = 0;
    int preview_height = 0;
    int rc;

    main_host_defaults(host);
    /* Process state the interface layout keeps: a second run starts with no
     * keyboard over it. */
    UITree_LayoutSetSafeBottomInset(0);
    UITree_LayoutSetPanY(0);

#ifdef SIGPIPE
    /* A peer that is gone fails the write (EPIPE), which every writer reads:
     * the game socket (sockstream.c), an agent's pipe (torirs_server_botrun.c).
     * By default the signal ends the client instead. Children start with the
     * default again (launch_sessions.c, botrun_spawn). */
    signal(SIGPIPE, SIG_IGN);
#endif

    /*
     * Buffer the diagnostic stream, and flush it once per frame (see
     * MainFrame_Step).
     *
     * stderr is unbuffered by definition, and on Windows one write costs about
     * 6 ms whether it goes to a console or to a redirected file — the cost is
     * per write, not per byte. That is not a logging annoyance, it is the
     * single largest source of frame stutter this client has: the embedded
     * server runs on this thread, and one first-time content complaint per
     * varp turned a swing that touches thirty of them into a 117 ms tick. Each
     * of those reports is worth printing exactly once; none is worth a dropped
     * frame.
     *
     * Buffering turns nine writes in a tick into one, and the flush is parked
     * after the frame's work timer closes, so on a capped run it is paid out of
     * the pacing slack rather than the 20 ms budget. The exposure is the same
     * one every buffered log has — a hard crash can lose up to a frame of
     * output — which is why the flush is per frame rather than per exit.
     * TORIRS_STDERR_UNBUFFERED=1 restores the old behaviour when debugging a
     * crash is worth more than the frame time.
     *
     * Except on Windows, where an unbuffered stream is one write PER BYTE:
     * MinGW's printf (the ANSI stdio this tree is compiled with) hands an
     * unbuffered stream its output a character at a time. Measured on Windows
     * 11 with the queue-contract trace on (about 240 lines a second): 144,000
     * one-byte writes a second, 31% of a core in the kernel, against 4% with
     * the buffer. There the flag keeps the buffer and the per-frame flush and
     * adds a flush on abort and on a crash, which is what it is for: the last
     * words before a failure reach the log.
     */
    {
        char const* raw = getenv("TORIRS_STDERR_UNBUFFERED");
        int const unbuffered = raw && raw[0] && raw[0] != '0';

#if defined(_WIN32)
        setvbuf(stderr, NULL, _IOFBF, 65536);
        if( unbuffered )
        {
            signal(SIGABRT, main_stderr_flush_on_signal);
            signal(SIGSEGV, main_stderr_flush_on_signal);
        }
#else
        if( !unbuffered )
            setvbuf(stderr, NULL, _IOFBF, 65536);
#endif
    }

    /* The telemetry module's switches, read once (src/telemetry/telemetry.h):
     * the master, every source's bit and the old per-mechanism variables
     * that alias them. Its clock is the frame loop's. */
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(PlatformWindow_TicksUs);

    /* Before anything allocates: the arena mode and site tracking fix every
     * block's layout (src/mem/torirs_mem.h). */
    ToriMem_Init();
    /* TORIRS_MEM_STATS's exit dump is the telemetry's mem source at a level
     * (its alias), off with the master. */
    ToriMem_SetStatsDump(ToriTelemetry_Level(TORI_TELEM_SRC_MEM) > 0);
    /* Every library this client links allocates from its own lib:* group.
     * rscache and toridraw trade memory with the host and with each other:
     * host code that frees their output names their group, and decoded
     * arrays the cache keeps are adopted into ASSET where they are taken
     * (src/mem/torirs_mem_libs.h). Install all of them or none. */
    ToriMem_InstallAll();
    ToriMem_SetBigBlockHook(main_big_block_seen);
    TRSPK_SetStorageHook(main_storage_grew);

    ToriRS_ExecutorConfig_Init(&host->executor_cfg);

    if( (rc = MainArgs_Parse(host, argc, argv)) != MAIN_CONTINUE )
        return rc;
    /* File > Open revconfig starts this editor again with these arguments
     * (editor/editor_server_child.h). */
    EditorServerChild_SetArgv(argc, argv);

    if( (rc = MainConfig_Settle(host, &preview_width, &preview_height)) != MAIN_CONTINUE )
        return rc;

    MainSim_BootClock(host);

    if( (rc = MainBoot_App(host, preview_width, preview_height)) != MAIN_CONTINUE )
        return rc;

    MainMonitor_Install(host);

    if( (rc = MainProbe_Boot(host)) != MAIN_CONTINUE )
        return rc;

    if( (rc = MainBoot_Window(host)) != MAIN_CONTINUE )
        return rc;

    MainBoot_Audio(host);

    MainSim_BootAudio(host);

    if( (rc = MainSim_BootCmdReplay(host)) != MAIN_CONTINUE )
        return rc;

    host->input = LibToriRS_Input_Init(&host->input_storage, PlatformWindow_Ticks64()); /* wall-clock: the input's origin */

    MainSim_BootSeedChat(host);

    MainRenderer_PresentFrame(host);

    /* --agent-port / TORIRS_AGENT_PORT: the control server an agent drives
     * the client through (docs/AGENT_API.md). Here, with the App and the
     * window made and the loop about to start, so a client that connects
     * the moment the port is announced finds both. NULL when nobody asked,
     * or when it could not listen (it says why). Its verbs drive the
     * developer chrome, so a revision with none ([memory] debug=0) has no
     * control server either. */
    if( host->app.dev_overlay )
        host->agent_server = AgentServer_Start(host->agent_port_text, host->agent_port_file);
    else if( host->agent_port_text || host->agent_port_file )
        TORIRS_ERR("agent: not started: this revision states [memory] debug=0 (no developer chrome)\n");

    MainSim_BootLoopCaps(host);

    MainPacing_Init(host);

    MainBoot_Net(host);
    MainBoot_Worker(host);
    MainBoot_ScriptSeed(host);

    MainSim_BootScenario(host);

#if defined(__EMSCRIPTEN__)
    /* Hand the loop to requestAnimationFrame and never return: the browser
     * drives MainFrame_Step from here on, and the stack below this point
     * is unwound (which is why main_host is a heap block, not a local).
     * Shutdown happens in MainWeb_Tick when the step says stop. */
#if defined(TORIRS_PLATFORM_WEB)
    /* Before the unwind, not after: there is no "after". */
    web_announce_ready();
#endif
    web_pump_armed = 1;
#if defined(TORIRS_PLATFORM_WEB)
    emscripten_set_visibilitychange_callback(NULL, EM_FALSE, MainWeb_VisibilityChanged);
#endif
    emscripten_set_main_loop_arg(MainWeb_Tick, host, 0, 1);
    return 0;
#else
    while( MainFrame_Step(host) )
    {
    }
    MainTeardown_FrameLoop(host);
#endif

    MainTeardown_Shutdown(host, &host->app);
    /*
     * The last flush. stderr is fully buffered (see the setvbuf above) and the
     * per-frame flush lives inside the loop, so everything the shutdown path
     * writes -- the audio ledger, the leak counts -- sits in
     * the buffer when main returns. On a host that exits, the C runtime flushes
     * it. Android does not exit: the frame thread returns into JNI and the
     * process goes on living, and the whole teardown report was being dropped
     * on the one lane where it is the only way to see it.
     */
    fflush(stderr);
    /* t.finish(code) wins over the ordinary sim_ready_failed verdict: a quest
     * script that called it decided the process's exit code itself, code 0
     * included. */
    return host->quest.quest_exit_pending ? host->quest.quest_exit_code
                                          : (host->harness.sim_ready_failed ? 1 : 0);
}

int
main(
    int argc,
    char** argv)
{
    int rc;

#if !defined(TORIRS_PLATFORM_WEB)
    /* No window, no manifest and no client: ./launch perfcheck. */
    if( MainRendererCheck_Asked(argc, argv) )
        return MainRendererCheck_Command();
#endif

    /* The process's root object, made before ToriMem exists (ToriMem_Init
     * runs inside main_run) and read after ToriMem_Shutdown has ended every
     * group (the exit code), so it is not one of ToriMem's blocks. Made per
     * run: Android runs main() again in the same process. */
    assert(!main_host);
    /* torimem-bare: the process root; it outlives ToriMem at both ends */
    main_host = calloc(1, sizeof(*main_host));
    assert(main_host);
    rc = main_run(main_host, argc, argv);
    /* On the web main_run hands the loop to the browser and never returns
     * here while the client runs; every return that does reach here has
     * finished with the host. */
    /* torimem-bare: the process root, made above */
    free(main_host);
    main_host = NULL;
    return rc;
}
