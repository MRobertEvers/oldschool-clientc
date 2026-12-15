#ifndef EDITOR_TEST_LISTS_H
#define EDITOR_TEST_LISTS_H

/*
 * A fixture tree's lists. Every revconfig names the files its records are
 * built from (pack/<label>/<type>.packsources), and the editor finds records
 * only through them (editor/editor_records.h), as the packer does. A test
 * that writes record files into a fixture calls this once they are written:
 * it names every record file under configs/ and server/scripts/ in
 * pack/<label>/<type>.packsources, one path per line, sorted, as
 * tools/revconfig_lists.py writes them for a real tree; a folder of another
 * world (one holding a `.revision` marker not named `label`) is left out. A
 * list that exists is rewritten. Files a test makes later through the editor's saves join the
 * list there (editor_host_local.c list_note_file).
 */

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#endif

#define EDITOR_TEST_LISTS_TYPES 20

static const char* const k_editor_test_list_types[EDITOR_TEST_LISTS_TYPES] = {
    "underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq",
    "spotanim", "varbit", "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable",
};

struct editor_test_lists
{
    const char* label;
    char** paths;
    int count;
    int capacity;
};

static int
editor_test_lists_type(const char* name)
{
    const char* dot = strrchr(name, '.');

    if( !dot )
        return -1;
    for( int t = 0; t < EDITOR_TEST_LISTS_TYPES; t++ )
        if( strcmp(dot + 1, k_editor_test_list_types[t]) == 0 )
            return t;
    return -1;
}

static void
editor_test_lists_walk(
    const char* root,
    const char* rel,
    struct editor_test_lists* out)
{
    char path[4096];
    DIR* dir;
    struct dirent* entry;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    dir = opendir(path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        char child[4096];
        struct stat st;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(child, sizeof(child), "%s/%s", rel, entry->d_name);
        snprintf(path, sizeof(path), "%s/%s", root, child);
        if( stat(path, &st) != 0 )
            continue;
        if( S_ISDIR(st.st_mode) )
        {
            /* Another world's folder (its .revision marker) is its lists'. */
            char marker[4200];
            struct stat ms;

            snprintf(marker, sizeof(marker), "%s/.revision", path);
            if( stat(marker, &ms) == 0 && strcmp(entry->d_name, out->label) != 0 )
                continue;
            editor_test_lists_walk(root, child, out);
            continue;
        }
        if( editor_test_lists_type(entry->d_name) < 0 )
            continue;
        if( out->count == out->capacity )
        {
            out->capacity = out->capacity ? out->capacity * 2 : 64;
            out->paths = realloc(out->paths, sizeof(*out->paths) * (size_t)out->capacity);
        }
        out->paths[out->count++] = strdup(child);
    }
    closedir(dir);
}

static int
editor_test_lists_cmp(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/** Write pack/<label>/<type>.packsources for every type, naming every record
 *  file of the type under `root`/configs and `root`/server/scripts. Returns
 *  the number of files named. */
static int
editor_test_lists_write(
    const char* root,
    const char* label)
{
    struct editor_test_lists found = { label, NULL, 0, 0 };
    char path[4096];

    editor_test_lists_walk(root, "configs", &found);
    editor_test_lists_walk(root, "server/scripts", &found);
    if( found.count > 1 )
        qsort(found.paths, (size_t)found.count, sizeof(*found.paths), editor_test_lists_cmp);
    snprintf(path, sizeof(path), "%s/pack", root);
    (void)mkdir(path
#if !defined(_WIN32)
        , 0755
#endif
    );
    snprintf(path, sizeof(path), "%s/pack/%s", root, label);
    (void)mkdir(path
#if !defined(_WIN32)
        , 0755
#endif
    );
    for( int t = 0; t < EDITOR_TEST_LISTS_TYPES; t++ )
    {
        FILE* file;

        snprintf(path, sizeof(path), "%s/pack/%s/%s.packsources", root, label, k_editor_test_list_types[t]);
        file = fopen(path, "wb");
        if( !file )
            continue;
        fprintf(file, "// The .%s record files the %s world builds, one path from the content\n"
                      "// root per line, sorted. Nothing else is read for its %s records.\n",
            k_editor_test_list_types[t], label, k_editor_test_list_types[t]);
        for( int i = 0; i < found.count; i++ )
            if( editor_test_lists_type(found.paths[i]) == t )
                fprintf(file, "%s\n", found.paths[i]);
        fclose(file);
    }
    for( int i = 0; i < found.count; i++ )
        free(found.paths[i]);
    free(found.paths);
    return found.count;
}

#endif
