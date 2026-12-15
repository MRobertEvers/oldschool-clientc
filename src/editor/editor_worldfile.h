#ifndef EDITOR_WORLDFILE_H
#define EDITOR_WORLDFILE_H

/*
 * WHERE A WORLD'S NEW FILE GOES: the one place that decides it.
 *
 * A world's lists (pack/<world>/<kind>.packsources) spell out every file it is
 * built from. Nothing overrides anything, and no build reads a meaning from a
 * path: which file a world uses is what its list names. A path is only chosen,
 * here, when the editor makes a file, and everything else finds the file
 * through the list that names it. So a change of the tree's layout is a change
 * of this header alone; no other code may take a world or a feature back out
 * of a path.
 *
 * Header-only (static inline): the pure editor modules (alloc, builder, shop,
 * snippets) and their tests use it without another object to link.
 */

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/** The folder the scripts (and the records beside them) are under. */
#define EDITOR_WORLDFILE_SCRIPTS "server/scripts/"
/** The folder of a world's records that belong to no feature. */
#define EDITOR_WORLDFILE_CONFIGS "configs/"

enum Editor_WorldFileKind
{
    /** The world's own version of the listed file `of` (an official file, or
     *  another world's): the same path in the world's tree. `ext` NULL. */
    EDITOR_WORLDFILE_VERSION = 0,
    /** Record `of` of type `ext`, which no listed file states. */
    EDITOR_WORLDFILE_RECORD,
    /** The file `ext` ("rs2", "npc", "interaction") of the thing `of` the
     *  editor's builders made. */
    EDITOR_WORLDFILE_EDITED,
    /** The file `ext` of quest `of`. */
    EDITOR_WORLDFILE_QUEST,
    /** The file `ext` of shop `of`. */
    EDITOR_WORLDFILE_SHOP,
    /** The edited spawns of square `of` ("m50_50"). `ext` NULL. */
    EDITOR_WORLDFILE_SPAWN,
    /** Feature `of`'s script. `ext` NULL. */
    EDITOR_WORLDFILE_FEATURE,
    /** The script beside the record file `of` (a listed file of any owner), in
     *  the world's tree. `ext` NULL. 0 for a file of no feature (a revision's
     *  dump or export of every record of a type). */
    EDITOR_WORLDFILE_BESIDE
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
        assert(ext);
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
            else if( length == 7 && strncmp(rest, "configs", 7) == 0 )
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
 * Whether `rel`, which the open world's list names, is `owner`'s own file (is
 * in its tree): what the editor says of a listed file, and whether a save may
 * write into it. Never what a build does with it.
 */
static inline int
Editor_WorldFileIsOf(
    const char* rel,
    const char* owner)
{
    size_t const length = strlen(owner);
    size_t root = 0;

    assert(rel);
    assert(length > 0);
    if( !editor_worldfile_rest(rel, &root) )
        return 0;
    return strncmp(rel + root, owner, length) == 0 && rel[root + length] == '/';
}

#endif
