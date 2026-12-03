#ifndef SRC_ENGINE_WORLD_SEQ_SOURCE_TORIDRAW_H
#define SRC_ENGINE_WORLD_SEQ_SOURCE_TORIDRAW_H

/**
 * World's seq table, filled from the scene's animation registry.
 *
 * World steps animations by facts it owns (world/world_seq_table.h): how long
 * a frame lasts, how many there are, the priority, what a spotanim plays. It
 * does not ask anyone. This copies them in: every seq the scene has
 * registered since the last sync, and an answer for every spotanim id World
 * is waiting on. The App syncs before each entity update and before each
 * cycle, the points where World reads them.
 *
 * A seq not resident yet has no row, and World's defaults freeze the track
 * rather than race it. An unloaded seq is not an error -- the loader is
 * asynchronous and the App requests it on World's SeqWanted event -- so the
 * track waits where it is until the sync that copies its row.
 *
 * The binding is two pointers: the scene and the provider.
 */

#include "engine/cache_provider.h"
#include "toridraw_scene.h"
#include "world/world.h"

struct WorldSeqSourceToriDraw
{
    struct ToriDraw_Scene* scene;
    struct CacheProvider* provider;
};

/** Point the source at the scene and provider it should read. */
void
WorldSeqSourceToriDraw_Bind(
    struct WorldSeqSourceToriDraw* source,
    struct ToriDraw_Scene* scene,
    struct CacheProvider* provider);

/**
 * Copy into `world`'s seq table every seq the scene registered since this
 * world's last sync, and answer every spotanim it is waiting on that can be
 * drawn now (its type, and its model if it has one, resident). Cheap when
 * nothing changed: the registry's log has not grown and nothing is pending.
 */
void
WorldSeqSourceToriDraw_Sync(
    struct WorldSeqSourceToriDraw const* source,
    struct World* world);

/**
 * The resident animation for `seq_id`, or NULL when the scene has no scene, a
 * negative id, or has not loaded that seq yet.
 *
 * Exposed because the caller has its own reasons to reach an animation -- the
 * world-entity hull bob samples the skeletal root bone directly -- and both
 * paths must agree about which registry answers.
 */
struct ToriDraw_Animation*
WorldSeqSourceToriDraw_Animation(
    struct WorldSeqSourceToriDraw const* source,
    int seq_id);

/**
 * Total client cycles one loop of a seq takes TO PLAY HERE.
 *
 * It has to agree with whatever actually steps the frames, which is
 * ToriDraw_AnimationAdvanceObjectCycles, and that implements the rev239
 * `while (cycle > delay) cycle -= delay` walk -- not Client-TS MapSpotAnim's
 * `getDuration(frame) + 1` subtraction.
 *
 * The two differ by one cycle per frame. Trace the rev239 walk: from a zero
 * counter the first frame needs delay+1 cycles to trip a STRICT `>`, and it
 * then leaves 1 behind, so every later frame costs exactly its own delay. The
 * loop is therefore sum(delay) + 1 cycles long, where summing (delay + 1)
 * would be sum(delay) + frame_count.
 *
 * Overstating it by frame_count - 1 is not harmless: the sequence ends, the
 * element drops its animation and snaps back to the un-posed base model, and
 * a free-standing spotanim then sits frozen in that pose until its lifetime
 * finally expires. On a 37-frame splash that is 36 cycles of dead frame --
 * the visible "it plays, then freezes" at the end of every map spotanim.
 *
 * A SKELETAL (Animaya) sequence is frame_count cycles, without the +1. The
 * rev239 maya branch (Statics.method5261) steps the frame once a cycle and
 * finishes the graphic the cycle it reaches the count; the scene's skeletal
 * step drops the animation on that same cycle. One cycle more and the World
 * keeps the element for a cycle after its animation is gone, which draws the
 * un-posed model once: the flash on every tile a Wardens sweep strike had
 * just left (`spotanim_amascut01_strike01`, 60 frames).
 *
 * `delay <= 0` counts as 1 because the advance treats it that way. Never less
 * than 1, including for a seq that is not resident.
 */
int
WorldSeqSourceToriDraw_TotalDuration(
    struct WorldSeqSourceToriDraw const* source,
    int seq_id);

#endif /* SRC_ENGINE_WORLD_SEQ_SOURCE_TORIDRAW_H */
