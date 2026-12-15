#ifndef SRC_EDITOR_EDITOR_VARS_H
#define SRC_EDITOR_EDITOR_VARS_H

/**
 * Varps and the varbits laid over them (docs/MAPED_DESIGN.html #vars).
 *
 * A varbit is a bit range [startbit, endbit] of one varp (its `basevar`).
 * Two varbits that share a bit of the same varp write each other's values,
 * which is a bug nothing reports until a quest stage reads back wrong — so
 * the editor draws each varp's 32 bits with every varbit over it, flags the
 * bits two of them share, and refuses a new range that would share one.
 *
 * The facts come from the text, never the cache: the varbit records of every
 * file the open revconfig's varbit.packsources names (editor_records.h: the
 * revision's export and server sections today, its homes and dump once
 * organized), laid over each other field by field in list order (a later
 * statement of a field wins), and the varp names that `basevar=` values spell
 * (the varp member index, `pack/<rev>/varp.names`).
 *
 * A var's name is its kind and its name, with no id (docs/PACK_REVCONFIG.md,
 * "Names, not ids, on disk"): `varp_<name>`, `varbit_<name>`, `varc_<name>`,
 * and a var that is not Jagex's has `torirs` after the kind
 * (`varp_torirs_bankpin_code`). Editor_VarsName coins one of ours and does
 * not prefix a name twice. The id comes only from a table line (`id=name`);
 * a var no line pins (ours, which the build numbers) gets an id of the
 * index's own, EDITOR_VARS_UNPINNED_BASE up in the order it was read, which
 * is good for telling two varps apart and for nothing else.
 */

#include "editor_cmd.h"

#include <stddef.h>
#include <stdint.h>

enum Editor_VarKind
{
    EDITOR_VAR_VARP = 0,
    EDITOR_VAR_VARBIT,
    EDITOR_VAR_VARC,
};

/** Bits in a varp. */
#define EDITOR_VARP_BITS 32

/** Bytes of a var name here, the terminator included. Wider than a
 *  command's name (EDITOR_CMD_NAME_MAX): the tree has varbit names of up to
 *  79 bytes, and an index that dropped them would draw their bits free. */
#define EDITOR_VARS_NAME_MAX 128

/** The first id the index gives a varp no table line pins: the server's
 *  first server-only id, so it can never be read as one of Jagex's. */
#define EDITOR_VARS_UNPINNED_BASE 0x01000000

/**
 * One of our vars' names: `<kind>_torirs_<name>`, kind "varp", "varbit" or
 * "varc". A `name` that already starts with this kind's `<kind>_` is kept
 * whole (it is a full name, Jagex's or ours). Returns 0 for an empty name or
 * a result that does not fit `out_size`.
 */
int
Editor_VarsName(
    enum Editor_VarKind kind,
    const char* name,
    char* out,
    size_t out_size);

/**
 * Read a full name back: its kind and the name after `<kind>_` (with any
 * `torirs_` kept). Returns 0 when `name` is not `(varp|varbit|varc)_<rest>`.
 */
int
Editor_VarsNameParse(
    const char* name,
    enum Editor_VarKind* out_kind,
    char* out_base,
    size_t base_size);

struct Editor_Varbit
{
    char name[EDITOR_VARS_NAME_MAX];
    /** From a member line (`id=name`); -1 when none states it. */
    int id;
    /** The `basevar=` value as written, and the varp it resolves to (-1:
     *  unresolved — no varp of that name). */
    char basevar_name[EDITOR_VARS_NAME_MAX];
    int basevar;
    /** -1 when not stated (or `default`). */
    int startbit;
    int endbit;
};

/** One varp name -> id binding. */
struct Editor_VarpName
{
    char name[EDITOR_VARS_NAME_MAX];
    int id;
};

struct Editor_VarsIndex
{
    /** Owned. Records in first-seen order; an overlay edits in place. */
    struct Editor_Varbit* varbits;
    int varbit_count;
    int varbit_capacity;

    /** Owned: varbit ids by name from member lines (`id=name`). */
    struct Editor_VarpName* varbit_members;
    int varbit_member_count;
    int varbit_member_capacity;

    /** Owned: varp names. */
    struct Editor_VarpName* varps;
    int varp_count;
    int varp_capacity;
    /** Varps no table line pinned so far (EDITOR_VARS_UNPINNED_BASE up). */
    int varp_unpinned;

    /** Owned name -> index slot tables (open addressing, -1 = empty) over
     *  `varbits` and `varps`. */
    int* varbit_slots;
    int varbit_slot_capacity;
    int* varp_slots;
    int varp_slot_capacity;

    /** Owned, built by Editor_VarsIndexFinish: varbit indices with a placed
     *  range, sorted by (basevar, startbit, endbit, index). */
    int* order;
    int order_count;
    int finished;
};

/** The bits of one varp. */
struct Editor_VarpBits
{
    int varp;
    /** Bit n set: some varbit covers bit n. */
    uint32_t used;
    /** Bit n set: two or more varbits cover bit n. */
    uint32_t overlapped;
    /** Indices into `varbits` of every varbit placed on this varp, by
     *  startbit; `varbit_count` may exceed the array (then it is cut). */
    int varbits[64];
    int varbit_count;
};

void
Editor_VarsIndexInit(struct Editor_VarsIndex* index);

/** Frees and zeroes. NULL-tolerant. */
void
Editor_VarsIndexFree(struct Editor_VarsIndex* index);

/**
 * Feed varp names: `[varp<id>_<name>]` headers (all.varp, an overlay) and
 * `<id>=<name>` member lines (all.varp.compack; pack/<rev>/varp.names, numbered). The first
 * binding of a name wins.
 */
void
Editor_VarsAddVarps(
    struct Editor_VarsIndex* index,
    const char* text,
    size_t length);

/**
 * Feed varbit text: `<id>=<name>` member lines (all.varbit.compack) and
 * `[name]` blocks with basevar / startbit / endbit (all.varbit, then each
 * overlay). A block naming a varbit already read edits that record: each
 * field it states replaces the one before.
 */
void
Editor_VarsAddVarbits(
    struct Editor_VarsIndex* index,
    const char* text,
    size_t length);

/**
 * Feed the tree: the world's id tables of varp and varbit
 * (pack/<world>/<ns>.pack, Editor_AllocTableWorld; the ids every reader
 * gives them), then every file varbit.packsources names, in its order. Read-only; finishes the index.
 * Returns 0 when no listed varbit file can be read.
 */
int
Editor_VarsIndexLoad(
    struct Editor_VarsIndex* index,
    const char* content_dir);

/** Resolve every basevar and sort. Feeding more text unfinishes. */
void
Editor_VarsIndexFinish(struct Editor_VarsIndex* index);

/** The varp named `name` (also as its prefixed spelling), or -1. */
int
Editor_VarsVarpId(
    const struct Editor_VarsIndex* index,
    const char* name);

/** The varbit record named `name`, or -1 (its index in `varbits`). */
int
Editor_VarsVarbitFind(
    const struct Editor_VarsIndex* index,
    const char* name);

/** Lay every varbit over `varp`'s 32 bits. Needs a finished index. Returns
 *  the number of varbits placed on it. */
int
Editor_VarsBitMap(
    const struct Editor_VarsIndex* index,
    int varp,
    struct Editor_VarpBits* out);

/**
 * May [startbit, endbit] of `varp` hold a new varbit? 1 = free; 0 = a varbit
 * already covers a bit of it (the first such, by startbit, into
 * `*out_conflict` as an index into `varbits`); -1 = not a range (start > end,
 * or outside 0..31). The varbit at index `ignore` (-1: none) is left out, so
 * a varbit's own range can be moved.
 */
int
Editor_VarsRangeFree(
    const struct Editor_VarsIndex* index,
    int varp,
    int startbit,
    int endbit,
    int ignore,
    int* out_conflict);

/** The lowest start of `width` free bits of `varp`, or -1. */
int
Editor_VarsFindFree(
    const struct Editor_VarsIndex* index,
    int varp,
    int width);

/**
 * Every pair of varbits on one varp sharing a bit. Calls `each` (may be NULL)
 * per pair with the two varbit indices; returns the number of pairs.
 */
int
Editor_VarsOverlaps(
    const struct Editor_VarsIndex* index,
    void (*each)(void* user_data, int first, int second),
    void* user_data);

/**
 * The fields of a new varbit `name` on `varp` bits [startbit, endbit] as
 * CFG_FIELD adds for the CFG document "varbit:<name>": basevar (the varp's
 * spelling), startbit, endbit. The record's CFG_BLOCK add and its id come
 * from editor_alloc (EDITOR_ALLOC_MEMBER_INDEX). Refuses — returns 0, emits
 * nothing — an unknown varp, a range that is not one, or one a varbit
 * already covers. Returns the number of commands (3), or 0.
 */
int
Editor_VarsEmitVarbit(
    const struct Editor_VarsIndex* index,
    const char* name,
    int varp,
    int startbit,
    int endbit,
    struct Editor_Cmd* out,
    int max);

#endif
