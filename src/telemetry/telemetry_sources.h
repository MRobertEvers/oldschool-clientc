#ifndef SRC_TELEMETRY_TELEMETRY_SOURCES_H
#define SRC_TELEMETRY_TELEMETRY_SOURCES_H

/*
 * EVERY TELEMETRY SOURCE IN THE CLIENT, ONE ROW EACH (docs/TELEMETRY.md).
 *
 *   X(ID, "name", class, platforms, default_on, sinks)
 *
 * ID          the enum's suffix: TORI_TELEM_SRC_<ID>, its bit in the mask. A
 *             row's position is its id, so a new source goes at the END and
 *             a retired one keeps its row (renamed RETIRED_<n>, "retired_<n>",
 *             compiled nowhere: platforms 0): ids are what the agent API and
 *             the Status page report by. A retired row is never on, is not
 *             found by name and is not listed (ToriTelemetry_SourceRetired).
 * "name"      what the Status page, the agent API and TORIRS_TELEMETRY_ONLY /
 *             _OFF call it. Lower snake case, unique.
 * class       COUNTER (bumps a number), SCOPE (times a span), EVENT (says a
 *             line or an event when something happened), SAMPLER (reads
 *             state when asked), WATCHDOG (the REPORT of a check whose
 *             decision is not telemetry and runs whatever this says).
 * platforms   where it is compiled: TORI_TELEM_P_NATIVE (desktop), _ANDROID,
 *             _WEB, or TORI_TELEM_P_ALL.
 * default_on  the platforms where it is on before any switch is read.
 * sinks       where its output goes when on: TORI_TELEM_SINK_STDERR (a
 *             line, byte for byte what the mechanism printed before it was
 *             ported), _EVENT_STDERR (an event as "kind: detail" on stderr;
 *             _NATIVE: not on the web), _RING (the agent API's recent lines),
 *             _STATUS (the Client Settings Status page), _WEB (the page's
 *             black box), _FILE (a file its own switch names).
 *
 * The aliases -- the environment variables each mechanism answered to before
 * there was a module -- are in telemetry.c (k_tori_telem_aliases): read once,
 * at ToriTelemetry_Init, into the mask.
 */

/*
 * The profiling builds' sources are on by default in the build that compiles
 * their mechanism in (make BAKE_PROFILING=1, MEMCPY_PROFILE=1,
 * HELPER_PROFILE=1): such a build
 * exists to print them. Elsewhere the row is there and nothing feeds it.
 */
#if defined(TORIRS_MEMCPY_PROFILE)
#define TORI_TELEM_MEMCPY_PROFILE_DEFAULT (TORI_TELEM_P_NATIVE | TORI_TELEM_P_ANDROID)
#else
#define TORI_TELEM_MEMCPY_PROFILE_DEFAULT 0
#endif
#if TORIRS_BAKE_PROFILING
#define TORI_TELEM_BAKE_PROFILE_DEFAULT TORI_TELEM_P_ALL
#else
#define TORI_TELEM_BAKE_PROFILE_DEFAULT 0
#endif
#if defined(TORIRS_HELPER_PROFILE)
#define TORI_TELEM_HELPER_PROFILE_DEFAULT (TORI_TELEM_P_NATIVE | TORI_TELEM_P_ANDROID)
#else
#define TORI_TELEM_HELPER_PROFILE_DEFAULT 0
#endif

/* clang-format off */
#define TORI_TELEM_SOURCES(X)                                                                                       \
    X(SELF,            "telemetry",       SAMPLER,  TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STATUS) \
    X(LONG_FRAME,      "long_frame",      EVENT,    TORI_TELEM_P_ALL,     TORI_TELEM_P_WEB,     TORI_TELEM_SINK_WEB | TORI_TELEM_SINK_EVENT_STDERR_NATIVE) \
    X(CLIENT_MONITOR,  "client_monitor",  SAMPLER,  TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STATUS) \
    X(BOOT,            "boot",            EVENT,    TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     0)                      \
    X(TASK_RUNNER,     "task_runner",     COUNTER,  TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     0)                      \
    X(TASK_PROFILE,    "task_profile",    SCOPE,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(QUEUE_CONTRACT,  "queue_contract",  EVENT,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(SCAN_METER,      "scan_meter",      WATCHDOG, TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR) \
    X(RETIRED_8,       "retired_8",       COUNTER,  0,                    0,                    0)                      \
    X(RETIRED_9,       "retired_9",       SCOPE,    0,                    0,                    0)                      \
    X(EDITOR_FRAMES,   "editor_frames",   SCOPE,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(RETIRED_11,      "retired_11",      COUNTER,  0,                    0,                    0)                      \
    X(REBUILD_TIMING,  "rebuild_timing",  SCOPE,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(GL_CENSUS,       "gl_census",       COUNTER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(WORLD_WATCH,     "world_watch",     WATCHDOG, TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR | TORI_TELEM_SINK_WEB) \
    X(RETIRED_15,      "retired_15",      WATCHDOG, 0,                    0,                    0)                      \
    X(MEM,             "mem",             WATCHDOG, TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR | TORI_TELEM_SINK_WEB) \
    X(BAKE_PROFILE,    "bake_profile",    SCOPE,    TORI_TELEM_P_ALL,     TORI_TELEM_BAKE_PROFILE_DEFAULT, TORI_TELEM_SINK_STDERR | TORI_TELEM_SINK_WEB) \
    X(CS2_PROFILE,     "cs2_profile",     SCOPE,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(CS2_JIT_STATS,   "cs2_jit_stats",   COUNTER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(MEMCPY_PROFILE,  "memcpy_profile",  COUNTER,  TORI_TELEM_P_NATIVE | TORI_TELEM_P_ANDROID, TORI_TELEM_MEMCPY_PROFILE_DEFAULT, TORI_TELEM_SINK_STDERR) \
    X(PACER,           "pacer",           EVENT,    TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR) \
    X(FPS,             "fps",             EVENT,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(DRAW_SUMMARY,    "draw_summary",    COUNTER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(DAMAGE,          "damage",          COUNTER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(WORKER,          "worker",          COUNTER,  TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR) \
    X(ONDEMAND,        "ondemand",        COUNTER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(WORLDMAP,        "worldmap",        COUNTER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(HOTKEY,          "hotkey",          EVENT,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(DEVICE,          "device",          EVENT,    TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR) \
    X(EXIT_DUMP,       "exit_dump",       SAMPLER,  TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(DEBUG_TRACE,     "debug_trace",     EVENT,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(BLACKBOX,        "blackbox",        EVENT,    TORI_TELEM_P_WEB,     TORI_TELEM_P_WEB,     TORI_TELEM_SINK_WEB)    \
    X(WEB_EVENTS,      "web_events",      EVENT,    TORI_TELEM_P_WEB,     TORI_TELEM_P_WEB,     TORI_TELEM_SINK_WEB)    \
    X(STDERR_TAP,      "stderr_tap",      EVENT,    TORI_TELEM_P_WEB,     TORI_TELEM_P_WEB,     TORI_TELEM_SINK_WEB)    \
    X(IO_BUDGET,       "io_budget",       EVENT,    TORI_TELEM_P_ALL,     0,                    TORI_TELEM_SINK_STDERR) \
    X(FRAME_HISTORY,   "frame_history",   SAMPLER,  TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STATUS) \
    X(WORLD_SWAP,      "world_swap",      EVENT,    TORI_TELEM_P_ALL,     TORI_TELEM_P_ALL,     TORI_TELEM_SINK_STDERR | TORI_TELEM_SINK_WEB) \
    X(RETIRED_38,      "retired_38",      COUNTER,  0,                    0,                    0)                      \
    X(HELPER_PROFILE,  "helper_profile",  COUNTER,  TORI_TELEM_P_NATIVE | TORI_TELEM_P_ANDROID, TORI_TELEM_HELPER_PROFILE_DEFAULT, TORI_TELEM_SINK_STDERR) \
    X(WORLD_AREAS,     "world_areas",     EVENT,    TORI_TELEM_P_NATIVE,  0,                    TORI_TELEM_SINK_STDERR)
/* clang-format on */

#endif /* SRC_TELEMETRY_TELEMETRY_SOURCES_H */
