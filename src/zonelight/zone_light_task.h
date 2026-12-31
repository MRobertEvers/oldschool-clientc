#ifndef ZONELIGHT_ZONE_LIGHT_TASK_H
#define ZONELIGHT_ZONE_LIGHT_TASK_H

/*
 * ZoneLightTask: lights the sharelight placements of one zone (or some of
 * them), and writes nothing else.
 *
 * A placement's lit colours come from its own normals, plus the OWN normals of
 * every placement that joins it, vertex by vertex where the two meet; and the
 * faces of a seam -- all three corners met by one neighbour on its level, at
 * least three meetings in all -- are hidden. The neighbours' part is read from
 * their vertices, never from their light, so zones can be lit in any order, on
 * any thread, at once: what two tasks share, both only read. A zone is lit
 * once, with every zone that joins it: no zone stands beside one that was not
 * there when it was lit. (A zone that is kept from one window to the next was
 * off the edge of the first: world_region_swap.u.c.)
 *
 * Everything the task allocates is its own, from the group it was begun with,
 * and is kept from one zone to the next. One task belongs to one thread at a
 * time.
 *
 *     ZoneLightTask_Begin(task, &around);
 *     ZoneLightTask_AddZone(task, list);          or _Add, _AddAlone
 *     ZoneLightTask_Plan(task);
 *     for each of task->items: item->model = its model
 *     for( i = 0; i < task->own_count; i++ )
 *         ZoneLightTask_Light(task, i, params, a, b, c);   the colours; and
 *         task->items[i].infos where .hid                  the face types
 *
 * The items after own_count are the HALO: the placements of other zones the
 * task must have the vertices of and does not light.
 *
 * Includes and links: ZoneLights, ToriDraw's lighting (toridraw_lighting.h)
 * and ToriMem.
 */

#include "toridraw_face_infos.h"
#include "toridraw_types.h"
#include "zonelight/zone_lights.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ToriMem_Group;

/* What the task reads of a placement's model: borrowed until the task's next
 * Begin. face_count 0 is a placement with nothing to light: it joins nobody. */
struct ZoneLightModel
{
    int vertex_count;
    int face_count;
    vertexint_t* vertices_x;
    vertexint_t* vertices_y;
    vertexint_t* vertices_z;
    faceint_t* face_indices_a;
    faceint_t* face_indices_b;
    faceint_t* face_indices_c;
    /* Only of a placement the task lights: */
    hsl16_t const* face_colors;
    alphaint_t* face_alphas;
    faceint_t* face_textures;
    /* As the model was built, or as an earlier light left it: a light only
     * ever hides more. */
    struct ToriDraw_FaceInfos face_infos;
};

struct ZoneLightItem
{
    struct ZoneLights const* list; /* NULL: it joins nobody */
    struct ZoneLight const* light;
    /* The caller's, between Plan and the first Light. */
    struct ZoneLightModel model;
    /* When `hid`: the face types with the seams hidden, in the task's memory
     * and flagged shared (ToriDraw_FaceInfosMakeOwn copies them). */
    struct ToriDraw_FaceInfos infos;
    bool hid;

    /* The task's. */
    bool own;
    int join_first;
    int join_count;
    struct ToriDraw_Normal* normals; /* its own, once something asks */
    struct ToriDraw_Normal* face_normals;
    struct ToriDraw_Normal* sums; /* its own and its neighbours' */
    int32_t* buckets;             /* its vertices by position, once asked */
    int32_t* chain;
    uint32_t bucket_mask;
    bool bounded;
    int min[3];
    int max[3];
};

/* The scene's light; the attenuation is before the source's length. */
struct ZoneLightParams
{
    int ambient;
    int attenuation;
    int src_x;
    int src_y;
    int src_z;
};

/* What the last Begin .. Light did, for a measurement. */
struct ZoneLightCounts
{
    int joins;      /* asked of the lists */
    int seams;      /* of them, pairs worked on: two of the task's own once */
    int halo_seams; /* of those, with a halo placement */
    int halo_met;   /* halo placements that share a vertex with one lit here */
};

struct ZoneLightChunk;
struct ZoneLightPlanJoin;

struct ZoneLightTask
{
    struct ToriMem_Group* group;
    struct ZoneLightsAround around;
    struct ZoneLightItem* items; /* the own ones first */
    int item_count;
    int own_count;
    struct ZoneLightCounts counts;

    /* The task's. */
    int item_cap;
    int planned;
    int lit;
    struct ZoneLightPlanJoin* joins;
    int join_count;
    int join_cap;
    struct ZoneLightJoin* found;
    int found_cap;
    int32_t* slots; /* a light's address -> its item + 1 */
    int slot_cap;
    /* A vertex met in the pair being worked on, on either side. */
    uint32_t* met_a;
    uint32_t* met_b;
    int met_cap;
    uint32_t met_serial;
    /* Normals, indexes and face types of the zone in hand: bumped, and all
     * given back at once by Begin. */
    struct ZoneLightChunk* chunks;
    struct ZoneLightChunk* chunk;
    size_t chunk_at;
};

/* All memory from `group`, which must outlive the task. */
void
ZoneLightTask_Init(
    struct ZoneLightTask* task,
    struct ToriMem_Group* group);

void
ZoneLightTask_Free(struct ZoneLightTask* task);

/* Start on another zone. `around` holds its neighbours' lists, out to
 * ZoneLights_ReachZones, and stays put until the next Begin. */
void
ZoneLightTask_Begin(
    struct ZoneLightTask* task,
    struct ZoneLightsAround const* around);

/* Light `list`'s placement `index`: not one added already. */
void
ZoneLightTask_Add(
    struct ZoneLightTask* task,
    struct ZoneLights const* list,
    int index);

/* Light a placement that joins nobody (a loc without sharelight): in no list.
 * `light` stays put until the next Begin, and only its ambient and contrast
 * are read. */
void
ZoneLightTask_AddAlone(
    struct ZoneLightTask* task,
    struct ZoneLight const* light);

void
ZoneLightTask_AddZone(
    struct ZoneLightTask* task,
    struct ZoneLights const* list);

/* No more placements: finds the halo. The items' models are asked for now. */
void
ZoneLightTask_Plan(struct ZoneLightTask* task);

/* The next own item, from 0 in order: its lit colours into `a`, `b`, `c`,
 * face_count entries each, and its face types into the item. A corner the
 * light does not set (a hidden face's) is 0. */
void
ZoneLightTask_Light(
    struct ZoneLightTask* task,
    int own,
    struct ZoneLightParams params,
    hsl16_t* a,
    hsl16_t* b,
    hsl16_t* c);

/* Bytes the task holds. */
size_t
ZoneLightTask_Bytes(struct ZoneLightTask const* task);

#endif
