#include "coop/kinds/coop_kinds.h"

#include "coop/kinds/coop_archive_read.h"
#include "coop/kinds/coop_model_decode.h"
#include "coop/kinds/coop_sample_decode.h"
#include "coop/kinds/coop_sequence_decode.h"
#include "coop/kinds/coop_sound_render.h"
#include "coop/kinds/coop_sprite_decode.h"
#include "coop/kinds/coop_worldmap_decode.h"

static struct CoopSealedKind const k_kinds[COOP_KIND_COUNT] = {
    [COOP_KIND_SOUND_RENDER] = COOP_SOUND_RENDER_KIND,
    [COOP_KIND_SAMPLE_DECODE] = COOP_SAMPLE_DECODE_KIND,
    [COOP_KIND_WORLDMAP_DECODE] = COOP_WORLDMAP_DECODE_KIND,
    [COOP_KIND_MODEL_DECODE] = COOP_MODEL_DECODE_KIND,
    [COOP_KIND_SPRITE_DECODE] = COOP_SPRITE_DECODE_KIND,
    [COOP_KIND_SEQUENCE_DECODE] = COOP_SEQUENCE_DECODE_KIND,
    [COOP_KIND_ARCHIVE_READ] = COOP_ARCHIVE_READ_KIND,
};

struct CoopSealedKind const*
Coop_Kinds(void)
{
    return k_kinds;
}

void
Coop_KindsPrepare(void)
{
    for( int i = 0; i < COOP_KIND_COUNT; i++ )
        if( k_kinds[i].prepare )
            k_kinds[i].prepare();
}
