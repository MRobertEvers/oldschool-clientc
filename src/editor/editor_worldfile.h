#ifndef EDITOR_WORLDFILE_H
#define EDITOR_WORLDFILE_H

/*
 * WHERE A WORLD'S NEW FILE GOES: the one place that knows the tree's layout.
 *
 * A world's lists (pack/<world>/<kind>.packsources) spell out every file it is
 * built from. Nothing overrides anything, and no build reads a meaning from a
 * path: which file a world uses is what its list names, and a list may name a
 * file of any world. A path is only chosen, here, when the editor makes a
 * file; everything else finds a file through the list that names it. So a
 * change of the tree's layout (docs/handoff: scripts/<feature>/<world>/) is a
 * change of this header alone: no other code may build a path of the layout
 * or take a world or a feature back out of one.
 *
 * What the header answers:
 *   Editor_WorldFile          the path of a new file of a world
 *   Editor_WorldFileInPlace   whether a file is in a world's place, the one
 *                             path rule the editor's save asks (the owner's
 *                             2026-12-15 rule: a file in this world's place is
 *                             edited in place, whoever else's lists name it;
 *                             a file in another world's place gets this world
 *                             a new file in its own place). Only the save
 *                             asks it: never a build (the packer reads only
 *                             what the lists name)
 *   Editor_WorldFileNew       the path of the world's new file in its own
 *                             place for a file in another world's place
 *   Editor_WorldFileRoot      the folders new files of a world go to (the
 *                             lists check reports a file there that no list
 *                             names)
 *   Editor_WorldFileDocKey    a script-tree path as the "rs2:" document key
 *   Editor_WorldFileDumpType / Editor_WorldFileExportType
 *                             a revision's raw dump and its old export file
 *   the version note          `// version of <path> hash <h>` above a list
 *                             line: the file on that line was made from
 *                             <path> (Make copy, a world's first save of a
 *                             record in a shared file). Provenance only: the
 *                             links draw their arrows and say "changed
 *                             upstream" from it; nothing that decides a build
 *                             or where a save goes reads it
 *
 * Header-only (static inline): the pure editor modules (alloc, builder, shop,
 * snippets), the links and their tests use it without another object to link.
 */

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/** The folder the scripts (and the records beside them) are under. */
#define EDITOR_WORLDFILE_SCRIPTS "server/scripts/"
/** The folder of a world's records that belong to no feature. */
#define EDITOR_WORLDFILE_CONFIGS "configs/"
/** The note above a list line: the line's file is the world's version of the
 *  file it names ("// version of <path>" or "... hash <16 hex>"). */
#define EDITOR_WORLDFILE_NOTE "// version of "
#define EDITOR_WORLDFILE_NOTE_HASH " hash "

enum Editor_WorldFileKind
{
    /** The world's own version of the listed file `of` (a revision's file,
     *  or another world's): the same path in the world's tree. `ext` NULL. */
    EDITOR_WORLDFILE_VERSION = 0,
    /** Record `of` of type `ext`, which no listed file states. */
    EDITOR_WORLDFILE_RECORD,
    /** The file `ext` ("rs2", "npc", "loc", "dbrow", "interaction") of the
     *  thing `of` the editor's builders made. */
    EDITOR_WORLDFILE_EDITED,
    /** The file `ext` ("rs2", "varp", "constant", ...) of quest `of`; `ext`
     *  NULL: the quest's folder. */
    EDITOR_WORLDFILE_QUEST,
    /** The file `ext` ("rs2", "inv") of shop `of`. */
    EDITOR_WORLDFILE_SHOP,
    /** The edited spawns of square `of` ("m50_50"). `ext` NULL. */
    EDITOR_WORLDFILE_SPAWN,
    /** Feature `of`'s script. `ext` NULL. */
    EDITOR_WORLDFILE_FEATURE,
    /** The script beside the record file `of` (a listed file of any owner), in
     *  the world's tree. `ext` NULL. 0 for a file of no feature (a revision's
     *  dump or export of every record of a type). */
    EDITOR_WORLDFILE_BESIDE,
    /** A revision's home file of record family `of` (organize_apply.py's
     *  family rule) of type `ext`: `world` is the revision. */
    EDITOR_WORLDFILE_HOME
};

/** `path` after "<root><owner>/", or NULL when it is under neither root. */
static inline const char*
editor_worldfile_rest(
    const char* path,
    size_t* out_root)
{
    size_t const scripts = sizeof(EDITOR_WORLDFILE_SCRIPTS) - 1;
    size_t const configs = sizeof(EDITOR_WORLDFILE_CONFIGS) - 1;
    const char* slash;

    if( strncmp(path, EDITOR_WORLDFILE_SCRIPTS, scripts) == 0 )
        *out_root = scripts;
    else if( strncmp(path, EDITOR_WORLDFILE_CONFIGS, configs) == 0 )
        *out_root = configs;
    else
        return NULL;
    slash = strchr(path + *out_root, '/');
    return slash && slash[1] ? slash + 1 : NULL;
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
    int written = -1;

    assert(world);
    assert(world[0]);
    assert(of);
    assert(of[0]);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( kind == EDITOR_WORLDFILE_VERSION )
    {
        size_t root = 0;
        const char* rest = editor_worldfile_rest(of, &root);

        if( rest )
            written = snprintf(out, out_size, "%.*s%s/%s", (int)root, of, world, rest);
    }
    else if( kind == EDITOR_WORLDFILE_RECORD )
    {
        assert(ext);
        written = snprintf(out, out_size, EDITOR_WORLDFILE_CONFIGS "%s/%s.%s", world, of, ext);
    }
    else if( kind == EDITOR_WORLDFILE_EDITED )
    {
        assert(ext);
        written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/edited/%s/%s%s.%s", world, of,
            strcmp(ext, "interaction") == 0 ? "" : strcmp(ext, "rs2") == 0 ? "scripts/" : "configs/", of, ext);
    }
    else if( kind == EDITOR_WORLDFILE_QUEST )
    {
        if( !ext )
            written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/quests/quest_%s", world, of);
        else
            written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/quests/quest_%s/%s/quest_%s.%s", world, of,
                strcmp(ext, "rs2") == 0 ? "scripts" : "configs", of, ext);
    }
    else if( kind == EDITOR_WORLDFILE_SHOP )
    {
        assert(ext);
        written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/shop/edited/%s/%s/%s.%s", world, of,
            strcmp(ext, "rs2") == 0 ? "scripts" : "configs", of, ext);
    }
    else if( kind == EDITOR_WORLDFILE_SPAWN )
        written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/areas/edited/configs/%s.spawn", world, of);
    else if( kind == EDITOR_WORLDFILE_FEATURE )
        written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/%s/scripts/%s.rs2", world, of, of);
    else if( kind == EDITOR_WORLDFILE_HOME )
    {
        assert(ext);
        written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/%s/configs/%s.%s", world,
            strcmp(ext, "npc") == 0 ? "npc" : "general", of, ext);
    }
    else
    {
        /* <feature path>/configs/<file> -> <feature path>/scripts/<feature>.rs2,
         * <feature path>/<file> the same; configs/<owner>/<feature>.<type> is
         * a feature of one file. */
        size_t root = 0;
        const char* rest = editor_worldfile_rest(of, &root);
        const char* file;
        int length;

        assert(kind == EDITOR_WORLDFILE_BESIDE);
        if( !rest )
            return 0;
        file = strrchr(rest, '/');
        if( strncmp(file ? file + 1 : rest, "all.", 4) == 0 )
            return 0;
        if( !file )
        {
            length = (int)strcspn(rest, ".");
            written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/%.*s/scripts/%.*s.rs2", world, length, rest,
                length, rest);
        }
        else
        {
            const char* feature;

            length = (int)(file - rest);
            if( length > 8 && strncmp(file - 8, "/configs", 8) == 0 )
                length -= 8;
            else if( length > 8 && strncmp(file - 8, "/scripts", 8) == 0 )
                length -= 8;
            else if( (length == 7 && strncmp(rest, "configs", 7) == 0)
                     || (length == 7 && strncmp(rest, "scripts", 7) == 0) )
                return 0;
            feature = rest + length;
            while( feature > rest && feature[-1] != '/' )
                feature--;
            written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s/%.*s/scripts/%.*s.rs2", world, length, rest,
                (int)(rest + length - feature), feature);
        }
    }
    if( written > 0 && (size_t)written < out_size )
        return 1;
    out[0] = '\0';
    return 0;
}

/**
 * Whether `rel` is in `world`'s place: under one of the world's folders
 * (today configs/<world>/ and server/scripts/<world>/; once the layout moves,
 * <asset>/<world>/ or <asset>/<feature>/<world>/). A path under no root this
 * header knows is in the world's place when one of its folders below the top
 * one is named for the world (where Editor_WorldFileNew puts a new file for
 * such a path; a top folder is an asset's, never a world's). The
 * one path rule the editor's save asks: a file in the open world's place is
 * edited in place; any other gets the world a new file (Editor_WorldFileNew).
 */
static inline int
Editor_WorldFileInPlace(
    const char* rel,
    const char* world)
{
    size_t const length = strlen(world);
    size_t root = 0;

    assert(rel);
    assert(world);
    assert(length > 0);
    if( editor_worldfile_rest(rel, &root) )
        return strncmp(rel + root, world, length) == 0 && rel[root + length] == '/';
    if( strncmp(rel, EDITOR_WORLDFILE_SCRIPTS, sizeof(EDITOR_WORLDFILE_SCRIPTS) - 1) == 0
        || strncmp(rel, EDITOR_WORLDFILE_CONFIGS, sizeof(EDITOR_WORLDFILE_CONFIGS) - 1) == 0 )
        return 0;
    if( !strchr(rel, '/') )
        return 0;
    for( const char* at = strchr(rel, '/') + 1; *at; )
    {
        const char* slash = strchr(at, '/');

        if( !slash )
            return 0;
        if( (size_t)(slash - at) == length && strncmp(at, world, length) == 0 )
            return 1;
        at = slash + 1;
    }
    return 0;
}

/**
 * The world's new file for `of`, a file in another world's place (a save
 * never writes into another world's file: that world never changes). Attempt
 * 0 is `of`'s place in the world's tree: today the same path with the world's
 * folder in place of the owner's (EDITOR_WORLDFILE_VERSION); a path under no
 * root this header knows, the world's folder beside the file
 * ("<dir>/<world>/<file>"; a file at the content root has no place: 0). Attempt n >= 1 is that with "_<world>" (n > 1:
 * "_<world><n>") before the extension, for when that path is taken by a file
 * no list of the world names. 0 (out "") when it does not fit.
 */
static inline int
Editor_WorldFileNew(
    const char* world,
    const char* of,
    int attempt,
    char* out,
    size_t out_size)
{
    char base[1024];
    const char* slash;
    const char* dot;
    int written;

    assert(world);
    assert(world[0]);
    assert(of);
    assert(of[0]);
    assert(out);
    assert(out_size > 0);
    assert(attempt >= 0);
    out[0] = '\0';
    if( !Editor_WorldFile(world, EDITOR_WORLDFILE_VERSION, of, NULL, base, sizeof(base)) )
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

/** The `index`th folder of `world`'s own tree (0 and 1 today), to `out`;
 *  0 past the last. */
static inline int
Editor_WorldFileRoot(
    const char* world,
    int index,
    char* out,
    size_t out_size)
{
    int written;

    assert(world);
    assert(world[0]);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    if( index == 0 )
        written = snprintf(out, out_size, EDITOR_WORLDFILE_CONFIGS "%s", world);
    else if( index == 1 )
        written = snprintf(out, out_size, EDITOR_WORLDFILE_SCRIPTS "%s", world);
    else
        return 0;
    if( written > 0 && (size_t)written < out_size )
        return 1;
    out[0] = '\0';
    return 0;
}

/** The "rs2:" document key's part of a script-tree path (what follows
 *  "rs2:"), or NULL when `rel` is not under the scripts folder. */
static inline const char*
Editor_WorldFileDocKey(const char* rel)
{
    size_t const scripts = sizeof(EDITOR_WORLDFILE_SCRIPTS) - 1;

    assert(rel);
    return strncmp(rel, EDITOR_WORLDFILE_SCRIPTS, scripts) == 0 && rel[scripts] ? rel + scripts : NULL;
}

/** The type part of a revision's raw dump path "<scripts><rev>/_unpack/all.<type>"
 *  (the caller checks it names a type), or NULL. */
static inline const char*
Editor_WorldFileDumpType(const char* rel)
{
    size_t const scripts = sizeof(EDITOR_WORLDFILE_SCRIPTS) - 1;
    const char* at;

    assert(rel);
    if( strncmp(rel, EDITOR_WORLDFILE_SCRIPTS, scripts) != 0 )
        return NULL;
    at = strchr(rel + scripts, '/');
    if( !at || strncmp(at, "/_unpack/all.", 13) != 0 || strchr(at + 13, '/') || strchr(at + 13, '.') || !at[13] )
        return NULL;
    return at + 13;
}

/** The type part of a revision's old export "<configs><rev>/all.<type>", or
 *  NULL. */
static inline const char*
Editor_WorldFileExportType(const char* rel)
{
    size_t const configs = sizeof(EDITOR_WORLDFILE_CONFIGS) - 1;
    const char* at;

    assert(rel);
    if( strncmp(rel, EDITOR_WORLDFILE_CONFIGS, configs) != 0 )
        return NULL;
    at = strchr(rel + configs, '/');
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

/**
 * The part of Editor_WorldFile's path below the world's own folder, the same
 * in every world's tree ("edited/<of>/scripts/<of>.rs2"): for a caller that
 * knows no world -- a match of the editor's own file in whichever world it
 * was saved, or the bare server/scripts a file made before worlds is in.
 * 0 (out "") when it does not fit or there is no such place.
 */
static inline int
Editor_WorldFileInTree(
    enum Editor_WorldFileKind kind,
    const char* of,
    const char* ext,
    char* out,
    size_t out_size)
{
    char path[1024];
    size_t root = 0;
    const char* rest;
    int written;

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    /* Any world: what follows its folder is the same for each. */
    if( !Editor_WorldFile("_", kind, of, ext, path, sizeof(path)) )
        return 0;
    rest = editor_worldfile_rest(path, &root);
    assert(rest);
    written = snprintf(out, out_size, "%s", rest);
    if( written > 0 && (size_t)written < out_size )
        return 1;
    out[0] = '\0';
    return 0;
}

#endif
