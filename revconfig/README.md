# revconfig

Boot data, alongside [`manifests/`](../manifests) and [`profiles/`](../profiles):
each revision's **client revconfig**, the client's third of the three revconfig
files a revision has (docs/PACK_REVCONFIG.md, "The three revconfigs":
`pack_revconfig_<rev>.ini` and `server_revconfig_<rev>.ini` live with the
content, `client_revconfig_<rev>.ini` lives here).

## File names

One folder per revision, `revconfig/<rev>/`:

| File | What it is | Named by |
|---|---|---|
| `client_revconfig_<rev>.ini` | **The entry.** The revision's bindings, `[features]`, `[camera]`, `[frame]`, `[memory]`, `[music]`, `[detail]`, and `[pack]`, the pack revconfig it expects | a manifest's `client_revconfig=`, once |
| `client_revconfig_<rev>_ui.ini` | The layout half: panels, the title screen | a manifest's `client_revconfig_ui=`, when the world wants it (rs289lc boots rs245_2lc's) |
| `client_revconfig_<rev>_roles.gen.ini` | Generated `[iface:]`/`[role:]` (tools/revconfig_roles_from_pack.py) | nobody: chained by name from the entry |

```ini
[ui:boot]
chrome=revconfig
client_revconfig=../revconfig/rs289lc/client_revconfig_rs289lc.ini
client_revconfig_ui=../revconfig/rs245_2lc/client_revconfig_rs245_2lc_ui.ini
```

Before phase 8 these were `<rev>_dat2_cache.ini` / `<rev>_dat1_cache.ini`
(`osrs_kronos_ui_cache.ini`, `osrs217_cache.ini`), `<rev>_ui.ini` /
`<rev>_dat1_ui.ini` and `<rev>_dat2_roles.gen.ini`, named by `revconfig_cache=`
and `revconfig_ui=`. Those keys and names are refused, not aliased: the manifest
fails to load, saying the new key and file (`bootmanifest.c`,
`BootManifest_ClientRevconfigName`; `--revconfig` / `--revconfig-cache` are held
to the same names). `make -C src check-client-revconfig` loads every manifest in
`manifests/` and every profile in `profiles/` and fails on a revconfig file that
does not resolve.

## Spelling: spaces, and keys a section does not read

`key = value` and `key=value` are the same line: the loader trims spaces and
tabs on both sides of the `=` (`revconfig_load.c`). A key the section it sits
in does not read is a configuration fault, never a setting quietly left at its
default: it is said with its file and line
(`revconfig: <file>:<line>: [features] has no key 'paintr_draw_distance'`),
the client refuses to boot after saying every one, and
`make -C src check-client-revconfig` fails the manifest that reaches it.

## `[section@tag]`: a section for some clients only

Any section, in a revconfig or as `[revconfig:<section>@tag]` in a manifest, may have a
variant beside its plain form. It is read when its tag fits and then lies over the plain
one: a key it states replaces that key, all others stay. When it does not fit it is
skipped whole.

| tag | read |
|---|---|
| `mobile` | on a phone or a tablet: the Android app, and a phone's browser |
| `desktop` | everywhere else |
| `lowmemory` | in low memory mode, below |

Another tag is a fault, as an unknown key is.

The order in which keys win, the last one wins:

1. the ui revconfig, 2. the client revconfig, 3. the manifest; and **within each file**
its plain and `@mobile` sections as they stand (a variant goes below its plain section),
then its `@lowmemory` sections, wherever they stand. So where both fit, low memory has
the last word of the file.

(Not all blocks of all files after all plain sections: then a world could not say, in its
manifest, a number that its revision's block names too; and every reader, the web page
among them, take one file after the other.)

A key of a later file therefore beats a block of an earlier one: a manifest's plain
`[revconfig:memory] world_ahead_mb=8` would switch a part of low memory mode off in that
world. For `@lowmemory` that must be said, not happen: such a manifest states the key in
a `[revconfig:memory@lowmemory]` of its own as well, and
`tools/check_lowmemory_blocks.py` (in `make -C src check-client-revconfig`) refuses one
that does not. For `@mobile` the same holds and nothing checks it: whoever writes a plain
key into a manifest looks whether the revision has a `@mobile` one.

## Low memory mode

One switch, and what it does is the `[...@lowmemory]` sections of the revision:
`[memory@lowmemory]` says how much is kept, `[detail@lowmemory]` what of the world and the
sound is left out, as the original client of the revision left it out.

The switch is on by any one of:

- the player: the web page's setting (`src/web/torirs_host.js`, `lowMemoryDecide`; `?lowmem=1`
  for one session) and the Android app's box. Both start the client with `TORIRS_LOW_MEMORY=1`;
- `--low-memory` on the command line;
- a manifest that has the option: `[client:args]` with `arg=--low-memory`
  (`manifests/manifest_rs289lc_64mb.ini`).

What it does that no key says, because it is decided before a revconfig is read:

- a software renderer draws, whatever was picked, and no GPU context is made
  (`src/render/renderer_launch.h`; v4 `platform/renderer_run.c`);
- the plugin window is the in-canvas one (`src/main/main_boot_window.c`, v3 only);
- whether the page turns it on at all.

## `[features] inv_component_mirror`: required, 0 or 1

Every client revconfig states it (a manifest with no client revconfig states it
in `[revconfig:features]`); the client refuses to boot without it
(`RevConfigProfile_RequireFeatures`). `1` keeps an inventory packet's slots
under its component's uid as well as its inv: the launch build's IF1 backpack
grid draws from the component (osrs1). `0` everywhere else. It is a fact about
the revision's interfaces, stated where the revision is, never a revision-number
test in the client (`src/game/rs_server_state.c`).

## `[features] rebuild_keys_skip_tutorial_squares`: required, 0 or 1

Required the same way. `1` pairs a REBUILD_NORMAL's loc keys with the squares
the 2013 launch client keeps in its key walk around Tutorial Island
(`Client.rebuildPacket`: with the build centre in square 48|49,48 or 48,148
it leaves out z 49, 149, 147, x 50 and 49,47), as the server writes them for
that wire (osrs1). `0` everywhere else: one key per square of the scene, in
the deob's x-major order. With `1`, a key count that matches neither walk is
a protocol fault, said and refused (`src/game/task_gameproto_exec.c`).

## `[features] actor_spotanims`: required

What the graphics an actor wears (the SPOTANIM block of PLAYER_INFO / NPC_INFO)
are to the scene. Required the same way, one of:

| value | what is drawn |
| --- | --- |
| `merged` | The graphic is joined onto the actor's model and the two are sorted as one. The clients up to at least rev 184, so the LostCity revisions, osrs1 and Kronos. |
| `separate` | Each graphic is a scene object of its own at the actor's spot, listed after the actor. Rev 239 on (`class453`, placed by `client.method10677`). |
| `separate_with_depth` | `separate` on a renderer that tests the world's depth, `merged` on a painter. |

The rev-239 client has a depth buffer, so a graphic that wraps round a body is
cut by it there. A painter renderer (`--soft3d`, `--opengl3`, ...) has none: with
`separate` it draws such a graphic wholly over the body. `separate_with_depth`
keeps the wrap on those renderers. The code reads this, never a revision number
(`src/app/app_entity_sync.c`; in v4 `v4/game/paint.c`).

## `[pack]`: the pack revconfig this client expects

```ini
[pack]
revconfig = pack_revconfig_osrs243.ini
```

The file name of the pack revconfig whose client cache this profile was written
for: a name, never a path, because a shipped client has no content tree. It is
the name the server revconfig's `[server] pack_revconfig` names, so the three
files of a revision refer to each other (server -> pack, client -> pack). Only
the entry is read for it; `revconfig` is its only key, and anything else in the
section aborts the boot. Stated by osrs243 and osrs1, the revisions with a pack
revconfig; the others state none.

What the client does with it today: says it once at boot
(`revconfig: client revconfig <entry>, pack revconfig <name>`) and holds it in
`RevConfigProfile.pack_revconfig` for the stamp agreement
(docs/PACK_REVCONFIG.md, "Agreement between client and server"). Nothing
compares it with anything yet.

## Two halves, and why they are separate files

A revconfig is read as a pair, and the split is not arbitrary — it is the line
between what a world **looks like** and what its **cache holds**.

* **`client_revconfig_<rev>_ui.ini` — the layout.** Panels, components, fonts
  *by reference*, where everything sits. It names things by section id
  (`font=b12`), never by cache address.
* **`client_revconfig_<rev>.ini` — the bindings** (and the entry). What each of
  those section ids actually is in this cache: which jagfile archive a sprite
  comes out of, which file stem a font is, which fixed scene slot it pins to.

That is what lets one layout serve several caches. `rs289lc` ships an entry
and no UI file, because 289 did not move the gameframe — it renamed the four
fonts underneath it (`p11` → `p11_full`, a different glyph layout as well as a
different name; see the file's own header). The manifest takes its UI half from
`rs245_2lc` and its entry from `rs289lc`, and neither file has to know.

A cache file also answers for the things the client draws on its OWN behalf and
which therefore have no interface record to carry an id: the graphic-defaults
sprites (compass, map dots, click cross), the fonts it sets hitsplats and the
minimenu in, and the `[script:]` / `[iface:]` / `[varbit:]` / `[seq:]` /
`[setting:]` ids it drives by number. Undeclared means absent — the slot stays
unbound and the feature switches off — because the alternative is a built-in
default, and a built-in default is a wrong answer on every cache but one.

## `[memory]` is required

Every boot states how much memory its client is given, in the cache half (what
a world needs follows what its cache holds), or in the manifest's own
`[revconfig:memory]` when it names no cache INI (`manifest_rs634void.ini`).
Sizes in MB; per key, later sources win (ui INI, cache INI, manifest).

```ini
[memory]
heap_mb=512             ; web: the game thread's heap reserved at boot (software, WebGL2)
heap_mb_webgl1=640      ; web: the same for WebGL1, which keeps a CPU world copy
heap_mb_min=384         ; web: last size tried when the browser refuses the above
worker_heap_mb=128      ; every platform: the most the worker thread may hold (<= 128);
                        ;   0 = no worker thread on this revision
archive_resident_mb=48  ; web: the executor's raw containers kept for in-pass answers
world_ahead_mb=8        ; what of a coming world may be made and not shown yet; 0 = no
                        ;   memory for a second world: the old one goes first (a 64 MB client)
chrome_widgets=4096     ; the in-canvas chrome's widget slots (made on its first widget)
chrome_prims=16384      ; and its display list (made on its first prim); counts, not MB
cache_models=1536       ; what the game thread's cache provider keeps between builds:
cache_sprites=1024      ;   decoded models, sprites, map squares (~250 KB each);
cache_map_squares=32    ;   counts (CacheProviderBudgets *_keep)
cache_locs=4096         ; loc types kept, most recent first, plus all touched since the last build
cache_skeletal_mb=16    ; the matrices of skeletal sequences kept, most recently shown first;
                        ;   what is shown is kept besides. 16 when left out
cache_npc_bodies_kb=4096 ; npc bodies kept put together and lit, 15-30 KB each: 3 MB are the
                        ;   types of five towns. 384 when left out (a 64 MB client)
keep_texture_archive=1  ; 2004: textures are baked when first shown, and their archive (762 KB
                        ;   on 289) is kept for that; 0 = all baked at the start, and it goes.
                        ;   1 when left out; other revisions have none
debug=1                 ; 0 = no developer chrome at all: no dev overlay (frame-time and loc
                        ;   editor panels, the map editor's panels, the settings pickers), no
                        ;   debug side-apps; its buffers below must then be 0
debug_widgets=4096      ; the developer chrome's widget slots and display list, as
debug_prims=16384       ;   chrome_widgets/chrome_prims are the plugin window's; > 0 with debug=1
model_scratch=16384     ; the most vertices one model may have and still be drawn: 2048, 4096,
                        ;   8192 or 16384 (the scene's per-model scratch; its sorter scales with
                        ;   it). The 2004 client's own limit is 4096 (Model.vertexScreenX)
```

This is the one section with no "undeclared means absent": a heap has no absent
state, and a built-in number is a wrong answer on every revision but one. A boot
that leaves a key out does not start -- the client aborts naming the missing keys
(`RevConfigProfile_RequireMemory`), and the web page refuses to load the module
(`torirs_host.js` `heapReserve`), because it reads this section itself, before
the module exists, to size the heap. The page reads `[memory]` and
`[memory@lowmemory]`, so the section takes no `@mobile` variant. A reservation is address space, not
footprint; growth past it stays allowed. Below 256 MB the web reservation cannot
go: the module's memory import asks for its link-time 256 MB at least.

`[memory@lowmemory]` as the revconfigs have it:

| | 2004 (rs*lc) | Old School |
|---|---|---|
| `world_ahead_mb` | 0: one map at a time | 0 |
| `heap_mb` | 256, the least there is | 384, its `heap_mb_min` |
| `cache_models`, `cache_sprites`, `cache_map_squares`, `cache_locs`, `cache_npc_bodies_kb`, `archive_resident_mb` | 96, 256, 0, 0, 384, 8: what `manifest_rs289lc_64mb.ini` was measured with | as `[memory]` |
| `keep_texture_archive` | 0 | |
| `worker_heap_mb` | as `[memory]`: 0 for 225 and 289 | as `[memory]` |

## `[frame]` work_slice_*: how long a frame may be while there is work

A client draws at its own rate -- 50 frames a second, or what the player unlocked --
while it has nothing to build. While work that can run is left (a world coming in, a
sound decoded, old models freed) a frame may be as long as a work slice, and no longer
than the work takes; work that only waits, for the worker or a read, does not count. The
world and what moves in it keep their 50 cycles a second. Every key has a default
(`ledger/work_slice.h`, WorkSliceRule_Default), may stand in either INI or in a
manifest's `[revconfig:frame]`, each by itself, and stops the client when it is given
what it does not take.

```ini
[frame]
work_slice_fps=50,30,12     ; frames a second while there is work, fastest first, 1 to 8
                            ;   of them: the first unless the machine is too slow for it,
                            ;   then the next. One number: there is no other
work_slice_free_percent=25  ; too slow is: the frame's own work leaves less of it (1..90)
work_slice_near_ms=1000     ; or, for an area change: what is near the player would take
                            ;   longer (100..60000)
work_slice_loading_bar=1    ; and for one that takes longer at the last one too: 1 = the
                            ;   loading box until all of the world is there; 0 = it comes in
                            ;   at that rate
```

The client judges it by what its frames and its last area changes took
(`ledger/work_steps.h`), goes back to a shorter frame when that is good again, and shows
the box for nothing but an area change. A step under 10 frames a second is longer than
the cycles a frame can make up (`APP_MAX_CATCHUP_TICKS`): the world slows down in it.

`TORIRS_WORK_SLICE_FPS`, for a test, is over every `work_slice_fps`.

## [music]: songs without instruments (2004)

The songs of a 2004 cache are General MIDI files, and it has no instruments: the
player's own system had them. A profile with this section plays them on a SoundFont
and by the rules of the 2004 clients (`struct RevConfigMusicItem`,
`src/game/rs_old_music.h`); one without it plays the cache's own music (Old School).

| key | what | 225 | 245.2, 254 | 289 |
| --- | --- | --- | --- | --- |
| `soundfont` | the file, as a path at the game server's web port. LostCity's server has one for its web client. Fetched once, when a song first needs it, and kept in parts beside the cache (`<cache dir>.derived`) | the same | the same | `/client/SCC1_Florestan.sf2` |
| `soundfont_file` | one of this machine instead, when it is there; read whole for each song | | | |
| `title_song` | the title's: an id, or a name where the server names its songs | `scape_main` | `0` | `0` |
| `song_waits_for_jingle` | a song that the server names while a jingle plays: `0` ends it, `1` waits until its time is over (Client MIDI_SONG, `nextMusicDelay == 0`; from 254 on, which its manifest says) | `0` | `0`; `1` | `1` |
| `songs_repeat` | a song that is over begins again. It follows the music tab's LOOP button: `1` for a build that has none, `0` for one that has (274 and later), where the server sends the song again when the player wants it | `1` | `1` | `0` |

With a SoundFont the last two are required (`RevConfigProfile_RequireMusic`). No
SoundFont to be had: one line in the log, and no music. Neither the file nor any song
belongs in this repository.

A world of this kind starts with its sound on: it has no master volume to raise, only
the two settings that its server keeps (varp clientcodes 3 and 4).

## [detail]: how much of the world and its sound is made, per revision

The original clients have a low-memory mode of their own, and what it leaves out is
the revision's. So every rule is a key: `[detail]` says what this client does as a
rule, which is all of it on every revision, and `[detail@lowmemory]` what the original
client of that revision does in its low-memory mode, those keys alone that differ. The
client does exactly what they say (`struct RevConfigDetailItem`, resolved into `struct
ToriRS_LowMem`, `src/engine/torirs_lowmem.h`).

`[detail]` is required, every rule, in the revconfig or in the manifest's own
`[revconfig:detail]` (`RevConfigProfile_RequireDetail` names the missing keys and aborts).
What says how a rule is done is required where that rule is on: `ground_colour`,
`ground_light_divisor` and with `table` its `ground_colour_table` for
`ground_untextured=1`; `full_build_squares` for `build_level=current`;
`unload_models_keep_use` for `unload_models=1`; `crowd_idle_anim` for a `crowd_players`
above 0. A revision whose original nobody has read has no `[detail@lowmemory]`
(`manifest_rs634void.ini`).

Each value is the original's, sound too (the owner, 2026-12-31: "If the og client plays
sound in low memory, then we should"): the 2004 clients are silent, Old School plays,
mono. A profile that is no client's own (`osrs_static`, `osrs_kronos`, `torirs`,
`torirs_extras`) has those of the revision it comes from.

The rules in low memory mode, with the reference lines they come from (2004: the 289 Java client,
`jagex2/client/Client.java`, `ClientBuild.java`, `dash3d/World.java`,
`dash3d/Pix3D.java`, and the 225 deob `deob/client.java`, `World.java`,
`World3D.java`, `PlayerEntity.java`; Old School: the rev-239 deob,
RuneLite 1.12.33, whose low-detail flag is `client.field831` with
`class112.field1599` and `class393.field4926` its copies):

| key, and what `[detail]` says | 2004 (rs225lc, rs245_2lc, rs289lc) | Old School (osrs*) | Old School launch (osrs1) |
|---|---|---|---|
| `texture_size` 128 | 64: a 128 texture halved (Pix3D.unpackTextures 2345; 225 Pix3D 197) | 128: the TextureProvider is built at 128 whatever the mode (Statics 32188) | 64: `TextureManager(..., lowMem ? 64 : 128)` (Client 1951) |
| `texture_anim` 1 | 0: Client.textureRunAnims returns (5626; 225 client 3381) | 1: no reader of the flag | 1: runAnims every frame (Client 4193) |
| `ground_untextured` 0 | 1: a textured floor draws gouraud (World 928/947/1841; World3D 1895/1916/1982) | 1: class155 (lines 52, 82, 139) | 1 |
| `ground_colour` | `table`: World.field330 / World3D.TEXTURE_HSL by texture id | `texture`: the texture definition's average (class117.method4328 -> class145.field2181) | `texture` |
| `ground_light_divisor` | 160: World.method93 `(127 - c) * (hsl & 0x7F) / 160` | 128: class112.method3919 `(hsl & 0x7F) * c >> 7` | 128 |
| `ground_decor_keep` `all` | `active,forcedecor`: ClientBuild.addLoc 500, checkLocations 231 | adds `blockwalk` (interact type 1) and `hidden_overlay` (an untextured 0xFF00FF overlay): class454.method10145 86..96, Statics 24992 | `active,forcedecor,blockwalk` (ClientBuild.addLoc 481) |
| `floor_high_detail` `keep` | `skip`: a 0x10 tile has no floor (ClientBuild 885) | `skip_unless_bridge`: kept when level 0 of the column is a bridge (rl4 664, Statics 31195) | `skip_unless_bridge` (ClientBuild 842) |
| `loc_high_detail` `keep` | `skip`: ClientBuild.addLoc 480 | `keep`: class454 places every loc | `skip` (ClientBuild.addLoc 416) |
| `loc_low_detail_models` 0 | `1`: LocType opcodes 1/5 read a later model table only when `models == null \|\| lowMemory` (the 317-lineage decoder; not checked against the 289 source in this tree) | `1`: opcodes 6/7 skip a later table when `var4 != null && !field4926` (class393 438/454; rev 242 class406 536/562, `field4985`). A record with two tables lists its low-detail models second: Seers' Village's roofkit (25913) has slate roofs 15211..15228, then flat placeholders 27349..27374 |
| `build_level` `all` | `current`: only tiles whose getVisBelowLevel is minusedlevel (ClientBuild 480/885), World.fillBaseLevel(minusedlevel), and a level change rebuilds behind "Loading - please wait." (Client.checkMinimap 5838; 225 client 10857) | `all`: every level; the scene's minimum plane is the lowest built (rl4 450/665, class103.field1442), no rebuild on a level change | `current`: rebuild on a level change (Client 4903..4913) |
| `full_build_squares` | `33_71,33_72,33_73`: their presence builds every level (Client.mapBuild 5913; 225 client 8949) | `none` | `none` |
| `loc_change_other_level` `apply` | `ignore`: Client.locChangeUnchecked 7811; 225 client 7343 | `apply`: the test is there (Statics.method13799 32968) but the method clears the flag around it | `ignore` (Client 7602) |
| `unload_models` 0 / `unload_models_keep_use` | 289 and the on-demand profile: `1` / `0x79` -- after a build every model whose model_index use has none of the item and tutorial-island bits is unloaded (Client.mapBuild 5961); 225 (no on-demand index): `0` | `0` | `0` / `0` |
| `crowd_players` 0 / `crowd_idle_anim` | `50` / `0`: past 50 other players an idle one (secondaryAnim == readyanim, no loc riding) is drawn unanimated with no spotanim (Client 5164, ClientPlayer 196/343; 225 client 2772, PlayerEntity 172/291) | `50` / `1`: no spotanim and no loc model, still animated (Statics 41399, class60 670/733) | `50` / `0` (Client 4240; 200 when not low memory) |
| `sound` 1, `music` 1 | `0`, `0`: no JagFX unpack, no wave queued, no song requested (289 Client 1775/2021/4709/7205/7217/7230; 245.2 Client 1715/7482/7496/7535; 254 Client 1670/7187/7200/7324; 225 client 6451/7716/10107/10319/10340) | `1`, `1` | `1`, `1` |
| `stereo` 1 | `1` (the mode does not touch it) | `0`: the PCM player opens with `!client.field831` channels (Statics 31764) | `0`: `PcmPlayer.init(22050, !lowMem, 2)` (Client 1756) |
| `login_flag` 0 | `1`: `p1(lowMem ? 1 : 0)` (Client 2968; 225 client 7133) | `1`: bit 0 of the client-settings byte (client.java 1349) | `1` (Client 2143) |

Not rules of the mode, though they look like ones: the 225 title flames run in
low memory too (client.drawFlames has no test of it), and Pix3D's texel pool
(20 slots of 64x64 or 128x128) and its lowmem textureRaster (the 64-texel
addressing) follow from `texture_size` -- this client bakes every texture once
at its size and its kernels address 64 or 128 per texture.

## [logout]: the world's logout clocks (read by torirsserver)

The one section the client does not read: the loader skips it whole
(`revconfig_load.c`), and `torirsserver` reads it from the same cache INI at boot
(`ToriRSServer_LogoutClocksLoad`: `TORIRSSERVER_REVCONFIG`, else
`revconfig/<rev>/client_revconfig_<rev>.ini` from its working directory, the package
root on the NUC).

```ini
[logout]
no_connection_ticks=500 ; a dropped connection: an idle logout after this, deferred by combat
no_response_ticks=500   ; nothing heard (dropped, or a hidden tab whose page stopped): forced
```

Game ticks. Undeclared, the server runs LostCity's `TIMEOUT_NO_CONNECTION` and
`TIMEOUT_NO_RESPONSE` (50 and 100) and says so on its boot line; the environment
variables `TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS` / `_NO_RESPONSE_TICKS` beat
both (a test's short clock).

## Var names

A `[varbit:]` / `[varp:]` / `[varc:]` section is named the way the content tree
names vars: kind and id first, `[varbit:varbit_cutscene_status]`, see
OSRS-Content's README "Var names carry their kind and id". The id in the name is
the one the section declares, and a name means the same var in every revision
that declares it (`[varp:varp173_run_mode]` is `id=173` in osrs239, rs245_2lc and
rs289lc alike), so code looks one spelling up across revisions.

## Naming

`<epoch><revision>`, where the epoch is `osrs` (OldSchool) or `rs` (everything
before it), and an `lc` suffix marks a Lost City build. The directory and the
files inside it carry the same name, so a path names its own profile.

## What is here

| directory | |
|---|---|
| `rs225lc/` | LostCity's May-2004 build, 225 (dat1). Both halves: its 789x532 applet frame and 225-only loading list (UI), and its media names and interface ids (cache). |
| `rs245_2lc/` | The Lost City 2004 gameframe (dat1). The UI half of every dat1 world in this tree from 245.2 on. |
| `rs289lc/` | Cache bindings for Lost City's January-2005 build. Cache half only. |
| `osrs1/` | OldSchool revision 1, the 16 February 2013 launch build (dat2, a 2007-era engine). Both halves: its title screen and login text (UI), and its fonts, client-owned sprites by name, ids, `[detail]`, feature era `osrs1` and the roles of its fixed toplevel 548 (cache). The gameframe is the cache's own 548; `manifests/manifest_osrs1_offline.ini` boots it. |
| `osrs217/` | OldSchool 217-era (dat2). |
| `osrs239/` | OldSchool 239 (dat2). Cache half only — the gameframe is the cache's own IF3 tree, so there is no layout to state. |
| `osrs_static/` | The generic OldSchool static gameframe, for the `--dat2` client-built path rather than a cache interface. |
| `osrs_kronos/` | As above, for a Kronos server's screen 165 layout. |
| `cullmaps/` | Baked painter cull maps (`.bin`, gitignored — regenerate with `tools/deprecated/gen_painters_cullmap/`). |

## Why it is not under `v0/`

It used to be, and before that `src/osrs/revconfig/configs/`. `v0/` is the
retired first client; this data is read by the *current* one — `src/main.c`'s
defaults, every dat1 manifest, `test-ui-slots`. Boot data that the live client
cannot start without does not belong inside a tree kept only for reference,
where the next person to delete `v0/` takes the client with it.

The revconfig **code** (`revconfig.c`, `uitree_load.c`) stayed in `v0/`, because
that really is retired: `src/revconfig/` and `src/engine/uitree_builder/` are
what read these files now.
