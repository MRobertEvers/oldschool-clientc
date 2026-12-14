#ifndef CP_RECORDS_H
#define CP_RECORDS_H

/*
 * Per-record reuse inside a config type (torirspack's following build;
 * docs/PACK_REVCONFIG.md, "The config records, record by record").
 *
 * A type's unit (cp_incremental.h, CP_TypeRecord) moves when any of its record
 * files moves: an edit to one loc in configs/<world>/thistle.loc used to merge
 * the 89 MB all.loc and the 11 MB server_fields.generated.loc again and encode
 * all 64,000 locs twice (client and server), ~10 s on Linux. Here the type is
 * packed again for the records that moved alone, and every other record's
 * bytes are taken from the previous build.
 *
 * The record index (`<state>.records`, beside the state, written by every
 * build): per type, each of its record files as the build read it (size,
 * mtime, the racy rule's content hash: a CP_Read) with its blocks in file
 * order (name, offset, length, hash of the block's bytes), the keys the
 * export (rank 0) states and states more than once (what cp_merge learns from
 * it), every record name with the digest of its id lookup, the client-key
 * entries each record's lines used, and the names of the type's own records
 * each record's encoding asked for.
 *
 * A following build plans a type (cp_records_type_begin): a file the file
 * system says is as recorded (cp_read_same, under the racy rule) is not read:
 * its blocks are the recorded ones. A file that moved is read whole, and its
 * blocks whose bytes differ, or that came or went, name the records that
 * moved; so do the files that came or went, a record whose id lookup answers
 * otherwise, a record that asked for one of those names, and always
 * `[default]`. Those are "the plan's records". When the export moved, a file
 * kept no index, or what the merge learns from overlays could differ
 * (a key the export does not state repeated at one rank: cp_merge's
 * remember_multi), the type is packed whole, as before.
 *
 * A half (the client's or the server's) packs only the plan's records when the
 * caller found its unit the same but for the type's own record files and name
 * table (cp_records_want): the merge is the plan's blocks alone (the unchanged
 * files' blocks read from their recorded offsets), seeded with what the export
 * teaches; the client-key check and every record check run on exactly the
 * blocks they ran on for those records; the outputs are the previous build's
 * for every other record (the client group's files by id, the gathering's
 * bodies and bands by name) and the new ones for the plan's records. The
 * entries the other records' lines used are replayed into the stale-entry
 * check. The result is the bytes a build from nothing writes: the
 * incremental check holds every record case to that.
 */

#include <stdint.h>

struct CP_Ctx;
struct CP_ConfigFile;
struct CP_MergeSet;
struct CP_Unit;
struct CP_ReadSet;

/** Read the previous build's index (`<previous state>.records`; NULL: none). */
void
cp_records_start(const char* previous_path);

/** Write this build's index to `path` (NULL: discard); a type this build did
 *  not pack carries the previous build's entry. Frees everything. 1, or 0 on
 *  an I/O failure. */
int
cp_records_end(const char* path);

/** cp_records_end, and with `keep` 1 this build's index stays in memory as
 *  the previous index of the next cp_records_start_held (the build service
 *  keeps it between builds instead of writing and reading it back); with
 *  `keep` 2 (this build failed) the previous build's stays. */
int
cp_records_end_keep(
    const char* path,
    int keep);

/** Start on the index the last cp_records_end_keep kept; none kept: as
 *  cp_records_start(NULL). */
void
cp_records_start_held(void);

/** The kept index (cp_records_end_keep) into `path`, between builds (the
 *  service's state at its close). 1, or 0 when none is kept or on an I/O
 *  failure. */
int
cp_records_write_held(const char* path);

/** The block names a record file had in the kept index (the last build's
 *  read of it), hashed order-free as torirspack_submit.c's blocks.tsv: 1, or
 *  0 when the index holds no such file. */
int
cp_records_held_names_hash(
    const char* path,
    uint64_t* out);

/** The caller found `previous` (this half's unit in the previous build) the
 *  same but for the type's own files, names and walk: the half that packs
 *  `type` next may pack the plan's records alone. NULL: it may not. */
void
cp_records_want(
    struct CP_Ctx* ctx,
    int type,
    const struct CP_Unit* previous);

/** Plan `type` for this build (once; the second half finds it made): index
 *  its files, name the records that moved. Called with the type's files, in
 *  the walk's order. Returns 1 when this half packs the plan's records alone
 *  (cp_records_want said it may, and the plan allows it). */
int
cp_records_type_begin(
    struct CP_Ctx* ctx,
    int type,
    const char* const* found,
    int found_count,
    int client_half);

/** 1 when the half that packed `type` last packed the plan's records alone:
 *  its caller takes the other records' outputs from the previous build. */
int
cp_records_was_delta(int type);

/** After a delta half's merges: 1 when they learnt a list key above the
 *  export (cp_merge's remember_multi), which a merge of every record would
 *  have applied to the records after it: the half packs the type whole
 *  again (and the other half does too). */
int
cp_records_unsafe(int type);

/** Load file `i` (`path`, found[i]) of the type: whole, or the plan's blocks
 *  alone when `delta`. Noted as read either way. 1, or 0 with a message. */
int
cp_records_load(
    int type,
    int delta,
    int i,
    const char* path,
    struct CP_ConfigFile* layer);

/** Seed a merge of the plan's blocks with what the export teaches it (the
 *  keys it states, and states more than once). */
void
cp_records_seed(
    int type,
    struct CP_MergeSet* set);

/** 1 when `name` is one of the plan's records. */
int
cp_records_planned(
    int type,
    const char* name);

/** 1 when `id` was, in the previous build, the id of one of the plan's
 *  records (its old output is not taken). */
int
cp_records_planned_id(
    int type,
    int id);

/** After a delta half's pack: replay the client-key entries the other
 *  records' lines used (before the type's record ends). */
void
cp_records_replay_hits(
    struct CP_Ctx* ctx,
    int type);

/** The unit's own pseudo-reads of the previous build that this delta half did
 *  not make again (the other records' lookups, the tables they named), added
 *  to `own`. */
void
cp_records_carry_reads(
    const struct CP_Unit* previous,
    struct CP_ReadSet* own);

/** The record whose encoding runs now (NULL: none): its lookups of its own
 *  type's names are noted against it. */
void
cp_records_current(
    int type,
    const char* name);

/** Hooks: a client-key entry `entry` used by record `name`'s lines; a lookup
 *  of the current type's names (cp_lookup_note); the merge learnt a list key
 *  from a layer above the export. */
void
cp_records_note_hit(
    const char* name,
    const char* entry);

void
cp_records_note_own_lookup(
    int type,
    int id,
    const char* name);

void
cp_records_note_rank_multi(void);

/** Hook: the current record leaves a server field to a default (the
 *  build's defaults count, cp_pack.c defaults_note). */
void
cp_records_note_default(void);

/** A delta server half: the previous build's records that left a field to a
 *  default and were not gathered again, counted into `ctx`. */
void
cp_records_replay_defaults(
    struct CP_Ctx* ctx,
    int type);

/** The type's half was packed: its record list, hits and references are final
 *  (`ctx` answers the ids). */
void
cp_records_type_end(
    struct CP_Ctx* ctx,
    int type);

#endif
