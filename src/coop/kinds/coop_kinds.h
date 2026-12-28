#ifndef COOP_KINDS_H
#define COOP_KINDS_H

/*
 * Every kind of sealed task the client starts. A kind's number is the same on
 * every thread, and a worker links this table and nothing of the client.
 */

#include "coop/coop_sealed.h"

enum CoopKind
{
    COOP_KIND_SOUND_RENDER = 0,
    COOP_KIND_SAMPLE_DECODE,
    COOP_KIND_WORLDMAP_DECODE,
    COOP_KIND_MODEL_DECODE,
    COOP_KIND_SPRITE_DECODE,
    COOP_KIND_SEQUENCE_DECODE,
    COOP_KIND_ARCHIVE_READ,
    COOP_KIND_FONT_DECODE,
    COOP_KIND_TEXTURE_DECODE,
    COOP_KIND_WORLDMAP_REGION,
    COOP_KIND_SONG_UNPACK,
    COOP_KIND_WORLD_REGION,
    COOP_KIND_WORLD_ZONE,
    COOP_KIND_SKELETAL_DECODE,
    COOP_KIND_ARCHIVE_UNPACK,
    COOP_KIND_COUNT,
};

/* COOP_KIND_COUNT rows. */
struct CoopSealedKind const*
Coop_Kinds(void);

/* Make the tables the kinds read: on this module's first thread, before a
 * second runs any of them. */
void
Coop_KindsPrepare(void);

#endif
