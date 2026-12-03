/*
 * World's seq table, filled from the scene's animation registry.
 *
 * Pinned here:
 *
 *   - a seq with no row answers the values that make a track wait: no
 *     frames, one cycle a frame, no step, 99 loops, replay mode -1, move rules
 *     -1, no stretch -- and priority -1 in a table the App fills (the gate
 *     parks the request), 5 in one nobody fills (a headless world would park
 *     it forever). World asks about -1 routinely: that is how "this entity
 *     has no animation" is spelled.
 *   - the sync copies what the registry gained since the last one, and only
 *     that: a seq registered after a sync is in the table after the next.
 *   - a frame carrying delay <= 0 counts as one cycle, because that is what
 *     the advance does with it; a frame index out of range is one cycle.
 *   - a skeletal seq carries no per-frame delays at all, and every frame of
 *     one is a single cycle.
 *   - total duration is sum(delay) + 1, NOT sum(delay + 1). The rev239 advance
 *     is `while (cycle > delay) cycle -= delay`, so from a zero counter the
 *     first frame needs delay+1 cycles to trip a strict `>` and leaves 1
 *     behind; every later frame then costs exactly its own delay. Summing
 *     (delay + 1) overstates the loop by frame_count - 1, and the element
 *     drops its animation and sits in the un-posed base model for that long.
 *
 * Build and run:
 *   make -C src test-world-seq-source
 */

#include "engine/world_seq_source_toridraw.h"

#include "toridraw_animation.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* One animation, built by hand: the point is the timing arithmetic, and a
 * real seq load would need a cache. */
static struct ToriDraw_Animation*
animation_new(
    int const* delays,
    int frame_count,
    int skeletal)
{
    struct ToriDraw_Animation* anim = calloc(1, sizeof(*anim));

    assert(anim);
    anim->frame_count = frame_count;
    anim->max_loops = 0;
    anim->priority = 7;
    anim->duplicate_behavior = 2;
    anim->frame_step = 3;
    if( !skeletal )
    {
        /* One slot more than frame_count, holding a delay nothing should ever
         * read. It is what makes the out-of-range guard testable: a guard that
         * is off by one reads this instead of answering its default. */
        anim->frames = calloc((size_t)frame_count + 1, sizeof(*anim->frames));
        assert(anim->frames);
        for( int i = 0; i < frame_count; i++ )
            anim->frames[i].delay = delays[i];
        anim->frames[frame_count].delay = 777;
    }
    else
    {
        /* What every reader tests to call a seq skeletal: the curves
         * themselves are never sampled here. */
        anim->skeletal = calloc(1, sizeof(*anim->skeletal));
        assert(anim->skeletal);
    }
    return anim;
}

static struct ToriDraw_Scene*
scene_new(void)
{
    struct ToriDraw_Scene* scene =
        ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(scene);
    return scene;
}

static void
test_a_seq_with_no_row_answers_wait(void)
{
    struct World* world = World_New();

    for( int seq_id = -1; seq_id <= 1; seq_id++ )
    {
        CHECK(World_SeqFrameCount(world, seq_id) == 0, "seq %d frame_count is not 0", seq_id);
        CHECK(World_SeqFrameDuration(world, seq_id, 0) == 1, "seq %d frame is not 1 cycle", seq_id);
        CHECK(World_SeqFrameStep(world, seq_id) == 0, "seq %d frame_step is not 0", seq_id);
        CHECK(World_SeqMaxLoops(world, seq_id) == 99, "seq %d max_loops is not 99", seq_id);
        CHECK(World_SeqPriority(world, seq_id) == 5, "seq %d priority unattached is not 5", seq_id);
        CHECK(World_SeqDuplicateBehavior(world, seq_id) == -1, "seq %d replay mode is not -1", seq_id);
        CHECK(World_SeqPreanimMove(world, seq_id) == -1, "seq %d preanim_move is not -1", seq_id);
        CHECK(World_SeqPostanimMove(world, seq_id) == -1, "seq %d postanim_move is not -1", seq_id);
        CHECK(World_SeqStretches(world, seq_id) == 0, "seq %d stretches is not 0", seq_id);
    }
    World_SeqTableAttach(world);
    CHECK(World_SeqPriority(world, 1) == -1, "an attached table's missing row is not priority -1");
    World_Free(world);
}

static void
test_the_sync_copies_what_is_new(void)
{
    struct WorldSeqSourceToriDraw source;
    struct World* world = World_New();
    struct ToriDraw_Scene* scene = scene_new();
    int const delays[] = { 3, 5, 2, 4 };

    WorldSeqSourceToriDraw_Bind(&source, scene, NULL);
    World_SeqTableAttach(world);
    ToriDraw_SceneAnimationAdd(scene, 11, animation_new(delays, 4, 0));
    WorldSeqSourceToriDraw_Sync(&source, world);

    CHECK(World_SeqFrameCount(world, 11) == 4, "a registered seq has no row after a sync");
    CHECK(World_SeqFrameDuration(world, 11, 1) == 5, "frame 1 is not its own delay");
    CHECK(World_SeqFrameStep(world, 11) == 3, "frame_step was not copied");
    CHECK(World_SeqMaxLoops(world, 11) == 99, "max_loops 0 is not 99");
    CHECK(World_SeqPriority(world, 11) == 7, "priority was not copied");
    CHECK(World_SeqDuplicateBehavior(world, 11) == 2, "replay mode was not copied");
    CHECK(World_SeqFrameCount(world, 12) == 0, "a seq not registered has a row");

    ToriDraw_SceneAnimationAdd(scene, 12, animation_new(delays, 2, 0));
    CHECK(World_SeqFrameCount(world, 12) == 0, "a row appeared before the sync");
    WorldSeqSourceToriDraw_Sync(&source, world);
    CHECK(World_SeqFrameCount(world, 12) == 2, "the next sync did not copy the new seq");
    CHECK(world->seq_table.source_cursor == 2, "the cursor is not at the log's end");

    /* A seq a second load registers again keeps its first row. */
    WorldSeqSourceToriDraw_Sync(&source, world);
    CHECK(World_SeqFrameCount(world, 11) == 4, "a re-sync changed a row");

    CHECK(WorldSeqSourceToriDraw_TotalDuration(&source, 11) == 3 + 5 + 2 + 4 + 1,
          "loop is %d cycles, want sum(delay) + 1 = 15", WorldSeqSourceToriDraw_TotalDuration(&source, 11));
    CHECK(WorldSeqSourceToriDraw_TotalDuration(&source, 11) != 3 + 5 + 2 + 4 + 4,
          "loop equals sum(delay + 1); that overstates it by frame_count - 1");
    CHECK(WorldSeqSourceToriDraw_TotalDuration(&source, 99) == 1, "an unloaded seq's loop is not one cycle");
    CHECK(WorldSeqSourceToriDraw_TotalDuration(&source, -1) == 1, "a negative seq id's loop is not one cycle");

    World_Free(world);
    ToriDraw_SceneFree(scene);
}

static void
test_a_nonpositive_delay_is_one_cycle(void)
{
    struct WorldSeqSourceToriDraw source;
    struct World* world = World_New();
    struct ToriDraw_Scene* scene = scene_new();
    int const delays[] = { 0, -4, 6 };

    WorldSeqSourceToriDraw_Bind(&source, scene, NULL);
    ToriDraw_SceneAnimationAdd(scene, 3, animation_new(delays, 3, 0));
    WorldSeqSourceToriDraw_Sync(&source, world);

    CHECK(World_SeqFrameDuration(world, 3, 0) == 1, "a zero delay is not one cycle");
    CHECK(World_SeqFrameDuration(world, 3, 1) == 1, "a negative delay is not one cycle");
    CHECK(World_SeqFrameDuration(world, 3, 2) == 6, "a real delay is not itself");
    /* Frame == frame_count is the boundary that matters: the fixture puts a
     * real delay just past the end. */
    CHECK(World_SeqFrameDuration(world, 3, -1) == 1, "frame -1 is not one cycle");
    CHECK(World_SeqFrameDuration(world, 3, 3) == 1, "the frame at frame_count was read");
    CHECK(World_SeqFrameDuration(world, 3, 99) == 1, "a frame past the end is not one cycle");
    /* 1 + 1 + 6, then the loop's own +1. */
    CHECK(WorldSeqSourceToriDraw_TotalDuration(&source, 3) == 9,
          "loop with non-positive delays is %d cycles, want 9", WorldSeqSourceToriDraw_TotalDuration(&source, 3));

    World_Free(world);
    ToriDraw_SceneFree(scene);
}

static void
test_a_skeletal_seq_has_no_per_frame_delays(void)
{
    struct WorldSeqSourceToriDraw source;
    struct World* world = World_New();
    struct ToriDraw_Scene* scene = scene_new();

    WorldSeqSourceToriDraw_Bind(&source, scene, NULL);
    ToriDraw_SceneAnimationAdd(scene, 5, animation_new(NULL, 10, 1));
    WorldSeqSourceToriDraw_Sync(&source, world);

    CHECK(World_SeqFrameCount(world, 5) == 10, "skeletal frame_count is not 10");
    CHECK(World_SeqFrameDuration(world, 5, 4) == 1, "a skeletal frame is not one cycle");
    /* Not 11: the classic walk's +1 has no skeletal counterpart. */
    CHECK(WorldSeqSourceToriDraw_TotalDuration(&source, 5) == 10,
          "a 10-frame skeletal loop is %d cycles, want 10", WorldSeqSourceToriDraw_TotalDuration(&source, 5));

    World_Free(world);
    ToriDraw_SceneFree(scene);
}

static void
test_a_spotanim_waits_for_its_answer(void)
{
    struct World* world = World_New();
    int const* ids;

    CHECK(World_SeqSpotanim(world, 40) == -1, "an unattached table answered a spotanim");
    CHECK(World_SeqTableSpotanimPending(world, &ids) == 0, "an unattached table queued a spotanim");

    World_SeqTableAttach(world);
    CHECK(World_SeqSpotanim(world, 40) == -1, "a spotanim nobody answered resolved");
    CHECK(World_SeqSpotanim(world, 40) == -1, "asking twice resolved it");
    CHECK(World_SeqTableSpotanimPending(world, &ids) == 1 && ids[0] == 40, "the spotanim is not pending once");
    World_SeqTableSetSpotanim(world, 40, 11);
    CHECK(World_SeqTableSpotanimPending(world, &ids) == 0, "an answered spotanim is still pending");
    CHECK(World_SeqSpotanim(world, 40) == 11, "the answer is not the seq");

    /* Its seq lands as a failed load: no frames, nothing to play. */
    {
        struct World_SeqInfo info = { .frame_count = 0, .max_loops = 99, .priority = 5,
                                      .duplicate_behavior = -1, .preanim_move = -1,
                                      .postanim_move = -1 };
        World_SeqTableSet(world, 11, &info);
    }
    CHECK(World_SeqSpotanim(world, 40) == WORLD_SPOTANIM_SEQ_NONE,
          "a spotanim whose seq failed to load still plays");
    World_Free(world);
}

int
main(void)
{
    test_a_seq_with_no_row_answers_wait();
    test_the_sync_copies_what_is_new();
    test_a_nonpositive_delay_is_one_cycle();
    test_a_skeletal_seq_has_no_per_frame_delays();
    test_a_spotanim_waits_for_its_answer();

    if( g_failures )
    {
        printf("world_seq_source_toridraw_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("world_seq_source_toridraw_test: OK\n");
    return 0;
}
