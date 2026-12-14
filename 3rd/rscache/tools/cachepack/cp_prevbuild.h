#ifndef CP_PREVBUILD_H
#define CP_PREVBUILD_H

/*
 * What a build read, so the next build of the same layout can tell which of
 * its groups would come out the same and take them from the previous build's
 * output instead of reading and encoding them again (`torirspack build
 * --previous-client/--previous-state`, docs/PACK_REVCONFIG.md).
 *
 * Every file the process opens for reading, stats or lists while a read set
 * is open is noted in the innermost one, with what the file system says of
 * it at that moment: found or not, its size and its mtime (a directory: how
 * many entries it has and a hash of their names). The noting is done by
 * link-time wrappers of fopen, stat and opendir (src/torirspack/
 * torirspack_track.c, `-Wl,--wrap=`), so no reader can be missed by
 * forgetting to call something; cp_track_works() says whether they are
 * linked in, and without them nothing is reused.
 *
 * A read is "the same" when the file system still says the same of it. The
 * size and the mtime are trusted exactly as sscompile trusts its sources and
 * the server's boot check trusts inputs.stat: a file whose bytes changed and
 * whose size and mtime did not reads as the same.
 *
 * The units the client build keeps (cp_revconfig.c): the session (everything
 * read before the first index: the layout, the names, the statements), one
 * set per index (every read during that index that no group owns), and per
 * asset group the reads under its own path (`<asset dir>/<file>.*`, `/...`).
 * A group is reused when the session, its own index's other reads and its
 * own reads are all the same, and, for an index that read the stand-in
 * cache (the scripts compile against the configs put there), every earlier
 * index too.
 */

#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

struct CP_Ctx;

enum
{
    CP_READ_FILE = 0,
    CP_READ_DIR = 1,
};

struct CP_Read
{
    char* path;
    int kind;
    int found;
    int64_t size;   /* a file's bytes; a directory's entry count */
    uint64_t stamp; /* a file's mtime; a hash of a directory's sorted names */
    /* 1: the file's mtime was not safely older than the build that read it
     * (within the file system's timestamp granularity, or later): its size
     * and mtime cannot say its bytes are the same, so `content`, the hash of
     * its bytes when it was read, is compared as well. */
    int racy;
    uint64_t content;
};

struct CP_ReadSet
{
    struct CP_Read* reads;
    int count;
    int capacity;
    /* (kind, path) -> index + 1, so a file read twice is noted once. */
    int32_t* slots;
    uint32_t slot_mask;
    /* 1: the paths point into their CP_Units' arena (a units file read
     * back): not freed one by one, and the set is never added to. */
    int borrowed_paths;
    /* Each read's last path component (a file's name, a folder's own name),
     * hashed: the build service's check of a set under a trusted list
     * (cp_prevbuild_fast_same) asks only the reads that bear a listed name.
     * Made on first use; an add drops it. */
    uint32_t* names;
    uint32_t names_mask;
};

/** Called by the wrappers for each fopen (read modes), stat and opendir. */
void
cp_track_note(
    int kind,
    const char* path);

/** Open `set`: reads are noted into it until cp_track_close(set). Sets nest;
 *  a read goes to the innermost. */
void
cp_track_open(struct CP_ReadSet* set);

void
cp_track_close(struct CP_ReadSet* set);

/** The moment the build began, for the racy rule (CP_Read.racy): a file whose
 *  mtime is not 2 s older than this is hashed when read. Call it before the
 *  first read; otherwise the first read noted sets it. */
void
cp_track_begin_time(void);

/** Reads between suspend and resume are not noted (the build's own state
 *  and outputs, the previous build's outputs). Nests. */
void
cp_track_suspend(void);

void
cp_track_resume(void);

/** A path at or under `prefix` is never noted: the build's output folders
 *  and the previous build's (a staged output, an exact-empty stand-in). */
void
cp_track_ignore(const char* prefix);

/**
 * A path at or under `prefix` (a previous build's published pair) is never
 * opened to be written: the wrappers abort the build if it is. A following
 * build hard-links the previous pair's unchanged files into its own, so a
 * write through one of them would change a pair that is already published.
 */
void
cp_track_protect(const char* prefix);

/** The wrappers' check: aborts when `path` is protected (above). */
void
cp_track_check_write(const char* path);

/** The exact build's stand-in cache (CP_Ctx.rev_empty_base): an index that
 *  reads it depends on what the earlier indexes put there, and is reused only
 *  when they all are. */
void
cp_track_stand_in(const char* prefix);

/** 1 when `path` is at or under an ignored prefix. */
int
cp_track_ignored(const char* path);

/** 1 when the wrappers are linked into this program (a probe open is noted). */
int
cp_track_works(void);

/** Does the file system still say of `read` what it said then? */
int
cp_read_same(const struct CP_Read* read);

/**
 * Trust a list of the files that changed (the development store's build,
 * src/devstore/devstore.h): while it is installed, a file read whose path is
 * not in `paths`, and a folder read that holds none of them directly, is the
 * same without asking the file system; the listed paths and their folders are
 * asked as before. This is what makes a following build cost what the change
 * costs: a world's 300,000 reads are not stat'ed. Paths are compared in
 * cp_path_canonical's form. `count` 0 (or `paths` NULL) removes the list.
 */
void
cp_prevbuild_trust_changed(
    const char* const* paths,
    int count);

/** The trusted list as installed (canonical paths), `*out_count` of them;
 *  NULL with 0 when none is. */
const char* const*
cp_prevbuild_trusted_paths(int* out_count);

/** `path` made absolute against the working folder, `\\` turned to `/`, and
 *  `.`, `..` and repeated separators collapsed, into `out`. 1, or 0 when it
 *  does not fit. */
int
cp_path_canonical(
    const char* path,
    char* out,
    size_t out_size);

/** What the file system says of file `path` now, as a read would note it
 *  (`out->path` is left NULL: the caller names it). */
void
cp_read_describe_file(
    const char* path,
    struct CP_Read* out);

/** Windows: the folders of `paths` (files) listed side by side, each once, for
 *  cp_file_now to answer from. Elsewhere nothing (a stat is cheap there). */
void
cp_files_prefetch(
    const char* const* paths,
    int count);

/** What the file system says of file `path` now: `found` 0 absent, 1 a file,
 *  2 a folder; its size and full-resolution mtime in ns since the epoch (as
 *  TorirsPackInputs_FileMtime states it). From a listing cp_files_prefetch or
 *  a check filled (Windows), else a stat. Safe from several threads at once
 *  while no check or build runs on another. */
void
cp_file_now(
    const char* path,
    int* found,
    int64_t* size,
    int64_t* mtime_ns);

/** Every read of `set` the same (an empty set is). */
int
cp_read_set_same(const struct CP_ReadSet* set);

void
cp_read_set_add(
    struct CP_ReadSet* set,
    const struct CP_Read* read);

void
cp_read_set_free(struct CP_ReadSet* set);

/* ---- the units of one build, saved beside its state ------------------------ */

enum
{
    CP_UNIT_SESSION = 0,
    CP_UNIT_INDEX = 1, /* `table`: an index's reads no group owns */
    CP_UNIT_GROUP = 2, /* `table`, `group`: an asset group's own reads, and its file ids */
};

struct CP_Unit
{
    int kind;
    int32_t table;
    int32_t group;
    int32_t* file_ids;
    int file_count;
    struct CP_ReadSet reads;
};

struct CP_Units
{
    struct CP_Unit* units;
    int count;
    int capacity;
    int32_t* slots; /* (kind, table, group) -> index + 1 */
    uint32_t slot_mask;
    /* A units file read back: every read's path, in one block. */
    char* arena;
};

/** The unit, made empty when it is not there yet. */
struct CP_Unit*
cp_units_get(
    struct CP_Units* units,
    int kind,
    int32_t table,
    int32_t group);

/** The unit, or NULL. */
const struct CP_Unit*
cp_units_find(
    const struct CP_Units* units,
    int kind,
    int32_t table,
    int32_t group);

/** 1 when read; 0 (and `units` empty) when the file is absent or not one. */
int
cp_units_read(
    struct CP_Units* units,
    const char* path);

int
cp_units_write(
    const struct CP_Units* units,
    const char* path);

/** `torirspack dump-reads <file>`: a units file (`<state>.reads`) as text on
 *  `out`, one unit a line and one read a line under it. 1, or 0 when it does
 *  not read. */
int
cp_units_dump(
    const char* path,
    FILE* out);

void
cp_units_free(struct CP_Units* units);

/* ---- one build against the previous one ----------------------------------- */

struct CP_PrevBuild
{
    struct CP_Units previous; /* the previous build's units (empty: none) */
    struct CP_Units current;  /* this build's, written beside its state */
    int tracking;             /* the wrappers work and units are kept */
    int session_same;         /* the previous session's reads are the same */
    int earlier_same;         /* the session and every index so far */
    int index_same;           /* the current index may reuse groups */
    int index_reused;         /* groups of the current index reused */
    int32_t index_table;
    struct CP_ReadSet session;
    struct CP_ReadSet index;
    /* The layout's statement files (<index>_<name>.pack), out of the session:
     * a line of one says what one group is (cp_prevbuild_note_line), and the
     * rest what its index is (cp_prevbuild_note_index). */
    int statements_same;
    /* The statements of the records' indexes (configs, the server's) and the
     * name tables (table -3) alone: what the gathering hangs on. An asset
     * index's statements (a world's first copy of a square) are table -4. */
    int records_same;
    /* The asset indexes whose statement file moved, one bit each (0..63):
     * the others' statements are the same. */
    uint64_t asset_statements_moved;
    int32_t line_group; /* cp_prevbuild_note_line's group, -1: none pending */
    uint64_t line_hash;
    /* cp_prevbuild_layout_table: the name tables, and the index each is read
     * for; the session's reads of them, waiting for that index. */
    char** table_paths;
    int32_t* table_indexes;
    uint8_t* table_prefix; /* 1: every path under it (cp_prevbuild_layout_root) */
    int table_count;
    struct CP_ReadSet pending;
    int32_t* pending_indexes;
    long reused;
    long built;
    /* cp_prevbuild_note_index's verdict for the current index alone. */
    int index_statements_same;
    /* The configs index (cp_prevbuild_configs_table), and every index before
     * the current one but it the same: an index that states what it asks of
     * the configs (cp_prevbuild_stand_in_env) depends on that and on its
     * environment, not on every record. */
    int32_t configs_table;
    int configs_known;
    int earlier_same_but_configs;
    uint64_t stand_in_env;
    uint64_t stand_in_names;
    int stand_in_env_set;
    int stand_in_lookups;
    int stand_in_names_moved;
};

/** Start: `previous_path` is the previous build's units file (NULL: none).
 *  Opens the session's read set when the wrappers work. */
void
cp_prevbuild_start(
    struct CP_PrevBuild* pb,
    const char* previous_path);

/** cp_prevbuild_start on units held in memory (the build service's previous
 *  build, cp_prevbuild_end_units): `previous` is moved in and left empty. */
void
cp_prevbuild_start_units(
    struct CP_PrevBuild* pb,
    struct CP_Units* previous);

/** Forget the session's reads under `dir` so far (cp_track_ignore stops the
 *  ones to come): a directory only an output no unit reuses reads. */
void
cp_prevbuild_forget_under(
    struct CP_PrevBuild* pb,
    const char* dir);

/** A type's name table (`path`, as the layout resolved it) is read for index
 *  `table` alone (the configs index): before cp_prevbuild_session_end. Its
 *  read leaves the session for that index's unit, so a new record's name
 *  rebuilds the configs index and what reads it, not every index. */
void
cp_prevbuild_layout_table(
    struct CP_PrevBuild* pb,
    const char* path,
    int32_t table);

/** As cp_prevbuild_layout_table for every read under `dir`, a folder of the
 *  records (a configs root): a record file made or a name probed there moves
 *  that index, not the session. */
void
cp_prevbuild_layout_root(
    struct CP_PrevBuild* pb,
    const char* dir,
    int32_t table);

/** What a group's statement line says (its name, file, hash, id, outputs,
 *  type: not where the line stands), before cp_prevbuild_group_reusable /
 *  _built / _reused for it: a group is reused only when the previous build
 *  recorded the same, and the unit records it. */
void
cp_prevbuild_note_line(
    struct CP_PrevBuild* pb,
    int32_t group,
    uint64_t hash);

/** 1 when `previous` (a previous group unit) recorded the line `hash`. */
int
cp_prevbuild_line_same(
    const struct CP_Unit* previous,
    uint64_t hash);

/** What the current index's statements say beside its groups' lines (its
 *  outputs, its pack files, its classes, its retired names), right after
 *  cp_prevbuild_index_begin: the index is the same only if this is. */
void
cp_prevbuild_note_index(
    struct CP_PrevBuild* pb,
    uint64_t hash);

/** A read the build makes that is no file (the id state it carries over): a
 *  pseudo-read `name`, "found", its size and a hash of its bytes. */
void
cp_prevbuild_note_bytes(
    struct CP_PrevBuild* pb,
    const char* name,
    const void* data,
    size_t size);

/**
 * The build service keeps the layout and the names loaded between builds, so
 * a build reads none of the session's files again: when none of the previous
 * build's session reads (and its statements' and name tables') moved, they
 * are this build's as well, put into its session as if read (but the ids'
 * `@state`, which the caller notes). 1 done; 0 with nothing put: something
 * moved and the caller loads the layout again.
 */
int
cp_prevbuild_session_replay(struct CP_PrevBuild* pb);

/** The session's reads are done (before the first index). */
void
cp_prevbuild_session_end(struct CP_PrevBuild* pb);

void
cp_prevbuild_index_begin(
    struct CP_PrevBuild* pb,
    int32_t table);

void
cp_prevbuild_index_end(struct CP_PrevBuild* pb);

/** 1 when the current index's reads and what it depends on are the same
 *  (cp_prevbuild_index_begin's verdict). */
int
cp_prevbuild_index_reusable(const struct CP_PrevBuild* pb);

/**
 * Under a trusted changed list (below) only: 1 when none of the listed files
 * is among what the previous build read for index `table` (its index unit and
 * every group unit of it), the session and the layout's statements are the
 * same, and the previous build has the index. The development store's build
 * then leaves the whole index to the previous generation (it is not written).
 * Call after cp_prevbuild_session_end.
 */
int
cp_prevbuild_table_untouched(
    struct CP_PrevBuild* pb,
    int32_t table);

/** 1 when the previous build's index `table` read the stand-in cache (the
 *  client scripts' compile reads the configs put there). */
int
cp_prevbuild_table_reads_stand_in(
    const struct CP_PrevBuild* pb,
    int32_t table);

/** What the previous build's index `table` stated of the stand-in it compiled
 *  against (`@stand-env`, `@stand-names`): 1 with both, 0 when it stated
 *  none. */
int
cp_prevbuild_stand_in_stamps(
    const struct CP_PrevBuild* pb,
    int32_t table,
    uint64_t* out_env,
    uint64_t* out_names);

/** Index `table`'s units carry over whole from the previous build (an index
 *  left to the previous generation). */
void
cp_prevbuild_carry_table(
    struct CP_PrevBuild* pb,
    int32_t table);

/** The previous build's unit of (current index, `group`), when there is one,
 *  without asking whether its reads are the same (an index reused whole). */
const struct CP_Unit*
cp_prevbuild_previous_group(
    const struct CP_PrevBuild* pb,
    int32_t group);

/** The previous build's unit for this group when it may be reused (the
 *  session, every earlier index, this index's other reads and its own reads
 *  are the same), else NULL. */
const struct CP_Unit*
cp_prevbuild_group_reusable(
    struct CP_PrevBuild* pb,
    int32_t group);

/** The group was taken from the previous build: its unit carries over. */
void
cp_prevbuild_group_reused(
    struct CP_PrevBuild* pb,
    const struct CP_Unit* previous);

/** The group was built: `reads` are what its payload read. Those at or under
 *  `stem` (followed by '.', '/' or nothing) are its own; the others are the
 *  index's (a name table read on first use, a sibling's file). */
void
cp_prevbuild_group_built(
    struct CP_PrevBuild* pb,
    int32_t group,
    const char* stem,
    const struct CP_ReadSet* reads,
    const int* file_ids,
    int file_count);

/** Outside a build (torirspack submit's "no change"): 1 when every file and
 *  folder read the build whose units are at `units_path` (`<state>.reads`)
 *  noted is the same now, under the racy rule; else 0 and `why`. */
int
cp_prevbuild_reads_unchanged(
    const char* units_path,
    char* why,
    size_t why_size);

/** After cp_prevbuild_session_end: 1 when every read the previous build
 *  recorded (the session, each index's, each group's) is the same, so its
 *  whole client output is what this build would write. */
int
cp_prevbuild_all_same(struct CP_PrevBuild* pb);

/** This build reused the previous client output whole: its units are the
 *  previous build's, carried over unchanged. */
void
cp_prevbuild_carry_all(struct CP_PrevBuild* pb);

/** A unit outside the client's indexes (`table` < 0: the server's gathering
 *  is -2): 1 when the session and the previous build's reads of it are the
 *  same. */
int
cp_prevbuild_unit_same(
    struct CP_PrevBuild* pb,
    int32_t table);

/** The unit was built: `reads` are what it read. */
void
cp_prevbuild_unit_keep(
    struct CP_PrevBuild* pb,
    int32_t table,
    const struct CP_ReadSet* reads);

/** The unit was taken from the previous build: its reads carry over. */
void
cp_prevbuild_unit_carry(
    struct CP_PrevBuild* pb,
    int32_t table);

/**
 * A pseudo-read whose path is `@` and an upper-case letter is something the
 * caller asked of the build's own memory (a name lookup's answer, a walk's
 * list of files, a name table's hash): `same` says whether it would answer
 * the same now (1). Unregistered, such a read is never the same.
 */
void
cp_prevbuild_pseudo_checker(
    int (*same)(void* user, const struct CP_Read* read),
    void* user);

/**
 * The configs index, type by type: 1 when the session, the index's
 * statements and every read of the previous build's index unit are the same,
 * leaving out its name tables and the listings of its folders of records
 * (what of them a type used is in that type's own unit: its lookups and its
 * walk). Call after cp_prevbuild_index_begin.
 */
int
cp_prevbuild_index_common_same(struct CP_PrevBuild* pb);

/** Reads made while building a group that belong to the current index. */
void
cp_prevbuild_index_add(
    struct CP_PrevBuild* pb,
    const struct CP_ReadSet* reads);

/** The group was built: every read of `reads` is its own. */
void
cp_prevbuild_group_built_own(
    struct CP_PrevBuild* pb,
    int32_t group,
    const struct CP_ReadSet* reads,
    const int* file_ids,
    int file_count);

/** Any unit of the previous build, or NULL. */
const struct CP_Unit*
cp_prevbuild_previous_unit(
    const struct CP_PrevBuild* pb,
    int kind,
    int32_t table,
    int32_t group);

/** Reads into this build's unit (made when absent). */
void
cp_prevbuild_unit_put(
    struct CP_PrevBuild* pb,
    int kind,
    int32_t table,
    int32_t group,
    const struct CP_ReadSet* reads);

/** Which index is the configs index (before its cp_prevbuild_index_begin). */
void
cp_prevbuild_configs_table(
    struct CP_PrevBuild* pb,
    int32_t table);

/**
 * Before cp_prevbuild_index_begin of an index that reads the stand-in: a hash
 * of everything it can ask of the configs there but names (`env`), and of the
 * names (`names`). When the previous build
 * recorded the same, the index depends on the earlier indexes but the
 * configs index, not on every record.
 */
void
cp_prevbuild_stand_in_env(
    struct CP_PrevBuild* pb,
    uint64_t env,
    uint64_t names);

/** The index's built groups note, each in its unit, the config names their
 *  build asked for (`@c...`): when only the names move, a group whose answers
 *  are the same is taken (cp_prevbuild_stand_in_names_moved). */
void
cp_prevbuild_stand_in_lookups(struct CP_PrevBuild* pb);

/** After cp_prevbuild_index_begin: 1 when the index may be reused only group
 *  by group, each group's noted names asked again by the caller. */
int
cp_prevbuild_stand_in_names_moved(const struct CP_PrevBuild* pb);

/**
 * The build service's build whose layout, names and walk are the previous
 * build's (nothing they were made from moved): under the trusted list a read
 * set is the same unless a read in it bears a listed file's name (or its
 * folder's), and only those are asked; the pseudo-reads (what the build asked
 * of the names, the walk) answer as they did. Off: every read is asked.
 */
void
cp_prevbuild_fast_same(int on);

/** Write this build's units to `path` (NULL: not kept). 1, or 0 on an I/O
 *  failure. Frees everything either way. */
int
cp_prevbuild_end(
    struct CP_PrevBuild* pb,
    const char* path);

/** cp_prevbuild_end, and with `keep` this build's units (with
 *  `keep_previous`, the previous build's: this one failed) are moved into it,
 *  what was there freed, for the next build's cp_prevbuild_start_units. */
int
cp_prevbuild_end_units(
    struct CP_PrevBuild* pb,
    const char* path,
    struct CP_Units* keep,
    int keep_previous);

/* The compile-time hooks (cp_track_hook.h), defined whether or not a build
 * force-includes it. */
FILE*
cp_hook_fopen(
    const char* path,
    const char* mode);

DIR*
cp_hook_opendir(const char* path);

int
cp_hook_stat(
    const char* path,
    struct stat* info);

#endif
