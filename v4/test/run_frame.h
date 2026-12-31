#ifndef V4_TEST_RUN_FRAME_H
#define V4_TEST_RUN_FRAME_H

/*
 * The main loop of platform/main.c, for a test that is the platform itself. No test has a loop of
 * its own round GameCore_Step.
 *
 *     run_frame(core, began, next);                 a frame without a picture that is drawn
 *     free_game(core);                              the end, with what is written then
 *
 * And of the platform's startup: load_revision(path), for GameConfig.revision; Revision_Free after
 * the game.
 *
 * Who does the requests, and V4_LATE_IO=1: test/made_platform.h.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "game/worker_and_library.h"
#include "revision/revision.h"
#include "scene/commands.h"
#include "scheduler/game_core_scheduler.h"
#include "scheduler/io_queue.h"
#include "test/made_platform.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* The renderer and the mixer end: before what they read is freed. */
typedef void (*OutputEnd)(void);
static OutputEnd g_ends_output;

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

/* ---- the scheduler alone ---- */

/* The same with sealed Tasks among them: v3's loaders start some. */
static inline int
run_tasks_with_background(
    struct GameCoreScheduler* s,
    struct Background* b,
    uint64_t until_us)
{
    uint32_t const before = GameCoreScheduler_GetTurnCount(s);

    while( Background_RunTasks(b, the_queue(), until_us) == TASKS_NEED_IO )
        pump_io();
    return (int)(GameCoreScheduler_GetTurnCount(s) - before);
}

/* A frame that is nothing but Tasks. */
static inline int
run_frame_alone(
    struct GameCoreScheduler* s,
    struct Background* b,
    uint64_t until_us)
{
    pump_io();
    Background_CollectResults(b);
    GameCoreScheduler_BeginFrame(s, the_queue());
    GameCoreScheduler_BeginGuaranteedTurns(s);
    return run_tasks_with_background(s, b, until_us);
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
    for( int i = 0; i < 100 && !GameCore_IsEverythingSaved(core); i++ )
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
