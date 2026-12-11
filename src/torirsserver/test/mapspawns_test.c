/**
 * The map spawns gate: the server's spawn tables loaded from the `.spawn`
 * text (the boot's own content load, ToriRSServer_ContentLoadSpawnsWithLanes
 * with the server pack's lanes) against the same tables loaded from a server
 * cache's `mapspawns` index (ToriRSServer_ContentLoadSpawnsFromCache).
 *
 *   TORIRSSERVER_CONTENT=<tree> TORIRSSERVER_PACK_DIR=<server pack> \
 *     mapspawns_test <server cache dir> [<dump file>]
 *
 * Every npc row (id, tile, level, event NAME) in roster order and every obj
 * row (id, count, tile, level) in order must be equal, and the index load
 * may add no content error. The optional dump file gets the text
 * load's tables, one row per line (the same lines a HEAD build's dump of the
 * text loader writes, for comparing two builds of the loader). Prints the
 * totals; exit 0 when nothing differs. Run from the repo root.
 */

#include "torirsserver/torirs_server_boot.h"
#include "torirsserver/torirs_server_content.h"

#include "torirsserver/torirs_server_servcache.h"
#include "torirsserver/torirs_server_servpack.h"

#include "rscache_serverpack.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Snapshot
{
    int npc_count;
    struct ToriRSServerMapNpcSpawn* npcs;
    int obj_count;
    struct ToriRSServerMapObjSpawn* objs;
    /* the event NAME of each npc row ("" for none): an index is only a
     * position in this process's table */
    char (*events)[TORIRS_SPAWN_EVENT_NAME];
};

static void
snapshot(struct Snapshot* s)
{
    const struct ToriRSServerMapNpcSpawn* npcs = ToriRSServer_ContentNpcSpawns(&s->npc_count);
    const struct ToriRSServerMapObjSpawn* objs = ToriRSServer_ContentObjSpawns(&s->obj_count);

    s->npcs = malloc(((size_t)s->npc_count + 1) * sizeof(*s->npcs));
    s->objs = malloc(((size_t)s->obj_count + 1) * sizeof(*s->objs));
    s->events = calloc((size_t)s->npc_count + 1, sizeof(*s->events));
    assert(s->npcs);
    assert(s->objs);
    assert(s->events);
    if( s->npc_count )
        memcpy(s->npcs, npcs, (size_t)s->npc_count * sizeof(*s->npcs));
    if( s->obj_count )
        memcpy(s->objs, objs, (size_t)s->obj_count * sizeof(*s->objs));
    for( int i = 0; i < s->npc_count; i++ )
    {
        const char* name = ToriRSServer_ContentEventName(s->npcs[i].event);

        if( s->npcs[i].event >= 0 && !name )
        {
            fprintf(stderr, "npc row %d: event %d has no name\n", i, s->npcs[i].event);
            exit(1);
        }
        snprintf(s->events[i], sizeof(s->events[i]), "%s", name ? name : "");
    }
}

static void
dump(
    const struct Snapshot* s,
    const char* path)
{
    FILE* out = fopen(path, "wb");

    if( !out )
    {
        fprintf(stderr, "cannot write %s\n", path);
        exit(2);
    }
    for( int i = 0; i < s->npc_count; i++ )
        fprintf(out, "npc %d %d %d %d %d %s\n", i, s->npcs[i].npc_id, s->npcs[i].x, s->npcs[i].z,
                s->npcs[i].level, s->events[i][0] ? s->events[i] : "-");
    for( int i = 0; i < s->obj_count; i++ )
        fprintf(out, "obj %d %d %d %d %d %d\n", i, s->objs[i].obj_id, s->objs[i].count,
                s->objs[i].x, s->objs[i].z, s->objs[i].level);
    fclose(out);
}

int
main(
    int argc,
    char** argv)
{
    struct ToriRSServerBootConfig config;
    struct ToriRSServerCache cache;
    struct Snapshot text;
    struct Snapshot index;
    int index_removed;
    int errors_after_text;
    int npc_diff = 0;
    int obj_diff = 0;

    if( argc < 2 || argc > 3 )
    {
        fprintf(stderr, "usage: mapspawns_test <server cache dir> [<dump file>]\n");
        return 2;
    }
    ToriRSServer_BootDefaults(&config);
    if( ToriRSServer_BootLoadContent(config.content_dir, config.cache_dir) != 0 )
    {
        fprintf(stderr, "FAIL: the content did not load from %s\n", config.content_dir);
        return 1;
    }
    errors_after_text = ToriRSServer_ContentErrorCount();
    memset(&text, 0, sizeof(text));
    snapshot(&text);
    if( argc == 3 )
        dump(&text, argv[2]);
    memset(&cache, 0, sizeof(cache));
    if( !ToriRSServer_ServCacheOpen(&cache, argv[1]) )
    {
        fprintf(stderr, "FAIL: %s does not open as a server cache\n", argv[1]);
        return 1;
    }
    /* The text side merged the server pack's lanes (its stamp): the index must
     * have been built with the same ones. */
    {
        char pack_dir[1024];
        struct RSCache_ServerPackStamp stamp;
        const char* lanes[RSCACHE_SERVERPACK_STAMP_LANES] = { 0 };

        memset(&stamp, 0, sizeof(stamp));
        ToriRSServer_ServPackDir(config.content_dir, config.cache_dir, pack_dir, sizeof(pack_dir));
        if( !RSCache_ServerPackStampRead(pack_dir, &stamp) )
            stamp.lane_count = 0;
        for( int l = 0; l < stamp.lane_count; l++ )
            lanes[l] = stamp.lanes[l];
        index_removed = ToriRSServer_ContentLoadSpawnsFromCache(&cache, config.content_dir, lanes,
                                                                stamp.lane_count);
    }
    ToriRSServer_ServCacheClose(&cache);
    if( index_removed < 0 )
    {
        fprintf(stderr, "FAIL: the mapspawns index did not load\n");
        return 1;
    }
    memset(&index, 0, sizeof(index));
    snapshot(&index);

    if( text.npc_count != index.npc_count )
        printf("DIFF npc rows: text %d, index %d\n", text.npc_count, index.npc_count);
    if( text.obj_count != index.obj_count )
        printf("DIFF obj rows: text %d, index %d\n", text.obj_count, index.obj_count);
    for( int i = 0; i < text.npc_count && i < index.npc_count; i++ )
    {
        const struct ToriRSServerMapNpcSpawn* a = &text.npcs[i];
        const struct ToriRSServerMapNpcSpawn* b = &index.npcs[i];

        if( a->npc_id != b->npc_id || a->x != b->x || a->z != b->z || a->level != b->level ||
            strcmp(text.events[i], index.events[i]) != 0 )
        {
            if( npc_diff++ < 20 )
                printf("DIFF npc %d: text %d %d %d %d `%s`, index %d %d %d %d `%s`\n", i,
                       a->npc_id, a->x, a->z, a->level, text.events[i], b->npc_id, b->x, b->z,
                       b->level, index.events[i]);
        }
    }
    for( int i = 0; i < text.obj_count && i < index.obj_count; i++ )
    {
        const struct ToriRSServerMapObjSpawn* a = &text.objs[i];
        const struct ToriRSServerMapObjSpawn* b = &index.objs[i];

        if( a->obj_id != b->obj_id || a->count != b->count || a->x != b->x || a->z != b->z ||
            a->level != b->level )
        {
            if( obj_diff++ < 20 )
                printf("DIFF obj %d: text %d x%d %d %d %d, index %d x%d %d %d %d\n", i, a->obj_id,
                       a->count, a->x, a->z, a->level, b->obj_id, b->count, b->x, b->z, b->level);
        }
    }
    {
        int events = 0;

        while( ToriRSServer_ContentEventName(events) )
            events++;
        printf("mapspawns_test: text %d npc / %d obj rows; index %d npc / %d obj rows, %d "
               "suppressed at build; %d event name(s) interned; content errors after the text "
               "load %d, after the index %d; %d npc and %d obj row(s) differ\n",
               text.npc_count, text.obj_count, index.npc_count, index.obj_count, index_removed,
               events, errors_after_text, ToriRSServer_ContentErrorCount(), npc_diff, obj_diff);
    }
    if( npc_diff || obj_diff || text.npc_count != index.npc_count ||
        text.obj_count != index.obj_count ||
        ToriRSServer_ContentErrorCount() != errors_after_text )
    {
        printf("FAIL\n");
        return 1;
    }
    printf("PASS\n");
    return 0;
}
