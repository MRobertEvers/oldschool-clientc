#ifndef TRSPK_ANIM_TRACK_H
#define TRSPK_ANIM_TRACK_H

#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * ANIM_LOAD's tracks, by element index, TRSPK_POSE_TRACK_COUNT per element:
 * the model and animation a track was announced with. A track's pose is baked
 * when a draw first asks for it, not every frame of every track when the
 * track is announced -- a region's rebuild announced ~10k poses in one frame
 * (148 ms, 380 MB of static arena) and draws a few hundred. The pointers are
 * compared, never dereferenced: a draw bakes from its own.
 */
struct TRSPK_AnimTrack
{
    int element_id; /* its index (ToriDraw_ElementIndexOfRaw), -1: none */
    int announced_id; /* the id ANIM_LOAD named: the poses are baked under it,
                       * as ANIM_LOAD baked them, so its unloads find them */
    void const* model;
    void const* animation;
    struct ToriDraw_Position world_position; /* ANIM_LOAD's: the bake's placement */
};

struct TRSPK_AnimTracks
{
    struct TRSPK_AnimTrack* tracks;
    uint32_t cap; /* elements */
};

void
trspk_anim_tracks_free(struct TRSPK_AnimTracks* tracks);

/* ANIM_LOAD(element_id, anim_index): the track's poses will be baked from
 * `model` posed by `animation`, placed at `world_position`. */
void
trspk_anim_track_announce(
    struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index,
    void const* model,
    void const* animation,
    const struct ToriDraw_Position* world_position);

/* The track a draw of `element_id` with this model and animation may bake a
 * pose of, or NULL when none was announced for it. */
const struct TRSPK_AnimTrack*
trspk_anim_track_match(
    const struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index,
    void const* model,
    void const* animation);

void
trspk_anim_track_forget(
    struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index);

void
trspk_anim_track_forget_element(
    struct TRSPK_AnimTracks* tracks,
    int element_id);

void
trspk_anim_track_forget_all(struct TRSPK_AnimTracks* tracks);

/* Every track's position by so much: the window's base moved (core/trspk_zone.h
 * THE ANCHOR). */
void
trspk_anim_tracks_shift(
    struct TRSPK_AnimTracks* tracks,
    int x,
    int z);

#endif
