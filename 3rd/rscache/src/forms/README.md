# src/forms — canonical forms

rscache has the shape of 3rd/rsprot. Three layers:

| Layer | Where | What |
|---|---|---|
| Revisions | `src/revisions/tables/<name>.c` | `const struct RSCache_Rev RSCACHE_REV_<NAME>`: identity + the form each datatype calls. Data only. |
| Canonical forms | `src/forms/<area>/<type>_vN.c` | One byte layout each: decode + encode, straight-line. |
| Parts | `src/rsbuffer.h`, `src/forms/parts/`, area-local files | Shared readers/writers the forms call. |

## Rules for a form

- A form takes bytes (`struct RSCache_Buffer*`, or `data`/`size`) and the record
  struct. It NEVER receives `struct RSCache*`, a flags word, a version or a
  revision. Two layouts are two forms (or two forms sharing a part); the
  revision tables say which revision calls which. Forms never test quirks:
  a quirk build is its own revision (`osrs184_kronos`, `rs634_void`).
- Straight-line: read the record through, test once at the end with
  `RSCache_BufferShortRead(buf)`. "Short reads" in `src/rsbuffer.h` lists
  exactly which reads latch; `gsmart2or4_assert`, `gdata`, `gparams` and the `*_at`
  readers do NOT.
- Assert contract violations and allocation results (top-level CLAUDE.md);
  truncated or malformed data is a return value, not an assert.
- `make -C 3rd/rscache check-forms` (tools/check_forms.py) must print `total 0`.
  In `src/forms/**` it rejects `struct RSCache` / `cache->` / `->rev`,
  `->revision`, `RSCache_Is(Dat1|Osrs|Rs2Dat2)`, `RSCache_HasQuirk`,
  `RSCache_RevisionAtLeast*`, `flags & RSCACHE_` (`*_slots.h` and `*_api.c`
  are exempt from the first rule only). In `src/datatypes/**` it rejects
  `RSCache_Is*` / `RSCache_HasQuirk`. Anywhere under `src/` it rejects the
  names of the deleted revision ladder (era predicates, codec pins, group
  revisions, per-revision profile constructors, layout flag words; the
  docstring of tools/check_forms.py lists them). In `src/revisions/tables/`
  and `src/revisions/slots/` it rejects `if`/`switch`/`for`/`while`/`?`.
  Under `src/` outside `src/porcelain/` it rejects any `#include` of a
  `porcelain/` header. Comments and strings are ignored.

## Naming

- `<type>_v<N>`: `obj_v3.c`, `obj_v3_decode`, `obj_v3_encode`. N counts this
  library's layouts of that type, oldest first.
- Family infix only where lineages diverge and both continue: `_osrs_`,
  `_rs2_`, `_jag_` (dat1/jagfile), e.g. `loc_rs2_v1.c`.
- Slot members: function pointers named for what the caller asks (`decode`,
  `encode`). Prefix every `static` with the type: the library is one TU.

## The revision table

`src/rscache_rev.h`: `struct RSCache_Rev { name, game, epoch, revision,
quirks; struct RSCache_<Area>Slots sound, gfx, anim, music, model, seq, obj,
npc, loc, misc, cs2; }`, each slots struct declared in
`src/forms/<area>/<area>_slots.h`.

Tables: lc225 lc245_2 lc254 lc289 rs377 osrs1 osrs184 osrs184_kronos
osrs230..osrs239 osrs241 osrs242 osrs243 rs530 rs558 rs634 rs634_void rs643
rs643_void rs727. Each table writes `.obj = RSCACHE_OBJ_SLOTS_OSRS239` etc.;
the macros live in `src/revisions/slots/slots_<area>.h`, and every table
states every slot.
Registry, `include/rscache_revs.h`: `rscache_revs[]`, `rscache_revs_count`,
`RSCache_RevByName`, `RSCache_RevFor(game, epoch, revision)` (stock builds
only), `RSCache_RevForIdentity(game, epoch, revision, quirks)`.

`struct RSCache` carries `const struct RSCache_Rev* rev`, set by
`RSCache_ProfileFromRev` (src/revisions/revisions.h; the one constructor --
there is no per-revision constructor code), `RSCache_ProfileByName`, and
`RSCache_ProfileForIdentity` on an exact match incl. quirks. NULL from `RSCache_ProfileZero` and for
unlisted identities: such a profile names no layout, and a migrated entry
point refuses it (`RSCache_ProfileRev(cache)`, src/rscache_rev.h, asserts
`rev` and that the profile's identity and quirks are the table's, so a quirk
set by hand cannot silently choose a layout). Build a profile with
`RSCache_ProfileByName`, `RSCache_ProfileForIdentity` or
`RSCache_ProfileFromRev`; an identity
in real use with no table gets one (src/revisions/tables/).

## How a public entry point forwards

A public entry point takes the profile and forwards:
`return RSCache_ProfileRev(cache)->obj.decode(buffer, out);`, with one assert
for the slot. There is no fallback for a profile without a table. It lives in
the area's existing `src/datatypes/*.c` or a shim
`src/forms/<area>/<area>_api.c`. Nothing passes a layout between two rscache
functions as a number: the per-type `CodecVersion` lookups and codec pins are
deleted, and the opcode-at-a-time protocol (`DecodeOp`/`Finish`,
src/opcode_codec.h) takes the profile. The `RSCache_Dat2Config{Loc,Npc,Obj}Flags`
words remain only as names of forms for cachepack and the tests, which test
their bits for "does this era have opcode N"; nothing in the library branches
on a bit.

## File ownership (agents run in parallel in one tree)

An area agent edits ONLY:

- `src/forms/<area>/**`: forms, `<area>_slots.h`, `<area>_unity.inc` (add
  `#include "<file>.c"` lines), optional `<area>_api.c`, area-local parts;
- `src/revisions/slots/slots_<area>.h`: replace its `{ 0 }`s;
- the area's existing files in `src/datatypes/` and their tests in `test/`
  (new tests: `test/test_<area>_*.c`);
- model: `src/porcelain/porcelain_model.*`; misc: `porcelain_anim.*`,
  `porcelain_map.*` -- only to follow a decode signature they changed.

Areas: `sound`, `music`, `model`, `seq` (sequences, bas), `obj`, `npc`, `loc`,
`misc` (everything else: sprites, fonts, textures, frames, framemaps, animaya,
skeletal bases, components, maps, spotanim, flo, idk, enum/struct/param/db/
var/inv, healthbar/hitsplat, mapelement, worldmap, soundscape, defaults),
`cs2` (the clientscript command signatures, `cs2_commands_vN`; callers with no
cache name `RSCACHE_CS2_COMMANDS_LATEST`).
`gfx` (textures, procedural textures and material tables, sprite packs, font
metrics) and `anim` (frames, framemaps) are split out of `misc`: their slots
are `struct RSCache_GfxSlots gfx` / `struct RSCache_AnimSlots anim` in
`struct RSCache_Rev`. Animaya, skeletal bases and the dat1 pix/frame readers
have one layout for every revision and no profile-taking API, so they have no
slot (src/revisions/slots/slots_anim.h, slots_gfx.h say why).

Frame-owned, do NOT edit: `src/rscache_rev.*`, `include/rscache_revs.h`,
`include/rscache.h`, `rscache_unity.c`, `src/forms/forms_unity.inc`,
`src/forms/parts/**`, `src/revisions/tables/**`,
`src/revisions/revisions.*`, `src/rsbuffer.*`, `makefile`,
`tools/check_forms.py`. A part another area also needs: keep a local copy in
your directory and report it; it moves to `src/forms/parts/` later.

Forms compile into `rscache_unity.c` BEFORE `src/datatypes/`: a form cannot
call a datatype's `static` helper. Move the helper into the form or an
area-local part (the datatype, later in the TU, can then call it).
Declarations a datatype needs from a form go in a header under
`src/forms/<area>/`, included from `<area>_slots.h`.

## Building and testing

Only into your own object directory (never `build`, `build_base`, ...):

```sh
make -C 3rd/rscache BUILD=build_<area>                       # unity TU, warnings on
make -C 3rd/rscache BUILD=build_<area> build_<area>/test_x   # one test, run it directly
make -C 3rd/rscache check-forms
```

No new warnings in the unity TU. Never mutate source to prove a test fails;
use a scratch `git worktree` (top-level CLAUDE.md). Pre-existing failures:
test_membership, test_pack, test_dat1_encode (1 of 39).

Makefile caveat: every `test/test_*.c` and every tool links the one unity
object, so an area that stops compiling breaks every other agent's build;
keep the tree compiling at every save. Do not run `make tools` in the shared
tree: tool binaries are written next to their sources (`tools/<tool>/<tool>`)
whatever `BUILD` says, and other sessions run them.
