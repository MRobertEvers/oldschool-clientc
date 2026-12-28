#ifndef TORIRS_MAIN_INTERNAL_H
#define TORIRS_MAIN_INTERNAL_H

/* The client process's private header: what src/main.c and the files in src/main/
 * share. Nothing outside those files includes it. */

#include "app.h"
#include "clock/game_clock.h"
#include "engine/asset_requests.h"
#include "agent/agent_server.h"
#include "boot_telemetry.h"
#include "bootmanifest/bootmanifest.h"
#include "cmd/cmdbus.h"
#include "engine/uitree_scene_bridge.h"
#include "engine/world_builder/world_builder.h"
#include "editor/editor_layout.h"
#include "editor/editor_ui.h"
#include "editor/editor_view.h"
#include "executor_config.h"
#include "game/content_test.h"
#include "game/cs2_harness.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_dispatch.h"
#include "game/rs_prefs.h"
#include "game/rs_ui_slots.h"
#include "input/torirs_gesture.h"
#include "input/torirs_input.h"
#include "input/torirs_keymap.h"
#include "log/torirs_log.h"
#include "net/net.h"
#include "net/net_out.h"
#include "perf/client_monitor.h"
#include "perf/frame_stats.h"
#include "perf/long_frame.h"
#include "torirs_env.h"

#include <inttypes.h>
#include "platform/net_transport.h"
#include "net/rsprox_recording.h"
#include "replay/replay_digest.h"
#include "replay/replay_checkpoint_check.h"
#include "replay/replay_checkpoint_play.h"
#include "replay/replay_npc_types.h"
#include "replay/replay_scrub.h"
#include "replay/replay_viewer.h"
#include "platform/platform_audio.h"
#include "platform/platform_window.h"
#include "platform/surface_plan.h"
#if !defined(TORIRS_PLATFORM_WEB)
#include "platform/platform_x_io_js5.h"
#include "platform/platform_x_io_js5_cache.h"
#endif
/* macOS's folder chooser lives in Objective-C (platform_macos_dialogs.m);
 * every target that links this file links PLATFORM_OBJC_SRCS too. */
#if defined(__APPLE__) && !defined(TORIRS_PLATFORM_WEB) && !defined(__EMSCRIPTEN__) && \
    !defined(TORIRS_PLATFORM_IOS)
#define MAIN_MACOS_DIALOGS 1
#include "platform/platform_macos_dialogs.h"
#include "platform/platform_x_io.h"
#else
#define MAIN_MACOS_DIALOGS 0
#endif
#if defined(TORIRS_HAVE_GL3)
/* The desktop GPU renderer, GL 3.2 core. Selected by --opengl3. */
#include "platform/platform_sdl2_renderer_gl3.h"
#else
/* Software-only builds (e.g. the Win32/GDI backend) never include the GL header,
 * so struct ToriPlatformSDL2_Renderer_GL3 needs a file-scope forward declaration --
 * otherwise a prototype that names it declares a distinct incomplete type of
 * its own, and struct MainRenderer's `gl3` would not match it. */
struct ToriPlatformSDL2_Renderer_GL3;
#endif
#if defined(TORIRS_HAVE_D3D9)
#include "platform/platform_win32_renderer_d3d9.h"
#else
struct ToriPlatformWin32_Renderer_D3D9;
#endif
/*
 * The four GPU renderers of the ES family, two per lane, over two shared
 * cores:
 *
 *   shared core                 Android lane      browser lane
 *   3rd/trspk/es2/              --gles2           --webgl1
 *   3rd/trspk/es3/              --gles3           --webgl2
 *
 * A core is not a renderer: it is a TOOLKIT of GL calls with no test in it
 * for which world path is running. Each lane forks it into its own
 * translation units and builds TWO renderers on top -- a painter one and a
 * depth one -- which is why the flags come in pairs and why this file, not
 * a mode field, is what selects between them. @see MainRenderer_ActiveIsDepth.
 * Exactly two of the four families are built for any one lane, which is why
 * every block below is behind its own TORIRS_HAVE_*.
 */
#if defined(TORIRS_HAVE_GLES2)
/* Android's OpenGL ES 2.0 renderer (--gles2 / --gles2-zbuffer). */
#include "platform/platform_androidarmv7_renderer_opengles2.h"
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
#include "platform/platform_androidarmv7_renderer_opengles2_dualcore.h"
#endif
#else
struct ToriPlatformAndroid_Renderer_GLES2;
#endif
#if defined(TORIRS_HAVE_WEBGL2)
/* The browser's OpenGL ES 3.0 renderer, on a WebGL2 context
 * (--webgl2 / --webgl2-zbuffer). Runs the shared ES3 core, which Android
 * runs as --gles3. */
#include "platform/platform_web_renderer_webgl2.h"
#else
struct ToriPlatformWeb_Renderer_WebGL2;
#endif
#if defined(TORIRS_HAVE_WEBGL1)
/* The browser's OpenGL ES 2.0 renderer, on a WebGL1 context
 * (--webgl1 / --webgl1-zbuffer). Runs the shared ES2 core. */
#include "platform/platform_web_renderer_webgl1.h"
#else
struct ToriPlatformWeb_Renderer_WebGL1;
#endif
#if defined(TORIRS_HAVE_GLES3)
/* Android's OpenGL ES 3.0 renderer (--gles3 / --gles3-zbuffer).
 * Runs the same ES3 core the browser runs as WebGL2. */
#include "platform/platform_androidarmv7_renderer_opengles3.h"
#if defined(TORIRS_HAVE_GLES3_DUALCORE)
#include "platform/platform_androidarmv7_renderer_opengles3_dualcore.h"
#endif
#else
struct ToriPlatformAndroid_Renderer_GLES3;
#endif
/* GL/WebGL remains opt-in. The XP lane instead defaults to classic fixed-
 * function D3D9; --soft3d explicitly selects its GDI fallback. */
#define TORIRS_GPU_DEFAULT 0
#if defined(TORIRS_HAVE_D3D9)
#define TORIRS_D3D9_DEFAULT 1
#else
#define TORIRS_D3D9_DEFAULT 0
#endif
#include "pacer.h"
#include "telemetry/telemetry.h"
#include "render/torirs_frame.h"
#include "render/torirs_renderer_kind.h"
#include "toridraw_eip_sample.h"
#include "graphics/pixel_format.h"
#include "toridraw_frame_ab.h"
#include "toridraw_math.h"
#include "toridraw_model.h"
#include "ui/torirs_chrome_exec.h"
#include "ui/torirs_chrome_inkwell.h"
#include "ui/torirs_chrome_scale_q.h"
#include "ui/uitree_hover.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_snapshot.h"

#include <assert.h>
#include <bmp.h>
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "3rd/trspk/core/trspk_vbo.h"
#include "platform/platform_web_telemetry.h"
#include <rscache.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#if defined(TORIRS_PLATFORM_WEB)
#include "platform/platform_web_io.h"
#endif
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
#include <malloc.h>

#endif

/* Repo-relative defaults (run from the repo root); pass an explicit cache dir
 * as argv[1] from anywhere else. The default boot is the 254-era dat1 cache
 * driven by the rs245_2lc RevConfig; --dat2 switches to the js5 cache, where
 * an interface id is opened directly instead. */
#define DAT1_CACHE_DIR "cache254"
#define DAT2_CACHE_DIR "cache.jan2026"

#define DEFAULT_REVCONFIG_UI "revconfig/rs245_2lc/client_revconfig_rs245_2lc_ui.ini"
#define DEFAULT_REVCONFIG_CACHE "revconfig/rs245_2lc/client_revconfig_rs245_2lc.ini"
#define CONFIG_DIR "config"
#define SCRIPT_DIR "script"

/*
 * "Nothing has said which interface to open yet."
 *
 * The boot group used to be the literal 84, which is the Lost City gameframe
 * and nothing else's — every other cache opening it got whatever that id
 * happens to be there. It now comes from the resolved profile's `[iface:boot]`,
 * below, and this sentinel is only how the CLI parse records that neither a
 * positional argument nor a manifest overrode it.
 */
#define INTERFACE_ID_UNSET 0

/* Headless sim frames must render like the real loop does: the world pickset
 * and hover tile refresh inside App_Render, so every RunOnce that reports a
 * redraw is followed by a render into a scratch canvas. */
/* The headless harness: the SIM lane's canvas, the TORIRS_SIM_* knobs, the
 * TORIRS_MAX_FRAMES frame count and the TORIRS_BOOT_STATS report. */
struct MainHost;

/* How many per-frame TORIRS_SIM_* injectors there are (main/main_sim.c). */
#define MAIN_SIM_KNOBS_MAX 32

struct MainHarness
{
    /* The per-frame injectors this run turned on, in their order
     * (MainSim_InjectBoot). */
    void (*inject[MAIN_SIM_KNOBS_MAX])(struct MainHost* host);
    int inject_count;
    /* The SIM lane's canvas, kept across frames and released by MainTeardown_Shutdown. */
    int* sim_pixels;
    size_t sim_pixel_count;
    int sim_sound_id;
    int sim_song_id;
    int sim_jingle_id;
    int sim_music_done;
    int sim_sound_loops;
    int sim_sound_every;
    long sim_sound_next;
    long max_frames;
    long frame_count;
    int sim_after_ready;
    int sim_ready;
    int sim_ready_failed;
    uint64_t sim_ready_start_ms;
    uint64_t sim_next_frame_ms;
    int sim_openmain;
    int sim_openmain_done;
    int sim_openside;
    int sim_openside_done;
    int sim_openchat;
    int sim_openchat_done;
    int boot_stats;
    uint64_t boot_start_ms;
    int boot_reported;
    int world_reported;
    char const* sim_sethide;
    int sim_sethide_done;
    char const* sim_setvarp;
    char const* sim_settab;
    int sim_settab_done;
};
/** Interactive present: Soft3D writes pixels then blits; GPU backends drain the
 * same retained frame and present it. Headless/BMP paths keep using App_Render.
 *
 * `world_depth` is the renderer SELECTION for the families whose painter and
 * depth passes are two whole renderers rather than two modes of one: this is
 * the one place that knows which was brought up, and calling the right entry
 * point here is what keeps the test out of the renderers themselves.
 * @see MainRenderer_ActiveIsDepth. */
/* The current frame's start, for GL3's TORIRS_REBUILD_TIMING line. */
/* The frame's pacing and the bench knobs (--uncapped, --unlocked, --pacer,
 * TORIRS_PACE_SPIN) with the frame-start timestamps. */
struct MainPacing
{
#if defined(TORIRS_HAVE_GL3) || defined(TORIRS_HAVE_WEBGL2) || defined(TORIRS_HAVE_GLES3) || \
    defined(TORIRS_HAVE_WEBGL1) || defined(TORIRS_HAVE_GLES2) || defined(TORIRS_HAVE_D3D9)
    uint64_t s_timing_frame_start_us;
#endif
    int uncapped;
    /* --unlocked: the unlocked clock (GAME_CLOCK_LOCK_UNLOCKED), resolved with
     * TORIRS_UNLOCKED and `[net:boot] clock=` where the transport is chosen. */
    int unlocked_opt;
    /* TORIRS_PACE_SPIN=1: burn the pacing wait instead of sleeping it. Profiling
     * aid for isolating wake-up cost from render cost; see docs/archive/2026-08/PERF_HARNESS.md. */
    int pace_spin;
    /* How the frame is paced (--pacer / TORIRS_PACER, below). */
    struct ToriRS_Pacer frame_pacer;
    char const* pacer_name_opt;
#if defined(TORIRS_PLATFORM_WEB)
    /* Frame start of the previous loop iteration: a frame's period, which
     * feeds display_period below. */
    uint64_t prev_frame_start_us;
    /* The (mode, value) pair currently installed via
     * emscripten_set_main_loop_timing; -1 until the first install. File scope
     * so the period measure can tell raf frames from timer frames -- there is
     * exactly one frame loop per process. */
    int paced_mode;
    int paced_value;
    /* The mode that scheduled the PREVIOUS callback. paced_mode is the one
     * that scheduled this callback until the end of the frame installs the
     * next (MainPacing_WebPaceNextFrame). A period is a vsync measure only when both
     * of its ends were raf callbacks: the first raf callback after a
     * timer-paced frame comes at the first vsync after an arbitrary start. */
    int prev_paced_mode;
    /* The refresh this frame is for, and the one the frame before was: what
     * the animation frame says of itself (0: none, a timer's frame). A frame
     * that starts late is still due at the refresh after its own. */
    uint64_t refresh_us;
    uint64_t prev_refresh_us;
    /* The display's period, from raf-paced periods (pacer.h): how long the
     * frame's ledger takes a frame to be. */
    struct ToriRS_DisplayPeriod display_period;
#endif
};
/* Which OSRS z-buffer renderer draws (MainRenderer_ActiveOsrs). */
enum MainOsrsRenderer
{
    MAIN_OSRS_NONE = 0,
    MAIN_OS235SAILING,
    MAIN_OS241TFA,
};

/* t.finish(code): set the frame max_frames checks stops the loop under.
 * quest_exit_pending distinguishes "never finished" from "finished with exit
 * code 0", since 0 is a legitimate verdict. */
struct MainQuestVerdict
{
    int quest_exit_pending;
    int quest_exit_code;
};
/*
 * The map editor's VIEWER flags (docs/MAPED_DESIGN.html #windows,
 * editor/editor_view.h): `--editor-view` boots this process as a view of
 * another window's editor session, `--maped <url>` names the ToriRSMapEd it
 * joins, `--maped-group <id>` the Client, `--camera <pose>` where it looks.
 * The launch service's `view` verb starts exactly this command line.
 */
/*
 * The map editor's launch facts that only this file reads: what the viewer
 * flags said, the --maped host the configuration points into, and the saved
 * window box. The editor's configuration proper is cfg.map_editor
 * (editor/map_editor_config.h).
 */
struct MainEditorLaunch
{
    /** --camera's pose text; NULL = not given. */
    char const* view_camera_text;
    /** --editor-view or --editor-panel was given. */
    int view_flag;
    /** `--maped`'s host, out of the URL; cfg.map_editor.server_host points here. */
    char maped_host[128];
    /** --window on the command line: the editor's saved window box must not
     *  override it. Set while the arguments are read. */
    int window_from_cli;
    /** The map editor's saved window position (MainEditorLaunch_LayoutWindow),
     *  applied once the OS window exists. */
    int window_placed;
    int window_x;
    int window_y;
};
/*
 * THE LAUNCH SERVICE of this client's embedded IO server (raid seam37;
 * src/platform/launch_sessions.h, docs/minigames/raid_loop/
 * SEAM_TRIAGE_2026-10-06j.md). The embedded flow stays ONE process with both
 * servers in it (owner, 2026-10-06): a leader that runs a multi-account flow
 * asks its own IO layer to start the other clients, and this process is the
 * spawner. Members are this binary (argv[0] resolved absolute) with this
 * manifest, WITHOUT the embedded options (launch_sessions.c strips them).
 *
 *   - `launch/<verb>` items on the plugin channel are answered here
 *     (platform_x_io.c answer_launch_item -> main_launch_answer);
 *   - a member's MAIL on the party link is answered here too
 *     (torirs_server_embed.c -> main_launch_mail);
 *   - once a second the frame loop heartbeats every session this process
 *     opened (its frames running IS the leader being here; a barrier that
 *     held them for seconds must not read as a hung leader) and runs the
 *     reaper (MainLaunch_Tick);
 *   - the process's exit kills every member (atexit -> LaunchSessions_Free;
 *     SDL turns SIGTERM/SIGINT into a quit, which returns through main).
 *     A SIGKILLed leader runs nothing: its members' TORIRS_LAUNCH_LEADER_PID
 *     watchdog and the party link's drop end them.
 *
 * Desktop only. Web, Android and iOS link no spawning code and create no
 * table: their launch items answer `unsupported:` (platform_x_io.c with no
 * service set, or an executor that does not serve them).
 */
#if !defined(TORIRS_PLATFORM_WEB) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) &&   \
    !defined(TORIRS_PLATFORM_ANDROID) && !defined(TORIRS_PLATFORM_IOS)
#define MAIN_LAUNCH_SERVICE 1
#include "platform/launch_sessions.h"
#if defined(TORIRS_EMBED_SERVER)
#include "torirsserver/torirs_server_embed.h"
#endif
/* platform_x_io.c: the prototype belongs in platform_x_io.h, outside raid
 * seam37's files. */
void PlatformX_IO_SetLaunchAnswer(
    char* (*answer)(void* context, char const* verb, char const* body, int body_size,
                    int* out_size),
    void* context);
#else
#define MAIN_LAUNCH_SERVICE 0
#endif

struct MainArgState
{
    int write_bmp;
    int use_opengl3;
    int use_d3d9;
    int d3d9_zbuffer;
    /* Depth-buffered world pass for the GL backends — the peer of
     * --d3d9-zbuffer. Selected by --opengl3-zbuffer / --webgl1-zbuffer; 2 is
     * Sailing OSRS (--opengl3-os235sailing), 3 Post-TFA OSRS
     * (--opengl3-os241tfa). */
    int gl3_zbuffer;
    /* The Android lane's own GLES2 renderer, and its depth-buffered pass. */
    int use_gles2;
    int gles2_zbuffer;
    /* The GLES2 renderer driven through the dual-core lane
     * (--gles2-dualcore / --gles2-dualcore-zbuffer). */
    int gles2_dualcore;
    /* The GLES3 painter driven through the dual-core lane (--gles3-dualcore). */
    int gles3_dualcore;
    /* The browser's WebGL2 renderer, and its depth-buffered pass
     * (--webgl2 / --webgl2-zbuffer; 2 is Sailing OSRS, --webgl2-os235sailing;
     * 3 Post-TFA OSRS, --webgl2-os241tfa). */
    int use_webgl2;
    int webgl2_zbuffer;
    /* The browser's WebGL1 renderer (--webgl1 / --webgl1-zbuffer): the same
     * ES2 core Android runs as --gles2, on a WebGL1 context. */
    int use_webgl1;
    int webgl1_zbuffer;
    /* Android's OpenGL ES 3 renderer (--gles3 / --gles3-zbuffer): the same
     * ES3 core the browser runs as --webgl2, on EGL. 2 is Sailing OSRS
     * (--gles3-os235sailing), 3 Post-TFA OSRS (--gles3-os241tfa). */
    int use_gles3;
    int gles3_zbuffer;
    /* Soft3D on a frame-wide z-buffer (--soft3d-zbuffer) rather than the
     * painter (--soft3d). Every lane has it: it needs no GPU. */
    int soft3d_zbuffer;
    /* Soft3D through the rev-241 client's own depth buffer (--soft3d-rszbuffer).
     * XRGB8888 lanes only. */
    int soft3d_rszbuffer;
    /* A renderer flag was given, by the command line or the manifest. The
     * launch then starts with that renderer whatever Client Settings saved. */
    int renderer_flag;
};

#define MAIN_LOOP_TRACE_FRAMES 250

/* The frame loop's summary line (main/main_trace.c). */
struct MainLoopTrace
{
    int frames;
    int committed;
    int waits[3];
    int naps;
    int nap_pumps_moved;
    int slack_calls;
    uint64_t slack_us;
    /* When the first summarised frame ran, for the line's elapsed time. */
    uint64_t start_us;
    /* The logic cycle before the window's first App_RunOnce: the line says
     * how many cycles its frames ran (TORIRS_LOGIC_CYCLES_PER_FRAME). */
    uint64_t cycle_start;
};

/* The renderer that draws, and every back end this lane built
 * (main/main_renderer.c). */
struct MainRenderer
{
    /* NULL unless the desktop-GL renderer was built AND --opengl3 was passed. */
    struct ToriPlatformSDL2_Renderer_GL3* gl3;
    /* NULL unless the Win32 fixed-function D3D9 renderer was selected. */
    struct ToriPlatformWin32_Renderer_D3D9* d3d9;
    /* NULL unless the Android GLES2 renderer was built AND --gles2 was passed. */
    struct ToriPlatformAndroid_Renderer_GLES2* gles2;
    /* NULL unless the WebGL2 renderer was built AND --webgl2 was passed. */
    struct ToriPlatformWeb_Renderer_WebGL2* webgl2;
    /* NULL unless the WebGL1 renderer was built AND --webgl1 was passed. */
    struct ToriPlatformWeb_Renderer_WebGL1* webgl1;
    /* NULL unless the GLES3 renderer was built AND --gles3 was passed. */
    struct ToriPlatformAndroid_Renderer_GLES3* gles3;
    /* NULL unless --gles2-dualcore was passed: the ES2 core behind `gles2`,
     * driven through the dual-core lane (which wraps it and does not own it).
     * Android-only -- it is the second Krait core, which no browser has.
     * Declared with the includes, above the frame functions that read it. */
    struct ToriPlatformAndroid_Renderer_GLES2_DualCore* gles2_dualcore_lane;
    /* The same for the GLES3 painter (--gles3-dualcore, or kind 11 with the
     * saved Dual-core setting on): wraps `gles3`, does not own it. */
    struct ToriPlatformAndroid_Renderer_GLES3_DualCore* gles3_dualcore_lane;
    /* --- the renderer, and switching it live ---------------------------------
     *
     * Exactly one of the handles above is live, or none for Soft3D, and which one
     * is `renderer_active`. The launch's flags choose the first; after that
     * Client Settings may choose another (device option RS_CS2_DEVICEOPTION_RENDERER),
     * and MainRenderer_FollowRequest() swaps it between two frames: the old
     * renderer is freed, the window is moved to the new way of presenting, and
     * the new renderer is started and handed the scene's resources again. None of
     * that touches the App, the network or the plugins -- the loop simply draws
     * the next frame with a different renderer.
     */
    enum ToriRS_RendererKind active;
    /* The meaning of RS_CS2_RENDERER_LAUNCH_DEFAULT: the flag's renderer, else
     * the lane's default (render/renderer_launch.h) -- not a saved pick, which
     * may be what started instead. Moved down the fallback chain when it was
     * started and would not. */
    enum ToriRS_RendererKind launch;
    /* The option value whose start failed, or 0. Not retried until the pick
     * moves, or every frame would tear the renderer down and fail again. */
    int refused;
    /* --gles2-dualcore: the dual-core lane wraps GLES2 whenever it starts,
     * whatever the saved Dual-core setting (RS_CS2_DEVICEOPTION_DUAL_CORE)
     * says; without the flag that setting decides, frame by frame. */
    bool gles2_dualcore;
    /* --gles3-dualcore: the same for the GLES3 painter. */
    bool gles3_dualcore;
    /* A renderer flag was given: the saved pick does not decide this launch. */
    bool launch_flagged;
    /* This launch started the saved pick (or its fallback): until the player
     * picks this session, a Default read from a store not yet loaded is not
     * a request (MainRenderer_FollowRequest). */
    bool started_saved_pick;
    /* The window was asked to start the client over for a renderer it cannot
     * present live (PlatformWindow_PresentOnRestart); asked once. */
    bool restart_asked;
    /* What each frame does with no surface, and the re-bake owed when it returns
     * (platform/surface_plan.h). */
    struct ToriRS_SurfacePlan surface_plan;
};

/*
 * The client process: everything main() builds and the frame loop reads.
 *
 * There is one, main_host (main.c): allocated by main() before anything
 * else, not held in static storage -- 2.6 MB of .bss that every process image
 * carried, whatever it ran. It is a heap block rather than main()'s local
 * because the browser unwinds main()'s stack and then calls the loop back a
 * frame at a time (emscripten_set_main_loop_arg); everything else is handed a
 * pointer to it. Only the entry points the platform calls with no context --
 * main, the JS exports, signal and IO callbacks -- name main_host itself.
 */
struct MainHost
{
    struct App app;
    struct AppConfig cfg;
    /* THE game clock (clock/game_clock.h, docs/archive/2026-12/GAME_CLOCK.md): configured at
     * boot (MainSim_BootClock), begun once a frame (frame_input), handed to
     * the App through cfg.game_clock. */
    struct GameClock clock;
    struct ToriRS_ExecutorConfig executor_cfg;
    struct PlatformWindow* platform;
    struct LibToriRS_Input input_storage;
    struct LibToriRS_Input* input;
    /* The ring is 128KB and there is exactly one bus per process. */
    struct ToriRS_CmdBus bus;
    /* The OUTBOUND bus: what the App asks of the platform (TORIRS_CMD_PLATFORM_*),
     * drained into PlatformWindow_* calls every frame. Its own ring, so the
     * inbound one stays the replay record. */
    struct ToriRS_CmdBus platform_bus;
    FILE* cmd_replay;
    struct NetTransport* sock;
    struct PlatformAudio* audio;
    struct ToriRS_AudioCommand audio_commands[TORIRS_AUDIO_QUEUE_MAX];
    /*
     * --replay FILE (or TORIRS_RSPROX_REPLAY): an RSProx recording this client
     * plays as its server (platform/net_transport_replay.c), with its --replay-at
     * seek list, --replay-digest stage machine and seek state
     * (replay/replay_viewer.h).
     */
    struct ReplayViewer rsprox_replay;
    struct MainEditorLaunch editor_launch;
    /* Retain gesture/key one-shots while App_RunOnce is holding the last committed
     * visual frame. They are cleared only after a stable tree reaches interaction. */
    int input_frame_pending;
    /* The agent control server (agent/agent_server.h, docs/AGENT_API.md): what
     * --agent-port and --agent-port-file said (NULL: the TORIRS_AGENT_PORT and
     * TORIRS_AGENT_PORT_FILE variables decide), and the server while it listens.
     * NULL when nobody asked for one, which is every ordinary run. */
    char const* agent_port_text;
    char const* agent_port_file;
    struct AgentServer* agent_server;
    struct MainPacing pacing;
    struct MainHarness harness;
    struct MainQuestVerdict quest;
    struct MainLoopTrace loop_trace;
    struct MainRenderer renderer;
    /* What the command line and the manifest's client args said
     * (main/main_args.c). */
    struct MainArgState args;
    /* --manifest, loaded once; must outlive app: cfg points into it. */
    struct BootManifest boot_manifest;
};

extern struct MainHost* main_host;

/*
 * One iteration of the frame loop: what MainFrame_Step's phases hand each
 * other. Zeroed at the top of every iteration.
 */
struct MainFrame
{
    /* The frame's input and command-bus stamp (GameClockFrame::frame_ms). */
    uint64_t now;
    /*
     * The frame's game time (GameClockFrame::game_ms), what App_RunOnce is
     * handed: under WALL the pacer's estimate on the replay's speed limit,
     * otherwise the source's own, stretched by k. Nothing else in the frame
     * may use it -- input stamps and plugin frame starts want `now`.
     */
    uint64_t logic_now;
    /* The pacing budget's origin (native), and the work timer's. */
    uint64_t frame_start_ms;
    uint64_t frame_start_us;
    int app_redraw;
    int app_committed;
    /* A hidden browser tab's frame: run whole, not drawn (main_hidden_skip_draw). */
    int hidden_skip;
    /* No surface to present to this frame (PlatformWindow_CanPresent). */
    int surfaceless;
    /* No surface: not drawn, and the scene's events go unread, to nobody
     * (MainTrace_Surfaceless). */
    int surfaceless_spend;
    /* How the loop waits at the end of the frame (native). */
    enum ToriRS_LoopWait loop_wait;
};

/* One frame's presentation inputs, handed to the back end that draws it
 * (MainRenderer_PresentFrame). */
struct MainPresent
{
    struct App* app;
    struct PlatformWindow* platform;
    int interface_scale_mode;
    struct ClientScaleSettings client_scale;
    bool world_depth;
    enum MainOsrsRenderer world_osrs;
};

/*
 * A renderer back end: main/main_renderer_<api>.c, compiled whole under its
 * TORIRS_HAVE_* or not at all, and listed once in main_renderer.c's table.
 * Software is always built and is what draws when no GPU back end is live.
 *
 * Where a presented frame comes from is the back end's too: each hands its
 * own reader to App_DrawComplete after (or, where the API discards the back
 * buffer, before) its present, and App_DrawComplete calls it ONLY when a
 * capture is actually waiting.
 */
struct MainRendererBackend
{
    char const* name;
    /* The renderer kinds it draws (TORIRS_RENDERER_KIND_BIT flags). */
    unsigned kinds;
    /* It sizes its own target from ClientScale_Present, so the window's
     * software buffer stays at the layout (main_canvas.c). */
    bool sizes_own_target;
    /* Is it the one drawing? NULL for software, which draws when none is. */
    bool (*live)(struct MainHost const* host);
    /* Make it for `kind` on a window already presenting its way, and put the
     * App in the world mode it draws with; false leaves nothing behind. */
    bool (*start)(struct MainHost* host, enum ToriRS_RendererKind kind);
    /* Free it; a no-op when it is not live. NULL when there is nothing. */
    void (*stop)(struct MainHost* host);
    void (*set_viewport)(struct MainHost* host, int width, int height);
    /* Draw and present one frame. */
    void (*present_frame)(struct MainHost* host, struct MainPresent* p);
    /* Show the last committed frame again; NULL leaves the front buffer. */
    void (*present_retained)(struct MainHost* host);
    /* Give a retained renderer what the scene queued since the last frame
     * (MainRenderer_TakeSceneEvents). False: its device is away and took
     * nothing; they stay queued. NULL for a renderer that reads the scene. */
    bool (*take_scene_events)(struct MainHost* host);
    /* The client monitor's read of it: the context's state, the GPU strings
     * and the bytes of its own GPU storage (main/main_monitor.c). NULL for
     * software, and in a build without the monitor. */
    void (*monitor)(struct MainHost* host, struct ClientMonitorHostSample* out);
};

/* A back end's `.monitor`: its function, or NULL with the monitor compiled
 * out, so the table line is the same either way. */
#if TORIRS_CLIENT_MONITOR
#define MAIN_RENDERER_MONITOR(fn) fn
#else
#define MAIN_RENDERER_MONITOR(fn) NULL
#endif

#if defined(TORIRS_HAVE_GL3)
extern struct MainRendererBackend const MainRenderer_GL3;
#endif
#if defined(TORIRS_HAVE_D3D9)
extern struct MainRendererBackend const MainRenderer_D3D9;
#endif
#if defined(TORIRS_HAVE_GLES2)
extern struct MainRendererBackend const MainRenderer_GLES2;
#endif
#if defined(TORIRS_HAVE_GLES3)
extern struct MainRendererBackend const MainRenderer_GLES3;
#endif
#if defined(TORIRS_HAVE_WEBGL1)
extern struct MainRendererBackend const MainRenderer_WebGL1;
#endif
#if defined(TORIRS_HAVE_WEBGL2)
extern struct MainRendererBackend const MainRenderer_WebGL2;
#endif
extern struct MainRendererBackend const MainRenderer_Software;

/* What a boot phase returns to carry on; anything else is main()'s exit code. */
#define MAIN_CONTINUE (-1)

/* ---- shared between the main/ modules ---------------------------------- */

/* main/main_sim.c */
void
MainSim_HarnessShot(
    void* user,
    char const* path);
void
MainSim_HarnessDrain(void* user);
void
MainSim_RenderFrame(struct MainHost* host, struct App* app);

/* main/main_sim_input.c */

/* main/main_dump.c */
int
MainDump_NodeHidden(
    struct UITree const* tree,
    int32_t idx);
void
MainDump_Hooks(struct App* app);
void
MainDump_Tree(
    struct App* app,
    int group_id);
void
MainDump_Roots(struct App* app);


/* main/main_renderer.c */
void
MainRenderer_SoftwareBufferSize(
    struct App* app,
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h);
bool
MainRenderer_ActiveIsDepth(struct MainHost* host);
enum MainOsrsRenderer
MainRenderer_ActiveOsrs(struct MainHost* host);
bool
MainRenderer_IsSoftware(enum ToriRS_RendererKind kind);
void
MainRenderer_TakeSceneEvents(struct MainHost* host);
enum PlatformPresent
MainRenderer_WindowPresent(enum ToriRS_RendererKind kind);
bool
MainRenderer_Built(enum ToriRS_RendererKind kind);
/* TORIRS_LOW_MEMORY=1: the app's or the page's setting. */
bool
MainRenderer_LowMemory(void);
unsigned
MainRenderer_Available(struct MainHost* host);
/* A device option as the last session saved it, read before the preferences
 * load; `unsaved` when there is no saved file. */
int
MainRenderer_SavedDeviceOption(
    int option,
    int unsaved);
void
MainRenderer_Publish(struct MainHost* host);
bool
MainRenderer_Start(struct MainHost* host, enum ToriRS_RendererKind kind);
void
MainRenderer_Stop(struct MainHost* host);
void
MainRenderer_Rebake(struct MainHost* host, int frames_without);
void
MainRenderer_FollowRequest(struct MainHost* host);

/* main/main_pacing.c */
int
MainPacing_FramePeriodMs(void);
int
MainPacing_MindelMs(void);
enum ToriRS_PacerKind
MainPacing_KindSelected(struct MainHost* host);
#if !defined(__EMSCRIPTEN__)
void
MainPacing_WaitNapping(struct MainHost* host, uint64_t wait_until_ms);
#endif
#if defined(TORIRS_PLATFORM_WEB)
void
MainPacing_WebPaceNextFrame(struct MainHost* host);
#endif

/* main/main_slice.c: the rest of the frame for the sliced work, from when the
 * picture is out to `next_frame_us`, when the next is due (0: at once); and
 * more of it, while the frame still waits. */
void
MainSlice_Run(
    struct MainHost* host,
    uint64_t next_frame_us);
void
MainSlice_More(struct MainHost* host);

/* main/main_frame.c */
int
MainFrame_Step(struct MainHost* host);

/* main/main_web.c */
#if defined(TORIRS_PLATFORM_WEB)
EM_IMPORT(web_document_hidden) int web_document_hidden(void);
#endif
#if defined(TORIRS_PLATFORM_WEB)
EM_IMPORT(web_announce_ready) void web_announce_ready(void);
#endif
#if defined(__EMSCRIPTEN__)
extern int web_pump_armed;
#endif
#if defined(__EMSCRIPTEN__)
#if defined(TORIRS_PLATFORM_WEB)
EM_BOOL
MainWeb_VisibilityChanged(
    int event_type,
    EmscriptenVisibilityChangeEvent const* event,
    void* user);
#endif
#endif
#if defined(__EMSCRIPTEN__)
void
MainWeb_Tick(void* arg);
#endif

/* main/main_replay.c */
#if defined(__EMSCRIPTEN__)
void
MainReplay_Relogin(struct MainHost* host);
#endif
void
MainReplay_Frame(struct MainHost* host);
int
MainReplay_Open(struct MainHost* host);

/* main/main_editor_launch.c */
int
MainEditorLaunch_ParseMapedUrl(
    struct MainHost* host,
    char const* url,
    int* out_port);
#if !defined(TORIRS_PLATFORM_WEB)
int
MainEditorLaunch_LayoutWindow(
    int* io_w,
    int* io_h,
    int* out_x,
    int* out_y);
#endif

/* main/main_canvas.c */
int
MainCanvas_ChromeScaleQ(
    struct App* app,
    struct PlatformWindow* platform,
    int cfg_chrome_scale);
int
MainCanvas_ChromeScaleApply(
    struct App* app,
    struct PlatformWindow* platform,
    int q);
void
MainCanvas_ViewSplitStep(struct MainHost* host, int committed);
void
MainCanvas_ViewSplitTrace(struct MainHost* host);
void
MainCanvas_ViewSplitSim(struct MainHost* host);

/* main/main_trace.c */
void
MainTrace_ScanMeterCheck(struct MainHost* host);
void
MainTrace_HotkeyDebugEdges(
    struct LibToriRS_Input const* input,
    long frame);
void
MainTrace_LoopFlush(struct MainHost* host, int at_end);
void
MainTrace_Surfaceless(
    struct MainHost* host,
    int surfaceless,
    int spent);

/* main/main_launch_service.c */
#if MAIN_LAUNCH_SERVICE
void
MainLaunch_Tick(void);
#endif
#if MAIN_LAUNCH_SERVICE
void
MainLaunch_Free(void);
#endif
#if MAIN_LAUNCH_SERVICE
void
MainLaunch_Init(char const* argv0, char const* manifest_path);
#endif

/* main/main_teardown.c */
void
MainTeardown_Shutdown(struct MainHost* host, struct App* a);
void
MainTeardown_FrameLoop(struct MainHost* host);

/* main/main_executor_js5.c */
int
MainExecutor_ParseCliInt(
    char const* flag,
    char const* value,
    int min,
    int max,
    int* out);
int
MainExecutor_SetJs5Host(struct MainHost* host, char const* value);
#if !defined(TORIRS_PLATFORM_WEB)
int
MainExecutor_PrepareJs5Cache(struct MainHost* host);
#endif
#if !defined(TORIRS_PLATFORM_WEB)
int
MainExecutor_AttachAndPrimeJs5(struct MainHost* host);
#endif

/* main/main_args.c */
int
MainArgs_ParseLayer(
    struct MainHost* host,
    int argc,
    char* const* argv,
    int first,
    int from_manifest,
    char const* program,
    struct MainArgState* state);
int
MainArgs_TakesValue(char const* argument);
int
MainArgs_SettleEditorView(struct MainHost* host, struct BootManifest const* boot_manifest);

/* main/main_args.c */
int
MainArgs_Parse(
    struct MainHost* host,
    int argc,
    char** argv);

/* main/main_config.c */
int
MainConfig_Settle(
    struct MainHost* host,
    int* preview_width,
    int* preview_height);

/* main/main_boot_app.c */
int
MainBoot_App(
    struct MainHost* host,
    int preview_width,
    int preview_height);

/* main/main_probe_boot.c */
int
MainProbe_Boot(struct MainHost* host);

/* main/main_boot_window.c */
int
MainBoot_Window(struct MainHost* host);
void
MainBoot_Audio(struct MainHost* host);

/* main/main_boot_worker.c: whether this run has the background thread, and who is
 * told of it. Once, after the last thing that can lock the frame clock. */
void
MainBoot_Worker(struct MainHost* host);

/* main/main_sim.c */
void
MainSim_BootAudio(struct MainHost* host);
int
MainSim_BootCmdReplay(struct MainHost* host);
void
MainSim_BootSeedChat(struct MainHost* host);
void
MainSim_BootLoopCaps(struct MainHost* host);
/* The game clock's knobs (TORIRS_LOGIC_CYCLES_PER_FRAME, TORIRS_EMBED_CLOCK_MS,
 * the content test, a watched client), before the App is made. */
void
MainSim_BootClock(struct MainHost* host);
void
MainSim_BootScenario(struct MainHost* host);

/* main/main_pacing.c */
void
MainPacing_Init(struct MainHost* host);

/* main/main_boot_net.c */
void
MainBoot_Net(struct MainHost* host);

void
MainBoot_ScriptSeed(struct MainHost* host);

/* main/main_monitor.c: the client monitor's host half, installed once at
 * boot (perf/client_monitor.h). Empty without the monitor. */
#if TORIRS_CLIENT_MONITOR
void
MainMonitor_Install(struct MainHost* host);
#if defined(TORIRS_PLATFORM_WEB)
/* The current WebGL context's WEBGL_debug_renderer_info renderer into `out`,
 * once (an `out` already holding one is kept); false where the browser does
 * not expose it. */
bool
main_monitor_webgl_unmasked(
    char* out,
    size_t size);
#endif
#else
static inline void
MainMonitor_Install(struct MainHost* host)
{
    (void)host;
}
#endif

/* main/main_sim_boot.c */
void
MainSim_BootClick(struct MainHost* host);
void
MainSim_BootMouseClick(struct MainHost* host);
void
MainSim_BootKeys(struct MainHost* host);
void
MainSim_BootWorldKey(struct MainHost* host);
void
MainSim_BootCameraYaw(struct MainHost* host);

/* main/main_exit_report.c */
void
MainExitReport_Run(struct MainHost* host);

/* main/main_sim.c */
int
MainSim_FrameGate(struct MainHost* host);
void
MainSim_BeforeInput(struct MainHost* host);

/* main/main_pacing.c */
void
MainPacing_FrameBegin(struct MainHost* host, struct MainFrame* f);
void
MainPacing_Wait(struct MainHost* host, struct MainFrame* f);

/* main/main_canvas.c */
void
MainCanvas_Reconcile(struct MainHost* host);
void
MainCanvas_AfterRun(struct MainHost* host);

/* main/main_trace.c */
void
MainTrace_FpsReport(struct MainFrame const* f);

/* main/main_sim_game.c */
void
MainSim_PluginConfig(struct MainHost* host);
void
MainSim_PluginToggle(struct MainHost* host);
void
MainSim_Hook(struct MainHost* host);
void
MainSim_OpLoc(struct MainHost* host);
void
MainSim_OpNpc(struct MainHost* host);
void
MainSim_RunScript(struct MainHost* host);
void
MainSim_Varbit(struct MainHost* host);
void
MainSim_Cmd(struct MainHost* host);
void
MainSim_Song(struct MainHost* host);

/* TORIRS_SIM_RENDERER="<frame>,<value>": at <frame>, ask for the renderer
 * Client Settings would (value: enum ToriRS_RendererKind + 1, 0 the launch's
 * own); the switch happens at the next frame boundary
 * (MainRenderer_FollowRequest). The native twin of the web page's
 * torirs_web_renderer_request, for driving a switch from a harness. */
void
MainSim_Renderer(struct MainHost* host);
void
MainSim_ClickNpc(struct MainHost* host);

/* main/main_sim_input.c */
void
MainSim_InputFree(void);
void
MainSim_Drag(struct MainHost* host);
void
MainSim_Wheel(struct MainHost* host);
void
MainSim_Pinch(struct MainHost* host);
void
MainSim_Scroll(struct MainHost* host);
void
MainSim_Type(struct MainHost* host);
void
MainSim_Hotkey(struct MainHost* host);
void
MainSim_Gesture(struct MainHost* host);
void
MainSim_KeyHold(struct MainHost* host);
void
MainSim_ClickAt(struct MainHost* host);
void
MainSim_MenuRow(struct MainHost* host);
void
MainSim_MoveAt(struct MainHost* host);

/* main/main_sim_window.c */
void
MainSim_SafeArea(struct MainHost* host);
void
MainSim_CameraYaw(struct MainHost* host);
void
MainSim_Resize(struct MainHost* host);
void
MainSim_Window(struct MainHost* host);

/* main/main_sim.c, the per-frame injectors */
void
MainSim_InjectBoot(struct MainHost* host);
void
MainSim_Inject(struct MainHost* host);

/* main/main_renderer.c, the back ends */
struct MainRendererBackend const*
MainRenderer_Live(struct MainHost const* host);
void
MainRenderer_PresentFrame(struct MainHost* host);
void
MainRenderer_PresentRetained(struct MainHost* host);

/* main/main_long_frame.c: judge the frame that just ended and start this
 * one's counts (top of MainFrame_Step); the end of this frame's work. */
#if TORIRS_LONG_FRAME
void
MainLongFrame_Begin(struct MainHost* host);
void
MainLongFrame_End(void);
#else
static inline void
MainLongFrame_Begin(struct MainHost* host)
{
    (void)host;
}
static inline void
MainLongFrame_End(void)
{
}
#endif

#endif /* TORIRS_MAIN_INTERNAL_H */
