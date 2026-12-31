#ifndef TOOLS_RUNESCRIPT_LSP_WORLD_H
#define TOOLS_RUNESCRIPT_LSP_WORLD_H

/*
 * A world (the owner also says "revconfig"): what one game server builds from
 * the content tree, and so what the index should know about.
 *
 * Indexing the whole tree puts every world's version of a script in one
 * index: go-to-definition on `[opnpc1,tanner]` then offers the official file
 * and torirs_extras's version of it, and a diagnostic can resolve a name
 * against a world the file is never compiled with. A world fixes that by
 * naming its files, and this module reads those names the way the build does:
 *
 *   pack/<w>/script.packsources     the scripts and constants sscompile
 *                                   compiles (ssc_main.c's `--sources`): one
 *                                   file per line; a version note directly
 *                                   above a line (`// version of <path>`,
 *                                   src/editor/editor_worldfile.h) says the
 *                                   line's file is the world's version of
 *                                   <path>, which the list does not name;
 *   pack/<w>/pack_revconfig_<w>.ini `[sources] configs` and `spawns`: the
 *                                   folders the packer reads record blocks and
 *                                   spawn rows from;
 *   pack/<w>/2_configs.*.pack       the group lines, which name every name
 *                                   table the world's config groups read;
 *   pack/<w>/tables/, pack/<w>/<n>.pack  the world's own tables and indexes;
 *   pack/<rev>/                     the revision's own tables that sscompile
 *                                   reads for every world on it (`--pack
 *                                   pack/<rev>`), less the archive indexes the
 *                                   world restates;
 *   pack/<w>/3_interfaces.pack and 12_clientscripts.pack
 *                                   `file("...")` names the `.if`/`.compack`
 *                                   and `.cs2` each line packs.
 *
 * Everything else in the tree is outside the world.
 */

#include <stddef.h>

struct RS_PathSet
{
    char** keys; /**< normalised paths, open addressing; NULL = empty slot */
    int capacity;
    int count;
};

struct RS_World
{
    char* name;         /**< `torirs` */
    char* content_root; /**< the folder holding meta.ini, `/`-separated */
    char* revision;     /**< meta.ini's `[cache] rev_name`: the tree's revision */
    char* pack_rev;     /**< the pack revconfig's `[sources] rev` */

    /** Every file the world's index covers, in the order they were found. */
    char** files;
    int file_count;
    int file_capacity;
    struct RS_PathSet members;

    /** The version notes: `version_file[i]` (listed) is the world's version
     *  of `version_of[i]` (not listed), both absolute paths. */
    char** version_of;
    char** version_file;
    int version_count;

    /** The files whose change changes the set above, with their stamps. */
    char** control;
    long long* control_stamp;
    int control_count;

    /** How many of `files` are scripts, records and name tables, for the log. */
    int script_count;
    int record_count;
    int table_count;
};

/**
 * The content tree at or under `folder`: the folder itself, `osrs-content/`
 * or `OSRS-Content/osrs-content/` below it, whichever holds meta.ini first.
 * Writes it `/`-separated and returns 1, or returns 0.
 */
int
RS_WorldFindContentRoot(const char* folder, char* out, size_t out_size);

/** meta.ini's `[cache] rev_name`, malloc'd, or NULL when it names none. */
char*
RS_WorldTreeRevision(const char* content_root);

/** True when `pack/<name>/script.packsources` exists under the tree. */
int
RS_WorldExists(const char* content_root, const char* name);

/**
 * The worlds the tree holds: every `pack/<x>/` with a script.packsources, sorted.
 * Returns the count; `*out` is a malloc'd array of malloc'd names.
 */
int
RS_WorldList(const char* content_root, char*** out);

/**
 * Resolve `name`'s compile set under `content_root`. The world must exist
 * (RS_WorldExists); a line that names a missing file is reported on stderr
 * and skipped, as a language server should rather than refuse to start.
 */
void
RS_WorldLoad(struct RS_World* world, const char* content_root, const char* name);

void
RS_WorldFree(struct RS_World* world);

/** True when the world's index covers `path`. */
int
RS_WorldContains(const struct RS_World* world, const char* path);

/** The file the world compiles as its version of `path` (a version note
 *  says so), or NULL. */
const char*
RS_WorldVersionOf(const struct RS_World* world, const char* path);

/** True when `path` is one of the files the compile set is resolved from. */
int
RS_WorldIsControlFile(const struct RS_World* world, const char* path);

/** True when a control file's stamp differs from the one it had at load. */
int
RS_WorldControlChanged(const struct RS_World* world);

/** `path` relative to the content root, `/`-separated, or `path` itself. */
const char*
RS_WorldRelative(const struct RS_World* world, const char* path);

/** The comparison form of a path: `/` separators, and lower case on Windows. */
char*
RS_PathKey(const char* path);

#endif
