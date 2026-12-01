#ifndef TORIRS_MAIN_INTERNAL_H
#define TORIRS_MAIN_INTERNAL_H

/* The client process's private header: what src/main.c and the files in src/main/
 * share. Nothing outside those files includes it. */

#include "app.h"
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
#include "perf/frame_stats.h"
#include "perf/torirs_perf.h"
#include "torirs_env.h"

#include <inttypes.h>
#if defined(TORIRS_FRAME_TIMES)
#include "../tools/perf/gles2_frame_times.h"
#endif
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
 * so struct ToriPlatformSDL2_Renderer_GL3 needs a file-scope forward declaration -- otherwise the
 * opaque `gl3` pointer in interactive_render_present() and the file-scope `gl3`
 * are two distinct incomplete types and the call is a type error. */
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
 * a mode field, is what selects between them. @see renderer_active_is_depth.
 * Exactly two of the four families are built for any one lane, which is why
 * every block below is behind its own TORIRS_HAVE_*.
 */
#if defined(TORIRS_HAVE_GLES2)
/* Android's OpenGL ES 2.0 renderer (--gles2 / --gles2-zbuffer). */
#include "platform/platform_androidarmv7_renderer_opengles2.h"
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
#include "platform/platform_androidarmv7_renderer_opengles2_dualcore.h"
#endif
#if defined(TORIRS_HAVE_GLES2_DUALCORE)
/* NULL unless --gles2-dualcore was passed: the ES2 core behind `gles2`,
 * driven through the dual-core lane (which wraps it and does not own it).
 * Android-only -- it is the second Krait core, which no browser has.
 * Declared with the includes, above the frame functions that read it. */
extern struct ToriPlatformAndroid_Renderer_GLES2_DualCore* gles2_dualcore_lane;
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

#define DEFAULT_REVCONFIG_UI "revconfig/rs245_2lc/rs245_2lc_dat1_ui.ini"
#define DEFAULT_REVCONFIG_CACHE "revconfig/rs245_2lc/rs245_2lc_dat1_cache.ini"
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
struct MainHarness
{
    /* The SIM lane's canvas, kept across frames and released by main_shutdown. */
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
 * @see renderer_active_is_depth. */
/* The current frame's start: how much of the frame had gone before the
 * render, for the world-build prefill budget of the lanes that stage builds
 * (GL3, WebGL2, GLES3, WebGL1, GLES2, D3D9: each one's SetFrameElapsed) and
 * GL3's TORIRS_REBUILD_TIMING line. */
/* The frame's pacing and the bench knobs (--uncapped, --unlocked, --pacer,
 * TORIRS_PACE_SPIN) with the frame-start timestamps. */
struct MainPacing
{
#if defined(TORIRS_HAVE_GL3) || defined(TORIRS_HAVE_WEBGL2) || defined(TORIRS_HAVE_GLES3) || \
    defined(TORIRS_HAVE_WEBGL1) || defined(TORIRS_HAVE_GLES2) || defined(TORIRS_HAVE_D3D9)
    uint64_t s_timing_frame_start_us;
#endif
    int uncapped;
    /* --unlocked: the unlocked clock (App_SpeedUnlock), resolved with
     * TORIRS_UNLOCKED and `[net:boot] clock=` where the transport is chosen. */
    int unlocked_opt;
    /* TORIRS_PACE_SPIN=1: burn the pacing wait instead of sleeping it. Profiling
     * aid for isolating wake-up cost from render cost; see docs/PERF_HARNESS.md. */
    int pace_spin;
    /* How the frame is paced (--pacer / TORIRS_PACER, below). */
    struct ToriRS_Pacer frame_pacer;
    char const* pacer_name_opt;
    /* Frame start of the previous loop iteration, for the `period` stage. */
    uint64_t prev_frame_start_us;
#if defined(TORIRS_PLATFORM_WEB)
    /* Shortest raf-paced `period` seen -- a self-calibrating stand-in for "one
     * vsync" on web, where Emscripten never tells C the display's actual
     * refresh rate. See the TORIRS_PERF raf-miss check in frame_loop_step.
     * Only raf-mode periods may feed it: a settimeout(0) boot iteration runs
     * ~1ms after its predecessor, and one such sample as the baseline would
     * flag every normal 8ms frame after boot as a miss. */
    uint64_t raf_baseline_us;
    /* The (mode, value) pair currently installed via
     * emscripten_set_main_loop_timing; -1 until the first install. File scope
     * so the period instrumentation above can tell raf frames from timer
     * frames -- there is exactly one frame loop per process. */
    int paced_mode;
    int paced_value;
    /* The mode that scheduled the PREVIOUS callback. paced_mode is the one
     * that scheduled this callback until the end of the frame installs the
     * next (web_pace_next_frame). A period is a vsync measure only when both
     * of its ends were raf callbacks: the first raf callback after a
     * timer-paced frame comes at the first vsync after an arbitrary start. */
    int prev_paced_mode;
    /* The display's period, from raf-paced periods (pacer.h): what bounds the
     * background queue's slack at the end of the frame. */
    struct ToriRS_DisplayPeriod display_period;
#endif
};
/* Which OSRS z-buffer renderer draws (renderer_active_osrs). */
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
    /** The map editor's saved window position (main_editor_layout_window),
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
 *     reaper (main_launch_tick);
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

/* ---- shared between the main/ modules ---------------------------------- */

/* main.c */
extern struct App app;
extern struct ToriRS_ExecutorConfig executor_cfg;
extern struct AppConfig cfg;
extern struct PlatformWindow* platform;
extern struct LibToriRS_Input* input;
extern struct ToriRS_CmdBus bus;
extern struct ToriRS_CmdBus platform_bus;
extern FILE* replay;
extern uint64_t replay_now;
extern struct ToriPlatformSDL2_Renderer_GL3* gl3;
extern struct ToriPlatformWin32_Renderer_D3D9* d3d9;
extern struct ToriPlatformAndroid_Renderer_GLES2* gles2;
extern struct ToriPlatformWeb_Renderer_WebGL2* webgl2;
extern struct ToriPlatformWeb_Renderer_WebGL1* webgl1;
extern struct ToriPlatformAndroid_Renderer_GLES3* gles3;
extern struct PlatformAudio* audio;
extern struct ToriRS_AudioCommand audio_commands[TORIRS_AUDIO_QUEUE_MAX];
extern struct NetTransport* sock;
extern int input_frame_pending;
extern char const* agent_port_text;
extern char const* agent_port_file;
extern struct AgentServer* agent_server;

/* main/main_sim.c */
void
harness_shot(
    void* user,
    char const* path);
void
harness_drain(void* user);
extern struct MainHarness main_harness;
void
sim_render_frame(struct App* app);
extern struct MainQuestVerdict main_quest;

/* main/main_sim_input.c */
struct SimHotkey*
sim_hotkey_parse(
    char const* text,
    int* out_count);
void
sim_hotkey_step(
    struct ToriRS_CmdBus* bus,
    struct SimHotkey* entries,
    int count,
    unsigned* mods_held,
    long frame);

/* main/main_dump.c */
int
dump_node_hidden(
    struct UITree const* tree,
    int32_t idx);
void
dump_hooks(struct App* app);
void
dump_tree(
    struct App* app,
    int group_id);
void
dump_roots(struct App* app);

/* main/main_present.c */
void
interactive_render_present(
    struct App* app,
    struct PlatformWindow* platform,
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriPlatformAndroid_Renderer_GLES2* gles2,
    struct ToriPlatformWeb_Renderer_WebGL2* webgl2,
    struct ToriPlatformWeb_Renderer_WebGL1* webgl1,
    struct ToriPlatformAndroid_Renderer_GLES3* gles3,
    bool world_depth,
    enum MainOsrsRenderer world_osrs);
void
interactive_present_retained(
    struct PlatformWindow* platform,
    struct ToriPlatformSDL2_Renderer_GL3* gl3,
    struct ToriPlatformWin32_Renderer_D3D9* d3d9,
    struct ToriPlatformAndroid_Renderer_GLES2* gles2,
    struct ToriPlatformWeb_Renderer_WebGL2* webgl2,
    struct ToriPlatformWeb_Renderer_WebGL1* webgl1,
    struct ToriPlatformAndroid_Renderer_GLES3* gles3);

/* main/main_renderer.c */
void
main_software_buffer_size(
    struct App* app,
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h);
void
main_damage_to_buffer(
    struct PlatformWindow* platform,
    int* x,
    int* y,
    int* w,
    int* h);
extern enum ToriRS_RendererKind renderer_active;
bool
renderer_active_is_depth(void);
enum MainOsrsRenderer
renderer_active_osrs(void);
bool
renderer_is_software(enum ToriRS_RendererKind kind);
bool
renderer_can_learn_held_frame(void);
void
renderer_learn_held_frame(void);
extern enum ToriRS_RendererKind renderer_launch;
extern bool renderer_gles2_dualcore;
enum PlatformPresent
renderer_present(enum ToriRS_RendererKind kind);
bool
renderer_built(enum ToriRS_RendererKind kind);
unsigned
renderer_available(void);
extern bool renderer_launch_flagged;
int
main_saved_renderer_pick(void);
void
renderer_publish(void);
bool
renderer_start(enum ToriRS_RendererKind kind);
void
renderer_stop(void);
void
renderer_rebake(int frames_without);
extern struct ToriRS_SurfacePlan main_surface_plan;
void
renderer_follow_request(void);

/* main/main_pacing.c */
extern struct MainPacing main_pacing;
int
frame_period_ms(void);
int
pacer_mindel_ms(void);
enum ToriRS_PacerKind
pacer_kind_selected(void);
#if !defined(__EMSCRIPTEN__)
void
main_give_background_slack(uint64_t until_ms);
#endif
#if !defined(__EMSCRIPTEN__)
void
main_wait_napping(uint64_t wait_until_ms);
#endif
#if defined(TORIRS_PLATFORM_WEB)
void
web_pace_next_frame(void);
#endif

/* main/main_frame.c */
int
frame_loop_step(void);

/* main/main_web.c */
#if defined(TORIRS_PLATFORM_WEB)
EM_IMPORT(web_document_hidden) int web_document_hidden(void);
#endif
#if defined(TORIRS_PLATFORM_WEB)
EM_IMPORT(web_mark_frame_event) void web_mark_frame_event(const char* label);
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
web_visibility_changed(
    int event_type,
    EmscriptenVisibilityChangeEvent const* event,
    void* user);
#endif
#endif
#if defined(__EMSCRIPTEN__)
void
frame_loop_tick(void);
#endif

/* main/main_replay.c */
extern struct ReplayViewer rsprox_replay;
#if defined(__EMSCRIPTEN__)
void
main_rsprox_replay_relogin(void);
#endif
void
main_rsprox_replay_frame(void);
int
main_rsprox_replay_open(void);

/* main/main_editor_launch.c */
extern struct MainEditorLaunch editor_launch;
int
main_parse_maped_url(
    char const* url,
    int* out_port);
#if !defined(TORIRS_PLATFORM_WEB)
int
main_editor_layout_window(
    int* io_w,
    int* io_h,
    int* out_x,
    int* out_y);
#endif

/* main/main_canvas.c */
int
main_chrome_scale_q(
    struct App* app,
    struct PlatformWindow* platform,
    int cfg_chrome_scale);
int
main_chrome_scale_apply(
    struct App* app,
    struct PlatformWindow* platform,
    int q);
void
main_view_split_step(int committed);
void
main_view_split_trace(void);
void
main_view_split_sim(void);

/* main/main_trace.c */
void
frame_loop_scan_meter_check(void);
void
main_hotkey_debug_edges(
    struct LibToriRS_Input const* input,
    long frame);
void
main_loop_trace_flush(int at_end);
void
main_surfaceless_trace(
    int surfaceless,
    int spent);

/* main/main_launch_service.c */
#if MAIN_LAUNCH_SERVICE
void
main_launch_tick(void);
#endif
#if MAIN_LAUNCH_SERVICE
void
main_launch_free(void);
#endif
#if MAIN_LAUNCH_SERVICE
void
main_launch_init(char const* argv0, char const* manifest_path);
#endif

/* main/main_teardown.c */
void
main_shutdown(struct App* a);
void
frame_loop_teardown(void);

/* main/main_executor_js5.c */
int
parse_executor_cli_int(
    char const* flag,
    char const* value,
    int min,
    int max,
    int* out);
int
set_executor_js5_host(char const* value);
#if !defined(TORIRS_PLATFORM_WEB)
int
executor_prepare_js5_cache(void);
#endif
#if !defined(TORIRS_PLATFORM_WEB)
int
executor_attach_and_prime_js5(void);
#endif

/* main/main_args.c */
int
main_parse_argument_layer(
    int argc,
    char* const* argv,
    int first,
    int from_manifest,
    char const* program,
    struct MainArgState* state);
int
main_argument_takes_value(char const* argument);
int
main_settle_editor_view(struct BootManifest const* boot_manifest);

/* main/main_trace.c */
extern struct MainLoopTrace main_loop_trace;

#endif /* TORIRS_MAIN_INTERNAL_H */
