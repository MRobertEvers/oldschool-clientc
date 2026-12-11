# forms/parts: the opcode-stream driver

`opstream.h/.c` is the one decode/encode loop for every config record that is a
stream of `<code:u8> <payload>` pairs ended by a zero code (seq, bas, obj, npc,
loc, ...). A config area migrates by writing **forms** (row tables) and
**parts** (handlers) and forwarding its public API to the driver. The seq area
(`src/forms/seq/`) is the worked example; copy its shape.

## The driver

```c
struct RSCache_OpRow  { uint8_t code; int16_t field;
                        bool (*get)(void* record, struct RSCache_Buffer*, struct RSCache_OpState*);
                        void (*put)(const void* record, struct RSCache_Buffer*, const struct RSCache_OpRow*); };
struct RSCache_OpForm { name; rows; row_count; index /*[256], row+1*/;
                        record_size; presence_offset /*or RSCACHE_OP_NO_PRESENCE*/;
                        record_init; unknown; finish; encode_check; };
struct RSCache_OpState { form; row; code; prev_code /*-1 first*/; code_offset; end;
                         intptr_t scratch[RSCACHE_OP_SCRATCH_WORDS]; };

enum RSCache_OpEnd RSCache_OpStreamDecode(form, record, buffer);        /* whole record */
bool               RSCache_OpStreamDecodeOp(form, record, code, buffer, state); /* one opcode */
uint32_t           RSCache_OpStreamEncode(form, record, buffer);        /* bytes written */
const struct RSCache_OpRow* RSCache_OpFormRow(form, code);
bool               RSCache_OpFormVerify(form);                          /* tests */
```

Decode: `record_init`, then while bytes remain: read code; 0 ends
(`END_TERMINATOR`); `index[code]` == 0 asks `unknown` (NULL or false ends with
`END_UNKNOWN`, cursor just past the code; true carries on as if the code had no
payload); otherwise `get` (false ends `END_REJECTED`), then the row's presence
bit is set and `prev_code = code`. Running out of bytes ends `END_EXHAUSTED`.
`finish` always runs, with `state->end` saying why the loop stopped.

Encode: `encode_check` (false -> write nothing, return 0), then every row's
`put` **in table order** -- gated on its presence bit when `field` is not
`RSCACHE_OP_NO_FIELD`, offered unconditionally otherwise -- then the zero code.

## Declaring a form

```c
#define SEQ_OSRS_V1_ROWS(F, ROW, PUT)                                        \
    ROW(F, 1,  RSCACHE_SEQ_FIELD_FRAMES,  seq_frames_get,  seq_frames_put)   \
    ROW(F, 14, RSCACHE_SEQ_FIELD_MAYA_ID, seq_maya_id_get, seq_maya_id_put)  \
    ROW(F, 13, RSCACHE_SEQ_FIELD_FRAME_SOUNDS, seq_sounds_positional_v1_get, \
                                              seq_sounds_positional_v1_put) \
    ROW(F, 15, RSCACHE_SEQ_FIELD_FRAME_SOUNDS, seq_sounds_framed_v1_get, NULL)
RSCACHE_OP_FORM_TABLES(seq_osrs_v1, SEQ_OSRS_V1_ROWS)
const struct RSCache_OpForm seq_osrs_v1 = { .name = "seq_osrs_v1",
    RSCACHE_OP_FORM_ROWS(seq_osrs_v1), .record_size = ..., .presence_offset = ...,
    .record_init = ..., .unknown = ..., .finish = ... };
```

- The row list is written once and expanded into an enum, the rows array and
  the `[256]` by-code index: **all static const data**. No init call, nothing
  built at run time, safe on worker threads.
- Two `ROW`s with one code are a compile error (duplicate enumerator).
- `code` must be a plain integer literal.
- `PUT(F, code, field, put)` is an encode-only row (not indexed), for an
  encoder that writes one opcode at two positions depending on the record.
- `RSCache_OpFormVerify` must pass for every form (test it).
- **Every form spells out its full table.** No inheritance, no "v2 = v1 +
  rows": an edit for one revision can never move another's bytes.

## Encode order (the rule)

Table order is byte order, and it must equal what today's encoder writes for
that layout -- which is usually not numeric order (`seq_osrs_v1` writes 14
before 13). Settle each case with one of these, in this order of preference:

1. **One row, one put.** The put writes `row->code` and its payload.
2. **Value decides, field absent.** A record without presence bits (dat1), or
   an opcode whose emission depends on values: `field = RSCACHE_OP_NO_FIELD`,
   and the put tests the value and writes nothing when it does not apply
   (`SEQ_JAG_SCALAR` in `seq_jag_v1.c`).
3. **One field, several codes.** Several decodable codes state one presence
   field (13 positional / 15 framed frame sounds). Give each its `ROW`; the
   one today's encoder writes carries the put, the others `put = NULL`
   (decode-only). If the encoder chooses between them by value (u16 vs i32
   list, etc.), give each row a put that tests the value: exactly one writes.
4. **Repeated or interleaved opcode.** A list the stream states one entry per
   opcode, or a group today's encoder emits interleaved: one put writes the
   whole group (its own code repeatedly, or other rows' codes); those other
   rows are decode-only.
5. **Same code at two positions.** `PUT` rows at both positions; each tests
   whether this record wants it here.

Never "fix" the order to numeric while migrating: a byte change is a
regression the differential test must catch.

## Hooks (per form, never switched on flags or versions)

- `record_init(record)`: defaults before the first opcode (seq: frame step -1,
  priority 5, ...). NULL leaves the record as the caller passed it.
- `unknown(record, buffer, state)`: today's per-type unknown-opcode policy.
  seq OSRS: log `Unrecognized opcode %d` and skip as payload-free (true);
  seq RS2: stop silently (NULL); dat1 seq: log and stop; bas: log and stop.
  Reproduce the old printf text exactly; tests compare logs.
- `finish(record, buffer, state)`: `_consumed`, derived fields, defaults that
  depend on what was or was not stated (npc footprint etc.).
- `encode_check(record)`: refuse a record the layout cannot carry.
- Cross-opcode state (npc `prev_opcode`): `state->prev_code`; accumulators in
  `state->scratch`. Never statics.
- Capacity: `Encode` asserts through the buffer on overflow, so a public entry
  point that promises "0 if it does not fit" checks its `EncodeBound` first
  (`RSCache_Dat1ConfigSeqEncode`).

## File layout and naming

```
src/forms/<area>/<area>_parts.c       static handlers shared by the area's forms
src/forms/<area>/<type>_<family>_vN.c one form per file: its row list + struct
src/forms/<area>/<area>_forms.h       extern const struct RSCache_OpForm ...;
src/forms/<area>/<area>_slots.h       struct RSCache_<Area>Slots { const RSCache_OpForm* ... }
src/forms/<area>/<area>_unity.inc     parts first, then forms
src/revisions/slots/slots_<area>.h    one initializer per revision, every member stated
```

- Families: `jag` (dat1), `osrs`, `rs2`; versions count up per family.
- Handlers: `<type>_<meaning>_get` / `<type>_<meaning>_put`; hooks
  `<type>_<family>_init`, `<type>_unknown_<policy>`, `<type>_finish_<what>`.
- Strings: dat1 is newline-terminated, dat2 NUL-terminated -- separate
  handlers `..._nl_get` / `..._nul_get`, never a runtime parameter.
- Handlers are `static`; the unity build includes forms before datatypes, so
  a datatype file may call a form-area static (`seq_set_defaults`,
  `seq_jag_walkmerge_count`).
- Contract violations and allocation failures assert, one per condition
  (top-level CLAUDE.md). `make -C 3rd/rscache check-forms` must print `total 0`.

## Public API forwarding

Public functions keep their signatures. They resolve the form, then call the
driver:

```c
static const struct RSCache_OpForm*
loc_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->loc.loc;
    assert(form);
    return form;
}
```

- A profile without a revision table is a contract violation:
  `RSCache_ProfileRev` asserts `cache->rev` (and that the profile's identity
  is the table's), and the area asserts its slot. Do not add a fallback that
  derives a layout from game / epoch / revision / pins for a NULL `rev` (the
  "legacy-profile bridge" of the migration, now removed from every area): an
  identity in use without a table gets a table instead.
- No layout travels as a number. The old codec ids (`RSCACHE_CODEC_...`),
  the `...CodecVersion(cache)` / `...EncodeCodec(def, codec, ...)` lookups and
  the profile's codec pins are deleted, and check-forms keeps them out of
  `src/`; a caller that needs to know the layout asks the table for the form
  (`RSCache_ProfileRev(p)-><area>.<slot>`) and compares pointers, or reads a
  fact the form states. A number stays only where a file on disk stores it
  (the model format stamp, `RSCACHE_MODEL_FORMAT_*`).
- No `codec_version ==` or `flags & ..._REVnnn` test remains in a decode or
  encode body.
- Slots reproduce, for every entry of `rscache_revs[]`, the form the old
  `CodecVersion` (including profile pins) gave: state that answer even for a
  record the revision does not carry. The oracle tests pin this.

## The differential oracle

The reference is the pre-change code, verbatim:

1. `test/<area>_oracle/regen.sh [base]` writes `<file>_old.inc` from
   `git show <base>:3rd/rscache/src/datatypes/<file>.c` with quoted
   `#include` lines stripped. The generated copies are committed, so a clean
   checkout builds the test with plain `make`.
2. `test/test_<area>_forms.c` includes the real headers, then `#define`s every
   public symbol of the oracle to `Old_*`, declares the `Old_*` prototypes,
   re-declares any struct the migration removed from a header, and includes
   the `.inc` files.
3. Per form: thousands of seeded random records (every presence combination,
   all-absent, all-present, boundaries, empty/long lists) -> old encode ==
   new encode bytes; each encoding decoded by EVERY form old and new, records
   compared field by field (presence, defaults, derived, `_consumed`); random,
   truncated and corrupted inputs likewise. Log lines are captured per side
   (`dup2` stdout into a tmpfile) and compared.
4. Slots: every revision's slot == the form the oracle's CodecVersion picks
   for that profile. The oracle keeps the profile struct it was written
   against (`struct RSCacheOracle`, with the codec pins and group revisions
   the library deleted): `test/oracle_enter.h` / `oracle_leave.h` wrap the
   `.inc` includes, `ORACLE_OF(p)` converts a real profile, and
   `test/oracle_pins.h` feeds back the pins the deleted per-revision
   constructors set. Hand-built profiles drive only the oracle.
5. Sanitizers in their own BUILD dir with full CFLAGS (a command-line CFLAGS
   replaces the makefile's); the command is in `test/test_seq_forms.c`'s
   header. Old-code UB/leaks reproduce identically on both sides: report them,
   do not fix them inside the migration.

`test/test_opstream.c` tests the driver itself with a toy form.
