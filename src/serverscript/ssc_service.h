#ifndef SRC_SERVERSCRIPT_SSC_SERVICE_H
#define SRC_SERVERSCRIPT_SSC_SERVICE_H

/*
 * The script compiler, resident: the incremental pack build of ssc_build.h
 * kept open in memory between builds, so that compiling one edited file costs
 * that file (and whatever really depends on what it changed), not a process
 * start, a symbol load, a walk of the tree and a rewrite of every output.
 *
 * The caller is the build service (`torirspack serve`, src/torirspack): it
 * opens a handle once per service start, asks it to build on every request
 * with the files the editor server says changed, packs what the answer lists
 * into the generation, and closes it at exit. The command-line `sscompile` is
 * the same code: open, write the outputs, close (ssc_main.c).
 *
 * WHAT A BUILD IS EQUAL TO. After any sequence of builds on a handle, its
 * scripts (id, name, bytes) and its manifest text (SSC_ServiceManifestText)
 * are byte for byte what `sscompile` writes on the same tree with the same
 * state history: the same ids (a name keeps the id it was first given; a new
 * name takes the next unused id; a removed one leaves its id retired), the same
 * per-script and per-unit revisions, the same `generation` row. Whether the
 * handle compiled everything it had to is checked against a compile of every
 * unit from its source (`sscompile --full` on the handle's saved state: the
 * ids kept, nothing reused): test-ssc-service.
 *
 * WHAT A BUILD TOUCHES. The listed files and nothing else on disk: each listed
 * `.rs2` is read (and its declarations scanned); a listed symbol input (a
 * `.pack`, `.constant`, `.dbtable`, `.varp`, `.compack` the symbol table was
 * loaded from, or one where the loader looks) reloads the symbol table; the
 * world's script list (`script.packsources`) re-reads the set of units. A unit is
 * recompiled when it is listed, or when an answer it recorded while compiling
 * moved: a script it calls changed id or signature (added, removed, renamed,
 * re-declared), or a symbol it read changed. Nothing walks the tree except an
 * open and a build with SSC_SERVICE_CATCH_UP.
 *
 * WHAT A BUILD WRITES. Nothing, except SSC_ServiceSave. The answer is in
 * memory (SSC_ServiceResult), borrowed from the handle until its next call.
 *
 * A FAILED BUILD (a compile error, a duplicate name, a listed source that does
 * not read) changes nothing: the handle is exactly as it was before the call,
 * and the next build is answered against that state, so "syntax error, Submit,
 * fix, Submit" ends where a single good Submit would have.
 *
 * All state is inside the handle: no globals are left set between calls, and
 * any number of handles may be opened and closed in one process. One handle is
 * used by one thread at a time; two handles are not used from two threads at
 * once (the symbol table's sort is not reentrant).
 */

#include <stddef.h>
#include <stdint.h>

struct SSC_Service;

/*
 * What to compile, said exactly as the command line says it (ssc_main.c's
 * options; docs/PACK_REVCONFIG.md). `torirspack submit` today passes
 *   --sources <content>/pack/<world>/script.packsources --out <state dir>
 *   --pack <content>/pack/<rev> --pack <content>/configs/<rev>
 *   [--pack <content>/<root>]... --content-root <content>
 * and that is what a service opens with.
 */
struct SSC_ServiceConfig
{
    /** The content tree (`--content-root`): manifest rows and the `changed`
     *  paths of a build are relative to it. Required. */
    const char* content_root;
    /** `--sources`: the world's script list. Exactly one of this and `src`. */
    const char* sources_list;
    /** `--src`: one directory of sources, walked. */
    const char* src;
    /** `--pack`, in order; none: the tree's pack/<rev> and configs/<rev>. */
    const char* const* packs;
    int pack_count;
    /** `--component-root`, in order. */
    const char* const* component_roots;
    int component_root_count;
    /** `--constants`; NULL: `src` (or the list's first directory). */
    const char* constants;
    /** The folder holding the build's state between service runs (`ssc.state`,
     *  what `--out` is to sscompile; SSC_ServiceSave writes there, and writes
     *  the command line's outputs there when asked to). Required. Open reads
     *  the state found there; none, or one from another compiler or another
     *  configuration, is a build from nothing (ids kept when they read). */
    const char* state_dir;
    /**
     * The file whose bytes ARE the compiler's identity, hashed into the
     * manifest's `config` row and the state's key (sscompile hashes its own
     * executable, so a rebuilt compiler recompiles every unit). A service
     * inside another program passes the `sscompile` executable a from-nothing
     * build of the same tree would run, so that the two write the same
     * `config` row; NULL: the running executable (`argv0`).
     */
    const char* identity_file;
    const char* argv0;
};

/** Flags of SSC_ServiceOpen. */
/** Recompile every unit, keeping the ids (`--full`). */
#define SSC_SERVICE_FULL 1u
/** Trust no size and mtime: hash every source and input (`--verify-content`). */
#define SSC_SERVICE_VERIFY_CONTENT 2u
/** Forget the state's ids and number the tree afresh (`--renumber`). */
#define SSC_SERVICE_RENUMBER 4u
/** Print every unit's line to the diagnostics, not only compiled ones. */
#define SSC_SERVICE_VERBOSE 8u

/** Flags of SSC_ServiceBuild. */
/** The listed files may not be all that changed (the editor server's watcher
 *  lost events, or nothing watched while the service was down): compare every
 *  unit and symbol input with the state first, as an open does (a walk). */
#define SSC_SERVICE_CATCH_UP 1u

enum SSC_ServiceStatus
{
    /** Built; the result lists what moved (possibly nothing). */
    SSC_SERVICE_OK = 0,
    /** A unit did not compile, or the tree's declarations clash. The handle is
     *  as it was before the call. `diagnostics` says why, as sscompile does. */
    SSC_SERVICE_COMPILE_ERROR = 1,
    /** A file could not be read or written, or the configuration is wrong
     *  (the command line's exit 2). The handle is as it was before the call. */
    SSC_SERVICE_IO_ERROR = 2,
};

/** One script whose bytes are new: added or changed. */
struct SSC_ServiceScript
{
    /** The script's id: its group in the scripts index, and what bytecode
     *  calls it by. */
    int32_t id;
    /** As declared, brackets included: `[opnpc1,hans]` (scripts.pack's name). */
    const char* name;
    /** Its body, exactly as `<out>/blobs/<id>` holds it (SSVM_ScriptEncode). */
    const uint8_t* bytes;
    uint32_t length;
    /** ssc_hash_bytes of `bytes`: the manifest's script hash. */
    uint64_t hash;
    /** Its locals' names as its script.dbg line after the id and the tab, or
     *  NULL when it has no locals. */
    const char* local_names;
    /** 'a' a new id holds a script, 'c' the script at this id changed. */
    char change;
};

/** One script that is gone: its id holds no script any more (retired, or its
 *  unit no longer compiles it). */
struct SSC_ServiceRemoved
{
    int32_t id;
    /** The name it had. */
    const char* name;
};

/**
 * One compile unit's manifest rows (its group of the generation's index
 * DEVSTORE_SCRIPTS_MANIFEST_INDEX, devstore.h): the `unit` row then its
 * `script` rows, each `\n`-ended, exactly as they stand in the manifest text.
 */
struct SSC_ServiceUnitRows
{
    /** The unit's path as its `unit` row spells it (relative to the content
     *  root): the group's name. */
    const char* path;
    /** The rows; NULL when the unit is gone (its group is removed). */
    const char* text;
    size_t length;
};

/** Why a unit the request did not list was compiled. */
struct SSC_ServiceDependent
{
    /** The unit's path as its `unit` row spells it. */
    const char* path;
    /** One phrase: "answer changed: script [proc,foo]" (and more), "symbol
     *  input changed", as the pack log says it. */
    const char* why;
};

/**
 * What one build (or the open) did. Everything is borrowed from the handle and
 * valid until its next SSC_ServiceBuild or SSC_ServiceClose.
 */
struct SSC_ServiceResult
{
    enum SSC_ServiceStatus status;
    /** 1 for an open's result: `changed` is then EVERY script and `units`
     *  every unit (the whole build, not a difference: the state the handle
     *  opened on may be older or newer than what the caller holds, so compare
     *  it with that), `head_changed` is 1 and `removed` is empty. 0 for a
     *  build's: the lists are exactly what moved. */
    int complete;

    /** What sscompile prints for the same build, stdout and stderr in order
     *  (compile errors as `<file>:<line>: <message>`, warnings, the summary
     *  line), `\n`-ended lines; "" when there is nothing to say. */
    const char* diagnostics;
    size_t diagnostics_length;

    /** Scripts whose bytes are new, ascending by id. */
    int changed_count;
    const struct SSC_ServiceScript* changed;
    /** Ids that held a script before and hold none now, ascending. */
    int removed_count;
    const struct SSC_ServiceRemoved* removed;

    /** Units whose manifest rows changed (rows of a unit not recompiled change
     *  too when a unit is added or removed before it: a `script` row names its
     *  unit's position), ascending by path; and units that are gone. */
    int unit_count;
    const struct SSC_ServiceUnitRows* units;
    /** The manifest's head rows (everything before the first `unit` row:
     *  `torirs-script-pack`, `config`, `generation`, `output`, `root`,
     *  `exclude`, `input`) followed by its `retired` rows (ascending by id;
     *  the manifest text puts each among the `script` rows by its id), and
     *  whether they differ from the previous build's: the group of the
     *  manifest index that is not a unit's. */
    const char* head_text;
    size_t head_length;
    int head_changed;

    /** The units compiled although the request did not list them, with why. */
    int dependent_count;
    const struct SSC_ServiceDependent* dependents;
    /** Every unit compiled (listed or dependent). */
    int compiled_count;

    /** scripts.info: the id count (retired ids included) and the compiler
     *  version, and whether either changed; scripts.pack (`<id> = <name>`
     *  lines) changes exactly when a script is added or removed. */
    int32_t entry_count;
    int32_t compiler_version;
    int info_changed;
    /** Whether script.dbg's text (SSC_ServiceDbgText) changed. */
    int dbg_changed;

    /** The listed paths the compiler does not read (not a unit, not a symbol
     *  input, not the script list), as given. */
    int ignored_count;
    const char* const* ignored;

    /** Wall time of the call, and of its parts, in milliseconds. */
    double ms_total;
    double ms_scan;     /* stat / read / declaration scan of the listed files */
    double ms_symbols;  /* symbol table (re)load, 0 when not needed */
    double ms_check;    /* answers asked again */
    double ms_compile;  /* the units compiled */
    double ms_output;   /* revisions, hashes, rows */
};

/**
 * Open a handle on `config`: read the state in `config->state_dir`, walk the
 * tree (the one walk: every unit's and symbol input's size and mtime against
 * the state), load the symbol table, declare every unit, and compile what moved
 * since the state was saved (everything, the first time). `*out_result` holds
 * the whole build (`complete`; borrowed, as above). Returns
 * the handle, or NULL when the configuration is unusable or the tree does not
 * compile, with `*out_result` saying why (`*out_result` is then valid until
 * SSC_ServiceResultRelease).
 */
struct SSC_Service*
SSC_ServiceOpen(
    const struct SSC_ServiceConfig* config,
    uint32_t flags,
    const struct SSC_ServiceResult** out_result);

/** The result of an open that returned NULL, released. */
void
SSC_ServiceResultRelease(const struct SSC_ServiceResult* result);

/**
 * Build what moved. `changed`: content files saved or created since the
 * previous build; `deleted`: files removed. Paths are relative to the content
 * root ('/'-separated, as devstore.h's request lists them) or absolute; a
 * `changed` path that no longer exists counts as deleted, so a caller that does
 * not know which it is may list everything as changed. Either list may be
 * empty (count 0, NULL). Returns the result (borrowed, as above); its status
 * says whether it built.
 */
const struct SSC_ServiceResult*
SSC_ServiceBuild(
    struct SSC_Service* service,
    const char* const* changed,
    int changed_count,
    const char* const* deleted,
    int deleted_count,
    uint32_t flags);

/* ---- reading the handle's current build ---------------------------------- */

/** The id count (scripts.info's entry count: retired ids included). */
int32_t
SSC_ServiceEntryCount(const struct SSC_Service* service);

/** The script at `id`: 1 and `*out` filled (change 0), or 0 when the id holds
 *  none (never given, retired, or compiled to nothing). */
int
SSC_ServiceScriptAt(
    const struct SSC_Service* service,
    int32_t id,
    struct SSC_ServiceScript* out);

/** The whole manifest text, byte for byte sscompile's pack.manifest for this
 *  build; malloc'd (free()), `*out_length` bytes plus a terminator. */
char*
SSC_ServiceManifestText(
    const struct SSC_Service* service,
    size_t* out_length);

/** One unit's rows (as SSC_ServiceUnitRows.text), malloc'd; NULL when `path`
 *  (as its `unit` row spells it) is no unit. */
char*
SSC_ServiceManifestUnit(
    const struct SSC_Service* service,
    const char* path,
    size_t* out_length);

/** script.dbg's text for this build, malloc'd. */
char*
SSC_ServiceDbgText(
    const struct SSC_Service* service,
    size_t* out_length);

/** scripts.pack's text for this build (SSC_BlobsWrite's), malloc'd. */
char*
SSC_ServiceScriptsPackText(
    const struct SSC_Service* service,
    size_t* out_length);

/* ---- persisting ----------------------------------------------------------- */

/** Write the outputs sscompile writes, as well as the state. */
#define SSC_SERVICE_SAVE_OUTPUTS 1u

/**
 * Write the handle's state to `config->state_dir/ssc.state` (atomically), so
 * the next open reuses it; with SSC_SERVICE_SAVE_OUTPUTS also everything
 * `sscompile --out <state_dir>` writes (script.dat, script.idx, script.dbg,
 * pack.manifest, pack.log, blobs/, scripts.pack, scripts.info). World-sized
 * (tens of MB): at service close, or every so many builds, never per Submit.
 * 1, or 0 with the reason in `why` (the handle is unchanged either way). The
 * results of earlier calls stay valid.
 */
int
SSC_ServiceSave(
    struct SSC_Service* service,
    uint32_t flags,
    char* why,
    size_t why_size);

/** Close the handle and free everything it holds. Saves nothing: call
 *  SSC_ServiceSave first to keep the state. NULL is accepted. */
void
SSC_ServiceClose(struct SSC_Service* service);

#endif
