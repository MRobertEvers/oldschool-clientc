#ifndef TORIRS_PACK_INPUTS_H
#define TORIRS_PACK_INPUTS_H

/*
 * The server cache's input manifest: every file `torirspack build` read to
 * write a server cache, and the check a server booting from that cache
 * (TORIRSSERVER_SERVER_CACHE) makes of it against the content tree. The
 * packer writes it into the cache's `inputs` group (torirspack_format.h); the
 * server reads it back from there (torirs_server_packcheck.c). This module is
 * the format and both ends of it, so the two cannot disagree about a line.
 *
 * The text, one line each, ending `\n`:
 *
 *   torirs-server-cache-inputs 1
 *   lanes <lane>... | -         the lanes the build composed ([sources] lanes)
 *   spawns <dir> | -            [sources] spawns, relative to the content root
 *   blobs <dir> | -             the scripts' blob directory, a <path> (below)
 *   root <..[/..]>              optional (TorirsPackInputs_SetRoot): the tree the
 *                               content root sits in, as the way up to it
 *   walk <dir>...               optional (TorirsPackInputs_SetWalk): the
 *                               directories walked in place of the tree's
 *                               server-pack inputs, relative to the content root
 *   input <size> <mtime_ns> <hash> <path>
 *
 * `input` lines are sorted by path, each path once. <path> is relative to the
 * content root the build read, or absolute (it starts with `/`, or a drive
 * letter and `:`) when the file was outside it: sscompile's output usually
 * is. With a `root` line, a file outside the content root but under the root
 * is spelled through it (`../../ported/osrs1/configs/x.spawn` for a content
 * root of `assets/osrs1`), so a package that stages the tree as it is boots
 * fresh wherever it is unpacked. <hash> is 16 hex digits of ssc_hash_bytes over the file's bytes
 * (SSC_HASH_SEED), the hash sscompile's and cachepack's own manifests use.
 * <mtime_ns> only lets a check skip reading a file whose size and mtime are
 * both unchanged; a file whose mtime moved is hashed, and only its bytes say
 * whether it changed.
 *
 * What the build lists (TorirsPackInputs_AddWalks, then each AddFile):
 *   - the record sources and name tables in the tree: RSCache_ServerPackInputs
 *     over the build's lanes, less what TorirsPackInputs_IsCacheInput leaves
 *     out (configs/, fields/, pack/, interfaces/'s
 *     .compack files, server/scripts' config files, ported/<lane>/configs for
 *     each lane, ported/<any>/pack): the same set, by the same function, as
 *     today's server pack's fingerprint and manifest, since the server output's
 *     records are gathered by the same cachepack code;
 *   - every `.spawn` file under the spawns directory (ToriRSSpawnText_Walk, the
 *     walk the mapspawns index is built by; a lane's are under its configs);
 *   - every file in the blobs directory (one compiled script each);
 *   - the files the caller adds: the pack revconfig, its includes, every pack
 *     file and name table it reached (RSCache_PackRevConfig.files, which
 *     include sscompile's `scripts.pack`), `scripts.info` and `script.dbg`.
 *
 * The check: every `input` is stat'd; a missing one is `removed`, one whose
 * bytes differ `edited`. Then the walks above are made again over the content
 * tree with the manifest's lanes, spawns and blobs lines; a file no `input`
 * line names is `new`. A file the caller added from outside those walks (a
 * revconfig outside pack/) is held to its bytes; a new one there cannot be
 * found, and needs a line in a file that is listed to be read at all.
 *
 * libc, rscache (RSCache_ServerPackInputs) and torirs_spawn_text only: the
 * server and torirspack both link it.
 */

#include <stddef.h>
#include <stdint.h>

#define TORIRS_PACK_INPUTS_HEADER "torirs-server-cache-inputs 1"
#define TORIRS_PACK_INPUTS_LANES_MAX 16

/* ---- writing (torirspack) ------------------------------------------------- */

struct TorirsPackInputs;

/** A manifest of files read under `content_dir` (the build's content root). */
struct TorirsPackInputs*
TorirsPackInputs_New(const char* content_dir);

void
TorirsPackInputs_Free(struct TorirsPackInputs* inputs);

/** The build's lanes, in its order; at most TORIRS_PACK_INPUTS_LANES_MAX. */
void
TorirsPackInputs_SetLanes(
    struct TorirsPackInputs* inputs,
    const char* const* lanes,
    int lane_count);

/** `[sources] spawns`, relative to the content root. */
void
TorirsPackInputs_SetSpawns(
    struct TorirsPackInputs* inputs,
    const char* spawns_dir);

/** Is `dir` a strict ancestor of `path` (both made canonical, links not
 *  followed)? */
int
TorirsPackInputs_IsAncestor(
    const char* dir,
    const char* path);

/** The tree the content root sits in (an ancestor of it, strictly): a file
 *  under it but not under the content root is spelled relative, through
 *  `..` (the `root` line). Before any file is added. */
void
TorirsPackInputs_SetRoot(
    struct TorirsPackInputs* inputs,
    const char* root_dir);

/** The scripts' blob directory (`<[sources] scripts>/blobs`), as a path. */
/** A directory, relative to the content root, walked (every file in it,
 *  recursively) in place of the tree's server-pack inputs
 *  (RSCache_ServerPackInputs): a revision that keeps its own names in
 *  pack/<rev>/ and configs/<rev>/ reads nothing else of the tree's. Repeatable;
 *  before AddWalks. */
void
TorirsPackInputs_SetWalk(
    struct TorirsPackInputs* inputs,
    const char* dir);

void
TorirsPackInputs_SetBlobs(
    struct TorirsPackInputs* inputs,
    const char* blobs_dir);

/** One file the build reads, by any path that reaches it: hashed now. 1, or 0
 *  when it cannot be read (nothing is listed). */
int
TorirsPackInputs_AddFile(
    struct TorirsPackInputs* inputs,
    const char* path);

/** Every file of the walks the check repeats (above), each hashed now. Call
 *  after the Set* calls. Returns the files added. */
int
TorirsPackInputs_AddWalks(struct TorirsPackInputs* inputs);

/**
 * Whether a file the tree walks reach is an input of the server cache: 1,
 * or 0 for the files that sit among the inputs but build nothing -- the
 * server revconfig (`server_revconfig_<rev>.ini` beside the pack revconfig,
 * torirs_server_revconfig.h), whose rules the server reads at boot. The
 * one definition torirspack's manifest and the server's freshness check
 * both apply (rscache's walk knows no server file). `path` is relative or
 * absolute; only its last component is read.
 */
int
TorirsPackInputs_IsCacheInput(const char* path);

/** The manifest's text (malloc'd, `*out_length` bytes, no terminator counted;
 *  it is also 0-terminated). */
char*
TorirsPackInputs_Text(
    struct TorirsPackInputs* inputs,
    size_t* out_length);

/* ---- checking (the server) ------------------------------------------------ */

/** "edited", "removed" or "new", and the input's path as the manifest spells
 *  it (or, for a new file, as it would). */
typedef void (*TorirsPackInputsReport)(
    void* user,
    const char* what,
    const char* path);

/**
 * Check manifest `text` (`length` bytes) against the content tree at
 * `content_dir`, calling `report` once per difference: every edited and
 * removed input in path order, then every new file. Returns the number of
 * differences, or -1 when `text` is not a manifest (why in `why`).
 */
int
TorirsPackInputs_Check(
    const char* text,
    size_t length,
    const char* content_dir,
    TorirsPackInputsReport report,
    void* user,
    char* why,
    size_t why_size);

#endif
