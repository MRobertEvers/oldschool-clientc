# The client's telemetry

Everything the client measures or says about itself that it would run
correctly without goes through one module: `src/telemetry/` (`telemetry.h`
is the overview). This file is the list: every source, its switch, what it
costs, where its output goes and who reads it.

Contents: [Switches](#switches) · [Sources](#sources) · [Aliases](#aliases) ·
[Sinks](#sinks) · [The self-meter](#the-self-meter) ·
[What stays on with telemetry off](#what-stays-on-with-telemetry-off) ·
[Cost](#cost) · [Consumers](#consumers) · [Not ported](#not-ported) ·
[Gates](#gates)

---

## Switches

Three levels.

| Level | How | Effect |
| --- | --- | --- |
| Compile time | `make TELEMETRY=0` (`-DTORIRS_TELEMETRY=0`, object suffix `_notelem`) | The module and every hook compile to nothing: `ToriTelemetry_On` is the constant 0, guarded blocks and the arguments of every `TORI_TELEM_LINE` / `_EVENT` fold away, the client monitor (`TORIRS_CLIENT_MONITOR`) goes with it. `tools/telemetry_symbols_audit.py` checks a `_notelem` build's objects. |
| Run time, the master | `TORIRS_TELEMETRY=0`; the web page's `?telemetry=0` (it sets `TORIRS_TELEMETRY=0` for the client and keeps the page's black box out); the Client Settings page's **Telemetry** toggle; the agent API's `telemetry on=false` | The effective mask is 0: a hook is one load and one predictable branch -- no getenv, no string, no clock, no memset, no allocation. The toggle is persisted with the device options (`RS_CS2_DEVICEOPTION_TELEMETRY_OFF`) and applied at boot; the environment, when it sets the master, wins for that run and is not written back. |
| Per source | One bit each in one 64-bit mask (`g_tori_telem_mask`). `TORIRS_TELEMETRY_ONLY=a,b` (only these), `TORIRS_TELEMETRY_OFF=a,b`, the [aliases](#aliases), the agent API's `telemetry source=<name> source_on=<bool>` | A source runs when its bit and the master are on. An alias can also give a source a *level* (`TORIRS_SCAN_METER_TRACE=2`) or a *value* (`TORIRS_TASKQ_STATS=<file>`). |

A call site is one line and names nothing at run time:

    ToriTelemetry_Add(TORI_TELEM_SRC_TASK_RUNNER, &row->runs, 1);
    uint64_t const t0 = ToriTelemetry_Now(TORI_TELEM_SRC_LONG_FRAME);   /* 0, no clock, when off */
    us = ToriTelemetry_Since(TORI_TELEM_SRC_LONG_FRAME, t0);
    TORI_TELEM_LINE(SCAN_METER, "uitree: ...\n", ...);                   /* stderr, byte for byte */
    TORI_TELEM_EVENT(WORLD_SWAP, "world_swap", "{\"mode\":\"%s\"}", mode); /* the page's black box */
    if( TORI_TELEM_ON(FPS) ) { ...a block that only measures... }

The module's mask, meter, levels, values, clock and output pointers are
header-shared (`perf/shared_global.h`), so a unit with a hook links where
`telemetry.c` is not (the web worker module, a unit test): there every source
is off.

## Sources

`id` is the enum (`TORI_TELEM_SRC_<ID>`) and the bit. Platforms: N native
desktop, A Android, W web. "Default" is before any switch. The registry is
`src/telemetry/telemetry_sources.h`.

A deleted source keeps its id as `RETIRED_<n>` (named `retired_<n>`, compiled
nowhere), so the ids after it do not move: it is never on, is not found by
name, and is not listed by the Status page, the agent API or the page's meter.
Deleted on 2026-12-03, by the owner's decision, with their mechanisms:
`iface_stats` and `ui_stats` (they printed only through TORIRS_LOG, which
every release build compiles out, and TORIRS_STATS walked every component
every 250 ticks while on); `perf_audit` (the `TORIRS_PERF_AUDIT_BUILD=1`
build's PA_ADD / PA_INC counters, which had no makefile recipe left and no
reader that ships); `perf` (TORIRS_PERF's stage timers, counters, CSV and
window report -- by the owner's rule never a measure to trust; frame time is
measured with a sampling profiler -- and with it `TORIRS_PERF_CSV`,
`TORIRS_PERF_WINDOW`, `TORIRS_PERF_DISABLE` and the web's `torirs-pace` /
`torirs-raf-miss` marks). Deleted on 2026-12-14, by the owner's decision
("Just remove the watchdog."): `world_stuck`, the report of the stuck-world
watchdog, which aborted the client when a world stayed pending behind the
loading box for 10 s of running frames. The watchdog went with it; a world
that never arrives now stays black behind the box, and the black-world
watches (`world_watch`) are what report a world drawn black.

| id | name | class | compiled | default on | sinks | aliases | what it is (inventory row) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 SELF | `telemetry` | sampler | N A W | N A W | status | -- | The self-meter (below). |
| 1 LONG_FRAME | `long_frame` | event | N A W | W | web; stderr natively | TORIRS_LONG_FRAME_LOG | The long-frame judge and its per-frame counters, marks and task-step times (row 1). Judged off the frame loop's own begin. `make LONG_FRAME=0` still compiles it out alone. |
| 2 CLIENT_MONITOR | `client_monitor` | sampler | N A W | N A W | status | -- | The Client Settings Status sampler (row 3): armed only while the page is shown AND the master and this source are on. |
| 3 BOOT | `boot` | event | N A W | N A W | -- | TORIRS_BOOT_STATS (level) | Boot marks (always, bounded), the boot report and pump stats at a level, the page's JSON (row 4). |
| 4 TASK_RUNNER | `task_runner` | counter | N A W | N A W | -- | -- | The runner's per-task-name rows, batches, chains and pump passes (row 5). A task's row is resolved once per runner and cached in the task. |
| 5 TASK_PROFILE | `task_profile` | scope | N A W | -- | stderr | TORIRS_TASK_SLOW_MS, TORIRS_TASKQ_STATS (values) | `make TASK_PROFILING=1` builds' slow-task lines and file (row 6). |
| 6 QUEUE_CONTRACT | `queue_contract` | event | N A W | -- | stderr | TORIRS_QUEUE_CONTRACT_TRACE (level) | The queue-contract trace lines and the loop trace (row 7). |
| 7 SCAN_METER | `scan_meter` | watchdog | N A W | N A W | stderr | TORIRS_SCAN_METER_TRACE (level) | The UI tree scan meter's report: `uitree:`, `scan_meter:`, `scan_meter_site:` (row 8). |
| 8 RETIRED_8 | -- | | | | | | Was `iface_stats` (TORIRS_IFACE_STATS), deleted 2026-12-03. |
| 9 RETIRED_9 | -- | | | | | | Was `perf` (TORIRS_PERF), deleted 2026-12-03. |
| 10 EDITOR_FRAMES | `editor_frames` | scope | N A W | -- | stderr | TORIRS_EDITOR_FRAME_STATS | The editor's frame phase clocks (row 11); `_FROM` / `_SLOW` its parameters. |
| 11 RETIRED_11 | -- | | | | | | Was `perf_audit` (TORIRS_PERF_AUDIT, `TORIRS_PERF_AUDIT_BUILD=1` builds), deleted 2026-12-03. |
| 12 REBUILD_TIMING | `rebuild_timing` | scope | N A W | -- | stderr | TORIRS_REBUILD_TIMING (level 2: units) | World rebuild timing, frame windows, marks (row 13): `rebuild_timing:`, `rebuild_after:`, `rebuild_marks*:`, `rebuild_series:`, `world_rebuild_pair:` / `_timeline:`, `world_load_timing:`, `world_job:` timing lines, the renderers' `es2_world:` / `es3_world:` / `gl3_world:` lines and their zone windows' `es2_zone:` / `es3_zone:` / `gl3_zone:` / `d3d9_zone:` lines ([below](#the-static-worlds-windows)). |
| 13 GL_CENSUS | `gl_census` | counter | N A W | -- | stderr | TORIRS_REBUILD_TIMING | The renderers' 600-frame `es2_frame:` / `es3_frame:` census (row 14). |
| 14 WORLD_WATCH | `world_watch` | watchdog | N A W | N A W | stderr, web | -- | The black-world / black-frame watches' REPORT (row 15): the `BLACK` lines and `gpu_frame_black`. |
| 15 RETIRED_15 | -- | | | | | | Was `world_stuck` (the stuck-world watchdog's report), deleted 2026-12-14 with the watchdog. |
| 16 MEM | `mem` | watchdog | N A W | N A W | stderr, web | TORIRS_MEM_STATS (level) | ToriMem's big-block lines and `big_block` / `cpu_storage` events; at a level the exit dump, `trspk: ... holds` and the chrome usage lines (row 17). |
| 17 BAKE_PROFILE | `bake_profile` | scope | N A W | in a `make BAKE_PROFILING=1` build | stderr natively, web | -- | The bake scheduler's per-frame account of a window of zones, from its first zone to 30 frames after it is whole (3rd/trspk/core/trspk_bake_profiling.h): natively a `bake_profile {...}` / `bake_pool` line per capture from the lane's log, on the web the black box's `bake_profile` / `bake_pool` events and `Module._torirs_bake_profile_json()`. A build of its own (below); off, no clock is read and nothing is recorded. |
| 18 CS2_PROFILE | `cs2_profile` | scope | N A W | -- | stderr | TORIRS_CS2_PROFILE | `make CS2VM2_PROFILING=1` builds' script profile (row 19). |
| 19 CS2_JIT_STATS | `cs2_jit_stats` | counter | N A W | -- | stderr | TORIRS_CS2_JIT_STATS | The JIT cache's `cs2jit:` line and timers (row 20). |
| 20 MEMCPY_PROFILE | `memcpy_profile` | counter | N A | in a `make MEMCPY_PROFILE=1` build | stderr | -- | Who calls memcpy, by call site and bytes, every 600 frames: `memcpy_profile:` lines (src/perf/memcpy_profile.h). A build of its own (below); off, no copy is recorded. |
| 21 PACER | `pacer` | event | N A W | N A W | stderr | TORIRS_PACER_TRACE (level) | The `pacer:` line at init; at a level the `[pacer]` trace (row 22). The pacer's adaptation is behaviour. |
| 22 FPS | `fps` | event | N A W | -- | stderr | TORIRS_FPS_REPORT | The `[fps]` line every 2 s (row 22). |
| 23 DRAW_SUMMARY | `draw_summary` | counter | N A W | -- | stderr | TORIRS_SWAP_DEBUG | `draw:` every 300 frames, and the platforms' `swap:` present timings (row 23). |
| 24 DAMAGE | `damage` | counter | N A W | -- | stderr | TORIRS_DAMAGE_REPORT | `[damage]` every 600 frames (row 23). |
| 25 TASKWORKER | `taskworker` | counter | N A W | N A W | stderr | TORIRS_TASKWORKER_COUNTS (level: always) | The TaskWorker and decode stats at exit, when a worker was used (row 24). |
| 26 ONDEMAND | `ondemand` | counter | N A W | -- | stderr | TORIRS_OD_STATS | The on-demand fetch tally and wire lines (row 24). |
| 27 WORLDMAP | `worldmap` | counter | N A W | -- | stderr | TORIRS_WORLDMAP_STATS | World map stats (narration, TORIRS_LOG) and the editor picker's lines (row 25). Was a getenv every frame. |
| 28 HOTKEY | `hotkey` | event | N A W | -- | stderr | TORIRS_HOTKEY_DEBUG | `hotkey_edges:` (row 26). |
| 29 DEVICE | `device` | event | N A W | N A W | stderr | -- | The `device: score` line (row 27). The score's policy (the device lock) is behaviour. |
| 30 EXIT_DUMP | `exit_dump` | sampler | N A W | when any `TORIRS_DUMP_*` / `TORIRS_EXIT_BMP` is set | stderr | the family | The exit-time dumps (row 28): each still chooses its dump, read through `ToriTelemetry_DumpEnv` -- no getenv while the family is off. |
| 31 DEBUG_TRACE | `debug_trace` | event | N A W | when any `TORIRS_*_DEBUG` / `TORIRS_*_TRACE` / `TORIRS_TRACE_*` (not an alias above) is set | stderr | the family | The debug-trace env family (row 29, ~150 sites and 19 knobs): each variable still chooses its trace, read through `ToriTelemetry_DebugEnv` / `TORIRS_ENV_DEBUG_KNOB` -- a branch, not a getenv per click or resize, while the family is off. |
| 32 BLACKBOX | `blackbox` | event | W | W | web | -- | The page's black box, `src/web/torirs_telemetry.js` (row 30). Its own master is `?telemetry=0`; it follows the client's master at run time (no recording, no heartbeat work while off). |
| 33 WEB_EVENTS | `web_events` | event | W | W | web | -- | The native emitters of the black box's events (row 31): world jobs, GPU builds, clicks, touches, preloads, reference tables, audio underruns, world emit, the zone windows (`world_emit`, `gpu_zone_window`: [below](#the-static-worlds-windows)). |
| 34 STDERR_TAP | `stderr_tap` | event | W | W | web | -- | The page's stderr tap into the black box (row 32): the page side; absent under `?telemetry=0`, and records nothing while the client's master is off. |
| 35 IO_BUDGET | `io_budget` | event | N A W | -- | stderr | TORIRS_REBUILD_TIMING, TORIRS_IO_BUDGET_TRACE (value: ms) | `io_budget:` per-frame lines during a timed rebuild and the slow-read trace (row 13). |
| 36 FRAME_HISTORY | `frame_history` | sampler | N A W | N A W | status | -- | The frame-history ring (row 2): a UI feature, written every frame whatever telemetry says (below); its two clock reads are the frame loop's begin and work end, shared through the module. |
| 37 WORLD_SWAP | `world_swap` | event | N A W | N A W | stderr, web | -- | The per-rebuild `world_swap:` summary and event. |
| 38 RETIRED_38 | -- | | | | | | Was `ui_stats` (TORIRS_STATS), deleted 2026-12-03. |
| 39 HELPER_PROFILE | `helper_profile` | counter | N A | in a `make HELPER_PROFILE=1` build | stderr | -- | Who calls the ARMv7 divide helpers and strcmp/strncmp, by call site, every 600 frames: `helper_profile:` lines (src/perf/memcpy_profile.h, perf/helper_profile_arm.S). A build of its own (below); off, no call is recorded. |

## Aliases

Each mechanism's old environment variable, read once at `ToriTelemetry_Init`
into the mask by the rule of the site it replaced (`k_tori_telem_aliases` in
`telemetry.c`):

| variable | source | rule |
| --- | --- | --- |
| TORIRS_LONG_FRAME_LOG | long_frame | set at all |
| TORIRS_BOOT_STATS | boot | set at all; level 1 = the report |
| TORIRS_TASK_SLOW_MS | task_profile | a value (ms) |
| TORIRS_TASKQ_STATS | task_profile | a value (file) |
| TORIRS_QUEUE_CONTRACT_TRACE | queue_contract | atoi != 0; the level |
| TORIRS_SCAN_METER_TRACE | scan_meter | atoi != 0; the level (1: a line a frame, 2: every site) |
| TORIRS_EDITOR_FRAME_STATS | editor_frames | first character 1 |
| TORIRS_REBUILD_TIMING | rebuild_timing, gl_census, io_budget | not empty, not starting with 0; level atoi (2: units) |
| TORIRS_IO_BUDGET_TRACE | io_budget | a value (ms) |
| TORIRS_CS2_PROFILE | cs2_profile | set at all |
| TORIRS_CS2_JIT_STATS | cs2_jit_stats | first character 1 |
| TORIRS_PACER_TRACE | pacer | atoi != 0; the level |
| TORIRS_FPS_REPORT | fps | set at all |
| TORIRS_SWAP_DEBUG | draw_summary | set at all |
| TORIRS_DAMAGE_REPORT | damage | set at all |
| TORIRS_TASKWORKER_COUNTS | taskworker | set at all; level 1 = always say it |
| TORIRS_OD_STATS | ondemand | set at all |
| TORIRS_WORLDMAP_STATS | worldmap | set at all |
| TORIRS_HOTKEY_DEBUG | hotkey | not empty, not starting with 0 |
| TORIRS_MEM_STATS | mem | not empty, not starting with 0; level 1 = the dumps |

One rule changed by a hair, where two sites of one variable disagreed:
`TORIRS_MEM_STATS=0` now means off everywhere (ToriMem's dump already read it
that way; the `trspk: holds` and chrome usage lines read any value as on).

Parameters that only shape an output that is on
(`TORIRS_EDITOR_FRAME_STATS_FROM` / `_SLOW`) are read where they were. Switches that ACT --
`TORIRS_SCAN_METER_STRICT` (abort), `TORIRS_QUEUE_CONTRACT_STRICT` (abort),
`TORIRS_MEM_STRICT` (abort), `TORIRS_QUEUE_CONTRACT_UNIT_MS` /
`_COMPUTE_MS` (the contract's thresholds) -- are behaviour and are not
telemetry.

## Sinks

A source formats nothing unless a sink that wants it is attached and it is on.
One `vsnprintf` path (`telemetry.c`: `tori_telem_vline`, `tori_telem_vevent`).

| sink | what |
| --- | --- |
| `STDERR` | A line, byte for byte what the mechanism printed before it was ported; one longer than the 1 KB buffer is written by the same format again, never cut. |
| `EVENT_STDERR` | An event also said as `kind: detail` (long_frame natively). |
| `WEB` | The page's black box (`window.__torirs_tel`), detail capped at 1 KB as before. |
| `RING` | The newest 32 lines (160 bytes each), for the agent API's `telemetry` verb. |
| `STATUS` | The Client Settings Status page's rows. |
| `FILE` | A file its own value names (TORIRS_TASKQ_STATS). |

## The self-meter

The module counts itself, per source: hook bodies run, clock reads, bytes
formatted and lines/events said, cumulative since Init. Its time is an
ESTIMATE: those counts priced at per-operation costs measured once on the
machine (`ToriTelemetry_Calibrate`: a clock read, a hook body, a formatted
byte) -- not two more clock reads around every hook. The estimate counts the
clock reads and the formatting, which is where telemetry's cost is; a hook
whose body does more than count (a 32-byte name copy, a memset) is priced as
a simple hook, so a heavy source reads low.

- **Client Settings**, below Status: the Telemetry toggle, "Telemetry cost"
  (`12.3 us/f, 41 hooks, 3 ev/min, 1.2 KB/min`, and `, up X` on the web: the
  black box's posts) and "Heaviest" (the sources that cost most). The page is
  at the host's 48-control budget, so the full breakdown is the agent API's.
- **Agent API** (docs/AGENT_API.md): `telemetry` -- the master, the mask,
  every source's bit, level and counts, the rates since the verb's previous
  call, the measured costs and the ring's lines; `on=`, `source=` with
  `source_on=` set them.
- **Web**: `Module._torirs_telemetry_meter_json()` (malloc'd JSON, `_free`
  it), `Module._torirs_telemetry_master()`.

## What stays on with telemetry off

Telemetry off changes no behaviour. Mechanisms that ACT were split: the
decision and the action stay, with the counters the decision needs; only what
they say is telemetry.

| mechanism | stays always on, and why |
| --- | --- |
| Task runner | `TaskRunner::passes` and `::tasks_run`: the frame's pumps read them to tell whether a pump moved anything (`App_TaskNeededNowFinish`, the between-frames exit check, the boot pump stats). |
| Frame history | The ring and its two clock reads (shared with the module): the frame-time panel, the plugin API's `frame_work_us` and the Status chart read it. |
| UI scan meter | Counting where the verdict is used: a debug build's assert and `TORIRS_SCAN_METER_STRICT`'s abort (and its `uitree:` line, an error). In a release build with neither and the source off it is disarmed (`g_uitree_scan_meter_armed`). |
| GL census | The frame's per-draw counts: the black-world watch's inputs. Only the 600-frame sum and line are the source. |
| Black-world / black-frame watch | The verdict, the debug assert, and `gpu_world_black` to the page, which takes the renderer down (`torirs_host.js`): sent through `ToriPlatformWeb_Telemetry`, the page's signal path, whatever telemetry says. |
| GPU build refused | `gpu_world_alloc` with `ok:0`: the page takes the renderer down on it; the signal path. |
| ToriMem | The big-block check, its count and `TORIRS_MEM_STRICT`'s abort on churn; leak and misuse lines are errors. |
| Pacer | The adaptation (its clock read included). |
| Device score | The device lock's policy and the DEVICE_REPORT frame to the server. |
| Long frame | Nothing: off, no clock, no memset, no page call. |

## Cost

Measured 2026-12-03 on branch `client-telemetry`. See the stage 2 report for
the method; the self-meter's own estimate per source is the agent API's
`telemetry` verb (natively) and `_torirs_telemetry_meter_json` (web).

**Whole-frame A/B.** In-world, standing in Lumbridge, ON (defaults) against
runtime-OFF (`TORIRS_TELEMETRY=0`) against compiled-OUT (`make TELEMETRY=0`),
with v3 before the module as a fourth arm:

| | v3 base | ON | runtime OFF | compiled OUT | every source ON |
| --- | --- | --- | --- | --- | --- |
| Mac, retired instructions per frame, whole process (hidden native client + embedded server, real time) | 26.53 M, 26.61 M | 26.57 M, 26.55 M | 26.57 M, 26.61 M | 26.53 M | 26.61 M, 26.77 M* |
| Web, main-thread script ms per second (headless Chrome, ANGLE Metal, ~60 client frames a second) | 254, 334 | 265, 329 | 285, 328 | 324, 318 | 322, 325 |

Run-to-run spread: about ±0.3% on the Mac, about ±5% on the web (the first
web repetition drifted upward through its arms in run order). No arm is
distinguishable from another at that resolution. (*) a stray client ran
beside it.

**Per source, from the self-meter** (exact counts per frame, priced at the
machine's measured costs). Mac: a clock read 13.2 ns, a hook 0.45 ns, a byte
2.4 ns. Web: `performance.now()` 88 ns, a hook 1.0 ns, a byte 5.1 ns.

| source | Mac hooks/frame | Mac clock reads/frame | Mac us/frame | web hooks/frame | web clock reads/frame | web us/frame |
| --- | --- | --- | --- | --- | --- | --- |
| long_frame (on by default on the web only) | 339 | 336 | 4.59 | 291 | 288 | 25.5 |
| task_runner | 86 | 0 | 0.04 | 73 | 0 | 0.08 |
| every other source, steady play | 0 | 0 | 0 | 0 | 0 | 0 |
| **default ON total** | | | ~0.05 | | | ~25.6 |
| runtime OFF | a branch per hook site evaluated (~425 a frame) | 0 | < 0.2 (inferred) | | 0 | < 0.5 (inferred) |
| compiled OUT | -- | -- | 0 | -- | -- | 0 |

long_frame's clock reads around every task step (about 145 steps a frame idle
in the world) are essentially all of telemetry's per-frame cost on the web.
Since stage 3d a step's end is the next sibling step's start within a pass
(one read a step where the steps chain), and the frame reset zeroes about a
quarter of what it did; the event's content is unchanged. Measured from the
counts, in the world:

| | clock reads/frame before | after | us/frame before | after |
| --- | --- | --- | --- | --- |
| Mac (every source on) | 336 | 260 | 4.59 | 3.55 |
| web (defaults) | 288 | 215 | 25.5 | 18.8 |

The chain does not reach across a pass boundary (what runs between passes --
the IO processing -- must not be charged to a task), and the main queue runs
one step a pass, so about a quarter of the reads go, not half.

**Android** (Moto X, armv7, at `dc03af071`). Launcher configuration:
`--gles3-zbuffer`, kind 12, plugins off. Varrock, 12 s standing then 12 s
walking. Four arms alternated, 3 repetitions each. The figures are
frame-thread CPU from simpleperf, as ms per frame at the measured 20.6 ms
interval:

| | ON | runtime OFF | compiled OUT | every source ON |
| --- | --- | --- | --- | --- |
| standing, mean [reps] | 12.76 [13.73, 13.81, 10.74] | 12.87 [12.93, 12.09, 13.58] | 12.32 [12.62, 11.58, 12.78] | 12.25 [12.79, 13.16, 10.80] |
| walking, mean [reps] | 12.14 [12.66, 12.39, 11.36] | 12.13 [12.52, 11.56, 12.32] | 11.70 [11.87, 11.39, 11.85] | 11.88 [12.10, 11.61, 11.93] |

The self-meter priced these runs at the phone's own costs: a clock read
556-1058 ns, a hook 4.4-6.9 ns, a byte 176-191 ns. On those costs, the
defaults cost 0.36-0.47 us a frame, nearly all of it task_runner's ~60
hooks. Every source on costs 101-190 us a frame, nearly all of it
long_frame (~285 hooks and ~180 clock reads a frame). Launch-to-launch spread
is up to 3 ms, larger than any difference between the arms. ON and runtime
OFF run the same binary and read the same. Compiled OUT is a different binary
and came out ~0.4 ms lower in both phases, about 1000 times what the meter
accounts for. That reads as code layout or noise at n=3, not as the cost of
the hooks (inferred, not proven). Turning long_frame on by default on
Android would cost about 0.1-0.2 ms a frame.

## Consumers

Lines other tools parse, unchanged byte for byte (with the source on, which
is the default for each one a tool reads unasked): `uitree:` / `scan_meter:`
(tools/scan_meter_gate.sh, `make -C src check-scan-meter`), `world_swap:`,
`world_job:`, `rebuild_after:`, `rebuild_marks:`, `io_budget:`,
`es2_frame:` / `es3_frame:`, `pacer:`, `torimem:`,
`queue_contract:`, the boot report. The black box's event names, fields,
triggers, batching, caps and rate limits, and io_server's `/telemetry` route,
are unchanged; the page now also tells the client's self-meter what it posted.

## The static world's windows

A rebuild's static world reaches a GPU renderer as zones (render/torirs_render.h,
3rd/trspk/core/trspk_zone.h); a zone the renderer holds at a coordinate of the
next window is kept, not sent again, when the reuse rules over the two builds'
inputs allow it (WorldZoneFacts_Reusable, as RuneLite's canReuse; no content
hash since 49f4a09dc9). Two sides say one line each a window presented:

- **The scene's** (`world_emit`, web_events; src/render/torirs_frame.c), what
  the frame handed the renderer since the previous present: `zones` begun,
  `adds` (their records), `drops`, `kept` (ZONE_KEEPs), `rebinds` (the kept
  zones' records re-bound to the new scene's elements), `keep_fallbacks`
  (zones the rules would have kept and were sent after all: a stage's keep
  whose drawn zone went before the adoption, or one whose records did not
  match the drawn zone's), `rule_refused` (zones held at a coordinate of the
  next window that the reuse rule refused, or had no facts to judge) and
  `dirty_refused` (refused as dirty -- a varp re-placed a multiloc about it --
  or an add lost). A present's own drops (the zones the window did not keep)
  follow it and are counted into the next line. `what: clear | reset` on a
  WORLD_CLEAR.
- **The renderer's** (`gpu_zone_window` on WebGL2 / WebGL1; `es3_zone:` /
  `es2_zone:` / `gl3_zone:` / `d3d9_zone:` lines under rebuild_timing, the
  only form on the Android lanes; one formatter for all,
  3rd/trspk/core/trspk_zone_lane.c), `what: present` then `what: whole`:
  `zones` in the window, `uploaded` (on the GPU at the present), `fresh`
  (sent for it), `kept` and `kept_bytes` (kept, and the bytes their buffers
  hold: nothing baked or uploaded for them; `kept_kb` in the lines), `uploads`
  and `bytes` (the zones uploaded for it before the present, or after it for
  "whole"), `frames` (from the first ZONE_BEGIN after the previous present
  to the present, or from the present to whole); since the previous line
  (a present's counts are the stage's, a whole's the replace path's) the
  buffers the zones took -- `made` (a new GPU buffer: glBufferData /
  CreateVertexBuffer), `reused` (off the free list), of them `reused_up` (a
  class larger, TRSPK_ZONE_CLASS_UP), `premade` (made ahead onto the free
  list in idle frames) -- and `chunked` (zone bakes that spanned
  more than one frame step, THE CHUNKED BAKE); and `pool_mb` (`gpu_mb` in the
  lines: the zones' and the free list's GPU buffers, and on the ES3 lanes the
  static group's pages). A stage's `gpu_stage_prepared` counts its pending
  zones (sent, not kept). Under rebuild_timing the ES lanes also print one
  `es3_pool: made kb= us= frame= pool_mb=` / `es2_pool: made ...` line a
  buffer made (what one creation cost), `es3_pool: deleted` a buffer deleted,
  and on Android `es3_pool: refused {json}` / `es2_pool: refused` where the
  web sends `gpu_world_alloc {ok:0}`. The per-rebuild `world_job_summary`
  does not carry these: they are the renderer's, per window.

`TORIRS_ZONE_REUSE=0` (behaviour, not a source) keeps nothing: every window is
sent whole, as before the keys -- the comparison arm.

`TORIRS_ZONE_REUSE_CHECK=1` (behaviour, stderr) compares every keep against
what would have been sent, aborts on a difference, and prints one `zone reuse
check:` line per present. Under rebuild_timing each build prints `zone_facts:
base=x,z kind= pool= safe=n/169 unsafe_large= unsafe_edge= missing_loc=
missing_seq= missing_texture=`. `TORIRS_ZONE_FACTS_DEBUG=1` (stderr) names
every mark.

## World rebuilds: why staged or not, and what it cost

A background rebuild builds the next scene beside the drawn one (the stage)
unless the decision refuses it, in which case the commit builds it in place
in one long frame (src/app/app_world_job.c; the rule is
`WorldRebuildJob_StageDecide`, engine/world_builder/world_rebuild_job.h).
Three events on the web (web_events, long_frame), and the same as
`world_job:` / `world_job_summary:` lines natively under rebuild_timing /
TORIRS_LONG_FRAME_LOG:

- **`world_job_stage`** (web_events), one per decision: `at` (`start` --
  the REBUILD, which also chooses threaded or inline; `gathered` -- the
  inline build's, after its gather; `built` -- the threaded one's, once the
  worker says the real size), `outcome` (`staged` | `in_place`), `gate`
  (`fits`, or the one that refused: `config` = `[memory] world_stage_mb=0`,
  `elements` = the scene's element id space, `heap` = the heap's fixed
  budget, `device` = Android's device rule), `threaded` and `thread_why`
  (empty when threaded; else `would_not_fit`, `disabled_env`,
  `disabled_setting`, `no_worker_service`, `unsupported_dat1`,
  `not_admitted` -- no worker thread, frame-locked, a worker lost, or no
  room -- or, once a threaded conversation was abandoned, its reason: `lost
  its thread`, ...), `low_memory` and `low_memory_why`
  (TORIRS_LOW_MEMORY / _WHY). The elements gate: `el_live`, `el_estimate`,
  `el_headroom`, `el_limit`. The heap gate: `heap_mb` (the heap in use it
  decided on: `heap_tracked_mb`, the memory tree's process total, or on the
  web `heap_brk_mb`, the allocator's break -- holes and untracked blocks
  included -- when that is higher), `heap_budget_mb` (the page's
  reservation; 0: no fixed budget, not asked), `heap_margin_mb` (64, 128 in
  low memory), `heap_need_mb` (the second scene's CPU bytes:
  `el_estimate` x `heap_b_per_el`, which is `measured` from this session's
  staged rebuilds or the `seed`). The GPU, reported and never
  refused on: `gpu_mb` (the drawn zones' filled bytes), `gpu_need_max_mb`
  (the stage if no zone were kept), `gpu_cap_mb` and `gpu_cap` (what set it:
  `lane_two_scenes`, `lane_low_memory`, `env` = TORIRS_GPU_WORLD_CAP_MB,
  `none`), `prebake` (`whole` when that upper bound fits the cap, else
  `part`: the renderer prebakes new zones up to the cap and bakes the rest
  after the present), `device_cap_mb`. Replaces `world_job_stage {crowded}`
  and `world_job_stage_refused {heap_mb, reserve_mb, need_mb}` (whose
  names meant GPU in use / GPU cap / need whenever a GPU cap was set).
- **`long_frame`** (long_frame) inside a rebuild's window -- the job's frames
  from its start to its present and 10 after -- is sent for every frame
  whose own work is over 16.7 ms (not only past the long-frame threshold),
  at most 40 a window and 600 a session on a budget of its own, with `rbw`:
  `before` (the job pending), `commit` (the swap and the finish, or a
  cancel) or `after`.
- **`world_job_summary`** (long_frame), ONE per rebuild when its window ends:
  `zone`, `end` (`committed` | `cancelled`), `outcome`, `gate` (`other`:
  built in place for a reason no gate names -- the worker refused the
  scene's size, the store lacked a record), `threaded`, `thread_why`, `swap`
  (`prepared`, `nothing_staged`, `forced_window` -- the window full or the
  local player off the drawn scene -- or `forced_rig`; no clock forces a
  swap: `forced_deadline` went 2026-12-14, the owner's "it should just
  finish when it finishes") and `prep_frames`, `frames`
  (the job's start to its present, the commit frame included) and `ms`,
  `after` (frames counted after it), `over16` (frames over 16.7 ms of work in
  the whole window) with `over16_before` / `over16_after` (the rest is the
  commit frame), `commit_ms`, `worst_ms` / `worst_at` / `worst_ph` /
  `worst_ph_ms` (the longest frame, where it fell and its top phase),
  `heap_start_mb` / `heap_peak_mb` (tracked; the peak includes the moment
  both scenes are resident, just before the commit frees the old one),
  `gpu_start_mb` / `gpu_peak_mb` (the zones' filled bytes), `restarts` and
  `sent` (the window's long_frame events). A job that begins inside the
  previous one's 10 frames after closes that window early, and its summary
  then names the new job's zone.

`TORIRS_LONG_FRAME_OVER_MS=<ms>` (behaviour of the long_frame source, not an
alias) also sends every frame over that much work outside a rebuild, at the
ordinary rate and cap: the switch for measuring a loc-change burst.

### Low memory mode

The page's `mem_class` event (src/web/torirs_host.js, once per boot when the
heap is reserved) says whether low memory mode is on and why: `low_memory`,
`why` (the sentence the console prints and the Status page's "Memory class"
row shows), and `source`, one of `url` (`?lowmem=1|0`), `user_on` /
`user_off` (the player's toggle: the device check or the Account page;
Android sets TORIRS_LOW_MEMORY from its own setting and records no
mem_class), `declined` (the device check suggested it and the player cleared
the box), `previous_death` (nobody chose, and a session here died of memory)
or `default` (off). Also `user`, `user_suggested` (the suggestion the
player's choice answered), `device_memory_gb`, the kept death (`sticky_why`,
`sticky_at`, `sticky_clean`), the previous session's `previous_death` /
`previous_death_detail`, and the heap and renderer it booted with. Being a
phone never sets it (2026-12-14). The device check's `device_check` event
(`verdict: ok`) carries `suggested.low_memory` (the reason it suggested low
memory mode, or null) and `low_memory: {shown, recorded}` (what the box began
as; `on`, `off` or null for nothing written).

## Not ported

Listed with the reason, for the owner to decide:

- **The debug traces' and dumps' own lines.** Their switches are the
  module's (`debug_trace`, `exit_dump`: a family comes on when one of its
  variables is set, and the master turns it off), but each trace still prints
  its own narration (TORIRS_LOG / TORIRS_REPORT / fprintf) where it was:
  ~150 developer traces with no consumer and no format worth a source each.
  The replay digest and checkpoint traces (TORIRS_REPLAY_*), the memtrace
  build's parameters, and the server and tool processes' own traces are not
  telemetry and were left alone.
- **CS2VM2_PROFILING's counting and TASK_PROFILING's clocks.** Compile-time
  builds whose switches are already the module's sources (`cs2_profile`,
  `task_profile`); their counting is the build's.

## Profiling builds

Three sources exist only in a build of their own, because their mechanism
cannot be a runtime switch at an acceptable cost; inside that build the
source's bit, the self-meter and the one output path are the module's (on by
default there; `TORIRS_TELEMETRY_OFF=<name>` silences one, the master all),
their lines are byte for byte what they printed before the port, and with
`make TELEMETRY=0` none of it exists (the makefile refuses the pair).

| build | source | why it stays a build | inside it |
| --- | --- | --- | --- |
| `BAKE_PROFILING=1` | `bake_profile` | A clock read around every record baked (17,885 on the osrs243 login build, ~19,500 in Varrock) and every upload, ~380 KB of capture rows (4,096 x 92 B), a web export: the owner's rule (profiling compiled out, one line a site) over a branch per record in every build. | 3rd/trspk cannot include the module: the host's `backend.prof_on` (src/render/trspk_bake_telemetry.h), asked once a frame, says whether the source is on and hands the meter the hooks and clock reads the profile counted; `backend.report` is the source's line (natively) or event (web). Off: no clock read, nothing recorded, an open capture dropped. |
| `MEMCPY_PROFILE=1` (Android) | `memcpy_profile` | It is `-Wl,--wrap=memcpy`: every copy in the client goes through it. | The note tests the source's bit and counts a hook; the 600-frame dump is `TORI_TELEM_LINE`. |
| `HELPER_PROFILE=1` (armeabi-v7a) | `helper_profile` | It replaces the run-time library's divide helpers and strcmp (perf/helper_profile_arm.S, assembled and linked by the makefile). | As above; nothing on its path divides or compares strings. |

`make -C src test-memcpy-profile` checks the memcpy and helper lines against
the pre-port output (perf/test/memcpy_profile_golden.txt). `make -C src
test-trspk-bake-profile` runs the bake scheduler's tests in a profiling build
and checks the reports against the pre-port ones.

## Gates

- `make -C src test-telemetry`: the module, built with and without
  (`TORIRS_TELEMETRY=0`).
- `make -C src check-telemetry` (`tools/telemetry_audit.py`): every source
  has a row here, every alias is named here, no alias is read with getenv
  outside the module, no ported line is printed around it, and the page
  signal is used only for events the page acts on.
- `tools/telemetry_symbols_audit.py <objdir of a TELEMETRY=0 build>`: no
  object on the frame path refers to the module.
