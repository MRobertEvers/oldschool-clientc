#ifndef V4_MAPMAKING_WORLD_KIND_H
#define V4_MAPMAKING_WORLD_KIND_H

/*
 * MAKING A MAP: v3's builder of a world, as a kind of work for the background thread. This module
 * is that and nothing else, so that nobody else needs v3's builder. Here are KIND_WORLD's answers,
 * for whoever reads them (worldbuilder/), and its row of the table (platform/worker_kinds.c).
 *
 * THE REGION, one part: struct BuiltRegion; the locs by zone and, for each zone and one further,
 * where its first is; the multilocs; and World's half and the grid's as v3 writes them
 * (World_WireScenePut with its provenance, painter_wire_put). A loc is known by its number: its
 * place in World's pool, and its element in the grid.
 *
 * A ZONE, one part: struct BuiltZone, WorldBuilder_ZonePut's bytes, and if they are wanted the
 * vertices of its models, one after the other, but for those of locs that play a sequence.
 */
#include "engine/world_builder/world_builder.h"
#include "task/kinds/task_world.h"
#include "toridraw_types.h"

#include <stdbool.h>
#include <stdint.h>

struct BuiltLoc
{
    struct ToriDraw_Position place; /* counted from the world's corner */
    uint32_t
        placement_hash; /* what it is and where in its zone: the same in every map that has it */
    int32_t number;
    int32_t sequence; /* that it plays: no model of it is made. -1: none */
    int32_t second;   /* of two that have the same loc and tile: of a wall round a corner, its other
                       * half */
};

struct BuiltRegion
{
    struct WorldZoneFacts facts;
    int32_t zone_x; /* the window: World_ResetScene's */
    int32_t zone_z;
    int32_t scene_size;
    int32_t side; /* in zones */
    int32_t loc_count;
    int32_t multiloc_count;
    int32_t bytes_size;
    TaskOffset zone_first; /* int32_t, side * side + 1 */
    TaskOffset locs;       /* struct BuiltLoc */
    TaskOffset multilocs;  /* struct RS_LocChange: those that varps choose, hidden ones too */
    TaskOffset bytes;      /* 0: they are lent to the parcel, which so stays on its thread */
};

/* World's half and the grid's, `bytes_size` of them. */
static inline uint8_t const*
BuiltRegion_GetMapBytes(struct TaskParcel const* parcel)
{
    struct BuiltRegion const* const head = TASK_PARCEL_READ_ROOT(parcel, struct BuiltRegion);

    return head->bytes ? TASK_PARCEL_READ_AT(parcel, head->bytes, uint8_t)
                       : (uint8_t const*)parcel->lent.memory;
}

struct BuiltZone
{
    struct WorldZoneFacts facts; /* what the zones that were made since lacked is in them */
    uint64_t content;            /* the same number, the same models in the same places */
    TaskOffset bytes;
    int32_t bytes_size;
    /* Its models' vertices, in the order of the models in `bytes` (vertex_maker.h). Both 0: they
     * are not made. */
    TaskOffset vertices;
    TaskOffset vertices_from; /* int32_t: where each model's begin, and one more for the end */
};

struct WorldKindState
{
    struct TaskWorldState to_region; /* v3's */
    bool zone_begun;                 /* the zone */
    bool models_requested;           /* for the models of the next of its locs */
    int next_loc;                    /* of its locs */
};

enum ToriRS_TaskStep
WorldKind_Begin(struct TaskSealed* self);
enum ToriRS_TaskStep
WorldKind_Step(struct TaskSealed* self);
void
WorldKind_Free(void* state);

/* A worker holds one builder for each map that is on the shelf, TASK_WORLD_REGION_BYTES at the
 * most, and gets none with less room than that. */
#define WORLD_KIND                                                                                 \
    { .name = "World",                                                                             \
      .state_bytes = sizeof(struct WorldKindState),                                                \
      .peak_bytes = (size_t)4 * 1024 * 1024,                                                       \
      .loop_bytes = TASK_WORLD_REGION_BYTES,                                                       \
      .else_here = 1,                                                                              \
      .rounds_max = 1024,                                                                          \
      .begin = WorldKind_Begin,                                                                    \
      .step = WorldKind_Step,                                                                      \
      .free = WorldKind_Free,                                                                      \
      .prepare = TaskWorld_Prepare }

#endif
