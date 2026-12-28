/*
 * A development store's deltas as a running world needs them
 * (torirs_server_servcache.h, "Generations"): the session folder a
 * generation's half lives in, and delta(from+1) .. delta(to) composed into
 * one, so a world that still runs generation `from` (a restart it refused, a
 * frozen zone) takes every later generation's changes at once. libc and the
 * devstore codec only: its test links nothing else.
 */
#include "mem/torirs_mem.h"
#include "torirs_server_servcache.h"

#include "devstore/devstore.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* The session folder of a generation half's folder
 * (<session>/devstore/gen/<n>/<half>), or 0 when `dir` is not one. */
int
ToriRSServer_StoreSessionOf(
    const char* dir,
    char* out,
    size_t size)
{
    const char* marker = "/" DEVSTORE_DIR "/" DEVSTORE_GEN_DIR "/";
    const char* at = NULL;
    char norm[4096];

    snprintf(norm, sizeof(norm), "%s", dir);
    for( char* p = norm; *p; p++ )
        if( *p == '\\' )
            *p = '/';
    for( const char* p = strstr(norm, marker); p; p = strstr(p + 1, marker) )
        at = p;
    if( !at || (size_t)(at - norm) >= size )
        return 0;
    snprintf(out, size, "%.*s", (int)(at - norm), norm);
    return 1;
}

/* How two changes of one key compose (`first` older): added then removed is
 * nothing (0), removed then added is a change, otherwise the later one. */
static char
change_compose(
    char first,
    char later)
{
    if( first == DEVSTORE_ADDED && later == DEVSTORE_REMOVED )
        return 0;
    if( first == DEVSTORE_ADDED )
        return DEVSTORE_ADDED;
    if( first == DEVSTORE_REMOVED && later == DEVSTORE_ADDED )
        return DEVSTORE_CHANGED;
    return later;
}

static int
group_cmp(
    const struct DevStore_DeltaGroup* a,
    const struct DevStore_DeltaGroup* b)
{
    if( a->index != b->index )
        return a->index < b->index ? -1 : 1;
    return a->group < b->group ? -1 : a->group > b->group;
}

/* `*acc` (sorted) and `add` (sorted, newer) merged into a new sorted list. */
static void
groups_merge(
    struct DevStore_DeltaGroup** acc,
    int* acc_count,
    const struct DevStore_DeltaGroup* add,
    int add_count)
{
    struct DevStore_DeltaGroup* out = ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)(*acc_count + add_count) + 1, sizeof(*out));
    int a = 0;
    int b = 0;
    int n = 0;

    assert(out);
    while( a < *acc_count || b < add_count )
    {
        int c = a >= *acc_count ? 1 : b >= add_count ? -1 : group_cmp(&(*acc)[a], &add[b]);

        if( c < 0 )
            out[n++] = (*acc)[a++];
        else if( c > 0 )
            out[n++] = add[b++];
        else
        {
            char change = change_compose((*acc)[a].change, add[b].change);

            if( change )
            {
                out[n] = add[b];
                out[n++].change = change;
            }
            a++;
            b++;
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), *acc);
    *acc = out;
    *acc_count = n;
}

static int
record_cmp(
    const struct DevStore_DeltaRecord* a,
    const struct DevStore_DeltaRecord* b)
{
    if( a->type != b->type )
        return a->type < b->type ? -1 : 1;
    return a->id < b->id ? -1 : a->id > b->id;
}

static char*
compose_strdup(const char* text)
{
    char* copy;

    if( !text )
        return NULL;
    copy = ToriMem_Alloc(ToriMem_ServerContent(), strlen(text) + 1);
    assert(copy);
    strcpy(copy, text);
    return copy;
}

static void
records_merge(
    struct DevStore_DeltaRecord** acc,
    int* acc_count,
    const struct DevStore_DeltaRecord* add,
    int add_count)
{
    struct DevStore_DeltaRecord* out = ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)(*acc_count + add_count) + 1, sizeof(*out));
    int a = 0;
    int b = 0;
    int n = 0;

    assert(out);
    while( a < *acc_count || b < add_count )
    {
        int c = a >= *acc_count ? 1 : b >= add_count ? -1 : record_cmp(&(*acc)[a], &add[b]);

        if( c < 0 )
            out[n++] = (*acc)[a++];
        else if( c > 0 )
        {
            out[n] = add[b++];
            out[n].name = compose_strdup(out[n].name);
            n++;
        }
        else
        {
            char change = change_compose((*acc)[a].change, add[b].change);

            if( change )
            {
                out[n] = add[b];
                out[n].change = change;
                /* The newest name, or the one it was added with. */
                out[n].name = compose_strdup(add[b].name ? add[b].name : (*acc)[a].name);
                n++;
            }
            ToriMem_Free(ToriMem_ServerContent(), (*acc)[a].name);
            a++;
            b++;
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), *acc);
    *acc = out;
    *acc_count = n;
}

static void
scripts_merge(
    struct DevStore_DeltaScript** acc,
    int* acc_count,
    const struct DevStore_DeltaScript* add,
    int add_count)
{
    struct DevStore_DeltaScript* out = ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)(*acc_count + add_count) + 1, sizeof(*out));
    int a = 0;
    int b = 0;
    int n = 0;

    assert(out);
    while( a < *acc_count || b < add_count )
    {
        int c = a >= *acc_count ? 1 : b >= add_count ? -1 : ((*acc)[a].id < add[b].id ? -1 : (*acc)[a].id > add[b].id);

        if( c < 0 )
            out[n++] = (*acc)[a++];
        else if( c > 0 )
        {
            out[n] = add[b++];
            out[n].name = compose_strdup(out[n].name);
            n++;
        }
        else
        {
            char change = change_compose((*acc)[a].change, add[b].change);

            if( change )
            {
                out[n] = add[b];
                out[n].change = change;
                out[n].name = compose_strdup(add[b].name);
                n++;
            }
            ToriMem_Free(ToriMem_ServerContent(), (*acc)[a].name);
            a++;
            b++;
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), *acc);
    *acc = out;
    *acc_count = n;
}

static void
squares_merge(
    struct DevStore_DeltaSquare** acc,
    int* acc_count,
    const struct DevStore_DeltaSquare* add,
    int add_count)
{
    struct DevStore_DeltaSquare* out = ToriMem_Calloc(
        ToriMem_ServerContent(), (size_t)(*acc_count + add_count) + 1, sizeof(*out));
    int a = 0;
    int b = 0;
    int n = 0;

    assert(out);
    while( a < *acc_count || b < add_count )
    {
        int c;

        if( a >= *acc_count )
            c = 1;
        else if( b >= add_count )
            c = -1;
        else if( (*acc)[a].x != add[b].x )
            c = (*acc)[a].x < add[b].x ? -1 : 1;
        else
            c = (*acc)[a].z < add[b].z ? -1 : (*acc)[a].z > add[b].z;
        if( c < 0 )
            out[n++] = (*acc)[a++];
        else if( c > 0 )
            out[n++] = add[b++];
        else
        {
            out[n++] = add[b++];
            a++;
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), *acc);
    *acc = out;
    *acc_count = n;
}

/* `add` (newer) folded into `acc`: the sorted union, each key's changes
 * composed, every restart sentence kept. `acc` owns its copies (free with
 * DevStore_DeltaFree). */
void
ToriRSServer_DeltaCompose(
    struct DevStore_Delta* acc,
    const struct DevStore_Delta* add)
{
    if( !acc->parent && !acc->generation )
        acc->parent = add->parent;
    acc->generation = add->generation;
    groups_merge(&acc->client_groups, &acc->client_group_count, add->client_groups, add->client_group_count);
    groups_merge(&acc->server_groups, &acc->server_group_count, add->server_groups, add->server_group_count);
    records_merge(&acc->client_records, &acc->client_record_count, add->client_records, add->client_record_count);
    records_merge(&acc->server_records, &acc->server_record_count, add->server_records, add->server_record_count);
    scripts_merge(&acc->scripts, &acc->script_count, add->scripts, add->script_count);
    squares_merge(&acc->squares, &acc->square_count, add->squares, add->square_count);
    squares_merge(&acc->spawn_squares, &acc->spawn_square_count, add->spawn_squares, add->spawn_square_count);
    if( add->restart_count > 0 )
    {
        acc->restart = ToriMem_Realloc(
            ToriMem_ServerContent(), acc->restart, (size_t)(acc->restart_count + add->restart_count) * sizeof(char*));
        assert(acc->restart);
        for( int i = 0; i < add->restart_count; i++ )
            acc->restart[acc->restart_count++] = compose_strdup(add->restart[i]);
    }
}

/*
 * What the world must apply to go from generation `from` to generation `to`
 * of the store in `session`: delta(from+1) .. delta(to), composed (the store
 * keeps every generation's delta while a later one exists). 1, or 0 with why.
 */
int
ToriRSServer_StoreDeltaBetween(
    const char* session,
    uint32_t from,
    uint32_t to,
    struct DevStore_Delta* out,
    char* why,
    size_t why_size)
{
    memset(out, 0, sizeof(*out));
    out->parent = from;
    out->generation = from;
    for( uint32_t g = from + 1; g <= to; g++ )
    {
        struct DevStore_Delta one;

        if( !DevStore_DeltaLoad(session, g, &one, why, why_size) )
        {
            DevStore_DeltaFree(out);
            return 0;
        }
        ToriRSServer_DeltaCompose(out, &one);
        DevStore_DeltaFree(&one);
    }
    out->parent = from;
    return 1;
}
