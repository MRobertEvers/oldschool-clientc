#ifndef TORIRSSERVER_SERVCACHE_H
#define TORIRSSERVER_SERVCACHE_H

/*
 * The server cache: the dat2 cache `torirspack build --server-out` writes from
 * a pack revconfig (docs/PACK_REVCONFIG.md, "Server records: one record, two
 * sections"; the format is torirspack_format.h's, shared with the packer).
 *
 * `TORIRSSERVER_SERVER_CACHE=<dir>` boots the server from one. Unset, nothing
 * here runs and the server boots from today's server pack exactly as before
 * (torirs_server_servpack.h). Set, everything the server pack and script.dat
 * gave the boot comes from the cache instead:
 *
 *   - every config record: index 2, one group per config type, one file per
 *     record, its client section and its server section;
 *   - each type's `[default]` (file 0x00FFFFFF of its group);
 *   - the registers its server sections are read with (`fields`), never a
 *     `fields/<type>.ini` from the content tree;
 *   - the client-id sets (`client_ids`) and the server-only name tables
 *     (`category`, `stat`);
 *   - every script (the scripts index, named by the `scripts` group, with its
 *     header and script.dbg);
 *   - every npc and obj spawn (the `mapspawns` index, its groups `spawns` and
 *     `spawn_squares`, torirs_mapspawns.h; ToriRSServer_ContentLoadSpawnsFromCache).
 *     A cache with no such index, or one that does not decode, is a refusal
 *     to boot.
 *
 * Names: the `names` group says which revision's name tables the records
 * were encoded with (`rev <rev>` for a world whose pack revconfig keeps its
 * own, `[sources] names = revision`); the boot reads that revision's meta.ini.
 *
 * Freshness: the `inputs` group lists every file the build read, with its
 * size and hash, and sscompile's manifest of the script sources. The boot
 * checks both against the content tree and names what changed, as today's
 * pack path does (ToriRSServer_ServCacheInputsCheck): a warning, a refusal
 * under TORIRSSERVER_STALE=refuse.
 *
 * In that mode the server reads neither the server pack, nor script.dat /
 * script.idx, nor any `.spawn` file, and it refuses to boot unless the client
 * cache it serves over JS5 (TORIRSSERVER_CACHE) is the one the same build
 * wrote: its pack.stamp must say this cache's stamp, and its reference tables
 * must really make that master index (ToriRSServer_ServCacheStampCheck).
 *
 * Locks (torirs_pack_lock.h): the boot holds `<dir>/.pack.lock` shared and
 * then the client cache's shared while it reads the pair; `torirspack build`
 * builds into staging directories and holds both targets' locks exclusive
 * (in the same order) only while it swaps them into place. So a boot or a
 * reload reads either the whole old pair or the whole new one. The functions
 * below take no lock themselves.
 *
 * The running cache: the boot keeps the handle it booted from
 * (ToriRSServer_ServCacheSetRunning) with its reference tables and open
 * files, and the client cache disk it checked the stamp against. The scripts
 * are read from that handle (never from the directory again, which a build
 * may have replaced since), the world's client cache handle is that disk
 * (ToriRSServer_CacheOpen), and a live reload diffs the rebuilt pair against
 * them (ToriRSServer_ServCacheReload, torirs_server_servcache_reload.c).
 *
 * The content tree is still read for what the cache does not hold: the
 * symbol tables other than `category` and `stat`, constants, multiway areas.
 * Map squares and models still come from TORIRSSERVER_CACHE.
 */

#include "torirspack/torirspack_format.h"

#include <stddef.h>
#include <stdint.h>

struct RSCache_Dat2Disk;
struct SSVM_Provider;
struct SSVM_Error;

#define TORIRSSERVER_SERVCACHE_ENV "TORIRSSERVER_SERVER_CACHE"

/** The config index of a server cache: index 2, as in the client cache. */
#define TORIRSSERVER_SERVCACHE_CONFIG_INDEX 2

/** Config kinds a cache may hold groups for (group id = config kind). */
#define TORIRSSERVER_SERVCACHE_KINDS 128

/** TORIRSSERVER_SERVER_CACHE, or NULL when it is unset or empty. */
const char*
ToriRSServer_ServCacheEnv(void);

struct ToriRSServerCache
{
    char dir[1024];
    struct RSCache_Dat2Disk* disk;
    /** The `stamp` group's. */
    struct RSCache_PackStamp stamp;
    /** `fields`: file id = config kind, the register's text. */
    struct TorirsPack_GroupFiles fields;
    /** `client_ids`: file id = config kind, a TorirsPack_IdsEncode list. */
    struct TorirsPack_GroupFiles client_ids;
    /** `names`: the revision whose name tables the records were encoded
     *  with ("" the content tree's own). */
    struct TorirsPack_Names names;
    /** 1 when the cache packs scripts (it has a `scripts` group). */
    int has_scripts;
    /** `inputs`: file 0 the build's input manifest (torirs_pack_inputs.h),
     *  file 1 sscompile's pack.manifest when the cache packs scripts. Read by
     *  ToriRSServer_ServCacheInputsCheck (torirs_server_packcheck.h). */
    struct TorirsPack_GroupFiles inputs;
    /** A development-store generation's server half (src/devstore/devstore.h):
     *  its number, or 0 for an ordinary packed cache. A generation has no
     *  `inputs` group: it never changes, its number is its freshness stamp,
     *  and the store's verifier checks it against its content. */
    uint32_t generation;
    /** Index 2's groups, read on first use and kept until close: the loaders
     *  ask for some kinds more than once in one boot. */
    struct TorirsPack_GroupFiles kinds[TORIRSSERVER_SERVCACHE_KINDS];
    /** 0 not read yet, 1 read, 2 the cache has no group for the kind. */
    uint8_t kind_state[TORIRSSERVER_SERVCACHE_KINDS];
    /** The client cache directory the stamp check resolved (the `../`
     *  fallback applied); "" before ToriRSServer_ServCacheStampCheck. */
    char client_dir[1100];
    /** The client cache, opened while both locks were held, when the boot or
     *  a reload asked for it (ToriRSServer_ServCacheOpenClient); owned until
     *  taken (ToriRSServer_ServCacheTakeClient), closed with the cache. */
    struct RSCache_Dat2Disk* client_disk;
};

/**
 * Open the server cache at `dir`: its `stamp`, `fields`, `client_ids`, `names`
 * and `inputs` groups must read. 1, or 0 after saying which part is missing.
 */
int
ToriRSServer_ServCacheOpen(
    struct ToriRSServerCache* cache,
    const char* dir);

/** Accepts a cache that never opened. */
void
ToriRSServer_ServCacheClose(struct ToriRSServerCache* cache);

/** Free the record groups ToriRSServer_ServCacheKind read (they are read
 *  again on the next ask): the running cache keeps its disk, not its bytes. */
void
ToriRSServer_ServCacheDropRecords(struct ToriRSServerCache* cache);

/**
 * The cache this process booted from (or last reloaded), NULL before a boot
 * from a server cache. It owns its disk (open files: a build that replaces
 * the directory does not change what it reads) and its stamp.
 */
struct ToriRSServerCache*
ToriRSServer_ServCacheRunning(void);

/** Make `cache` (heap, ToriRSServer_ServCacheOpen'd) the running cache; the
 *  previous one is closed and freed. Its records are dropped. */
void
ToriRSServer_ServCacheSetRunning(struct ToriRSServerCache* cache);

/** Close and free the running cache (process teardown). */
void
ToriRSServer_ServCacheRunningFree(void);

/**
 * The client cache directory as the world opens it: `dir`, or `../<dir>` when
 * only that holds a dat2 cache (a server run from src/). Into `out`.
 */
void
ToriRSServer_ServCacheResolveClientDir(
    const char* dir,
    char* out,
    size_t cap);

/** Open `cache->client_dir` (set by ToriRSServer_ServCacheStampCheck) into
 *  `cache->client_disk`. Call with the client cache's lock held, after the
 *  stamp check passed. 1, or 0 after a report. */
int
ToriRSServer_ServCacheOpenClient(struct ToriRSServerCache* cache);

/** The client disk, now the caller's (NULL when none was opened or it was
 *  taken already). */
struct RSCache_Dat2Disk*
ToriRSServer_ServCacheTakeClient(struct ToriRSServerCache* cache);

/**
 * Called by the boot while it holds both caches' locks, after the stamp check
 * passed: whatever the host serves from the client cache (the JS5 store) is
 * opened here, so it is the pair's. NULL (the default) opens nothing.
 */
typedef void (*ToriRSServerServCacheClientFn)(const char* client_dir);

void
ToriRSServer_ServCacheSetClientOpener(ToriRSServerServCacheClientFn opener);

ToriRSServerServCacheClientFn
ToriRSServer_ServCacheClientOpener(void);

/**
 * The records of config kind `kind`: index 2's group `kind`, every file,
 * `[default]` included (TORIRSPACK_DEFAULT_RECORD), ids ascending. Returns 1
 * with `*out` pointing at the cache's copy (count 0 when the cache holds no
 * group for the kind), or 0 after a report when the group does not load or a
 * record does not split by its trailer.
 */
int
ToriRSServer_ServCacheKind(
    struct ToriRSServerCache* cache,
    int kind,
    const struct TorirsPack_GroupFiles** out);

/** The register text of `kind` (`fields`): 1 with it, 0 when the cache holds
 *  none for the kind (a type with no register). */
int
ToriRSServer_ServCacheFields(
    const struct ToriRSServerCache* cache,
    int kind,
    const char** out_text,
    size_t* out_size);

/** The ids of `kind` that the client cache also holds (`client_ids`),
 *  ascending, into `*out_ids` (ToriMem_ServerContent; NULL when empty) and
 *  `*out_count`. 0 after a report when the cache has no set for the kind or
 *  it does not decode. */
int
ToriRSServer_ServCacheClientIds(
    const struct ToriRSServerCache* cache,
    int kind,
    int32_t** out_ids,
    int* out_count);

/** One past the highest id of `kind` that the client cache also holds
 *  (`client_ids`), 0 for an empty set; -1 after a report when the cache has no
 *  set for the kind or it does not decode. */
int
ToriRSServer_ServCacheClientIdBound(
    const struct ToriRSServerCache* cache,
    int kind);

/** Called once per name of a server-only name table, ids ascending. */
typedef void (*ToriRSServerServCacheNameFn)(
    void* context,
    int id,
    const char* name);

/**
 * Every name of the server-only name table `table` (`category`, `stat`): one
 * file per name, file id = its id. Returns the count, or -1 after a report
 * when the cache has no such group or it does not load.
 */
int
ToriRSServer_ServCacheNames(
    struct ToriRSServerCache* cache,
    const char* table,
    ToriRSServerServCacheNameFn visit,
    void* context);

/** Called once per line of the `engine_ids` group, in file order. */
typedef void (*ToriRSServerServCacheAliasFn)(
    void* context,
    const char* engine_name,
    const char* world_name);

/**
 * The world's answers to the engine's built-in id register: the `engine_ids`
 * group (torirspack_format.h), one `<engine name> = <world name>` per line.
 * Returns the count; 0 when the cache has no such group (a world that names
 * its records the way the engine does, the 243 tree), or -1 after a report
 * when the group does not load or a line does not parse.
 */
int
ToriRSServer_ServCacheEngineIds(
    struct ToriRSServerCache* cache,
    ToriRSServerServCacheAliasFn visit,
    void* context);

/**
 * The agreement check: the client cache at `client_dir` (the one the server
 * serves over JS5; `../<client_dir>` when that is where it is, as the world
 * opens it) must (a) hold a pack.stamp whose layout hash, master-index CRC
 * and tag are this cache's, and (b) really have that master index: the CRC
 * RSCache_MasterIndexBuild makes from its reference tables. 1, or 0 after a
 * refusal naming both values, led by `refusal` ("REFUSING TO BOOT", "RELOAD
 * REFUSED"). Records the resolved directory in `cache->client_dir`. There is
 * no switch that skips it.
 */
int
ToriRSServer_ServCacheStampCheck(
    struct ToriRSServerCache* cache,
    const char* client_dir,
    const char* refusal);

/**
 * The wide-id set the cache's stamp records (docs/PACK_REVCONFIG.md, "Wide
 * ids on the client"; src/cache/cache_wide_ids.h) into `*out_mask`. 1, or 0
 * after a refusal: a tag this build cannot read, or a set the cache revision
 * (ToriRSServer_CacheRevision) has no wide forms for.
 */
int
ToriRSServer_ServCacheWide(
    const struct ToriRSServerCache* cache,
    const char* refusal,
    uint32_t* out_mask);

/** The running cache's stamp as one line, `<layout hash>:<master crc>`; ""
 *  before a boot from a server cache. For the control channel's status: what
 *  the world holds, not what the directory holds now. */
void
ToriRSServer_ServCacheRunningStampText(
    char* out,
    size_t cap);

/**
 * Every script of the server cache at `dir` into `provider`: the `scripts`
 * group's header (entry count, compiler version) and index number, one body
 * per group of that index, and script.dbg's local names when the group holds
 * one. Nothing reads script.dat or script.idx. Returns 1, or 0 through `err`.
 * Defined in torirs_server_servcache_scripts.c, the one part that needs the
 * script VM.
 */
int
ToriRSServer_ServCacheScriptsLoad(
    const char* dir,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err);

/** The same, from an open cache's disk (the running cache, or a rebuilt one a
 *  reload is checking): the files it holds open, whatever the directory holds
 *  now. */
int
ToriRSServer_ServCacheScriptsLoadFrom(
    const struct ToriRSServerCache* cache,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err);


/** A reload's shadow script table from a delta: the scripts `ids` lists
 *  (ascending; `removed[i]` 1 for a deleted one) from the rebuilt cache, every
 *  other one the `running` table's own body, shared (SSVM_ProviderDerive) -- the
 *  rebuilt cache's scripts index is not read for them. Returns 1, or 0
 *  through `err`. */
int
ToriRSServer_ServCacheScriptsLoadDelta(
    const struct ToriRSServerCache* cache,
    struct SSVM_Provider* running,
    const int32_t* ids,
    const char* removed,
    int count,
    struct SSVM_Provider* provider,
    struct SSVM_Error* err);

/* ---- Generations ---------------------------------------------------------
 *
 * A map-editor session's server runs a development store's GENERATIONS
 * (src/devstore/devstore.h): <session>/devstore/gen/<n>/{client,server}, each
 * published with its DELTA, what it changed against its parent. A reload to a
 * later generation of the same store applies the deltas between them
 * (torirs_server_servcache_reload.c) and diffs no cache. Defined in
 * torirs_server_servcache_delta.c. */

struct DevStore_Delta;

/** The session folder of a generation half's folder `dir`
 *  (<session>/devstore/gen/<n>/<half>), with '/' separators, into `out`. 0
 *  when `dir` is not such a folder. */
int
ToriRSServer_StoreSessionOf(
    const char* dir,
    char* out,
    size_t size);

/** `add` (the newer) folded into `acc`: every list the sorted union, one
 *  key's changes composed (added then removed is nothing; removed then added
 *  is a change; otherwise the later), every restart sentence kept. */
void
ToriRSServer_DeltaCompose(
    struct DevStore_Delta* acc,
    const struct DevStore_Delta* add);

/** What a world running generation `from` applies to run `to`: delta(from+1)
 *  .. delta(to) of the store in `session`, composed, into `out` (free with
 *  DevStore_DeltaFree). 1, or 0 with why. */
int
ToriRSServer_StoreDeltaBetween(
    const char* session,
    uint32_t from,
    uint32_t to,
    struct DevStore_Delta* out,
    char* why,
    size_t why_size);

#endif
