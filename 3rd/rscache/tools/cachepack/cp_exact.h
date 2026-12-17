#ifndef CP_EXACT_H
#define CP_EXACT_H

/*
 * pack(unpack(cache)) == cache.
 *
 * Everything a dat2 cache holds that is not a payload: each reference table
 * (protocol, version, flags, and per group its version, name hash and file
 * name hashes) and each group's container (its compression type). None of it
 * can be derived from the tree's payloads -- Jagex's choice of compression is
 * not "the smallest", and a version is a history -- so `unpack` states it, one
 * file per cache index beside that index's pack file:
 *
 *     pack/<index>_<name>.groups
 *
 * and `pack` re-states every group of the cache it built from it, after every
 * writer has run: each group's payload is compressed again the way Jagex
 * compresses (src/container_exact.h) with the type, version and XTEA key the
 * tree states, and each reference table is rebuilt from the file and the
 * containers. What is derived is derived (CRC, sizes, whirlpool, the group and
 * file id lists); what is stated is never guessed.
 *
 * A group the tree adds (a new model id) has no line: it keeps what its writer
 * wrote and is counted. A stated group the packed cache lacks is an error.
 *
 * The map loc keys are the revision's too, `<statedir>/5_maps.xteas.json` (or a
 * pack revconfig's `[sources] keys`): unpack decrypts with them, pack encrypts
 * with them and writes the same file beside the cache it packed as
 * `xteas.json`, which is where the server and client look for a world's keys.
 */

#include "cachepack.h"

/** mkdir -p of the revision's statement folder (cp_state_path). 1 on success. */
int
cp_state_dir_make(const struct CP_Ctx* ctx);

/** unpack: write <statedir>/<stem>.groups for every table of the source cache. */
int
cp_exact_export(struct CP_Ctx* ctx);

/** unpack: load `<cache>/xteas.json` (when the cache has one) so encrypted
 *  map groups decode, and copy it to `<src>/pack/5_maps.xteas.json`. pack: load
 *  the revision's key file. 1 on success (a cache with no key file included;
 *  a key file a revconfig names and that is missing is a failure). */
int
cp_exact_keys_unpack(struct CP_Ctx* ctx);
int
cp_exact_keys_pack(struct CP_Ctx* ctx);

/** The crc32 of each group's STORED bytes (its container as the dat2 holds
 *  it) of index `table` in the cache at `dir`: groups 0..n-1, `present[g]` 0
 *  where the index has no entry. n (at most `capacity`), or -1 when the cache
 *  does not open. The labelled revision's checksum check (client.crcs). */
int
cp_exact_stored_crcs(
    const char* dir,
    int table,
    uint32_t* crcs,
    uint8_t* present,
    int capacity);

/** Does the tree state its tables (any pack/<rev>/<stem>.groups)? */
int
cp_exact_tree_states(const struct CP_Ctx* ctx);

/**
 * pack: re-state every group and reference table of `out_dir` from the tree's
 * .groups files, rewriting the cache compactly (main_file_cache.* are replaced).
 * Returns 0 on a stated group the cache does not hold or on an I/O failure.
 */
int
cp_exact_finish(
    struct CP_Ctx* ctx,
    const char* out_dir);

/**
 * The previous build's container of (table, id) when its memo
 * (CP_Ctx.exact_memo_in) states the group and the bytes in its cache
 * (CP_Ctx.exact_previous) are the ones it recorded; malloc'd, or NULL.
 */
uint8_t*
cp_exact_previous_container(
    struct CP_Ctx* ctx,
    int table,
    int id,
    uint32_t* out_size);

/** The build that held a memo is over: `ok`, its memo is the next build's
 *  previous one; failed (even after its finish wrote), the memo held before
 *  it is restored. */
void
cp_exact_memo_settle(int ok);

/** The build service's memo kept in memory between builds (`on`): a finish's
 *  memo is held instead of written to CP_Ctx.exact_memo_out (written as well
 *  when `files`), and the next build's previous memo is the held one, whatever
 *  CP_Ctx.exact_memo_in names. Off frees it. */
void
cp_exact_memo_hold(
    int on,
    int files);

/** The held memo into `path` as the memo of generation `generation` (the
 *  service's state at its close). 1, or 0 when none is held or on failure. */
int
cp_exact_memo_write_held(
    const char* path,
    uint32_t generation);

/** 1 when the statements state group `id` of `table` (the finish re-states
 *  it whatever container it was packed in). Loaded once per table and kept
 *  until cp_exact_stated_drop. */
int
cp_exact_group_stated(
    struct CP_Ctx* ctx,
    int table,
    int id);

void
cp_exact_stated_drop(void);

/** A container's payload, decompressed (no key); malloc'd, or NULL when it is
 *  not a container. */
uint8_t*
cp_exact_container_payload(
    const uint8_t* container,
    uint32_t size,
    uint32_t* out_size);

/** (table, id) is stored as the previous build's container: the finish takes
 *  it as re-stated when its statement is the one it was made under. */
void
cp_exact_passthrough(
    int table,
    int id);

/**
 * `cachepack exact`: compare two caches group by group and table by table.
 * Prints per index identical/differing/missing/extra, every reference table,
 * the master CRCs; returns the number of differences (0 = exact).
 */
long
cp_exact_compare(
    const char* expected_dir,
    const char* actual_dir,
    int examples);

/** `cachepack exact --cache DIR --revconfig FILE [--output NAME] [--tmp DIR]`:
 *  pack the world FILE names (its tree with no base, or with --output that
 *  output of its layout, --exact) into DIR/packed and compare it with the
 *  cache. 0 = exact. */
int
cp_exact_command(
    int argc,
    char** argv);

/**
 * fn(user, i) for every i in [0, count), on up to TORIRSPACK_THREADS threads
 * (default: the processors, at most 32), this one among them; returns when all
 * are done. `fn` must touch only what its `i` owns: the callers keep anything
 * ordered (reads, writes, tables) on their own thread before and after.
 */
void
cp_parallel_for(
    int count,
    void (*fn)(void* user, int i),
    void* user);

#endif
