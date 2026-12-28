#include "trspk_anim_track.h"
#include "../trspk_alloc.h"
#include "trspk_pose.h"
#include "toridraw_element_id.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
trspk_anim_tracks_free(struct TRSPK_AnimTracks* tracks)
{
    if( !tracks )
        return;
    TRSPK_FREE(tracks->tracks);
    tracks->tracks = NULL;
    tracks->cap = 0u;
}

/* The slot of (element_id, anim_index), or NULL when the table has no room
 * for it (grow = false). */
static struct TRSPK_AnimTrack*
trspk_anim_track_slot(
    struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index,
    bool grow)
{
    int const index = ToriDraw_ElementIndexOfRaw(element_id);
    assert(index >= 0);
    assert(anim_index >= 0);
    assert(anim_index < TRSPK_POSE_TRACK_COUNT);
    if( (uint32_t)index >= tracks->cap )
    {
        if( !grow )
            return NULL;
        uint32_t cap = tracks->cap ? tracks->cap : 1024u;
        while( cap <= (uint32_t)index )
            cap *= 2u;
        struct TRSPK_AnimTrack* grown = (struct TRSPK_AnimTrack*)TRSPK_REALLOC(
            tracks->tracks, (size_t)cap * TRSPK_POSE_TRACK_COUNT * sizeof(*grown));
        assert(grown);
        for( size_t i = (size_t)tracks->cap * TRSPK_POSE_TRACK_COUNT;
             i < (size_t)cap * TRSPK_POSE_TRACK_COUNT; i++ )
            grown[i].element_id = -1;
        tracks->tracks = grown;
        tracks->cap = cap;
    }
    return &tracks->tracks[(size_t)index * TRSPK_POSE_TRACK_COUNT + (size_t)anim_index];
}

void
trspk_anim_track_announce(
    struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index,
    void const* model,
    void const* animation,
    const struct ToriDraw_Position* world_position)
{
    struct TRSPK_AnimTrack* track;
    assert(tracks);
    assert(model);
    assert(animation);
    assert(world_position);
    track = trspk_anim_track_slot(tracks, element_id, anim_index, true);
    /* By element INDEX (ToriDraw_ElementIndexOfRaw), not the id as given: an
     * adoption's loads carry the scene's untagged index while the frame's
     * draws carry the world's tagged id (kind in the top bits). Two live
     * elements never share an index, so the index is the identity. */
    track->element_id = ToriDraw_ElementIndexOfRaw(element_id);
    track->announced_id = element_id;
    track->model = model;
    track->animation = animation;
    track->world_position = *world_position;
}

const struct TRSPK_AnimTrack*
trspk_anim_track_match(
    const struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index,
    void const* model,
    void const* animation)
{
    int const index = ToriDraw_ElementIndexOfRaw(element_id);
    struct TRSPK_AnimTrack const* track;
    assert(tracks);
    assert(anim_index >= 0);
    assert(anim_index < TRSPK_POSE_TRACK_COUNT);
    if( index < 0 || (uint32_t)index >= tracks->cap )
        return NULL;
    track = &tracks->tracks[(size_t)index * TRSPK_POSE_TRACK_COUNT + (size_t)anim_index];
    if( track->element_id != index || track->animation != animation || track->model != model )
        return NULL;
    return track;
}

void
trspk_anim_track_forget(
    struct TRSPK_AnimTracks* tracks,
    int element_id,
    int anim_index)
{
    struct TRSPK_AnimTrack* track;
    assert(tracks);
    if( element_id < 0 )
        return;
    track = trspk_anim_track_slot(tracks, element_id, anim_index, false);
    if( track )
        track->element_id = -1;
}

void
trspk_anim_track_forget_element(
    struct TRSPK_AnimTracks* tracks,
    int element_id)
{
    for( int anim_index = 0; anim_index < TRSPK_POSE_TRACK_COUNT; anim_index++ )
        trspk_anim_track_forget(tracks, element_id, anim_index);
}

void
trspk_anim_track_forget_all(struct TRSPK_AnimTracks* tracks)
{
    assert(tracks);
    for( size_t i = 0; i < (size_t)tracks->cap * TRSPK_POSE_TRACK_COUNT; i++ )
        tracks->tracks[i].element_id = -1;
}

void
trspk_anim_tracks_shift(
    struct TRSPK_AnimTracks* tracks,
    int x,
    int z)
{
    assert(tracks);
    for( size_t i = 0; i < (size_t)tracks->cap * TRSPK_POSE_TRACK_COUNT; i++ )
    {
        if( tracks->tracks[i].element_id < 0 )
            continue;
        tracks->tracks[i].world_position.x += x;
        tracks->tracks[i].world_position.z += z;
    }
}
