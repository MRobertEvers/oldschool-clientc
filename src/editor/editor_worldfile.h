#ifndef EDITOR_WORLDFILE_H
#define EDITOR_WORLDFILE_H

/*
 * WHERE A WORLD'S NEW FILE GOES: the editor's one place that knows the tree's
 * layout, and it takes the layout from 3rd/rscache/src/rscache_treehome.h
 * (the C twin of tools/content_layout.py). The owner's layout, area then
 * world:
 *
 *     scripts/<feature path>/<world>/<file>   a feature's scripts, constants,
 *                                             spawns and records of one world
 *     <asset>/<world>/<file>                  an asset's file of one world
 *                                             (clientscripts/<world>/, ...)
 *
 * A world's lists (pack/<world>/<kind>.packsources) spell out every file it is
 * built from. Nothing overrides anything, and no build reads a meaning from a
 * path: which file a world uses is what its lists name, and a list may name a
 * file of any world. A path is only chosen, here, when the editor makes a
 * file; everything else finds a file through the list that names it. No other
 * editor code builds a path of the layout or takes a world or a feature back
 * out of one.
 *
 * Which folder of a path is its world is read against the tree's worlds,
 * meta.ini's `[worlds] list` (RSCache_TreeWorlds; struct
 * Editor_WorldFileWorlds): the first folder named for one ends the feature
 * path (RSCache_TreeSplit).
 *
 * What the header answers:
 *   Editor_WorldFile          the path of a new file of a world
 *   Editor_WorldFileIsOf      whether a path is Editor_WorldFile's file of a
 *                             kind in any world (a match of the editor's own
 *                             file, whichever world saved it)
 *   Editor_WorldFileOwner     the world whose place a path is in
 *   Editor_WorldFileInPlace   whether a file is in a world's place, the one
 *                             path rule the editor's save asks (the owner's
 *                             2026-12-15 rule: a file in this world's place is
 *                             edited in place, whoever else's lists name it;
 *                             a file in another world's place gets this world
 *                             a new file in its own place). Only the save
 *                             asks it: never a build (the packer reads only
 *                             what the lists name)
 *   Editor_WorldFileNew       the path of the world's new file in its own
 *                             place for a file in another world's place: the
 *                             same feature, this world, the same name
 *   Editor_WorldFileBeside    the world's script beside a record file
 *   Editor_WorldFileDocKey    a script-tree path as the "rs2:" document key
 *                             (the key is "rs2:" and the path from the
 *                             content root)
 *   Editor_WorldFileDumpType  a revision's raw dump (`cachepack unpack`'s
 *                             scripts/_unpack/<rev>/all.<type>, named by no
 *                             list)
 *   the version note          `// version of <path> hash <h>` above a list
 *                             line: the file on that line was made from
 *                             <path> (Make copy, a world's first save of a
 *                             record in another world's file). Provenance
 *                             only: the links draw their arrows and say
 *                             "changed upstream" from it; nothing that decides
 *                             a build or where a save goes reads it
 *
 * Static inline: a module that calls a function here links
 * rscache_treehome.c (or rscache_unity); Editor_WorldFileWorldsRead also
 * rscache_nameids.c.
 */

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "rscache_nameids.h"
#include "rscache_treehome.h"

/** The folder the scripts (and the records, constants and spawns beside
 *  them) are under, with its slash. */
#define EDITOR_WORLDFILE_SCRIPTS RSCACHE_TREE_SCRIPTS "/"
/** The note above a list line: the line's file is the world's version of the
 *  file it names ("// version of <path>" or "... hash <16 hex>"). */
#define EDITOR_WORLDFILE_NOTE "// version of "
#define EDITOR_WORLDFILE_NOTE_HASH " hash "
/** The longest path the header splits or builds, NUL included. */
#define EDITOR_WORLDFILE_PATH_MAX 1024
#define EDITOR_WORLDFILE_WORLDS_MAX 64

/** The tree's worlds, meta.ini's `[worlds] list`: what a path's world is read
 *  against. Filled by Editor_WorldFileWorldsRead (a tree) or
 *  Editor_WorldFileWorldsSet (names a caller has). */
struct Editor_WorldFileWorlds
{
    char names[EDITOR_WORLDFILE_WORLDS_MAX][RSCACHE_WORLD_NAME_MAX];
    int count;
};

/** The names as the pointer list RSCache_TreeSplit takes, into `out`;
 *  returns the count. Built where it is used: the struct holds no pointer
 *  into itself, so it can be copied and moved. */
static inline int
Editor_WorldFileWorldsList(
    const struct Editor_WorldFileWorlds* worlds,
    const char* out[EDITOR_WORLDFILE_WORLDS_MAX])
{
    assert(worlds);
    assert(out);
    assert(worlds->count >= 0);
    assert(worlds->count <= EDITOR_WORLDFILE_WORLDS_MAX);
    for( int i = 0; i < worlds->count; i++ )
        out[i] = worlds->names[i];
    return worlds->count;
}

enum Editor_WorldFileKind
{
    /** Record `of` of type `ext` that no listed file states: the world's new
     *  record, a file of its own in the world's folder of the features the
     *  revision's homes are in (npc for an npc, general otherwise; HOME),
     *  named for the record. Never EDITED's place: the record's server
     *  fields may be there (a copy's overlay), and a file states one block
     *  of a record. */
    EDITOR_WORLDFILE_RECORD = 1,
    /** The file `ext` ("rs2", "npc", "loc", "dbrow", "interaction") of the
     *  thing `of` the editor's builders made: feature edited/<of>. */
    EDITOR_WORLDFILE_EDITED,
    /** The file `ext` ("rs2", "varp", "constant", ...) of quest `of`:
     *  feature quests/quest_<of>; `ext` NULL: the quest's folder. */
    EDITOR_WORLDFILE_QUEST,
    /** The file `ext` ("rs2", "inv") of shop `of`: feature shop/edited/<of>. */
    EDITOR_WORLDFILE_SHOP,
    /** The edited spawns of square `of` ("m50_50"): feature areas/edited.
     *  `ext` NULL. */
    EDITOR_WORLDFILE_SPAWN,
    /** The generated spawns of square `of` ("m50_50"), a revision's (`world`
     *  is the revision): feature areas/world. `ext` NULL. */
    EDITOR_WORLDFILE_GENERATED,
    /** Feature `of`'s script (`of` a feature path). `ext` NULL. */
    EDITOR_WORLDFILE_FEATURE,
    /** A revision's home file of record family `of` (organize_apply.py's
     *  family rule) of type `ext`, feature npc or general: `world` is the
     *  revision. */
    EDITOR_WORLDFILE_HOME
};

/** `names` (`count` of them, each one folder name) as a world list. */
static inline void
Editor_WorldFileWorldsSet(
    struct Editor_WorldFileWorlds* out,
    const char* const* names,
    int count)
{
    assert(out);
    assert(count >= 0);
    assert(count <= EDITOR_WORLDFILE_WORLDS_MAX);
    out->count = 0;
    for( int i = 0; i < count; i++ )
    {
        assert(names[i]);
        assert(names[i][0]);
        assert(strlen(names[i]) < RSCACHE_WORLD_NAME_MAX);
        assert(!strchr(names[i], '/'));
        snprintf(out->names[i], sizeof(out->names[i]), "%s", names[i]);
        out->count++;
    }
}

/** The worlds of the tree at `content_dir` (meta.ini's `[worlds] list`,
 *  RSCache_TreeWorlds); returns how many (0: the tree lists none). */
static inline int
Editor_WorldFileWorldsRead(
    const char* content_dir,
    struct Editor_WorldFileWorlds* out)
{
    assert(content_dir);
    assert(out);
    out->count = RSCache_TreeWorlds(content_dir, out->names, EDITOR_WORLDFILE_WORLDS_MAX);
    return out->count;
}

/** RSCache_TreeHome into `out`, or 0 (out "") when it does not fit. */
static inline int
editor_worldfile_home(
    const char* feature,
    const char* world,
    const char* name,
    char* out,
    size_t out_size)
{
    size_t const need = strlen(EDITOR_WORLDFILE_SCRIPTS) + strlen(feature) + 1 + strlen(world) + 1 + strlen(name);

    out[0] = '\0';
    if( need >= out_size || need >= EDITOR_WORLDFILE_PATH_MAX )
        return 0;
    RSCache_TreeHome(feature, world, name, out, out_size);
    return 1;
}

/* The feature and the file name of (`kind`, `of`, `ext`): what is the same in
 * every world's place. `name` "" for the quest's folder (QUEST, `ext` NULL).
 * 0 when one does not fit or is not well formed. */
static inline int
editor_worldfile_parts(
    enum Editor_WorldFileKind kind,
    const char* of,
    const char* ext,
    char* feature,
    size_t feature_size,
    char* name,
    size_t name_size)
{
    int f;
    int n = 0;

    assert(of);
    assert(of[0]);
    if( kind == EDITOR_WORLDFILE_EDITED )
    {
        assert(ext);
        f = snprintf(feature, feature_size, "edited/%s", of);
        n = snprintf(name, name_size, "%s.%s", of, ext);
    }
    else if( kind == EDITOR_WORLDFILE_QUEST )
    {
        f = snprintf(feature, feature_size, "quests/quest_%s", of);
        if( ext )
            n = snprintf(name, name_size, "quest_%s.%s", of, ext);
        else
            name[0] = '\0';
    }
    else if( kind == EDITOR_WORLDFILE_SHOP )
    {
        assert(ext);
        f = snprintf(feature, feature_size, "shop/edited/%s", of);
        n = snprintf(name, name_size, "%s.%s", of, ext);
    }
    else if( kind == EDITOR_WORLDFILE_SPAWN || kind == EDITOR_WORLDFILE_GENERATED )
    {
        f = snprintf(feature, feature_size, "%s", kind == EDITOR_WORLDFILE_SPAWN ? "areas/edited" : "areas/world");
        n = snprintf(name, name_size, "%s.spawn", of);
    }
    else if( kind == EDITOR_WORLDFILE_FEATURE )
    {
        const char* last = strrchr(of, '/');

        f = snprintf(feature, feature_size, "%s", of);
        n = snprintf(name, name_size, "%s.rs2", last ? last + 1 : of);
    }
    else
    {
        assert(kind == EDITOR_WORLDFILE_HOME || kind == EDITOR_WORLDFILE_RECORD);
        assert(ext);
        f = snprintf(feature, feature_size, "%s", strcmp(ext, "npc") == 0 ? "npc" : "general");
        n = snprintf(name, name_size, "%s.%s", of, ext);
    }
    if( f <= 0 || (size_t)f >= feature_size || n < 0 || (size_t)n >= name_size )
        return 0;
    return feature[0] != '/' && feature[f - 1] != '/' && name[0] != '/' && !strstr(feature, "//");
}

/**
 * The path from the content root of a new file of `world` (a world, or the
 * revision itself when that is what is open). 0 (out "") when it does not fit
 * or there is no such place.
 */
static inline int
Editor_WorldFile(
    const char* world,
    enum Editor_WorldFileKind kind,
    const char* of,
    const char* ext,
    char* out,
    size_t out_size)
{
    char feature[EDITOR_WORLDFILE_PATH_MAX];
    char name[EDITOR_WORLDFILE_PATH_MAX];

    assert(world);
    assert(world[0]);
    assert(of);
    assert(of[0]);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( strchr(world, '/') || !editor_worldfile_parts(kind, of, ext, feature, sizeof(feature), name, sizeof(name)) )
        return 0;
    if( !name[0] )
    {
        /* The quest's folder in the world. */
        size_t const need = strlen(EDITOR_WORLDFILE_SCRIPTS) + strlen(feature) + 1 + strlen(world);

        if( need >= out_size )
            return 0;
        RSCache_TreeFolder(feature, world, out, out_size);
        return 1;
    }
    return editor_worldfile_home(feature, world, name, out, out_size);
}

/**
 * Whether `rel` is the file Editor_WorldFile gives for (`kind`, `of`, `ext`)
 * in some world: "scripts/<the kind's feature>/<one folder>/<the kind's
 * name>". With `out_world` (may be NULL) that folder's name, when it fits. No
 * world list is needed: the feature and the name are known.
 */
static inline int
Editor_WorldFileIsOf(
    const char* rel,
    enum Editor_WorldFileKind kind,
    const char* of,
    const char* ext,
    char* out_world,
    size_t out_world_size)
{
    char feature[EDITOR_WORLDFILE_PATH_MAX];
    char name[EDITOR_WORLDFILE_PATH_MAX];
    size_t const scripts = strlen(EDITOR_WORLDFILE_SCRIPTS);
    size_t prefix;
    const char* folder;
    const char* slash;

    assert(rel);
    if( out_world )
        out_world[0] = '\0';
    if( !editor_worldfile_parts(kind, of, ext, feature, sizeof(feature), name, sizeof(name)) || !name[0] )
        return 0;
    prefix = scripts + strlen(feature);
    if( strncmp(rel, EDITOR_WORLDFILE_SCRIPTS, scripts) != 0 || strncmp(rel + scripts, feature, strlen(feature)) != 0
        || rel[prefix] != '/' )
        return 0;
    folder = rel + prefix + 1;
    slash = strchr(folder, '/');
    if( !slash || slash == folder || strcmp(slash + 1, name) != 0 )
        return 0;
    if( out_world && (size_t)(slash - folder) < out_world_size )
        snprintf(out_world, out_world_size, "%.*s", (int)(slash - folder), folder);
    return 1;
}

/**
 * The world whose place `rel` is in, to `out` (`out_size` bytes): under
 * scripts/, the first folder below the feature's first that is named for one
 * of `worlds` (RSCache_TreeSplit); under any other top folder (an asset's),
 * the first folder below it named for one. 0 (out "") for a path in no
 * world's place: a revision's raw dump, a file at the content root, a path
 * with no world folder.
 */
static inline int
Editor_WorldFileOwner(
    const char* rel,
    const struct Editor_WorldFileWorlds* worlds,
    char* out,
    size_t out_size)
{
    size_t const scripts = strlen(EDITOR_WORLDFILE_SCRIPTS);

    assert(rel);
    assert(worlds);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( strlen(rel) >= EDITOR_WORLDFILE_PATH_MAX )
        return 0;
    if( strncmp(rel, EDITOR_WORLDFILE_SCRIPTS, scripts) == 0 )
    {
        char feature[EDITOR_WORLDFILE_PATH_MAX];
        char world[EDITOR_WORLDFILE_PATH_MAX];
        char name[EDITOR_WORLDFILE_PATH_MAX];

        const char* list[EDITOR_WORLDFILE_WORLDS_MAX];
        int const count = Editor_WorldFileWorldsList(worlds, list);

        if( !RSCache_TreeSplit(rel, list, count, feature, sizeof(feature), world, sizeof(world), name,
                sizeof(name)) )
            return 0;
        if( strlen(world) >= out_size )
            return 0;
        snprintf(out, out_size, "%s", world);
        return 1;
    }
    if( !strchr(rel, '/') )
        return 0;
    for( const char* at = strchr(rel, '/') + 1; *at; )
    {
        const char* slash = strchr(at, '/');

        if( !slash )
            return 0;
        for( int w = 0; w < worlds->count; w++ )
            if( strlen(worlds->names[w]) == (size_t)(slash - at) && strncmp(at, worlds->names[w], (size_t)(slash - at)) == 0 )
            {
                if( (size_t)(slash - at) >= out_size )
                    return 0;
                snprintf(out, out_size, "%.*s", (int)(slash - at), at);
                return 1;
            }
        at = slash + 1;
    }
    return 0;
}

/**
 * Whether `rel` is in `world`'s place (Editor_WorldFileOwner is `world`): the
 * one path rule the editor's save asks. A file in the open world's place is
 * edited in place, whoever else's lists name it; any other gets the world a
 * new file (Editor_WorldFileNew).
 */
static inline int
Editor_WorldFileInPlace(
    const char* rel,
    const char* world,
    const struct Editor_WorldFileWorlds* worlds)
{
    char owner[RSCACHE_WORLD_NAME_MAX];

    assert(rel);
    assert(world);
    assert(world[0]);
    assert(worlds);
    return Editor_WorldFileOwner(rel, worlds, owner, sizeof(owner)) && strcmp(owner, world) == 0;
}

/**
 * The world's new file for `of`, a file in another world's place (a save
 * never writes into another world's file: that world never changes). Attempt
 * 0 is `of`'s place in the world's tree: the same feature, this world, the
 * same name (RSCache_TreeSplit, RSCache_TreeHome); for an asset's file the
 * same path with this world's folder for the other's; a path in no world's
 * place, the world's folder beside the file ("<dir>/<world>/<file>"; a file at
 * the content root or under scripts/ with no world has no place: 0). Attempt
 * n >= 1 is that with "_<world>" (n > 1: "_<world><n>") before the extension,
 * for when that path is taken by a file no list of the world names. 0 (out "")
 * when it does not fit.
 */
static inline int
Editor_WorldFileNew(
    const char* world,
    const char* of,
    const struct Editor_WorldFileWorlds* worlds,
    int attempt,
    char* out,
    size_t out_size)
{
    char base[EDITOR_WORLDFILE_PATH_MAX];
    char owner[RSCACHE_WORLD_NAME_MAX];
    const char* slash;
    const char* dot;
    int written;

    assert(world);
    assert(world[0]);
    assert(!strchr(world, '/'));
    assert(of);
    assert(of[0]);
    assert(worlds);
    assert(out);
    assert(out_size > 0);
    assert(attempt >= 0);
    out[0] = '\0';
    if( strlen(of) >= sizeof(base) )
        return 0;
    if( strncmp(of, EDITOR_WORLDFILE_SCRIPTS, strlen(EDITOR_WORLDFILE_SCRIPTS)) == 0 )
    {
        char feature[EDITOR_WORLDFILE_PATH_MAX];
        char name[EDITOR_WORLDFILE_PATH_MAX];

        const char* list[EDITOR_WORLDFILE_WORLDS_MAX];
        int const count = Editor_WorldFileWorldsList(worlds, list);

        if( !RSCache_TreeSplit(of, list, count, feature, sizeof(feature), owner, sizeof(owner), name,
                sizeof(name))
            || !editor_worldfile_home(feature, world, name, base, sizeof(base)) )
            return 0;
    }
    else if( Editor_WorldFileOwner(of, worlds, owner, sizeof(owner)) )
    {
        /* The owner's folder, the first folder below the top one named for
         * a world, becomes this world's. */
        const char* at = strchr(of, '/') + 1;

        while( !(strncmp(at, owner, strlen(owner)) == 0 && at[strlen(owner)] == '/') )
            at = strchr(at, '/') + 1;
        written = snprintf(base, sizeof(base), "%.*s%s%s", (int)(at - of), of, world, at + strlen(owner));
        if( written <= 0 || (size_t)written >= sizeof(base) )
            return 0;
    }
    else
    {
        slash = strrchr(of, '/');
        if( !slash )
            return 0;
        written = snprintf(base, sizeof(base), "%.*s/%s/%s", (int)(slash - of), of, world, slash + 1);
        if( written <= 0 || (size_t)written >= sizeof(base) )
            return 0;
    }
    if( attempt == 0 )
        written = snprintf(out, out_size, "%s", base);
    else
    {
        char number[16] = "";

        slash = strrchr(base, '/');
        dot = strrchr(slash ? slash : base, '.');
        if( !dot )
            dot = base + strlen(base);
        if( attempt > 1 )
            snprintf(number, sizeof(number), "%d", attempt);
        written = snprintf(out, out_size, "%.*s_%s%s%s", (int)(dot - base), base, world, number, dot);
    }
    if( written > 0 && (size_t)written < out_size )
        return 1;
    out[0] = '\0';
    return 0;
}

/**
 * The script beside the record file `of` (a listed file of any world), in
 * `world`'s place: the same feature, named for the feature's last folder
 * (scripts/areas/area_lumbridge/osrs243/lumbridge.npc ->
 * scripts/areas/area_lumbridge/<world>/area_lumbridge.rs2). 0 (out "") for a
 * file of no feature (a revision's raw dump, a path in no world's place).
 */
static inline int
Editor_WorldFileBeside(
    const char* world,
    const char* of,
    const struct Editor_WorldFileWorlds* worlds,
    char* out,
    size_t out_size)
{
    char feature[EDITOR_WORLDFILE_PATH_MAX];
    char owner[EDITOR_WORLDFILE_PATH_MAX];
    char name[EDITOR_WORLDFILE_PATH_MAX];
    const char* list[EDITOR_WORLDFILE_WORLDS_MAX];

    assert(world);
    assert(world[0]);
    assert(of);
    assert(worlds);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( strlen(of) >= EDITOR_WORLDFILE_PATH_MAX
        || !RSCache_TreeSplit(of, list, Editor_WorldFileWorldsList(worlds, list), feature, sizeof(feature), owner, sizeof(owner), name,
            sizeof(name)) )
        return 0;
    return Editor_WorldFile(world, EDITOR_WORLDFILE_FEATURE, feature, NULL, out, out_size);
}

/** The "rs2:" document key's part of a script-tree path (what follows
 *  "rs2:": the path itself, from the content root), or NULL when `rel` is not
 *  under the scripts folder or is a revision's raw dump. */
static inline const char*
Editor_WorldFileDocKey(const char* rel)
{
    size_t const scripts = strlen(EDITOR_WORLDFILE_SCRIPTS);

    assert(rel);
    return strncmp(rel, EDITOR_WORLDFILE_SCRIPTS, scripts) == 0 && rel[scripts] && !RSCache_TreeIsDump(rel) ? rel : NULL;
}

/** The type part of a revision's raw dump path
 *  "scripts/_unpack/<rev>/all.<type>" (RSCache_TreeUnpackDir; the caller
 *  checks it names a type), or NULL. */
static inline const char*
Editor_WorldFileDumpType(const char* rel)
{
    size_t const dump = strlen(EDITOR_WORLDFILE_SCRIPTS RSCACHE_TREE_UNPACK "/");
    const char* at;

    assert(rel);
    if( !RSCache_TreeIsDump(rel) )
        return NULL;
    at = strchr(rel + dump, '/');
    if( !at || strncmp(at, "/all.", 5) != 0 || strchr(at + 5, '/') || strchr(at + 5, '.') || !at[5] )
        return NULL;
    return at + 5;
}

/** The version note for a list line: "// version of <of>" and, when `hash`
 *  is given, " hash <hash>". 0 when it does not fit. */
static inline int
Editor_WorldFileNote(
    const char* of,
    const char* hash,
    char* out,
    size_t out_size)
{
    int written;

    assert(of);
    assert(of[0]);
    assert(out);
    assert(out_size > 0);
    if( hash && hash[0] )
        written = snprintf(out, out_size, EDITOR_WORLDFILE_NOTE "%s" EDITOR_WORLDFILE_NOTE_HASH "%s", of, hash);
    else
        written = snprintf(out, out_size, EDITOR_WORLDFILE_NOTE "%s", of);
    if( written > 0 && (size_t)written < out_size )
        return 1;
    out[0] = '\0';
    return 0;
}

/** Whether the `length` bytes at `line` (no newline; trailing blanks
 *  allowed) are a version note: its path to `of`, its hash ("" when it has
 *  none) to `hash`. */
static inline int
Editor_WorldFileNoteParse(
    const char* line,
    size_t length,
    char* of,
    size_t of_size,
    char* hash,
    size_t hash_size)
{
    size_t const prefix = sizeof(EDITOR_WORLDFILE_NOTE) - 1;
    size_t const mark = sizeof(EDITOR_WORLDFILE_NOTE_HASH) - 1;
    size_t path_end;
    size_t end = length;

    assert(line);
    assert(of);
    assert(of_size > 0);
    assert(hash);
    assert(hash_size > 0);
    of[0] = '\0';
    hash[0] = '\0';
    while( end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r') )
        end--;
    if( end <= prefix || memcmp(line, EDITOR_WORLDFILE_NOTE, prefix) != 0 )
        return 0;
    path_end = prefix;
    while( path_end < end && line[path_end] != ' ' && line[path_end] != '\t' )
        path_end++;
    if( path_end == prefix || path_end - prefix >= of_size )
        return 0;
    if( path_end < end )
    {
        size_t const hash_length = end - path_end - mark;

        if( end - path_end <= mark || memcmp(line + path_end, EDITOR_WORLDFILE_NOTE_HASH, mark) != 0
            || hash_length >= hash_size )
            return 0;
        memcpy(hash, line + path_end + mark, hash_length);
        hash[hash_length] = '\0';
    }
    memcpy(of, line + prefix, path_end - prefix);
    of[path_end - prefix] = '\0';
    return 1;
}

#endif
