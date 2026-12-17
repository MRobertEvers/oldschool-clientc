#ifndef TRSPK_ZONE_LANE_H
#define TRSPK_ZONE_LANE_H

/*
 * THE ZONES, A LANE'S SIDE (trspk_zone.h "HOW A LANE CONVERTS"): what every
 * retained renderer did the same way with the zone commands, the draw's
 * placement and the zones' telemetry, and the table of GPU objects a lane
 * keeps per zone buffer. A lane calls these; what is left in it is its GL or
 * D3D calls, its vertex, its shaders and its draw order.
 *
 * No GL, GLES, WebGL or D3D call is made here.
 */

#include "trspk_bake.h"
#include "trspk_zone.h"

#include "render/torirs_render.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- the commands ---------------------------------------------------------- */

/* ZONE_BEGIN, ZONE_END, ZONE_DROP, ZONE_KEEP and WORLD_PRESENT
 * (render/torirs_render.h) to the module. */
void
trspk_zone_command(
    struct TRSPK_Bake* bake,
    const struct ToriRS_RenderCommand* command);

/* BATCH3D_MODEL_ADD: a record of the open zone -- the element's rest pose
 * (track 0, pose 0) at the command's zone-local position -- when the add is
 * one at all: an element, and a model of `face_count` faces
 * (trspk_toridraw_face_count) that trspk_zone_record_fits. An add that is no
 * record is the lane's other paths' (the rule a ZONE_KEEP applies too). */
void
trspk_zone_add_batch(
    struct TRSPK_Bake* bake,
    const struct ToriRS_RenderCommand_Batch* command,
    int face_count);

/* ---- the draw --------------------------------------------------------------- */

struct TRSPK_ZonePlacement
{
    int record;
    /* The zone: the lane's binding for it is its own base + zone. */
    uint32_t zone;
    /* The record's first vertex in the zone's buffer, and its vertices. */
    uint32_t vertex_base;
    uint32_t vertex_count;
};

/* A draw of (element, track, pose), asked after trspk_bake_hold: the record
 * it resolves to, baked in a zone that is up. False: none (the lane's other
 * paths). */
bool
trspk_zone_place(
    struct TRSPK_ZoneTable const* table,
    int element_id,
    int anim_index,
    int pose_id,
    struct TRSPK_ZonePlacement* out);

/* The origin a lane last sent for a draw (a constant attribute, a uniform):
 * sent again only when it changes. */
struct TRSPK_ZoneOriginCache
{
    bool set;
    int x;
    int z;
};

/* Forget what was sent (the program, or the context, changed it). */
static inline void
trspk_zone_origin_cache_reset(struct TRSPK_ZoneOriginCache* cache)
{
    cache->set = false;
}

/* The origin for a draw from zone `zone` (trspk_zone_origin), or (0, 0) for
 * TRSPK_ZONE_CAP -- a binding that is no zone's. True when it differs from
 * what was last sent: the lane sends it, and the cache holds it from here. */
bool
trspk_zone_origin_next(
    struct TRSPK_ZoneOriginCache* cache,
    struct TRSPK_ZoneTable const* table,
    uint32_t zone,
    int* out_x,
    int* out_z);

/* ---- telemetry ---------------------------------------------------------------- */

/* The pending window's zones and the vertices their bakes filled, and the
 * frame steps since its first ZONE_BEGIN: what a lane says when the stage is
 * prepared (backend.stage_prepared). */
struct TRSPK_ZoneStageSummary
{
    uint32_t zones;
    uint64_t vertices;
    uint32_t frames;
};

void
trspk_zone_stage_summary(
    struct TRSPK_Bake const* bake,
    struct TRSPK_ZoneStageSummary* out);

/* backend.zone_window's line in the lanes' two forms: the black box's
 * gpu_zone_window event (JSON, `renderer` its name) and the rebuild log's
 * text (after "<lane>_zone: <what> "). `pool_bytes`: the GPU bytes the lane
 * holds (trspk_bake_pool_bytes). Truncated to `cap`, NUL-terminated. */
void
trspk_zone_window_json(
    char* buf,
    size_t cap,
    char const* renderer,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats,
    uint64_t pool_bytes);

void
trspk_zone_window_text(
    char* buf,
    size_t cap,
    const struct TRSPK_ZoneWindowStats* stats,
    uint64_t pool_bytes);

/* backend.stage_prepared's black-box event, gpu_stage_prepared (JSON). */
void
trspk_zone_stage_json(
    char* buf,
    size_t cap,
    char const* renderer,
    const struct TRSPK_ZoneStageSummary* summary);

/* ---- a lane's GPU objects per zone buffer ---------------------------------------- */

/*
 * A table of fixed-size entries named by index + 1 (0 is "none", as a buffer
 * name is to the module): a lane whose zone buffer is more than one GPU name
 * (GL3: the buffer and its vertex arrays; D3D9: the vertex buffer and its
 * triangles' draw configs) keeps them here, and gives the module the entry's
 * name from backend.buffer_create. A taken entry is zeroed; a put one is
 * zeroed and its name given out again.
 */
struct TRSPK_Slots
{
    unsigned char* items;
    size_t item_bytes;
    /* Entries made (some may be free), and the room for them. */
    uint32_t count;
    uint32_t cap;
    /* Free names, a stack, and whether each entry is taken. */
    uint32_t* free;
    uint32_t free_count;
    bool* live;
};

void
trspk_slots_init(
    struct TRSPK_Slots* slots,
    size_t item_bytes);

void
trspk_slots_free(struct TRSPK_Slots* slots);

/* A zeroed entry; its name (index + 1). */
uint32_t
trspk_slots_take(struct TRSPK_Slots* slots);

/* Entry `name` zeroed and free. */
void
trspk_slots_put(
    struct TRSPK_Slots* slots,
    uint32_t name);

/* Entry `name`, which is taken. */
void*
trspk_slots_get(
    struct TRSPK_Slots const* slots,
    uint32_t name);

/* Whether entry `name` (1 .. count) is taken: for a walk over the table. */
static inline bool
trspk_slots_live(
    struct TRSPK_Slots const* slots,
    uint32_t name)
{
    return name > 0u && name <= slots->count && slots->live[name - 1u];
}

/* Every entry free (their GPU objects went first); the room stays. */
void
trspk_slots_clear(struct TRSPK_Slots* slots);

#endif
