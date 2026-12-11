#ifndef RSCACHE_PORCELAIN_ANIM_H
#define RSCACHE_PORCELAIN_ANIM_H

/*
 * Porcelain (src/porcelain/README.md): loads AND decodes, from an open dat2
 * disk. The plumbing it calls is public; an application that loads its own
 * bytes calls that instead. Plumbing never includes this header.
 *
 * Frames, framemaps (skeletons) and animaya (maya skeletal animations).
 */

struct RSCache_Dat2Disk;
struct RSCache_Dat2Frame;
struct RSCache_Dat2Framemap;
struct RSCache_Dat2AnimMaya;

/** Load frame archive `frame_id` from the animations table and decode it with
 *  the disk's profile (RSCache_Dat2FrameNewDecodeProfile). NULL, with a
 *  message, when the archive is absent. */
struct RSCache_Dat2Frame*
RSCache_PorcelainDat2FrameNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int frame_id,
    struct RSCache_Dat2Framemap* framemap);

/** Load framemap archive `framemap_id` from the skeletons table and decode it
 *  with the disk's profile (RSCache_Dat2FramemapNewDecodeProfile). NULL, with a
 *  message, when the archive is absent. */
struct RSCache_Dat2Framemap*
RSCache_PorcelainDat2FramemapNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int framemap_id);

/** Load and decode one idx22 archive, returning NULL on failure (and, without
 *  a message, when the cache has no animaya table). */
struct RSCache_Dat2AnimMaya*
RSCache_PorcelainDat2AnimMayaNewFromCache(
    struct RSCache_Dat2Disk* cache,
    int anim_maya_id);

#endif
