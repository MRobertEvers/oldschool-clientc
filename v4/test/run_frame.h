#ifndef V4_TEST_RUN_FRAME_H
#define V4_TEST_RUN_FRAME_H

/*
 * The main loop of platform/main.c, for a test that is the platform itself. No test has a loop of
 * its own round GameCore_Step.
 *
 *     static IoServer g_serves = its_function;      who does the requests
 *     run_frame(core, began, next);                 a frame without a picture that is drawn
 *     free_game(core);                              the end, with what is written then
 *     static CommandReader g_reads_commands = ...;           a made-up renderer or mixer: it reads
 *                                                            what
 *                                                   Scene has written, in every turn
 *     static UploadServer g_uploads = ...;          and does an upload. True: it is done
 *
 * And of the platform's startup: load_revision(path), for GameConfig.revision; Revision_Free after
 * the game.
 *
 * V4_LATE_IO=1: as in a browser. No request is answered in the call that takes it, but one to three
 * rounds later, and not in their order. What a test checks has to hold then too, but for what it
 * says of when something is there.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "revision/revision.h"
#include "scene/commands.h"
#include "scheduler/game_core_scheduler.h"
#include "scheduler/io_queue.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* Does all that is in `door`, as v3's executors do. One that is left with IO_NOT_YET is offered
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
typedef bool (*UploadServer)(struct SceneUploadPart const* part);
static UploadServer g_uploads;
/* The renderer and the mixer end: before what they read is freed. */
typedef void (*OutputEnd)(void);
static OutputEnd g_ends_output;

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

static inline struct Revision*
load_revision(char const* manifest)
{
    return Revision_Load((struct RevisionSource){ .manifest_path = manifest });
}

/* What a plugin may change of the revision's rules is a copy of the game's own: as the game starts
 * they are the same, and there are some. */
static inline bool
has_rules_of_revision(struct GameCore const* core)
{
    struct Revision const* const r = core->revision;
    struct RevConfigCameraItem const* const camera = &core->rules.camera;

    return memcmp(&core->rules.features, &r->features, sizeof(r->features)) == 0 &&
           memcmp(camera, &r->profile.camera, sizeof(*camera)) == 0 && camera->pitch_flattest > 0 &&
           camera->pitch_steepest > camera->pitch_flattest;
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
    while( (item = IoQueue_Next(io, item)) )
    {
        /* What goes onto a GPU keeps its order. */
        if( item->pending == IO_NOT_YET || (int)item->kind == IO_UPLOAD )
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
        else if( (item = IoQueue_Find(io, g_late_answers[i].number)) )
            item->pending = IO_DO;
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
    return IoQueue_IsOwn(item);
}

/* V4_LATE_IO: not in the turn that sees them first. */
static inline void
do_uploads(struct IoQueue* io)
{
    struct ToriRS_IOItem* item = NULL;
    bool waits = false;

    while( (item = IoQueue_Next(io, item)) )
    {
        bool const is_new = item->pending != IO_NOT_YET;

        if( (int)item->kind != IO_UPLOAD )
            continue;
        assert(g_uploads && "Scene asks only if the renderer wants it");
        waits = waits || (answers_later() && is_new) || !g_uploads(item->data);
        item->pending = waits ? IO_NOT_YET : IO_DONE;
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
        for( count = 0; count < 64 && (item = IoQueue_Next(io, item)); )
        {
            if( (int)item->kind == IO_UPLOAD )
                continue;
            if( item->pending != IO_NOT_YET )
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
    uint32_t const before = GameCoreScheduler_TurnCount(s);

    while( GameCoreScheduler_RunUntil(s, the_queue(), until_us) == TASKS_ASK_FOR_IO )
        pump_io();
    return (int)(GameCoreScheduler_TurnCount(s) - before);
}

/* A frame that is nothing but Tasks. */
static inline int
run_frame_alone(
    struct GameCoreScheduler* s,
    uint64_t until_us)
{
    pump_io();
    GameCoreScheduler_BeginFrame(s, the_queue());
    GameCoreScheduler_VisitAll(s);
    return run_tasks_alone(s, until_us);
}

/* ---- the game ---- */

static inline void
run_step(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_us)
{
    pump_io(); /* what has come since the last frame */
    while( GameCore_Step(core, the_queue(), began_us, next_us) )
        pump_io();
}

static inline void
run_tasks_until(
    struct GameCore* core,
    uint64_t deadline_us)
{
    while( GameCore_RunUntilDeadline(core, the_queue(), deadline_us) )
        pump_io();
}

/* After the picture. */
static inline void
end_frame(
    struct GameCore* core,
    uint64_t next_us)
{
    GameCore_EndFrame(core, next_us);
    run_tasks_until(core, next_us);
}

static inline void
run_frame(
    struct GameCore* core,
    uint64_t began_us,
    uint64_t next_us)
{
    run_step(core, began_us, next_us);
    end_frame(core, next_us);
}

/* As save_last_changes in main.c. */
static inline void
save_last_changes(struct GameCore* core)
{
    GameCore_SaveLastChanges(core);
    run_tasks_until(core, 0);
    for( int i = 0; i < 100 && !GameCore_HasSaved(core); i++ )
    {
        pump_io();
        run_tasks_until(core, UINT64_MAX / 2);
    }
}

static inline void
free_game(struct GameCore* core)
{
    save_last_changes(core);
    if( g_ends_output )
        g_ends_output();
    GameCore_Free(core);
    free_queue();
}

#endif
