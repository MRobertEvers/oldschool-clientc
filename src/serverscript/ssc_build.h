#ifndef SRC_SERVERSCRIPT_SSC_BUILD_H
#define SRC_SERVERSCRIPT_SSC_BUILD_H

/*
 * The incremental script pack build. docs/serverpack.md is the design note;
 * this is the contract.
 *
 * A UNIT is one `.rs2` file. What it compiled to depends on exactly three
 * things, and the build keeps all three per unit in `<out>/ssc.state`:
 *
 *   - its own text (size, mtime and a 64-bit content hash);
 *   - every question it asked while compiling — each symbol-table lookup and
 *     each script name it called, with a digest of the answer it got;
 *   - the compiler and the build's configuration (roots, packs).
 *
 * A build re-reads the tree's mtimes, re-asks every recorded question against
 * the new tables, and compiles only the units whose text or answers moved.
 * Everything else is reused byte for byte. A unit that changed one proc's
 * signature therefore recompiles exactly the units that call that proc.
 *
 * Script ids are stable: a name keeps the id it was first given for as long as
 * the state file lives, a new name takes the next unused id, and a removed
 * script leaves an empty slot behind rather than handing its id to someone
 * else. A build with no state numbers the tree in the order the old compiler
 * did, so its output is byte-identical to a non-incremental compile.
 *
 * Every build writes `<out>/pack.manifest` (what the server checks staleness
 * against, and what a hot reload diffs) and `<out>/pack.log` (one line per
 * unit and why), and the scripts as blobs (SSC_BlobsWrite, below).
 */

#include "ssc.h"

#include <stdint.h>

/** Where a build's printed lines go: `to_stderr` 0 for what sscompile prints
 *  on stdout, 1 for stderr. `text` holds whole lines. */
typedef void (*SSC_Say)(void* say_context, int to_stderr, const char* text);

/** Loads the build's symbol table into `symbols`. Returns 0 on failure, having
 *  said why. Called at most once, and only when something needs compiling
 *  (and again by a resident build when a symbol input moved). */
typedef int (*SSC_SymbolLoader)(void* context, struct SSC_Symbols* symbols, SSC_Say say, void* say_context);

struct SSC_BuildOptions
{
    /** Where script.dat, script.idx, pack.manifest, pack.log and ssc.state go. */
    const char* out;
    /** The tree root manifest paths are written relative to (`--content-root`). */
    const char* content_root;
    /** Source roots and excluded subtrees, as SSC_CompileRoots takes them. */
    const struct SSC_SourceRoot* roots;
    int root_count;
    const char* const* excludes;
    int exclude_count;
    /** `--sources`: compile exactly these .rs2 files (absolute, or relative to
     *  the working directory), no directory walk; `roots` is then unused.
     *  A pack revconfig that names every script it packs (docs/PACK_REVCONFIG.md,
     *  "Nothing inherits") hands its list here. */
    const char* const* source_files;
    int source_file_count;
    /** Everything about the configuration that is not a file the build reads:
     *  the pack directory list, the compiler version. A
     *  different value recompiles every unit (and keeps the ids). */
    uint64_t config_key;

    SSC_SymbolLoader load_symbols;
    void* load_context;

    /** Recompile every unit, keeping the ids. */
    int full;
    /** Trust no size and mtime (the racy rule's one hole: other bytes of the
     *  same size under an identical full-resolution mtime): hash every source
     *  and input, and read every blob to compare. */
    int verify_content;
    /** Forget the ids too: number the tree afresh, as the old compiler did. */
    int renumber;
    /** Print every unit's line, not only the ones that compiled. */
    int verbose;
    /** Print why this one file is (or is not) stale, change nothing, return. */
    const char* explain;
    /** Decide what would compile and print it; change nothing. */
    int dry_run;
    /** `--unchanged-stamp <file>` (NULL: none): after a build that succeeded,
     *  every file and folder it read, in tools/unchanged_stamp.py's format,
     *  headed by `stamp_argv` (the arguments before the flag), so a caller
     *  (torirspack submit) can tell in C that compiling again would change
     *  nothing. */
    const char* unchanged_stamp;
    const char* const* stamp_argv;
    int stamp_argc;
};

/*
 * The scripts as blobs, beside script.dat (docs/PACK_REVCONFIG.md, "Scripts"):
 * what the server's packer (src/torirspack) packs into the server cache's
 * scripts index. Every build writes them; script.dat and script.idx are
 * unchanged by them.
 *
 *   <out>/blobs/<id>      one compiled script: its body bytes exactly as they
 *                         sit in script.dat (SSVM_ScriptEncode's). Named by
 *                         the decimal script id, not the name: names hold `:`
 *                         (`[if_button,tanner:tanning_a_1]`), which Windows
 *                         refuses in a file name, and differ in case alone on
 *                         file systems that fold it.
 *   <out>/scripts.pack    the scripts index's pack file: comment lines, then
 *                         `<id> = <name>` per script, ascending, every id
 *                         pinned (bytecode calls a script by id, so the
 *                         compiler owns them). The name is spelled exactly as
 *                         declared, brackets and commas included: a pack-file
 *                         name may hold anything but whitespace, `=`, `@` and
 *                         `;`, and a script name that holds one of those is
 *                         refused here rather than respelled.
 *   <out>/scripts.info    8 bytes, script.dat's own header: i32 entry_count
 *                         (ids, the empty slots of retired scripts included),
 *                         i32 compiler_version (SSVM_COMPILER_VERSION).
 *
 * A blob is rewritten only when its bytes changed; a numbered blob of a script
 * that no longer exists is removed. The pack file and the info are rewritten
 * only when their text changes.
 *
 * Whether the bytes changed is asked of the file, unless the caller vouches
 * for it: a script whose `written_before` is set (the previous build wrote a
 * blob with this script's hash under this id: its state says so) is not read
 * when the directory lists its file exactly as `<out>/blobs.stat` recorded it
 * after that build (size and full-resolution mtime, compared for inequality)
 * and that mtime was safely older than the recording (the racy rule: 2 s, a
 * coarse file system's tick). That is the test sscompile makes of its sources,
 * and it keeps an edit of one script from opening all 57,000 blobs to compare
 * them: a fraction of a second on Linux, and minutes on Windows whenever the
 * virus scanner's verdicts have aged out (3.8 ms a blob, measured 2026-12-13).
 */
#define SSC_BLOB_DIR "blobs"
#define SSC_BLOB_PACK "scripts.pack"
#define SSC_BLOB_INFO "scripts.info"

struct SSC_BlobScript
{
    int32_t id;
    const char* name;
    const uint8_t* bytes;
    uint32_t length;
    /* 1: the previous build wrote exactly these bytes as blobs/<id> (above). */
    int written_before;
};

struct SSC_BlobStats
{
    int written;
    int unchanged; /* trusted ones included */
    int trusted;   /* unchanged without being read (written_before, listed) */
    int removed;
};

/** Write the blobs above into `out` for `scripts` (`count` of them, ascending
 *  by id, each with bytes), and blobs.stat after them. `trust`: 1 to take a
 *  vouched blob blobs.stat states as it lists (above), 0 to read every blob.
 *  1, or 0
 *  having printed why (a file that cannot be written, a name the pack file
 *  cannot spell, ids out of order). */
int
SSC_BlobsWrite(
    const char* out,
    const struct SSC_BlobScript* scripts,
    int count,
    int32_t entry_count,
    int32_t compiler_version,
    int trust,
    struct SSC_BlobStats* stats);

/** 1 when a script name can be a pack-file name as it is. */
int
SSC_BlobNameOk(const char* name);

/** Returns 0 on success; 1 on a compile error; 2 on a usage or I/O error. */
int
SSC_BuildPack(const struct SSC_BuildOptions* options);

/** A hash of the running executable's bytes, for `config_key`: a rebuilt
 *  compiler is a different compiler. 0 when the executable cannot be read. */
uint64_t
SSC_BuildExecutableHash(const char* argv0);

/** The content hash of a file (ssc_hash_bytes), or 0 with `*ok` cleared. */
uint64_t
SSC_BuildFileHash(
    const char* path,
    int* ok);

/*
 * The configuration (ssc_service.c): what the command line and the resident
 * service are told, parsed once into SSC_BuildOptions (the script list read,
 * the default packs found, the symbol loader, the configuration key). Owns
 * every string the options point at.
 */
struct SSC_ServiceConfig;
struct SSC_ServiceResult;
struct SSC_Service;
struct SSC_BuildConfig;

/** NULL with `why` (one sentence, no "sscompile: " prefix). */
struct SSC_BuildConfig*
SSC_BuildConfigParse(
    const struct SSC_ServiceConfig* config,
    char* why,
    size_t why_size);

/** The options; the caller may set the flags (full, verbose, ...). */
struct SSC_BuildOptions*
SSC_BuildConfigOptions(struct SSC_BuildConfig* config);

/** What it was parsed from (to parse again when the script list moves). */
const struct SSC_ServiceConfig*
SSC_BuildConfigGiven(const struct SSC_BuildConfig* config);

/** The `.constant` files a script list's world folders hold (their stamps are
 *  part of the configuration key). */
const char* const*
SSC_BuildConfigConstantFiles(
    const struct SSC_BuildConfig* config,
    int* out_count);

void
SSC_BuildConfigFree(struct SSC_BuildConfig* config);

/** The functions above, as the resident build calls them (so ssc_build.c
 *  links without ssc_service.c where nothing opens a service). */
struct SSC_BuildConfigCalls
{
    struct SSC_BuildConfig* (*parse)(const struct SSC_ServiceConfig* config, char* why, size_t why_size);
    struct SSC_BuildOptions* (*options)(struct SSC_BuildConfig* config);
    const struct SSC_ServiceConfig* (*given)(const struct SSC_BuildConfig* config);
    void (*free)(struct SSC_BuildConfig* config);
};

/** The resident build's open (ssc_build.c): takes `config`. */
struct SSC_Service*
SSC_ResidentOpen(
    struct SSC_BuildConfig* config,
    const struct SSC_BuildConfigCalls* calls,
    uint32_t flags,
    const struct SSC_ServiceResult** out_result);

/** A result saying only that the configuration did not parse (for an open
 *  that returns NULL); SSC_ServiceResultRelease frees it. */
const struct SSC_ServiceResult*
SSC_ResidentFailure(
    int status,
    const char* why);

#endif
