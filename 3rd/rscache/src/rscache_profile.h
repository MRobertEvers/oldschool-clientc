#ifndef RSCACHE_PROFILE_H
#define RSCACHE_PROFILE_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Cache identity — what a decoder or encoder needs to know about the cache it is
 * working on, in one value that callers pass down instead of a bare int.
 *
 * ## Why this exists
 *
 * Field layouts change between game revisions. Era information used to reach
 * decoders as an `int revision` lifted from the JS5 reference-table version of
 * whichever archive a record came from: a per-archive counter whose units
 * changed (small integers in old caches, unix timestamps in modern OSRS), so it
 * cannot answer "what layout is this". The game revision can, and callers know
 * it: it is in the boot manifest. This struct carries it.
 *
 * ## The four identity fields
 *
 * Every field is load-bearing. They are stated by whoever opens the cache
 * (manifest, CLI, or a named revision profile) and never detected from disk:
 *
 *   game      — which revision lineage `revision` is numbered in
 *               (oldschool | rs2)
 *   epoch     — on-disk container (dat1 jagfile | dat2 js5)
 *   revision  — game revision in `game`'s lineage (230, 254, 643, ...)
 *   quirks    — client-build differences no revision comparison can imply
 *
 * The three lineages are `(game, epoch)` pairs:
 *
 *   (rs2, dat1)       — 2004-era jagfile (~200–254)
 *   (rs2, dat2)       — RS2/main continuous line (377 onward; 643 here)
 *   (oldschool, dat2) — restarted at 1 in 2013 (184–243 in this corpus)
 *
 * `revision=643` is only meaningful next to `game=rs2`; comparing revisions
 * across lineages was the D16/D20 trap (EXCEPTIONS.md).
 *
 * ## How a datatype learns its layout
 *
 * Not from these fields. Every layout a revision uses is named by its revision
 * table (`rev`, src/rscache_rev.h): a public entry point asks
 * `RSCache_ProfileRev(cache)->obj.decode` (or its area's slot) and calls that
 * canonical form (src/forms/). Nothing in the library compares `revision`
 * against a threshold, and no decoder or encoder tests `game`, `epoch` or a
 * quirk (tools/check_forms.py enforces both). A revision whose layout differs
 * gets a different form in its table; see README.md "Revisions, tables and
 * forms".
 */

enum RSCache_Game
{
    /** Identity not stated. A memset-zeroed profile is honestly unidentified. */
    RSCACHE_GAME_UNSET = 0,
    RSCACHE_GAME_OLDSCHOOL = 1,
    RSCACHE_GAME_RS2 = 2,
};

/**
 * On-disk container family.
 *
 * Stated, never detected: a dat1 cache and a dat2 cache are different files,
 * but which lineage's field layouts they carry is not visible from the
 * container alone (OSRS and RS2 both use dat2).
 */
enum RSCache_Epoch
{
    RSCACHE_EPOCH_UNSET = 0,
    /** Jagfile era: main_file_cache.dat + .idx1..5, versionlist. */
    RSCACHE_EPOCH_DAT1 = 1,
    /** JS5: main_file_cache.dat2 + .idx0..N, reference table 255. */
    RSCACHE_EPOCH_DAT2 = 2,
};

/** A record type, for addressing it (RSCache_RecordAddressFor) and for
 *  callers that dispatch by type (opcode_codec.h, tools/cachepack). */
enum RSCache_Type
{
    RSCACHE_TYPE_OBJ = 0,
    RSCACHE_TYPE_NPC,
    RSCACHE_TYPE_LOC,
    RSCACHE_TYPE_SEQUENCE,
    RSCACHE_TYPE_SPOTANIM,
    RSCACHE_TYPE_IDK,
    RSCACHE_TYPE_UNDERLAY,
    RSCACHE_TYPE_OVERLAY,
    RSCACHE_TYPE_ENUM,
    RSCACHE_TYPE_STRUCT,
    RSCACHE_TYPE_PARAM,
    RSCACHE_TYPE_MAPELEMENT,
    RSCACHE_TYPE_DBROW,
    RSCACHE_TYPE_DBTABLE,
    RSCACHE_TYPE_VARBIT,
    RSCACHE_TYPE_VARPLAYER,
    RSCACHE_TYPE_VARCLIENT,
    RSCACHE_TYPE_VARCLIENT_STRING,
    RSCACHE_TYPE_INV,
    RSCACHE_TYPE_HITSPLAT,
    RSCACHE_TYPE_HEALTHBAR,
    RSCACHE_TYPE_COMPONENT,
};

/** Quirks that are client-build specific rather than revision ordered, so no
 *  revision comparison can imply them. */
#define RSCACHE_QUIRK_NONE 0u
/** Kronos client: loc opcodes 78/79 omit the ambient_sound_retain byte that
 *  stock clients of the same revision write. */
#define RSCACHE_QUIRK_KRONOS 0x1u
/** Void RS 634: map locs were pre-decrypted (RemoveXteas); no xteas.json. */
#define RSCACHE_QUIRK_VOID_RS634_NO_XTEAS 0x2u

/** No game revision known. Such a profile names no revision table and cannot
 *  decode. No shipped manifest reaches this: identity is stated in full. */
#define RSCACHE_REVISION_UNKNOWN 0

/* src/rscache_rev.h — a revision's canonical-form table. */
struct RSCache_Rev;

struct RSCache
{
    /** enum RSCache_Game — which lineage `revision` is numbered in. */
    int game;
    /** enum RSCache_Epoch — on-disk container (dat1 | dat2). */
    int epoch;
    /** Game revision in `game`'s lineage (230, 254, 643, ...), or
     *  RSCACHE_REVISION_UNKNOWN. Authoritative when set: it comes from the
     *  boot manifest, not from guessing at a counter. */
    int revision;
    /** RSCACHE_QUIRK_* bitmask. */
    uint32_t quirks;
    /** The revision table (include/rscache_revs.h) this profile was made for:
     *  set by every revision profile function, RSCache_ProfileByName and, on an
     *  exact (game, epoch, revision, quirks) match, RSCache_ProfileForIdentity.
     *  NULL from RSCache_ProfileZero and for identities no table lists: such
     *  a profile cannot decode yet, and the migrated entry points (obj, npc,
     *  loc, model, ...) assert it through RSCache_ProfileRev, which also
     *  asserts that the identity fields and quirks still match the table.
     *  Forms never see it. */
    const struct RSCache_Rev* rev;
};

/** A profile with nothing known: every identity field UNSET, no quirks, no
 *  revision table. An unset profile is honestly unidentified and cannot
 *  decode; RSCache_ProfileFromRev builds a real one from its table. */
struct RSCache
RSCache_ProfileZero(void);

/* ---- wide ids (docs/PACK_REVCONFIG.md, "Wide ids on the client") -------- */

/*
 * A wide type's ids are four bytes wherever a record of the type references
 * another of the same type, in place of the revision's narrower field. Off --
 * the default on every Jagex revision -- a revision's formats are Jagex's
 * byte for byte. The set is a pack revconfig's `[ids] wide`, recorded in the
 * caches' stamp. A set is a revision: osrs243's derived revision
 * osrs243_<set> (loc 1, npc 2, obj 4, seq 8, varp 16, varbit 32), a table naming the wide forms
 * (src/revisions/tables/osrs243_wide.c), picked by name like any other
 * (RSCache_ProfileByName) or from its base (RSCache_RevDerived). The forms
 * themselves never see the set.
 *
 *   loc  loc_osrs_wide_v3: the multiloc's loc ids (97/98)
 *   npc  npc_osrs_wide_v3: the multinpc's npc ids (106/118)
 *   varp, varbit  *_osrs_wide_v3: the multiloc's and multinpc's varp and
 *          varbit, the conditional ops' (loc 101/102, npc 252/253, obj
 *          201/202); varbit_osrs_wide_v1: a varbit's basevar
 *   obj  obj_osrs_wide_v3: cert, bought and placeholder links, count variants
 *   param  *_osrs_param_v1 / *_osrs_wide_param_v1: opcode 249's key, 4 bytes
 *          (rsbuffer.h, enum RSCache_ParamKey); the width is the form's
 *
 * Map loc files need no wide form: their loc ids are extended-smart deltas,
 * unbounded on every revision.
 */
#define RSCACHE_WIDE_LOC 1u
#define RSCACHE_WIDE_NPC 2u
#define RSCACHE_WIDE_OBJ 4u
/** Seq (animation) ids: loc 24/106, npc 13-17/114-117, obj 161, spotanim 2
 *  (*_osrs_wide_v3, spotanim_osrs_wide_v1); on the wire LOC_ANIM, IF_SETANIM,
 *  the info streams' sequence blocks and the appearance block's anims. */
#define RSCACHE_WIDE_SEQ 8u
/** Varp and varbit ids, each its own type: in the records above (the
 *  multiloc and multinpc, the conditional ops, a varbit's basevar) and on
 *  the wire VARP_SMALL, VARP_LARGE and VARP_LONG. They join together: the
 *  record fields that carry one carry the other beside it. */
#define RSCACHE_WIDE_VARP 16u
#define RSCACHE_WIDE_VARBIT 32u
/** 4-byte param keys (opcode 249) in every type that carries params
 *  (obj/npc/loc_osrs_param_v1, *_wide_param_v1). Not in `all`: what the
 *  server's bodies take for every record, and a client only by naming it.
 *  Tables exist for `param` and `loc npc obj param` (RSCache_RevDerived). */
#define RSCACHE_WIDE_PARAM 128u
/** Every id type with a wide form; what `all` means. */
#define RSCACHE_WIDE_ALL                                                                           \
    (RSCACHE_WIDE_LOC | RSCACHE_WIDE_NPC | RSCACHE_WIDE_OBJ | RSCACHE_WIDE_SEQ | RSCACHE_WIDE_VARP | \
     RSCACHE_WIDE_VARBIT)

/** The bit of a type name ("loc", "npc", "obj"), or 0 for a type with no
 *  wide form (yet). `length` bytes of `name`. */
uint32_t
RSCache_WideTypeBit(
    const char* name,
    size_t length);

/**
 * Parse a whitespace-separated wide set (`loc npc`, `all`, `none` -- alone --
 * or empty for none) into `*out_mask`. One spelling per set: the types in RSCACHE_WIDE_*
 * bit order, none twice (`npc loc` and `loc loc` are refused, the out-of-order
 * or repeated word in `bad`). Returns true, or false with the first unknown word
 * in `bad` (NUL-terminated, at most `bad_size` bytes) and *out_mask
 * untouched.
 */
bool
RSCache_WideParse(
    const char* text,
    uint32_t* out_mask,
    char* bad,
    size_t bad_size);

/** The set as text, types in bit order, space-separated ("" for none).
 *  Returns snprintf's length. */
int
RSCache_WideName(
    uint32_t mask,
    char* out,
    size_t out_size);

struct RSCache_Rev;

/**
 * The revision derived from `rev` for the wide set `mask`: `rev`'s base for 0,
 * osrs243_<mask> for osrs243; NULL when the revision has no wide form for a
 * type in the mask (today only osrs243 has them) or the mask names an unknown
 * bit. A derived revision's own base is osrs243.
 */
const struct RSCache_Rev*
RSCache_RevDerived(
    const struct RSCache_Rev* rev,
    uint32_t mask);

/**
 * RSCache_RevDerived for a set a CLIENT can take: one RSProt has a table for
 * (3rd/rsprot/spec/tables/osrs243_<set>.ini), so a client codec and a server
 * wire exist. NULL for a set only the server's bodies use (`param`) or no
 * table names. What a pack revconfig's `[ids] wide` is held to.
 */
const struct RSCache_Rev*
RSCache_RevDerivedClient(
    const struct RSCache_Rev* rev,
    uint32_t mask);

/**
 * Point `cache` at the revision derived from its own for `mask`
 * (RSCache_RevDerived; 0: the base table). Returns false, leaving `cache` as it was, when the revision
 * has no wide form for a type in the mask (today only osrs243 has them) or
 * the mask names an unknown bit. The table is static: the profile stays a
 * plain value, safe on any thread.
 */
bool
RSCache_ProfileWiden(
    struct RSCache* cache,
    uint32_t mask);

/** The wide set `cache` decodes with (0 for every Jagex table). */
uint32_t
RSCache_ProfileWide(const struct RSCache* cache);

/*
 * A profile crossing into another module: a web worker is its own
 * WebAssembly instance, with the same revision tables at OTHER addresses, so
 * the `rev` pointer a profile carries means nothing there -- read as one, it
 * is a garbage table and its forms' function pointers garbage indexes
 * ("function signature mismatch", 2026-12-13). On the wire a profile names
 * its table by position instead: ToWire before the bytes leave (in the copy
 * that is sent), FromWire where they are read (also in the same process,
 * whose threads read the same bytes). NULL stays NULL.
 */
void
RSCache_ProfileToWire(struct RSCache* cache);

void
RSCache_ProfileFromWire(struct RSCache* cache);

/** True when game and epoch are both stated (revision may still be unknown). */
static inline bool
RSCache_ProfileIsIdentified(const struct RSCache* cache)
{
    return cache && cache->game != RSCACHE_GAME_UNSET && cache->epoch != RSCACHE_EPOCH_UNSET;
}

/**
 * Where a record type lives, and how a record id splits into an archive and a file.
 *
 * OSRS keeps most types as one config group holding every record as a file, so the id *is*
 * the file id. RS2 dat2 promotes several types to their own table and shards them into
 * groups, so an id has to be split — and the shard width is per type, not uniform:
 *
 *   loc  table 16, 256 files per group -> archive = id >> 8, file = id & 0xFF
 *   npc  table 18, 128 files per group -> archive = id >> 7, file = id & 0x7F
 *   obj  table 19, 256 files per group -> archive = id >> 8, file = id & 0xFF
 *
 * Measured against cache.rs643 and matching void's DefinitionDecoder subclasses.
 * A single hardcoded `>> 8` would silently mis-address every npc.
 *
 * `group_shift == 0` means "not sharded": the config-group layout, where `group` is the
 * config kind and the id indexes files directly.
 */
struct RSCache_RecordAddress
{
    /** enum RSCache_Dat2Table — the table the records live in, by role. Logical, not an
     *  on-disk id: the id differs between branches (locs are table 16 in RS2 and have no
     *  table at all in OldSchool), so it is settled by whoever holds the open cache, via
     *  RSCache_Dat2DiskTableId. */
    int table;
    /** Config-kind / group id when not sharded; ignored when `group_shift` is non-zero. */
    int group;
    /** Bits to shift an id right to get its group. 0 = not sharded. */
    int group_shift;
    /** Mask for the file index within a group. */
    int file_mask;
};

/**
 * How to address `type` in this cache. Falls back to the OSRS config-group layout for any
 * type or era without a sharded mapping, which is what every existing caller already does.
 */
struct RSCache_RecordAddress
RSCache_RecordAddressFor(
    const struct RSCache* cache,
    enum RSCache_Type type);

static inline bool
RSCache_IsDat1(const struct RSCache* cache)
{
    return cache && cache->epoch == RSCACHE_EPOCH_DAT1;
}

static inline bool
RSCache_IsOsrs(const struct RSCache* cache)
{
    return cache && cache->game == RSCACHE_GAME_OLDSCHOOL;
}

/** RS2 on the dat2 container — the layout family formerly called "epoch 643".
 *  The `epoch == DAT2` conjunct is load-bearing: dat1 profiles are also
 *  `game == RS2` and must not take the dat2 RS2 codecs. */
static inline bool
RSCache_IsRs2Dat2(const struct RSCache* cache)
{
    return cache && cache->game == RSCACHE_GAME_RS2 && cache->epoch == RSCACHE_EPOCH_DAT2;
}

static inline bool
RSCache_HasQuirk(
    const struct RSCache* cache,
    uint32_t quirk)
{
    return cache && (cache->quirks & quirk) != 0u;
}

/* --- identity name parsing (shared by manifest, CLI, boot log, harnesses) --- */

/** "oldschool" | "rs2" → enum, or RSCACHE_GAME_UNSET on unknown. */
int
RSCache_GameFromName(const char* name);

/** enum → "oldschool" | "rs2" | "unset". */
const char*
RSCache_GameName(int game);

/** "dat1" | "dat2" → enum, or RSCACHE_EPOCH_UNSET on unknown. */
int
RSCache_EpochFromName(const char* name);

/** enum → "dat1" | "dat2" | "unset". */
const char*
RSCache_EpochName(int epoch);

/** "none" | "kronos" | "void_rs634_no_xteas" (comma-separated) → quirks bitmask.
 *  Returns false on unknown token. */
bool
RSCache_QuirksFromList(
    const char* list,
    uint32_t* out_quirks);

/** quirks bitmask → "none" | "kronos" | "void_rs634_no_xteas" (or comma-joined).
 *  Writes into `buf`. */
void
RSCache_QuirksName(
    uint32_t quirks,
    char* buf,
    int buf_size);

#endif
