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
 *                      client-format body (a type with no encoder, a server-only
 *                      band, `[default]`) has NO client section: zero
 *                      bytes. That is not the body `0` (one byte), which is a
 *                      record whose client fields are all defaults (3,369 of
 *                      osrs243's idks, 8,103 varps): the server holds a client
 *                      record for that one and none for the other, so the two
 *                      must not share a spelling.
 *   <server section>   present only when the record states a server field:
 *
 *       repeat:  u32 opcode          the register's `server = opcode:<n>`
 *                payload             by the field's register wire, below
 *       then:    u32 0
 *
 *   <trailer>          u32 client_length: the client section's size, its 0
 *                      included (0 when there is none).
 *
 * So a record splits with no decoder: client = [0, client_length), server
 * section = [client_length, size - 4), absent when the two are equal. Every
 * record file has the trailer, `[default]` included; the smallest record is
 * four bytes (`00 00 00 00`: no client section, no server section). A client
 * section's last byte is always 0; a reader may check it, and nothing else in
 * the client section is the server's to read.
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
 *   names        one file: whose names the records are under -- a
 *                revision's own (`[sources] names = revision`: osrs1) or the
 *                tree's (TorirsPack_NamesEncode, torirspack_format.h).
 *   inputs       file 0: every file the build read, with its size, mtime and
 *                hash (torirsserver/torirs_pack_inputs.h); file 1, when the
 *                cache packs scripts: sscompile's `pack.manifest`, byte for
 *                byte. The server checks both against the content tree at
 *                boot (ToriRSServer_ServCacheInputsCheck).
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

#include "torirspack_format.h"
#include "torirspack_policy.h"

#include "rscache_band.h"
#include "rscache_packbuild.h"
#include "rscache_packrevconfig.h"
#include "rscache_register.h"

#include <stddef.h>
#include <stdint.h>

struct CP_Ctx;
struct CP_ReadSet;

/* The format's constants (TORIRSPACK_DEFAULT_RECORD, the group and file
 * names), the server section's codec, the record split, id lists, the register
 * comparison and the dat2 readers (TorirsPack_FindNamedGroup,
 * TorirsPack_GroupFiles*) are torirspack_format.h's: the game server reads
 * with them too. */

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

/** TorirsPack_StampLoadClient (torirspack_format.h), its refusal printed. */
int
TorirsPack_StampReadClient(
    const char* client_dir,
    struct RSCache_PackStamp* stamp,
    uint32_t* actual_crc);

/** TorirsPack_StampLoadServer, its refusal printed. */
int
TorirsPack_StampReadServer(
    const char* server_dir,
    struct RSCache_PackStamp* stamp);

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
 * The build service keeps its server between builds: Reset drops what one
 * build gave it (its groups, scripts, registers, the previous generation) and
 * keeps the types' gathered lists and the files laid out from them. The next
 * TorirsPack_ServerCollect takes those lists as the previous gathering (a type
 * whose unit is the same keeps its lists and is laid out no more, and its
 * records group is the previous generation's); a type it gathers again packs
 * only the records that moved, and a failure leaves the lists as they were.
 */
void
TorirsPack_ServerReset(struct TorirsPack_Server* server);

/** The layout is loaded again: the server is freed and its gathered lists
 *  kept by type name (NULL for a NULL server), for the next server to take
 *  (TorirsPack_ServerTake) as its held previous gathering. */
struct TorirsPack_Held*
TorirsPack_ServerRelease(struct TorirsPack_Server* server);

void
TorirsPack_ServerTake(
    struct TorirsPack_Server* server,
    struct TorirsPack_Held* held);

void
TorirsPack_HeldFree(struct TorirsPack_Held* held);

/** The script ids the compiler changed or removed in this build (the build
 *  service's): every other script's group of the scripts index is the
 *  previous generation's, inherited, not read. Copied. */
void
TorirsPack_ServerScriptsMoved(
    struct TorirsPack_Server* server,
    const int32_t* ids,
    int count);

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

/**
 * A named group of the output whose files the caller supplies (the
 * mapspawns index's, torirspack_mapspawns.h): `file_count` files, ids
 * ascending, borrowed until TorirsPack_ServerBuild returns. The build refuses
 * a group the output does not list. 1, or 0 when the ids do not ascend.
 */
int
TorirsPack_ServerGroup(
    struct TorirsPack_Server* server,
    const char* name,
    int file_count,
    const uint32_t* ids,
    const uint8_t* const* data,
    const uint32_t* sizes);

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
 * A following build (torirspack build --previous-*): the previous build's
 * gathering, written by TorirsPack_ServerGatheredWrite, read back by
 * TorirsPack_ServerCollect instead of gathering when it reads whole. The
 * caller says so only when nothing the gathering read has moved
 * (cachepack/cp_prevbuild.h). `path` is borrowed.
 */
void
TorirsPack_ServerGathered(
    struct TorirsPack_Server* server,
    const char* path);

/** 1 when TorirsPack_ServerCollect read the previous gathering back. */
int
TorirsPack_ServerGatheredReused(const struct TorirsPack_Server* server);

/**
 * A following build whose gathering moved (a record edited): the previous
 * build's gathering at `path`, type by type. TorirsPack_ServerCollect takes a
 * type's bodies, bands and default from it when the type's unit in
 * `ctx->prevbuild` (CP_UNIT_GROUP of table -2: its own reads, walk, lookups
 * and layout records, cp_incremental.h's CP_TypeRecord) is the same and
 * `common` (the gathering's reads no type owns) is; every type it gathers is
 * recorded, its unit kept and the reads no type owns added to `common_reads`,
 * which the caller keeps as the gathering's (table -2) index unit. Returns
 * the number of types taken (TorirsPack_ServerGatheredTaken). Borrowed.
 */
void
TorirsPack_ServerGatheredTypes(
    struct TorirsPack_Server* server,
    const char* path,
    int common,
    struct CP_ReadSet* common_reads);

/** How many types TorirsPack_ServerCollect took from the previous gathering. */
int
TorirsPack_ServerGatheredTaken(const struct TorirsPack_Server* server);

struct TorirsPackInputs;

/**
 * A following build: a script whose blob `inputs` (this build's input
 * manifest, TorirsPackInputs_SetPrevious) found as the previous build
 * recorded it keeps its compressed group from the server cache in
 * `previous_server` instead of being read and compressed again. Both are
 * borrowed until TorirsPack_ServerBuild returns.
 */
void
TorirsPack_ServerReuseScripts(
    struct TorirsPack_Server* server,
    const struct TorirsPackInputs* inputs,
    const char* previous_server);

/** What TorirsPack_ServerCollect gathered (every type's bodies, bands and
 *  default), for the next build. 1, or 0 on an I/O failure. */
int
TorirsPack_ServerGatheredWrite(
    const struct TorirsPack_Server* server,
    const char* path);

/** The bytes TorirsPack_ServerGatheredWrite writes, into memory (server:content's):
 *  the build service keeps its gathering there between builds. */
void
TorirsPack_ServerGatheredBytes(
    const struct TorirsPack_Server* server,
    uint8_t** out_data,
    size_t* out_size);

/** The previous gathering is these bytes (TorirsPack_ServerGatheredBytes'),
 *  not the file TorirsPack_ServerGathered / _ServerGatheredTypes name (they
 *  still say whether it is read whole or type by type). Borrowed until
 *  TorirsPack_ServerCollect returns. */
void
TorirsPack_ServerGatheredFromBytes(
    struct TorirsPack_Server* server,
    const uint8_t* data,
    size_t size);

/**
 * Write the server output into the empty directory `out_dir` through
 * RSCache_PackBuild, stamped with `stamp`. Every gathered record is checked
 * against the layout: its name must be a record of its type that the output
 * lists, at the same id. `*out_master_crc` is the server cache's own. 1, or 0
 * with `err`.
 */
/** The development store's partial build: the previous generation's server
 *  half; a group it holds byte for byte (by CRC and version) is entered in the
 *  reference table and not written. 1, or 0 when it does not open. */
int
TorirsPack_ServerPrevious(
    struct TorirsPack_Server* server,
    const char* previous_dir);

/** The development store's partial build: the indexes in `mask` (one bit per
 *  index id) are not written; the previous generation's stand. */
void
TorirsPack_ServerSkipIndexes(
    struct TorirsPack_Server* server,
    uint64_t mask);

int
TorirsPack_ServerBuild(
    struct TorirsPack_Server* server,
    const struct RSCache_PackStamp* stamp,
    const char* out_dir,
    uint32_t* out_master_crc,
    struct RSCache_PackRevError* err);

#endif
