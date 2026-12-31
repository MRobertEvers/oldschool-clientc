#include "game/old_maps.h"

#include "game/core.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/net_out.h"
#include "net/proto/proto_out.h"
#include "net/rev/revpacket.h"
#include "scheduler/game_core_scheduler.h"
#include "scheduler/io_queue.h"
#include "session/session.h"

#include <assert.h>
#include <checksum.h>
#include <stdio.h>
#include <string.h>

/* ---- one is given to the platform ---- */

struct Task_GiveMap
{
    struct ToriRS_Task task;
    struct ToriRS_IOAsk ask;
    struct pt pt;
    struct IoGivenMap map; /* its bytes are the Task's */
};

static enum ToriRS_TaskStep
give_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_GiveMap* const self = (struct Task_GiveMap*)task;

    PT_BEGIN(&self->pt);
    IoQueue_PutOwn(pass->door, &self->ask, IO_GIVE_MAP, &self->map);
    TASK_AWAIT_READ(self, &self->ask);
    ToriRS_IO_ClearItem(&self->ask.item);
    PT_END(&self->pt);
}

static void
give_free(struct ToriRS_Task* task)
{
    struct Task_GiveMap* const self = (struct Task_GiveMap*)task;

    ToriRS_IO_Drop(&self->ask, task->completed);
    ToriMem_Free(ToriMem_Net(), (void*)self->map.bytes);
    ToriMem_Free(ToriMem_Net(), self);
}

/* The bytes are the Task's. */
static void
give(
    struct GameCore* core,
    struct MapFile file)
{
    static struct ToriRS_TaskVTable const k_give = { .step = give_step, .free = give_free };
    struct Task_GiveMap* const self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_give;
    snprintf(self->task.name, sizeof(self->task.name), "GiveMap");
    self->map = (struct IoGivenMap){ file.square, file.locs, file.bytes, file.size };
    PT_INIT(&self->pt);
    GameCoreScheduler_Start(core->scheduler, &self->task);
}

/* ---- which are here ---- */

static struct OldMapSquare*
find_square(
    struct OldMaps* maps,
    int square)
{
    for( int i = 0; i < maps->count; i++ )
        if( maps->squares[i].square == square )
            return &maps->squares[i];
    return NULL;
}

static struct OldMapSquare*
name_square(
    struct OldMaps* maps,
    int square)
{
    struct OldMapSquare* found = find_square(maps, square);

    if( found )
        return found;
    if( maps->count == maps->capacity )
    {
        maps->capacity = maps->capacity ? maps->capacity * 2 : 32;
        maps->squares = ToriMem_Realloc(
            ToriMem_Session(), maps->squares, (size_t)maps->capacity * sizeof(*maps->squares));
        assert(maps->squares);
    }
    found = &maps->squares[maps->count++];
    *found = (struct OldMapSquare){ .square = square };
    return found;
}

void
GameCore_AskForOldMaps(
    struct GameCore* core,
    struct PktMapRebuild const* map)
{
    int32_t kinds[PROTO_OUT_MAP_FILES_MAX];
    int32_t xs[PROTO_OUT_MAP_FILES_MAX];
    int32_t zs[PROTO_OUT_MAP_FILES_MAX];
    int count = 0;

    assert(map->map_squares);
    assert(map->map_crcs);
    for( int i = 0; i < map->map_square_count; i++ )
    {
        struct OldMapSquare* const square = name_square(&core->old_maps, map->map_squares[i]);

        for( int locs = 0; locs < 2; locs++ )
        {
            int32_t const sum = map->map_crcs[2 * i + locs];

            if( square->here[locs] && square->sums[locs] == sum )
                continue;
            square->sums[locs] = sum;
            square->here[locs] = sum == 0;
            if( sum == 0 )
            {
                give(core, (struct MapFile){ .square = square->square, .locs = locs });
                continue;
            }
            assert(count < PROTO_OUT_MAP_FILES_MAX); /* a map of 104 tiles touches at most 9 */
            kinds[count] = locs;
            xs[count] = square->square >> 8;
            zs[count++] = square->square & 0xff;
        }
    }
    /* The client says it too when nothing is missing. */
    SESSION_SEND(
        core->session,
        net_out_rebuild_getmaps(net->rev, net->random_out, buf, sizeof(buf), count, kinds, xs, zs));
}

void
GameCore_GiveOldMaps(struct GameCore* core)
{
    struct MapFile file;

    while( Session_NextMapFile(core->session, &file) )
    {
        struct OldMapSquare* const square = find_square(&core->old_maps, file.square);
        int32_t const sum = (int32_t)RSCache_Crc32Buffer(file.bytes, (size_t)file.size);

        /* It is used all the same, as in the client of 2004, but asked for again with the next
         * map. */
        if( square )
            square->here[file.locs] = square->sums[file.locs] == sum;
        if( !square || !square->here[file.locs] )
            TORIRS_ERR(
                "map %d,%d: its sum is not the one that was named\n",
                file.square >> 8,
                file.square & 0xff);
        give(core, file);
    }
}

void
OldMaps_Free(struct OldMaps* maps)
{
    assert(maps);
    ToriMem_Free(ToriMem_Session(), maps->squares);
    memset(maps, 0, sizeof(*maps));
}
