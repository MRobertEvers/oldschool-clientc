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
 *   torirs-server-cache-inputs 3
 *   spawns <dir> | -            [sources] spawns, relative to the content root
 *   blobs <dir> | -             the scripts' blob directory, a <path> (below)
 *   root <..[/..]>              optional (TorirsPackInputs_SetRoot): the tree the
 *                               content root sits in, as the way up to it
 *   walk <dir>... | -           optional (TorirsPackInputs_SetWalk): the
 *                               directories walked in place of the tree's
 *                               server-pack inputs, relative to the content root;
 *                               `-` (TorirsPackInputs_SetListed): none, every
 *                               input is a file a world's lists name (or the
 *                               layout reached) and the lists are inputs, so a
 *                               new file is built only through a changed list
 *   input <size> <hash> <path>
 *
 * `input` lines are sorted by path, each path once. <path> is relative to the
 * content root the build read, or absolute (it starts with `/`, or a drive
 * letter and `:`) when the file was outside it: sscompile's output usually
 * is. With a `root` line, a file outside the content root but under the root
 * is spelled through it (`../../server/scripts/osrs243/areas/x.spawn` for a content
 * root of `assets/osrs1`), so a package that stages the tree as it is boots
 * fresh wherever it is unpacked. <hash> is 16 hex digits of ssc_hash_bytes over the file's bytes
 * (SSC_HASH_SEED), the hash sscompile's and cachepack's own manifests use.
 * <mtime_ns> only lets a check skip reading a file whose size and mtime are
 * both unchanged; a file whose mtime moved is hashed, and only its bytes say
 * whether it changed.
 *
 * What the build lists (TorirsPackInputs_AddWalks, then each AddFile):
 *   - the record sources and name tables in the tree: RSCache_ServerPackInputs,
 *     less what TorirsPackInputs_IsCacheInput leaves out (configs/, fields/,
 *     pack/, interfaces/'s .compack files, server/scripts' config files): the
 *     same set, by the same function, as
 *     today's server pack's fingerprint and manifest, since the server output's
 *     records are gathered by the same cachepack code;
 *   - every `.spawn` file under the spawns directory (ToriRSSpawnText_Walk, the
 *     walk the mapspawns index is built by);
 *   - every file in the blobs directory (one compiled script each);
 *   - the files the caller adds: the pack revconfig, its includes, every pack
 *     file and name table it reached (RSCache_PackRevConfig.files, which
 *     include sscompile's `scripts.pack`), `scripts.info` and `script.dbg`.
 *
 * The check: every `input` is stat'd; a missing one is `removed`, one whose
 * bytes differ `edited`. Then the walks above are made again over the content
 * tree with the manifest's spawns, blobs and walk lines; a file no `input`
 * line names is `new`. A file the caller added from outside those walks (a
 * revconfig outside pack/) is held to its bytes; a new one there cannot be
 * found, and needs a line in a file that is listed to be read at all.
 *
 * libc, rscache (RSCache_ServerPackInputs) and torirs_spawn_text only: the
 * server and torirspack both link it.
 */

#include <stddef.h>
#include <stdint.h>

/* No mtime and no absolute path: two builds of one commit, in two checkouts
 * at two times, write the same bytes, so the server cache's master index CRC
 * is the content's and not the build's. Version 3 has no `lanes` line; an
 * older manifest is refused, and the cache rebuilt. */
#define TORIRS_PACK_INPUTS_HEADER "torirs-server-cache-inputs 3"

/*
 * The mtimes, beside the cache and outside its indexed groups: the file
 * `inputs.stat` in the server cache's directory, written by the build that
 * wrote the cache. A hint only. An input whose size and mtime match its line
 * here is not read at boot; any other is hashed, and only its bytes say
 * whether it changed. Absent or stale, every input it does not vouch for is
 * hashed, and the boot line says how many.
 *
 *   torirs-server-cache-stat 1
 *   built <ns>                         when the build began looking at inputs
 *   stat <size> <mtime_ns> <path>      sorted by path, each path once
 *
 * mtime_ns is full resolution (TorirsPackInputs_FileMtime). A line whose
 * mtime is not TORIRS_PACK_INPUTS_RACY_NS older than `built` (racy: saved in
 * the tick the build read it), or -1 (sscompile's smudge), vouches for
 * nothing; nor does any line of a file without `built`.
 */
#define TORIRS_PACK_INPUTS_STAT_HEADER "torirs-server-cache-stat 1"
#define TORIRS_PACK_INPUTS_STAT_FILE "inputs.stat"

/*
 * The copy of sscompile's pack.manifest the server cache stores (the `inputs`
 * group's file 1): what the boot check reads of it and nothing that varies
 * from build to build. Kept: `root`, `exclude`, `output`, and every
 * `input` and `unit` as `<kind> <size> <hash> <path>`. Dropped: `config` (the
 * compiler's build key: it moves with every compiler commit, even one whose
 * output is byte for byte the same), `generation` (a count of this checkout's
 * compiles), the mtimes (to inputs.stat) and the revisions (`unit` and
 * `script` revs count the checkout's edits). The check never read `config` or
 * a revision; a changed compiler that changes the scripts changes their
 * bytes, which the scripts group and `output` lines carry.
 */
#define TORIRS_SCRIPT_PACK_STORED_HEADER "torirs-script-pack-stored 1"

/* ---- writing (torirspack) ------------------------------------------------- */

struct TorirsPackInputs;

/** A manifest of files read under `content_dir` (the build's content root). */
struct TorirsPackInputs*
TorirsPackInputs_New(const char* content_dir);

void
TorirsPackInputs_Free(struct TorirsPackInputs* inputs);

/** The `walk -` line: a listed build walks nothing (see the format above). */
#define TORIRS_PACK_INPUTS_LISTED "-"

/** Nothing is walked, at the build or at the check: the caller adds every
 *  input (TorirsPackInputs_AddFile), the lists among them. */
void
TorirsPackInputs_SetListed(struct TorirsPackInputs* inputs);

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

/** A directory outside the content root whose files are listed by their
 *  absolute paths instead of being refused: an editor session's compiled
 *  scripts (torirspack build --scripts-dir), which never enter the tree. A
 *  cache built so names this machine's folder and is fresh only here, which
 *  is all a session's pair is for. */
void
TorirsPackInputs_SetOutside(
    struct TorirsPackInputs* inputs,
    const char* dir);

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

/**
 * The previous build's server cache, for a build that follows it (torirspack
 * build --previous-server): `manifest` is that cache's input manifest (its
 * `inputs` group's file 0, `length` bytes) and `previous_cache_dir` holds its
 * inputs.stat. An input the stat file vouches for (same size and mtime) and
 * the manifest lists at that size takes the manifest's hash and is not read:
 * the rule the server's boot check already applies to the same two files.
 * Before any file is added.
 */
void
TorirsPackInputs_SetPrevious(
    struct TorirsPackInputs* inputs,
    const char* manifest,
    size_t length,
    const char* previous_cache_dir);

/** 1 when `path` (any spelling of a path AddFile was given) took the previous
 *  build's hash: its size and mtime are what that build recorded
 *  (TorirsPackInputs_SetPrevious), so that build read the same bytes. */
int
TorirsPackInputs_Vouched(
    const struct TorirsPackInputs* inputs,
    const char* path);

/** One file the build reads, by any path that reaches it: hashed now (or
 *  vouched for by the previous build, above). 1, or 0 when it cannot be read
 *  (nothing is listed). */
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
 *  it is also 0-terminated). NULL, having said which, when an input is
 *  outside the content root and no `root` (TorirsPackInputs_SetRoot) reaches
 *  it: an absolute path would make the cache depend on where it was built,
 *  and a cache another machine checks would name a file it cannot have. */
char*
TorirsPackInputs_Text(
    struct TorirsPackInputs* inputs,
    size_t* out_length);

/** inputs.stat's text (malloc'd, 0-terminated): every input's size and mtime
 *  as the build saw them, and those of every `input` and `unit` line of
 *  `script_manifest` (sscompile's pack.manifest, `script_size` bytes; size 0
 *  for none). After TorirsPackInputs_Text. */
char*
TorirsPackInputs_StatText(
    struct TorirsPackInputs* inputs,
    const char* script_manifest,
    size_t script_size,
    size_t* out_length);

/** sscompile's pack.manifest (`size` bytes) as the cache stores it
 *  (TORIRS_SCRIPT_PACK_STORED_HEADER; malloc'd, 0-terminated). NULL when
 *  `text` is not a script pack manifest. */
char*
TorirsPackInputs_ScriptManifestStored(
    const char* text,
    size_t size,
    size_t* out_length);

/* ---- the mtime hints (inputs.stat) ------------------------------------------ */

struct TorirsPackInputsStatEntry;

/** inputs.stat as read, and what the check did with it. */
/* The racy rule's margin (git's racy-clean problem): a hint whose mtime is not
 * this much older than its build's `built` is not trusted, since a file can
 * change again within one timestamp tick (whole seconds on some file systems;
 * 2 s on FAT/exFAT). Every mtime is compared for inequality, never "newer
 * than": a checkout of an older version moves it backwards. */
#define TORIRS_PACK_INPUTS_RACY_NS 2000000000LL

struct stat;

/** `path`'s mtime at full resolution, ns since 1970 (`info`, its stat(),
 *  on POSIX; the FILETIME on Windows, where st_mtime is whole seconds): the
 *  mtime every manifest and inputs.stat states. */
long long
TorirsPackInputs_FileMtime(
    const char* path,
    const struct stat* info);

struct TorirsPackInputsStat
{
    /* 1 when the file was there and read; 0 when absent or not a stat file
     * (`why` says which). */
    int present;
    char why[160];
    /* `built <ns>`: when the build that wrote it began looking at its inputs;
     * 0 when the file states none (every hint is then racy). */
    long long built;
    struct TorirsPackInputsStatEntry* entries;
    int count;
    int32_t* slots;
    uint32_t slot_mask;
    /* Filled by the checks: inputs looked at, inputs whose bytes were read
     * (no hint, or the hint no longer held), and how many bytes. */
    int checked;
    int hashed;
    long long hashed_bytes;
};

/** Reads `<server cache dir>/inputs.stat` into `stat`. Absent is not an
 *  error: `stat->present` is 0 and every input will be hashed. */
void
TorirsPackInputsStat_Load(
    struct TorirsPackInputsStat* stat,
    const char* cache_dir);

/** 1 and `*out_mtime` when the stat file vouches for `path` at `size`. */
int
TorirsPackInputsStat_Hint(
    const struct TorirsPackInputsStat* stat,
    const char* path,
    long long size,
    long long* out_mtime);

/** 1 when entry `index` of `stat` still vouches for its file under
 *  `content_dir` (same size and mtime, not racy). Safe to ask from several
 *  threads at once. */
int
TorirsPackInputsStat_Holds(
    const struct TorirsPackInputsStat* stat,
    const char* content_dir,
    int index);

/** Entry `index`'s size and mtime as inputs.stat states them (an mtime < 0:
 *  none; TorirsPackInputsStat_Holds' racy rule is the caller's then). */
void
TorirsPackInputsStat_Stated(
    const struct TorirsPackInputsStat* stat,
    int index,
    long long* size,
    long long* mtime);

/** Entry `index`'s path as inputs.stat spells it (relative to the content
 *  tree, or whole for an input outside it: the compiled scripts). */
const char*
TorirsPackInputsStat_Path(
    const struct TorirsPackInputsStat* hints,
    int index);

void
TorirsPackInputsStat_Free(struct TorirsPackInputsStat* stat);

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
    struct TorirsPackInputsStat* hints,
    TorirsPackInputsReport report,
    void* user,
    char* why,
    size_t why_size);

#endif
