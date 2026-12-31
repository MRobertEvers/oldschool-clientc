#ifndef V4_TEST_FAKE_PLATFORM_H
#define V4_TEST_FAKE_PLATFORM_H

/*
 * The platform's half of the queue of requests, for a test that has no platform: who does them, and
 * when. It needs the scheduler alone.
 *
 *     static IoServer g_serves = its_function;      who does the requests
 *     static CommandReader g_reads_commands = ...;           a made-up renderer or mixer: it reads
 *                                                            what
 *                                                   Scene has written, in every turn
 *     static UploadServer g_uploads = ...;          and does an upload. True: it is done
 *
 * V4_LATE_IO=1: as in a browser. No request is answered in the call that takes it, but one to three
 * rounds later, and not in their order. What a test checks has to hold then too, but for what it
 * says of when something is there.
 */
#include "scheduler/game_core_scheduler.h"
#include "scheduler/io_queue.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

struct SceneUploadRequest;

/* Does all that is in `door`, as v3's executors do. One that is left with IO_IN_PROGRESS is offered
 * again in each frame; one with 1 is answered by the test itself, later. */
typedef void (*IoServer)(
    void* user,
    struct ToriRS_IODoor* door);
static IoServer g_serves;
/* Or: does the queue. */
typedef void (*IoPump)(struct IoQueue* io);
static IoPump g_pumps;
typedef void (*CommandReader)(void);
static CommandReader g_reads_commands;
typedef bool (*UploadServer)(struct SceneUploadRequest const* part);
static UploadServer g_uploads;

static struct IoQueue* g_io; /* made when it is first wanted, freed by free_queue */

static inline struct IoQueue*
the_queue(void)
{
    if( !g_io )
        g_io = IoQueue_New();
    return g_io;
}

static inline void
free_queue(void)
{
    IoQueue_Free(g_io);
    g_io = NULL;
}

/* ---- a platform that answers later ---- */

enum
{
    LATE_ANSWERS = 65536
};
static struct
{
    int number;
    int due; /* in this round */
} g_late_answers[LATE_ANSWERS];
static int g_late_answer_count;
static int g_late_number;
static int g_late_round;

static inline bool
answers_later(void)
{
    static int is = -1;

    if( is < 0 )
        is = getenv("V4_LATE_IO") && atoi(getenv("V4_LATE_IO")) > 0;
    return is > 0;
}

/* Gives the new ones a number, and has `pump` do those that are due. How many were new. */
static inline int
pump_late(
    struct IoQueue* io,
    IoPump pump)
{
    struct ToriRS_IOItem* item = NULL;
    int count = 0;
    int kept = 0;

    g_late_round++;
    while( (item = IoQueue_NextRequest(io, item)) )
    {
        /* What goes onto a GPU keeps its order. */
        if( item->pending == IO_IN_PROGRESS || (int)item->kind == IO_UPLOAD )
            continue;
        assert(g_late_answer_count < LATE_ANSWERS);
        item->pending = 1 + g_late_number++ % (IO_PLATFORM_NUMBERS - 1);
        g_late_answers[g_late_answer_count].number = item->pending;
        g_late_answers[g_late_answer_count++].due = g_late_round + 1 + g_late_number % 3;
        count++;
    }
    for( int i = 0; i < g_late_answer_count; i++ )
        if( g_late_answers[i].due > g_late_round )
            g_late_answers[kept++] = g_late_answers[i];
        else if( (item = IoQueue_FindRequest(io, g_late_answers[i].number)) )
            item->pending = IO_REQUESTED;
    g_late_answer_count = kept;
    pump(io);
    return count;
}

/* A test's cache is as it is, and none has encrypted maps. */
static inline bool
serve_own(struct ToriRS_IOItem* item)
{
    if( (int)item->kind == IO_CHECK_CACHE )
        ((struct IoCacheCheck*)item->data)->percent = 100;
    return IoQueue_IsV4Kind(item);
}

/* V4_LATE_IO: not in the turn that sees them first. */
static inline void
do_uploads(struct IoQueue* io)
{
    struct ToriRS_IOItem* item = NULL;
    bool waits = false;

    while( (item = IoQueue_NextRequest(io, item)) )
    {
        bool const is_new = item->pending != IO_IN_PROGRESS;

        if( (int)item->kind != IO_UPLOAD )
            continue;
        assert(g_uploads && "Scene asks only if the renderer wants it");
        waits = waits || (answers_later() && is_new) || !g_uploads(item->data);
        item->pending = waits ? IO_IN_PROGRESS : IO_DONE;
    }
}

/* All that is in the queue, by g_serves; and by g_uploads. */
static inline void
pump_by_server(struct IoQueue* io)
{
    struct ToriRS_IOItem* now[64];
    struct ToriRS_IOItem* item = NULL;
    int count;

    if( g_reads_commands )
        g_reads_commands();
    do
    {
        for( count = 0; count < 64 && (item = IoQueue_NextRequest(io, item)); )
        {
            if( (int)item->kind == IO_UPLOAD )
                continue;
            if( item->pending != IO_IN_PROGRESS )
                item->pending = IO_DONE;
            if( !serve_own(item) )
                now[count++] = item;
        }
        if( count > 0 )
            g_serves(NULL, &(struct ToriRS_IODoor){ .active = now, .active_count = count });
    } while( item );
    do_uploads(io);
}

/* ---- the round ---- */

static inline void
pump_io(void)
{
    IoPump const pump = g_pumps ? g_pumps : pump_by_server;

    if( answers_later() )
        (void)pump_late(the_queue(), pump);
    else
        pump(the_queue());
}

/* ---- the scheduler alone ---- */

/* Tasks and requests in turns, until none can go on or it is `until_us`. How many turns. */
static inline int
run_tasks_alone(
    struct GameCoreScheduler* s,
    uint64_t until_us)
{
    uint32_t const before = GameCoreScheduler_GetTurnCount(s);

    while( GameCoreScheduler_RunUntil(s, the_queue(), until_us) == TASKS_NEED_IO )
        pump_io();
    return (int)(GameCoreScheduler_GetTurnCount(s) - before);
}

#endif
