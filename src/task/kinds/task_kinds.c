#include "task/kinds/task_kinds.h"

#include "task/kinds/task_archive_read.h"
#include "task/kinds/task_archive_unpack.h"
#include "task/kinds/task_font_decode.h"
#include "task/kinds/task_model_decode.h"
#include "task/kinds/task_sample_decode.h"
#include "task/kinds/task_sequence_decode.h"
#include "task/kinds/task_skeletal_decode.h"
#include "task/kinds/task_song_unpack.h"
#include "task/kinds/task_sound_render.h"
#include "task/kinds/task_sprite_decode.h"
#include "task/kinds/task_texture_decode.h"
#include "task/kinds/task_world.h"
#include "task/kinds/task_worldmap_decode.h"
#include "task/kinds/task_worldmap_region.h"

static struct TaskSealedKind const k_kinds[TASK_KIND_COUNT] = {
    [TASK_KIND_SOUND_RENDER] = TASK_SOUND_RENDER_KIND,
    [TASK_KIND_SAMPLE_DECODE] = TASK_SAMPLE_DECODE_KIND,
    [TASK_KIND_WORLDMAP_DECODE] = TASK_WORLDMAP_DECODE_KIND,
    [TASK_KIND_MODEL_DECODE] = TASK_MODEL_DECODE_KIND,
    [TASK_KIND_SPRITE_DECODE] = TASK_SPRITE_DECODE_KIND,
    [TASK_KIND_SEQUENCE_DECODE] = TASK_SEQUENCE_DECODE_KIND,
    [TASK_KIND_ARCHIVE_READ] = TASK_ARCHIVE_READ_KIND,
    [TASK_KIND_FONT_DECODE] = TASK_FONT_DECODE_KIND,
    [TASK_KIND_TEXTURE_DECODE] = TASK_TEXTURE_DECODE_KIND,
    [TASK_KIND_WORLDMAP_REGION] = TASK_WORLDMAP_REGION_KIND,
    [TASK_KIND_SONG_UNPACK] = TASK_SONG_UNPACK_KIND,
    [TASK_KIND_WORLD_REGION] = TASK_WORLD_REGION_KIND,
    [TASK_KIND_WORLD_ZONE] = TASK_WORLD_ZONE_KIND,
    [TASK_KIND_SKELETAL_DECODE] = TASK_SKELETAL_DECODE_KIND,
    [TASK_KIND_ARCHIVE_UNPACK] = TASK_ARCHIVE_UNPACK_KIND,
};

struct TaskSealedKind const*
TaskKinds(void)
{
    return k_kinds;
}

void
TaskKinds_Prepare(void)
{
    for( int i = 0; i < TASK_KIND_COUNT; i++ )
        if( k_kinds[i].prepare )
            k_kinds[i].prepare();
}
