#ifndef TORIDRAW_ANIMATION_H
#define TORIDRAW_ANIMATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ToriDraw_AnimBase
{
    int length;
    uint8_t* types;
    uint8_t** bone_groups;
    uint16_t* bone_group_lengths;
};

struct ToriDraw_AnimFrame
{
    int id;
    int length;
    int16_t* groups;
    int16_t* x;
    int16_t* y;
    int16_t* z;
    int delay;
};

/*
 * One sound a sequence frame emits.
 *
 * `radius` is the reference's `location` field, and the name here is the one
 * the client's own use justifies: `addSequenceSoundEffect` packs it into the
 * low byte of a `(radius | tileZ << 8 | tileX << 16)` word, and the sound queue
 * reads that byte back as `(word & 255) * 128` -- an audible range in fine
 * units, beyond which the sound is discarded rather than attenuated. It is not
 * a position or a placement mode; 3,906 of osrs239's 4,329 frame sounds carry
 * one, and the 423 that do not are audible essentially nowhere.
 *
 * `weight` (rev226+) is a relative likelihood among the sounds sharing a frame.
 * A frame with several entries plays *one* of them, chosen in proportion; 67
 * osrs239 frames have up to six alternatives.
 */
struct ToriDraw_AnimFrameSound
{
    int id;
    int loops;
    int radius;
    int retain;
    int weight;
};

/*
 * Frame index -> sound, sorted by frame index, with **repeats allowed**: a
 * frame carrying several alternative sounds appears once per alternative, in a
 * contiguous run. Consumers must widen a hit to its whole run rather than stop
 * at the first match.
 */
struct ToriDraw_AnimFrameSoundMap
{
    int* frame_indices;
    struct ToriDraw_AnimFrameSound* sounds;
    int count;
};

struct ToriDraw_Animation
{
    /* It and everything it points to but `skeletal` are one allocation, at its start. */
    bool one_block;
    struct ToriDraw_AnimBase* base;
    struct ToriDraw_AnimFrame* frames;
    int frame_count;
    /* Sequence loop-back offset (config opcode 2). At end of playback the frame
     * index becomes (frame_count - frame_step), clamped to 0 if out of range.
     * -1 or 0 => full loop to frame 0. */
    int frame_step;

    /* Sequence-config metadata (reference SeqType), carried so entity anim
     * stepping and the walkmerge blend need no cache access at draw time.
     * Populated via ToriDraw_AnimationSetSeqMeta; zero/NULL when the source
     * config had none. */
    /** Ascending transform-group ids driven by the SECONDARY (walk) seq when
     * this animation plays as primary, 9999999-terminated (seq opcode 3).
     * NULL = no merge: primary drives every group. Owned. */
    int* walkmerge;
    /** The skeletal walkmerge (seq opcode 17): [256] by bone index, true where
     * the SECONDARY (walk) seq poses the bone while this one plays as primary
     * (rev-241 class394.field4919, read by class128.method4376). NULL = no
     * merge: a skeletal primary poses every bone. Owned. */
    bool* maya_masks;
    int priority;           /* seq opcode 5 (reference default 5) */
    int max_loops;          /* seq opcode 8 (reference default 99) */
    int preanim_move;       /* seq opcode 9 (PreanimMove) */
    int postanim_move;      /* seq opcode 10 (PostanimMove) */
    int duplicate_behavior; /* seq opcode 11 (RestartMode) */
    /** Whether the model stretches vertically along its motion while this seq
     * plays as the primary animation (reference SeqType.stretches, seq opcode
     * 13). Drives the entity's forward draw-padding: a stretching action makes
     * the model reach a tile ahead, so the painter must register it over that
     * extra tile or it draws in front of a wall it should sit behind. 0/1. */
    int stretches;
    /** Held-item overrides while this seq plays as the primary animation
     * (reference SeqType.replaceheldleft/right, opcodes 6/7). A value >= 0
     * replaces the player appearance's left-hand (slot 5) / right-hand (slot 3)
     * item for the model build; a small value (< 0x100) draws no model there,
     * i.e. the held item is hidden. -1 => leave the worn item as-is. */
    int replaceheldleft;
    int replaceheldright;
    /** Seq opcode 16 (rev 226+): how far the actor playing this seq is LIFTED,
     * in model units. The deob subtracts it from an actor's draw height
     * (Renderable.draw, `var5 - method1181()`) and adds it to the overhead
     * anchor (Actor.method3494, `logicalHeight + method1181()`); method1181
     * reads it off the active action seq, else the movement seq. 0 = none. */
    int vertical_offset;
    /** Skeletal (Animaya) rather than classic frame/framemap: `base`/`frames` are
     * NULL and posing goes through ToriDraw_ModelAnimateSkeletal. `frame_count`
     * still bounds playback, one frame a cycle, so the frame steppers need no
     * special case. */
    bool is_skeletal;
    /** Where its matrices are made from: the cache's id of its curves, and how many
     * ticks of them it can show. */
    int skeletal_id;
    int skeletal_ticks;
    /** A skeletal one's matrices. They come after the rest and may go again
     * (ToriDraw_SceneSkeletalSet): NULL while they are not here, and nothing can be
     * posed. Owned. */
    struct ToriDraw_SkeletalAnim* skeletal;
    /** The scene's clock when they were last shown (ToriDraw_SceneSkeletalTick). */
    uint32_t skeletal_shown;
    /** Frame sounds loaded from the sequence config (cache opcode 18 and per-frame
     * sound= entries). The animation tick queues these through RS_Audio_Synth
     * when each frame is stepped. Owned. */
    struct ToriDraw_AnimFrameSoundMap frame_sounds;
};

/* Seq-config values to attach to an assembled animation. walkmerge (may be
 * NULL) is deep-copied up to its 9999999 sentinel. */
struct ToriDraw_AnimSeqMeta
{
    int const* walkmerge;
    bool const* maya_masks; /* [256], may be NULL; copied */
    int priority;
    int max_loops;
    int preanim_move;
    int postanim_move;
    int duplicate_behavior;
    int replaceheldleft;
    int replaceheldright;
    int stretches;
    int vertical_offset;
};

void
ToriDraw_AnimationSetSeqMeta(
    struct ToriDraw_Animation* anim,
    struct ToriDraw_AnimSeqMeta const* meta);

/**
 * Advance one frame for a scene DynamicObject (a location animation).  At the
 * end of its frame list the client subtracts SeqType.frameStep; an invalid
 * result means the DynamicObject drops its sequence and returns to its static
 * model.  Returns false in that latter case.
 */
bool
ToriDraw_AnimationAdvanceObjectFrame(struct ToriDraw_Animation const* anim, int* frame);

/** Advance a DynamicObject-style sequence by client cycles. `frame_cycle` is
 * the elapsed time within the current frame. A frame remains current while
 * frame_cycle <= its cache length; crossing the boundary preserves the
 * remainder, matching the rev239 sequence player. Returns false when the
 * sequence terminates because it has no valid frame step. */
bool
ToriDraw_AnimationAdvanceObjectCycles(
    struct ToriDraw_Animation const* anim,
    int* frame,
    int* frame_cycle,
    int cycles);

/** Advance a *looping* sequence by client cycles: a projectile or a map
 * spotanim, not a DynamicObject. Reference ClientProj.move / MapSpotAnim.update
 * both wrap `animFrame` to 0 at the end of the frame list unconditionally —
 * they never consult SeqType.frameStep and never drop the sequence. Sharing the
 * DynamicObject advance here is wrong twice over: a projectile whose seq has no
 * valid frame step (frameStep -1 is the common case) loses its animation part
 * way through the flight and snaps back to the model's un-posed bind pose,
 * which for a spotanim model that hides geometry by scaling it to zero means
 * the hidden parts reappear mid-air.
 *
 * Always returns having advanced; there is no terminating case. */
void
ToriDraw_AnimationAdvanceLoopCycles(
    struct ToriDraw_Animation const* anim,
    int* frame,
    int* frame_cycle,
    int cycles);

void
ToriDraw_AnimationFree(struct ToriDraw_Animation* anim);

/**
 * One baked per-(frame, bone) 4x4 float matrix track, stored densely.
 *
 * A bone's matrix holds still for runs of frames: every frame for a bone no
 * curve drives (and, in the palette, every bone whose whole parent chain is
 * undriven), and for the stretches where its curves are flat. So the track
 * keeps each bone's DISTINCT consecutive matrices once, bone-major:
 *
 *   pool[(bone_base[bone] + index[frame * bone_count + bone]) * 16 .. +15]
 *
 * `index` is that bone's run number at that frame (0 .. its run count - 1,
 * so a u16 holds any track of up to 65,536 frames). Runs are found by
 * comparing bytes, so every (frame, bone) reads back the exact bits the bake
 * produced: the dense form changes no output, only where the bits live.
 *
 * One block, owned by `bone_base` unless it has a `holder`: [bone_base u32 x
 * bone_count][index u16 x frame_count * bone_count][pad to 16][pool].
 */
struct ToriDraw_SkeletalTrack
{
    int frame_count;
    int bone_count;
    int pool_count;     /* distinct matrices in `pool` */
    uint32_t* bone_base; /* [bone_count]; owns the block */
    uint16_t* index;     /* [frame_count * bone_count] */
    float* pool;         /* [pool_count * 16], column-major 4x4 */
    /* What the block is a part of, and how to let go of that; NULL: it is the
     * track's own. */
    void* holder;
    void (*holder_free)(void* holder);
};

/** The matrix of `bone` at `frame`: 16 floats, column-major. */
static inline const float*
ToriDraw_SkeletalTrackMatrix(
    const struct ToriDraw_SkeletalTrack* track,
    int frame,
    int bone)
{
    size_t const at = (size_t)frame * (size_t)track->bone_count + (size_t)bone;
    return &track->pool[((size_t)track->bone_base[bone] + track->index[at]) * 16];
}

/** Whether the track holds anything (a zeroed track does not). */
static inline bool
ToriDraw_SkeletalTrackBaked(const struct ToriDraw_SkeletalTrack* track)
{
    return track->bone_base != NULL;
}

/*
 * Building a track one frame at a time, in frame order: Begin, then Push
 * exactly `frame_count` frames of [bone_count * 16] floats, then End. The
 * builder holds only the distinct matrices seen so far, in chunks: as they grow
 * nothing is moved.
 */
#define TORIDRAW_SKELETAL_CHUNK 1024

struct ToriDraw_SkeletalTrackBuilder
{
    int frame_count;
    int bone_count;
    int frames_pushed;
    int pool_count;
    int chunk_cap;
    /* [chunk_cap] of [TORIDRAW_SKELETAL_CHUNK * 16]: in push order. */
    float** chunks;
    /* [chunk_cap * TORIDRAW_SKELETAL_CHUNK]: the bone each is for. */
    uint16_t* owner;
    int placed; /* of them, laid out (ToriDraw_SkeletalTrackLay) */
    int* last;         /* [bone_count], the bone's latest pool entry */
    uint16_t* runs;    /* [bone_count], the bone's run count so far */
    uint16_t* index;   /* [frame_count * bone_count] */
};

void
ToriDraw_SkeletalTrackBegin(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    int frame_count,
    int bone_count);

void
ToriDraw_SkeletalTrackPush(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    const float* frame_matrices);

/** Lays the track out bone-major into one block and releases the builder. */
void
ToriDraw_SkeletalTrackEnd(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    struct ToriDraw_SkeletalTrack* track_out);

/** End in steps: the bytes the finished track is, then Lay, with a block of that many
 * bytes that the caller has (16-aligned; it owns the block), until it returns true.
 * A call places `matrices` of them. */
size_t
ToriDraw_SkeletalTrackBuilderBytes(const struct ToriDraw_SkeletalTrackBuilder* builder);

bool
ToriDraw_SkeletalTrackLay(
    struct ToriDraw_SkeletalTrackBuilder* builder,
    void* block,
    int matrices);

/** Gives up a track half built. A zeroed builder is a no-op. */
void
ToriDraw_SkeletalTrackAbandon(struct ToriDraw_SkeletalTrackBuilder* builder);

/** A finished track's fields, over the block its bytes are in. */
void
ToriDraw_SkeletalTrackOver(
    struct ToriDraw_SkeletalTrack* track_out,
    void* block,
    int frame_count,
    int bone_count,
    int pool_count);

/** A track from a whole [frame_count * bone_count * 16] array (tests, and any
 *  caller that already has one). */
void
ToriDraw_SkeletalTrackFromArray(
    struct ToriDraw_SkeletalTrack* track_out,
    const float* matrices,
    int frame_count,
    int bone_count);

/** Release the block and zero the track. A zeroed track is a no-op. */
void
ToriDraw_SkeletalTrackFree(struct ToriDraw_SkeletalTrack* track);

/** Bytes the track's block holds. */
size_t
ToriDraw_SkeletalTrackBytes(const struct ToriDraw_SkeletalTrack* track);

/**
 * A baked skeletal (Animaya) animation.
 *
 * ToriDraw_SkeletalTrackMatrix(&palette, frame, bone) is the column-major 4x4
 * float skinning matrix for that bone at that frame.
 */
struct ToriDraw_SkeletalAnim
{
    /* It and what it points to but the tracks' blocks are one allocation. */
    bool one_block;
    int id;
    int bone_count;
    int frame_count;
    struct ToriDraw_SkeletalTrack palette;
    /* Transparency (rev-239 class144.method4834): the framemap groups of type 5
     * that the animation drives with a TRANSPARENCY curve. Each frame adds
     * value * 255 to the alpha of every face carrying one of the group's
     * labels (the model's face_bones), clamped to 0..255. 0 groups: none. */
    int alpha_group_count;
    int* alpha_label_counts; /* [alpha_group_count] */
    int** alpha_labels;      /* [alpha_group_count][alpha_label_counts[g]] */
    float* alpha_values;     /* [frame_count * alpha_group_count] */
    /* The walkmerge half (ToriDraw_ModelAnimateSkeletalMasked). The palette
     * has the hierarchy multiplied in, so a pose that takes some bones from
     * another animation needs each bone's own matrix and the rig to compose
     * them through (rev-241 class128.method4376, class174.method5804). */
    int base_id;          /* the SeqBase the rig is from */
    int* parents;         /* [bone_count], -1 = root */
    struct ToriDraw_SkeletalTrack locals; /* animMatrix per (frame, bone) */
    float* inverse_binds; /* [bone_count * 16] this animation's pose */
};

/* Whether `walk` can pose bones of `action`'s rig: the walk seq's curves are
 * applied to the action's skeleton by bone index (class394.method9194 hands
 * the walk anim the action's class148). */
static inline bool
ToriDraw_SkeletalAnimSharesRig(
    struct ToriDraw_SkeletalAnim const* action,
    struct ToriDraw_SkeletalAnim const* walk)
{
    return action->base_id == walk->base_id && action->bone_count == walk->bone_count;
}

void
ToriDraw_SkeletalAnimFree(struct ToriDraw_SkeletalAnim* skeletal);

#endif
