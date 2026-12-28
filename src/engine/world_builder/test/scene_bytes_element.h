#ifndef SCENE_BYTES_ELEMENT_H
#define SCENE_BYTES_ELEMENT_H

/* What a build decides of an element, but for its model: how the scene lays it
 * out, and who is to draw it, is no part of a scene's hash. No padding. */

#include "toridraw_types.h"

struct SceneBytesElement
{
    struct ToriDraw_Position place;
    int32_t scene_id;
    int32_t skeletal_play_frames;
    int32_t anim_seq_id;
    int32_t anim_frame;
    int32_t anim_cycle;
    int32_t anim2_seq_id;
    int32_t anim2_frame;
    int32_t dynamic;
    int32_t is_skeletal;
    int32_t anim_external;
    int32_t anim_loop;
    int32_t pick_aabb;
};

#endif
