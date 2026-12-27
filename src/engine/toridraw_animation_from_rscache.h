#ifndef ENGINE_TORIDRAW_ANIMATION_FROM_RSCACHE_H
#define ENGINE_TORIDRAW_ANIMATION_FROM_RSCACHE_H

#include <stdint.h>

struct ToriDraw_Animation;
struct ToriDraw_SkeletalAnim;
struct RSCache_Dat2Framemap;
struct RSCache_Dat2Frame;
struct RSCache_Dat1AnimBase;
struct RSCache_Dat1AnimFrame;
struct RSCache_Dat2AnimMaya;
struct RSCache_Dat2SkeletalBase;

/*
 * Assemble a render-ready classic ToriDraw_Animation from a decoded framemap
 * (the rigging) and an ordered array of decoded frames (one per sequence frame),
 * with per-frame delays and the sequence loop-back offset (frame_step) from the
 * sequence config. Deep-copies into freshly owned ToriDraw arrays; the RSCache
 * inputs may be freed afterwards. Returns NULL on bad input.
 */
struct ToriDraw_Animation*
ToriDraw_AnimationFromRSCache(
    struct RSCache_Dat2Framemap const* framemap,
    struct RSCache_Dat2Frame const* const* frames,
    int const* delays,
    int frame_count,
    int frame_step);

/* The type of transform `group` as it is drawn, for who lays an animation out
 * itself (coop/kinds/coop_sequence_decode.c). */
uint8_t
ToriDraw_AnimTypeFromFramemap(
    struct RSCache_Dat2Framemap const* framemap,
    int group);

/*
 * Same assembly from dat1 inputs. A dat1 animation archive already pairs its
 * frames with the base they were built against (dat2 splits those into a
 * separate framemap group), so the caller passes the base plus the frames the
 * sequence selected, in sequence order.
 */
struct ToriDraw_Animation*
ToriDraw_AnimationFromRSCacheDat1(
    struct RSCache_Dat1AnimBase const* base,
    struct RSCache_Dat1AnimFrame const* const* frames,
    int const* delays,
    int frame_count,
    int frame_step);

/*
 * Bake an Animaya (skeletal) sequence into a render-ready ToriDraw_SkeletalAnim:
 * one column-major 4x4 skinning matrix per (frame, bone), and per frame the
 * value of each transparency curve that drives an alpha group. The maya curves
 * supply the animated channels, the skeletal base the bind pose everything
 * else falls back to, and the framemap the rig rides in its alpha groups' types
 * and face labels (the rev-239 client reads both off one SeqBase, class129).
 * Owns what it bakes; the RSCache inputs may be freed afterwards.
 * `frame_limit` > 0 bakes only the frames before it (RSCache_Dat2SkeletalBaseBake);
 * 0 bakes the whole curve set.
 * Returns NULL when the animation bakes to nothing.
 */
struct RSCache_Dat2Framemap;
struct ToriDraw_SkeletalAnim*
ToriDraw_SkeletalAnimFromRSCache(
    int seq_id,
    struct RSCache_Dat2AnimMaya const* maya,
    struct RSCache_Dat2SkeletalBase* base,
    struct RSCache_Dat2Framemap const* framemap,
    int frame_limit);

#endif
