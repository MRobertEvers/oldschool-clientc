#ifndef SRC_SERVERSCRIPT_SSVM_PROVIDER_H
#define SRC_SERVERSCRIPT_SSVM_PROVIDER_H

/*
 * The compiled-script container: script.dat + script.idx, plus the two indices
 * every lookup goes through.
 *
 *   script.idx   i32 entry_count; i32 size[i]   (0 = no script at that id)
 *   script.dat   i32 entry_count; i32 compiler_version; bodies back-to-back
 *
 * The .dat has no per-entry offsets — bodies are concatenated and the .idx
 * sizes are the only way to find each one. So a single wrong size silently
 * desynchronises every script after it, and the load asserts that the running
 * offset ends exactly at the end of the file. That one check catches the whole
 * failure class.
 *
 * Lookup mirrors the reference: by trigger with a type -> category -> global
 * fallback, or by the script's full "[trigger,subject]" name. Name-addressed
 * scripts (proc, label, queue, timer, softtimer, walktrigger) carry lookup_key
 * -1 and are resolved by id at the call site, so they are deliberately absent
 * from the trigger index.
 */

#include "ssvm_script.h"

#include <stddef.h>
#include <stdint.h>

/*
 * The compiler versions this reader understands. LostCity bumps theirs on any
 * format change, so anything else is a hard error rather than a best effort.
 *
 *   27   LostCity's, and this tree's compiler until 32-bit ids: a variable
 *        operand is a 16-bit id with the secondary-player flag at bit 16.
 *  128   This tree's compiler with 32-bit ids (docs/PACK_REVCONFIG.md, "32-bit
 *        ids on the server"): the flag is at bit 30 and the id is the 30 bits
 *        below it, so a server-only id (`0x01000000 + n`) is an operand. The
 *        number is far from LostCity's so a future LostCity bump cannot be
 *        mistaken for it; nothing else in the container changed.
 *
 * The provider records which one a pack carries on every script it loads
 * (SSVM_Script.var_secondary_bit), and SSVM_VarOperandId / ..Secondary decode
 * an operand by it, so a pack from either compiler runs.
 */
#define SSVM_COMPILER_VERSION_LOSTCITY 27
#define SSVM_COMPILER_VERSION_WIDE_IDS 128
/** What this tree's compiler writes. */
#define SSVM_COMPILER_VERSION SSVM_COMPILER_VERSION_WIDE_IDS

struct SSVM_NameEntry
{
    uint64_t hash;
    int32_t id;
};

struct SSVM_KeyEntry
{
    uint64_t key;
    int32_t id;
};

struct SSVM_Provider
{
    /** [count]. Absent slots are zeroed; `op_count == 0` marks them. */
    struct SSVM_Script* scripts;
    int32_t count;
    /** Slots that actually held a script. */
    int32_t loaded;
    int32_t compiler_version;

    /** Sorted for binary search. A hash collision falls back to strcmp, so the
     *  index is exact rather than probabilistic. */
    struct SSVM_NameEntry* by_name;
    int32_t by_name_count;

    /** Sorted by the 64-bit lookup key. */
    struct SSVM_KeyEntry* by_key;
    int32_t by_key_count;
    /** Scripts whose key was already taken. Non-zero means content declared the
     *  same trigger+subject twice; the first one wins. */
    int32_t duplicate_keys;

    /** From the pack's manifest, when it came with one
     *  (SSVM_ProviderLoadManifest): sscompile's `generation` (0 when the
     *  manifest states none, as the server cache's stored copy does not), and
     *  the content hash of every source file the build compiled, by the path
     *  a script's `source_path` spells. Only the debugger reads them. */
    uint32_t generation;
    struct SSVM_UnitHash* units;
    int32_t unit_count;

    /** Bodies shared with other providers (SSVM_ProviderDerive): per slot,
     *  NULL when this provider owns the body alone, else the body's shared
     *  count -- the providers holding it, changed atomically (a reload
     *  derives on its worker while the tick may free a retired table). The
     *  last provider freed frees the body. NULL when nothing is shared. */
    int32_t** shares;
};

/** One `unit` line of a script pack manifest. */
struct SSVM_UnitHash
{
    /** Relative to the content root, as SSVM_Script.source_path. Owned. */
    char* path;
    /** ssc_hash_bytes(file, SSC_HASH_SEED) of the file as compiled. */
    uint64_t hash;
};

/**
 * Attach a script pack manifest's `generation` and `unit` lines: sscompile's
 * pack.manifest (`unit <size> <mtime> <hash> <rev> <path>`) or the copy a
 * server cache stores (`unit <size> <hash> <path>`). Other lines are skipped.
 * Returns the number of units read.
 */
int
SSVM_ProviderLoadManifest(
    struct SSVM_Provider* provider,
    const char* text,
    size_t length);

/** 1 with `*out_hash` when the manifest named `source_path`; 0 when the
 *  pack came with no manifest or the file is not in it. */
int
SSVM_ProviderUnitHash(
    const struct SSVM_Provider* provider,
    const char* source_path,
    uint64_t* out_hash);

/**
 * Attach local names from a `script.dbg` sidecar's text:
 *
 *     torirs-script-dbg 1
 *     <id>\t<int names, comma-separated>\t<string names, comma-separated>
 *
 * A line for a script the provider does not hold, or whose name counts do not
 * match its local counts, is skipped. Returns the number of scripts named.
 */
int
SSVM_ProviderLoadLocalNames(
    struct SSVM_Provider* provider,
    const char* text,
    size_t length);

/** Loads `<dir>/script.dat` and `<dir>/script.idx`, and `<dir>/script.dbg`
 *  (local names, for the debugger) and `<dir>/pack.manifest` (generation and
 *  source hashes, for the debugger) when they are there. */
int
SSVM_ProviderLoadDir(
    struct SSVM_Provider* provider,
    const char* dir,
    struct SSVM_Error* err);

/** Both buffers are copied out of, not retained. */
int
SSVM_ProviderLoadMem(
    struct SSVM_Provider* provider,
    const uint8_t* dat,
    size_t dat_length,
    const uint8_t* idx,
    size_t idx_length,
    struct SSVM_Error* err);

/**
 * One script's compiled body for SSVM_ProviderLoadBlobs: the bytes script.dat
 * holds for script `id` (SSVM_ScriptEncode's). Returns 1 with `*out_body`,
 * `*out_size` set (valid until the next call), 0 when there is no script at
 * `id` (a retired id), -1 when it cannot be read.
 */
typedef int (*SSVM_ProviderBlobFn)(
    void* context,
    int32_t id,
    const uint8_t** out_body,
    size_t* out_size);

/**
 * The provider from bodies handed over one id at a time instead of
 * script.dat + script.idx: `entry_count` and `compiler_version` are the
 * container's header (script.dat's first 8 bytes), `blob` is asked for every
 * id below `entry_count` in order. The same decode, checks and indices as
 * SSVM_ProviderLoadMem; the caller decides where the bodies live (a server
 * cache's scripts index), so this reader knows no container but its own.
 */
int
SSVM_ProviderLoadBlobs(
    struct SSVM_Provider* provider,
    int32_t entry_count,
    int32_t compiler_version,
    SSVM_ProviderBlobFn blob,
    void* context,
    struct SSVM_Error* err);

/**
 * A provider that is `from` except at the ids `ids` lists (ascending; with
 * `removed[i]` 1 the id has no script any more, else its body is read through
 * `blob`, as SSVM_ProviderLoadBlobs reads them): every other script is
 * `from`'s own body, SHARED, not copied or decoded again -- the live reload of
 * one edited script costs that script, not the table. `entry_count` and
 * `compiler_version` are the new container's header; another compiler
 * version than `from`'s is refused (every body would be read again). A
 * shared body is freed by whichever of the providers holding it is freed
 * last. Local names (SSVM_ProviderLoadLocalNames) attach only to the bodies
 * this provider read itself. Returns 1, or 0 through `err` (`out` is empty).
 */
int
SSVM_ProviderDerive(
    struct SSVM_Provider* out,
    struct SSVM_Provider* from,
    int32_t entry_count,
    int32_t compiler_version,
    const int32_t* ids,
    const char* removed,
    int count,
    SSVM_ProviderBlobFn blob,
    void* context,
    struct SSVM_Error* err);

void
SSVM_ProviderFree(struct SSVM_Provider* provider);

/** NULL for an out-of-range id or an absent slot. */
const struct SSVM_Script*
SSVM_ProviderGet(
    const struct SSVM_Provider* provider,
    int32_t id);

/** `name` includes the brackets: "[proc,playerwalk3]". */
const struct SSVM_Script*
SSVM_ProviderGetByName(
    const struct SSVM_Provider* provider,
    const char* name);

/**
 * Resolve a trigger, most specific first: exact type, then category, then the
 * global form. Pass -1 for a subject that does not apply.
 */
const struct SSVM_Script*
SSVM_ProviderGetByTrigger(
    const struct SSVM_Provider* provider,
    int trigger,
    int32_t type,
    int32_t category);

/** One exact lookup, no fallback: type if given, else category, else global. */
const struct SSVM_Script*
SSVM_ProviderGetByTriggerSpecific(
    const struct SSVM_Provider* provider,
    int trigger,
    int32_t type,
    int32_t category);

#endif
