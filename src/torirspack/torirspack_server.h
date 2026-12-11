#ifndef TORIRSPACK_SERVER_H
#define TORIRSPACK_SERVER_H

/*
 * The server output of a pack revconfig: the cache the game server boots from
 * (docs/PACK_REVCONFIG.md, "Server records: one record, two sections").
 *
 * ## Index 2: one group per config type, one file per record
 *
 * A type's group is the config group its client cache uses (npc = 9). Its
 * files are the type's records that the server output lists, file id = record
 * id (reference-table protocol 7, so any 31-bit id), and one more:
 *
 *   file 0x00FFFFFF   the type's `[default]` record, present for every type
 *                     whose register (`fields/<type>.ini`) declares a server
 *                     field; it is what every record of the type is before its
 *                     own server section applies.
 *
 * Each file is one record:
 *
 *   <client section>   the record's client-format encoding, byte for byte what
 *                      the client codec of the type encodes from the merged
 *                      record (today's server pack, groups `type + 64`), its
 *                      own terminating opcode 0 included. A record with no
 *                      client-format body (a type with no encoder, a band on a
 *                      lane overlay, `[default]`) has the empty section: one 0.
 *   <server section>   present only when the record states a server field:
 *
 *       repeat:  u32 opcode          the register's `server = opcode:<n>`
 *                payload             by the field's register wire, below
 *       then:    u32 0
 *
 *   <trailer>          u32 client_length: the client section's size, its 0
 *                      included (1 for the empty section).
 *
 * So a record splits with no decoder: client = [0, client_length), server
 * section = [client_length, size - 4), absent when the two are equal. Every
 * record file has the trailer, `[default]` included; the smallest record is
 * five bytes (`0`, then `00 00 00 01`). The client section's last byte is
 * always 0; a reader may check it, and nothing else in the client section is
 * the server's to read.
 *
 * Fields are written ascending by opcode, each at most once; only the fields
 * the record states (rscache_band.h's presence rule: a field is stated or it
 * is absent, never inferred from its value).
 *
 * ## The server section's payloads
 *
 * All integers big-endian. The register's wire WIDTH does not reach this
 * format: every integer is 32 bits, so an id never has to fit a narrower
 * field and the reader needs only the field's kind.
 *
 *   wire u1, u2, u4   s32: the value. (A u1 or u2 field's value is 0..255 or
 *                     0..65535, as today's band; a u4 field may be any 32-bit
 *                     pattern, -1 included.)
 *   wire string       the bytes, then a 0 (the register's text, cp1252, no
 *                     interior 0).
 *   wire list         u32 tuple count, then each tuple's `type_count` elements
 *                     in `type =` order: an element whose type is `string` is
 *                     bytes then a 0, every other element an s32.
 *
 * A reader finds a field by its opcode in the register (the cache's own,
 * group `fields` below) and reads the payload by that field's wire kind; an
 * opcode the register does not declare makes the record unreadable (its
 * payload length is unknown).
 *
 * ## The server-only index
 *
 * Its pack file (tools/pack_revconfig_init.py writes `32_server.pack`) holds:
 *
 *   stamp        one file: the build's stamp, RSCache_PackStampWrite's text;
 *                its tag is TorirsPack_StampTag's (the wide set).
 *   client_ids   one file per config type of index 2, file id = the type's
 *                group id: `u32 count`, then `count` u32 record ids ascending,
 *                the type's records the server cache holds whose name is in a
 *                table a client output lists (the records the client cache
 *                also holds: the bound of the client's arrays). Replaces
 *                today's group 193.
 *   fields       one file per config type of index 2 that has a register,
 *                file id = the type's group id: `fields/<type>.ini`'s bytes,
 *                exactly the file the build read. RSCache_RegisterParse of
 *                those bytes is the register every band of the type was made
 *                with (the build checks each band against it), so a reader
 *                needs nothing beside the cache to read a server section.
 *   <ns> @ ...   a server-only name table (stat, category): a type of names
 *                with no record body; one file per name, file id = its id,
 *                the name's bytes (no terminator). Replaces today's groups
 *                128 + n.
 *
 *   scripts      when the layout packs scripts: file 0 is scripts.info's 8
 *                bytes, script.dat's own header (`i32 entry_count`, the ids
 *                the scripts index spans, empty slots of retired scripts
 *                included; `i32 compiler_version`, SSVM_COMPILER_VERSION:
 *                128, or 27 for a LostCity-era pack); file 1, present only
 *                when the compile wrote one, is script.dbg's text (the
 *                debugger's local names, `torirs-script-dbg 1`); file 2 is
 *                `u32 index`, the scripts index's number (below), so a
 *                reader needs no layout to find it.
 *
 * The index stores name hashes (the reference table's identifiers), so a
 * reader finds `stamp`, `client_ids`, `fields`, `scripts` and a table by
 * name, not by number.
 *
 * ## The scripts index
 *
 * The index whose pack file is `<[sources] scripts>/scripts.pack`, which
 * sscompile writes (33 on osrs243; tools/pack_revconfig_init.py adds the line
 * when the tree has compiled scripts): one group per script, group id = the
 * script id the compiler gave it (bytecode calls scripts by id), group name =
 * the script's name (`[opnpc1,hans]`; the index stores its hash), one file,
 * id 0: the script's body exactly as it sits in script.dat
 * (SSVM_ScriptEncode's bytes, which begin with the name). An id with no
 * script (a retired one) has no group. Together with `scripts` file 0 this is
 * everything script.dat and script.idx hold: script.idx's sizes are the
 * groups' file sizes, and the absent ids are its zeros.
 */

#include "torirspack_policy.h"

#include "rscache_band.h"
#include "rscache_packbuild.h"
#include "rscache_packrevconfig.h"
#include "rscache_register.h"

#include <stddef.h>
#include <stdint.h>

struct CP_Ctx;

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

/* ---- the server section -------------------------------------------------- */

/** An upper bound on TorirsPack_SectionEncode's output for `record`. */
uint32_t
TorirsPack_SectionBound(
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record);

/**
 * Write `record`'s stated band fields as a server section (above). Returns the
 * bytes written; 0 when the record states no field (it has no section).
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

/** The bytes after a record's two sections: `u32 client_length`. */
#define TORIRSPACK_RECORD_TRAILER 4u

/**
 * One record file: `client` (NULL for the empty section), then `section`
 * (`section_size` 0 for none), then the trailer, `u32 client_length` (the
 * client section's size, its 0 included). A client section must end with its
 * 0 (asserted). Returns an allocation of `*out_size` bytes.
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
 * `[0, *out_client_size)`, the server section the `*out_section_size` bytes
 * after it (0: none). 1, or 0 when the file is shorter than an empty record,
 * or the trailer names a length past the sections or one whose last byte is
 * not 0.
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

/* ---- the stamp ----------------------------------------------------------- */

/** The tag both caches carry: `wide=<types>` (sorted, space-separated; `all`;
 *  or nothing). Returns its length; `out_size` must hold it (asserted). */
uint32_t
TorirsPack_StampTag(
    const struct TorirsPack_Wide* wide,
    char* out,
    size_t out_size);

/** Write `<client_dir>/pack.stamp`. 1, or 0 with a message. */
int
TorirsPack_StampWriteClient(
    const char* client_dir,
    const struct RSCache_PackStamp* stamp);

/**
 * Read a client cache's stamp: `<dir>/pack.stamp` into `*stamp`, and the CRC
 * of the master index the cache's own reference tables make into
 * `*actual_crc`. 1, or 0 with a message.
 */
int
TorirsPack_StampReadClient(
    const char* client_dir,
    struct RSCache_PackStamp* stamp,
    uint32_t* actual_crc);

/** Read a server cache's stamp: the `stamp` group of its named index. 1, or 0
 *  with a message. */
int
TorirsPack_StampReadServer(
    const char* server_dir,
    struct RSCache_PackStamp* stamp);

/**
 * A named group of a dat2 cache: the first index (0..36) whose reference table
 * stores name hashes and lists a group whose hash is `name`'s. 1 with
 * `*out_index`, `*out_group`; 0 when there is none.
 */
struct RSCache_Dat2Disk;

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

/* ---- the server output --------------------------------------------------- */

/**
 * What the build gathers before it writes: per config type, every record's
 * client body and server section, and the type's `[default]`. Filled through
 * TorirsPack_ServerAddBody / AddBand (which cachepack's server sink calls,
 * TorirsPack_ServerCollect), then written by TorirsPack_ServerBuild.
 */
struct TorirsPack_Server;

/** For output `output` of `config` (its ordinal). */
struct TorirsPack_Server*
TorirsPack_ServerNew(
    const struct RSCache_PackRevConfig* config,
    int output);

void
TorirsPack_ServerFree(struct TorirsPack_Server* server);

/**
 * Say that `type`'s group holds two-section records (a config type): its
 * files are the gathered records. Every other type of the output is a name
 * table, which may not share an index with a records type. 1, or 0 when the
 * output has no such type. TorirsPack_ServerCollect declares cachepack's.
 */
int
TorirsPack_ServerDeclare(
    struct TorirsPack_Server* server,
    const char* type);

/** 1 when two registers say the same (where each was read from aside). */
int
TorirsPack_RegisterSame(
    const struct RSCache_Register* a,
    const struct RSCache_Register* b);

/**
 * `type`'s register, as text (`fields/<type>.ini`'s bytes): stored in the
 * `fields` group, and every band AddBand is handed for the type must have been
 * made with the register it parses to. At most once per type (asserted).
 * TorirsPack_ServerCollect reads it from the tree. 1, or 0 when the text is not
 * a usable register.
 */
int
TorirsPack_ServerAddRegister(
    struct TorirsPack_Server* server,
    const char* type,
    const char* text,
    uint32_t size);

/**
 * Pack the scripts sscompile wrote into `dir` (`[sources] scripts`): reads
 * scripts.info and script.dbg now; the blobs as the build writes them. 1, or 0
 * with a message when scripts.info is missing or malformed. At most once.
 */
int
TorirsPack_ServerScripts(
    struct TorirsPack_Server* server,
    const char* dir);

/** A record's client-format body. 1, or 0 when it does not end with its 0. */
int
TorirsPack_ServerAddBody(
    struct TorirsPack_Server* server,
    const char* type,
    uint32_t id,
    const char* name,
    const uint8_t* data,
    uint32_t size);

/** A record's band (`id` >= 0) or the type's `[default]` (`id` -1). 1, or 0
 *  when `reg` is not the type's register (TorirsPack_ServerAddRegister). */
int
TorirsPack_ServerAddBand(
    struct TorirsPack_Server* server,
    const char* type,
    int64_t id,
    const char* name,
    const struct RSCache_Register* reg,
    const struct RSCache_BandRecord* record);

/**
 * Gather every config type of the server output's index groups that cachepack
 * encodes, through cachepack's server sink (cp_server_pack_type): the same
 * merge, gates and encoders as today's server pack. `ctx` is cp_rev_open's.
 * 1, or 0 when a type failed (cachepack printed why) or the run left an
 * unresolved name, a membership error or a refused default.
 */
int
TorirsPack_ServerCollect(
    struct TorirsPack_Server* server,
    struct CP_Ctx* ctx);

/**
 * Write the server output into the empty directory `out_dir` through
 * RSCache_PackBuild, stamped with `stamp`. Every gathered record is checked
 * against the layout: its name must be a record of its type that the output
 * lists, at the same id. `*out_master_crc` is the server cache's own. 1, or 0
 * with `err`.
 */
int
TorirsPack_ServerBuild(
    struct TorirsPack_Server* server,
    const struct RSCache_PackStamp* stamp,
    const char* out_dir,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err);

#endif
