#ifndef WORLD_WORLD_SEQ_TABLE_H
#define WORLD_WORLD_SEQ_TABLE_H

/*
 * The sequence facts World steps animations by, as data World owns.
 *
 * World times a track by its seq's frame lengths, loops, priority, replay
 * mode and move rules, and resolves an attached graphic (a spotanim) to the
 * seq it plays. It used to ask for each through a getter vtable into the
 * App's animation registry. Now the App copies each seq into this table when
 * it becomes resident (World_SeqTableSet), and answers each spotanim id World
 * asks about (World_SeqTableSpotanimPending -> World_SeqTableSetSpotanim),
 * before the cycle or the entity update that reads it. World reads only rows.
 *
 * A seq with no row is "not loaded yet", and every reader answers the value
 * that makes the track wait instead of race: no frames, one cycle a frame,
 * no step, 99 loops, priority -1 (the priority gate parks the request),
 * replay mode -1, move rules -1 (neither hold nor abort), no stretch. Rows
 * are never removed: a seq's facts do not change once known, exactly as the
 * registry's first registration wins.
 *
 * A world whose table is not attached (World_SeqTableAttach) has nobody
 * filling it -- a headless test world, a rebuild's staging world -- and
 * answers the same defaults, except priority 5, so a primary is not parked
 * forever waiting for a row that will never come.
 */

#include <stdbool.h>

/* World_SeqTableSpotanim's "resolved, nothing to play": the spotanim has no
 * seq, or its seq failed to load. The world retires the graphic, as the
 * reference does the cycle one comes due without a valid seq (deob Statics
 * ~40085, `var13.method3011()`). */
#define WORLD_SPOTANIM_SEQ_NONE (-2)

/* One seq's facts, as the App hands them in. */
struct World_SeqInfo
{
    int frame_count;
    /* frame_count cycle lengths, each >= 1; NULL when every frame is one
     * cycle (a skeletal seq, or one with no frame table). */
    int const* frame_delays;
    int frame_step;
    /* > 0 */
    int max_loops;
    int priority;
    int duplicate_behavior;
    int preanim_move;
    int postanim_move;
    /* Non-zero when the seq stretches the model along its motion (reference
     * SeqType.stretches): the entity pads its draw footprint forward. */
    int stretches;
    /* The frames that carry a sound, ascending, repeats allowed (one per
     * alternative); NULL / 0 for a silent seq. World reports a crossing of
     * these only (WorldEventKind_AnimFrameSound). */
    int const* sound_frames;
    int sound_frame_count;
};

struct World_SeqRow
{
    bool resident;
    int frame_count;
    /* Index of frame 0's length in World_SeqTable.delays; -1 = every frame
     * one cycle. */
    int delays;
    int frame_step;
    int max_loops;
    int priority;
    int duplicate_behavior;
    int preanim_move;
    int postanim_move;
    int stretches;
    /* Index of the first sound frame in World_SeqTable.sound_frames, and how
     * many; 0 for a silent seq. */
    int sound_frames;
    int sound_frame_count;
};

struct World_SeqTable
{
    bool attached;

    /* Indexed by seq id; grown to the largest id set. */
    struct World_SeqRow* rows;
    int row_cap;
    int* delays;
    int delay_count;
    int delay_cap;
    int* sound_frames;
    int sound_frame_total;
    int sound_frame_cap;

    /* Indexed by spotanim id: its seq, WORLD_SPOTANIM_SEQ_NONE, or one of the
     * two unresolved states (world.c). */
    int* spot_seq;
    int spot_cap;
    /* Spotanim ids asked about and not yet answered, oldest first. */
    int* spot_pending;
    int spot_pending_count;
    int spot_pending_cap;

    /* The filler's own place in whatever it copies rows from (the App: how
     * many entries of the scene's animation log it has copied). World never
     * reads it; it lives here so a new World starts from 0. */
    int source_cursor;
};

struct World;

/** The App will fill this world's table: unknown seqs are "not loaded yet". */
void
World_SeqTableAttach(struct World* world);

/** Copy one resident seq's facts in. A second set of the same id is ignored
 *  (the first registration wins). */
void
World_SeqTableSet(
    struct World* world,
    int seq_id,
    struct World_SeqInfo const* info);

/** The spotanim ids World is waiting on, oldest first. */
int
World_SeqTableSpotanimPending(
    struct World const* world,
    int const** out_ids);

/** Answer a pending spotanim: its seq id, or WORLD_SPOTANIM_SEQ_NONE. */
void
World_SeqTableSetSpotanim(
    struct World* world,
    int spotanim_id,
    int seq_id);

/* Readers, for world.c and world_cycle.c. Each answers the "not loaded yet"
 * default for a seq with no row (see above). */
int World_SeqFrameCount(struct World const* world, int seq_id);
int World_SeqFrameDuration(struct World const* world, int seq_id, int frame);
int World_SeqFrameStep(struct World const* world, int seq_id);
int World_SeqMaxLoops(struct World const* world, int seq_id);
int World_SeqPriority(struct World const* world, int seq_id);
int World_SeqDuplicateBehavior(struct World const* world, int seq_id);
int World_SeqPreanimMove(struct World const* world, int seq_id);
int World_SeqPostanimMove(struct World const* world, int seq_id);
int World_SeqStretches(struct World const* world, int seq_id);
/** Whether `frame` of `seq_id` carries a sound (false with no row). */
bool World_SeqFrameSounds(struct World const* world, int seq_id, int frame);

/**
 * The seq a spotanim plays: its id, WORLD_SPOTANIM_SEQ_NONE, or -1 while the
 * App has not answered (the graphic waits). A first ask queues the id for
 * the App (World_SeqTableSpotanimPending).
 */
int
World_SeqSpotanim(
    struct World* world,
    int spotanim_id);

#endif
