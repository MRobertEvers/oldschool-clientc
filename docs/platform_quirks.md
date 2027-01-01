# Platform quirks and contracts

This is the authoritative registry for behavior that differs by host, compiler,
window system, renderer, or browser runtime. Add or update an entry here in the
same change that introduces a platform exception. A platform quirk documented
only in a backend source comment or a renderer guide is not registered.

[`src/platform/platform.mk`](../src/platform/platform.mk) is the machine-readable
source of truth for compilers, sources, flags, outputs, and link dependencies.
This document records the behavior those declarations protect and the reason it
must not be casually normalized. Implementation and test guides remain useful,
but they are subordinate to this registry and must not redefine a platform
contract:

- [Web build and runtime](web_build.md)
- [Performance harness](archive/2026-08/PERF_HARNESS.md)
- [Repository Windows toolchains](../tools/toolchain/README.md)
- [Current TRSPK layout](../3rd/trspk/README.md)

Status terms used below:

- **Contract**: intentional and required.
- **Limitation**: intentional boundary with a documented alternative.
- **Open defect**: measured incorrect or undesirable behavior still in source.
- **Resolved guardrail**: a fixed failure whose constraint must remain tested.
- **Retired**: historical code that must not guide current implementation.

## Platform matrix

`PLATFORM=native` resolves to `macos`, `linux`, or modern Windows `win64`.
Windows XP is always the explicit `win32` lane. Use an explicit target in
documentation and automation; a bare `make -C src` currently selects the first
target contributed by the included lane-check makefile rather than building
the client.

| Lane | Build | Output | Host services | Renderer selection |
|---|---|---|---|---|
| macOS | `make -C src all` or `release` | `src/torirs` | SDL2 window/input/audio, stdio cache IO | OpenGL 3 z-buffer (`--opengl3-zbuffer`) by default; `--soft3d`, `--opengl3` and the others opt out |
| Linux | `make -C src all` or `release` | `src/torirs` | SDL2 window/input/audio, stdio cache IO | OpenGL 3 z-buffer (`--opengl3-zbuffer`) by default; `--soft3d`, `--opengl3` and the others opt out |
| Modern Windows | `make -C src win64` or `win64-debug`; normally use `build_windows.ps1` | `src/torirs_win64.exe`, staged as `dist/win64/torirs.exe` | raw Win32 window/input, stdio cache IO, null audio | Direct3D 9 z-buffer (`--d3d9-zbuffer`) by default; `--soft3d` opts into GDI presentation, `--d3d9` into the D3D9 painter |
| Windows XP | `make -C src winxp` or `winxp-debug`; normally use `build_winxp.ps1` | `src/torirs.exe`, staged as `dist/win32/torirs.exe` | raw Win32 window/input, stdio cache IO, null audio | Soft3D by default; `--d3d9` / `--d3d9-zbuffer` opt into fixed-function D3D9 |
| Web | `make -C src web` or `web-debug` | `build-web/torirs.js` plus Wasm and host assets | browser SDL2, HTTP cache IO, WebAudio | WebGL 2 z-buffer (`--webgl2-zbuffer`) by default; `--soft3d`, `--webgl1` (ES2 core) and `--webgl2` (ES3 painter) opt out |

### RENDER-DEFAULT-001 - The default renderer is the lane's depth-buffer renderer

- **Rule (owner, 2026-12-13):** with no renderer flag, no manifest `arg=` naming
  one and no saved pick, a launch starts "the most modern depth buffer renderer
  appropriate for the platform": WebGL 2 z-buffer in a browser, OpenGL 3
  z-buffer on macOS and Linux, Direct3D 9 z-buffer on Windows 10/11 (that lane
  has no GL), and since 2026-12-29 OpenGL ES 3 z-buffer on Android (a device
  without ES 3 keeps the ES 2 painter). Windows XP keeps Soft3D. A headless run (`SDL_VIDEODRIVER=dummy` or `offscreen`, or
  `TORIRS_PRESENT_BMP`) keeps Soft3D: nothing is presented, and the headless
  goldens are Soft3D's.
- **Where:** `renderer_launch_lane_default` in `src/render/renderer_launch.c`,
  the one function every launch path reaches (manifests, profiles, the
  launcher, the web page, the editor's play client, tests); its test is
  `make -C src test-renderer-launch`.
- **Override:** any renderer flag on the command line or as a manifest/profile
  `arg=` (`--soft3d` restores the old default), or a pick in Client Settings.
- **Fallback:** a depth renderer that cannot start (no GL window, no context,
  WebGL 2 refused, a driver failure) falls back to Soft3D, the previous
  default -- in a browser first to WebGL 1 z-buffer, then Soft3D -- and the
  client says so on one line per step:
  `renderer: --webgl2-zbuffer would not start; falling back to --webgl1-zbuffer`.
  Every launch also prints `renderer: 6 (--d3d9-zbuffer) first, from the lane
  default ...` and `renderer: 6 (--d3d9-zbuffer) at launch ...`.
- **The web page's note of a failure** (`src/web/torirs_host.js`
  rendererMemory, localStorage `torirs.renderer_fallback`; THE RULE, owner
  2026-11-16): a GPU renderer that lost its context, aborted, drew black, or
  whose tab ended VISIBLE with no `pagehide` (a renderer-process crash or kill)
  makes every later boot start Soft3D, until the player picks a renderer in
  Client Settings or presses "Switch back" on the page's notice ("Using
  software because webgl2-zbuffer failed in the last session (why)"). A clean
  session on Soft3D does not clear it. A tab close, reload, navigation or
  browser quit fires `pagehide` and does not count; a tab discarded in the
  background ended hidden and does not count. The console says
  `torirs: renderer software: webgl2-zbuffer failed (the tab was killed); until a renderer is picked ...`.
  `RENDERER_FAILURE_ONE_STEP` in torirs_host.js (false; awaiting the owner)
  switches to one step down with expiry. Not the same mechanism as the
  start-up chain above, which only picks the next renderer when one cannot be
  created at launch.
- **The world overlay (the map editor's collision layers):** the three
  defaults -- D3D9, OpenGL 3 and WebGL 2 z-buffer -- draw END_3D's world
  overlay: translucent ground-hugging triangles after the whole world,
  depth-tested but not written, pulled toward the eye by a small bias (D3D9's
  DEPTHBIAS/SLOPESCALEDEPTHBIAS; on GL a constant 0.00002 of the depth range in
  the vertex stage plus `glPolygonOffset(-1, -1)`), with lines drawn a second
  time, faintly, where something covers them. So locs, wall tops and roofs in
  front of a collision tint cover it. The two GL lanes share one
  implementation, `src/platform/platform_gl_world_overlay.u.h`; the D3D9 one is
  `d3d9_draw_world_overlay`. Which kinds draw it is
  `ToriRS_RendererKindDrawsWorldOverlay` (render/renderer_launch.c, tested by
  `test-renderer-launch`); every other kind -- WebGL 1 z-buffer (the web's
  fallback), the painters, Soft3D, the OSRS kinds, Android -- gets the flat 2D
  overlay over the scene, as does x-ray (View menu) on any renderer.

Every `(PLATFORM, OPT, TORIDRAW_OPT, MEMTRACE, EMBED_SERVER)` flavor has a
separate object directory. Never share or manually copy object files between
lanes. Both native optimization levels link the same output name, so
`src/.last_flavor` records which flavor produced it.

Renderer flags are deliberately host-specific. A build rejects a renderer flag
it cannot honor instead of silently falling back: desktop SDL accepts
`--opengl3`, the browser accepts `--webgl1` and `--webgl2`, Android accepts
`--gles2` and `--gles3`, and Win32 accepts `--d3d9` and `--soft3d`. Keep shared
manifests platform-neutral unless they are intended for one lane only.

The exception is the software pair, `--soft3d` and `--soft3d-zbuffer`, which
every lane accepts: Soft3D needs no GPU, so each lane that offers "Software"
also offers "Software (depth buffer)" (`TORIRS_RENDERER_KIND_SOFTWARE_DEPTH`,
appended after the GLES3 entries; `RS_CS2_RENDERER_MAX` is 14). It has the GPU
depth kinds' contract -- the app collects the world as `TORIRS_WORLD_DEPTH` --
and draws it through one frame-wide z-buffer per 3D pass
(`ToriDraw_SceneZBufferBeginPass`). Either software flag clears every GPU flag
an earlier argv layer set.

`--soft3d-rszbuffer` ("Software (OSRS z-buffer)",
`TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF`, value 15, `RS_CS2_RENDERER_MAX` 15) is
the rev-241 client's own `::zbuf 1` renderer
([toridraw_rszbuffer.md](archive/2026-10/toridraw_rszbuffer.md)). It keeps the painter's world
(`TORIRS_WORLD_PAINTER`) and is offered only where the pixel format is
XRGB8888 (`renderer_built`): the client's colour-key and blend masks assume
that layout. A lane on another format refuses the flag at parse time.

### GPU-FAMILY-001 - Two shared ES cores, four named lane renderers

- **Status:** Contract
- **Applies to:** Android `--gles2` / `--gles3`, Web `--webgl1` / `--webgl2`
- **Since 2026-09-20** (`55e8f98e95`, `6f5dcd14fa`) each lane has its own copy
  of the renderer source files (`platform_androidarmv7_renderer_opengles2_*.c`
  and `_opengles3_*.c`, `platform_web_renderer_webgl1_*.c` and `_webgl2_*.c`);
  what the two lanes of a family share is `3rd/trspk/es2/` and `3rd/trspk/es3/`,
  and a fix in a renderer file has to be made in both copies. Where the text
  below says the two lanes link one core, or that a lane renderer is only
  delegations, it describes the arrangement before that split.
- **Behavior:** The OpenGL ES family is two CORES and four RENDERERS:

  | core | files | Android renderer | browser renderer |
  |---|---|---|---|
  | OpenGL ES 2.0 | `3rd/trspk/es2/` + each lane's `*_{core,ui,painter,zbuffer}.c` | `platform_androidarmv7_renderer_opengles2.c` (`--gles2`) | `platform_web_renderer_webgl1.c` (`--webgl1`) |
  | OpenGL ES 3.0 | `3rd/trspk/es3/` + each lane's `*_{core,ui,painter,zbuffer}.c` | `platform_androidarmv7_renderer_opengles3.c` (`--gles3`) | `platform_web_renderer_webgl2.c` (`--webgl2`) |

  A core makes the GL calls and knows nothing about the lane it is in: it has
  no `TORIRS_PLATFORM_WEB`, no `TORIRS_PLATFORM_ANDROID`, and it is told its
  own name (`ToriRS_ES2_New`, `ToriRS_ES3_New`) rather than deciding it.

  A lane renderer is a header and a source file of one-line delegations. It is
  the whole of the difference between two lanes that share a core: the name in
  every log line, the `ToriRS_GLClient` the context seam is asked for, the
  flag that selects it, and the `ToriRS_RendererKind` Client Settings offers.
  Its handle (`struct ToriRS_WebGL1`, `struct ToriRS_GLES3`, …) is an opaque
  type that is never defined -- it IS the core's, and only the lane file casts
  -- so a caller cannot reach past the lane into the core by accident.

  Every kind has exactly one true name, so `TORIRS_RENDERER_LABELS` is
  unconditional: `OpenGL ES 2`, `OpenGL ES 3`, `WebGL 1`, `WebGL 2`. Each lane
  offers only the kinds it can start, so no list shows a name for a renderer
  that is not there.
- **Why:** the ES2 core was one set of files linked by two lanes under one
  name, and the name it had was Android's. In a browser it logged "GLES2" and
  Client Settings offered "OpenGL ES 2" for what was running as WebGL1 --
  merely vague until the lane gained a WebGL 2 renderer to sit beside it in
  the same list, at which point it was wrong. Splitting the name without
  splitting the files would have left the same thing one `#if` further in.
- **What is NOT duplicated:** the cores, the bake pipeline, the 28-byte vertex
  (`TRSPK_VertexGLES2Os1`), the atlas, the pose tables, every TRSPK helper. A fix
  to a bake still lands on all four renderers at once.
- **Verification:** `make -C src lane-check PLATFORM=web` requires the ES2 and
  ES3 core sources plus `platform_web_renderer_webgl1.c` and
  `platform_web_renderer_webgl2.c`, and FORBIDS `platform_androidarmv7_renderer_opengles2.c` and
  `platform_androidarmv7_renderer_opengles3.c`; `PLATFORM=android` requires the mirror image.
  That is what keeps a phone's renderer out of a tab under the wrong name.
  Both lanes run `tools/webgl_lane_audit.py` over the cores.
- **Sources:** [`3rd/trspk/es2/trspk_es2.h`](../3rd/trspk/es2/trspk_es2.h),
  [`3rd/trspk/es3/trspk_es3.h`](../3rd/trspk/es3/trspk_es3.h),
  [`src/platform/platform_web_renderer_webgl1.h`](../src/platform/platform_web_renderer_webgl1.h),
  [`src/platform/platform_androidarmv7_renderer_opengles3.h`](../src/platform/platform_androidarmv7_renderer_opengles3.h),
  [`src/render/torirs_renderer_kind.h`](../src/render/torirs_renderer_kind.h),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk)

### ANDROID-GLES3-001 - Android can run the ES 3.0 core too

- **Status:** Contract
- **Applies to:** Android `--gles3` / `--gles3-zbuffer`
- **Behavior:** The Android lane builds both ES cores and offers both
  renderers. The lane started with `--gles2` until 2026-12-03; `--gles3` selects the same core the browser runs as WebGL2, on an EGL context at
  client version 3 from an `EGL_OPENGL_ES3_BIT` config.
- **Why it is possible:** the phone this client targets is a Moto X gen 1
  (XT1060, Snapdragon S4 Pro MSM8960DT, **Adreno 320**, Android 5.1). The
  Adreno 320 is an OpenGL ES **3.0** part -- 3.1 first appears on Adreno 4xx,
  as does Vulkan. ES 2.0 was forced on the BROWSER by Chrome blacklisting the
  Krait drivers for WebGL2, not by the hardware, so the native lane was never
  bound by it. Confirm on the device with `adb shell getprop
  ro.opengles.version`: 196608 is 0x30000, ES 3.0.
- **Why the ES3 core runs here unchanged:** it is written to ES 3.0 **as
  WebGL2 exposes it**, which is a subset of what Android offers. The one place
  the two differ is `GL_TEXTURE_SWIZZLE_*`, which ES 3.0 has and WebGL2 does
  not; the core does without it (the UI fragment shader builds the font
  coverage instead), which costs Android nothing.
- **Measured since:** the GLES3 z-buffer is Android's default from 2026-12-29
  (`8e2bc36ad`, RENDER-DEFAULT-001): in a far view on the Moto X it goes about
  100 times from zone to zone where the painter goes some 600 times. A device
  without ES 3 keeps the ES 2 painter.
- **Sources:** [`src/platform/platform_androidarmv7_renderer_opengles3.h`](../src/platform/platform_androidarmv7_renderer_opengles3.h),
  [`src/platform/platform_android_gl.c`](../src/platform/platform_android_gl.c),
  [`src/platform/platform.mk`](../src/platform/platform.mk)

## Common runtime rules

### COMMON-WINDOW-001 - Resizable mode grows the render canvas

- **Status:** Contract
- **Applies to:** All interactive lanes
- **Behavior:** Fixed mode pins the client canvas to its fixed-frame dimensions
  and letterboxes it inside a larger OS window. Resizable mode makes the canvas
  follow the window, subject to the 765x503 minimum. A fixed-mode round trip
  remembers and restores the last resizable size. Resize events are coalesced
  once per frame.
- **Reason:** The pixel buffer and UI layout need one authoritative size. Code
  must not assume that a resize is presentation scaling only; this distinction
  is especially expensive for Soft3D.
- **Sources:** [`src/main.c`](../src/main.c),
  [`src/platform/platform_sdl2.c`](../src/platform/platform_sdl2.c),
  [`src/platform/platform_win32gdi.c`](../src/platform/platform_win32gdi.c)

### COMMON-WINDOW-002 - Fixed cache chrome measurement must converge

- **Status:** Resolved guardrail
- **Applies to:** Interactive lanes using cache-owned fixed-mode chrome
- **Behavior:** Fixed mode keeps the classic game frame at
  `APP_CANVAS_MIN_W` and adds only the measured right popout strip to the total
  canvas. A strip candidate must be fixed-width (`width_mode=0`), parent-height
  (`height_mode=1`), right-anchored (`x_mode=2`), nearly full-height, and end at
  the current canvas right edge. The host surface is resized only when that
  converged total changes.
- **Failure mode:** A mounted interface root can start at a positive X and fill
  the remaining width. Treating that fill-width root as the strip created a
  positive feedback loop: 765x503 became 1472x503, then 2179x503, then kept
  growing. Windows consequently recreated an ever-larger GDI DIB or D3D9
  viewport every frame, producing Soft3D flicker and lag in both render modes;
  `surface_sync` alone grew to roughly 26 ms in the captured failure.
- **Verification:** With `TORIRS_RESIZE_DEBUG=1`, the packed revision-239 fixed
  scene settles once at 807x503 for its 42-pixel strip. It must not print a
  resize every frame; steady `surface_sync` p95 should be effectively zero.
- **Sources:** [`src/app.c`](../src/app.c), [`src/main.c`](../src/main.c)

### COMMON-WINDOW-003 - The plugin pane grows the window only where it can

- **Status:** Contract
- **Applies to:** SDL (macOS, Linux) and Win32 attached plugin chrome
- **Behavior:** Opening the rail or a page reserves its points at the window's
  trailing edge. The window is widened by that amount only when the frame is
  the user's (not maximised, zoomed, or fullscreen) and the display it sits on
  has the room: in place, or after sliding the window left by exactly the
  overhang when there is room on that side. Otherwise the pane opens inside
  the current frame and the game area gives up the width -- unless that would
  take the game area below its floor (the window minimum), where the window
  grows off the display instead, since a game scaled down beside its own
  plugin page is the worse outcome. Close gives back exactly what was grown,
  never below the canvas floor plus the rail, never moves the window back, and
  does nothing while the frame is maximised. A pane that changed inside the
  frame relayouts the canvas itself (the SDL pump pushes
  `TORIRS_CMD_WINDOW_RESIZE` with the game area, since no `SIZE_CHANGED`
  arrives). `PlatformWindow_SetWindowSize` and the fixed-mode snap size the
  game area and keep the pane's points beside it, and neither touches a
  maximised window.
- **Failure mode:** The SDL backend grew the window unconditionally: a
  maximised window on macOS jumped out of maximised every time the plugin tab
  or the fixed-mode plugin strip opened (Cocoa treats a programmatic resize of
  a zoomed window as un-zooming it), and a windowed client near the screen's
  right edge hung its 360-point page off the display. The backend also reset
  the pane to a hardcoded 48-point rail on Close while the executors open the
  rail at 40 or 42, leaving a band of window background beside the rail.
- **Verification:** `make -C src test-sdl-chrome-geometry` stages both "no
  room" and "room" with the dummy driver; `TORIRS_RESIZE_DEBUG=1` prints one
  `chrome pane:` line per decision with its reason on a real window.
- **Sources:** [`src/platform/platform_sdl2.c`](../src/platform/platform_sdl2.c),
  [`src/platform/platform_window.h`](../src/platform/platform_window.h),
  [`src/platform/test/sdl_chrome_geometry_test.c`](../src/platform/test/sdl_chrome_geometry_test.c),
  [`src/platform/platform_win32gdi.c`](../src/platform/platform_win32gdi.c)

### COMMON-CHROME-001 - Every plugin shares one persistent browser

- **Status:** Contract, for the browser-backed presentation alone. Since
  2026-12-28 (`171f8a984`, `7715a88c3`, `01a6c60bd`) the default on macOS,
  Windows, Android and the web is the native chrome over the chrome protocol
  (`docs/CHROME_PROTOCOL.md`), which has no browser; low memory mode, the map
  editor and `TORIRS_CHROME_EXECUTOR=web|browser` still use this one
- **Applies to:** Web, macOS, Win32, and Win64 plugin chrome; Linux and Android
  use the internal BUFFER fallback until they have the common browser transport
- **Behavior:** One application window owns exactly one plugin-chrome
  browser instance, one document, one persistent rail root, and zero or one
  page root. Every plugin registers a rail destination, but only the most
  recently selected plugin may build, render, or receive input for a page.
  Selecting another destination replaces that page in place. Collapse clears
  the page and reduces the browser allocation to the rail; it does not destroy,
  navigate, or recreate the browser. Only application-window shutdown
  destroys it.
- **Platform meaning:** macOS embeds one `WKWebView`; Win64 one WebView2
  controller; XP one `IWebBrowser2`/MSHTML
  ActiveX control. The Web lane owns one application iframe in one stable DOM
  mount; that iframe is the sole plugin-chrome browsing context, not one iframe
  per plugin. It must not add a nested iframe or popup. All native controls are
  children of the existing top-level application window, not auxiliary
  top-level windows.
- **Reason:** Browser creation, engine startup, stylesheet/script parse, focus,
  accessibility, and resource caches have application lifetime. A browser or
  hidden page per plugin would create unbounded process and focus state and
  would allow inactive plugins to retain UI or steal input.
- **Failure mode:** Destroying the WebView on collapse reparses the bundle and
  loses the rail/icon cache. Keeping more than one page lets stale generations
  submit input. A popout, nested/additional iframe, or auxiliary plugin window
  creates another plugin-chrome document lifetime and violates the
  single-instance guarantee.
- **Verification:** Repeated expand/collapse and cross-plugin selection must
  preserve browser object identity, keep exactly one rail, leave no nonselected
  page in the DOM, and never leak rail/page input into the game. Use
  `make -C src test-chrome-browser-exec` and the Web DOM/layout tests. The
  internal BUFFER fallback is not accepted as verification of this
  browser-backed contract.
- **Sources:** [`docs/archive/2026-08/chrome_executors.md`](archive/2026-08/chrome_executors.md),
  [`src/ui/torirs_chrome_exec.h`](../src/ui/torirs_chrome_exec.h),
  [`src/ui/torirs_chrome_rail.h`](../src/ui/torirs_chrome_rail.h),
  [`src/platform/platform_macos_webview.m`](../src/platform/platform_macos_webview.m),
  [`src/platform/platform_win32_webview2.c`](../src/platform/platform_win32_webview2.c),
  [`src/platform/platform_win32_mshtml.c`](../src/platform/platform_win32_mshtml.c)

### COMMON-CHROME-002 - Plugin chrome is retained semantic data, not plugin web content

- **Status:** Contract, for the browser-backed presentation alone: see
  COMMON-CHROME-001
- **Applies to:** Every browser-backed plugin-chrome host
- **Behavior:** Plugins publish bounded registration metadata, semantic control
  records, authored icon pixels, and retained custom-region pixels. They never
  publish HTML, JavaScript, CSS, a URL, or navigation policy. The application
  owns the local modern-OSRS bundle and reduces `rail.snapshot`,
  `page.snapshot`, and `page.delta` messages into one retained DOM tree. Result
  intents return through bounded nonblocking queues and are validated again on
  the frame thread. Rail selection carries the snapshot generation; widget
  input and custom frames carry page generation and widget serial.
- **Security boundary:** Embedded hosts may load only application-packaged
  bundle files and locally staged host-owned bitmap resources. They reject
  external navigation, network loads, new windows, downloads, permissions, and
  arbitrary plugin filesystem paths. The Web host follows the same content and
  ownership boundary inside its sole application-owned plugin-chrome iframe.
- **Performance boundary:** A clean retained model emits no browser message,
  DOM walk, or bitmap upload. A changed model patches the existing selected
  page rather than recreating the browser or document. The browser retains the
  active HTML editor so model echoes do not discard its caret or composition.
- **Failure mode:** Plugin-authored markup turns the semantic ABI into an
  unbounded browser capability. Handle-only events can mutate a recycled node;
  synchronous browser calls can stall the game thread; rebuilding the document
  for a value change loses focus and repays startup cost.
- **Verification:** The host bridge tests reject stale generations/serials,
  unknown protocol versions, queue overflow, and nonlocal resource attempts.
  A maximum-size clean page must produce no transaction. Changing one control
  must preserve neighboring DOM nodes and focused-editor state.
- **Sources:** [`src/plugin_chrome/HOST_BRIDGE.md`](../src/plugin_chrome/HOST_BRIDGE.md),
  [`src/plugin/torirs_plugin_host.h`](../src/plugin/torirs_plugin_host.h),
  [`src/ui/torirs_chrome_exec_winbrowser.c`](../src/ui/torirs_chrome_exec_winbrowser.c)

### COMMON-CHROME-003 - XP uses the same styled page contract

- **Status:** Contract, for the browser-backed presentation alone: see
  COMMON-CHROME-001
- **Applies to:** Windows XP MSHTML
- **Behavior:** XP loads `legacy-ie8.html` explicitly; it does not guess from a
  user agent. Its reducer implements the same protocol and modern OSRS
  presentation as the modern page using conservative ES3/ES5 syntax and an
  IE6/7-safe DOM subset. It uses table/absolute layout, the bundled JSON codec,
  ordinary local `IMG` URLs, and private revisioned BMP/GIF files because
  canvas, data URLs, CSS
  Grid, CSS variables, modern events, and native `JSON` cannot be assumed.
- **Scale rule:** Bundle dimensions are authored 1x logical CSS pixels. Device
  density scales the complete composition; platform code must not independently
  double rows, icons, or skin pieces. The compatibility layout must retain the
  ToriRS silhouette, palette, spacing, skin pieces, and states rather than
  exposing generic white browser controls.
- **Reason:** A page that parses on current Chromium can fail before startup in
  XP MSHTML. A visually unstyled fallback would meet syntax compatibility
  while failing the actual chrome contract.
- **Verification:** `make -C src test-web-channel` covers the modern and legacy
  reducer and rejects unsupported syntax/DOM APIs. A runtime check on an
  XP-compatible MSHTML host remains required.
- **Sources:** [`src/plugin_chrome/README.md`](../src/plugin_chrome/README.md),
  [`src/plugin_chrome/legacy-ie8.html`](../src/plugin_chrome/legacy-ie8.html),
  [`src/plugin_chrome/legacy-ie8.css`](../src/plugin_chrome/legacy-ie8.css),
  [`src/plugin_chrome/runtime-ie8.js`](../src/plugin_chrome/runtime-ie8.js)

### COMMON-INPUT-001 - Escape is an application key by default

- **Status:** Contract
- **Applies to:** SDL hosts (including Web) and Win32
- **Behavior:** Escape is sent to the client rather than closing the process.
  Set `TORIRS_ESC_QUIT=1` for test harnesses that need the old quit-on-Escape
  behavior.
- **Reason:** The game uses Escape to close interfaces and cancel interaction.
- **Sources:** [`src/platform/platform_sdl2.c`](../src/platform/platform_sdl2.c),
  [`src/platform/platform_win32gdi.c`](../src/platform/platform_win32gdi.c)

## Desktop SDL (macOS and Linux)

### DESKTOP-SDL-001 - GPU rendering is opt-in

- **Status:** Contract
- **Applies to:** macOS and Linux
- **Behavior:** A plain run uses the CPU Soft3D renderer. Pass `--opengl3` to
  select the shared retained-mode GL renderer.
- **Reason:** Soft3D is the comparison baseline. Requiring an explicit flag
  makes a visual difference attributable to renderer choice.
- **Sources:** [`src/main.c`](../src/main.c),
  [`src/platform/platform.mk`](../src/platform/platform.mk)

### DESKTOP-LINK-001 - GL and dead-code stripping are host-specific

- **Status:** Contract
- **Applies to:** macOS and Linux
- **Behavior:** macOS links the OpenGL framework and uses `-dead_strip`. Linux
  links `-lGL` and intentionally has no equivalent strip flag because the
  objects are not compiled into function/data sections.
- **Reason:** Apple's linker flags are rejected by GNU ld; adding
  `--gc-sections` to the current Linux objects would only look equivalent.
- **Source:** [`src/platform/platform.mk`](../src/platform/platform.mk)

### DESKTOP-MEMTRACE-001 - Heap interposition differs by linker

- **Status:** Contract
- **Applies to:** macOS and Linux
- **Behavior:** Linux reaches the tracer with GNU `--wrap` link flags. macOS
  defines strong allocation symbols and resolves the real allocator through
  `dlsym(RTLD_NEXT)` because ld64 has no `--wrap`.
- **Reason:** A single link recipe cannot interpose allocations correctly on
  both platforms.
- **Sources:** [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`tools/memtrace/README.md`](../tools/memtrace/README.md)

### DESKTOP-GL-001 - macOS and Linux request different core contexts

- **Status:** Contract
- **Applies to:** Desktop `--opengl3`
- **Behavior:** macOS requests a forward-compatible OpenGL 3.2 core context;
  Linux requests OpenGL 3.3 core. Both use double buffering with depth/stencil
  buffers, but explicitly set swap interval 0 because the client loop owns the
  50 fps cap.
- **Reason:** OpenGL 3.2 core is the portable ceiling exposed by the supported
  macOS API, while the Linux shaders use the normal 3.3 request. Enabling both
  vsync and the client cap would introduce a second pacing policy.
- **Sources:** [`src/platform/platform_sdl2.c`](../src/platform/platform_sdl2.c),
  [`src/platform/platform_sdl2_renderer_gl3.c`](../src/platform/platform_sdl2_renderer_gl3.c)

### DESKTOP-GL-002 - GPU buffer resets must reallocate in place, never delete+regen

- **Status:** Resolved guardrail
- **Applies to:** Desktop `--opengl3` / `--opengl3-zbuffer` (core profile)
- **Behavior:** `gl3_release_gpu_mesh_buffers` (fired by `BATCH3D_CLEAR`, i.e.
  every world load; since 2026-12-13 `WORLD_CLEAR`, the retained group only) resets the mesh VBOs and the shared EBO with
  `glBufferData(NULL)` on the *same* buffer objects. It must never
  `glDeleteBuffers` + `glGenBuffers` them: `GL_ELEMENT_ARRAY_BUFFER` binding is
  VAO state, and deleting a buffer detaches it only from the VAO bound at that
  moment. Every other group VAO keeps referencing the deleted zombie object
  while `glGenBuffers` reuses the same name for a fresh one — from then on the
  per-frame index upload writes the new object and `glDrawElements` reads the
  zombie's never-written zeros. No GL error at any point, vertex data and every
  queryable binding look correct (`GL_ELEMENT_ARRAY_BUFFER_BINDING` reports the
  name, which matches), and the 2D pass is unaffected: the world just silently
  stops drawing after the first map load.
- **Verification:** `TORIRS_GL3_3D_DEBUG=1` error-checks the world index upload
  and draws, and compares the drawn range read back through the VAO's element
  attachment against the CPU staging — a stale attachment prints
  `element attachment is stale`. `TORIRS_GL3_READBACK=path.ppm` dumps the GL
  back buffer after the 3D pass; `TORIRS_EXIT_BMP` cannot show GL-only defects
  because it re-renders through the software rasterizer.
- **Sources:** [`src/platform/platform_sdl2_renderer_gl3.c`](../src/platform/platform_sdl2_renderer_gl3.c)

### DESKTOP-INPUT-001 - Text input is layout-aware but byte-limited

- **Status:** Limitation
- **Applies to:** SDL hosts (including Web)
- **Behavior:** Key codes arrive from `SDL_KEYDOWN`; printable characters arrive
  separately from `SDL_TEXTINPUT`, after keyboard-layout and shift resolution.
  Only code points 32 through 255 enter the current client character path.
  Losing keyboard focus clears held-key state.
- **Reason:** The client protocol/UI character representation is still
  byte-oriented. Do not derive text from SDL key symbols or assume full Unicode
  input.
- **Source:** [`src/platform/platform_sdl2.c`](../src/platform/platform_sdl2.c)

### DESKTOP-AUDIO-001 - SDL effects are monophonic

- **Status:** Contract
- **Applies to:** macOS and Linux
- **Behavior:** Effects are queued to one SDL audio device. A new clip is
  dropped while bytes from the previous clip remain queued.
- **Reason:** This matches the reference client's one-effect-at-a-time behavior
  and avoids a separate callback mixer/audio synchronization path.
- **Sources:** [`src/platform/platform_audio_sdl2.c`](../src/platform/platform_audio_sdl2.c),
  [`src/platform/platform_audio_capture.c`](../src/platform/platform_audio_capture.c)
  (`TORIRS_AUDIO_WAV`, shared with the Android backend)

## Windows (raw Win32, D3D9, and Soft3D/GDI)

### WINDOWS-TOOLCHAIN-001 - Both compiler bundles are repository inputs

- **Status:** Contract
- **Applies to:** Win32 and Win64 build lanes
- **Behavior:** The canonical i686 and x86_64 MinGW toolchains are Git LFS
  archives under `lib/`. The wrappers extract them on demand into the shared
  `toolchains/mingw32` and `toolchains/mingw64` directories, require the exact
  target triple, and reject a Git LFS pointer in place of archive contents.
  Git for Windows still supplies `sh.exe` for the POSIX make recipes.
- **Reason:** A developer's ambient `gcc` can silently change the PE
  architecture, Windows API floor, headers, or runtime DLL dependencies.
- **Details:** [Repository Windows toolchains](../tools/toolchain/README.md)
- **Sources:** [`.gitattributes`](../.gitattributes),
  [`scripts/windows_toolchain.ps1`](../scripts/windows_toolchain.ps1)

### WINDOWS-BUILD-001 - Wrappers own validation and staging

- **Status:** Contract
- **Applies to:** `build_winxp.ps1` and `build_windows.ps1`
- **Behavior:** Both wrappers default to a debug embedded-server build; pass
  `-Opt` for an optimized artifact. Each supplies its pinned compiler and
  POSIX shell, runs the lane and post-link artifact checks, and stages only a
  standalone executable. Do not run the wrappers concurrently: their objects
  and final executables are separate, but `src/.last_flavor` and some generated
  host-tool outputs remain shared.
- **Outputs:** XP stages `dist/win32/torirs.exe`; modern Windows stages
  `dist/win64/torirs.exe`.
- **Reason:** Profiling an accidental `-O0` artifact or deploying an unchecked
  PE produces misleading performance or target-only loader failures.
- **Sources:** [`build_winxp.ps1`](../build_winxp.ps1),
  [`build_windows.ps1`](../build_windows.ps1)

### WIN64-ABI-001 - Modern Windows is x86_64 with a Windows 10 floor

- **Status:** Contract
- **Applies to:** Win64 build lane
- **Behavior:** Build with an `x86_64-w64-mingw32` compiler,
  `_WIN32_WINNT`/`WINVER` at `0x0A00`, an x86-64 baseline, static runtimes, and
  PE console subsystem version 6.0. The one-file artifact must not import a
  MinGW runtime DLL.
- **Reason:** Modern Windows must not inherit the XP API floor merely because
  both lanes share raw Win32 and D3D9 sources; it also must not depend on DLLs
  found only beside the build compiler. PE subsystem version is a distinct
  loader contract, not the Windows marketing/API version: stamping it 10.0
  caused Windows 11 to reject the image before `main` with `0xC000007B`.
- **Verification:** `make -C src PLATFORM=win64 lane-check` before linking and
  `make -C src PLATFORM=win64 lane-check-artifact` afterward. The
  `build_windows.ps1` wrapper additionally launches `--help` before staging;
  successful header/import inspection alone does not prove loader acceptance.
- **Sources:** [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk)

### WINXP-ABI-001 - The executable is an XP SP3, 32-bit, one-file artifact

- **Status:** Contract
- **Applies to:** Win32 build lane
- **Behavior:** Build with an i686 MinGW toolchain, `_WIN32_WINNT` and `WINVER`
  at `0x0501`, an i686/x87 baseline, static runtimes, and PE console subsystem
  version 5.01. The artifact may import classic `d3d9.dll`, GDI, User32,
  Winsock, WinMM, and Kernel32; it must not acquire D3D9Ex, D3DX, shader
  compiler, SDL, OpenGL, or post-XP dependencies.
- **Reason:** Modern compiler and linker defaults can produce a nominally
  32-bit executable that XP refuses to load or that needs DLLs not staged with
  it.
- **Verification:** `make -C src PLATFORM=win32 lane-check` before linking and
  `make -C src PLATFORM=win32 lane-check-artifact` afterward.
- **Sources:** [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk)

### WINXP-ANIMAYA-001 - Step tangents require bitwise sentinel recognition

- **Status:** Resolved guardrail
- **Applies to:** Animaya decoding on the Win32 i686/x87 lane; all lanes keep
  the architecture-independent check
- **Behavior:** An Animaya stepped segment stores Java `Float.MAX_VALUE` in
  both outgoing tangent fields, serialized as IEEE-754 bits `0x7f7fffff`.
  Recognize that bit pattern directly before curve interpolation. Do not
  replace the bit check with equality against a decimal floating-point
  literal, even when the literal appears to round to the same `float` value.
- **Failure mode:** The i686/x87 build can evaluate that decimal comparison at
  extended precision and fail to match a decoded sentinel. The curve then
  enters Hermite interpolation with maximum-float tangents. In the OSRS239
  Whisperer animation this added about `0.983403` to otherwise constant
  channels, changed unit bone scales to about `1.9834`, and compounded through
  the parent hierarchy into enormous matrices and fullscreen triangles.
- **Renderer impact:** Curve sampling and palette baking happen before
  rendering. Both retained D3D9 animation buffers and the dynamic Soft3D path
  consume the same corrupted palette, so this must not be worked around in a
  renderer or by clamping transformed vertices.
- **Verification:** `3rd/rscache/test/test_animaya.c` decodes a stepped curve with raw
  `Float.MAX_VALUE` tangents and checks its interior ticks. Run it at least once
  as PE-i386 with `-mfpmath=387`; a native x64-only run does not reproduce the
  comparison failure that established this guardrail.
- **Sources:**
  [`3rd/rscache/src/datatypes/dat2_animaya.c`](../3rd/rscache/src/datatypes/dat2_animaya.c),
  [`3rd/rscache/test/test_animaya.c`](../3rd/rscache/test/test_animaya.c),
  [`docs/archive/2026-06/skeletal/CurveInterp.ts`](archive/2026-06/skeletal/CurveInterp.ts)

### WINDOWS-HOST-001 - Windows is not an SDL lane

- **Status:** Contract
- **Applies to:** Win32 and Win64 build lanes
- **Behavior:** [`platform_win32gdi.c`](../src/platform/platform_win32gdi.c)
  owns the raw `HWND`, input, timing, and the GDI pixel surface. Cache IO uses
  the portable stdio backend. Audio is currently the null backend.
- **Reason:** Requiring SDL or an audio runtime would violate the standalone
  artifact contract. D3D9 consumes the existing `HWND`; it must not create a
  second window.
- **Amendment (plugin chrome):** The one plugin browser is a child control of
  the existing main `HWND`, never an auxiliary top-level window. Win64 embeds
  one WebView2 controller; XP embeds one system `IWebBrowser2`/MSHTML control.
  They share the game window's lifetime, own no game renderer, and receive only
  the trailing chrome rectangle. See COMMON-CHROME-001.

### WINDOWS-HOST-002 - A window that the client resizes itself gets WM_SIZE at once

- **Status:** Active
- **Applies to:** Win32 and Win64 build lanes
- **Behavior:** A player's drag sends `WM_SIZE` while messages are read. The
  client's own `SetWindowPos` sends it inside that call, between two polls.
- **Rule:** The new size is forgotten only after it has been told to the game,
  never at the start of a poll. Else the window grows and the old picture is
  stretched into it.
- **Source:** `PlatformWindow_PollCommands` in
  [`platform_win32gdi.c`](../src/platform/platform_win32gdi.c)
- **Verification:** `v4/tools/play_through.py --only window` on a Windows client.

### WINDOWS-RENDER-001 - D3D9 is the default; GDI is an explicit fallback

- **Status:** Contract
- **Applies to:** Win32 and Win64 build lanes
- **Behavior:** Win64's default is the D3D9 z-buffer path (`--d3d9-zbuffer`);
  XP's is Soft3D (RENDER-DEFAULT-001; until 2026-12-13 both lanes started
  Soft3D in code, whatever this line said). `--soft3d` selects
  CPU rasterization and GDI presentation. A D3D9 initialization failure also
  falls back to Soft3D rather than leaving a partially initialized GPU path.
- **Adapter and pacing constraints:** Initialization requires a 2048x2048
  texture-capable device. Both lanes use `D3DPRESENT_INTERVAL_IMMEDIATE` because
  the client loop already owns the absolute 50 Hz deadline; adding the display's
  wait inside `Present` creates a second pacing policy and visible judder. Device
  loss after a successful initialization is handled through cooperative-level
  reset/skip logic rather than switching renderers mid-session.
- **Reason:** D3D9 avoids the CPU and presentation costs documented below while
  remaining available without optional graphics runtimes.

### WINDOWS-D3D9-CORE-001 - Both Windows lanes use core fixed-function D3D9

- **Status:** Contract
- **Applies to:** Win32 and Win64 D3D9
- **Behavior:** The shared backend uses `IDirect3D9`/`IDirect3DDevice9`, the
  fixed-function `XYZ | DIFFUSE | TEX1` vertex format, and classic
  `d3d9.dll`. It must not acquire D3D9Ex, D3DX, D3DCompiler, shaders, DXGI,
  Direct2D, DirectWrite, SDL, OpenGL, or a post-XP loader-time import. Win64 is
  a modern ABI/toolchain lane, not a second renderer: its D3D9 path always uses
  the same XP-era resource and index contract as Win32. There is no adapter-cap
  or OS-version branch to a different geometry path.
- **Geometry ownership:** TRSPK owns retained world models, animation poses,
  paged 16-bit indices, and draw ranges. `TRSPK_Batch16` repacks static and
  pre-baked animation poses once into chunks of at most 65,535 vertices. The
  backend assigns each chunk a stable page in one managed static vertex buffer;
  only genuinely transient geometry enters a dynamic vertex stream.
- **Coordinates:** In legacy painter mode, TRSPK projection matrices use
  OpenGL clip-space Z, so the adapter remaps `[-w,+w]` to D3D's `[0,+w]`.
  `--d3d9-zbuffer` replaces only that degenerate Z row with an XP-compatible
  D3D near/far projection. D3D viewports keep their top-left origin and
  pre-transformed 2D vertices keep the D3D9 half-pixel offset.
- **Painter order:** Plain `--d3d9` walks visible models and their sorted faces
  in command order, emitting page-local U16 indices into one dynamic IBO. Draw
  ranges remain contiguous and split on a static page/dynamic binding change,
  a texture/config change, or the device's `MaxPrimitiveCount`. A static page
  is selected only through `BaseVertexIndex`; its local indices are never
  widened or converted to absolute indices.
- **Index contract:** Every GPU index resource is unconditionally
  `D3DFMT_INDEX16`. Both lanes use the same page-local U16 IBO-chain path. There
  is no identity IBO, presentation-VBO path, alternate reliability renderer,
  32-bit index path, or capability-selected geometry path.
- **Device lifetime:** Managed static vertex buffers and textures survive a
  reset. Default-pool dynamic vertex/index resources are released before
  `Reset` and recreated afterward; all fixed-function state is then reapplied.
  Device loss skips GPU work until cooperative-level recovery, and
  resize-triggered reset happens at a frame boundary rather than in `WM_SIZE`.
- **Brightness:** The fixed function cannot raise a colour to an exponent as it
  draws, so the vertices hold the colours of the player's brightness of now, and
  a change of it writes those of every zone in use over, in place
  (`d3d9_brightness_changed`): a bake of their models for each step of the slider.
  The other GPU renderers do it in the vertex program and write nothing.
- **Reason:** The same renderer source must remain a one-file XP artifact while
  also serving modern x86_64 Windows. A convenience added for Win64 can
  otherwise turn into an XP loader failure before fallback code can run.
- **Sources:**
  [`src/platform/platform_win32_renderer_d3d9_core.c`](../src/platform/platform_win32_renderer_d3d9_core.c),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk),
  [`3rd/trspk/`](../3rd/trspk/)

### WINDOWS-D3D9-ZBUFFER-001 - Standard depth submission is explicit and XP-safe

- **Status:** Opt-in contract
- **Applies to:** Win32 and Win64 D3D9
- **Behavior:** `--d3d9-zbuffer` creates a D16 automatic depth surface, clears
  it once per world pass, and makes the app collect the visible world set
  without the tile wavefront or opaque face-distance sort. Opaque and binary
  cutout faces render in model face order with depth test/write enabled.
  Plain `--d3d9` remains the legacy painter-order renderer.
- **Alpha boundary:** Untextured faces with true per-face translucency are the
  only untextured geometry sent to the blended pass; textured faces also enter
  it when their final baked pose alpha is translucent. The renderer classifies
  and caches `SKIP` / `OPAQUE` / `CUTOUT` / `BLENDED` beside each retained
  element/track/pose, after animation has produced the final face alpha. It
  does not rescan model or texture pixels each frame. Blended models retain
  their existing face priority/depth sort; model submissions are then sorted
  back-to-front. The pass depth-tests against opaque geometry but does not
  write Z. Fully opaque cache world textures with binary holes remain cutouts.
- **Batching:** Both passes reuse page-local U16 dynamic IBO chains each frame.
  Static Batch16 pages and retained texture/VB dirty rules are unchanged; the
  mode never selects a 32-bit or non-XP D3D9 path.
- **Verification:** In a scene without translucent faces,
  `d3d9_z_sorted_models` must be zero while `d3d9_z_opaque_triangles` is
  nonzero. With translucency, only `d3d9_z_blended_triangles` and the affected
  model count may enter the sorting path. Static upload counters must retain
  the steady-state zero contract.
- **Sources:**
  [`src/painters/painters_bucket.u.c`](../src/painters/painters_bucket.u.c),
  [`src/platform/platform_win32_renderer_d3d9_zbuffer.c`](../src/platform/platform_win32_renderer_d3d9_zbuffer.c)

### GPU-ZBUFFER-001 - The GL backends have a depth-buffered world pass

- **Status:** Opt-in contract
- **Applies to:** Web `--webgl1-zbuffer`, desktop `--opengl3-zbuffer`
- **Behavior:** The peer of `--d3d9-zbuffer`. The context is created with a
  depth buffer (decided at Init — it is part of the pixel format), depth is
  cleared once per world pass scissored to the world viewport, and the
  projection gets a real GL `[-w, w]` depth row in place of the painter path's
  constant clip-Z. The caller must also put the app in `TORIRS_WORLD_DEPTH`.
- **Two passes:** faces are classified SKIP / OPAQUE / CUTOUT / BLENDED. Opaque
  and cutout are depth-order independent and are submitted in natural face
  order, front-facing only, with depth test and write on — the priority/depth
  sort is skipped entirely. Blended faces keep the model's own order, are queued
  per model with the model's projected depth, and are drawn back-to-front after
  the opaque pass with the depth test on and depth writes **off**, so two
  translucent surfaces remain visible through each other.
- **Ordering detail:** the depth function is LEQUAL, not LESS. Coplanar geometry
  submitted twice (a decor plane on its floor tile) must keep the later one,
  which is what painter order did and what the content is authored against.
- **Clear detail:** `glClear` obeys the depth mask, so the mask is forced on for
  the clear. A clear issued under a false mask silently does nothing and leaves
  last frame's depth to reject this frame's geometry — which reads as randomly
  missing models, not as a state bug.
- **Verification:** In a scene without translucent faces `gl_z_sorted_models`
  must be zero while `gl_z_opaque_triangles` is nonzero. Measured on a settled
  osrs239 boot: 44,646 opaque triangles, 679 blended, and only **36** of ~2,900
  models paying the sort. Output differs from painter order by 0.3% of sampled
  pixels (none above 96/255) — the same image by a different occlusion
  mechanism.
- **Nothing sorts unless translucency forces it.** Two levels:
  `App_SetWorldRenderMode(TORIRS_WORLD_DEPTH)` selects
  `painter_collect_visible_depth`, which emits the visible set linearly with
  occlusion only — no tile wavefront, no opaque face-distance sort. And the
  per-model face sort (`ToriDraw_RenderModel2SortFaces`) runs *only* for models
  that actually have translucent faces, because translucency composites and has
  to be back-to-front. D3D9 keeps the same single exception.
- **Regression to watch for:** the model event used to call
  `ToriDraw_RenderModel2SortFaces` unconditionally, before the depth branch, to
  get its face count. That made every model pay the sort the mode exists to
  remove, and translucent models pay a second one inside the submit — while
  `gl_z_sorted_models` still read 36, because it only counts the second. The
  count now comes from `trspk_toridraw_face_count` in depth mode. Removing that
  one call took the render stage from 5.79ms to 4.07ms and the frame from
  7.27ms to 5.53ms on a settled osrs239 boot; do not reintroduce a sort to
  obtain a face count.
- **Classification is cached** per (element, track, pose), as D3D9 does. It
  depends on the pose's final face alpha, which animation writes when the pose
  is baked, so it is stable for as long as that baked pose is. Element unload
  and track replacement drop the entry (`*ZB_ForgetElement` /
  `*ZB_ForgetTrack`), so a reused pose id cannot serve the previous pose's
  opaque/blended split. Caching moved the depth pass's render stage from 6.87ms
  to 5.79ms on a settled osrs239 boot under SwiftShader.
- **Swept for other software-rasterizer-only work**, since the sort above was
  not the only candidate. What was checked and what it turned out to be:

  | candidate | verdict |
  |---|---|
  | `App_Render` (the Soft3D rasterizer) still running each frame | No — the GPU frame path returns before it. |
  | Scene collection still doing the painter traversal | No — `TORIRS_WORLD_DEPTH` selects `painter_collect_visible_depth`. Measured: `build` stage 1.73ms painter vs 1.15ms depth. |
  | Near-clip kernel forced on for every model | No — `may_clip = true` is behind `TORIDRAW_NEAR_CLIP_FORCE_ALL`, off by default. |
  | Per-vertex CPU projection duplicating the GPU's | **Needed, not waste.** The vertex bake reads object-space `model->vertices_x`, but the front-face test and every pick hit-test read `scene->screen_vertices_*`. |
  | CPU front-face test replaceable by `GL_CULL_FACE` | **Deliberately not.** Hardware culling would leave back faces in the index stream, roughly doubling index upload and vertex work to save ~44k integer cross products. Rejecting them on the CPU is the right trade when draw/index bandwidth is the constraint, and it is what D3D9 does. |

- **Now faster than painter order** on the same host: 4.07ms render / 5.53ms
  frame, against painter's 4.82ms / 6.94ms. It submits fewer triangles (45,325
  vs 48,862 — back faces and hidden faces never enter the stream) and no longer
  sorts them.
- **Sources:**
  [`src/platform/platform_web_renderer_webgl1_zbuffer.c`](../src/platform/platform_web_renderer_webgl1_zbuffer.c),
  [`src/platform/platform_sdl2_renderer_gl3zb.c`](../src/platform/platform_sdl2_renderer_gl3zb.c)

### WINDOWS-D3D9-UPLOAD-001 - Retained resources upload only when dirty

- **Status:** Contract
- **Applies to:** Win32 and Win64 D3D9
- **Behavior:** Static world textures and ordinary UI sprites live in retained
  atlases. Atlas writes union an exact dirty rectangle, and the matching D3D9
  lock/copy covers only that rectangle. Static model buffers are uploaded only
  after their retained generation changes. A steady frame with unchanged
  resources performs no static texture or static vertex upload.
- **Animated and UI data:** Animated world textures keep their own exact-sized
  buffers and change animation through texture coordinates; their texture
  pixels upload only on load or replacement, not merely because a frame
  advanced. UI sprite/font/variant textures are likewise retained until their
  resource is invalidated. Rotated/masked UI retains separate source and mask
  textures and combines them natively with an `XYZRHW | DIFFUSE | TEX2` draw;
  changing the angle updates coordinates, not texture pixels.
- **Per-frame geometry traffic:** Static-batch vertex pages upload only when a
  batch is built, changed, or its managed buffer is recreated. Painter order can
  change every frame, so the renderer intentionally rebuilds and uploads the
  exact page-local U16 index stream every visible frame. Genuinely dynamic
  models use the dynamic vertex buffer; unchanged static models do not.
- **Invalidation seam:** Scene texture load/replacement, sprite/font load or
  variant creation, atlas insertion, and explicit clear/update operations mark
  the owned region dirty. Drawing or merely advancing a frame does not.
- **Texture mapping:** Cache texture IDs map to dense atlas slots and a slot is
  reserved before asynchronous decode completes, so a late load updates the
  UVs already baked into retained geometry. Local UVs retain triangle
  interpolation and use an inset clamp; do not apply `fract()` per vertex.
  Animated V wrapping belongs to the sampler/texture transform after
  interpolation, not to atlas-coordinate rewriting.
- **Verification:** After bootstrap, an unchanged scene must report zero
  retained texture-upload bytes and zero retained static-buffer uploads. A
  single changed 128x128 `A8R8G8B8` tile copies 65,536 logical bytes, not the
  complete 2048x2048 atlas (16 MiB). Tests for the atlas must cover insertion,
  union, clipping, clear, and dirty-reset behavior.
- **Profile counters:** In a steady unchanged scene,
  `d3d9_world_atlas_upload_bytes`,
  `d3d9_animated_texture_upload_bytes`, and
  `d3d9_static_vbo_upload_bytes` must remain zero; unchanged UI also keeps
  `d3d9_ui_texture_upload_bytes` at zero. One dynamic
  `d3d9_ibo_upload_bytes` event per visible frame is expected because it carries
  painter order. A static or texture upload in a steady unchanged window must be
  investigated rather than treated as normal traffic.
- **Sources:**
  [`src/platform/platform_win32_renderer_d3d9_core.c`](../src/platform/platform_win32_renderer_d3d9_core.c),
  [`3rd/trspk/core/trspk_atlas.c`](../3rd/trspk/core/trspk_atlas.c),
  [`3rd/trspk/core/trspk_atlas.h`](../3rd/trspk/core/trspk_atlas.h)

### WINDOWS-D3D9-2D-001 - UI composition is native and single-pass

- **Status:** Resolved guardrail
- **Applies to:** Win32 and Win64 D3D9
- **Behavior:** Sprites, fonts, rectangles, lines, scissoring, and widget
  models preserve command-stream order through fixed-function D3D9 batches.
  Widget models are projected, near-clipped, priority-sorted, and submitted as
  transient native triangles; they do not pass through a software canvas.
  Sprite and font pixels are retained at resource granularity and reused until
  invalidated. If a source sprite uses the client convention
  where nonzero RGB with alpha zero means opaque, normalize that alpha once as
  the resource enters its retained texture; never rediscover it by scanning a
  rendered canvas.
- **Rotated masks:** Compass/minimap-style rotated masked sprites use two
  retained texture coordinates (`TEX2`) and fixed-function texture stages.
  Rotation changes only the source coordinates; the mask coordinates remain
  tied to the destination. Static source and mask pixels are not recomposited
  or reuploaded each frame.
- **Forbidden regression:** Do not render each UI segment through Soft3D over
  black and white, scan the canvas to reconstruct alpha, and upload a
  next-power-of-two full-screen texture. That path rasterized the same UI
  twice, made cost proportional to canvas area even when nothing changed, and
  could upload 8 MiB for one 1440x900 segment (a 2048x1024 texture).
- **Software boundary:** A command that cannot be expressed by the native
  fixed-function path may use a bounded CPU fallback whose surface and upload
  are the command's tight bounds. Falling back must be counted and visible in
  a profile. It must never silently reinstate a whole-canvas dual pass. The
  explicit `--soft3d` renderer remains a separate, supported full-renderer
  choice.
- **Verification:** A steady ordinary UI has no canvas-alpha scan, no software
  UI raster pass in D3D9, no full-canvas texture upload, and zero
  `d3d9_ui_model_fallbacks`. Compare interleaved 3D/2D ordering and sprite alpha,
  masks, outline, shadow, flip, tile, rotation, font, fill, line, scissor, and
  widget-model output against Soft3D.
- **Source:**
  [`src/platform/platform_win32_renderer_d3d9_core.c`](../src/platform/platform_win32_renderer_d3d9_core.c)

### WINDOWS-D3D9-001 - Draw-range storage grows past its initial 4,096 entries

- **Status:** Resolved guardrail
- **Applies to:** Win32 and Win64 D3D9
- **Behavior:** `D3D9_DRAWRANGE_CAP=4096` is only the initial allocation for the
  normal page-local U16 path. Before building ranges, the backend grows storage
  geometrically to the worst-case number of submitted triangles plus one.
  Alternating page or texture configurations therefore cannot turn the old
  estimate into an out-of-bounds write.
- **Failure mode:** Treating 4,096 as a hard bound let a sufficiently
  fragmented retained draw list assert in `trspk_drawrangelist_push`; with
  assertions disabled it could write past the allocation.
- **Sources:**
  [`src/platform/platform_win32_renderer_d3d9_core.c`](../src/platform/platform_win32_renderer_d3d9_core.c),
  [`3rd/trspk/core/trspk_drawrangelist.c`](../3rd/trspk/core/trspk_drawrangelist.c)

### WIN32-TIMER-001 - Native pacing uses XP-safe absolute deadlines

- **Status:** Resolved guardrail
- **Applies to:** Win32 and Win64, both D3D9 and Soft3D
- **Behavior:** Native capped frames wait for an absolute 20 ms deadline
  measured from the start of frame work. The Windows clock uses
  `QueryPerformanceCounter`, with an extended `GetTickCount` fallback, and the
  wait lazily requests the finest supported WinMM timer period. `--uncapped`
  performs no artificial wait.
- **Precision tradeoff:** After the blocking portion, the final sub-millisecond
  interval uses bounded `Sleep(0)` yield/rechecks. A full final `Sleep(1)`
  measurably lowered steady cadence, while the yield can consume roughly
  2--6% of one core during capped runs on the profiled host. Returned clock
  values are clamped monotonically for XP-era QPC migration anomalies.
- **Failure mode:** The old loop measured with millisecond `GetTickCount` and
  called `Sleep(20 - elapsed)`, while uncapped frames still called `Sleep(1)`.
  Without a finer timer period, sleeps quantized around the host's 15.625 ms
  scheduler interval and a nominal 50 fps cap ran near 32 fps.
- **Before fix (2026-08-06):** The optimized embedded-server 765x503 Soft3D
  artifact completed 500 capped frames in 15.6286 seconds: 31.99 wall fps. Its
  mean measured work was 15.87 ms, confirming that pacing, not just work,
  filled the gap.
- **After fix (2026-08-06):** The same i686 Soft3D scenario completed 500
  capped frames in 10.6462 seconds: 46.97 wall fps including cache/bootstrap,
  with 3/500 frame-work samples over budget. The standalone cadence check
  measures the wait itself without startup overhead.
- **Verification:** Run `make -C src PLATFORM=win32 test-win32-platform` and
  `make -C src PLATFORM=win64 test-win32-platform`. The timing regression
  requires a monotonic clock and a 20 ms median cadence, rejects the former
  approximately 31 ms cadence, and exercises timer-period shutdown/restart.
  Current i686 median/p95/mean is 20/23/20.52 ms; x86-64 is 20/24/20.64 ms.
- **Sources:** [`src/main.c`](../src/main.c),
  [`src/platform/platform_win32_timing.c`](../src/platform/platform_win32_timing.c),
  [`src/platform/test/win32_timing_test.c`](../src/platform/test/win32_timing_test.c)

### WIN32-PERF-001 - Main-thread CPU time is the non-waiting frame metric

- **Status:** Contract
- **Applies to:** Win32 and Win64, D3D9 and Soft3D profiling builds
- **Behavior:** The `frame` stage is monotonic wall time closed before the
  client frame limiter, but it may still include time blocked in a driver or
  presentation call. The `cpu` metric is main-thread CPU consumed by the
  frame, so sleeping, an event wait, a blocked `Present`, and the frame limiter
  do not inflate it. Report both; do not infer active work by subtracting an
  assumed 20 ms wait from wall time.
- **Clocks:** `GetThreadTimes` is the XP-safe aggregate authority. Its per-frame
  increments can be scheduler-quantized, so modern Windows also dynamically
  resolves `QueryThreadCycleTime` and normalizes its distribution to the
  aggregate CPU interval. Runtime resolution is mandatory: importing that
  Vista-era API would break the XP artifact. On XP, judge the raw aggregate
  mean and sufficiently large windows rather than a quantized one-frame
  percentile alone.
- **Regression gate:** Profile an optimized artifact after bootstrap with
  `--uncapped` (the measurements below were taken with `TORIRS_PERF=1` and
  its CSV; TORIRS_PERF was removed on 2026-12-03, so the gate's main-thread
  CPU is now read with a sampling profiler -- Very Sleepy on XP, ETW / WPA on
  modern Windows -- and this gate has no in-tree recipe until one is chosen).
  Exercise D3D9 and `--soft3d`
  at 765x503 and 1440x900. Steady main-thread CPU should be near 5 ms, must
  remain below 10 ms at p95, and must not trend upward across windows. Record
  frame, CPU, render, present, upload bytes, and software-fallback counts
  together; a missed gate remains an open performance defect even when capped
  wall cadence happens to look correct.
- **Current optimized measurement (2026-08-06):** Win64 `-O3`, pristine
  revision-239 offline scene (`manifests/manifest_osrs239.ini`), uncapped. Each run used
  6,000 frames in twelve 500-frame windows with a stable 1,072-component,
  4,946-command workload. Times are milliseconds and include no frame-limiter
  wait; aggregate distributions cover the profiler's retained last 2,048
  frames, while the window files cover all 6,000.

  | Renderer / canvas | CPU mean | CPU p95 | Frame p95 | Render p95 | Present p95 |
  |---|---:|---:|---:|---:|---:|
  | D3D9, 765x503 | 3.45 | 5.19 | 5.80 | 3.67 | 0.74 |
  | Soft3D, 765x503 | 6.08 | 8.53 | 8.71 | 6.94 | 0.16 |
  | D3D9, 1440x900 resizable | 3.45 | 4.73 | 5.34 | 3.32 | 0.69 |
  | Soft3D, 1440x900 resizable | 9.98 | 14.72 | 14.86 | 12.52 | 0.48 |

  D3D9 passes the CPU gate in every window. Soft3D's retained 765x503
  aggregate passes, although three individual windows exceed 10 ms (maximum
  10.96 ms); 1440x900 remains an open miss. `surface_sync` p95 was below
  0.001 ms throughout. In D3D9 steady windows, world/animated/UI texture and
  static-VB uploads were zero. The normal 765x503 painter-order U16 IBO was
  227.46 KiB per frame. Page-local draw boundaries use `BaseVertexIndex` within
  one persistent static VB; they are not separate vertex buffers.
- **Sources:** [performance harness](archive/2026-08/PERF_HARNESS.md) (TORIRS_PERF's
  `src/perf/torirs_perf.{c,h}`, which took these numbers, removed 2026-12-03)

### WIN32-GDI-001 - Invalidations repaint the retained Soft3D frame

- **Status:** Resolved guardrail
- **Applies to:** Win32 and Win64 `--soft3d`
- **Behavior:** After Soft3D completes its first frame, normal presents,
  `WM_PAINT`, and `WM_PRINTCLIENT` all paint the same retained DIB.
  `WM_ERASEBKGND` is suppressed, the window class owns no background brush or
  whole-window redraw styles, and letterboxed presentation paints only the
  bars before blitting the image; it never clears the image rectangle first.
- **Renderer isolation:** The retained frame remains invalid until the first
  Soft3D present. Paint messages therefore leave a D3D9-owned client untouched
  instead of covering it with an uninitialized software surface.
- **Failure mode:** The old backend had a black class brush and redraw styles
  but no `WM_PAINT` or `WM_ERASEBKGND` handling. It presented only through
  `GetDC`, and letterboxing cleared the full client before a separate image
  blit, exposing black frames during resize, uncover, and invalidation.
- **Before fix (2026-08-06):** Forced invalidation produced 24 observed black
  gaps with a 14.93 ms mean, 19.67 ms p95, and 27.18 ms maximum.
- **Verification:** Run `make -C src PLATFORM=win32 test-win32-platform` and
  `make -C src PLATFORM=win64 test-win32-platform`. The hidden-HWND regression
  checks background-erasure suppression, exact retained-DIB repair painting,
  isolated black bars, and the pre-Soft3D/D3D9 no-paint invariant.
- **Sources:** [`src/platform/platform_win32gdi.c`](../src/platform/platform_win32gdi.c),
  [`src/platform/test/win32_gdi_test.c`](../src/platform/test/win32_gdi_test.c)

### WIN32-SOFT3D-001 - Raster cost grows with the resizable canvas

- **Status:** Limitation
- **Applies to:** Win32 and Win64 `--soft3d`
- **Symptom:** Enlarging a resizable client makes interaction and animation
  progressively slower.
- **Cause:** Resizable mode grows the authoritative CPU pixel canvas; Soft3D
  shades that larger surface instead of rendering at a fixed resolution and
  scaling only at presentation. This path rasterizes the frame once into the
  retained top-down DIB; GDI then blits that completed image. A render-stage
  increase is therefore CPU raster work, while a present-stage increase is a
  separate GDI/driver problem.
- **Historical measurement (2026-08-06, before the clipped-blit pass):** On the
  then-current optimized embedded-server artifact at
  1440x900, frame work p50/p95 was
  28.05/35.47 ms and render p50/p95 was 24.66/29.63 ms; 98.1% of frames missed
  the 20 ms work budget. At 765x503, render averaged 11.77 ms and GDI present
  averaged only 0.38 ms, so the CPU rasterizer was the dominant work stage.
- **Current result:** The 2026-08-06 optimized full-cache 1440x900 run measured
  9.98 ms main-thread CPU mean / 14.72 ms p95 and 12.52 ms render p95, so this
  remains an open miss against the 10 ms CPU gate. With world painter output
  suppressed, render p95 was only 0.41 ms: the remaining scale-dependent cost
  is world projection, face sorting, and triangle rasterization, not GDI
  presentation or a redundant full-canvas UI/alpha pass. The exact clipped
  sprite blits below remove avoidable 2D overhead but do not change that
  fundamental model/triangle cost.
- **Workaround:** Prefer D3D9. If Soft3D is required, use fixed mode or a small
  `--window` size and avoid judging it from a debug build.
- **Sources:** [`src/main.c`](../src/main.c),
  [`src/platform/platform_win32gdi.c`](../src/platform/platform_win32gdi.c)

### WIN32-SOFT3D-002 - ARGB blits clip once and apply command alpha at the destination

- **Status:** Resolved guardrail
- **Applies to:** All Soft3D hosts, including Win32 and Win64 `--soft3d`
- **Behavior:** Plain, nearest-scaled, and tiled ARGB blits intersect the draw
  bounds with the viewport once, then walk source/destination rows directly.
  The inner loop retains the exact source-over channel arithmetic and the
  scaled path retains exact remainder-based source stepping.
- **Command alpha:** The global-alpha variants multiply source alpha by command
  alpha using the same integer `(source_alpha * alpha) / 255` rule at the
  destination. A plain translucent sprite therefore reads the retained source
  directly; it does not allocate/copy a temporary image and scan every source
  pixel solely to rewrite alpha. Transformed and outlined cases keep their
  bounded transform/cache paths as required.
- **Clarification:** Soft3D rasterizes the frame once. This optimization removes
  repeated per-pixel clip tests and a source-sprite alpha rewrite; it is not a
  canvas-alpha reconstruction pass and does not change GDI presentation.
- **Verification:** `make -C test/toridraw_2d check` differentially compares the
  optimized plain/scaled/tiled and global-alpha paths with the prior clipped
  per-pixel reference, including clipping and opacity boundary cases.
- **Sources:** [`3rd/toridraw/toridraw_2d.c`](../3rd/toridraw/toridraw_2d.c),
  [`src/platform/platform_renderer_soft3d.c`](../src/platform/platform_renderer_soft3d.c),
  [`test/toridraw_2d/toridraw_2d_blit_test.c`](../test/toridraw_2d/toridraw_2d_blit_test.c)

### V4-WINDOWS-001 - v4 on Windows is v3's window under v4's loop, made on a Mac

- **Status:** Contract; runs on Windows 11, 32-bit and 64-bit (2026-12-31). Not yet tried on XP
- **Applies to:** `v4/platform/win32`, Windows XP SP3 (32-bit) and Windows 10 and 11 (64-bit)
- **Behavior:** `make -C v4/platform/win32 [LANE=win64]` cross-compiles with MinGW-w64 (WINXP-ABI-001 and
  WIN64-ABI-001 hold; v3's sources and flags are read from v3's Makefile). `check-image` refuses a library that
  XP has not, and any imported function that is not in `xp_functions.txt`: MinGW's headers hide later functions from
  C, but not what MinGW's own libraries import. The files of `v4/platform` that need another body on Windows are
  in `v4/platform/win32`, under the same headers.
- **Files:** no `mincore`: `PageCache_New` returns NULL, and what is read is read at once, as in v3. An open file can
  neither be deleted nor opened by another process that shares nothing: the file of a run (`run_file.h`) is locked
  by that, and closed before it is deleted.
- **Sockets:** none before `WSAStartup`. The client may ask a server for its cache before it has a game connection, so
  `main` starts Winsock (`socket_start.h`). XP has `getaddrinfo` and `getnameinfo`, and no `inet_ntop`.
- **Crashes:** there are no signals but SIGABRT; the rest is `SetUnhandledExceptionFilter`. Without frame pointers XP
  can walk no stack, so a report lists each word of the stack that stands behind a call;
  `v4/platform/win32/name_crash.sh` gives the names.
- **Verification:** `machine_test.exe` (`v4/test/win32/machine_test.c`, built beside the client) tries on the machine
  itself what no Mac can: clock, locked files, two crashes, sockets, background thread, window and input.
- **Sound:** none (WINDOWS-HOST-001). v4 has no silent device in its place: v3's mixes every block to throw it away.
- **Minimized:** Windows gives a minimized window an area of 0 by 0. Nothing is drawn meanwhile, and the game goes
  on. v3 drew into its buffer all the same.
- **Private bytes:** at its end the client prints the most that it had, by `GetProcessMemoryInfo`
  (`PeakPagefileUsage`), and how much of the heaps is free between blocks. The 64 MB of the 2004 client are private
  bytes, so .data, .bss, stacks and what the driver takes count too.
- **Limitation, v3's too:** while the player holds the window's title bar or border, or has pressed Alt or F10,
  Windows runs a loop of its own inside `DispatchMessage`, and the game stands still until they let go.
- **Sources:** [`v4/platform/win32`](../v4/platform/win32/Makefile),
  [`platform_win32gdi.c`](../src/platform/platform_win32gdi.c)

### V4-WINDOWS-002 - v4's Direct3D 9 renderer: a Reset loses the world, and what was shown cannot be read

- **Status:** Contract; runs on Windows 11 (2026-12-31). Not yet tried on XP
- **Applies to:** `v4/platform/win32/renderer_d3d9.c` (`--renderer d3d9`), over v3's core and depth pass
  (WINDOWS-D3D9-CORE-001, WINDOWS-D3D9-ZBUFFER-001). The rules of RENDER-DEFAULT-001 hold: Windows 10 and 11 start with
  it, XP with the software renderer.
- **Reset:** the zones' buffers are in the DEFAULT pool, and a resized window or a GPU that another program had for
  itself ends in a Reset, which takes them. v3 makes the vertices again from the models. In v4 they are made once, on
  the background thread, and freed after the upload: so the renderer asks for everything again
  (`Renderer.take_needs_resend`), leaves out one picture, and the zones come back over some frames. v3 defers the Reset
  while a border is dragged, so there is one at its end.
- **Sprites:** v3 uploads a sprite by drawing it. v4 draws one invisible pixel of each new one between two pictures;
  Direct3D draws only between BeginScene and EndScene, so the renderer opens a scene for it.
- **Loading bar:** v3's `d3d9_draw_solid_rect` does not say how faces are culled, and the depth pass leaves "clockwise
  ones are" behind: the bar is not there until some 2D pass has said otherwise. v4 says it before each.
- **Read-back:** after Present the back buffer has anything in it (D3DSWAPEFFECT_DISCARD). A picture that will be read, for a
  screenshot, `--present-bmp` or the agent port, is copied before it is shown (`Renderer.keep_next_picture`).
- **Depth:** 24 bits if the adapter has them, else 16, for the reason in ANDROID-GPU-005. v3 takes 16. Nothing is moved or biased
  (GPU-DECOR-001).
- **Zone memory:** 16 MB beyond one picture, `TRSPK_ZONE_AHEAD_BYTES`, as in v3.
- **Verification:** `make -C v4 test-vertex_makers` compares the vertices with OpenGL 3's. On Windows: `machine_test.exe`
  draws and reads a loading bar, before and after a resize; `TORIRS_BAKE_TRACE=1` compares each zone's vertices
  with v3's as they go up, and prints how many differ (of 17,774 in 2004's Tutorial Island none, 2026-12-31).

### V4-WINDOWS-003 - The window of the plugins is counted in pixels on Windows, and in points on a Mac

- **Status:** Contract; the rail and an empty page open on Windows 11 at 100 % (2026-12-31). Not tried: 150 %, a
  page with something in it, XP
- **Applies to:** `v4/platform/win32/plugin_surfaces_win32.c`, `v4/platform/plugin_surfaces.c`
- **Behavior:** the rail and the page are v3's child windows (`platform_win32_chrome.c`), on XP as on Windows 11;
  neither WebView2 nor MSHTML is used. `PlatformWindow_ChromeRailWidth` and `_ChromePageWidth` answer in the
  display's pixels there, and in window points on a Mac, where v4 has to scale them. Scaled on Windows as well,
  they are right at 100 % alone: at 150 % each would be half as wide again.
- **Verification:** `machine_test.exe` opens both, and prints their width and the display's density. It is worth a run
  at 150 %.

### WINDOWS-ORDER-001 - GCC for 32-bit x86 works out the arguments of a call from the last to the first

- **Status:** Resolved guardrail
- **Applies to:** every C file; seen in the 32-bit Windows program
- **Behavior or symptom:** `SetDrawings(m, MakeDrawings(from, &count), count)` hands over `count` as it was before the
  call that fills it. C leaves the order open; clang on ARM goes from the first to the last, so no Mac, phone or browser
  showed it. v4 read past the minimap's icons with it, and crashed as it ended.
- **Rule:** what one argument fills no other argument of the call reads. `make -C v4 check` refuses it (`order`).
- **Source:** [`v4/tools/check_v4.py`](../v4/tools/check_v4.py)

## Web (Emscripten and WebGL1)

### WEB-IO-001 - The IO executor is JavaScript; a task's items complete before it resumes

- **Status:** Contract
- **Applies to:** Web build
- **Behavior:** The module has no cache disk. The IO queue (`asyncio.h`) is
  answered by `platform/platform_web_io.js`, linked as an emscripten JS
  library so its functions define the `PlatformWeb_IO_*` symbols. It reads
  each item at offsets the queue reports about itself, awaits the host for the
  bytes -- IndexedDB, then JS5 for a dat2 group or `io_server`'s dat1 proxy
  for a dat1 container, then `io_server`'s `/boot/` for a file -- and hands
  them to C (`platform_web_api.c`) to decode. `PlatformX_IO_Pending` counts
  items still in flight per queue, and `TaskRunner_Step` does not resume a
  task while it has any: every item a task queued is filled when it resumes.
  Boot manifests and the RevConfig files they name are fetched through
  `/boot/` into the virtual filesystem before `main()`.
- **Transport quirk:** Every answer arrives after an await, so a task that
  queues one item per yield pays a network round trip per archive. Parallelism
  is the task's: queue independent reads together (32 slots). The executor
  and the producers never prefetch or resume early -- a producer that fetched
  on a task's behalf broke the contract above once.
- **Reason:** Keeping cache decoding in C avoids duplicating container framing,
  compression, XTEA and reference-table semantics in JavaScript; keeping the
  executor in JavaScript avoids a second reader of the queue in the seam.
- **Sources:** [`src/platform/platform_web_io.js`](../src/platform/platform_web_io.js),
  [`src/platform/platform_web_api.c`](../src/platform/platform_web_api.c),
  [`src/web/torirs_hostio.js`](../src/web/torirs_hostio.js),
  [`src/ioserver/`](../src/ioserver/), [web build detail](web_build.md)

### WEB-LOOP-001 - The browser owns pacing; Asyncify stays off

- **Status:** Contract
- **Applies to:** Web build
- **Behavior:** `emscripten_set_main_loop`/`requestAnimationFrame` owns the
  frame clock. The native sleep branch is compiled out. Cache tasks yield while
  asynchronous requests are pending; while waiting, the loop switches to
  zero-delay timeout pacing so it is not limited to one IO completion per RAF.
  The module is deliberately built without `ASYNCIFY`.
- **Reason:** A native pacing sleep would stall rendering and browser callbacks;
  Asyncify would rewrite the module for a control flow the scheduler already
  expresses.
- **Sources:** [`src/main.c`](../src/main.c),
  [`src/web/torirs_host.js`](../src/web/torirs_host.js),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk)

### WEB-WASM-001 - Safari never optimizes a wasm function over 100,000 bytes

- **Status:** Contract (checked at link)
- **Applies to:** Web build, JavaScriptCore (Safari; every iPhone and iPad browser)
- **Behavior:** JavaScriptCore keeps any wasm function whose body is over
  100,000 bytes in its baseline tier. The CS2 VM's general-path switch is
  split in two in wasm (`CS2VM2_RUNOP_SPLIT`) so the run loop stays under the
  limit, and two subtrees of the frame are kept out of `App_RunOnce`
  (`APP_WASM_OWN_FUNCTION`). Every web OPT=1 link runs
  `tools/wasm_func_size_check.py`, which fails when a function in
  `tools/wasm_hot_functions.txt` is over 90,000 bytes and warns about every
  other function over 100,000 (`main` today, which runs once at boot).
- **Reason:** binaryen -O3 inlines single-caller functions of any size. The
  run loop reached 123 KB, and Safari ran the VM at half the speed it would
  otherwise reach: a logged-in bank open in WebKit went from 4.75 to 3.06 ms
  with the VM's split.
- **Sources:** [`docs/web_wasm_function_size.md`](web_wasm_function_size.md),
  [`src/cs2vm2/cs2vm2.c`](../src/cs2vm2/cs2vm2.c),
  [`src/app/app_internal.h`](../src/app/app_internal.h),
  [`tools/wasm_func_size_check.py`](../tools/wasm_func_size_check.py)

### WEB-WASM-002 - Binaryen folds a function with one caller into it, however large

- **Status:** Contract
- **Applies to:** v4's web build, at `-O3`
- **Behavior or symptom:** v4's `GameCore_Step` grew to 149,000 bytes that way.
  Safari optimizes none over 100,000 (WEB-WASM-001), and nothing in the source
  shows it. `--one-caller-inline-max-function-size` sets a limit; the file grew
  by 276 bytes.
- **Verification:** the build prints each large function's size
  (`check-wasm-func-size`).
- **Source:** v4 `platform/web/Makefile` (`FOLDED_MOST`)

### WEB-SDL-001 - SDL brings even a software picture to the canvas with WebGL

- **Status:** Contract
- **Applies to:** the software renderer in a browser
- **Behavior or symptom:** Without a GPU renderer there is still a WebGL context,
  with its memory. `SDL_RENDER_DRIVER=software` makes SDL use the plain 2D canvas.
  That costs about 1.1 ms a frame and 4 to 7 MB of heap (one Mac, Chrome).
- **How v4 has it:** only in low memory mode, where a context must not exist.
- **Source:** v4 `platform/web/client.js` (`startClient`)

### WEB-LOOP-002 - Client-cycle work must be gated on the cycle, not on elapsed ms

- **Status:** Resolved guardrail
- **Applies to:** Web build (any host whose frame period is not exactly 20 ms)
- **Behavior:** Anything the reference does once per client cycle must be keyed
  on the logic-tick counter. A wall-clock `elapsed >= 20ms` test evaluated once
  per render frame is NOT the same thing: it quantizes to the frame period, so
  it fires at `floor` of the real rate whenever frames are not exactly 20 ms.
- **Failure mode:** `interact_hover` gated `onMouseRepeat` that way. The cache's
  mouseover container (`interface_161:37`) is `cc_deleteall`ed and rebuilt by a
  per-cycle timer — script 4725's `if_setontimer` → 4726 — and the tooltip is
  only put back by the hovered component's `onmouserepeat`. At the browser's
  ~120 fps the repeat fired every third frame (24.9 ms, ~41/s) against 50
  teardowns a second, so roughly one frame in five drew no tooltip: hover
  tooltips flickered in both the WebGL and Soft3D lanes. Native never showed it
  because its loop sleeps to exactly 20 ms, making the two cadences 1:1 by
  accident.
- **Verification:** Park the pointer on a tooltip-bearing cell (prayer icon,
  `interface_541:9`) in a live browser run and hash the same clipped region
  across 16 captures — one distinct image, zero consecutive changes. Before the
  fix the same run alternated between two.
- **Sources:** [`src/ui/uitree_interact.c`](../src/ui/uitree_interact.c),
  [`src/ui/uitree_interact.h`](../src/ui/uitree_interact.h),
  [`src/app.c`](../src/app.c)

### WEB-ARGS-001 - The URL is argv and environment

- **Status:** Contract
- **Applies to:** Web build
- **Behavior:** Repeated `arg=` query parameters become `Module.arguments` and
  repeated `env=` parameters populate `ENV`. The host scans the selected
  manifest and RevConfig paths before calling `main()`, so switching manifests
  does not require relinking. Percent-encode each value independently; prefer
  repeated `arg=` to comma-joined `args=` for values containing punctuation.
- **Constraint:** Manifest `[client:args]` entries are literal argv tokens, not
  shell text. Keep platform-only renderer flags out of shared manifests.
- **Detail:** [Web query-string and manifest arguments](web_build.md#the-query-string-is-the-command-line)

### WEB-GL1-000 - The browser's GPU renderer is the GLES2 renderer, shared with Android

- **Status:** Contract
- **Applies to:** Web `--webgl1` / `--webgl1-zbuffer`, Android `--gles2` /
  `--gles2-zbuffer`, desktop `--opengl3` / `--opengl3-zbuffer`
- **Behavior:** There are two GPU world renderers in the GL family, each in its
  own set of files, with no preprocessor switch between them:

  | | files | lanes |
  |---|---|---|
  | ES 2.0 | `platform_androidarmv7_renderer_opengles2*.c` (Android), `platform_web_renderer_webgl1*.c` (web), sharing `3rd/trspk/es2/` | android (`--gles2`), web (`--webgl1`) |
  | GL 3.2 | `platform_sdl2_renderer_gl3.c`, `platform_sdl2_renderer_gl3zb.c` | macos, linux |

  Each lane has its own copy of the ES2 renderer files (GPU-FAMILY-001, since
  2026-09-19) and its own renderer file over them and its own name (GPU-FAMILY-001). WebGL1 is
  OpenGL ES 2.0 with no extensions, which is exactly the ceiling that renderer
  was written to (ANDROID-GLES2-001), so the browser's copy compiles
  against emscripten's `<GLES2/gl2.h>` and reaches its context through
  the same `platform_gl_context.h` seam the phone does. The flag is spelled per
  lane -- `--webgl1` in the browser, `--gles2` on Android -- and each build
  refuses the other's spelling by name rather than aliasing it, so a manifest
  written for one cannot run on the other unnoticed.

  **So is the NAME, and so are the FILES.** See GPU-FAMILY-001: the core is
  lane-neutral and told its own name, and each lane has a renderer file and a
  `ToriRS_RendererKind` of its own -- `TORIRS_RENDERER_KIND_GLES2` is now
  Android's alone and `TORIRS_RENDERER_KIND_WEBGL1` is the browser's. A web
  client that had saved the old shared kind finds it not offered once, is
  refused, and falls back to the launch default; picking again re-saves.
- **Why:** there used to be a third renderer here, a fork of the desktop GL one
  switched at 21 places by `TORIRS_GL_ES2` and later split into its own pair of
  files. It re-expressed 32-bit indices into 16-bit windows every frame, issued
  a draw per model, and retained nothing of the scene; the GLES2 renderer bakes
  the scene once into 16-bit pages, streams one index buffer a frame, and on
  the depth path draws most of the static world as array ranges with no
  indices at all. Keeping the fork meant every fix landing twice and the slower
  renderer being the one in the browser.
- **Verification:** `grep -c TORIRS_GL_ES2` over `src/` is zero outside
  `platform_check.mk`, which forbids it. `make lane-check PLATFORM=web` requires
  `TORIRS_HAVE_GLES2=1` and forbids `TORIRS_HAVE_GL3`, `TORIRS_GL_ES2` and the
  fork's `webgl1_index16` object. (The `platform_web_renderer_webgl1*.c`
  files under `src/platform/` are the web's copy of the ES2 renderer, not that
  fork.)
- **Sources:** [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk),
  [`3rd/trspk/es2/trspk_es2.h`](../3rd/trspk/es2/trspk_es2.h)

### WEB-GL2-000 - The browser has a second, modern GPU renderer

- **Status:** Contract
- **Applies to:** Web `--webgl2` / `--webgl2-zbuffer`
- **Behavior:** The browser lane carries TWO GPU world renderers, in two
  disjoint sets of files, with no preprocessor switch between them and no call
  from one to the other:

  | | core | lane file | context | flags |
  |---|---|---|---|---|
  | WebGL1 | `platform_web_renderer_webgl1_*.c` + `3rd/trspk/es2/` | `platform_web_renderer_webgl1.c` | WebGL1 (OpenGL ES 2.0) | `--webgl1`, `--webgl1-zbuffer` |
  | WebGL2 | `platform_web_renderer_webgl2_*.c` + `3rd/trspk/es3/` | `platform_web_renderer_webgl2.c` | WebGL2 (OpenGL ES 3.0) | `--webgl2`, `--webgl2-zbuffer` |

  The `3rd/trspk` toolkit is shared with the Android renderer of the same
  generation (GPU-FAMILY-001); the renderer files are the browser's own.

  Both are in the module and either can be running: Client Settings switches
  renderer between two frames (device option `RS_CS2_DEVICEOPTION_RENDERER`),
  and a browser that cannot give a WebGL2 context must still be able to run the
  WebGL1 one. They are `TORIRS_RENDERER_KIND_WEBGL2` / `_WEBGL2_DEPTH`,
  appended after the D3D9 entries, and `RS_CS2_RENDERER_MAX` is 9.

  Which context each renderer gets is decided per renderer, not by the runtime.
  `ToriRS_GLContext_Create` takes an `enum ToriRS_GLClient`; SDL passes
  `SDL_GL_CONTEXT_MAJOR_VERSION` through EGL as `EGL_CONTEXT_CLIENT_VERSION`,
  and emscripten's EGL maps 2 to a WebGL1 canvas context and 3 to a WebGL2 one.
- **Why a second renderer rather than a mode of the first:** the WebGL1
  renderer is shared with Android (WEB-GL1-000) and is written to ES 2.0 core.
  Most of what that ceiling costs is not a missing feature but a missing INDEX:
  a 16-bit element cannot reach past 65,536 vertices from wherever the
  attributes are bound, so the retained world is addressed in pages, a draw ends
  at every page crossing, and the painter path cannot index the retained world
  at all -- it copies each drawn model into a GPU ring first, with per-entry
  placement serials, an overwrite guard and a fragmentation compaction with
  hysteresis. Making that conditional inside one renderer would put two shapes
  of the scene bake, the draw sequence, the painter and the depth path in one
  set of files under runtime tests. What is genuinely shared already is shared:
  the bake pipeline, the 28-byte vertex (`TRSPK_VertexGLES2Os1`), the atlas, the
  pose tables and every TRSPK helper. Only the GL layer differs.
- **What the WebGL2 renderer uses that the WebGL1 one cannot:** 32-bit indices
  (the big one: the retained world is indexed where it was baked, so a settled
  static scene is a handful of `glDrawRangeElements` and the resident ring is
  gone); vertex array objects; a std140 uniform block for the world matrix and
  clock; `glVertexAttribIPointer` for the tile/scroll word;
  `GL_UNPACK_ROW_LENGTH` for in-place sub-rectangle texture uploads; sized
  internal formats, including a single-channel `GL_R8` font atlas in place of
  `GL_LUMINANCE_ALPHA`; `glInvalidateFramebuffer` on the client-scaling
  offscreen; `GL_DEPTH_COMPONENT24` renderbuffers; and a readback clipped to the
  letterbox. Neither renderer queries or requires an extension.
- **WebGL2 is not all of OpenGL ES 3.0.** `GL_TEXTURE_SWIZZLE_*` is the piece
  this renderer wanted and cannot have: the font atlas was first written as a
  swizzled `GL_R8` presenting itself as `(1, 1, 1, coverage)`, which compiles,
  links and runs, and produces four `INVALID_ENUM: texParameter` warnings and
  invisible text. Nothing in C catches that -- the swizzle is silently ignored
  and the texture keeps its default -- so the coverage is built in the UI
  fragment shader instead, which is sound because sampler unit 1 in that
  program is a font and nothing else. A GLES3 feature must be checked against
  the WebGL2 spec, not just against `<GLES3/gl3.h>`, and checked in a browser.
- **Failure mode this replaces:** the lane used to pin
  `-sMIN_WEBGL_VERSION=1 -sMAX_WEBGL_VERSION=1`, which made "the WebGL1 renderer
  stays inside ES 2.0" a link-time guarantee -- a GLES3 entry point could not
  resolve to a working context, so a mistake failed on that build rather than in
  someone else's browser. A module containing a WebGL2 renderer cannot keep that
  pin. The guarantee moved into the sources instead: `make lane-check
  PLATFORM=web` runs `tools/webgl_lane_audit.py --es2` over the four WebGL1
  files and fails on any ES 3.0 entry point or token, comments excluded and
  string literals included (a shader's `#version 300 es` is source; a comment
  saying "ES2 has no `GL_UNPACK_ROW_LENGTH`" is documentation of the rule). A
  second pass proves neither renderer reaches for an extension.
- **Verification:** `make -C src lane-check PLATFORM=web` prints `total 0` from
  both audits and requires `-sMAX_WEBGL_VERSION=2`, `TORIRS_HAVE_GLES2=1` and
  `TORIRS_HAVE_WEBGL2=1` while forbidding `-sMAX_WEBGL_VERSION=1`.

  In a browser: `--webgl2` reaches the world and the performance plugin names
  the renderer "WebGL 2"; `--webgl2-zbuffer` names "WebGL 2 (depth buffer)".
  Headless Chrome needs `--enable-unsafe-swiftshader`, because
  `tools/web/browser_probe.py` launches it with `--disable-gpu` and a page with
  no GPU has no WebGL2 at all: `getContext('webgl2')` returns null, emscripten's
  EGL reports `EGL_BAD_MATCH`, and the client falls back to Soft3D. That is a
  property of the probe, not of the renderer.

  What the census says, measured on a settled Lumbridge scene with
  `TORIRS_WEBGL2_DEBUG=1` against `TORIRS_GLES2_DEBUG=1`: **the draw count is
  not where the difference is.** Both index the same 7,187 static faces a frame
  and issue a similar handful of draws (5.6-7.5 against 3.0-7.0), because the
  ES2 ring does its job while the camera is still. The difference is the
  machinery that is not there: the WebGL1 readout also shows ~670 residency
  lookups a frame and a placement whenever the camera reaches new geometry, and
  behind it a 4 x 65,536-vertex GPU ring, its CPU staging buffer, and a 64-bit
  serial per batch entry. A claim that this renderer collapses the world to one
  draw would be wrong, and the census is what says so.
- **Sources:** [`3rd/trspk/es3/trspk_es3.h`](../3rd/trspk/es3/trspk_es3.h),
  [`3rd/trspk/es3/es3_core.h`](../3rd/trspk/es3/es3_core.h),
  [`src/platform/platform_web_renderer_webgl2_painter.c`](../src/platform/platform_web_renderer_webgl2_painter.c),
  [`src/platform/platform_gl_context.h`](../src/platform/platform_gl_context.h),
  [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk),
  [`tools/webgl_lane_audit.py`](../tools/webgl_lane_audit.py)

### WEB-GL2-001 - glGetError waits for the browser's GPU process

- **Status:** Resolved in v4; v3 asks once for each buffer of a zone
- **Applies to:** Web build with WebGL 2 (Chrome; any browser whose GPU work is done in another process)
- **Behavior:** Almost every WebGL call only writes a command down and returns. `getError` has an
  answer, so it returns when the GPU process has done all that was sent before: 0.2 ms as a rule,
  5 ms when it is in the middle of a picture.
- **Failure mode:** v3's `es3_bake_buffer_create` asks after every `bufferData` whether the GPU had
  room. A new map has some 400 buffers, and half of the time that v4's page spent on a map was this
  question (430 of 830 ms over five maps, 2026-12-31). A wait of 5 ms cannot be interrupted, so the
  frame that it fell into was long.
- **Required implementation:** v4 makes the buffers of zones without asking, and asks once for all
  of them, before the next picture. Nothing of them was drawn by then. If one was refused, that
  picture is left out, and the page takes the renderer down as before (`gpu_world_alloc`, `ok:0`).
- **Diagnostics:** `TORIRS_REBUILD_TIMING=1` prints a line for each buffer that is made or deleted.
  In a page each line costs as much as the buffer: measure the length of frames without it.
- **Verification:** `make -C v4 test-browser_buffers`.
- **Sources:** [`v4/platform/web/es3_context_webgl.c`](../v4/platform/web/es3_context_webgl.c),
  [`3rd/trspk/es3/es3_zone.u.c`](../3rd/trspk/es3/es3_zone.u.c)

### WEB-GL2-002 - A draw on the canvas between two pictures shows a black one

- **Status:** Active
- **Applies to:** Web build, WebGL 2
- **Behavior:** The browser empties the canvas' buffer once it has shown it
  (`preserveDrawingBuffer` is false). Any draw or clear on the canvas after
  that, even of one invisible pixel, makes the browser show the buffer again at
  the next refresh. If the next picture is late, that is a black frame of
  16.7 ms or more, the interface with it.
- **Seen:** v4 uploads a sprite by drawing one invisible pixel of it between
  two pictures. While a map loaded, each run of 1,500 to 2,200 shown frames had
  one or two black ones. v3 uploads a sprite in the picture that first shows it.
- **Rule:** What draws outside a picture draws on a framebuffer of its own.
- **Source:** `renderer_es3_upload` in
  [`v4/platform/es3/renderer_es3.c`](../v4/platform/es3/renderer_es3.c)
- **Verification:** [`v4/platform/web/test/shown_frames.mjs`](../v4/platform/web/test/shown_frames.mjs)
  looks at every frame that Chrome shows, and counts the draws outside a picture.

### WEB-GL1-001 - WebGL1 means no extensions

- **Status:** Contract
- **Applies to:** Web `--webgl1`
- **Behavior:** This renderer uses no VAOs, 32-bit element indices, uniform
  blocks, sized GLES3 texture formats, BGRA upload, instancing, derivative,
  depth-texture, or float-texture extensions, and the build disables automatic
  extension enablement. The build no longer pins the maximum WebGL version to 1
  -- it cannot, since the module also contains a WebGL2 renderer (WEB-GL2-000)
  -- so this renderer's ceiling is checked in its sources by
  `tools/webgl_lane_audit.py` instead of by the link. It still RUNS on a WebGL1
  context: `ToriRS_GLContext_Create` is told `TORIRS_GL_CLIENT_ES2` and SDL asks
  the browser for WebGL1 by name.
- **Required alternatives:** those of ANDROID-GLES2-001, because it is that
  renderer: 65,536-vertex pages selected by re-pointing the attributes, plain
  uniforms and ES2 formats, ToriDraw ARGB swizzled to RGBA at upload, a
  2048x2048 world atlas (256 slots) whatever limit the browser reports.
- **Also absent, and not obvious:** `GL_UNPACK_ROW_LENGTH`. It is a
  GLES3/desktop pixel-store parameter, so a sub-rectangle of a wider CPU buffer
  cannot be handed to `glTexSubImage2D` in place — the rows must be packed into
  a tight staging buffer first. Both GPU backends run that same packed path so a
  bug in it cannot hide on the host nobody tests.
- **Reason:** The renderer must work on a conforming WebGL1 implementation,
  rather than only on browsers that happen to expose a desktop-like extension
  set. It is also the Android lane's renderer, where the target genuinely is
  ES 2.0 with no extensions, so a WebGL2-shaped fix landing here would break a
  phone. The modern feature set has its own renderer (WEB-GL2-000).
- **Browser specifics the shared code does not see:** depth and stencil are
  fixed when the SDL WINDOW is created (SDL's emscripten backend chooses its
  EGL config there), so `platform_sdl2.c` asks for depth 24 and stencil 0 on
  this lane; `ToriRS_GLContext_SetSwapInterval` is a no-op here because
  emscripten's `eglSwapInterval` re-times the main loop, which `main.c` owns;
  and no `glGetError` runs per frame, because in a browser it is a synchronous
  round trip to the GPU process.
- **Sources:** [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`3rd/trspk/es2/es2_core.h`](../3rd/trspk/es2/es2_core.h),
  [`src/platform/platform_sdl2.c`](../src/platform/platform_sdl2.c),
  [`src/platform/platform_gl_context_sdl.c`](../src/platform/platform_gl_context_sdl.c)

### ANDROID-GLES2-001 - The GLES2 renderer, with no extensions

- **Status:** Contract
- **Applies to:** Android `--gles2` / `--gles2-zbuffer`; Web `--webgl1` /
  `--webgl1-zbuffer` (WEB-GL1-000)
- **Behavior:** The GPU path on both lanes is
  the GLES2 renderer (each lane's `*_{core,ui,painter,zbuffer}.c` copy,
  GPU-FAMILY-001) -- OpenGL ES 2.0 core and nothing else. It is not a build of the GL3 renderer, and it replaced
  the WebGL1 fork of that renderer on both hosts. Its retained model is
  the D3D9 renderer's (WINDOWS-D3D9-CORE-001 / -ZBUFFER-001 / -UPLOAD-001 /
  -2D-001), because that is the model that already answers a 2013 phone's
  questions:
  - geometry baked once into 65,536-vertex pages (Batch16 for the scene, a
    paged arena otherwise), addressed with `uint16` page-local indices; the
    page is selected by re-pointing the vertex attributes, never by a
    base-vertex draw or a 32-bit index;
  - one 2048x2048 world atlas for every texture, scrolling ones included. The
    vertex (`TRSPK_VertexGLES2Os1`, 28 bytes) carries its tile and scroll bytes and
    the fragment shader wraps/clamps the local coordinate per fragment (the GL3
    formula), so the world pass binds one texture and the index stream is never
    split by texture;
  - on the depth path a pose whose faces are all opaque/cutout is drawn as an
    array range (`glDrawArrays`, no indices), coalesced with its neighbours;
    only mixed poses go through per-page index buckets and only genuinely
    blended faces are sorted. Opaque faces run a fragment shader that cannot
    `discard`, so tile-based GPUs keep early depth rejection for them;
  - the 2D stack is a retained sprite atlas, `GL_LUMINANCE_ALPHA` font atlases,
    one streamed vertex ring appended at the head, and a two-sampler rotmask
    draw. Widget models carry the view depth in the vertex's w for
    perspective-correct interpolation through the UI program.
- **Required alternatives (the GLES2 ceiling):** no VAOs (attribute pointers
  re-issued per (buffer, page)), no buffer mapping (glBufferData orphaning +
  glBufferSubData at a ring head), no `GL_UNPACK_ROW_LENGTH` (packed staging
  rows), no sized internal formats, no BGRA (ARGB swizzled at upload, vertex
  colour stored in RGBA byte order), no uniform blocks. NPOT textures are used
  only with `CLAMP_TO_EDGE` and no mipmaps, which core ES2 permits.
- **Flags:** `--gles2` and `--gles2-zbuffer` exist only under
  `TORIRS_HAVE_GLES2` off the web; the browser spells the same renderer
  `--webgl1` / `--webgl1-zbuffer`. Each lane refuses the other's spelling by
  name rather than aliasing it, so a device manifest carrying
  `arg=--webgl1-zbuffer` must be edited to `--gles2-zbuffer`.
  `make lane-check PLATFORM=android` forbids `TORIRS_HAVE_GL3`, `TORIRS_GL_ES2`
  and any `webgl1` object on the command line.
- **Verification:** `grep -c "GL_OES_\|GL_EXT_\|glGetString(GL_EXTENSIONS)"`
  over the four `.c` files is zero; `TORIRS_PERF=1` on the device reports
  `gl_draw_calls` in the tens for a settled scene under `--gles2-zbuffer` and
  `gl_static_vbo_upload_bytes` at zero once the scene is built.
- **Sources:** [`3rd/trspk/es2/es2_core.h`](../3rd/trspk/es2/es2_core.h),
  [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk),
  [`3rd/trspk/gles2/gles2_os1_vertex.h`](../3rd/trspk/gles2/gles2_os1_vertex.h)

### ANDROID-INPUT-001 - A finger's tap is a press and a release in one frame

- **Status:** Fixed 2026-09-02
- **Applies to:** Every touch backend (`input/torirs_touch.c` pushes move,
  down and up together for a tap); a mouse clicked faster than a frame too
- **Behavior:** Every 2D widget was dead to a tap while a long press (a right
  click) worked; then, once taps worked, an inventory tap could drop the item.
- **Cause or reason:** `UITree_InputUpdate` fires a component's on_op/on_click
  on the DOWN (press-edge click) and suppresses the release; the bridge in
  `uitree_interact.c` returned only the UP's result and so lost the click,
  and the press-click latch that swallows the matching release stayed armed
  for a release that had already happened, swallowing the NEXT tap. The
  drop: the inventory grid's slot on_op is the SHIFT-CLICK handler, bound
  only while `keyheld(shift)` -- a soft keyboard's synthesised modifier with
  a lost release makes that true for the whole session.
- **Rules:** the bridge carries a press-edge click across a same-frame UP;
  the latch arms only while the button is still held; `ClientActivity` drops
  SHIFT/CTRL/ALT that come from the virtual keyboard. Tests:
  `test_same_frame_press_release_clicks`, `test_touch_swipe_scrolls_layer`
  (`make -C src test-uitree`).
- **Swipe-to-scroll:** `UIInteraction::touch_scroll` (from `App.touch_ui`):
  a HELD left press inside a layer that needs vertical scrolling scrolls it
  by the finger's travel and presses nothing beneath; a tap still clicks.
- **Levers:** `TORIRS_TOUCH_DEBUG=1` (touch -> canvas mapping, every key edge),
  `TORIRS_LOGIN_DEBUG=1` (`ui_click: hovered/clicked`),
  `TORIRS_CLICK_DEBUG=1` (`invclick:` rows, `clickdbg: send op`).

### ANDROID-INPUT-001 - A feedback overlay must be pass-through, and the touch overlay test must know the game's own windows

- **Status:** Fixed 2026-09-02
- **Applies to:** every touch lane (Android; a desktop with TORIRS_TOUCH_UI)
- **Behavior:** On the mobile gameframe a TAP on the top-left stones (logout,
  chat toggle) ran nothing while a LONG PRESS on the same pixel worked, and a
  finger dragging a list or window turned the camera instead of the widget.
- **Cause 1:** `UIELEM_BUILTIN_INKWELL`, the touch ripple, is a 64x64 late
  root parked at the canvas origin and was missing from the pass-through
  switch in `UITree_ComponentIsPassThrough`. A later root's hit beats an
  earlier one, so it won every hit test over that corner. The minimenu builds
  from components carrying ops and never sees it, which is why the long press
  still worked. `MULTIWAY` and `REBOOT_TIMER` were missing too.
- **Cause 2:** the touch layer's overlay test (`ToriRS_TouchSetOverlayTest`)
  was answered by `App_ChromePointerOwned`, which knows only the debug chrome
  and the plugin panel. Every drag starting over the viewport was therefore a
  camera drag. It now answers `App_PointerOwnedByUi` -- chrome, or anything
  `app_world_mouse_gate` refuses -- so the drag and the click agree about who
  owns a pixel.
- **Rule:** a node that is only feedback needs an entry in that switch (the
  file says so; the click cross carries the same warning). Anything asking
  "is this point the world" asks `app_world_mouse_gate`, not a chrome test.
- **Verification:** `make -C src test-uitree`
  (`test_feedback_overlay_never_takes_a_click`, which asserts the predicate
  directly because the test host never reports the marker visible). On device:
  `TORIRS_HIT_TRACE=1` names the node under a tap, `TORIRS_TOUCH_DEBUG=1`
  prints `touch: drag ... button=LEFT(widget) ... overlay=1`.

### ANDROID-GLES2-003 - The fourth vertex attribute slot is shared, and the rotated-mask draw must leave it enabled

- **Status:** Fixed 2026-09-02
- **Applies to:** Every GLES2 lane (Android, and the web build that shares
  `platform_androidarmv7_renderer_opengles2_*`)
- **Behavior:** The minimap terrain and the compass drew nothing, on every
  identity and every UI path, with two rotated-mask draws per frame, live
  textures and no GL error. The disc showed the 3D world through it.
- **Cause or reason:** The enable-once attribute scheme (2ad46de3b, 2026-09-01)
  put the world's texinfo, the UI's sampler select and the rotated-mask
  program's `a_mask_texcoord` on ONE attribute index (the static assert in
  `platform_androidarmv7_renderer_opengles2_core.c`). `gles2_bind_rotmask_stream` kept its
  older line that switched "the unused texinfo array" off for this draw, and
  re-enabled the mask uv only when arriving from the UI layout. Arriving from
  the world layout -- every frame on the phone, the minimap being the first 2D
  draw after the world pass -- the mask uv array stayed disabled, the shader
  read the constant (0,0), an opaque mask corner, and discarded every
  fragment.
- **Rule:** the shared slot is enabled at init and by every layout; a layout
  switch may re-point it, never disable it. The Adreno 320 note about a stray
  enabled array applied only while the mask uv had its own index.
- **How it was found:** `TORIRS_GLES2_DEBUG=1` shows `rotmask 2.0` draws per
  frame; a one-shot print of each rotmask command (rect, anchors, sprite and
  mask sizes, opaque pixel counts, texture ids) showed identical, sane inputs
  on both identities, which left the draw itself; `TORIRS_GLES2_UI_DEFER=0`
  failed the same way, which left the stream binding.

### ANDROID-GLES2-002 - The dual-core lane runs the world's model stage on the second core

- **Status:** Deprecated 2026-12-28. The code is kept and built only by
  `GLES_DUALCORE=1`; its flags run the single-core renderer, and the setting has no row
- **Applies to:** Android `--gles2-dualcore` / `--gles2-dualcore-zbuffer`
  (`TORIRS_HAVE_GLES2_DUALCORE`, the android lane only)
- **Behavior:** The GLES2 renderer (ANDROID-GLES2-001), unchanged, driven
  through `platform_androidarmv7_renderer_opengles2_dualcore.c`: a persistent worker thread
  replays the frame's world pass on a scratch view of the scene
  (`ToriDraw_SceneScratchViewNew`) and computes each model's pose, cull,
  projection, pick test and face sort one command ahead of the draw. The draw
  thread keeps the frame bus, the vertex-stream gather, the actor bakes, the
  interface and every GL call. The renderer consults a `GLES2ModelStageSource`
  when one is installed (`ToriRS_GLES2::model_stage_source`) and computes the
  stage itself when not, so `--gles2` is byte for byte what it was.
- **Cause or reason:** The target phone (MSM8960: two Krait cores, an Adreno
  320 measured ~2% busy) spends its whole frame on one thread; the per-model
  CPU stage is about a third of it and touches no GL. Measured on the XT1060
  while the client played: both cores online at 1.73 GHz, the process using
  1.0 CPU.
- **Ordering:** The worker is woken at the draw's first `BEGIN_3D`, after the
  frame's scene events (model and animation loads, which write models) have
  run, and joined before `ToriRS_FrameEnd`, which frees the scene's pending
  poses. Results are published per model with a release store and read with
  an acquire; the model pose the worker applied is what the draw's bake reads.
  A frame that exhausts the results arena finishes on the draw thread (the
  inline stage is complete), and the arena grows for the next. The two
  threads BALANCE by claiming: each model is claimed (a CAS per slot) by
  whichever thread reaches it first, so a draw thread that finds result i
  unpublished stages i itself on the scene's own bench instead of waiting,
  and the worker publishes a placeholder for it. Without this the frame was
  paced by the worker's pass (measured 7.8 ms/frame: it also pays the frame
  bus), and the draw stalled on half of all models. The worker also HANDS
  OFF a slot whenever the draw is within `TORIRS_GLES2_DUALCORE_LEAD`
  (default 2) slots behind it, so the two never run in lockstep. Measured
  on OSRS239 (draw thread CPU, simpleperf): 12.26 → 11.66 ms/frame, of
  which ~1.2 ms is still the draw waiting: the worker's per-model cost
  (it re-runs the frame bus) exceeds the draw's remainder. The next lever
  is for the worker to publish the translated command with its result.
- **Verification:** `make -C src test-gles2-dualcore-stage` (host, GL-free):
  the stage on a scratch view against the stage on the scene -- cull, pick,
  depth, sorted order -- interleaved, on both scene tiers, plus arena
  exhaustion and view sync. On device: `TORIRS_GLES2_DUALCORE_DEBUG=1` prints
  a line every 300 frames (`stalls`, `desyncs`, `exhausted-frames`,
  `reprojected` should sit at or near zero); `TORIRS_GLES2_DUALCORE=0` is the
  single-threaded control arm on the same binary.
- **Per-scene, not per-process:** everything the stage reaches must live on
  the scene it runs on. The radix sort's count tables were file statics until
  2026-09-02; the frame thread (scene) and the worker (view) scattering
  through one table at once scrambled both face orders (visible as flicker
  on OSRS239) and, through a foreign face index in the priority partition,
  a SIGSEGV on the worker. `case_concurrent_sort` in the stage test holds
  two benches sorting at once to a serial reference, and the makefile runs
  the suite a second time with `TORIDRAW_SORT_BITONIC_MAX=4` so the host
  takes the radix path the phone's neon32 lane takes past 64 keys.
- **Limits:** A model that appears in two `DRAW_MODEL` commands of one frame
  is not covered (the draw may bake it under the worker's second pose); the
  walk emits each element once. Env-resolved `static` caches inside the
  emitter and the kernels are settled by the warm-up frame(s)
  (`TORIRS_GLES2_DUALCORE_WARMUP`, default 1) before the worker starts.
- **Sources:**
  [`src/platform/platform_androidarmv7_renderer_opengles2_dualcore.c`](../src/platform/platform_androidarmv7_renderer_opengles2_dualcore.c),
  [`src/platform/platform_androidarmv7_renderer_opengles2_dualcore_stage.c`](../src/platform/platform_androidarmv7_renderer_opengles2_dualcore_stage.c),
  [`3rd/trspk/es2/es2_core.h`](../3rd/trspk/es2/es2_core.h)
  (`GLES2ModelStageSource`),
  [`3rd/toridraw/toridraw.c`](../3rd/toridraw/toridraw.c) (scratch views),
  [`src/render/torirs_frame.c`](../src/render/torirs_frame.c)
  (`ToriRS_FrameBeginWorldOnly`)
- **Since 2026-12-03** the lane is renderer-independent
  ([`platform_androidarmv7_renderer_dualcore.c`](../src/platform/platform_androidarmv7_renderer_dualcore.c));
  the file named above is now the GLES2 adapter, and the GLES3 painter is the
  lane's second user (ANDROID-GLES3-DUALCORE-001). The worker no longer
  replays the bus: the draw translates each pass into a feed the worker reads,
  and the frame bus prepares every pose on the draw thread before it publishes
  the command (`ToriRS_Frame::prepare_gpu_poses`), so the worker only reads
  models.

### ANDROID-GLES3-DUALCORE-001 - The GLES3 painter on the same dual-core lane

- **Status:** Deprecated 2026-12-28. The code is kept and built only by
  `GLES_DUALCORE=1`; its flags run the single-core renderer, and the setting has no row
- **Applies to:** Android kind 11 (the GLES3 painter) under `--gles3-dualcore`,
  or with the saved Dual-core setting on (device option 37,
  `RS_CS2_DEVICEOPTION_DUAL_CORE`; Client Settings' "Dual-core renderer" row, shown
  under kinds 3 and 11 only). `TORIRS_HAVE_GLES3_DUALCORE`, the android lane
  only. Default OFF.
- **Behavior:** Exactly ANDROID-GLES2-002's lane, the same code: one
  `platform_androidarmv7_renderer_dualcore.c` drives either core through a
  table of the renderer's own steps (`ToriPlatformAndroid_Renderer_DualCore_Ops`:
  frame begin/commands/end/prefill, execute, prefetch, the stage-source
  hook). The ES3 adapter
  ([`platform_androidarmv7_renderer_opengles3_dualcore.c`](../src/platform/platform_androidarmv7_renderer_opengles3_dualcore.c))
  installs an `ES3ModelStageSource` on the core for the frame;
  `es3p_draw_model` consults it before its first early return, as
  `es2p_draw_model` does, and with it out the GLES3 painter is the `--gles3`
  lane. The depth and OSRS ES3 renderers have no adapter (the depth consumer
  keys poses on "no source installed" and was never run under one); the
  adapter asserts a painter.
- **Ordering (the same contract as ANDROID-GLES2-002, held by the same
  code):** the worker is woken from `es3p_begin_3d`'s `begin_3d` hook, after
  the frame's scene events; every pose is prepared by the frame bus on the
  draw thread before its command is published to the feed (release), so
  the worker never writes a model; results and face orders are published
  with a release and read with an acquire; the worker is joined before
  `ToriRS_FrameEnd` (pending poses freed there) and before
  `es3p_render_frame_bake` (the zones' bake; `_prefill`, the world build's,
  until 2026-12-13). `take` is asked for
  every DRAW_MODEL in dispatch order, before any early return, so results
  pair with asks by count.
- **Verification:** the stage test as ANDROID-GLES2-002. On device:
  `TORIRS_GLES3_DUALCORE_DEBUG=1` (the `gles3-dualcore:` line), `TORIRS_GLES3_DUALCORE=0`
  the control arm, and `TORIRS_GLES3_DUALCORE_ENABLED_AB=1` alternates dual and
  inline every 300 frames of one launch, naming the arm on each line.
- **Sources:**
  [`src/platform/platform_androidarmv7_renderer_dualcore.c`](../src/platform/platform_androidarmv7_renderer_dualcore.c),
  [`src/platform/platform_androidarmv7_renderer_opengles3_dualcore.c`](../src/platform/platform_androidarmv7_renderer_opengles3_dualcore.c),
  [`3rd/trspk/es3/es3_core.h`](../3rd/trspk/es3/es3_core.h) (`ES3ModelStageSource`),
  [`src/main/main_renderer_gles3.c`](../src/main/main_renderer_gles3.c) (`gles3_dualcore_follow`)

### GPU-ATTRIB-001 - A constant vertex attribute costs memory for every vertex, at every draw (Adreno 320)

- **Status:** Resolved guardrail (`5a40d8227`, 2026-12-29)
- **Applies to:** every OpenGL ES renderer (Android and Web). Measured on the
  Moto X gen 1 (XT1060, Adreno 320, Android 5.1). Desktop GL3's Post-TFA
  renderer still has constant attributes; there it is not measured.
- **Behavior or symptom:** Zoomed out, the phone drew 5 pictures a second with
  one core at 99 %, three quarters of that in the kernel. The picture was right
  and there was no GL error. Near views looked healthy, so tests at the usual
  camera distance did not show it.
- **Cause or reason:** A constant attribute is one whose array is not enabled
  and whose value is set with `glVertexAttrib4f`. This driver writes that one
  value out for EVERY vertex between the first and the last a draw names, at
  EVERY draw, into memory it takes fresh from the kernel. Each world draw had
  one, the zone's origin: 20,000 page faults a second, 115 ms of draw calls a
  picture.
- **Rule:** what is the same for a whole draw is a **uniform**. A shader
  declares only the attributes its vertex has; two vertex layouts get two vertex
  stages. Setting the constant less often does not help: the attribute must
  leave the shader.
- **Verification:** far view, camera turning, 20 fps cap, before and after, page
  faults a second in brackets: ES 3 painter 5.5 (20,800) and 20 (310); ES 2
  painter 5.5 (20,600) and 20 (190); z-buffer 19 (2,400) and 20 (280); Sailing
  16 (4,800) and 20 (510); Post-TFA 14 (5,100) and 20 (450). Count the process's
  minor faults (`/proc/<pid>/stat`): thousands a second in a still scene is this
  fault or one like it.
- **Not cures:** `glFlush` every 64 draws hid most of it, and costs a tile GPU
  extra passes.
- **Sources:** [`3rd/trspk/es3/es3_shaders.h`](../3rd/trspk/es3/es3_shaders.h)
  (`ES3_WORLD_ZONE_ORIGIN`), [`3rd/trspk/es2/`](../3rd/trspk/es2/)

### ANDROID-GPU-001 - A stray enabled attribute array drops the draw, silently (Adreno 320)

- **Status:** Resolved guardrail
- **Applies to:** Android GLES2 and GLES3
- **Behavior or symptom:** The minimap's and the compass's rotated-mask draw
  was missing. Only `glGetError` right after the draw told of it.
- **Cause or reason:** An attribute array was enabled that the program in use
  does not have.
- **Rule:** the arrays that are enabled are those of the program. ANDROID-GLES2-003
  is the same rule from the other side: the array it needs was disabled.
- **Verification:** `TORIRS_ES3_DEBUG=1` / `TORIRS_GLES2_DEBUG=1` checks after
  each such draw. Not in a release: the check drains the GPU's queue.
- **Sources:** [`src/platform/platform_androidarmv7_renderer_opengles3_ui.c`](../src/platform/platform_androidarmv7_renderer_opengles3_ui.c),
  [`src/platform/platform_androidarmv7_renderer_opengles2_core.c`](../src/platform/platform_androidarmv7_renderer_opengles2_core.c)

### ANDROID-GPU-002 - A draw can miss the end of what glBufferSubData wrote last (Adreno 320)

- **Status:** Limitation of the driver; the client avoids it
- **Applies to:** Moto X gen 1. Seen in v4, 2026-12-30; not seen in v3
- **Behavior or symptom:** Npcs that stand still (scorpions near Al Kharid)
  lost a part, a tail or a claw, for one picture.
- **Cause or reason:** v4 wrote npcs into buffers that last, many times a
  second, with `glBufferSubData`, while pictures were being drawn from them. The
  bytes arrive, but the next draw sometimes does not read the last of them. That
  the driver is at fault is a conclusion from tests; nobody can look into it.
- **Rule:** what changes often goes into the per-picture stream, never into a
  lasting buffer that a picture in flight may read. Where that must be done,
  write with `glMapBufferRange` and `GL_MAP_INVALIDATE_RANGE_BIT`.
- **Verification:** the same walk, checksums over whole pictures: 27 of 316
  pictures wrong with `glBufferSubData`, 0 of 315 with mapped writes, 0 of 503
  once such npcs were no longer kept. v3's reference: 0 of 2,009. v3 writes a
  lasting page when an animated loc first shows a pose; how often it did so in
  those runs was not counted.

### ANDROID-GPU-003 - Making or deleting a buffer sometimes waits for the GPU

- **Status:** Limitation of the driver
- **Applies to:** Moto X gen 1
- **Behavior or symptom:** Making a buffer usually takes 0.5 to 0.6 ms, whatever
  its size (16 KB 0.52 ms, 640 KB 0.76 ms), but now and then 7 to 22 ms. A
  delete takes 0.16 to 0.19 ms, now and then 11 to 18.
- **Cause or reason:** the fixed cost is the kernel taking pages, clearing them
  and entering them for the GPU. The long ones fit a wait for the picture being
  drawn: they are commonest for the first new buffer after a picture was handed
  over, and rare once there was one long wait. Likely, not proven.
- **Rule:** price a new buffer apart from the bytes that go into it (about
  0.7 ms a MB). Reuse a free buffer of the right size before making one. Do not
  orphan a store with `glBufferData(NULL)` to avoid a wait: that is this call.
- **Tried and left:** one size of buffer for every zone part (zone-pages, 2026-12-29):
  no fewer late pictures, about 80 MB more memory.
- **Other prices on the same phone:** a piece of the texture atlas 0.2 to 0.3 ms,
  the very first 35; the swap 1.5 to 2.2 ms, now and then 12 to 44; the first
  draws after a new map up to 21 ms.

### GPU-ZONES-001 - The main loop must step the renderer's zones once a picture

- **Status:** Contract
- **Applies to:** every GPU renderer that keeps zones, whoever drives it (v3's
  loop, v4's, a tool's)
- **Behavior or symptom when it is missed:** nothing looks wrong. No dropped
  zone's buffer is ever freed or used again; v4 reached 1.8 GB and the limit of
  zone parts after 65 maps (`2806c3787`).
- **Cause or reason:** a buffer may go only when no picture in flight reads it,
  and pictures are counted in `trspk_bake_host_step`. v3 calls that from
  `main_frame.c` and `main_slice.c`, not from the renderer.
- **The rest of the contract, for a new caller:** `trspk_host_player` when the
  player's zone changes (the farthest zones are given up first);
  `trspk_host_losses` after a lost context (every part is to be sent again);
  `trspk_host_zone_claim` for a zone that comes back with the same content (what
  the GPU still holds is neither baked nor sent again).
- **How it came about:** the head of `trspk_zone.h` is the whole contract
  (bound, held, dropped; the budget; reuse). The measurements behind it are in
  the commits: kept by rules and not by a hash (`49f4a09dc`), parts of 128 KB
  written once (`5cff656e1`), held zones (`769cedc71`), an anchor so that a moved
  map bakes no pose again (`da7c592e1`), a part's models in the order they came,
  283 draws to 128 on the Moto X (`31a2d9f93`), one baked frame for each
  animated loc (`a6ee54f45`).
- **Sources:** [`3rd/trspk/core/trspk_zone.h`](../3rd/trspk/core/trspk_zone.h),
  [`3rd/trspk/core/trspk_bake.h`](../3rd/trspk/core/trspk_bake.h),
  [`3rd/trspk/core/trspk_host.h`](../3rd/trspk/core/trspk_host.h),
  [`src/app/app_world_stream.c`](../src/app/app_world_stream.c)

### DESKTOP-GL-003 - A second write into one buffer waits for the first (Apple's OpenGL)

- **Status:** Resolved guardrail (`922ea1df0`, 2026-12-27)
- **Applies to:** macOS, OpenGL 3
- **Behavior or symptom:** single upload calls of 50 to 500 ms on a busy
  machine, and lost frames with the world on the screen.
- **Cause or reason:** a second `glBufferSubData` into the same buffer waits
  until the first has reached the GPU.
- **Rule:** a zone's part goes up in one call, into a buffer that nothing has
  been written to since it was last free.
- **Verification:** time in the upload calls a GB: in pieces 540 ms, each zone in
  one call 170. A flush after the pieces changed nothing. In a browser an upload
  is a copy into a queue, and pieces are fine there.
- **Sources:** [`3rd/trspk/core/trspk_zone.h`](../3rd/trspk/core/trspk_zone.h) (THE RULES)

### GPU-DECOR-001 - A plain depth buffer lets rounding decide where a decoration lies in its wall

- **Status:** Accepted: the depth-buffer renderers do nothing about it
- **Applies to:** every renderer kind with a plain depth buffer
- **Behavior or symptom:** 8 of the 59 faces of Lumbridge castle's black crosses lie
  exactly in the wall's plane. A painter draws them after the wall; a depth buffer
  decides each pixel by rounding, so parts of the black cross can be missing.
- **Rule (the owner, 2026-12-31):** the z-buffer renderer is literally that. Nothing
  is moved, biased or ordered for its sake. Adjustments of this kind belong to the RS
  z-buffer renderer.
- **Not the same:** a decoration through a diagonal wall has a model on each side, and
  the depth list keeps the one on the camera's side. That says which model is drawn,
  and moves nothing.
- **Verification:** `make -C src test-painters-terrain-levels`.
- **Source:** [`src/painters/painters_bucket.u.c`](../src/painters/painters_bucket.u.c)

### GPU-SPRITE-001 - A sprite goes up when it is first drawn, and the interface's scale layer makes that dear

- **Status:** Contract, with a workaround in v4 (`cb0a32887`)
- **Applies to:** the ES3 renderer where the interface is drawn at another size
  than the window's
- **Behavior or symptom:** v4 sends a sprite ahead of time by drawing one unseen
  pixel of it, as there is no call that only uploads. On the Moto X each cost
  30 ms and then a wait of up to 0.5 s; the first map took 11.4 s.
- **Cause or reason:** a 2D pass at a scale is drawn into a layer as large as
  the picture, which is then laid over the whole of it: two full passes on a
  tile GPU for one pixel.
- **Workaround:** the scale is off for that pixel (0.3 ms) and on again after it.
  The first map then took 2.2 s.
- **Sources:** v4 `platform/renderer_gpu.c` (`send_sprite`)

### ANDROID-GPU-004 - Take a config without multisampling by hand

- **Status:** Contract
- **Applies to:** Android, EGL
- **Behavior or symptom:** `eglChooseConfig` may put a config with 4x
  multisampling first though none was asked for.
- **Cause or reason:** `EGL_SAMPLES` means "at least", so 0 matches 4.
- **Workaround or required alternative:** walk the list and take the first
  config with no sample buffers.
- **Sources:** [`src/platform/platform_android_gl.c`](../src/platform/platform_android_gl.c)

### ANDROID-GPU-005 - A 16-bit depth buffer cannot tell a banner from its wall

- **Status:** Contract for v4: 24 bits, and 16 only where there are no 24
- **Applies to:** the GLES3 z-buffer renderer
- **Behavior or symptom:** v3 asks for 16 bits. At 2,000 units, a phone's usual
  camera distance, their smallest step is 1.2 units; some banners hang 1 unit
  before their wall, and the two mix. v4 asks for 24 bits and falls back to 16.
- **Cost:** none that could be seen on the Adreno 320. GPU cycles a picture with
  16 / 24 bits: 2.19 and 2.07 / 2.20 and 2.18 million on a walk (two runs each),
  2.64 / 2.67 in a fight (one each).
- **Sources:** v4 `platform/es3/renderer_es3.c`

### ANDROID-CPU-001 - The phone switches its second core off when the client is not busy enough

- **Status:** Contract, and no fault: nothing needs a cure
- **Applies to:** Moto X gen 1 (two Krait cores, Motorola's 3.4 kernel)
- **Behavior or symptom:** v3 had both cores on in every look, v4 in about half
  of them, for it has less to do: about 12 million cycles a picture on the walk
  against v3's 16. v3 walks the whole interface in each frame, which alone is
  138 ms of a second against 14. Left alone, v4 has no more long frames for it.
- **Trap:** asking the phone during a run (`dumpsys` every 1.6 s) costs a client
  on one core most of its long frames, and one on two cores nothing. That made v4
  look worse than v3 for a while. A higher priority for the game thread showed no
  clear gain in quiet runs.
- **Also:** `sched_setaffinity` returns 0 and does nothing on this kernel, so a
  thread cannot be tied to a core. The kernel's cycle counter is lost, until a
  restart, when the second core seems to go off during a measurement
  (`unable to request IRQ26`).
- **Verification:** `/sys/devices/system/cpu/online`, looked at rarely. Count
  gaps in screen refreshes of 16.7 ms, not "over 50 ms".
- **Sources:** [`src/platform/platform_androidarmv7_renderer_dualcore.c`](../src/platform/platform_androidarmv7_renderer_dualcore.c)
  (`dualcore_pin_to_cpu`)

### ANDROID-NET-001 - Android has no lookup for `.local` names

- **Status:** Contract
- **Applies to:** Android (measured on 5.1)
- **Behavior or symptom:** `getaddrinfo` fails for `<machine>.local`, in 15 to
  26 ms, where a Mac answers.
- **Workaround or required alternative:** after the system's lookup failed, and
  only for a `.local` name, the client asks by multicast itself.
- **Sources:** [`src/platform/sockstream.c`](../src/platform/sockstream.c)

### ANDROID-MEASURE-001 - What spoils a measurement on the phone

- **Status:** Contract
- **Applies to:** any run on the Moto X
- Asking the phone during a run (`dumpsys`, `top`) is work on the same two cores,
  and can turn a result round. Let the client write its own numbers, and read them
  afterwards.
- The screen saver covers the game after three minutes without a touch, and the
  run goes on without it: send `input keyevent 224` every 45 s and look at the
  last picture.
- The clock moves by itself between 918 and 1728 MHz: compare cycles at the
  clock of the core that the thread runs on, not percent.
- Prove the camera from the picture's matrix, in both clients that are compared.
  `TORIRS_SIM_KEYHOLD` turned nothing in v3 on Android, before the login or
  after: v3's camera stood still while v4's turned.
- v3 after `--replay-from` can show other models than when it plays up to there
  (idx4708: 178 faces where there are 1,440). Compare a jump only with a jump.
- `adb shell` ends its lines with CR LF: a thread name taken from it matches
  nothing until `tr -d '\r'`.
- `rm` on the phone asks and waits for ever: `rm -rf ... </dev/null`.
- `TORIRS_ORBIT_CAM` is cut to a zoom of 2160 unless the unlocked band applies,
  so a rig may never see the owner's far view. Name the renderer and print the
  camera's distance.
- Keep the exact `libtorirs.so` of a profiled install, or its addresses can no
  longer be read.

### ANDROID-AUDIO-001 - The device is OpenSL ES, and it stops with the activity

- **Status:** Contract
- **Applies to:** Android
- **Behavior:** `platform_audio_opensles.c` opens an Android simple buffer
  queue player and mixes `ToriRS_Mixer` on OpenSL ES's own callback thread,
  four 20ms blocks in flight; the game thread submits under a plain mutex. It
  is the SDL2 backend's shape (DESKTOP-AUDIO-001's callback mode), not the
  browser's scheduled-block one, because a device callback is what keeps the
  music continuous across the hundreds of milliseconds a world rebuild costs on
  this hardware. Three things Android decides rather than the client:
  - **OpenSL ES, not AAudio.** AAudio does not exist below API 26 and this
    lane's floor is 21, on a 2013 armv7 phone. One backend serves every device
    the APK installs on, and 80ms of queue is not a latency this client can
    perceive -- an effect's trigger already arrived on a 600ms server tick.
  - **22050Hz is asked for anyway.** No phone runs its mixer there, so
    AudioFlinger resamples. The alternative is resampling every clip, voice and
    synthesised music frame on the CPU this lane is shortest of, to hand the
    platform something it will resample regardless.
  - **The player is parked when the Surface goes.** The frame loop keeps
    running with no Surface (the world ticks, the socket drains), so nothing
    else in this lane would stop the sound and the client would sing from the
    recents list. `PlatformAudio_Update` reads `PlatformAndroid_Window()` once
    a frame and pauses/resumes the player; pause keeps the queue, so returning
    is one call and no re-prime.

  `SL_ANDROID_STREAM_MEDIA` is set explicitly, before Realize, through the one
  interface OpenSL ES allows on an unrealized object -- it is what puts the
  client under the volume rocker while it is in front.
- **Verification:** on a device, with `TORIRS_AUDIO_TRACE=1` in the data root's
  `env.txt`, `adb shell dumpsys media.audio_flinger` lists one **active** track
  for the client's pid at `SRate 22050`, `Type 3` (music) and `UndFrmCnt 0`;
  its `Server` position advances by ~22050 frames a second. Pressing Home flips
  the same row to inactive and `P`, and its position freezes. On exit the
  client's own ledger reports `stream 0 dropped / 0 starved`.
- **Sources:** [`src/platform/platform_audio_opensles.c`](../src/platform/platform_audio_opensles.c),
  [`src/platform/platform_audio_capture.c`](../src/platform/platform_audio_capture.c),
  [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk)

### ANDROID-UI-001 - A non-integer interface scale samples the canvas, and nearest deforms small text

- **Status:** Contract
- **Applies to:** Android (and any lane whose interface scale is not 100% or a
  whole multiple)
- **Behavior:** On the phone the minimap orbs' numbers came out misshapen --
  a `9` with a squat loop, stems 1px on one digit and 2px on the next -- while
  the same glyphs at 100% were exact.
- **Cause or reason:** interface scale (device option 27) makes the CANVAS
  smaller than the surface and the present scales it back up: 125% is
  956x576 into 1196x720, a ratio of 1.251, so every fourth column and row is
  duplicated. Device option 15 picks the sampler, and this phone had it stored
  as `0` (nearest), which is what turns that duplication into a deformed
  glyph. It is not a font bug and not an orb bug: the whole canvas is
  resampled, and small green digits on a dark orb are just where the eye
  catches it first.
- **Verification:** on the device, in the data root's `preferences.ini`,
  `[device_options] 15=0` with `27=125` reproduces it; `15=2` (the client's
  own default -- bicubic in the cache's enum, `GL_LINEAR` in this renderer)
  fixes it at the same scale, and `27=100` fixes it at the same sampler.
  Screenshot the orbs with `adb exec-out screencap -p` and magnify: the
  landscape content sits in a portrait frame, so crop first and rotate after.
- **Note:** only the GLES2 lane reads the mode
  (`ToriRS_GLES2_SetInterfaceScaleMode`). Android's software present stores it
  in `PlatformWindow_SetInterfaceScaleMode` and its blit samples nearest
  regardless, so a scaled software frame on this lane cannot be smoothed.
- **Sources:** [`src/platform/platform_androidarmv7_renderer_opengles2_core.c`](../src/platform/platform_androidarmv7_renderer_opengles2_core.c),
  [`src/platform/platform_android.c`](../src/platform/platform_android.c),
  [`src/game/rs_cs2_host.c`](../src/game/rs_cs2_host.c)

### ANDROID-DEVICE-001 - The battery and the link are Android's answers, and the pre-24 lane needs the broadcast

- **Status:** Contract
- **Applies to:** Android (every other lane keeps the seeded "100%, charging,
  wifi")
- **Behavior:** Three CS2 opcodes ask what the device's power and network are
  -- `MOBILE_BATTERYLEVEL` (6524), `MOBILE_BATTERYCHARGING` (6525) and
  `MOBILE_WIFIAVAILABLE` (6526). They used to push literals, so a phone at 8%
  on cellular read as full and on wifi.
- **Cause or reason:** only Java can answer. `ClientActivity` registers a
  receiver for the sticky `ACTION_BATTERY_CHANGED` (which is why the first
  report happens at boot rather than at the next percent) and, for the link, a
  `registerDefaultNetworkCallback` on API 24+ and a `CONNECTIVITY_ACTION`
  receiver below it. The pre-24 receiver is not optional: measured on an API 22
  phone, a battery tick can be minutes away, and until one arrives the client
  would keep reporting a link that is gone. Anything connected that is not
  cellular counts as wifi -- what a script does with the answer is decide
  whether the connection is the metered one.
- **How it travels:** `nativeDeviceStatus` -> latest-value state under the
  platform's lock -> `PlatformWindow_PollCommands` pushes
  `TORIRS_CMD_DEVICE_STATUS` only when one of the three changes -> the app
  calls `RS_CS2Host_SetDeviceStatus`. Level state, coalesced at the drain, for
  the reason the keyboard inset is (ANDROID-INPUT-001's neighbour): a phone
  reports its battery every percent, and a per-frame command for a value that
  moves once a minute is noise in the record.
- **Verification:** put `TORIRS_DEVICE_DEBUG=1` in the data root's `env.txt`,
  then drive the battery service:

  ```text
  adb shell dumpsys battery set level 42     -> device status -> battery 42% ...
  adb shell dumpsys battery set status 3     -> ... charging 0 ...
  adb shell dumpsys battery reset            -> back to the real reading
  ```

  `adb shell svc wifi disable` is **not** a way to test the link half: on API
  22 the shell uid is refused and `settings get global wifi_on` stays `1`, so
  the absence of a report proves nothing.
- **Sources:** [`android/src/main/java/com/torirs/client/ClientActivity.java`](../android/src/main/java/com/torirs/client/ClientActivity.java),
  [`src/platform/platform_android.c`](../src/platform/platform_android.c),
  [`src/game/rs_cs2_host.c`](../src/game/rs_cs2_host.c),
  [`src/cmd/cmdbus.h`](../src/cmd/cmdbus.h)

### ANDROID-CHROME-001 - A phone's plugins open from a handle over the game (until 2026-10-28 there was no launcher)

- **Status:** Resolved. Since 2026-12-28 (`171f8a984`) a draggable handle at
  the edge of the screen opens the rail and a page over the game, painted with
  Views by `android/src/main/java/com/torirs/client/ChromeSurfaces.java`; it
  keeps clear of the interface that is drawn. An app older than that class, and
  low memory mode, keep the edge tab of 2026-10-28 (`f41111f0cc`,
  `PluginTabView.java`), which toggles the in-canvas plugin window with
  `TORIRS_CMD_PLUGIN_CHROME_TOGGLE`. That commit also removed the pop-out nav
  column and the gameframe plugins (the Stone Drawer included). Everything
  below is the record of the gap as it was before, and describes no client of
  today.
- **Applies to:** Android (and any other lane whose chrome falls back to
  BUFFER, but on desktop the pop-out column covers for it)
- **Behavior:** a screen-space plugin overlay draws on the phone -- the
  performance display is the one verified on the XT1060 -- but there is no
  plugin rail and no way to open a plugin PAGE. `Manage Plugins`, the XP
  tracker panel and every other windowed plugin are unreachable, with nothing
  on screen saying so.
- **Cause or reason:** three things stack, and only the third is Android's.
  1. `platform.mk` leaves `PLATFORM_CHROME_EXEC_SRC` empty for this lane
     (`platform.mk:839`), so `torirs_chrome_exec.c` binds its internal BUFFER
     sink. This is deliberate and enforced: `LANE_FORBID_android` names
     `TORIRS_CHROME_EXEC_WEB_AVAILABLE`,
     `TORIRS_CHROME_EXEC_BROWSER_AVAILABLE` and both sources, and
     `CHROME_EXEC_FORBID_LEGACY` names the deleted
     `ui/torirs_chrome_exec_android.c`. The WebView that used to be here was
     removed for the memory and thread cost measured in
     `docs/archive/2026-08/android_architecture.md`.
  2. The rail's page allocation is **presenter-owned** --
     `app->plugin_rail_layout` is filled only by an executor that publishes
     `ToriRSChromeRailIntent` (`torirs_chrome_exec_web.c`,
     `torirs_chrome_exec_winbrowser.c`, `platform_win32gdi.c`). BUFFER
     publishes none, so there is no rail geometry to press.
  3. The engine's second launcher, the pop-out nav column, needs
     `[role:plugin_nav_column]` (interface 728 child 6) **on screen**. The
     mobile toplevel mounts 728 hidden, and a hidden column hands its
     destinations back to the rail by design
     (`revconfig/osrs239/client_revconfig_osrs239.ini`,
     `torirs_plugin_popout_nav.u.c`, since removed). That is why Linux -- BUFFER
     chrome too -- is fine and the phone is not: on desktop the column is
     visible and does the job.
  4. The third launcher is a profile-authored component carrying
     `option_action=PLUGIN_PANEL`, which `app_minimenu.c` turns into
     `app_plugin_window_set_open`. Only `revconfig/rs245_2lc` authors one
     (`manage_plugins_button`, bottom of the logout tab). The osrs239 dat2
     profile authors none, because on desktop it has the nav column.
- **What is NOT missing:** the window itself. BUFFER is, in
  `torirs_chrome_exec.h`'s words, "an internal sink for that stream because
  the same model already draws itself in the game canvas" -- `app->plugin_ui`
  is a full `ToriRSChrome` with widgets, dropdowns and focus, and
  `app_chrome.c` emits its primitives into the frame. So the missing piece is
  a **launcher**, not a WebView port, which is a much smaller job than the
  removed executor was. `TORIRS_CMD_PLUGIN_CHROME_TOGGLE` is already wired
  from the command bus to that call in `app_frame.c` and has **no producer
  anywhere in the tree**; a caller for it is the smallest launcher there is.
  (`ui/torirs_chrome_panel_draw.c` is NOT this path -- it transforms
  plugin-authored panel primitives, and today only its test calls it.)
- **A fourth launcher now exists, on the Stone Drawer.** The mobile gameframe
  (`plugin/plugins/mobile_gameframe.c`) carries a third switch beside its chat
  and keyboard switches -- the OSRS wrench, sprite 785 -- which calls
  `client.plugin_window_show`. A frame that has replaced the lane's chrome
  inherits the ways into the client's own windows the way it already inherits
  the tab strip. Verified on the XT1060 on 2026-09-19: tapping it logs
  `chrome: plugin window executor = buffer (default)` and the roster draws
  in-canvas with working toggles.
- **What is still open:** the switch is on the STONE DRAWER, and
  `preferred_frame=auto` on an OldSchool cache deliberately means the cache's
  own mobile toplevel (interface 601), not this frame -- "selecting this frame
  on an OldSchool lane is how a player gets that look back". So the phone's
  default configuration still has no launcher. Reaching it there wants the
  third kind: an `option_action=PLUGIN_PANEL` component authored in
  `revconfig/osrs239` for the mobile toplevel, the way `revconfig/rs245_2lc`
  authors `manage_plugins_button`.
- **And a smaller one:** on a phone the plugin window covers the switch row, so
  the switch cannot close what it opened. The window's own title-bar X does.
- **Verification:** boot the phone lane with `TORIRS_PLUGINS=1` and a plugin
  set that has both kinds. With `preferred_frame=auto` the screen-space overlay
  appears, no rail appears, and there is no way to open a page.
  `TORIRS_FRAME_ROLE_AUDIT=1` prints which frame won; the Stone Drawer is
  `preferred_frame=mobile-gameframe/stone-drawer` in `preferences.ini`, and the
  id must be **qualified** -- a bare `stone-drawer` is rejected with
  `plugin: invalid saved gameframe`.
- **Sources:** [`src/platform/platform.mk`](../src/platform/platform.mk),
  [`src/platform/platform_check.mk`](../src/platform/platform_check.mk),
  [`src/app.h`](../src/app.h),
  [`src/ui/torirs_chrome_panel_draw.h`](../src/ui/torirs_chrome_panel_draw.h),
  [`docs/archive/2026-08/android_architecture.md`](archive/2026-08/android_architecture.md)

### ANDROID-IO-001 - Plugins can come from io_server; they do not have to be pushed

- **Status:** Contract
- **Applies to:** Android (and every other native lane -- this is the shared
  executor, not a browser path)
- **Behavior:** with `TORIRS_IO_SERVER=<host>[:<port>]` in the data root's
  `env.txt`, or `[io] host=/port=` in the boot manifest, the phone loads
  `script/plugins/plugins.ini`, the Lua each entry names, and each shipped
  asset over HTTP as a plugin asks for it. `tools/android_push_data.sh` is
  then only the cache.
- **Cause or reason:** `stored_file_read` in `platform_x_io.c` has two legs --
  the data root, then `GET /boot/<path>` on the named server -- and
  `platform_x_http.c` is linked on this lane. Nothing about leg 2 is
  browser-only; the web lane is simply the one that has always had to use it.
  Nothing is written back to the data root, deliberately: a local copy is how a
  device ends up running plugins nobody has looked at in weeks. That is not
  hypothetical -- on 2026-09-19 this phone was loading a performance overlay
  from a copy pushed on 2026-09-03, whose Lua predated the V2 plugin definition
  the client had since started requiring, and the only symptom was "plugin
  table must declare a non-empty V2 id".
- **Precedence:** `TORIRS_IO_SERVER` wins over the manifest and is remembered
  as such (`io_server_from_env`), so a one-off debugging run cannot be silently
  undone by a manifest read afterwards. An empty manifest host means "no
  opinion", not "off". Both sides default to port 8088.
- **Verification (XT1060, 2026-09-19):** rename `script/plugins` away on the
  device, point `TORIRS_IO_SERVER` at the Mac, boot. `io_server -v` logs
  `200 ./script/plugins/plugins.ini`, then `performance_display.lua` (11456
  bytes) and every asset, **each fetched exactly once**, and the overlay draws.
- **Sources:** [`src/platform/platform_x_io.c`](../src/platform/platform_x_io.c),
  [`src/platform/platform_x_io.h`](../src/platform/platform_x_io.h),
  [`src/bootmanifest/bootmanifest.c`](../src/bootmanifest/bootmanifest.c),
  [`src/ioserver/io_server_main.c`](../src/ioserver/io_server_main.c)

### GPU-PROJ-001 - The projection is a scale, never a field of view

- **Status:** Resolved defect
- **Applies to:** Desktop `--opengl3`, Web `--webgl1`, Win32/Win64 `--d3d9`
- **Behavior:** ToriDraw projects `screen = coord * scale / z`, where `scale` is
  an integer recomputed per layout from the world viewport height
  (`class159.method5357`). The GPU backends must build their projection matrix
  from that same scale, resolved through
  [`3rd/toridraw/impl/projection/projection.scalar_reference.h`](../3rd/toridraw/impl/projection/projection.scalar_reference.h)
  so the rasterizer and the GPU cannot disagree about what the camera asked for.
  `trspk_compute_pass_matrices` takes the camera's `projection_mode`, `projection_scale`,
  `fov_rpi2048` and `parallel_zoom16` and does that resolution.
- **What was wrong:** It previously took a hardcoded 90-degree field of view,
  which multiplied a hardcoded `512`. That is exactly right when the camera
  happens to sit at the reference's default scale of 512 and wrong by the ratio
  otherwise. At the osrs239 boot viewport the real scale is ~191, so all three
  GPU backends drew the world **2.7x magnified** about the viewport centre while
  Soft3D drew it correctly — same camera, same scene, different size.
- **Why an angle cannot be the interface:** the fov conversion opens with
  `fov >> 1`, so only 320 of the 961 integer scales in [64,1024] are reachable
  and the reference's own 191 is not among them. A backend that takes an angle
  can only ever approximate the rasterizer it is meant to match. This is the
  same finding as the Inferno "orange wedge" (`docs/ORANGE_WEDGE.md` §11-12),
  reaching the GPU backends.
- **Parallel projection:** `TORIDRAW_PROJECTION_MODE_PARALLEL` now builds an
  orthographic matrix from `parallel_zoom16` instead of silently projecting
  perspective.
- **Verification:** Capture the same scene on Soft3D and on the GPU backend and
  compare the 3D viewport. Before: 66.7% of sampled pixels differed by more than
  24/255. After: 7.6%, and 0.3% by more than 96 — the residue is texture
  filtering and scene animation between two independent captures, not geometry.
- **Sources:** [`3rd/trspk/core/trspk_core_math.c`](../3rd/trspk/core/trspk_core_math.c),
  [`3rd/trspk/core/trspk_math.h`](../3rd/trspk/core/trspk_math.h)

### GPU-UPLOAD-001 - GL retained resources upload only when dirty

- **Status:** Contract
- **Applies to:** Desktop `--opengl3`, Web `--webgl1`
- **Behavior:** The same discipline WINDOWS-D3D9-UPLOAD-001 states for D3D9.
  The world atlas allocates its texture storage once and every later write is a
  `glTexSubImage2D` over the merged dirty rectangle. Static model vertices
  upload only when their retained generation changes. The index stream uploads
  once per visible frame, because painter order changes every frame.
- **What was wrong:** the atlas re-uploaded the *entire* 2048x2048 RGBA texture
  (16 MiB) with `glTexImage2D` on every dirty flag — and `glTexImage2D`
  reallocates rather than writes, so the driver also discarded and revalidated
  the texture object each time. One newly-decoded 128x128 tile cost the whole
  atlas.
- **Profile counters:** In a steady unchanged scene `gl_atlas_upload_bytes`,
  `gl_atlas_uploads`, `gl_static_vbo_upload_bytes` and `gl_static_vbo_uploads`
  must all be zero; `gl_ibo_uploads` is expected to be exactly 1 per frame.
  Measured on a settled osrs239 boot: window 0 (boot) carries one 16 MiB atlas
  allocation and one 64 MB static vertex upload; window 1 (steady) carries
  neither, and 120 frames produce 120 index uploads.
- **Sources:** [`src/platform/platform_sdl2_renderer_gl3.c`](../src/platform/platform_sdl2_renderer_gl3.c),
  [`src/platform/platform_web_renderer_webgl1_core.c`](../src/platform/platform_web_renderer_webgl1_core.c)

### WEB-GL1-002 - 16-bit indices used to cost a draw call per visible model

- **Status:** Resolved by replacing the renderer (WEB-GL1-000)
- **Applies to:** Web `--webgl1`
- **Behavior, as it was:** WebGL1 draws with `GL_UNSIGNED_SHORT` and has no
  `glDrawElementsBaseVertex`, so a draw's vertices must lie inside one
  65536-vertex window and the base is folded into the `glVertexAttribPointer`
  offsets. The previous WebGL1 renderer baked static models into one
  1.3M-vertex arena in LOAD order and then, every frame, scanned the
  painter-ordered 32-bit index list for runs that fit a window
  (`trspk_webgl1_split16`). A settled osrs239 scene had exactly one state
  configuration for the whole world pass and still went out as **2,878 draw
  calls**, because painter order is distance order and was uncorrelated with
  arena order: 2,875 of 2,877 model-to-model transitions crossed a window.
  Hoisting the buffer binds and attribute enables out of the loop took the
  frame from ~37,400 GL calls to ~17,300 and no further.
- **Resolution:** the GLES2 renderer never has this problem to solve. Geometry
  is baked once into 65,536-vertex PAGES (Batch16 for the scene, a paged arena
  for the rest) and a slot never crosses a page, so a draw's page is decided at
  placement and the index stream is page-local `uint16` from the start -- no
  re-expression, no search. On the painter path the static models being drawn
  are copied once into a resident 65,536-vertex window and indexed from it
  every frame after, so the whole visible static set is ONE page; actors go
  into a per-frame stream in sorted order. On the depth path opaque poses are
  array ranges with no indices at all. Draws are issued only at a page change
  or the plain/cutout program boundary.
- **Verification:** `TORIRS_GLES2_DEBUG=1` prints the census every 300 frames
  (`gles2 draws/frame: world N ...`); `TORIRS_PERF=1` reports
  `gl_draw_calls`. Both should read in the tens for a settled scene.
- **Sources:** [`3rd/trspk/es2/es2_core.h`](../3rd/trspk/es2/es2_core.h),
  [`src/platform/platform_web_renderer_webgl1_painter.c`](../src/platform/platform_web_renderer_webgl1_painter.c)

### GPU-CAPTURE-001 - The generic BMP dump is a Soft3D image

- **Status:** Resolved guardrail
- **Applies to:** Desktop `--opengl3` and Web `--webgl1`
- **Behavior:** `TORIRS_EXIT_BMP` writes the framebuffer produced by
  `App_Render`, not the pixels presented by a GPU backend. It can look correct
  while GL/WebGL is black or channel-swapped.
- **Verification:** Use `TORIRS_GL3_READBACK=<path>` (desktop) or
  `TORIRS_GLES2_READBACK=<path>` (web, Android), optionally with the matching
  `*_READBACK_FRAME=<n>`, to capture the actual GPU framebuffer.
- **Reason:** This distinction previously hid a missing ARGB-to-RGBA conversion
  on rotated/masked sprite uploads.
- **Detail:** [Web sprite pixel conversion](web_build.md#sprite-pixels-are-argb-gl-wants-rgba)

### WEB-MEM-001 - The Wasm heap grows but never shrinks

- **Status:** Contract
- **Applies to:** Web build
- **Behavior:** The module uses dlmalloc, starts with a 256 MiB heap, permits
  growth up to the wasm32 4 GiB ceiling, reserves an 8 MiB stack, keeps the
  runtime alive, and forces filesystem support.
- **Reason:** The heap's high-water mark is the page's footprint for the rest
  of the session, so the allocator must not hold more than the client does.
  mimalloc on wasm32 over-allocates every arena by its 16 MiB alignment and
  keeps the excess (442 MiB heap for ~129 MiB live); dlmalloc stays within the
  initial heap. The 4 GiB value is a ceiling, not an up-front reservation.
- **Source:** [`src/platform/platform.mk`](../src/platform/platform.mk)

### WEB-MEM-002 - A memory smaller than the module's declared minimum is refused at the start

- **Status:** Contract
- **Applies to:** v4's web build
- **Behavior:** The page makes the memory itself, as large as this device can
  bear, and hands it to the module. The module does not start with less than the
  `INITIAL_MEMORY` that it was linked with, so that is the least any device gets
  (64 MB), and not the usual size.
- **Sources:** v4 `platform/web/Makefile`, `platform/web/client.js` (`makeHeap`)

### WEB-LOOP-003 - A hidden page gets no animation frames

- **Status:** Contract; checked only with "hidden" told by hand, not in a hidden tab
- **Applies to:** v4's web build
- **Behavior:** Without them the game would stand still and the server would end
  the session. A small worker with a clock wakes the page every 100 ms, and it
  goes on without drawing.
- **Source:** v4 `platform/web/frames.js`

### WEB-LOGIN-001 - A password manager sees only a real form

- **Status:** Contract; tried in Chrome with a login that a script fills in, not with a real password manager,
  not in Safari and not on a phone
- **Applies to:** v4's web build (v3 has its own: `src/web/torirs_credentials.js`)
- **Behavior:** A browser offers, fills in and saves a login only in `<input>`s that are seen and have
  `autocomplete="username"` and `"current-password"`, in a `<form>` that is submitted and then is gone. So a transparent
  one lies over the form that the game draws. It stays while a login is on its way: one that disappears at once would have
  a wrong password offered to be saved.
- **Specifics:** iOS zooms into a field with letters smaller than 16 px. iOS shows its keyboard only for a focus that is
  given inside a tap. Chrome may fill in a password and keep it from the page until the player presses something, and it
  gives the only saved login without asking, until the page has said `preventSilentAccess()`.
- **Sources:** v4 `platform/web/login_fields.js`, `index.html`; `GameCore_TakeLoginForm`

### WEB-TEST-001 - The first click of a test in Playwright's Chrome looks lost

- **Status:** Contract
- **Applies to:** browser tests in a window
- **Behavior or symptom:** The first click gives the window its focus. The browser
  then reports where the real mouse is, and a menu that the click had just opened
  closes. Click once anywhere before the test begins.

### WEB-AUDIO-001 - Audio starts only after interaction

- **Status:** Limitation
- **Applies to:** Web build
- **Behavior:** A fresh `AudioContext` is normally suspended until a pointer,
  key, or touch gesture. Initialization still succeeds; clips submitted before
  the context resumes are dropped rather than played late. PCM is copied into a
  JavaScript `AudioBuffer` because the borrowed C buffer expires and Wasm
  memory can grow. Unlike the SDL backend, accepted WebAudio clips can overlap.
- **Reason:** These are browser autoplay and memory-lifetime constraints, not
  game-thread scheduling choices.
- **Source:** [`src/platform/platform_audio_wasm.c`](../src/platform/platform_audio_wasm.c)

### WEB-AUDIO-002 - The schedule depth follows the frame rate

- **Status:** Implemented
- **Applies to:** Web build
- **Behavior:** This is the only backend whose device is fed from the frame
  loop instead of a device callback, so `PlatformAudio_Update` refills the
  WebAudio schedule to a target lead however many blocks that takes, and the
  lead itself follows a decaying peak of the measured Update interval (floor
  `WASM_AUDIO_LEAD_MIN` 80 ms, ceiling `WASM_AUDIO_LEAD_MAX` 500 ms). A stall
  longer than the lead is still audible as a gap, because nothing runs to
  refill it; `PlatformAudioStats.underruns` counts those. WEB-AUDIO-004
  keeps music playing through such a stall and conceals the rest.
- **Reason:** A fixed one block per Update caps playback at one block of audio
  per frame. With a block of one 50 Hz tick that breaks even at exactly 50 fps
  and starves below it, so every frame under 50 fps chopped the audio. A fixed
  lead has the same shape of problem one level up: it is only ever right for
  one frame rate.
- **Verification:** with the schedule driven at a fixed rate, frames handed to
  the device over wall-clock seconds stays at 1.0x from 60 Hz down to 10 Hz
  (before: 0.80x at 40, 0.61x at 30, 0.20x at 10) and
  `PlatformAudioStats.underruns` stays at 0. `queue_min_frames` is 0 in any run
  -- the first Update always finds an empty schedule -- so `underruns` is the
  metric to read, not that one.
- **Source:** [`src/platform/platform_audio_wasm.c`](../src/platform/platform_audio_wasm.c)

### WEB-AUDIO-003 - Blocks start on whole frames, at the context's rate

- **Status:** Implemented
- **Applies to:** Web build
- **Behavior:** Each mixed block is its own `AudioBufferSourceNode`, laid end
  to end. The schedule's end is an integer frame count at the context's
  sample rate and every block starts exactly there. When the browser will not
  run the context at the mixer's 22050 Hz, `torirs_audio_js_push` resamples
  into the context's rate with its position and last frame carried from block
  to block. The schedule restarts only when it has run dry (or has less than
  one 128-frame render quantum left), and that restart is counted in
  `PlatformAudioStats.underruns`; a short schedule is appended to, never moved.
  Gesture resume also listens for `touchend` and `pointerdown` (iOS).
- **Reason:** A start between two frames is interpolated by the browser, so
  both edges of every block blended against silence: a click at every seam,
  fifty a second. The old playhead was `currentTime + 0.01` s = 220.5 frames,
  so every block was half a frame off the grid -- the long-standing "scratchy"
  web audio. Measured in Chrome against one continuous buffer, broadband
  content: -26.2 dB error/signal, peak error 0.64 on a 0.6 signal. A block
  resampled on its own by the browser (context not at 22050) is the same
  defect: -29 to -30 dB. The old code also jumped the playhead forward
  whenever under 10 ms remained, an uncounted gap.
- **Verification:** the push function's own JS, extracted from the C file and
  driven in an `OfflineAudioContext` with 441-frame blocks, matches a single
  continuous buffer to float precision at 22050, 44100 and 48000 Hz (before:
  -26 / -30 / -29 dB). In the live client (Lumbridge, `--offline`, headless
  Chrome, every `start()` recorded): 0 off-grid starts of 1989 (before: 2243
  of 2243), 0 gaps, 0 overlaps; the same with the context forced to 48 kHz.
- **Source:** [`src/platform/platform_audio_wasm.c`](../src/platform/platform_audio_wasm.c)

### WEB-AUDIO-004 - Music is scheduled a second ahead; a stall is concealed

- **Status:** Implemented
- **Applies to:** Web build
- **Behavior:** The schedule is two layers over the one mixer
  (`ToriRS_Mixer_RenderBuses`). **Near** carries effects and area sounds at
  the WEB-AUDIO-002 lead (80-500 ms). **Bed** carries the music bus and is
  kept `WASM_AUDIO_BED_LEAD` (1 s) ahead, refilled at most 4 blocks per Update
  past the near lead. So a main-thread stall shorter than a second no longer
  silences the music. Three things hide the bed's latency:
  - the music bus volume is the bed layer's `GainNode` (the mixer runs that
    bus at unity), so the slider and mute act at once;
  - a VOICE_START that leaves its voice alone on the music bus, or a command
    that leaves the bus empty, cuts the bed back to the near playhead, so a
    new song or jingle starts when an effect from the same tick would;
  - that cut never lands inside a fade-out: a VOICE_UPDATE to 0 or a
    VOICE_STOP with `fade_ms` on the music bus holds the cut until the fade
    has played out.

  A layer that does run dry ends in a 5 ms decay tail (queued after each
  Update's last block, stopped by the next push) and comes back with a 5 ms
  fade-in, so the gap is a dip, not two clicks. Each underrun goes to the
  page's black box as `audio_underrun` (`layer`, `gap_ms`, `total`,
  `lead_ms`; at most 32 per session).
- **Reason:** The black box recorded main-thread stalls of 580-730 ms in real
  sessions, past the near layer's 500 ms ceiling. Nothing runs to refill a
  schedule during a stall, and deepening the one schedule would have delayed
  every click by the same amount.
- **Remaining:** a music fade starts up to 1 s after the game asks for it,
  and `ToriRS_Music_Swap` reads the outgoing track's position up to 1 s
  ahead of what was heard. Effects and area sounds still gap (concealed) on a
  stall longer than their lead; only a mixer off the main thread removes that.
- **Verification:** `make -C src test-audio` ("render buses (two
  timelines)"; fails on a mixer that ignores the mask). The schedule's own JS,
  extracted from the C file and run in an `OfflineAudioContext` with Updates at
  60 Hz and a 700 ms gap in them: bed 0 underruns, no step larger than the
  tone's own; near 1 underrun, gap edges no steeper than the tone (a hard cut
  would step up to the full amplitude); a song switch heard 67 ms after the
  request instead of ~1 s; a cut requested during a held 400 ms fade refused,
  and one after it landing exactly on the fade's end. Live client, three 700 ms
  main-thread freezes injected: near 3 underruns, bed 0 underruns and 0 gaps,
  bed lead ~990 ms.
- **Source:** [`src/platform/platform_audio_wasm.c`](../src/platform/platform_audio_wasm.c),
  [`src/audio/torirs_mixer.c`](../src/audio/torirs_mixer.c)

### AUDIO-THREAD-001 - Two backends render on a device thread

- **Status:** Implemented
- **Applies to:** Desktop (SDL2) and Android (OpenSL ES)
- **Behavior:** `ToriRS_Mixer_Render` is called from SDL's audio thread and from
  OpenSL ES's callback thread, at the device's cadence rather than the frame
  loop's. Each backend owns the exclusion and publishes it through
  `PlatformAudio_Exclusion`; the web and null backends render on the frame loop
  and hand back a zeroed handle. The rule is wider than "the backend locks its
  own entry points", because Render calls a pull source's `render` with the
  game's own ctx: **everything the device thread can reach is mutated only under
  that exclusion**, which includes the music player's synth and soundbank.
  `ToriRS_Music_SetExclusion` is how it gets there.
- **Reason:** SDL2 moved from `SDL_QueueAudio` to callback mode so a loading
  stall could not drain the queue, and the Android backend copied that shape.
  Neither is a thread this tree creates, which is why the mixer's header claimed
  for a while that there were none.
- **Two things it forbids, both of which were bugs:**
  - Render must not allocate. `ToriRS_Mixer_Reserve` and
    `ToriRS_MidiSynth_Reserve` size the scratch at Init instead; before them the
    first song of a run `realloc`'d inside the audio callback.
  - Applying a command must not allocate inside the lock. `ToriRS_Mixer_Stage`
    copies each ASSET_LOAD's PCM on the game thread first, so a scene rebuild's
    worth of them does not hold the device out for every memcpy.
- **Source:** [`src/audio/torirs_mixer.h`](../src/audio/torirs_mixer.h),
  [`src/platform/platform_audio_sdl2.c`](../src/platform/platform_audio_sdl2.c),
  [`src/platform/platform_audio_opensles.c`](../src/platform/platform_audio_opensles.c)

### AUDIO-MUSIC-001 - A song is retired before the next one's loader runs

- **Status:** Implemented
- **Applies to:** All platforms
- **Behavior:** `ToriRS_Music_Tick` releases the outgoing song and closes its
  stream as soon as a request is pending with no fade-out left, before
  `ToriRS_Music_TakeLoadRequest` will hand the loader anything. app_tick.c calls
  them in that order, so the loader still starts on the same tick.
- **Reason:** The loader grows the soundbank, and growing it `realloc`s
  `bank->patches` and `bank->samples` -- while a live `ToriRS_MidiNode` holds raw
  pointers into both (`node->patch`, `node->sound`). The fade path was already
  safe, because TakeLoadRequest refuses while `fade_ticks > 0` and fade-end
  releases. A fade-out of **zero** has no such tick, and that is every jingle
  (`RS_Audio_Jingle` requests 0/0), so a jingle over a playing track moved the
  arrays under the track's live notes. Not a threading bug -- it happened on
  every lane.
- **Verification:** `test_music_jingle_retires_outgoing_before_load` in
  `src/audio/test/audio_test.c`. It fails four checks against the code before
  this (the outgoing song is still current, its stream still open, no
  ASSET_UNLOAD queued).
- **Source:** [`src/audio/torirs_music.c`](../src/audio/torirs_music.c)

### WEB-NET-001 - Browser sockets require a WebSocket endpoint

- **Status:** Limitation
- **Applies to:** Web build with networking enabled
- **Behavior:** The browser cannot dial raw TCP. Emscripten presents a socket
  API to the C client but transports it over RFC 6455 WebSockets. A manifest may
  provide `ws_host`/`ws_port`, overridden by `TORIRS_WS_HOST`/
  `TORIRS_WS_PORT`; a raw-TCP-only server needs a WebSocket bridge. The endpoint
  must accept Emscripten's `binary` WebSocket subprotocol.
- **Reason:** Native `host`/`port` and browser `ws_host`/`ws_port` may belong to
  different listeners even though the game byte stream above transport is the
  same.
- **Detail:** [Playing against a server from the browser](web_build.md#playing-against-a-server)

### WEB-HARNESS-001 - Pre-loop simulations require synchronous IO

- **Status:** Limitation
- **Applies to:** Web build
- **Behavior:** `TORIRS_SIM_*` pre-loop harnesses cannot finish when the IO host
  is in asynchronous mode: browser callbacks cannot run while `main()` is still
  synchronously executing the harness.
- **Workaround:** Use default synchronous web IO or run those deterministic
  harnesses in a native build.
- **Detail:** [Web features not ported](web_build.md#not-ported)

## Retired stacks

### RETIRED-PLATFORM-001 - `v0`, `v1`, `src2`, and `src/platforms` are not current

- **Status:** Retired
- **Applies to:** Platform and renderer implementation work
- **Behavior:** Current host code lives under [`src/platform/`](../src/platform/)
  and the sole current TRSPK implementation is [`3rd/trspk/`](../3rd/trspk/).
  The `v0/` and `v1/` trees may be cited as historical evidence, but they are
  not build inputs or templates to extend. `src2/` and current-tree
  `src/platforms/` paths no longer exist.
- **Retired implementations:** D3D8, Metal, the old extension-dependent
  WebGL/Pix3DGL backends, the `src2` retained renderer, and the SDL2/CMake XP
  test build.
- **Unsupported snapshots:** Android and iOS have no entries in
  `PLATFORM_LIST`; their old project files are not current client build lanes.
  The root `CMakeLists.txt` likewise references removed sources and is not an
  alternative to `src/makefile`.
- **Replacement:** Add a platform block to
  [`src/platform/platform.mk`](../src/platform/platform.mk), add its current
  `src/platform/*.c` backends, and register its differences in this document.

## Verification and maintenance

Use the checks that match the change. `lane-check-all` checks every lane's
declarative flag contract; each Windows wrapper additionally checks its actual
compiler triple and linked PE artifact. A landing always runs
`check-win32-build`: it builds the XP lane whole from any host with a MinGW
i686 compiler, and catches a call newer than XP wherever it was written.

```sh
make -C src lane-check-all
make -C src check-win32-build
make -C src PLATFORM=macos lane-check
make -C src PLATFORM=linux lane-check
make -C src PLATFORM=web lane-check
make -C src web
make -C src io-server
```

For Windows, use the repository toolchain through the matching wrapper:

```powershell
./build_winxp.ps1
./build_windows.ps1 -Opt
```

For performance investigations use a sampling profiler (Very Sleepy on XP,
ETW / WPA on modern Windows); `--uncapped` adds no artificial delay, and
wall-clock effective fps is a separate quantity. See
[the performance harness](archive/2026-08/PERF_HARNESS.md).

When adding an entry, use a stable platform-prefixed ID and include enough to
prevent rediscovery:

```text
### PLATFORM-AREA-NNN - Short title

- Status: Contract | Limitation | Open defect | Resolved guardrail | Retired
- Applies to: exact lane, renderer, and build flavor
- Behavior or symptom: what a user or developer observes
- Cause or reason: why it differs
- Verification: reproducible command or measurement
- Workaround or required alternative: if applicable
- Sources: current implementation and detailed guide
```

Keep resolved entries when their constraint is regression-prone; update their
status, fix reference, and verification instead of deleting the history that
explains the guardrail.
