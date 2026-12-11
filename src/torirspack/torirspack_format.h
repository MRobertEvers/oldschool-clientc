#ifndef TORIRSPACK_FORMAT_H
#define TORIRSPACK_FORMAT_H

/*
 * The server cache's formats, for both ends: the packer that writes them
 * (torirspack_server.c) and the game server that boots from them
 * (src/torirsserver/torirs_server_servcache.c). The layout itself -- index 2's
 * two-section records, the server-only index's named groups, the scripts
 * index -- is described in torirspack_server.h and docs/PACK_REVCONFIG.md.
 *
 * Everything here is the server's knowledge over rscache's primitives (the
 * register and band records, dat2 reading, the stamp's text): nothing in it
 * knows cachepack, so the server links this file and not the packer.
 */

#include "rscache_band.h"
#include "rscache_packrevconfig.h"
#include "rscache_register.h"

#include <stddef.h>
#include <stdint.h>

/** The `[default]` record's file id in its type's group: above every client
 *  id a 24-bit field holds and below the server range. */
#define TORIRSPACK_DEFAULT_RECORD 0x00FFFFFFu

#define TORIRSPACK_GROUP_STAMP "stamp"
#define TORIRSPACK_GROUP_CLIENT_IDS "client_ids"
#define TORIRSPACK_GROUP_FIELDS "fields"
#define TORIRSPACK_GROUP_SCRIPTS "scripts"

/* sscompile's blobs (src/serverscript/ssc_build.h, SSC_BlobsWrite): the names
 * are the same there. */
#define TORIRSPACK_SCRIPTS_BLOBS "blobs"
#define TORIRSPACK_SCRIPTS_PACK "scripts.pack"
#define TORIRSPACK_SCRIPTS_INFO "scripts.info"
#define TORIRSPACK_SCRIPTS_INFO_SIZE 8
/** The `scripts` group's files. */
#define TORIRSPACK_SCRIPTS_FILE_INFO 0u
#define TORIRSPACK_SCRIPTS_FILE_DBG 1u
#define TORIRSPACK_SCRIPTS_FILE_INDEX 2u
/** Beside the client cache's files. */
#define TORIRSPACK_STAMP_FILE "pack.stamp"

/** The server-only index's `lanes` group: one file, TorirsPack_LanesEncode's. */
#define TORIRSPACK_GROUP_LANES "lanes"
/** The `inputs` group: file 0 is the build's input manifest
 *  (torirsserver/torirs_pack_inputs.h); file 1, present when the cache packs
 *  scripts, is sscompile's `pack.manifest` exactly as the build read it. */
#define TORIRSPACK_GROUP_INPUTS "inputs"
#define TORIRSPACK_INPUTS_FILE_MANIFEST 0u
#define TORIRSPACK_INPUTS_FILE_SCRIPTS 1u
/** The `engine_ids` group, present when the layout's `[sources] ids` names a
 *  file: file 0 is that file's text, one `<engine name> = <world name>` per
 *  line (`;` comments). It is how a world whose cache names its records
 *  differently from the engine's built-in id register (torirs_server_ids.c,
 *  written against the 243 tree) says which of its records the engine means:
 *  OS1's `inv_93` is the engine's `inv`. A name it does not mention is looked
 *  up as written. */
#define TORIRSPACK_GROUP_ENGINE_IDS "engine_ids"
#define TORIRSPACK_ENGINE_IDS_FILE 0u
/** sscompile's manifest, beside its blobs (src/serverscript/ssc_build.h). */
#define TORIRSPACK_SCRIPTS_MANIFEST "pack.manifest"

/* ---- the server section -------------------------------------------------- */

/** An upper bound on TorirsPack_SectionEncode's output for `record`. */
uint32_t
TorirsPack_SectionBound(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record);

/**
 * Write `record`'s stated band fields as a server section. Returns the bytes
 * written; 0 when the record states no field (it has no section).
 * `out_capacity` must be at least TorirsPack_SectionBound (asserted).
 */
uint32_t
TorirsPack_SectionEncode(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record,
    uint8_t* out,
    uint32_t out_capacity);

/**
 * Read a server section into `record`, which must own nothing (it is reset
 * here). Returns the bytes consumed, the terminator included, or -1 when the
 * section is malformed: an opcode the register does not declare, one out of
 * ascending order, a payload or a terminator cut short. On -1 Free the record.
 */
int
TorirsPack_SectionDecode(
    const struct RSCache_Register* reg,
    struct RSCache_BandRecord* record,
    const uint8_t* data,
    uint32_t size);

/** -1 when `a` and `b` state the same band fields with the same values; else
 *  the band index of the first field that differs. */
int
TorirsPack_BandRecordDiff(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* a,
    const struct RSCache_BandRecord* b);

/** 1 when two registers say the same (where each was read from aside). */
int
TorirsPack_RegisterSame(
    const struct RSCache_Register* a,
    const struct RSCache_Register* b);

/* ---- records ------------------------------------------------------------- */

/** The bytes after a record's two sections: `u32 client_length`. */
#define TORIRSPACK_RECORD_TRAILER 4u

/**
 * One record file: `client` (NULL, `client_size` 0: the record has no
 * client-format body, and no client section), then `section` (`section_size`
 * 0 for none), then the trailer, `u32 client_length` (the client section's
 * size, its 0 included; 0 for none). A client section must end with its 0
 * (asserted). A body of one byte, `0`, is a client section (a record whose
 * client fields are all their defaults), distinct from none. Returns an
 * allocation of `*out_size` bytes; the smallest record is the trailer alone.
 */
uint8_t*
TorirsPack_RecordJoin(
    const uint8_t* client,
    uint32_t client_size,
    const uint8_t* section,
    uint32_t section_size,
    uint32_t* out_size);

/**
 * Split a record file by its trailer, with no decoder: the client section is
 * `[0, *out_client_size)` (0: the record has no client-format body), the
 * server section the `*out_section_size` bytes after it (0: none). 1, or 0
 * when the file is shorter than the trailer, or the trailer names a length
 * past the sections or one whose last byte is not 0.
 */
int
TorirsPack_RecordSplit(
    const uint8_t* data,
    uint32_t size,
    uint32_t* out_client_size,
    uint32_t* out_section_size);

/* ---- id lists ------------------------------------------------------------ */

/** `u32 count`, `count` u32 ids. Returns 4 + 4 * count; capacity asserted. */
uint32_t
TorirsPack_IdsEncode(
    const uint32_t* ids,
    int count,
    uint8_t* out,
    uint32_t out_capacity);

/** The count, or -1 when the length is not 4 + 4 * count or the ids do not
 *  ascend. Fills up to `max` of them (`out` may be NULL). */
int
TorirsPack_IdsDecode(
    const uint8_t* data,
    uint32_t size,
    uint32_t* out,
    int max);

/* ---- lanes ----------------------------------------------------------------- */

/*
 * Which lanes a server cache was composed with: the `lanes` group's one file,
 * text, each line ending `\n`:
 *
 *   torirs-server-cache-lanes 1
 *   records <lane>... | -     [sources] lanes, in its order: the lanes whose
 *                             `ported/<lane>/configs` the records were
 *                             gathered from and whose member indexes and
 *                             ledgers name them
 *   scripts <lane>... | -     present exactly when the cache packs scripts:
 *                             the lanes sscompile compiled them with (its
 *                             pack.manifest's `lanes` line, in its order)
 *
 * The spawns' lanes are the mapspawns index's own (torirs_mapspawns.h), so
 * they are not repeated here. A boot requires the three to agree: the scripts'
 * as a set (sscompile lists them in its own order), the spawns' in order (it
 * is the merge order).
 */
#define TORIRSPACK_LANES_HEADER "torirs-server-cache-lanes 1"
#define TORIRSPACK_LANE_LIST_MAX 8
#define TORIRSPACK_LANE_NAME_MAX 128

struct TorirsPack_LaneList
{
    int count;
    char names[TORIRSPACK_LANE_LIST_MAX][TORIRSPACK_LANE_NAME_MAX];
};

struct TorirsPack_Lanes
{
    struct TorirsPack_LaneList records;
    /** 1 when the `scripts` line is there (the cache packs scripts). */
    int has_scripts;
    struct TorirsPack_LaneList scripts;
    /** The optional `names <rev>` line: the build's `[sources] names =
     *  revision` -- the world's names are the tree's pack/<rev>/ and
     *  configs/<rev>/, not its pack/ and configs/, and the tree's lanes,
     *  renames and constants are not the world's. Empty: the tree's. */
    char names_rev[64];
};

/** Whitespace-separated lane names (`-` alone, or nothing, for none) into
 *  `*out`. 1, or 0 when there are too many or one is too long. */
int
TorirsPack_LaneListParse(
    const char* words,
    struct TorirsPack_LaneList* out);

/** 1 when `a` and `b` name the same lanes, in any order. */
int
TorirsPack_LaneListSameSet(
    const struct TorirsPack_LaneList* a,
    const struct TorirsPack_LaneList* b);

/** 1 when `a` and `b` name the same lanes in the same order. */
int
TorirsPack_LaneListSame(
    const struct TorirsPack_LaneList* a,
    const struct TorirsPack_LaneList* b);

/** "`a`, `b`", or "none": for a message naming a list. */
void
TorirsPack_LaneListText(
    const struct TorirsPack_LaneList* list,
    char* out,
    size_t out_size);

/** The `lanes` file for `lanes`. Returns a malloc'd text of `*out_size` bytes. */
uint8_t*
TorirsPack_LanesEncode(
    const struct TorirsPack_Lanes* lanes,
    uint32_t* out_size);

/** Read a `lanes` file. 1, or 0 with why in `why`. */
int
TorirsPack_LanesDecode(
    const uint8_t* data,
    uint32_t size,
    struct TorirsPack_Lanes* out,
    char* why,
    size_t why_size);

/* ---- reading a dat2 cache ------------------------------------------------ */

struct RSCache_Dat2Disk;

/**
 * A named group of a dat2 cache: the first index (0..36) whose reference table
 * stores name hashes and lists a group whose hash is `name`'s. 1 with
 * `*out_index`, `*out_group`; 0 when there is none.
 */
int
TorirsPack_FindNamedGroup(
    struct RSCache_Dat2Disk* disk,
    const char* name,
    int* out_index,
    int* out_group);

/**
 * The files of group (`index`, `group`) of `disk`: `*out_count` files with
 * their ids, bytes and sizes in allocations the caller releases with
 * TorirsPack_GroupFilesFree. 1, or 0 when the group does not load.
 */
struct TorirsPack_GroupFiles
{
    int count;
    uint32_t* ids;
    uint8_t** data;
    uint32_t* sizes;
};

int
TorirsPack_GroupFilesLoad(
    struct RSCache_Dat2Disk* disk,
    int index,
    int group,
    struct TorirsPack_GroupFiles* out);

void
TorirsPack_GroupFilesFree(struct TorirsPack_GroupFiles* files);

/** The file `id` of `files` (ids ascend, as a reference table lists them):
 *  its position, or -1. */
int
TorirsPack_GroupFilesFind(
    const struct TorirsPack_GroupFiles* files,
    uint32_t id);

/* ---- the stamp ----------------------------------------------------------- */

/**
 * A client cache's stamp: `<dir>/pack.stamp` into `*stamp`, and the CRC of the
 * master index the cache's own reference tables make
 * (RSCache_MasterIndexBuild) into `*actual_crc`. 1, or 0 with why in `err`
 * (which names the path).
 */
int
TorirsPack_StampLoadClient(
    const char* client_dir,
    struct RSCache_PackStamp* stamp,
    uint32_t* actual_crc,
    char* err,
    size_t err_size);

/** A server cache's stamp: the file of its `stamp` group. 1, or 0 with why in
 *  `err`. */
int
TorirsPack_StampLoadServer(
    const char* server_dir,
    struct RSCache_PackStamp* stamp,
    char* err,
    size_t err_size);

#endif
