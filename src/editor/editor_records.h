#ifndef EDITOR_RECORDS_H
#define EDITOR_RECORDS_H

/*
 * WHERE A RECORD IS: the one answer every reader of config records on the
 * editor server's side asks (documents, the catalog, the links, the accounts
 * panel, the variables index).
 *
 * A revconfig's `pack/<world>/<type>.packsources` names every file its records
 * of <type> are built from ("Revconfigs spell out EVERY FILE ALWAYS"). Those
 * files are the only place a record is looked for: today the revision's export
 * (configs/<rev>/all.<type>), its server sections and the world's own files;
 * once the revision is organized (docs/ORGANIZE.md) its home files and the raw
 * dump server/scripts/<rev>/_unpack/all.<type>. No reader opens a file by a
 * fixed path: what the lists name is what is read, on either layout.
 *
 * The lists read are the open revconfig's (Editor_AllocPackRevconfigLabel);
 * with none open, the tree revision's own (pack/<rev>/). A tree with no list
 * for a type has no records of it, exactly as the packer sees it.
 *
 * Kept current: a list is read again when its size or mtime moved (one stat
 * per question); a record file's headers are read again when the editor wrote
 * it (Editor_RecordsNote: every save of the local host and every path the
 * watcher reports) or when its size or mtime moved under a question that
 * found the record there (Editor_RecordsWhere checks the files it answers
 * with). The index of a type is built the first time a record of that type is
 * asked for: one read of the headers of every file its list names.
 *
 * One lookup per process, behind a lock: the editor server's request loop
 * asks it, and a catalog takes a snapshot of the lists (Editor_RecordsSnapshot)
 * before its walk, on whatever thread builds it.
 */

#include <stddef.h>

/** Config types with a `<type>.packsources` (cachepack's cp_types.c). */
#define EDITOR_RECORDS_TYPE_COUNT 20
#define EDITOR_RECORDS_PATH_MAX 512

/** The type's name ("npc") for 0..EDITOR_RECORDS_TYPE_COUNT-1. */
const char*
Editor_RecordsTypeName(int type);

/** The type index of "npc" (a name of `length` bytes), or -1. */
int
Editor_RecordsType(
    const char* name,
    size_t length);

/** The type a record file is by its extension ("x/y.npc" -> npc), or -1. */
int
Editor_RecordsTypeOfPath(const char* rel);

/** The type whose list `rel` is ("pack/<w>/npc.packsources"), or -1. */
int
Editor_RecordsTypeOfList(const char* rel);

/**
 * The files the open revconfig's list for `type` names, in list order
 * (relative to the content root), owned by the caller (Editor_RecordsFilesFree).
 * Returns the count (0 when the list is missing).
 */
int
Editor_RecordsFiles(
    const char* content_dir,
    int type,
    char*** out);

/** Editor_RecordsFiles of revconfig `label` (Editor_RecordsWhereIn). */
int
Editor_RecordsFilesIn(
    const char* content_dir,
    const char* label,
    const char* rev,
    const char* world,
    int type,
    char*** out);

/** NULL-tolerant. */
void
Editor_RecordsFilesFree(
    char** files,
    int count);

/** Whether the open revconfig's list for `rel`'s type names `rel`. */
int
Editor_RecordsListed(
    const char* content_dir,
    const char* rel);

/**
 * The merge rank of a listed record file of `type`: the packer's own rule
 * (cachepack cp_merge.c cp_merge_rank_for), worked out from the lists:
 *   0  the revision's base: its export when the type's list names one
 *      (configs/<rev>/all.<type>), else every file of the revision's folder
 *      server/scripts/<rev>/ (organized: each record stated once there)
 *   1  a world's own record file (configs/<world>/)
 *   2  a `.generated.` file
 *   3  every other file (a server section, a world's own server file; an
 *      organized revision's `.parked.` file)
 * A higher rank wins a key; within a rank the later path. THIS DISAPPEARS
 * WITH STEP 4 of the content plan (the rank merge deleted: one block per
 * record, a name stated by two listed files is an error): nothing new may
 * depend on ranks beyond ordering what the lists name.
 */
int
Editor_RecordsRank(
    const char* content_dir,
    int type,
    const char* rel);

/** One file stating a record: its path and the 1-based line of its header. */
struct Editor_RecordsPlace
{
    char rel[EDITOR_RECORDS_PATH_MAX];
    int line;
    int rank;
};

/**
 * Every listed file of `type` whose `[name]` header states the record, in
 * merge order (rank, then path). Returns the count (at most `max`).
 */
int
Editor_RecordsWhere(
    const char* content_dir,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out,
    int max);

/** Editor_RecordsWhere over the lists of revconfig `label` (pack/<label>/),
 *  its revision `rev` and its world (NULL on a revision), whatever is open:
 *  the links of a world ask this. */
int
Editor_RecordsWhereIn(
    const char* content_dir,
    const char* label,
    const char* rev,
    const char* world,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out,
    int max);

/**
 * The record's BASE block: the first place in merge order (the export today,
 * the record's home or the dump once organized). 0 when no listed file
 * states it.
 */
int
Editor_RecordsBase(
    const char* content_dir,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out);

/**
 * Whether a listed file of `rank` holds records' BASE blocks (their client
 * half, opened by the plain document key): the revision's base (rank 0), a
 * world's own record file (rank 1), or a world's copy of a revision file
 * (server/scripts/<world>/replaces/, which its list names in place of the
 * revision's).
 */
int
Editor_RecordsIsBase(
    const char* rel,
    int rank);

/** Whether `rel` is a revision's raw dump (server/scripts/<rev>/_unpack/all.<type>). */
int
Editor_RecordsIsDump(const char* rel);

/** Whether `rel` is a revision's export (configs/<rev>/all.<type>). */
int
Editor_RecordsIsExport(const char* rel);

/**
 * Where a revision's record that has no home goes (a record of the dump saved
 * on its revision, a new record): the revision's export while the type's list
 * names one (today's layout: every base block is there); else
 * organize_apply.py's family rule, server/scripts/<rev>/<npc|general>/configs/
 * <family>.<type>, `family` the name without its trailing numbers and one form
 * word. 0 when it does not fit `out_size` or the tree names no revision.
 */
int
Editor_RecordsHomeFor(
    const char* content_dir,
    int type,
    const char* name,
    char* out,
    size_t out_size);

/** The open revconfig's world, NULL on a revision (a labelled revision with
 *  a folder of its own, osrs1, included): Editor_AllocActiveWorld's, as the
 *  lookup reads it. */
const char*
Editor_RecordsWorld(void);

/** The revision whose folders hold the open revconfig's base records. */
int
Editor_RecordsRevision(
    const char* content_dir,
    char* out,
    size_t out_size);

/** `rel` (from the content root) was written, made or removed: a list, or a
 *  record file. */
void
Editor_RecordsNote(const char* rel);

/** Drop everything (another tree, another revconfig, a test's next tree). */
void
Editor_RecordsReset(void);

/* ---- a snapshot for another thread ---------------------------------------- */

/** Every listed record file of every type with its type and rank, sorted by
 *  path. Owned by the caller. */
struct Editor_RecordsSnapshot
{
    char** paths;
    unsigned char* types;
    unsigned char* ranks;
    /** A file of records' base blocks (Editor_RecordsIsBase). */
    unsigned char* bases;
    int count;
};

void
Editor_RecordsSnapshotTake(
    const char* content_dir,
    struct Editor_RecordsSnapshot* out);

/** The index of `rel` in the snapshot, or -1. */
int
Editor_RecordsSnapshotFind(
    const struct Editor_RecordsSnapshot* snapshot,
    const char* rel);

/** NULL-tolerant. */
void
Editor_RecordsSnapshotFree(struct Editor_RecordsSnapshot* snapshot);

#endif
