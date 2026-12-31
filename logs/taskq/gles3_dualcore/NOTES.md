# gles3-dualcore: the GLES3 painter on the dual-core lane, 2026-12-03

Branch `gles3-dualcore` (on v3 9d9d47602): c392a9015 (ES3 bake assert order), 94095c808 (the feature),
then the docs commit. [M] measured, [R] read in the code, [I] inferred. Drivers, logs, captures:
build/es3dc_private/ (emu.py, arm.sh, abshots.sh, route.sh, kab.sh, cmpab.py; phone/ perf.py, pp.py,
route_phone.py, batch1.sh, batch2.sh; shots/, logcat_*.txt).

## Design

What was renderer-specific in the GLES2 lane (platform_androidarmv7_renderer_opengles2_dualcore.c,
1,368 lines) was ten calls: the core's frame begin/commands/end/prefill, its execute, its prefetch, its
scene/kernel/pick fields, its stage-source pointer, poses_prepared and the reprojected counter. Everything
else -- the worker thread and its wake/join, the scratch view, the feed translation and dispatch cursor,
the claims and hand-off (through the stage arena), the spin/wfe waits, the crash breadcrumbs and SIGSEGV
walk, the kernel-knob A/B table, the debug line -- never touched the renderer. So:

- `platform_androidarmv7_renderer_dualcore.{c,h}`: the lane, whole, renderer-independent.
  `struct ToriPlatformAndroid_Renderer_DualCore_Ops` is the renderer's side (all members required,
  asserted at New). `_Begin3D` / `_Take` are what an adapter's stage source forwards to; `_Take` fills a
  `..._ModelStage`, the fields ES2ModelStage and ES3ModelStage both have.
- `platform_androidarmv7_renderer_opengles2_dualcore.{c,h}`: the GLES2 adapter (painter + depth ops,
  `ES2ModelStageSource`). Its public API is unchanged, so main and every tool that named it still do.
- `platform_androidarmv7_renderer_opengles3_dualcore.{c,h}`: the GLES3 adapter, the same page with ES3
  names, painter only (asserts `!renderer->zbuffer`, which also refuses the OSRS kinds).
- `platform_androidarmv7_renderer_opengles2_dualcore_stage.{c,h}`: the stage and arena, UNCHANGED and
  shared. It was already GL-free; the "GLES2" in its name is history. Renaming it touches the stage test,
  tools/perf/model_chain*.{mk,c} and ~12 perf scripts; left for a separate pass.
- ES3 already had the hook: `ES3ModelStageSource` in es3_core.h and a consumer in `es3p_draw_model`
  identical to es2p_draw_model's (take before any early return, the staged branch, assert(stage.sorted)).
  Added: `es3p_render_frame_prefill` (the painter's RenderFrame now calls it too) and
  `ToriPlatformAndroid_Renderer_GLES3_Core`.

Ordering: the same contract as ANDROID-GLES2-002, by the same code (docs/platform_quirks.md
ANDROID-GLES3-DUALCORE-001). Worker woken from begin_3d (after the frame's scene events); poses prepared
by the frame bus on the draw thread before a command is published (prepare_gpu_poses; both cores apply
animations resolved, so the worker never writes a model); results/orders release->acquire; joined
before ToriRS_FrameEnd and before the prefill bake.

## The switch

- `--gles3-dualcore` (kind 11). `--gles2-dualcore(-zbuffer)` unchanged. Layering fixed on the way:
  `--gles2` / `--gles2-dualcore` now clear a manifest's `--gles3` (the launch tries GLES3 first, so a
  command-line --gles2 used to lose to a manifest --gles3), and every flag that turns GLES3 off turns its
  dual-core off.
- Launcher players: device option 37 `RS_CS2_DEVICEOPTION_DUAL_CORE` (persisted, 0/1, default 0),
  `TORIRS_DISPLAY_DUAL_CORE` for plugins (Lua `dual_core`), and a Client Settings toggle "Dual-core
  renderer" shown only while kind 3 or 11 draws. main reads the option every frame
  (`gles2_dualcore_follow` / `gles3_dualcore_follow`) and wraps or unwraps the RUNNING renderer between
  two frames -- the lane does not own the renderer, so no restart. The saved renderer pick is untouched;
  the two compose: pick 12 (kind 11) + 37=1 boots the GLES3 painter on two cores with no flag [M, emulator,
  logcat_L11].
- Not the Worker thread setting (option 38, 9d9d47602): that is the platform worker (rebuilds,
  decompression). They meet in one place: while a world rebuild runs on the platform worker the lane
  draws inline (below), so with the Worker thread off the lane is never held.

## Sharing the second core with the threaded world rebuild

main sets `ToriPlatformAndroid_Renderer_DualCore_SetHold(lane, WorldRebuildJob_Threaded(job))` every
frame: while a rebuild runs through the threaded implementation, the lane draws inline and its worker
sleeps on its condvar. `<P>_HOLD=0` ignores it (the A/B arm). Default: honoured.

Moto X [M] (kind 11, dual-core on, v3 9d9d47602 with the pacer and supersede fixes; Lumbridge -> Varrock,
one threaded background rebuild per arm; the later teleports in each route did not start one):
hold (default) window max frame 361 ms, tasks_done 5.95 s, 225 frames drawn held; HOLD=0 window max
275 ms, tasks_done 4.99 s. "pacer: cannot hold" never printed in either. n=1 each: NO VERDICT on the
hold. It stays on by default because it is the conservative arm (a held frame is exactly the
single-thread frame), not because it measured better; the next step is 5+ rebuilds per arm.

Emulator (Android 12, 2 vCPU, OPT=1, kind 11, threaded rebuilds, 3-4 per arm) [M]: inline / dual
HOLD=0 / dual hold -- tasks_done 150-262 / 124-205 / 182-657 ms, swap 653-767 / 378-658 / 432-936 ms,
worst window frame 24-34 / 26-64 / 23-37 ms. The stage worker there costs 0.5-0.9 ms/frame of CPU (the
host's cores are fast), so the emulator cannot show contention: inconclusive, by construction.
Phone: see below.

## Emulator correctness [M]

AVD Pixel_3a_API_31_arm64-v8a, headless, -cores 2, -gpu swiftshader_indirect: the client's GL is
"OpenGL ES 3.1 (ANGLE 2.1.1 ...) Android Emulator OpenGL ES Translator" (ANGLE on SwiftShader).
- OPT=0 (asserts live), kind 11 --gles3-dualcore: first run aborted in es3_bake_ordered_fast
  (assert(full_model) before the unordered-run test; not the lane's -- every OPT=0 GLES3 painter build
  did it). Fixed (c392a9015). After: Lumbridge, ~1,270 models/frame, desyncs 0, exhausted-frames 0,
  reprojected 0, 31% of models staged by the draw.
- Pictures, one launch, `TORIRS_GLES3_DUALCORE_ENABLED_AB=1` (dual and inline alternate every 300
  frames), Varrock square, captures 2 s after each switch, pixels that move inside a 1-s pair left out
  (and the minimap): dual period 1 vs inline period 2 = 0 differing px of 2,224,468. Over 12 periods
  the only recurring difference is a tree at the left edge whose foliage moves in BOTH arms (dual 7,
  inline 10) -- its own animation. Two separate launches could not be compared: the dual launch came up
  with the navigation bar shown (a 2088x1014 surface), which is the reason for the in-launch A/B.
- kind 3 --gles2-dualcore, same method: desyncs 0, reprojected 0; cross-arm differences (76 px, periods 3
  vs 4) no larger than same-arm ones (inline 2 vs 4: 7,950 px, NPCs).
- Launcher path: no flag, preferences 36=12 37=1 -> "gles3-dualcore: worker started", dual frames.
- Sanitizer: not run on the device lane (see the report).

## Recipe

    # lib (branch worktree or main tree, private objdir)
    make -C src -j10 PLATFORM=android ANDROID_ABI=arm64-v8a OPT=0 PLATFORM_OBJ_BASE=build_es3dc_private_a64 \
        PLATFORM_TARGET=$PWD/build/es3dc_private/libtorirs_a64_dbg.so $PWD/build/es3dc_private/libtorirs_a64_dbg.so
    build/es3dc_private/install.sh <lib>      # emulator-5562 only; jniLibs restored (refuses if it changed)
    # server
    (cd src && TORIRSSERVER_SAVES=$PWD/../build/es3dc_private/saves TORIRSSERVER_STAFF_LEVEL=2 \
        ./build_es3dc_srv_opt/torirsserver 45917 --rev osrs243 --dev)
    # emulator: ~/Library/Android/sdk/emulator/emulator -avd Pixel_3a_API_31_arm64-v8a -no-window -no-audio \
    #   -no-boot-anim -no-snapshot-save -gpu swiftshader_indirect -port 5562 -cores 2 ; adb root
    build/es3dc_private/abshots.sh <tag> <acct> --gles3-dualcore TORIRS_GLES3_DUALCORE_DEBUG=1 TORIRS_GLES3_DUALCORE_ENABLED_AB=1
    python3 build/es3dc_private/cmpab.py <tag>
    build/es3dc_private/emu.py prefs 12 1     # saved pick kind 11 + Dual-core, then launch with flag '-'

Read the lane: `<P>_DEBUG=1` -> `gles3-dualcore: arm <dual|inline|-> ... draw-cpu X worker-cpu Y ms/frame |
frames dual held taken claimed-by-draw ... desyncs exhausted-frames reprojected ... draw-stall`.

## Moto X numbers [M] (XT1060, dev app, branch lib armv7 OPT=1, local server, TORIRS_DEVICE_CHECK_FPS=999)

Dual-core, one launch, `<P>_ENABLED_AB=1`, Varrock square standing, frame-thread CPU from the lane's
own per-thread clock (`draw-cpu`, which INCLUDES the draw's spin-wait), boot/welcome/teleport periods
dropped (build/es3dc_private/phone/logs/s11.txt, s3.txt):

| kind | dual draw-cpu | inline draw-cpu | worker (other core) | draw-stall |
|---|---|---|---|---|
| 11 GLES3 painter | 16.00 (15.63-16.60, 7 periods) | 17.29 (17.07-17.48, 5) | 3.12 | 0.21 |
| 3 GLES2 painter | 17.09 (16.48-19.74, 8) | 18.46 (18.14-18.79, 7) | 3.12 | 0.27 |

-1.3 / -1.4 ms on the frame thread (7.5%) for +3.1 ms on the second core, the same on both renderers:
the lane is one code. desyncs 0, reprojected 0 on every line.

Depth pair, one perf.py launch each (stand 12 s / walk 12 s, thread ms/s over the swap cadence):
k12 13.7 / 14.9 ms/frame, k4 13.5 / 14.3.

## "Why is GLES2 faster than GLES3?"

On the numbers there is no consistent gap, so the question's premise does not hold today:
- Painters: this morning k3 21.5 / k11 17.2 (Varrock, k3 stuck at a 33 ms pacer), 15.2 / 15.0
  (Lumbridge); today in my runs inline k3 18.46 / k11 17.29 (Varrock, separate launches). GLES3 is level
  or FASTER, never slower. [M]
- Depth: this morning k4 14.9 / k12 13.8 (Varrock), 13.4 / 15.2 (Lumbridge); today k4 13.5 / k12 13.7
  standing, 14.3 / 14.9 walking. Within launch-to-launch noise (two launches of one binary differ by
  more than a millisecond on this phone, gles2-dualcore-lane notes). [M]
- Not done: the brief asked for repeated interleaved runs per pair (x3). I got one of each pair in this
  slot (the first batch lost ten minutes to a server without its JS5 cache). The pair runs above are
  single launches; only the dual/inline comparison is interleaved.
- What IS slower is kind 20 (Post-TFA, 35-37 ms) -- a different renderer (its own 16+32 B vertex,
  two-pass and projector streams), not "GLES3".

Structural differences that exist, read in the code [R], and what the profile says about them:
- World vertex: the GLES2 renderers bake TRSPK_VertexGLES2V16 (16 B: int16 xyz + atlas tile, RGBA8,
  s3.11 texcoord; ccb894626). The GLES3 painter and depth renderers still bake TRSPK_VertexGLES2Os1
  (28 B: float xyz, RGBA8, float uv, four bytes of tile/anim). That is 1.75x the bytes for every
  baked vertex, uploaded build page and actor frame-stream vertex.
- Indices: the GLES3 painter draws a world build where it was baked with 32-bit indices
  (es3p_push_indexed: three u32 per sorted face per frame); the GLES2 painter copies entries into a
  resident ring and indexes it with u16 (gles2 painter's hot ring), half the index bytes.
- The profile does not show either as a cost that matters: k12 vs k4 standing, the renderer-specific
  symbols are a few percent each (k12 es3_zbuffer_queue_opaque 2.6%; k4 es2_bake_pose_vertices 2.4% +
  trspk_toridraw_bake_face_impl 1.7% + es2z_draw_model 1.5%) under a shared pipeline (emit_walk_node
  ~5%, ToriRS_FrameNextCommand 3.6-4.5%, painter_collect_visible_depth 3.1%, the UI tree ~10%). The
  frame is the shared CPU pipeline, as the September profiles found for GLES2 alone.
- 16-byte vertex on ES3: the vertex16 branch did it for the Post-TFA ES3 vertex (logs/taskq/vertex16);
  for the os1 painter/depth path it is the GLES2V16 encoder (`trspk_toridraw_gles2v16_untextured_words`)
  plus the ES3 attribute setup (glVertexAttribIPointer or normalized shorts) and the shader's
  position/texcoord decode. Contained, but with no measured gap to close I did not do it.

## Still open
- Interleaved x3 pair runs (k3/k11, k4/k12) on the phone, standing AND walking, for a real answer
  with spreads; Lumbridge as well as Varrock.
- Hold vs HOLD=0 with 5+ rebuilds per arm.
- Saved-setting runtime toggle driven through the Client Settings page on a device (the plumbing is
  unit-tested in client_settings_test and the launcher boot path was proven on the emulator).
- TSan of the stage test on the host: the instrumented binary segfaults at start with no report
  (build/es3dc_private/gate/b_tsan.log) -- probably the uninstrumented aarch64 assembly objects; not
  chased.
