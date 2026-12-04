# revconfig

Boot data, alongside [`manifests/`](../manifests) and [`profiles/`](../profiles):
the INI pairs a manifest names in `[ui:boot]`.

```ini
[ui:boot]
chrome=revconfig
revconfig_ui=../revconfig/rs245_2lc/rs245_2lc_dat1_ui.ini
revconfig_cache=../revconfig/rs289lc/rs289lc_dat1_cache.ini
```

## Two halves, and why they are separate files

A revconfig is read as a pair, and the split is not arbitrary — it is the line
between what a world **looks like** and what its **cache holds**.

* **`*_ui.ini` — the layout.** Panels, components, fonts *by reference*, where
  everything sits. It names things by section id (`font=b12`), never by cache
  address.
* **`*_cache.ini` — the bindings.** What each of those section ids actually is
  in this cache: which jagfile archive a sprite comes out of, which file stem a
  font is, which fixed scene slot it pins to.

That is what lets one layout serve several caches. `rs289lc` ships a cache file
and no UI file, because 289 did not move the gameframe — it renamed the four
fonts underneath it (`p11` → `p11_full`, a different glyph layout as well as a
different name; see the file's own header). The manifest takes its UI half from
`rs245_2lc` and its cache half from `rs289lc`, and neither file has to know.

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
archive_lru_mb=24       ; web: the executor's decoded-archive LRU
archive_resident_mb=48  ; web: the executor's raw containers kept for in-pass answers
world_stage_mb=4096     ; every platform: 0 = a rebuild never stages a second scene beside
                        ;   the drawn one (built in place: a 64 MB client); else the usual caps
chrome_widgets=4096     ; the in-canvas chrome's widget slots (made on its first widget)
chrome_prims=16384      ; and its display list (made on its first prim); counts, not MB
cache_models=1536       ; what the game thread's cache provider keeps between builds:
cache_sprites=1024      ;   decoded models, sprites, map squares (~250 KB each);
cache_map_squares=32    ;   counts (CacheProviderBudgets *_keep)
lowmem=0                ; 1 = the reference client's low-memory mode (Client.setLowMem):
                        ;   textures at 64x64, no ground decoration that is neither
                        ;   active nor forcedecor (ClientBuild.addLoc), and no sound
                        ;   effects or music (the effects archive is not kept)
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
the module exists, to size the heap. The page reads plain `[memory]` only, so the
section takes no `@mobile` variant. A reservation is address space, not
footprint; growth past it stays allowed. Below 256 MB the web reservation cannot
go: the module's memory import asks for its link-time 256 MB at least.

## Var names

A `[varbit:]` / `[varp:]` / `[varc:]` section is named the way the content tree
names vars: kind and id first, `[varbit:varb542_cutscene_status]`, see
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
