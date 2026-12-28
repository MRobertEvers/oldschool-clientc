#ifndef COOP_WORLDMAP_DECODE_H
#define COOP_WORLDMAP_DECODE_H

/*
 * WORLD MAP DECODE: what the areas of the world map look like. Two archives of
 * the world map table hold a file an area each: "compositemap", the regions
 * its surface is made of and its icons, and "compositetexture", its overview
 * picture. Each file is a part, in the order of the archives, so the loading
 * bar moves file by file and no more than one picture is held at a time. The
 * second archive is asked for when the first is done: each is big enough to be
 * a slice of its own to read, and nobody waits for the map.
 */

#include "task/task_sealed.h"
#include "engine/png_decode.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stddef.h>
#include <stdint.h>

/* Bytes of image rows a step. */
#define COOP_WORLDMAP_PNG_STEP_BYTES (256 * 1024)

struct CoopWorldMapDecodeIn
{
    struct CoopProfile profile;
    /* The archives' ids in the world map table; -1: it has no such archive. */
    int32_t composite_archive;
    int32_t texture_archive;
};

/* A part. */
struct CoopWorldMapDecodeOut
{
    int32_t area_id;
    /* 1: the area's overview picture. 0: its surface and icons. */
    int32_t overview;
    /* Files in this one's archive, of which this is number `file`. */
    int32_t file_count;
    int32_t file;
    int32_t region_count;
    int32_t icon_count;
    /* The picture, opaque ARGB. 0 by 0: the file did not decode. */
    int32_t width;
    int32_t height;
    /* struct RSCache_WorldMapRegion, struct RSCache_WorldMapIcon, uint32_t. */
    CoopOffset regions;
    CoopOffset icons;
    CoopOffset pixels;
    int32_t reserved;
};

struct CoopParcel*
CoopWorldMapDecode_In(
    struct RSCache const* profile,
    int composite_archive,
    int texture_archive);

enum ToriRS_TaskStep
CoopWorldMapDecode_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopWorldMapDecode_Step(struct CoopSealed* self);

void
CoopWorldMapDecode_Free(void* state);

struct CoopWorldMapDecodeState
{
    struct RSCache profile;
    /* The archive in hand: asked for, its files, and the one of them. */
    int archive;
    int asked;
    struct RSCache_FileList* files;
    int file;
    int decoding;
    struct PngDecodeSteps png;
};

/* Its peak (osrs243): the larger archive as answered and as split, 1.2 MB, and
 * the largest picture (768 by 544) as inflated rows, as pixels and as a part, 4.6
 * MB; with room for a cache with a larger one. */
#define COOP_WORLDMAP_DECODE_KIND                                                                  \
    { .name = "world map decode",                                                                  \
      .state_bytes = sizeof(struct CoopWorldMapDecodeState),                                       \
      .peak_bytes = 12u * 1024u * 1024u,                                                           \
      .rounds_max = 2,                                                                             \
      .begin = CoopWorldMapDecode_Begin,                                                           \
      .step = CoopWorldMapDecode_Step,                                                             \
      .free = CoopWorldMapDecode_Free }

#endif
