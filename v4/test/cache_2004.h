#ifndef V4_TEST_CACHE_2004_H
#define V4_TEST_CACHE_2004_H

/*
 * A cache of 2004 on this machine, for the tests. $V4_OLD_CACHE and $V4_OLD_REVISION name another
 * one: LostCity's server leaves its own in engine/data/pack. Without them it is cache.rs254_zuk,
 * revision 254. And a manifest that begins like the revision's own and says where the cache is.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static inline char const*
old_cache_dir(void)
{
    char const* const named = getenv("V4_OLD_CACHE");

    return named ? named : "cache.rs254_zuk";
}

static inline char const*
old_revision(void)
{
    char const* const named = getenv("V4_OLD_REVISION");

    return named ? named : "254";
}

/* `lines`: what goes in place of the lines that begin so, each "key=value", or of whole sections'
 * keys that are there once. `path`: of the new file. False: there is no such revision here. */
static inline bool
write_old_manifest(
    char const* path,
    char const* const* lines,
    int count)
{
    char from[256];
    char line[1024];
    FILE* in;
    FILE* out;

    snprintf(from, sizeof(from), "manifests/manifest_rs%slc.ini", old_revision());
    in = fopen(from, "r");
    out = fopen(path, "w");
    if( !in || !out )
        return false;
    while( fgets(line, sizeof(line), in) )
    {
        char const* is = line;
        char* dir;

        for( int i = 0; i < count; i++ )
            if( strncmp(line, lines[i], strcspn(lines[i], "=") + 1) == 0 )
                is = lines[i];
        /* Its other files are named from where it lies. */
        dir = is == line ? strstr(line, "=../") : NULL;
        if( dir )
        {
            char here[1024];

            *dir = '\0';
            if( !getcwd(here, sizeof(here)) )
                return false;
            fprintf(out, "%s=%s/%s", line, here, dir + 4);
        }
        else
            fprintf(out, "%s%s", is, is == line ? "" : "\n");
    }
    fclose(in);
    fclose(out);
    return true;
}

#endif
