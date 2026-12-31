# Inside the client

Reference for the parts named in the [readme](../readme.md)'s "Architecture": the
order of a frame, the graphics, audio and IO queues, the cache, JS5, the servers,
the web lane, the command bus and the boot. What a picture waits for, and what may
run after it, is stated once, in
[`src/app/work/app_work.h`](../src/app/work/app_work.h).

## The executor: one frame, in order

[`MainFrame_Step()`](../src/main/main_frame.c) is the entire host. Native spins it;
the browser hands it to `requestAnimationFrame`; the loop's state is a heap block
(`struct MainHost`) because `emscripten_set_main_loop` unwinds the C stack and
anything `main` held as a local would be gone by the first tick.

The order inside one iteration is a contract, not a style choice:

| # | step | why it must be here |
|---|---|---|
| 1 | `Platform_IO_Pump` / `Platform_IO_Process` (inside step 5, once a pass of a queue) | answers that came in are handed to the tasks that wait for them; the reads those tasks ask for go out together |
| 2 | drain SDL/JS events → `ToriRS_CmdBus` | input and network bytes enter as recordable frames |
| 3 | `App_DrainCommands` | bus → `ToriRS_Input` / `ToriRS_Network` / canvas resize |
| 4 | surface reconcile (canvas size, DPI, chrome scale) | layout is computed against the canvas, so it must be settled before logic |
| 5 | `App_RunOnce(now_ms, input)` | run the main queue and the load queue, run pending 20 ms logic ticks, interaction pass, emit rebuild |
| 6 | `App_BuildFrame` + backend `RenderFrame`, **or** `App_Render` | the graphics queue is consumed here |
| 7 | `App_PickFinish(hits)` | render-time hittest results become a `World_PickSet` |
| 8 | window/canvas sync (`App_SyncUiScale`, fixed-mode chrome inset, windowmode change) | must be after `App_RunOnce`, because clientscripts changed it during the tick |
| 9 | `PlatformAudio_SubmitAll(App_DrainAudio(...))` → `PlatformAudio_Update` → `PlatformAudio_Feedback` → `App_SetAudioFeedback` | see [Audio](#the-audio-queue) — this exact order is the whole audio contract |
| 10 | the frame's work end (`ToriTelemetry_FrameWorkEnd`), `fflush(stderr)`, pacing | the work is measured *before* the pacing sleep, or every capped frame reports ~20 ms |

A frame is not a tick. The client clock runs at 20 ms and catches up inside
`App_RunOnce`; the frame rate is whatever the host gives it. `App_FrameSettled`
is the gate: while it is false the host must **present the last committed
framebuffer** rather than calling `App_Render` against a half-applied CS2 or
server transaction.

---

## The graphics queue

The client never rasterizes into a device. Per frame it produces three things:

1. **`UITreeEmitBuffer`** — flat `UITreeEmitDesc` records from a UITree walk:
   `SPRITE`, `TEXT`, `RECT`, `LINE`, `MODEL`, `CC_OBJ`, `SCROLLBAR_V/H`,
   `WORLD`, `MINIMAP`, `COMPASS`, `ENTITY_OVERLAY`, `WORLDMAP`,
   `DEBUG_OVERLAY`. Every desc carries its own clip rect — clipping is
   per-surface, never compounded.
2. **`PaintersBuffer`** — the world's back-to-front painter command stream,
   produced by [`src/painters/`](../src/painters/) from the built scene.
3. **`ToriDraw_Scene` events** — asset load/unload edges (a sprite became
   resident, a model was dropped), which become `TORIRSRC_*_LOAD/_UNLOAD`.

[`ToriRS_Frame`](../src/render/torirs_frame.h) is the adapter, and it is **pull,
not push**:

```c
ToriRS_FrameBegin(&frame);
while( ToriRS_FrameNextCommand(&frame, &cmd) ) { /* one command per call */ }
ToriRS_FrameEnd(&frame);
```

One `ToriRS_RenderCommand` per call, greedily expanded — a `UITREE_EMIT_WORLD`
desc opens a `BEGIN_3D` pass and then walks the painter buffer; a scrollbar
expands into its sub-steps; a polygon is a `POLYGON_BEGIN` / `POLYGON_POINT…` /
`POLYGON_END` **run** rather than one command carrying an array, because the
emit layer produces exactly one command per step. A run that is never closed
draws nothing — the right failure for a truncated command list.

Command kinds ([`src/render/torirs_render.h`](../src/render/torirs_render.h)):
state (`BEGIN/END_2D/3D`, `CLEAR_RECT`, `FILL_RECT`), resources
(`MODEL/ANIM/TEX/SPRITE/FONT_LOAD` + `_UNLOAD`), drawing (`DRAW_MODEL`,
`DRAW_MODEL_WIDGET`, `SPRITE`, `FONT`, `LINE`, `POLYGON_*`), the static world
as zones for the GPU renderers (`ZONE_BEGIN/END/DROP`, `BATCH3D_MODEL_ADD`,
`WORLD_PRESENT`, `WORLD_CLEAR`), and 2D batching (`TEX/SPRITE/FONT_BEGIN/END`).

**Backends** — each drains the identical stream:

| backend | file | notes |
|---|---|---|
| Soft3D | `platform_renderer_soft3d.c` | reference rasterizer; `App_Render` writes ARGB pixels, then `PlatformWindow_Present` |
| Desktop GL3 | `platform_sdl2_renderer_gl3.c` (+`gl3zb`) | `--opengl3` |
| WebGL1 | `platform_web_renderer_webgl1.c` (+`_zbuffer`) | the browser's OpenGL ES 2.0 renderer (core in `3rd/trspk/es2/`); `--webgl1` |
| WebGL2 | `platform_web_renderer_webgl2.c` (+`_zbuffer`) | `--webgl2` |
| D3D9 | `platform_win32_renderer_d3d9_*.c` | fixed-function, XP lane |
| GDI | `platform_win32gdi.c` | blit-only fallback |

`DRAW_MODEL` is **self-contained** (project + sort + raster in the consumer);
emitters must not rely on projection scratch surviving across commands.

**Picking rides the render pass.** A pickable `DRAW_MODEL` that projects
`VISIBLE` is hittested against the mouse point right there, while the scene's
per-model `screen_vertices`/aabb scratch still holds that projection
([`src/render/torirs_pick.h`](../src/render/torirs_pick.h)). The renderer records
raw hits only; `App_PickFinish` classifies them into a `World_PickSet` after
the frame, so no renderer ever includes `struct World`. Pick/render parity is
therefore automatic — the hittest uses the executor's own `BEGIN_3D` viewport.
Note that the per-face test is a **bbox** test, so hidden faces do not pick.

---

## The audio queue

Same split as rendering, for the same reason: the game must run where it cannot
own a device. The interface is
[`src/audio/torirs_audio.h`](../src/audio/torirs_audio.h), and it is **retained**,
not immediate:

- **assets** — immutable 16-bit mono PCM under a handle, living in the
  `ToriDraw_Scene` asset registry beside models and sprites. The scene's
  load/unload events become `ASSET_LOAD`/`ASSET_UNLOAD` exactly as sprite
  events become `TORIRSRC_SPRITE_LOAD`.
- **voices** — one playback of an asset, with a game-chosen id so an area sound
  can be moved or stopped. `VOICE_START` / `VOICE_UPDATE` / `VOICE_STOP`.
- **streams** — PCM the game *generates*: music, synthesised from a MIDI track
  and a cache soundbank, pushed in blocks and ringed by the backend.

Nothing on the audio path allocates per play. `ASSET_LOAD` and `STREAM_PUSH`
carry a pointer borrowed **only for the duration of the submit call** — the
backend copies immediately, so a moving wasm heap cannot invalidate it.

Three buses (`EFFECTS`, `MUSIC`, `AREA`) with independent volumes, because the
settings panel has three independent sliders plus a master.

[`src/game/rs_audio.c`](../src/game/rs_audio.c) is the game half — four genuinely
different problems feeding one queue: server/seq/script **effects** (a 50-entry
delay queue counted down on the client tick, discarded once 10 ticks late),
scene-walked **area** loops whose pan follows the camera, **music**, and
**jingles**. The asset drain runs on the *logic tick*, before the render frame
consumes and clears the same scene event queue.

The frame contract, in this order and no other:

```
PlatformAudio_SubmitAll(queue)  apply what the tick produced
PlatformAudio_Update()          mix, push to the device
PlatformAudio_Feedback(&fb)     how much headroom the music stream has
App_SetAudioFeedback(&fb)       …which sizes the NEXT tick's synthesis
```

Backends: `platform_audio_sdl2.c` (native), `platform_audio_wasm.c`
(WebAudio), `platform_audio_null.c` (headless, tests, and the fallback when a
device fails to open — so a machine with no sound card still runs). The mixer
itself (`audio/torirs_mixer.c`) is shared by every backend and is driven
directly by `make -C src test-audio` with no device at all.

---

## The IO queue

[`src/task/asyncio.h`](../src/task/asyncio.h) defines the only thing the client can ask a
host for. Seven kinds:

| kind | payload | notes |
|---|---|---|
| `CACHE` | epoch, **logical** table, archive, flags | flags select `DAT2`, `DAT1`, `DAT1_MAP_TERRAIN`, `DAT1_MAP_SCENERY` |
| `REFERENCE_TABLE` | table id | returns a decoded `RSCache_ReferenceTable` |
| `CONFIG_FILE` | path under the config dir | revconfig INIs |
| `SCRIPT` | path under the script dir | |
| `FILE_READ` | verbatim path | the player's own settings file |
| `FILE_WRITE` | verbatim path **+ borrowed data** | the only item carrying data *inward* |
| `NONE` | — | empty slot |

Two rules that are easy to get wrong:

- **A dat2 item names a table by *role*, not by number** (`RSCACHE_DAT2_TABLE_*`).
  Ids are not portable — 19 is OldSchool's worldmap and RS2's objs, 26 is RS2's
  materials and nothing in OldSchool. The number is settled in the platform
  layer, which is the one place holding the open cache.
- **A dat1 map item carries a map-square id**, not an archive id. Only the disk
  layer holds the versionlist that maps region → terrain/loc archive.

`FILE_WRITE` is the exception to the "platform fills these in" rule:
`data`/`data_size` are the bytes to write, borrowed for the request, and
`PlatformX_IO_LoadItem` handles it *before* the field clear that every other
kind gets — zeroing them would hand the platform an empty file.

---

## Platform executor → cache system

[`PlatformX_IO`](../src/platform/platform_x_io.h) is the item backend. Four calls:

```c
PlatformX_IO_LoadItem(px, item)   /* satisfy one item                        */
PlatformX_IO_Process(px, io)      /* satisfy (or start) every active slot    */
PlatformX_IO_Pending(px, io)      /* how many reads for THIS io are unanswered */
PlatformX_IO_Free(px)
```

`Pending` is what makes the same client code work on a synchronous and an
asynchronous host. The native backends always return 0 — `Process` satisfies
everything before returning. The asynchronous ones only *start* the read, and
`Pending` is what stops `TaskRunner_Step` from resuming a task over an empty
slot and reporting a decode failure.

Inside `Process`, a dat2 cache read walks:

1. **Table resolution** — `dat2_resolve_table` turns the logical table into this
   cache's on-disk id via `RSCache_Dat2DiskTableId`, or returns
   `RSCACHE_DAT2_DISK_TABLE_ABSENT`. That refusal is deliberate: the id a
   wrong-branch read would land on usually *exists* and decodes into something
   else, surfacing far from the cause.
2. **The decompressed-archive LRU** — 32 slots, deep-copied on hit because
   callers own and free what they receive. Group archives are requested once
   per contained id; without this, interface 100 spent ~6 s re-running bzip2 on
   the obj config group **219 times** in one boot.
3. **XTEA** — loc (`lX_Z`) map archives are encrypted on OldSchool below 237 and
   RS2 dat2 from 414; terrain (`mX_Z`) never is. The *cache identity* decides,
   not the presence of a key file — applying a key to plain data corrupts it.
4. **`RSCache_Dat2DiskArchiveNewLoadDecrypted`** → sector chain → container →
   decompress → reference-table metadata attach.

The **cache system** itself is the vendored library at
[`3rd/rscache/`](../3rd/rscache/): `dat2disk` (six-byte idx records, sector chains,
containers), `dat1disk` (versionlist/OnDemand), `reference_table` (protocols
5/6/7, delta-coded ids, CRCs, versions, child ids), `compression` (gzip/bzip2/
lzma), `xtea_config`, and ~55 `datatypes/` decoders. Every revision-sensitive
codec takes a `struct RSCache` **profile** (epoch, game, revision, quirks) —
the identity a boot manifest states — rather than a bare `int revision` lifted
from whatever archive the record came from.

Above rscache sit the **build caches** and the **provider**:

```
task_dat2_*_load.c ──> Dat2BuildCache (raw RSCache_* records)
                  └──> CacheProvider  (decoded ToriRS_* / ToriDraw_* by id)
```

[`CacheProvider`](../src/engine/cache_provider.h) is ~26 hash maps — models,
sprites, fonts, enums, structs, params, componentpacks, clientscripts, obj/npc/
spotanim types, sounds, idks, map terrain/scenery, locs, flos, underlays,
textures, mapelements, dbrows/dbtables/dbindexes, worldmap geography — plus the
name-hash indexes and the cache profile. Everything downstream of Phase 2 in
`App_Init` sees only the provider, never a disk.

`TASK_AWAIT_GROUP` ([`engine/dat2/dat2_group_await.h`](../src/engine/dat2/dat2_group_await.h))
is the shared shape of every record load: resolve `(table, group)`, read on a
miss, find the member. Both addressing schemes reach the same key — OSRS keeps
records in one config group `(CONFIGS, config_kind)`, RS2 shards them into their
own table `(table, id >> shift)`.

---

## Cache system → JS5

JS5 is the client's incremental cache filler, and it is **opt-in and executor-
owned**: the core App, task runner, cache providers and cache request
interfaces did not change to accommodate it.

Three deliberately narrow layers ([`src/js5/`](../src/js5/)):

- **`js5.[ch]`** — the rev-239 protocol and incremental-cache state machine.
  Its only dependencies are `Js5TransportOps` and `Js5StorageOps` callback
  tables, so tests replace both with deterministic in-memory pipes.
- **`js5_rscache.[ch]`** — the persistence adapter; the only client-side JS5
  code that knows how to install data through rscache.
- **`server/`** — a standalone read-only JS5 service (below).

Boot order:

1. 21-byte handshake: opcode 15, revision, four 32-bit seed words.
2. Request `255/255`, validate the master index, read its `(CRC, version)` for
   every archive.
3. Load a valid local `255/N` reference table or fetch and persist it. **No
   game task is stepped until every required reference table is ready** — this
   is the *metadata barrier*.
4. Scan existing groups on a bounded per-tick budget. CRC covers the JS5
   container only; the trailing group version is checked separately.
5. Queue invalid/absent groups on the normal background lane.
6. Persist a validated response, then retry the original read through the same
   rscache path the core already uses.

The bridge is
[`platform_x_io_js5_cache.c`](../src/platform/platform_x_io_js5_cache.c) plus the
`js5_*` half of `platform_x_io.c`:

- A **local hit stays synchronous** — `js5_queue_cache_item` calls
  `load_cache_item_dat2` directly when `RequestGroup` says `ALREADY_READY`.
- A **miss parks one slot**: `Js5PendingItem{io, slot, archive, group}`, and
  `PlatformX_IO_Pending(px, io)` counts only that pipeline's parked slots.
  A synchronous core miss is requested on the **urgent** lane; background fill
  uses the normal lane.
- `PlatformXIO_Js5Pump` ticks the state machine and `js5_service_pending`
  completes or fails each parked slot.

Protocol behaviour carried over: nonblocking pump after the barrier, urgent and
normal lanes with 200 in-flight each, 512-byte blocks with `0xFF` continuation
markers, duplicate promotion (an urgent duplicate when the normal copy is
already in flight), inactivity timeouts, primary/fallback ports (443 only when
the primary is 43594), replay after reconnect, CRC-triggered XOR recovery, and
progress reporting. Compressed/XTEA'd group bytes are preserved exactly — JS5
validates and stores the framed container without decoding it.

Native opt-in:

```sh
src/torirs cache.osrs239.sparse --manifest manifests/manifest_osrs239.ini \
    --offline --js5 --js5-host 127.0.0.1 --js5-port 43594 --js5-fallback-port 0
```

or `[js5:boot]` in the manifest. Settings are resolved in
[`executor_config.c`](../src/executor_config.c) — host-owned, never leaking into
`AppConfig`.

---

## The servers

A deployment is five servers, always built native, even from a web build
(`make -C src servers`; `torirsserver` is its own target). They have different
jobs, lifetimes and exposure, so each is its own handler, and any of them can
run in its own process or inside another's. Between processes every request is
signed (HMAC-SHA256, `src/service/`).

| server | source | what it owns |
| --- | --- | --- |
| game | [`src/torirsserver/`](../src/torirsserver/) | the world; it holds a character's save while that character is logged in |
| account | [`src/accountserver/`](../src/accountserver/) | the login server: player accounts, every save, display names, and the lock saying which world has each character |
| hiscores | [`src/hiscoresserver/`](../src/hiscoresserver/) | hiscores, experience history, sessions, the adventure log -- told by the game, never asked |
| website | [`src/websiteserver/`](../src/websiteserver/) | the public front door: the sign-in gate, user accounts (web logins, which hold player accounts), OAuth, the account site |
| IO | [`src/ioserver/`](../src/ioserver/) | the raw client page and its assets, boot files, the dat1 proxy, JS5 (`--js5-port`); behind the website |

A browser reaches only the website and the game's WebSocket. The website
forwards the client's files to the IO server. A login takes the character's
save from the account server, and the logout hands it back. `torirsd`
([`src/daemon/torirsd.c`](../src/daemon/torirsd.c)) starts all of them from one
`torirsd.ini` in that order and stops them in the reverse, game first; if any
one exits, the rest stop too. How they talk, the save's ownership and the
daemon's file are in [docs/WEB_SERVERS.md](WEB_SERVERS.md) ("The five
servers").

### `io_server` — the page, the boot files, and the dat1 proxy

[`src/ioserver/`](../src/ioserver/). Serves `build-web/`, revalidates the files
the client opens by name, and stands in for the one cache source a page
cannot reach itself: a LostCity dat1 cache, whose on-demand half is raw TCP and
whose jag archives carry no CORS header.

| route | method | what |
|---|---|---|
| `/boot/<path>` | GET | a manifest, RevConfig INI or plugin script, under `--boot-root`, with a validator |
| `/cache/dat1/<table>/<archive>` | GET | one raw dat1 container, proxied off the LostCity server the manifest names |
| `/cache/dat1/batch` | POST | several of those on one connection |
| `/stats` | GET | what it served, which caches are open |
| `/io` | POST | an `IOWire` batch — the removed wire lane's route; `test-io-wire` still checks the codec, no client sends to it |
| everything else | GET | static files under `--root` (default `build-web/`) |

What crosses the dat1 proxy is the container exactly as the server serves it,
undecoded: the browser stores raw containers for dat2 already, and one shape
for both keeps a single decode step at the far end (`platform_web_api.c`).
Client-supplied cache directories and manifest paths are treated as input:
resolved under `--boot-root`, rejected if absolute or escaping the tree.

Boot files carry `ETag: "<mtime>-<size>"` + `Cache-Control: no-cache` +
`Access-Control-Expose-Headers: ETag`, so a hand-edited manifest is picked up
without re-downloading it every boot. (`no-cache`, not `no-store` — `no-store`
forbids keeping the copy you would revalidate.)

### `js5_server` — the cache over the wire

[`src/js5/server/`](../src/js5/server/). Read-only, never writes the served cache.

- `js5_server_cache.c` — opens dat2 through rscache's read-only API, validates
  every index/reference pair, strips local version trailers from responses, and
  synthesises `255/255`.
- `js5_server_session.c` — a **socket-free** protocol state machine: fragmented
  handshakes, urgent/normal queues, response framing, XOR, per-client limits,
  deadlines.
- `js5_server_conn.c` — framing. **One port, two framings, decided by the first
  byte**: `'G'` is an HTTP upgrade, opcode 15 is a raw JS5 stream. This is not a
  convenience — Emscripten implements BSD sockets as WebSockets, so the browser
  build's `connect()` *is* an upgrade request, and a raw-TCP-only server is
  unreachable from a page.
- `js5_server.c` — a cross-platform nonblocking `select()` reactor; one stalled
  client cannot block accepts, parsing or writes for another. Cache reads stay
  serialized in the reactor, so rscache's file cursor is never shared.

It re-`stat`s the dat2 and idx255 once a second and reloads when they move, so
repacking the cache under a running server works. A failed reload is not fatal
(a repack in progress genuinely looks corrupt): the rebuild goes to a scratch
store and swaps in only on success. Sessions mid-download are not told — JS5 has
no "the cache moved" message — so a client holding the previous master fails a
CRC, drops, and re-primes, which is the recovery path a corrupt local copy
already takes.

No auth, no origin check, no encryption; it hands out every byte of the cache.
Loopback default matters more because it accepts WebSockets: any page the
browser loads can reach it.

Readiness line: `READY 127.0.0.1 43594 239`.

---

## The web lane

One lane, and its cache is in the browser: one raw container per archive in
IndexedDB (`src/web/torirs_idb.js`), filled on demand by a producer that
speaks the cache's own protocol -- JS5 (`torirs_js5.js`) for a dat2 world,
the 2004 on-demand protocol proxied through `io_server` (`torirs_ondemand.js`)
for a dat1 one. The IO queue the game writes to is the desktop's
(`asyncio.h`); the *executor* that answers it is JavaScript
([`platform_web_io.js`](../src/platform/platform_web_io.js), linked as an
emscripten JS library so its functions define the `PlatformWeb_IO_*` symbols),
and decoding stays in C (`platform_web_api.c` over `3rd/rscache`). No ASYNCIFY:
C queues and asks whether an item is done; `PlatformX_IO_Pending` keeps
`TaskRunner_Step` from resuming a task until every item it queued is filled.

The earlier "wire" lane -- no cache in the tab, every read a `POST /io` to
`io_server` -- was removed; `src/platform/platform.mk` keeps the reasoning.
`io_server` serves the page, revalidates the boot files (`GET /boot/`, ETag),
proxies dat1 containers and the sound files (`.sf2`, `.mid`) of a LostCity
server's web port (`TORIRS_IOK_WORLD_FILE`), and still answers `/io` for `test-io-wire` only.

The store keeps no JavaScript mirror and no hydrate pass: records are read
from IndexedDB when asked, since everything that touches the store is
asynchronous. `TORIRS_IOK_FILE_READ/WRITE` go to the durable `files` store,
**not** MEMFS -- MEMFS lives for the life of the tab, and a client file is the
player's saved options, precisely the thing that must survive a reload.

---

## The command bus (input and network, inbound)

The counterpart to the three outbound queues.
[`src/cmd/cmdbus.h`](../src/cmd/cmdbus.h) is a 128 KB ring of
`[type][length][payload]` frames, and **the ring's byte layout is the record
file format**: a recorded session is the pushed stream teed to disk, and replay
is a file-read loop pushing the same frames back. `TORIRS_CMD_FRAME` delimits
loop iterations and carries that iteration's timestamp, so a replay reproduces
tick catch-up exactly.

Frame types: `INPUT_KEY_*` / `INPUT_MOUSE_*` / `INPUT_CLEAR_KEYS` →
`ToriRS_Input`; `NET_CONNECT` / `NET_RECV` / `NET_STATUS` → `ToriRS_Network`;
`WINDOW_RESIZE` → App (a resize is a *layout* event — the gameframe is laid out
against the canvas — and it goes on the bus so a replay resizes at the same
frame).

The network side has its own platform seam,
[`net_transport.h`](../src/platform/net_transport.h): `NET_TRANSPORT_TCP`,
`NET_TRANSPORT_WS` (RFC 6455 client — a browser has no TCP), and an in-process
`embed` transport for the built-in `ToriRSServer`. `NET_RECV` always carries
de-framed application bytes, so `packetbuffer` above never sees WebSocket
headers and the net stack is transport-blind.

---

## Boot, end to end

```
BootManifest_LoadFile(manifest.ini)      cache identity + dir, net rev/transport/host,
                                         login RSA/CRCs, revconfig includes, features era
        │
ToriRS_ExecutorConfig_ResolveJs5         host-owned JS5 settings, validated against the
        │                                cache identity
[JS5 enabled] open/create sparse cache; PlatformXIO_Js5Enable
        │
App_Init                                 Phase 1 task runtime + disk
        │                                Phase 2 build cache + CacheProvider (SetProfile)
        │                                Phase 3 scene + UITree bridge
        │                                Phase 4 world sim + builder + painters
[JS5 enabled] pump the metadata barrier until every reference table is ready
        │
App_OpenRootInterface(id)                async — enqueues the boot task and returns
        │
while( MainFrame_Step(host) ) …          App_IsBooting drives the boot bar until READY
```

`App_BootWait` is for tests and headless tools. With no frame loop to give the
queues their turns, it steps all three until the boot has ended and nothing on
them can run.

---

## Invariants worth stating outright

- **The client owns no device, no disk, no socket.** If a subsystem needs one,
  it queues instead. This is what makes headless tests, BMP capture, replay and
  the browser build the same code path.
- **One implementation per question.** `PlatformX_IO_LoadItem` answers "what
  does this archive request mean" for the desktop client, the io_server, and
  (via the wire) the browser. There is no second copy to drift.
- **Identity travels with the request.** Every dat2 read is meaningful only
  against a particular cache profile; the profile is stated by the manifest,
  carried in `IOWireCache` across the wire, and asserted by
  `CacheProvider_Profile`.
- **Refuse, don't guess.** An absent table resolves to
  `RSCACHE_DAT2_DISK_TABLE_ABSENT` rather than to a plausible-looking id from
  the other branch.
- **Asynchrony is invisible above the platform layer.** A task queues, yields,
  and finds its slot filled. Whether that took a `pread` or a JS5 download and a
  round trip is `PlatformX_IO_Pending`'s business alone.
- **A yield is not a frame boundary,** and a frame is not a tick.
