# Project conventions

## Never return early because an input parameter is wrong — assert

A function that is handed something it cannot accept must **abort loudly**, not
return a neutral value and let the caller carry on. Use `assert()` from
`<assert.h>`.

```c
/* NO — the caller's bug becomes a silent no-op, surfacing later as a
 *      blank frame, a missing sound, or a corrupt buffer. */
bool
ToriDraw_ComputeTextureUvBases(
    const struct ToriDraw_TextureUvSource* model,
    struct ToriDraw_TextureUvBasis* out_basis)
{
    if( !model || !out_basis || model->textured_face_count <= 0 )
        return false;

/* YES — the contract violation stops here, at the frame that caused it. */
bool
ToriDraw_ComputeTextureUvBases(
    const struct ToriDraw_TextureUvSource* model,
    struct ToriDraw_TextureUvBasis* out_basis)
{
    assert(model);
    assert(out_basis);
    if( model->textured_face_count <= 0 )
        return false;
```

One `assert()` per condition, never `assert(a && b)` — the failure message must
name the parameter that was wrong.

### Where the assert goes relative to a residual guard

Split a compound guard: the contract violations become asserts, and any
condition that is a *legitimate* runtime state stays behind as a guard. Placement
depends on whether that guard reads the pointer:

```c
/* Guard reads the pointer -> assert FIRST, or the guard dereferences NULL. */
assert(str);
if( str[0] == '\0' )
    return 0;

/* Guard is independent -> assert AFTER, so a documented empty-input
 * no-op still returns instead of aborting. */
if( count == 0 )
    return NULL;
assert(items);
```

### "The data is optional" is the CALLER's condition, not the callee's

This is the trap. When a field is optional — an unrigged model's
`vertex_bones`, an untextured model's `face_textures`, a widget with no label,
a painter with no occluders — it is tempting to write the callee as
"absent in, absent out" and call it legitimate. It is not: it makes every
genuine caller bug silent for the sake of saving the caller an `if`.

Put the existence test where the knowledge is, and assert in the callee:

```c
/* NO — now nobody can pass this a bad pointer by mistake and find out. */
struct ToriDraw_Bones*
ToriDraw_BonesCopy(const struct ToriDraw_Bones* src)
{
    if( !src || src->bones_count <= 0 || !src->bones )
        return NULL;

/* YES — "does this model have bones?" is answered once, by the caller. */
ToriDraw_BonesCopy(const struct ToriDraw_Bones* src)
{
    assert(src);
    assert(src->bones_count > 0);
    assert(src->bones);
    ...
}
/* call site */
if( src->vertex_bones )
    dst->vertex_bones = ToriDraw_BonesCopy(src->vertex_bones);
```

Where the callee is reached through a macro or a dozen call sites, put the test
in the macro — one place, still not the callee (`TORIDRAW_MODEL_COPY`).

### What genuinely is not a contract violation

Only two things:

- **Deallocators.** `free(NULL)` is an idiom; `*Free`, `*Cleanup`, `*Destroy`,
  `*Release` must accept NULL.
- **A sentinel that carries its own meaning**, distinct from "absent":
  `dat2_id_wanted(NULL)` means *want every id*, not *no ids*.

Non-pointer parameters are not covered by any of this. `if( !wearable )` on an
`int` flag is a plain boolean test — asserting it aborts on the common case.

## An allocation failure is an assertion, not an `if`

`malloc`/`calloc`/`realloc`/`strdup` returning NULL is not a case to handle —
handling it is what turns an out-of-memory into a blank model, an empty npc
table, or a truncated packet that reads as valid data. Assert the result.

```c
/* NO — every one of these silently produces a wrong-but-plausible program. */
struct ToriDraw_Sprite* sprite = malloc(sizeof(*sprite));
if( !sprite )
    return NULL;

g_npcs = calloc(count, sizeof(*g_npcs));
if( !g_npcs ) { g_npc_count = 0; return 0; }   /* now "there are no npcs" */

if( pixels )                                    /* silently skips the work */
{
    ...fill pixels...
}

/* YES */
struct ToriDraw_Sprite* sprite = malloc(sizeof(*sprite));
assert(sprite);
```

This covers the `if( p ) { ...use p... }` shape too: the success-conditional is
the same silent skip written the other way round.

The one exception is a path that **already fails loudly** — `die()`,
`SSVM_Abort()`, `abort()`, `exit()`. Those carry a better message than an
assert would; leave them.

When a compound guard mixes an allocation with something else, split it, and
mind the order — an assert must precede a guard that reads the pointer:

```c
data = malloc(size);
assert(data);
if( fread(data, 1, size, f) != size )
    return -1;
```

### Do not write tests that pin silent-failure behaviour

`TEST_ASSERT(f(NULL) == 0, "f tolerates NULL")` freezes the exact habit above.
If NULL is a contract violation, delete the line rather than keeping the guard
alive to satisfy it.

## Never mutate source in this working tree to prove a test fails

Several sessions build from this checkout at once, into shared object
directories (`src/build_opt_es`, `src/build_opt`, ...). A mutation check that
edits a real file, runs a test, and restores it leaves a window in which any
other build compiles the mutant. The restore does not undo that: the object
can finish after the restore, and GNU Make 3.81 here compares whole-second
mtimes, so the object never looks stale again.

This happened on 2026-09-16. A check deleted the blank-line rule from
`3rd/toridraw/toridraw_font.c` for eight seconds; a concurrent build compiled
`src/build_opt_es/toridraw_unity.o` from it in the same second as the restore,
and every later `./launch` linked the mutant. The chat filter labels overlapped
"On" on every renderer while the source, the tests, and every clean private
build said the bug was fixed.

```sh
# NO — mutates the tree other builds are reading.
sed -i '' 's/rule/(void)0/' 3rd/toridraw/toridraw_font.c && make test-x; git checkout 3rd/toridraw/toridraw_font.c

# YES — mutate a throwaway worktree; the shared tree never sees the mutant.
git worktree add --detach "$SCRATCH/mut" HEAD
cp 3rd/toridraw/toridraw_font.c src/ui/test/font_markup_test.c ...   # uncommitted work the test needs
( cd "$SCRATCH/mut" && <apply mutation> && make -C src PLATFORM_OBJ_BASE=build_mut test-x )
git worktree remove --force "$SCRATCH/mut"
```

The same holds for any temporary edit to a source file that is not the change
itself (a probe, a forced branch, a commented-out call): do it in a worktree,
or make it the committed change.

If a build ever disagrees with its source, delete the object and rebuild; do
not trust `make` to notice.

## No `switch` inside a protothread

A protothread is any function whose body sits between `PT_BEGIN(...)` and
`PT_END(...)` — the `PT_*` macros are how you recognise one (`PT_BEGIN`,
`PT_END`, `PT_YIELD`, `PT_EXIT`, `PT_WAIT_*`, and what is made of them:
`TASK_AWAIT_*`, `TASK_YIELD_*`, `CONTINUATION_AWAIT_*`; anything that expands
to one of those is a suspension point). `PT_BEGIN` opens a `switch` on the
saved resume point and every suspension point expands to a `case __LINE__:`
label. A `switch` written inside that body captures any label inside it, so
on resume the outer switch finds no case, skips the body, and the task reaches
`PT_END` as if it had finished — without stepping its child, with a landed
answer still in its item. That is not a compile error; it is a silent
use-after-free (`Task_AppPlaceholder_Run`, 2026-09-18).

So: **never write a `switch` anywhere between `PT_BEGIN` and `PT_END`**, even
one with no suspension point inside it, even one that compiles. Dispatch with
an `if`/`else` chain, or call a plain (non-PT) helper that contains the
`switch` and returns a plan, then do the awaits linearly. `make -C src
check-pt-switch` (tools/pt_switch_audit.py) must print `total 0`.

## A lookup must not re-walk the UI tree on a frame where nothing changed

A loop over every node (`for( i = 0; i < tree->component_count; i++ )`,
~7,000 on an OSRS239 frame) is fine once when something changed. Asked again
per widget per frame, it is the failure that ran the Stone Drawer at 68 ms a
frame on the phone and 1 ms on the desktop, where nobody saw it
(`UITree_FrameSlotMemberNode`, 2026-09-21): a lookup whose MISS was never
remembered, asked fourteen times per tab stone per frame.

- **Remember misses, not just hits.** "Not found" is an answer. Key it on
  what can change it (`generation`, `id_generation`, `frame_stamp_serial`),
  and give "cannot say yet" its own value instead of refusing to cache: a
  role fallback returns `-3` while its pack or enum is not resident, and `-1`
  is remembered.
- **Scan a candidate list, not the tree**, when only a few node kinds can
  answer (`frame_slot_candidates`, the canvas-query candidates).
- **Every whole-tree loop is marked** on one of the three lines above it:
  `UITREE_SCAN_METER(tree);` (walks of a subtree, pack or enum:
  `UITREE_SCAN_METER_NODES(n)`), or `/* tree-walk-exempt: <reason> */` for
  code the frame loop never runs (boot, teardown, a debug dump).
  `make -C src check-tree-walks` must pass.
- **Slot stamps go through `UITree_FrameStamp`**, never a direct write to
  `slot_tag` / `frame_member_plus1`: the candidate list trusts the serial.

The meter judges it at run time: if steady frames (topology, ids and stamps
unchanged) average more than `UITREE_SCAN_METER_STEADY_WALKS` whole-tree walks
over the last `UITREE_SCAN_METER_WINDOW`, the client prints a `uitree:` line
naming the site, a debug build asserts, and `TORIRS_SCAN_METER_STRICT=1`
aborts. `make -C src check-scan-meter` runs the real client under every frame
provider and the phone's mobile identity and must pass after any change to a
plugin, the bridge or a tree lookup. `TORIRS_SCAN_METER_TRACE=1|2` prints the
per-frame reading and sites.

## An ASan binary on this Mac runs with the dyld shim, or it hangs at startup

`-fsanitize=address` binaries spin forever before `main` on macOS (LLVM
#182943: `dyld_shared_cache_iterate_text` allocates through `_Block_copy`
before ASan's malloc interceptor is ready). The tree carries the fix,
`src/platform/asan_dyld_shim.c`, built as `$(OBJ_DIR)/asan_dyld_shim.dylib`
and linked into the CLIENT targets under `ENABLE_ASAN=1`. The server targets
(`torirsserver`, `dev_torirsserver`, ...) do NOT link it. A server built with
`ENABLE_ASAN=1` and run bare sits at 100% CPU with a 2 MB footprint, no
session files, nothing on stderr — and looks like a slow sanitizer run. On
2026-10-09 that cost forty-five minutes of waiting on a process that had
never reached `main`.

```sh
# NO -- hangs before main, silently.
./src/build_sanity_opt_asan/torirsserver --scriptrun ...

# YES -- the shim interposed; any ASan objdir's copy is the same interposer.
DYLD_INSERT_LIBRARIES=$PWD/src/build_asan/asan_dyld_shim.dylib \
  ASAN_OPTIONS=halt_on_error=0:log_path=... UBSAN_OPTIONS=print_stacktrace=1:log_path=... \
  TORIRS_STDERR_UNBUFFERED=1 ./src/build_sanity_opt_asan/torirsserver --scriptrun ...
```

Before waiting on any sanitizer run, confirm it reached `main`: a session
file, a log line, or RSS in the hundreds of MB within the first seconds.
Whole-server UBSan is not `ENABLE_UBSAN=1` (ToriDraw-only); pass the
compiler through `PLATFORM_CC='cc -fsanitize=undefined -fsanitize-recover=all'`
on its own `PLATFORM_OBJ_BASE`, because a command-line `CFLAGS=` replaces
the Makefile's flags.

## An editor UI change is checked by USING the editor, not by a photograph

The map editor was built against one-shot photographs (`TORIRS_EDITOR_<PANEL>=...`
poses one panel, `TORIRS_PRESENT_BMP` writes one frame) and headless tests.
Both stayed green while the editor could not get through a small job. On
2026-11-09 an hour spent building one quest in it found about a hundred
faults no posed frame can show: the click that dismissed a menu also painted
the terrain under it; picking a palette colour silently changed the armed
tool; a line typed into a dialogue node was thrown away unless a button
600 px below was pressed; a record made by Copy to new could never be placed;
a floating panel's Close box closed the World under it.

So before and after a change to a panel, the dock or the chrome toolkit,
drive the RUNNING editor through a real task with the agent API
(docs/AGENT_API.md has every verb), and read what it says back.

```sh
# NO -- proves one frame can be drawn.
TORIRS_EDITOR_TRIGGERS=fenwick TORIRS_PRESENT_BMP=shot.bmp ./src/torirs --manifest ...

# YES -- do what a user does.
python tools/agent/torirs_agent.py start <manifest> --window 1600x900
python tools/agent/torirs_agent.py set Find crate panel=Catalog
python tools/agent/torirs_agent.py ui panel=Catalog visible_only=true   # the rows, as data
python tools/agent/torirs_agent.py action tool.place
python tools/agent/torirs_agent.py world_click x=3226 z=3232 level=0
python tools/agent/torirs_agent.py editor       # tool, selection, unsaved, status sentence
python tools/agent/torirs_agent.py shot out.png
```

What that run needs, each learned by getting it wrong:

- **Its own settings.** The editor reads and writes `editor_layout.ini`,
  `editor_hotkeys.ini`, `editor_prefs.ini`, `editor_recent.ini` and
  `preferences.ini` in the working directory -- the owner's. Point
  `TORIRS_EDITOR_LAYOUT`, `_HOTKEYS`, `_PREFS`, `_RECENT` and `TORIRS_PREFS`
  at a scratch directory per run, spelled with forward slashes. Two runs
  sharing one directory restore each other's layout: a "regression" chased
  for twenty minutes on 2026-11-09 was the previous run's saved windows.
- **Its own content tree, or no saves.** There are no lanes: an editor opens
  a revconfig as a SESSION (docs/MAPED_SESSIONS.md) and every save goes
  straight into its content tree. `torirs_agent.py start` refuses an editor on
  a tree that is not yours. Make one --
  `python tools/agent/torirs_agent.py content <scratch>/content` (a git
  worktree of OSRS-Content: about 90-200 s on Windows, seconds in WSL; it
  prints the tree) -- and pass `start <manifest> --content <tree>`; or pass
  `--read-only` when you only look (the session refuses every save and
  Submit). The session's build output, logs, game server and its ports are
  in `build/sessions/<world>@<hash>/` of the repository you run from, never
  in the content tree; two sessions never share ports.
- **Its own binary.** `make -C src PLATFORM=<platform> OPT=1 PLATFORM_OBJ_BASE=build_<name>
  PLATFORM_TARGET=torirs_<name>.exe all` builds into an object directory no
  other session uses; pass it to `start --exe`. Build `torirsmaped` with the
  same PLATFORM_OBJ_BASE: the editor starts its server from
  `src/build_<name>_opt/` (the editor server is always its own process;
  without one the editor stays off and says so).
- **No truncation lines.** The chrome cuts a label or a tooltip at 63 bytes
  and says so in the Output console the first time it is shown
  (`chrome: <panel> tooltip cut to 63 of 77 bytes`). Zero such lines after
  opening what you changed is part of done.
- **No real editor on the owner's desktop.** A client started with
  `--agent-port` (or `TORIRS_MAPED_NO_EXTERNAL_EDITOR=1`) holds every Open in
  editor, file-manager and diff launch: it logs and answers the command line
  and starts nothing, until `external_editor command="<logger> {path}:{line}"`
  arms Open in editor for that session. Make that your first call anyway, and
  read it back (`held: false`, `template` your logger).

Scripts are not edited in the editor: RuneScript is written in the owner's
own text editor, and the map editor's part is to open the file, show it in
Explorer or Finder, and offer names, paths and snippets to copy (the Triggers
panel). Do not grow the in-app builders.
