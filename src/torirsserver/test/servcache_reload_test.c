/*
 * A live reload in the server-cache mode leaves the world holding what
 * today's reload leaves it holding (docs/PACK_REVCONFIG.md, phase 5, "Live
 * reload from the server cache"): one world process, driven line by line on
 * stdin, so a driver can rebuild that mode's inputs between its commands the
 * way a developer would and then ask for the RELOAD.
 *
 *   TORIRSSERVER_SERVER_CACHE set: the world boots from the server cache, and
 *   `reload` re-reads the rebuilt pair whole. Unset: it boots from today's
 *   server pack (TORIRSSERVER_PACK_DIR) and script pack, and `reload` sends
 *   the rows it is given, as the map editor does.
 *
 * Commands (one per line; every answer ends with a line `ok`):
 *   dump <path>     the booted content (servcache_dump.c), every script (name,
 *                   shape, and a hash of its code), every live npc (slot, type,
 *                   tile, static spawn) and every ground obj, into <path>
 *   reload [script <pack dir>] [group <index> <archive>]... [spawn <file>]...
 *                   ToriRSServer_Reload now (a tick boundary); prints
 *                   `status <n>`, the counts, and each line of its answer.
 *                   A server-cache world prepares it on the reload's worker
 *                   (ToriRSServer_ServCacheReloadBegin) while this thread
 *                   polls, and after the status prints `async polls <n> waits <n>`
 *   quit
 *
 * Usage: servcache_reload_test <content> <client cache> <script pack dir>
 *        (the script pack is not read in the server-cache mode)
 * Driven by servcache_reload_test.sh: make -C src test-torirsserver-servcache-reload.
 */

#include "torirs_server.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_control.h"
#include "torirs_server_servcache.h"
#include "torirs_server_shop.h"
#include "servcache_dump.h"

#include "mem/torirs_mem.h"
#include "serverscript/ssvm_provider.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint64_t
fnv(
    uint64_t h,
    const void* data,
    size_t size)
{
    const uint8_t* p = data;

    for( size_t i = 0; i < size; i++ )
    {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static void
dump_scripts(
    FILE* out,
    const struct ToriRSServer* srv)
{
    const struct SSVM_Provider* p = srv->scripts;

    if( !srv->scripts_ok || !p )
    {
        fprintf(out, "scripts none\n");
        return;
    }
    fprintf(out, "scripts count %d loaded %d\n", p->count, p->loaded);
    for( int id = 0; id < p->count; id++ )
    {
        const struct SSVM_Script* s = &p->scripts[id];
        uint64_t h = 1469598103934665603ull;

        if( s->op_count <= 0 )
            continue;
        h = fnv(h, s->opcodes, (size_t)s->op_count * sizeof(*s->opcodes));
        h = fnv(h, s->int_operands, (size_t)s->op_count * sizeof(*s->int_operands));
        for( int pc = 0; s->string_operands && pc < s->op_count; pc++ )
            if( s->string_operands[pc] )
                h = fnv(h, s->string_operands[pc], strlen(s->string_operands[pc]) + 1);
        for( int t = 0; t < s->switch_table_count; t++ )
            h = fnv(h, s->switch_tables[t].cases,
                    (size_t)s->switch_tables[t].case_count * sizeof(*s->switch_tables[t].cases));
        fprintf(out, "script %d %s key %d params %d locals %d/%d args %d/%d ops %d code %016llx\n",
                id, s->name ? s->name : "-", s->lookup_key, s->param_type_count,
                s->int_local_count, s->string_local_count, s->int_arg_count, s->string_arg_count,
                s->op_count, (unsigned long long)h);
    }
}

static void
dump_world(
    FILE* out,
    const struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
    {
        const struct ToriRSServerNpc* npc = &srv->npcs[slot];

        if( !npc->active )
            continue;
        fprintf(out, "wnpc %d type %d at %d %d %d spawn %d\n", slot, npc->type, npc->x, npc->z,
                npc->level, npc->static_spawn);
    }
    for( int i = 0; i < TORIRSSERVER_GROUND_MAX; i++ )
    {
        const struct ToriRSServerGroundObj* obj = &srv->ground[i];

        if( !obj->active )
            continue;
        fprintf(out, "wobj %d id %d count %d at %d %d %d spawn %d\n", i, obj->obj_id, obj->count,
                obj->x, obj->z, obj->level, obj->is_spawn);
    }
}

static void
do_reload(
    struct ToriRSServer* srv,
    char* args)
{
    struct ToriRSServerReloadRequest* request = calloc(1, sizeof(*request));
    struct ToriRSServerReloadResult* result = calloc(1, sizeof(*result));
    char* save = NULL;
    char* word;
    int polls = -1;
    long waited = 0;

    assert(request);
    assert(result);
    for( word = strtok_r(args, " \t", &save); word; word = strtok_r(NULL, " \t", &save) )
    {
        if( strcmp(word, "script") == 0 )
        {
            char* dir = strtok_r(NULL, " \t", &save);

            assert(dir);
            snprintf(request->script_dir, sizeof(request->script_dir), "%s", dir);
        }
        /* Control version 2's folders: the pair to switch to. */
        else if( strcmp(word, "server") == 0 )
        {
            char* dir = strtok_r(NULL, " \t", &save);

            assert(dir);
            snprintf(request->server_cache_dir, sizeof(request->server_cache_dir), "%s", dir);
        }
        else if( strcmp(word, "client") == 0 )
        {
            char* dir = strtok_r(NULL, " \t", &save);

            assert(dir);
            snprintf(request->client_cache_dir, sizeof(request->client_cache_dir), "%s", dir);
        }
        else if( strcmp(word, "group") == 0 )
        {
            char* index = strtok_r(NULL, " \t", &save);
            char* archive = strtok_r(NULL, " \t", &save);

            assert(index);
            assert(archive);
            assert(request->group_count < TORIRSSERVER_RELOAD_GROUPS_MAX);
            request->groups[request->group_count].index = atoi(index);
            request->groups[request->group_count].archive = atoi(archive);
            request->group_count++;
        }
        else if( strcmp(word, "spawn") == 0 )
        {
            char* file = strtok_r(NULL, " \t", &save);

            assert(file);
            assert(request->spawn_count < TORIRSSERVER_RELOAD_SPAWNS_MAX);
            snprintf(request->spawn_files[request->spawn_count],
                     sizeof(request->spawn_files[0]), "%s", file);
            request->spawn_count++;
        }
        else
            printf("unknown reload word %s\n", word);
    }
    if( ToriRSServer_ServCacheEnv() )
    {
        /* As the control link takes it: prepared on the worker while this
         * thread keeps "ticking" (a 1 ms poll that never waits), applied
         * here once ready. `waits` is how often this thread did wait on the
         * reload's locks or its preparation: 0. */
        long waits = ToriRSServer_ReloadTickLockWaits();
        struct ToriRSServerReloadJob* job = ToriRSServer_ServCacheReloadBegin(srv, request);

        polls = 0;
        while( !ToriRSServer_ServCacheReloadReady(job) )
        {
            usleep(1000);
            polls++;
        }
        memset(result, 0, sizeof(*result));
        ToriRSServer_ServCacheReloadFinish(srv, job, result);
        waited = ToriRSServer_ReloadTickLockWaits() - waits;
    }
    else
        ToriRSServer_Reload(srv, request, result);
    printf("status %d\n", (int)result->status);
    if( polls >= 0 )
        printf("async polls %d waits %ld\n", polls, waited);
    printf("counts scripts %d groups %d squares %d spawns %d invalidated %d\n",
           result->scripts_swapped, result->groups_replaced, result->squares_reloaded,
           result->spawns_changed, result->clients_invalidated);
    for( int i = 0; i < result->line_count; i++ )
        printf("line %s\n", result->lines[i]);
    for( int i = 0; i < result->restart_count; i++ )
        printf("restart %s\n", result->restart[i]);
    free(request);
    free(result);
}

int
main(
    int argc,
    char** argv)
{
    struct ToriRSServerBootConfig config;
    struct ToriRSServer* srv;
    struct ToriRSServerPlayer* player;
    char line[4096];

    if( argc != 4 )
    {
        fprintf(stderr, "usage: %s <content> <client cache> <script pack dir>\n", argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriRSServer_BootDefaults(&config);
    config.content_dir = argv[1];
    config.cache_dir = argv[2];
    config.script_dir = argv[3];
    if( ToriRSServer_BootLoad(&config) != 0 )
    {
        printf("boot failed\n");
        return 1;
    }
    srv = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*srv));
    assert(srv);
    if( ToriRSServer_CacheOpen(srv, config.cache_dir) != 1 )
    {
        printf("no client cache\n");
        return 1;
    }
    srv->wire = ToriRSServer_WireByName("osrs239");
    assert(srv->wire);
    ToriRSServer_ShopSeed(srv);
    player = ToriRSServer_WorldAddPlayer(srv, NULL);
    ToriRSServer_WorldInit(srv, ToriRSServer_BootZone(config.home_x),
                           ToriRSServer_BootZone(config.home_z));
    ToriRSServer_WorldPlayerInit(player);
    ToriRSServer_WorldSetDisplayName(player, "reloadtest");
    if( ToriRSServer_ScriptsLoad(srv, config.script_dir) <= 0 )
    {
        printf("scripts failed\n");
        return 1;
    }
    printf("ready %s\n", ToriRSServer_ServCacheEnv() ? "server-cache" : "pack");
    printf("ok\n");

    while( fgets(line, sizeof(line), stdin) )
    {
        size_t length = strlen(line);

        while( length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r') )
            line[--length] = '\0';
        if( strncmp(line, "dump ", 5) == 0 )
        {
            FILE* out = fopen(line + 5, "w");

            assert(out);
            ServCacheDump_State(out);
            dump_scripts(out, srv);
            dump_world(out, srv);
            fclose(out);
        }
        else if( strncmp(line, "reload", 6) == 0 )
            do_reload(srv, line + 6);
        else if( strcmp(line, "quit") == 0 )
        {
            printf("ok\n");
            break;
        }
        else
            printf("unknown command %s\n", line);
        printf("ok\n");
    }
    return 0;
}
