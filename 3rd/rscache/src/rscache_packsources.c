/*
 * A pack's sources (rscache_packsources.h).
 */
#include "rscache_packsources.h"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int
packsources_ends_with(
    const char* text,
    size_t length,
    const char* tail)
{
    size_t n = strlen(tail);

    return length > n && strcmp(text + length - n, tail) == 0;
}

static int
packsources_fail(
    struct RSCache_PackSources* out,
    FILE* file,
    char* why,
    size_t why_size,
    const char* fmt,
    ...)
{
    va_list args;

    va_start(args, fmt);
    vsnprintf(why, why_size, fmt, args);
    va_end(args);
    if( file )
        fclose(file);
    RSCache_PackSourcesFree(out);
    return 0;
}

static void
packsources_tails_text(
    const char* const* tails,
    int tail_count,
    char* out,
    size_t out_size)
{
    size_t used = 0;

    out[0] = '\0';
    for( int t = 0; t < tail_count && used < out_size; t++ )
        used += (size_t)snprintf(out + used, out_size - used, "%s%s",
                                 t == 0 ? "" : (t == tail_count - 1 ? " or " : ", "), tails[t]);
}

int
RSCache_PackSourcesRead(
    const char* list,
    const char* const* tails,
    int tail_count,
    struct RSCache_PackSources* out,
    char* why,
    size_t why_size)
{
    FILE* file;
    char line[2048];
    int number = 0;
    int capacity = 0;

    assert(list);
    assert(tails);
    assert(tail_count > 0);
    assert(out);
    assert(why);
    memset(out, 0, sizeof(*out));
    why[0] = '\0';
    file = fopen(list, "rb");
    if( !file )
        return packsources_fail(out, NULL, why, why_size,
                                "%s does not open (a world's pack folder holds every list it builds from)",
                                list);
    while( fgets(line, sizeof(line), file) )
    {
        char* p = line;
        size_t n;
        int t;

        number++;
        while( *p == ' ' || *p == '\t' )
            p++;
        n = strlen(p);
        while( n > 0 && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ' || p[n - 1] == '\t') )
            p[--n] = '\0';
        if( n == 0 || p[0] == ';' || p[0] == '#' || (p[0] == '/' && p[1] == '/') )
            continue;
        if( strstr(p, " -> ") )
            return packsources_fail(out, file, why, why_size,
                                    "%s:%d: `%s` swaps one file for another; a pack's sources name every "
                                    "file, the copy in place of the original (run tools/revconfig_lists.py "
                                    "convert)",
                                    list, number, p);
        if( p[n - 1] == '/' || p[n - 1] == '\\' )
            return packsources_fail(out, file, why, why_size,
                                    "%s:%d: \"%s\" names a folder; a pack's sources name every file (run "
                                    "tools/revconfig_lists.py convert)",
                                    list, number, p);
        for( t = 0; t < tail_count && !packsources_ends_with(p, n, tails[t]); t++ )
            ;
        if( t == tail_count )
        {
            char kinds[256];

            packsources_tails_text(tails, tail_count, kinds, sizeof(kinds));
            return packsources_fail(out, file, why, why_size, "%s:%d: \"%s\" is not a %s file", list, number, p,
                                    kinds);
        }
        for( int i = 0; i < out->count; i++ )
        {
            if( strcmp(out->paths[i], p) == 0 )
                return packsources_fail(out, file, why, why_size, "%s:%d: %s is named twice (first on line %d)",
                                        list, number, p, out->lines[i]);
        }
        if( out->count == capacity )
        {
            capacity = capacity ? capacity * 2 : 64;
            out->paths = (char**)realloc(out->paths, (size_t)capacity * sizeof(*out->paths));
            out->lines = (int*)realloc(out->lines, (size_t)capacity * sizeof(*out->lines));
            out->kinds = (int*)realloc(out->kinds, (size_t)capacity * sizeof(*out->kinds));
            assert(out->paths);
            assert(out->lines);
            assert(out->kinds);
        }
        out->paths[out->count] = (char*)malloc(n + 1);
        assert(out->paths[out->count]);
        memcpy(out->paths[out->count], p, n + 1);
        out->lines[out->count] = number;
        out->kinds[out->count] = t;
        out->count++;
    }
    fclose(file);
    return 1;
}

void
RSCache_PackSourcesFree(struct RSCache_PackSources* sources)
{
    if( !sources )
        return;
    for( int i = 0; i < sources->count; i++ )
        free(sources->paths[i]);
    free(sources->paths);
    free(sources->lines);
    free(sources->kinds);
    memset(sources, 0, sizeof(*sources));
}
