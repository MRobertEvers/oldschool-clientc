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
 * Lanes: the `lanes` group says which lanes the records were composed with
 * (`[sources] lanes`) and which the scripts were compiled with; the mapspawns
 * index says which its rows were merged from. The boot loads exactly those
 * lanes and refuses a cache whose three lists disagree
 * (ToriRSServer_ServCacheLanesCheck, ToriRSServer_ContentLoadSpawnsFromCache).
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
 * The server holds `<dir>/.pack.lock` shared (torirs_pack_lock.h) while it
 * reads the cache at boot and while it loads the scripts; `torirspack build`
 * holds it exclusive while it writes the directory, so each waits for the
 * other (and says so). The functions below take no lock themselves.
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
    /** `lanes`: what the records (and the scripts) were composed with. */
    struct TorirsPack_Lanes lanes;
    /** 1 when the cache packs scripts (it has a `scripts` group). */
    int has_scripts;
    /** `inputs`: file 0 the build's input manifest (torirs_pack_inputs.h),
     *  file 1 sscompile's pack.manifest when the cache packs scripts. Read by
     *  ToriRSServer_ServCacheInputsCheck (torirs_server_packcheck.h). */
    struct TorirsPack_GroupFiles inputs;
    /** Index 2's groups, read on first use and kept until close: the loaders
     *  ask for some kinds more than once in one boot. */
    struct TorirsPack_GroupFiles kinds[TORIRSSERVER_SERVCACHE_KINDS];
    /** 0 not read yet, 1 read, 2 the cache has no group for the kind. */
    uint8_t kind_state[TORIRSSERVER_SERVCACHE_KINDS];
};

/**
 * Open the server cache at `dir`: its `stamp`, `fields`, `client_ids`, `lanes`
 * and `inputs` groups must read. 1, or 0 after saying which part is missing.
 */
int
ToriRSServer_ServCacheOpen(
    struct ToriRSServerCache* cache,
    const char* dir);

/** Accepts a cache that never opened. */
void
ToriRSServer_ServCacheClose(struct ToriRSServerCache* cache);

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

/**
 * The boot's agreement check: the client cache at `client_dir` (the one the
 * server serves over JS5; `../<client_dir>` when that is where it is, as the
 * world opens it) must (a) hold a pack.stamp whose layout hash, master-index
 * CRC and tag are this cache's, and (b) really have that master index: the
 * CRC RSCache_MasterIndexBuild makes from its reference tables. 1, or 0 after
 * a refusal naming both values. There is no switch that skips it.
 */
int
ToriRSServer_ServCacheStampCheck(
    const struct ToriRSServerCache* cache,
    const char* client_dir);

/**
 * The boot's lane check: the lanes the scripts were compiled with (when the
 * cache packs scripts) must be the records' lanes, as a set, and a cache that
 * packs scripts must say which. 1, or 0 after a refusal naming both lists.
 * The spawns' lanes are held to the records' by
 * ToriRSServer_ContentLoadSpawnsFromCache, in order.
 */
int
ToriRSServer_ServCacheLanesCheck(const struct ToriRSServerCache* cache);

/** The stamp as one line, `<layout hash>:<master crc>`; "" when the cache at
 *  `dir` has none. For the control channel's status. */
void
ToriRSServer_ServCacheStampText(
    const char* dir,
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

#endif
