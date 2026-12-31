#ifndef EDITOR_RECORDS_H
#define EDITOR_RECORDS_H

/*
 * WHERE A RECORD IS: the one answer every reader of config records on the
 * editor server's side asks (documents, the catalog, the links, the accounts
 * panel, the variables index).
 *
 * A revconfig's `pack/<world>/<type>.packsources` names every file its records
 * of <type> are built from ("Revconfigs spell out EVERY FILE ALWAYS"). Those
 * files are the only place a record is looked for: the features' record files
 * of every world (scripts/<feature>/<world>/<file>.<type>). A record is stated
 * once, whole, by one file a world's lists name; no file overrides another.
 * No reader opens a file by a fixed path: what the lists name is what is read.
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

/** One file stating a record: its path, the 1-based line of its header, and
 *  which other revconfigs' lists name the file (Editor_RecordsShared's bits). */
struct Editor_RecordsPlace
{
    char rel[EDITOR_RECORDS_PATH_MAX];
    int line;
    int shared;
};

/** Which other revconfigs' lists (pack/<name>/<type>.packsources, every one
 *  but the open revconfig's) name `rel`: 1 the revision's, 2 another
 *  world's, both bits when both do; 0 none -- the open world's alone. */
int
Editor_RecordsShared(
    const char* content_dir,
    const char* rel);

/**
 * Every listed file of `type` whose `[name]` header states the record, by
 * path. A record is stated once, whole, by one listed file (cachepack refuses
 * a second block of a name), so a count over 1 is content the packer
 * refuses. Returns the count (at most `max`).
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
 * The one listed file that states the record. 0 when no listed file states
 * it, or when more than one does (the packer refuses that content).
 */
int
Editor_RecordsBase(
    const char* content_dir,
    int type,
    const char* name,
    struct Editor_RecordsPlace* out);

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

/** Every listed record file of every type with its type and sharing,
 *  sorted by path. Owned by the caller. */
struct Editor_RecordsSnapshot
{
    char** paths;
    unsigned char* types;
    /** Which other revconfigs' lists name the file (Editor_RecordsShared's
     *  bits; 0 the open revconfig's alone). */
    unsigned char* shared;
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
