# src/forms — canonical forms

rscache is moving to the shape of 3rd/rsprot. Three layers:

| Layer | Where | What |
|---|---|---|
| Revisions | `src/revisions/tables/<name>.c` | One `const struct RSCache_Rev RSCACHE_REV_<NAME>` per revision: identity + which form each datatype calls. Data only. |
| Canonical forms | `src/forms/<area>/<type>_vN.c` | One byte layout each: decode + encode, straight-line. |
| Parts | `src/rsbuffer.h`, `src/forms/parts/`, area-local files | Shared readers/writers the forms call. |

## Rules for a form

- A form's functions take bytes (`struct RSCache_Buffer*`, or `data`/`size`) and
  the record struct. They NEVER receive `struct RSCache*`, a flags word, a
  version number or a revision. If two revisions lay a record out differently,
  that is two forms (or one form + a part both call), and the revision tables say
  which revision calls which.
- Straight-line: read the record through, then test once at the end with
  `RSCache_BufferShortRead(buf)` (see "Short reads" in `src/rsbuffer.h` for
  exactly which reads latch; `gusmart`, `greadto`, `gparams` and the `*at`
  readers do NOT).
- Assert contract violations and allocation results (top-level CLAUDE.md);
  truncated or malformed data is a return value, not an assert.
- `make -C 3rd/rscache check-forms` (tools/check_forms.py) must print
  `total 0`. In `src/forms/**` it rejects `struct RSCache` / `cache->` / `->rev`,
  `->revision`, `RSCache_Is(Dat1|Osrs|Rs2Dat2)`, `RSCache_HasQuirk`,
  `RSCache_RevisionAtLeast*`, `flags & RSCACHE_`. Files named `*_slots.h` and
  `*_api.c` are exempt from the first rule only. In `src/revisions/tables/` and
  `src/revisions/slots/` it rejects `if` / `switch` / `for` / `while` / `?`.
  Comments and strings are ignored.

## Naming

- Files and functions: `<type>_v<N>` — `obj_v3.c`, `obj_v3_decode`,
  `obj_v3_encode`. N counts layouts of that type in this library, oldest first.
- Family infix only where lineages diverge and both continue:
  `_osrs_`, `_rs2_`, `_jag_` (dat1/jagfile) — e.g. `loc_rs2_v1.c`.
- Slot members: what the caller asks for (`decode`, `encode`,
  `decode_terrain`, ...), typed as function pointers to the form signature.

## The revision table

`src/rscache_rev.h`:

```c
struct RSCache_Rev {
    const char* name; int game; int epoch; int revision; uint32_t quirks;
    struct RSCache_SoundSlots sound;  struct RSCache_MusicSlots music;
    struct RSCache_ModelSlots model;  struct RSCache_SeqSlots   seq;
    struct RSCache_ObjSlots   obj;    struct RSCache_NpcSlots   npc;
    struct RSCache_LocSlots   loc;    struct RSCache_MiscSlots  misc;
};
```

Quirk builds are revisions of their own: `osrs184_kronos`, `rs634_void`. A
form never tests a quirk.

Tables: lc225 lc245_2 lc254 lc289 osrs184_kronos osrs230..osrs239 osrs241
osrs242 osrs243 rs530 rs558 rs634 rs634_void rs643 rs727. Registry in
`include/rscache_revs.h`: `rscache_revs[]`, `rscache_revs_count`,
`RSCache_RevByName`, `RSCache_RevFor(game, epoch, revision)` (stock builds
only), `RSCache_RevForIdentity(game, epoch, revision, quirks)`.

`struct RSCache` carries `const struct RSCache_Rev* rev`. Every revision
profile function, `RSCache_ProfileByName` and `RSCache_ProfileForIdentity` (on
an exact match incl. quirks) set it; it is NULL from `RSCache_ProfileZero`
and for unlisted identities. In this phase NULL is tolerated; refusing comes at
the end of the migration.

## How a public entry point forwards

Existing public functions (`RSCache_Dat2ObjDecode(cache, ...)` etc.) keep their
signatures. Migrating one means its body becomes:

```c
assert(cache);
assert(cache->rev);                 /* once the type is migrated */
return cache->rev->obj.decode(buffer, out);
```

That function lives in the area's existing `src/datatypes/*.c` file, or in a
shim `src/forms/<area>/<area>_api.c` (exempt from the profile rule). The
`RSCache_<Type>Flags` / `RSCache_<Type>CodecVersion` derivations go away once
every revision's slot is stated; until then a slot left `{ 0 }` (NULL) may fall
back to the old path with `if( !cache->rev || !cache->rev->obj.decode )`.

## File ownership (agents run in parallel in one tree)

An area agent may edit ONLY:

- `src/forms/<area>/**` — its forms, `<area>_slots.h`, `<area>_unity.inc`,
  optional `<area>_api.c`, area-local parts;
- `src/revisions/slots/slots_<area>.h` — replace its `{ 0 }`s;
- the area's existing files in `src/datatypes/` and their tests in `test/`
  (new tests: `test/test_<area>_*.c`).

Areas: `sound`, `music`, `model`, `seq` (sequences, bas), `obj`, `npc`, `loc`,
`misc` (everything else: sprites, fonts, textures, frames, framemaps, animaya,
skeletal bases, components, maps, spotanim, flo, idk, enum/struct/param/db/var/
inv, healthbar/hitsplat, mapelement, worldmap, soundscape, defaults).

Frame-owned — do NOT edit: `src/rscache_rev.h/.c`, `include/rscache_revs.h`,
`include/rscache.h`, `rscache_unity.c`, `src/forms/forms_unity.inc`,
`src/forms/parts/**`, `src/revisions/tables/**`, `src/revisions/rev_*.c`,
`src/rsbuffer.*`, `makefile`, `tools/check_forms.py`. A part another area also
needs: keep a local copy in your directory and report it; it is merged into
`src/forms/parts/` later.

## Compiling a form in

Add `#include "<file>.c"` to your own `src/forms/<area>/<area>_unity.inc`.
Forms compile into `rscache_unity.c` BEFORE `src/datatypes/`, so a form cannot
call a datatype's `static` helper: move the helper into the form or an
area-local part (datatypes later in the TU can then use it). Declarations a
datatype needs from a form go in a header under `src/forms/<area>/`, included
from your `<area>_slots.h`. Everything is one TU: prefix every `static` name
with the type (`obj_v3_read_ops`) to avoid collisions.

## Building and testing

Build only into your own object directory — never `build`, `build_base` or a
directory another session uses:

```sh
make -C 3rd/rscache BUILD=build_<area>                       # unity TU, warnings on
make -C 3rd/rscache BUILD=build_<area> build_<area>/test_x   # one test
make -C 3rd/rscache check-forms
```

No new warnings in the unity TU. Do not mutate source to prove a test fails;
use a scratch `git worktree` (top-level CLAUDE.md).

Makefile caveat: `make test` builds every `test/test_*.c` against the unity
object, so a half-migrated area breaks every other agent's link. Keep the tree
compiling at every save. Do not run `make tools` into the shared tree: its
binaries are written next to their sources (`tools/<tool>/<tool>`) whatever
`BUILD` says, and other sessions run them.
