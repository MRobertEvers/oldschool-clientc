#ifndef CP_REVCONFIG_H
#define CP_REVCONFIG_H

/*
 * `cachepack pack --revconfig`: one output of a pack revconfig, written by
 * RSCache_PackBuild through a cachepack source.
 *
 * The layout (rscache_packrevconfig.h) says which indexes, groups and records
 * the output holds and under which ids; this module supplies their bytes from
 * the content tree with the same encoders, payload readers and reference-table
 * rules today's `cachepack pack` uses, so the two write the same cache:
 *
 *   - a config type's group: every record `cp_client_pack_type` encodes, over
 *     the base cache's group (what RSCache_Dat2EditCommit merges), as files;
 *   - a raw config group (`configs/<rev>/<name>.bin`), a raw gameval group
 *     (`gamevals/<rev>/<name>.bin`, the line's file("<rev>/<name>")): the
 *     stored bytes, whole;
 *   - a flat gameval group (`gameval_<type or asset pack>`): the names FileList,
 *     gzip, whole;
 *   - an asset index's groups: `cp_asset_payload`, gzip (XTEA where the asset
 *     is encrypted, key from the base cache), whole.
 *
 * Each index's reference table is today's: the base cache's table with
 * today's edits replayed on it in today's order (cp_reference_sync, the
 * Dat2Edit version rule, the identifiers), one version bump per pass that
 * changed it. The CRC PackBuild computes is checked against the replay's.
 *
 * What this module reads from the revconfig is carried (rscache hands it over
 * uninterpreted):
 *
 *   [sources]
 *   content = <content tree, relative to the revconfig's directory>
 *   rev     = <cachepack profile name, e.g. osrs243>
 *
 * The files read are what pack/<world>/<type>.packsources name; `configs`
 * (and `base`: the base cache is the build's argument) is refused.
 *
 * A group's reference-table name hash is its line's hashname("...") /
 * hashcode(N) (RSCache_PackRevGroup.hash), else its name's.
 *
 * The id policy is the caller's: a revconfig is loaded before cp_rev_open.
 */

#include "cachepack.h"
#include "rscache_packrevconfig.h"

#include <stdint.h>

/**
 * Open `ctx` for `config`'s [sources]: content tree, profile, names, the
 * walk, and the base cache (read only; nothing is written to it).
 * `base_override` / `rev_override` replace [sources] base / rev when set.
 * `ctx` must be zeroed (warn_limit may be set). Returns 1, or 0 with `err`.
 */
int
cp_rev_open(
    struct CP_Ctx* ctx,
    const struct RSCache_PackRevConfig* config,
    const char* base_override,
    const char* rev_override,
    struct RSCache_PackRevError* err);

/** Release what cp_rev_open took. NULL-safe on a ctx it never opened. */
void
cp_rev_close(struct CP_Ctx* ctx);

/**
 * Write output `output` of `config` into the empty directory `out_dir`.
 * Returns 1 with the master index CRC, or 0 with `err`.
 */
int
cp_rev_build(
    struct CP_Ctx* ctx,
    const struct RSCache_PackRevConfig* config,
    const char* output,
    const char* out_dir,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err);

/**
 * Open `ctx` for a command that reads one world's tree with no layout (pack
 * --server-only/--incremental/--asset-only/--check-only, a whole tree pack,
 * verify, missing, keys, exact's tree form): the world is the pack revconfig
 * at `path`. What it reads of it: `[sources] content` (the content root,
 * relative to the revconfig's folder), `rev` (the profile; `rev_override`
 * replaces it when set), `registers`, `server_keys`, `names`; and
 * `[statements]`, required, every statement file the command reads. The
 * world's folder (its id tables, lists and pack files) is the revconfig's
 * folder (cp_tables_dir). No base cache is opened, no layout is read. 1, or 0
 * with a sentence naming the file in `err`.
 */
int
cp_tree_open(
    struct CP_Ctx* ctx,
    const char* path,
    const char* rev_override,
    char* err,
    size_t err_size);

#endif
