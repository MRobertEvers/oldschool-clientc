#include "toridraw_scene.h"
#include "toridraw_alloc.h"

#include "toridraw_animation.h"
#include "toridraw_font.h"
#include "toridraw_map.h"
#include "toridraw_math.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_shared_model.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// clang-format off
#define TD_SCENE_BATCH_ELEMENT_HANDLE_INVALID(HANDLE, SCENE) \
    do { \
        (HANDLE).scene = (SCENE); \
        (HANDLE).batch_id = TORIDRAW_SCENE_INVALID_BATCH_ID; \
        (HANDLE).id = TORIDRAW_SCENE_INVALID_ELEMENT_ID; \
    } while(0)
// clang-format on

struct MapEntry_ToriModel
{
    int id;
    uint64_t revision;
    struct ToriDraw_ModelHandle model;
};

struct MapEntry_Animation
{
    int id;
    struct ToriDraw_Animation* animation;
};

struct MapEntry_Sprite
{
    int id;
    struct ToriDraw_Sprite** sprites;
    int count;
};

struct MapEntry_Font
{
    int id;
    struct ToriDraw_Font* font;
};

static void
td_scene_ui_assets_changed(struct ToriDraw_Scene* scene)
{
    assert(scene);
    scene->ui_asset_revision++;
    if( scene->ui_asset_revision == 0 )
        scene->ui_asset_revision++;
}

uint64_t
ToriDraw_SceneUIAssetRevision(struct ToriDraw_Scene const* scene)
{
    assert(scene);
    return scene->ui_asset_revision;
}

struct MapEntry_Sound
{
    int id;
    struct ToriDraw_Sound* sound;
};


struct ToriDraw_ScenePendingPose
{
    struct ToriDraw_Model* model;
};

static struct ToriDraw_Map*
td_scene_map_new(
    int entry_size,
    int capacity)
{
    int buffer_size = ToriDraw_MapBufferSizeFor(entry_size, capacity);
    struct ToriDraw_MapConfig config = {
        .buffer = TORIDRAW_MALLOC(buffer_size),
        .buffer_size = buffer_size,
        .key_size = sizeof(int),
        .entry_size = entry_size,
    };
    return ToriDraw_MapNew(&config, 0);
}

static void
td_scene_map_free(struct ToriDraw_Map* map)
{
    if( !map )
        return;

    TORIDRAW_FREE(ToriDraw_MapBufferPtr(map));
    ToriDraw_MapFree(map);
}

static void
td_scene_map_reset(
    struct ToriDraw_Map** map_out,
    int entry_size,
    int capacity)
{
    assert(map_out);
    if( !*map_out )
        return;

    td_scene_map_free(*map_out);
    *map_out = td_scene_map_new(entry_size, capacity);
}

static void
td_scene_maybe_grow_hmap(struct ToriDraw_Map* map)
{
    assert(map);

    uint32_t count = ToriDraw_MapCount(map);
    uint32_t capacity = ToriDraw_MapCapacity(map);
    if( count * 4 <= capacity * 3 )
        return;

    size_t new_capacity = (size_t)capacity * 2;
    size_t esize = ToriDraw_MapEntrySize(map);
    size_t new_buffer_size = ToriDraw_MapBufferSizeFor(esize, new_capacity);
    void* new_buffer = TORIDRAW_MALLOC(new_buffer_size);
    assert(new_buffer);

    void* old_buffer = NULL;
    int rc = ToriDraw_MapResize(map, new_buffer, new_buffer_size, new_capacity, &old_buffer);
    assert(rc == TORIDRAW_MAP_OK);
    (void)rc;
    TORIDRAW_FREE(old_buffer);
}

static void
td_scene_prepare_hmap_insert(struct ToriDraw_Map* map)
{
    assert(map);

    uint32_t count = ToriDraw_MapCount(map);
    uint32_t capacity = ToriDraw_MapCapacity(map);
    if( capacity > 0 && count * 4 >= capacity * 3 )
        td_scene_maybe_grow_hmap(map);
}

static bool
td_scene_element_valid(
    const struct ToriDraw_Scene* scene,
    int element_id);

static struct ToriDraw_SceneElement*
td_scene_element_ptr(
    struct ToriDraw_Scene* scene,
    int element_id);

/* An element of this pool has its renderer loads withheld (deferred_pool_plus1). */
static inline bool
td_scene_pool_deferred(
    const struct ToriDraw_Scene* scene,
    int pool)
{
    return scene->deferred_pool_plus1 != 0 && pool == scene->deferred_pool_plus1 - 1;
}

/* Makes room for one more event. The caller has already refused the push at
 * TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE, so this only ever grows toward it. */
static void
td_event_queue_reserve(struct ToriDraw_EventQueue* queue)
{
    struct ToriDraw_Event* grown;
    int next;

    assert(queue);
    assert(queue->count < TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE);
    if( queue->count < queue->cap )
        return;

    /* 3/2, not 2x. Doubling carries up to 100% dead capacity at the moment it
     * grows, and this queue stops at its high-water for the rest of the
     * session -- the last doubling overshot to the 32768-entry cap and held
     * 2.75 MB against a count well under it. 3/2 bounds the slack at 50% and
     * is still amortised O(1). */
    next = queue->cap ? queue->cap + queue->cap / 2 : 256;
    if( next > TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        next = TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE;
    grown = TORIDRAW_REALLOC(queue->events, (size_t)next * sizeof(*queue->events));
    assert(grown);
    queue->events = grown;
    queue->cap = next;
}

static void
td_scene_emit(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int batch_id,
    int element_id,
    int pose_id,
    int texture_id,
    const struct ToriDraw_ModelHandle* model,
    struct ToriDraw_Animation* animation,
    struct ToriDraw_Texture* texture)
{
    struct ToriDraw_Event event;

    assert(scene);
    if( scene->event_queue.count >= TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        return;
    /* Nothing running reads these (ToriDraw_SceneSetRendererResources). */
    if( scene->renderer_resources_off && kind != TORIDRAW_EVENT_SCENE_RESET )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.batch_id = batch_id;
    event.element_id = element_id;
    event.pose_id = pose_id;
    event.texture_id = texture_id;
    if( model )
        event.model = *model;
    event.animation = animation;
    event.texture = texture;
    if( td_scene_element_valid(scene, element_id) )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, element_id);
        if( element )
            event.world_position = element->world_position;
    }

    td_event_queue_reserve(&scene->event_queue);
    scene->event_queue.events[scene->event_queue.count++] = event;
}

/* ---- THE ZONED STATIC WORLD (ToriDraw_SceneSetZoneCommands) ------------------
 *
 * A renderer that takes zones (3rd/trspk/core/trspk_zone.h) is sent view 0's
 * static world as zones: the elements of a window grouped by the 8 x 8-tile
 * zone their position falls in, a ZONE_BEGIN .. adds .. ZONE_END each, the
 * zones nearest the window's centre (the player's zone at the rebuild) first,
 * then WORLD_PRESENT. The CPU scene is not zoned: elements, pools and the
 * swap are as ever; only what is SENT is grouped. An element belongs to the
 * zone of its position (a model straddling a zone edge, to the zone of its
 * placement point), clamped into the window. The key is a placeholder (the
 * zone and the build serial): nothing compares keys yet. */

struct ToriDraw_ZonePlan
{
    /* The window, in zones. */
    int base_x;
    int base_z;
    int size;
    /* Element ids grouped by zone, the zones in sending order: zone k's are
     * elements[first[k] .. first[k + 1]), and order[k] its index in the
     * window (dx + dz * size). */
    int* elements;
    int element_count;
    int* first;
    int* order;
    int zone_count;
    /* Zones sent so far. */
    int cursor;
    uint32_t serial;
};

static void
td_zone_plan_free(struct ToriDraw_ZonePlan* plan)
{
    if( !plan )
        return;
    TORIDRAW_FREE(plan->elements);
    TORIDRAW_FREE(plan->first);
    TORIDRAW_FREE(plan->order);
    TORIDRAW_FREE(plan);
}

/* Floor division for a position that may be just west or south of the base. */
static int
td_zone_floor_div(
    int value,
    int unit)
{
    return value >= 0 ? value / unit : -((-value + unit - 1) / unit);
}

/* The index in `window`'s zones of a position (scene units, from its base). */
static int
td_zone_of_position(
    const struct ToriDraw_ZonePlan* plan,
    const struct ToriDraw_Position* position)
{
    int dx = td_zone_floor_div(position->x, TORIDRAW_ZONE_UNITS);
    int dz = td_zone_floor_div(position->z, TORIDRAW_ZONE_UNITS);
    dx = dx < 0 ? 0 : (dx >= plan->size ? plan->size - 1 : dx);
    dz = dz < 0 ? 0 : (dz >= plan->size ? plan->size - 1 : dz);
    return dx + dz * plan->size;
}

/* An element a zone sends: a full model, not an entity. */
static bool
td_zone_element_sendable(const struct ToriDraw_SceneElement* element)
{
    return !element->dynamic && ToriDraw_ModelKindIsFull(element->model.kind);
}

/*
 * The zones of `window` for the elements `pick` selects (`pick_pool`: those of
 * that pool; `pending`: those waiting for their batch add, else those whose
 * loads are deferred and not yet sent), nearest the window's centre first.
 */
static struct ToriDraw_ZonePlan*
td_zone_plan_new(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_ZoneWindow* window,
    int pick_pool,
    bool pending)
{
    struct ToriDraw_ZonePlan* plan;
    int* counts;
    int* dist;
    int zones;
    int centre;
    assert(scene);
    assert(window);
    /* The window must be set by whoever builds the scene
     * (ToriDraw_SceneSetZoneWindow): zones are named by world coordinate. */
    assert(window->set);
    plan = (struct ToriDraw_ZonePlan*)TORIDRAW_MALLOC(sizeof(*plan));
    assert(plan);
    memset(plan, 0, sizeof(*plan));
    plan->base_x = window->base_tile_x / TORIDRAW_ZONE_TILES;
    plan->base_z = window->base_tile_z / TORIDRAW_ZONE_TILES;
    plan->size = (window->size_tiles + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    plan->serial = ++scene->zone_serial;
    zones = plan->size * plan->size;
    counts = (int*)TORIDRAW_MALLOC((size_t)(zones + 1) * sizeof(*counts));
    dist = (int*)TORIDRAW_MALLOC((size_t)zones * sizeof(*dist));
    plan->first = (int*)TORIDRAW_MALLOC((size_t)(zones + 1) * sizeof(*plan->first));
    plan->order = (int*)TORIDRAW_MALLOC((size_t)zones * sizeof(*plan->order));
    assert(counts);
    assert(dist);
    assert(plan->first);
    assert(plan->order);
    memset(counts, 0, (size_t)(zones + 1) * sizeof(*counts));
    for( int pass = 0; pass < 2; pass++ )
    {
        int at = 0;
        if( pass == 1 )
        {
            plan->elements = (int*)TORIDRAW_MALLOC((size_t)(plan->element_count > 0 ? plan->element_count : 1) *
                                                   sizeof(*plan->elements));
            assert(plan->elements);
        }
        for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL; id = scene->elements.nodes[id].next )
        {
            struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
            int zone;
            if( !element || element->pool != (uint8_t)pick_pool || !td_zone_element_sendable(element) )
                continue;
            if( pending ? !element->pending_batch_add : !element->load_deferred || element->stage_emitted )
                continue;
            zone = td_zone_of_position(plan, &element->world_position);
            if( pass == 0 )
            {
                counts[zone]++;
                plan->element_count++;
            }
            else
                plan->elements[at++] = id * zones + zone; /* sorted below */
        }
    }
    /* Nearest the centre first (Chebyshev rings, then row and column): the
     * zones the player stands in and looks at go up before the far edge. */
    centre = plan->size / 2;
    for( int k = 0; k < zones; k++ )
    {
        int const dx = k % plan->size - centre;
        int const dz = k / plan->size - centre;
        int const ax = dx < 0 ? -dx : dx;
        int const az = dz < 0 ? -dz : dz;
        dist[k] = (ax > az ? ax : az) * 4 * zones * zones + (ax * ax + az * az) * zones + k;
        plan->order[k] = k;
    }
    for( int i = 1; i < zones; i++ )
    {
        int const k = plan->order[i];
        int j = i;
        while( j > 0 && dist[plan->order[j - 1]] > dist[k] )
        {
            plan->order[j] = plan->order[j - 1];
            j--;
        }
        plan->order[j] = k;
    }
    /* Elements grouped by zone in sending order, each zone's in id order. */
    {
        int* rank = dist; /* reused: a zone's place in the order */
        int* fill = counts;
        int total = 0;
        int* sorted;
        for( int i = 0; i < zones; i++ )
            rank[plan->order[i]] = i;
        for( int i = 0; i < zones; i++ )
        {
            int const n = fill[plan->order[i]];
            plan->first[i] = total;
            total += n;
        }
        plan->first[zones] = total;
        for( int i = 0; i < zones; i++ )
            fill[plan->order[i]] = plan->first[i];
        sorted = (int*)TORIDRAW_MALLOC((size_t)(total > 0 ? total : 1) * sizeof(*sorted));
        assert(sorted);
        for( int e = 0; e < plan->element_count; e++ )
        {
            int const id = plan->elements[e] / zones;
            int const zone = plan->elements[e] % zones;
            sorted[fill[zone]++] = id;
        }
        TORIDRAW_FREE(plan->elements);
        plan->elements = sorted;
        (void)rank;
    }
    plan->zone_count = zones;
    TORIDRAW_FREE(counts);
    TORIDRAW_FREE(dist);
    return plan;
}

/* The placeholder content key: the zone and the build serial. */
static uint64_t
td_zone_key(
    uint32_t serial,
    int x,
    int z)
{
    uint64_t key = ((uint64_t)serial << 32) | ((uint64_t)(uint16_t)x << 16) | (uint64_t)(uint16_t)z;
    key ^= key >> 29;
    key *= 0xBF58476D1CE4E5B9ull;
    key ^= key >> 32;
    return key | 1u;
}

static void
td_scene_emit_zone(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int x,
    int z,
    uint64_t key,
    int size)
{
    int const before = scene->event_queue.count;
    td_scene_emit(scene, kind, TORIDRAW_SCENE_INVALID_BATCH_ID, -1, 0, 0, NULL, NULL, NULL);
    if( scene->event_queue.count > before )
    {
        struct ToriDraw_Event* event = &scene->event_queue.events[scene->event_queue.count - 1];
        event->zone.x = x;
        event->zone.z = z;
        event->zone.key = key;
        event->zone.size = size;
    }
}

static void
td_zones_sent_add(
    struct ToriDraw_Scene* scene,
    int x,
    int z,
    uint64_t key,
    bool staged)
{
    if( scene->zones_sent_count == scene->zones_sent_cap )
    {
        int const cap = scene->zones_sent_cap ? scene->zones_sent_cap * 2 : 256;
        struct ToriDraw_ZoneSent* grown =
            (struct ToriDraw_ZoneSent*)TORIDRAW_REALLOC(scene->zones_sent, (size_t)cap * sizeof(*grown));
        assert(grown);
        scene->zones_sent = grown;
        scene->zones_sent_cap = cap;
    }
    scene->zones_sent[scene->zones_sent_count].x = x;
    scene->zones_sent[scene->zones_sent_count].z = z;
    scene->zones_sent[scene->zones_sent_count].key = key;
    scene->zones_sent[scene->zones_sent_count].presented = false;
    scene->zones_sent[scene->zones_sent_count].staged = staged;
    scene->zones_sent_count++;
}

/* ZONE_DROP for every zone sent for the staged pool (`staged`), or every
 * other one: the drawn window's, and a build in place's not presented yet. */
static void
td_zones_drop(
    struct ToriDraw_Scene* scene,
    bool staged)
{
    int kept = 0;
    for( int i = 0; i < scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent const sent = scene->zones_sent[i];
        if( sent.staged != staged )
        {
            scene->zones_sent[kept++] = sent;
            continue;
        }
        td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.key, 0);
    }
    scene->zones_sent_count = kept;
}

/* Zone k of `plan` (its place in the sending order): BEGIN, its elements'
 * adds, END. The elements are marked sent (`staged`: stage_emitted, else
 * their batch add no longer pending). Returns the adds. */
static int
td_zone_plan_send(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    bool staged)
{
    int const index = plan->order[k];
    int const dx = index % plan->size;
    int const dz = index / plan->size;
    int const x = plan->base_x + dx;
    int const z = plan->base_z + dz;
    uint64_t const key = td_zone_key(plan->serial, x, z);
    int adds = 0;
    td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_BEGIN, x, z, key, 0);
    td_zones_sent_add(scene, x, z, key, staged);
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        int const id = plan->elements[e];
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
        int before;
        /* Removed, or changed out of the plan, since it was made: the
         * adoption sends it the per-element way. */
        if( !element || !td_zone_element_sendable(element) ||
            (staged ? !element->load_deferred || element->stage_emitted : !element->pending_batch_add) )
            continue;
        before = scene->event_queue.count;
        td_scene_emit(scene, TORIDRAW_EVENT_BATCH_MODEL_ADD, TORIDRAW_SCENE_INVALID_BATCH_ID, id, 0, 0,
            &element->model, NULL, NULL);
        if( scene->event_queue.count > before )
        {
            struct ToriDraw_Event* event = &scene->event_queue.events[scene->event_queue.count - 1];
            event->zone.zoned = true;
            event->zone.x = x;
            event->zone.z = z;
            event->zone.origin_x = dx * TORIDRAW_ZONE_UNITS;
            event->zone.origin_z = dz * TORIDRAW_ZONE_UNITS;
        }
        if( staged )
        {
            element->stage_emitted = true;
            element->zone_record_sent = true;
        }
        else
            element->pending_batch_add = false;
        adds++;
    }
    td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_END, x, z, key, 0);
    return adds;
}

/* WORLD_PRESENT of `window`: the zones sent for it -- the staged pool's
 * (`staged`), or a build in place's -- are the drawn window's from here. */
static void
td_zones_present(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_ZoneWindow* window,
    bool staged)
{
    int const size = (window->size_tiles + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    td_scene_emit_zone(scene,
        TORIDRAW_EVENT_WORLD_PRESENT,
        window->base_tile_x / TORIDRAW_ZONE_TILES,
        window->base_tile_z / TORIDRAW_ZONE_TILES,
        0u,
        size);
    for( int i = 0; i < scene->zones_sent_count; i++ )
        if( scene->zones_sent[i].staged == staged )
        {
            scene->zones_sent[i].presented = true;
            scene->zones_sent[i].staged = false;
        }
}

static void
td_scene_emit_sprite(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int element_id,
    struct ToriDraw_Sprite** sprites,
    int count)
{
    struct ToriDraw_Event event;

    assert(scene);
    if( scene->event_queue.count >= TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.element_id = element_id;
    event.sprites = sprites;
    event.sprite_count = count;
    td_event_queue_reserve(&scene->event_queue);
    scene->event_queue.events[scene->event_queue.count++] = event;
}

static void
td_scene_emit_font(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int font_id,
    struct ToriDraw_Font* font)
{
    struct ToriDraw_Event event;

    assert(scene);
    if( scene->event_queue.count >= TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.texture_id = font_id;
    event.font = font;
    td_event_queue_reserve(&scene->event_queue);
    scene->event_queue.events[scene->event_queue.count++] = event;
}

static void
td_scene_emit_sound(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int sound_id,
    struct ToriDraw_Sound* sound)
{
    struct ToriDraw_Event event;

    assert(scene);
    if( scene->event_queue.count >= TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.sound_id = sound_id;
    event.sound = sound;
    td_event_queue_reserve(&scene->event_queue);
    scene->event_queue.events[scene->event_queue.count++] = event;
}

static void
td_scene_retain_pending_pose(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_Model* model)
{
    assert(scene);
    assert(model);

    if( scene->pending_pose_count >= scene->pending_pose_cap )
    {
        int new_cap = scene->pending_pose_cap ? scene->pending_pose_cap * 2 : 64;
        struct ToriDraw_ScenePendingPose* grown = TORIDRAW_REALLOC(
            scene->pending_poses, (size_t)new_cap * sizeof(struct ToriDraw_ScenePendingPose));
        if( !grown )
            return;
        scene->pending_poses = grown;
        scene->pending_pose_cap = new_cap;
    }

    scene->pending_poses[scene->pending_pose_count++].model = model;
}

static bool
td_scene_element_valid(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    assert(scene);
    /* The id may carry a kind in its top bits; the list is indexed by the
     * bottom ones. Untagged ids are kind NONE and mask to themselves. */
    element_id = ToriDraw_ElementIndexOfRaw(element_id);
    if( element_id < 0 || element_id >= TORIDRAW_SCENE_MAX_ELEMENTS )
        return false;
    return ToriDraw_IntrusiveListIsLive(&scene->elements, element_id);
}

static struct ToriDraw_SceneElement*
td_scene_element_ptr(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    if( !td_scene_element_valid(scene, element_id) )
        return NULL;
    return (struct ToriDraw_SceneElement*)ToriDraw_IntrusiveListGet(
        &scene->elements, ToriDraw_ElementIndexOfRaw(element_id));
}

static void
td_scene_reset_element(struct ToriDraw_SceneElement* element)
{
    assert(element);
    int scene_id = element->scene_id;
    memset(element, 0, sizeof(*element));
    element->scene_id = scene_id;
    element->anim_seq_id = -1;
    element->posed_primary = -1;
}

/*
 * The model no longer holds a pose ApplyAnimation may trust. Called by every
 * mutator that can change what a (track, frame) pair produces; the revision
 * is a count of those, kept for the readout rather than for the compare.
 */
static void
td_scene_element_pose_invalidate(struct ToriDraw_SceneElement* element)
{
    assert(element);
    element->posed_primary = -1;
    element->posed_track = NULL;
    element->posed_track2 = NULL;
    element->model_revision++;
}

/*
 * TORIDRAW_ANIM_SKIP_SAME=1 skips a re-pose whose (track, frame, secondary
 * track, secondary frame) equals the pose the model holds; the default
 * re-poses on every call. OFF BY DEFAULT ON MEASUREMENT: on the Moto X
 * (rs289lc) two interleaved client pairs read 12.51 / 13.66 ms CPU/frame
 * with the skip against 12.16 / 12.75 without -- the tuple compare and the
 * revision bookkeeping on every drawn element cost as much as the poses
 * they save at this scene's animation density. Read once.
 */
static int
td_anim_skip_same_enabled(void)
{
    static int cached = -1;

    if( cached < 0 )
    {
        char const* v = getenv("TORIDRAW_ANIM_SKIP_SAME");

        cached = (v && v[0] == '1') ? 1 : 0;
    }
    return cached;
}

static bool
td_scene_element_pose_matches(
    const struct ToriDraw_SceneElement* element,
    bool primary,
    int frame,
    int frame2,
    const void* track,
    const void* track2,
    bool reuse)
{
    assert(element);
    if( !reuse )
        return false;
    return element->posed_primary == (int8_t)(primary ? 1 : 0) &&
           element->posed_frame == frame && element->posed_frame2 == frame2 &&
           element->posed_track == track && element->posed_track2 == track2;
}

static void
td_scene_element_pose_record(
    struct ToriDraw_SceneElement* element,
    bool primary,
    int frame,
    int frame2,
    const void* track,
    const void* track2)
{
    assert(element);
    /* A frame index past int16 would alias: refuse to remember rather than
     * risk a false match. No sequence in any supported cache comes close. */
    if( frame < 0 || frame > INT16_MAX || frame2 < 0 || frame2 > INT16_MAX )
    {
        element->posed_primary = -1;
        return;
    }
    element->posed_primary = (int8_t)(primary ? 1 : 0);
    element->posed_frame = (int16_t)frame;
    element->posed_frame2 = (int16_t)frame2;
    element->posed_track = track;
    element->posed_track2 = track2;
}

#define TORIDRAW_SCENE_ELEMENT_SLAB 512

struct ToriDraw_SceneElementSlab
{
    struct ToriDraw_SceneElementSlab* next;
    struct ToriDraw_SceneElement elements[TORIDRAW_SCENE_ELEMENT_SLAB];
};

/* A zeroed element slot from the newest slab, a new slab when it is full
 * (ToriDraw_Scene::element_slabs). */
static struct ToriDraw_SceneElement*
td_scene_element_slab_take(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_SceneElementSlab* slab = scene->element_slabs;

    if( !slab || scene->element_slab_used >= TORIDRAW_SCENE_ELEMENT_SLAB )
    {
        slab = TORIDRAW_CALLOC(1, sizeof(*slab));
        assert(slab);
        slab->next = scene->element_slabs;
        scene->element_slabs = slab;
        scene->element_slab_used = 0;
    }
    return &slab->elements[scene->element_slab_used++];
}

/* Give back the slot td_scene_element_slab_take just handed out, zeroed. */
static void
td_scene_element_slab_untake(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element)
{
    assert(scene->element_slabs);
    assert(scene->element_slab_used > 0);
    assert(element == &scene->element_slabs->elements[scene->element_slab_used - 1]);
    memset(element, 0, sizeof(*element));
    scene->element_slab_used--;
}

static int
td_scene_allocate_element_id(
    struct ToriDraw_Scene* scene,
    int pool)
{
    struct ToriDraw_SceneElement* element;
    int id;

    assert(scene);
    /* The pool tag is one byte on the element; a view pool past the end would
     * wrap onto another view's elements and free them on that view's clear. */
    assert(pool >= 0);
    assert(pool < 256);

    if( scene->elements.free_head != TORIDRAW_INTRUSIVE_NIL )
    {
        element = (struct ToriDraw_SceneElement*)ToriDraw_IntrusiveListAt(
            &scene->elements, scene->elements.free_head);
        td_scene_reset_element(element);
    }
    else
    {
        if( scene->elements.count >= TORIDRAW_SCENE_MAX_ELEMENTS )
            return -1;
        /* A slab's slots are calloc'd, which is the zeroed state
         * td_scene_reset_element would write, and scene_id is assigned below
         * on both paths, so only the one non-zero default is left to set. */
        element = td_scene_element_slab_take(scene);
        element->anim_seq_id = -1;
    }

    id = ToriDraw_IntrusiveListAlloc(&scene->elements, element);
    if( id < 0 )
    {
        /* A fresh slot goes back to its slab; a recycled one stays listed. */
        if( scene->elements.free_head == TORIDRAW_INTRUSIVE_NIL )
            td_scene_element_slab_untake(scene, element);
        return -1;
    }

    element->scene_id = id;
    element->pool = (uint8_t)pool;
    element->serial = ++scene->element_serial;
    scene->anim_list_dirty = true;
    return id;
}

struct ToriDraw_SharedFacesStore*
ToriDraw_SceneSharedFaces(struct ToriDraw_Scene* scene)
{
    assert(scene);
    if( !scene->shared_faces )
        scene->shared_faces = ToriDraw_SharedFacesStoreNew();
    return scene->shared_faces;
}

struct ToriDraw_LitColoursStore*
ToriDraw_SceneLitColours(struct ToriDraw_Scene* scene)
{
    assert(scene);
    if( !scene->lit_colours )
        scene->lit_colours = ToriDraw_LitColoursStoreNew();
    return scene->lit_colours;
}

struct ToriDraw_SharedModelStore*
ToriDraw_SceneSharedModels(struct ToriDraw_Scene* scene)
{
    assert(scene);
    if( !scene->shared_models )
        scene->shared_models = ToriDraw_SharedModelStoreNew();
    return scene->shared_models;
}

struct ToriDraw_Model*
ToriDraw_SceneElementModelForWrite(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement* element;
    struct ToriDraw_Model* model;

    assert(scene);

    if( element_id < 0 || !ToriDraw_SceneElementIsLive(scene, element_id) )
        return NULL;
    element = ToriDraw_SceneElementGet(scene, element_id);
    if( !element || !ToriDraw_ModelKindIsFull(element->model.kind) )
        return NULL;
    /* The caller asked in order to WRITE: whatever pose the model holds is
     * about to be edited under it. */
    td_scene_element_pose_invalidate(element);
    /* Already ours: nothing to un-share. */
    if( element->model.kind == TORIDRAWMK_MODEL || element->model.kind == TORIDRAWMK_MODEL_HD )
        return element->model.u.model.model;

    /* Give this element geometry it can edit and hand the loan back. The copy
     * carries the bind pose, so an element about to be animated is no worse off
     * for being copied here than it would have been built unshared.
     *
     * The element changes TYPE here -- ToriDraw_ModelCopy reads the shared
     * geometry and returns one that owns itself -- which is the whole job of
     * this function, and is now a fact about its handle rather than about two
     * fields nobody had to look at. */
    model = ToriDraw_ModelCopy(ToriDraw_ModelRead(element->model));
    ToriDraw_ModelHandleFree(element->model);
    element->model = ToriDraw_ModelHandleOwned(model);
    return model;
}

static void
td_scene_dispose_element_model(struct ToriDraw_SceneElement* element)
{
    assert(element);
    /* Whatever the element holds, by its kind: an owned model outright, a
     * shared one by dropping a holder, a lent-faces one by dropping its own
     * arrays and its share of the loan. */
    ToriDraw_ModelHandleFree(element->model);
    element->model.kind = TORIDRAWMK_NONE;
    element->model.u.model.model = NULL;
}

static void
td_scene_free_element_id(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement* element;

    if( !td_scene_element_valid(scene, element_id) )
        return;

    element = td_scene_element_ptr(scene, element_id);
    if( element )
    {
        if( element->anim_seq_id != -1 )
        {
            td_scene_emit(
                scene,
                TORIDRAW_EVENT_ANIM_UNLOAD,
                0,
                element_id,
                0,
                0,
                ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
                NULL,
                NULL);
        }
        td_scene_dispose_element_model(element);
        td_scene_reset_element(element);
    }

    /* By INDEX: the id may carry its kind in the top bits (ElementId_Make),
     * and the list, handed the tagged int, finds it out of range and frees
     * nothing -- the node stays live, reset, and every tagged removal (a loc
     * the map editor deletes or undoes, an npc despawn) leaks a slot until a
     * pool clear, or until the scene's 65536 run out and the next add fails. */
    ToriDraw_IntrusiveListRelease(&scene->elements, ToriDraw_ElementIndexOfRaw(element_id));
    scene->anim_list_dirty = true;
}

static void
td_scene_free_models_map(struct ToriDraw_Map* map)
{
    if( !map )
        return;

    struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(map);
    struct MapEntry_ToriModel* entry = NULL;
    while( (entry = (struct MapEntry_ToriModel*)ToriDraw_MapIterNext(iter)) )
    {
        ToriDraw_ModelHandleFree(entry->model);
    }
    ToriDraw_MapIterFree(iter);
}

static void
td_scene_free_animations_map(struct ToriDraw_Map* map)
{
    if( !map )
        return;

    struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(map);
    struct MapEntry_Animation* entry = NULL;
    while( (entry = (struct MapEntry_Animation*)ToriDraw_MapIterNext(iter)) )
    {
        if( entry->animation )
            ToriDraw_AnimationFree(entry->animation);
    }
    ToriDraw_MapIterFree(iter);
}

static void
td_scene_free_textures(struct ToriDraw_TextureMap* map)
{
    if( !map )
        return;

    for( int i = 0; i < TORIDRAW_TEXTURE_ID_CAPACITY; i++ )
    {
        if( map->textures[i] )
            ToriDraw_TextureFree(map->textures[i]);
        map->textures[i] = NULL;
    }
    map->count = 0;
}

static void
td_scene_free_all_elements(struct ToriDraw_Scene* scene)
{
    int i;

    if( !scene )
        return;

    for( i = 0; i < scene->elements.count; i++ )
    {
        struct ToriDraw_SceneElement* element =
            (struct ToriDraw_SceneElement*)ToriDraw_IntrusiveListGet(&scene->elements, i);
        if( !element )
            continue;
        if( ToriDraw_IntrusiveListIsLive(&scene->elements, i) )
            td_scene_dispose_element_model(element);
    }
    ToriDraw_IntrusiveListFree(&scene->elements);
    /* The elements themselves are the slabs' (td_scene_element_slab_take). */
    while( scene->element_slabs )
    {
        struct ToriDraw_SceneElementSlab* next = scene->element_slabs->next;
        TORIDRAW_FREE(scene->element_slabs);
        scene->element_slabs = next;
    }
    scene->element_slab_used = 0;
}

bool
ToriDraw_SceneGraphInit(struct ToriDraw_Scene* scene)
{
    assert(scene);

    scene->ui_asset_revision = 0;

    scene->models_hmap = td_scene_map_new(sizeof(struct MapEntry_ToriModel), 1024);
    scene->animation_hmap = td_scene_map_new(sizeof(struct MapEntry_Animation), 512);
    scene->sprites_hmap = td_scene_map_new(sizeof(struct MapEntry_Sprite), 1024);
    scene->fonts_hmap = td_scene_map_new(sizeof(struct MapEntry_Font), 16);
    scene->sounds_hmap = td_scene_map_new(sizeof(struct MapEntry_Sound), 64);
    ToriDraw_IntrusiveListInit(&scene->elements);

    if( !scene->models_hmap || !scene->animation_hmap || !scene->sprites_hmap ||
        !scene->fonts_hmap || !scene->sounds_hmap )
    {
        ToriDraw_SceneGraphShutdown(scene);
        return false;
    }

    return true;
}

void
ToriDraw_SceneGraphShutdown(struct ToriDraw_Scene* scene)
{
    assert(scene);

    /* The buried models first: some hold shared-store models the store's
     * teardown asserts are returned. */
    while( scene->graveyard_count > 0 )
        ToriDraw_SceneGraveyardDrain(scene, 4096);
    TORIDRAW_FREE(scene->graveyard);
    scene->graveyard = NULL;
    scene->graveyard_cap = 0;

    TORIDRAW_FREE(scene->zones_sent);
    scene->zones_sent = NULL;
    scene->zones_sent_count = 0;
    scene->zones_sent_cap = 0;
    td_zone_plan_free(scene->stage_zone_plan);
    scene->stage_zone_plan = NULL;

    td_scene_free_all_elements(scene);

    for( int i = 0; i < scene->pending_pose_count; i++ )
    {
        if( scene->pending_poses[i].model )
            ToriDraw_ModelFree(scene->pending_poses[i].model);
    }
    TORIDRAW_FREE(scene->pending_poses);

    td_scene_free_models_map(scene->models_hmap);
    td_scene_map_free(scene->models_hmap);

    td_scene_free_animations_map(scene->animation_hmap);
    td_scene_map_free(scene->animation_hmap);
    TORIDRAW_FREE(scene->animation_log);
    scene->animation_log = NULL;
    scene->animation_log_count = 0;
    scene->animation_log_cap = 0;

    if( scene->sprites_hmap )
    {
        struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(scene->sprites_hmap);
        struct MapEntry_Sprite* entry = NULL;
        while( (entry = (struct MapEntry_Sprite*)ToriDraw_MapIterNext(iter)) )
        {
            if( entry->sprites )
            {
                for( int i = 0; i < entry->count; i++ )
                    ToriDraw_SpriteFree(entry->sprites[i]);
                TORIDRAW_FREE(entry->sprites);
            }
        }
        ToriDraw_MapIterFree(iter);
        td_scene_map_free(scene->sprites_hmap);
    }

    if( scene->fonts_hmap )
    {
        struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(scene->fonts_hmap);
        struct MapEntry_Font* entry = NULL;
        while( (entry = (struct MapEntry_Font*)ToriDraw_MapIterNext(iter)) )
        {
            if( entry->font )
                ToriDraw_FontFree(entry->font);
        }
        ToriDraw_MapIterFree(iter);
        td_scene_map_free(scene->fonts_hmap);
    }

    if( scene->sounds_hmap )
    {
        struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(scene->sounds_hmap);
        struct MapEntry_Sound* entry = NULL;
        while( (entry = (struct MapEntry_Sound*)ToriDraw_MapIterNext(iter)) )
        {
            if( entry->sound )
                ToriDraw_SoundFree(entry->sound);
        }
        ToriDraw_MapIterFree(iter);
        td_scene_map_free(scene->sounds_hmap);
    }

    if( scene->tex_state )
        td_scene_free_textures(&scene->tex_state->texture_map);

    scene->models_hmap = NULL;
    scene->animation_hmap = NULL;
    scene->sprites_hmap = NULL;
    scene->fonts_hmap = NULL;
    scene->sounds_hmap = NULL;
    memset(scene->cache_fonts, 0, sizeof(scene->cache_fonts));
    scene->pending_poses = NULL;
}

void
ToriDraw_SceneSpriteAdd(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_Sprite** sprites,
    int count)
{
    assert(scene);
    assert(sprites);
    if( element_id < 0 || count <= 0 )
        return;

    td_scene_prepare_hmap_insert(scene->sprites_hmap);
    struct MapEntry_Sprite* entry = (struct MapEntry_Sprite*)ToriDraw_MapSearch(
        scene->sprites_hmap, &element_id, TORIDRAW_MAP_INSERT);
    if( !entry )
        return;
    /* No post-search grow: it reallocates the slot buffer and would dangle the
     * entry pointer the writes below use. `td_scene_prepare_hmap_insert` above
     * already guarantees room. See ToriDraw_SceneSoundAdd for what the dangling
     * write actually looks like when it happens. */

    if( entry->sprites )
    {
        td_scene_emit_sprite(
            scene, TORIDRAW_EVENT_SPRITE_UNLOAD, element_id, entry->sprites, entry->count);
        for( int i = 0; i < entry->count; i++ )
            ToriDraw_SpriteFree(entry->sprites[i]);
        TORIDRAW_FREE(entry->sprites);
    }

    entry->id = element_id;
    entry->sprites = sprites;
    entry->count = count;
    td_scene_emit_sprite(scene, TORIDRAW_EVENT_SPRITE_LOAD, element_id, sprites, count);
    td_scene_ui_assets_changed(scene);
}

void
ToriDraw_SceneSpriteRemove(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    assert(scene);

    struct MapEntry_Sprite* entry = (struct MapEntry_Sprite*)ToriDraw_MapSearch(
        scene->sprites_hmap, &element_id, TORIDRAW_MAP_FIND);
    if( !entry )
        return;

    /* Same teardown SceneSpriteAdd does when it replaces an entry — the unload
     * event is what lets a renderer drop the GPU copy, so a caller that evicts
     * without replacing (the world map's region pool) must go through here
     * rather than leaving the entry behind. */
    if( entry->sprites )
    {
        td_scene_emit_sprite(
            scene, TORIDRAW_EVENT_SPRITE_UNLOAD, element_id, entry->sprites, entry->count);
        for( int i = 0; i < entry->count; i++ )
            ToriDraw_SpriteFree(entry->sprites[i]);
        TORIDRAW_FREE(entry->sprites);
    }
    entry->sprites = NULL;
    entry->count = 0;
    ToriDraw_MapSearch(scene->sprites_hmap, &element_id, TORIDRAW_MAP_REMOVE);
    td_scene_ui_assets_changed(scene);
}

struct ToriDraw_Sprite**
ToriDraw_SceneSpriteGet(
    struct ToriDraw_Scene* scene,
    int element_id,
    int* out_count)
{
    if( out_count )
        *out_count = 0;
    assert(scene);

    struct MapEntry_Sprite* entry = (struct MapEntry_Sprite*)ToriDraw_MapSearch(
        scene->sprites_hmap, &element_id, TORIDRAW_MAP_FIND);
    if( !entry )
        return NULL;
    if( out_count )
        *out_count = entry->count;
    return entry->sprites;
}

bool
ToriDraw_SceneSpriteHas(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    return ToriDraw_SceneSpriteGet(scene, element_id, NULL) != NULL;
}

void
ToriDraw_SceneFontAdd(
    struct ToriDraw_Scene* scene,
    int font_id,
    struct ToriDraw_Font* font)
{
    assert(scene);
    assert(font);
    if( font_id < 0 )
        return;

    td_scene_prepare_hmap_insert(scene->fonts_hmap);
    struct MapEntry_Font* entry =
        (struct MapEntry_Font*)ToriDraw_MapSearch(scene->fonts_hmap, &font_id, TORIDRAW_MAP_INSERT);
    if( !entry )
        return;
    /* No post-search grow: it reallocates the slot buffer and would dangle the
     * entry pointer the writes below use. `td_scene_prepare_hmap_insert` above
     * already guarantees room. See ToriDraw_SceneSoundAdd for what the dangling
     * write actually looks like when it happens. */

    if( entry->font )
    {
        td_scene_emit_font(scene, TORIDRAW_EVENT_FONT_UNLOAD, font_id, entry->font);
        ToriDraw_FontFree(entry->font);
    }

    entry->id = font_id;
    entry->font = font;
    td_scene_emit_font(scene, TORIDRAW_EVENT_FONT_LOAD, font_id, font);
    td_scene_ui_assets_changed(scene);
}

void
ToriDraw_SceneFontRemove(
    struct ToriDraw_Scene* scene,
    int font_id)
{
    assert(scene);

    struct MapEntry_Font* entry =
        (struct MapEntry_Font*)ToriDraw_MapSearch(scene->fonts_hmap, &font_id, TORIDRAW_MAP_FIND);
    if( !entry )
        return;

    /* The teardown SceneFontAdd does when it replaces an entry: the unload
     * event is what lets a renderer drop its atlas texture. */
    if( entry->font )
    {
        td_scene_emit_font(scene, TORIDRAW_EVENT_FONT_UNLOAD, font_id, entry->font);
        ToriDraw_FontFree(entry->font);
    }
    entry->font = NULL;
    ToriDraw_MapSearch(scene->fonts_hmap, &font_id, TORIDRAW_MAP_REMOVE);
    td_scene_ui_assets_changed(scene);
}

/* --- sound assets --------------------------------------------------------- */

struct ToriDraw_Sound*
ToriDraw_SoundNew(
    int16_t* samples,
    int sample_count,
    int sample_rate,
    int loop_start,
    int loop_end,
    bool ping_pong,
    int queue_delay)
{
    struct ToriDraw_Sound* sound;

    if( sample_count <= 0 )
    {
        TORIDRAW_FREE(samples);
        return NULL;
    }
    assert(samples);
    sound = TORIDRAW_CALLOC(1, sizeof(*sound));
    assert(sound);
    sound->samples = samples;
    sound->sample_count = sample_count;
    sound->sample_rate = sample_rate;
    sound->loop_start = loop_start;
    sound->loop_end = loop_end;
    sound->ping_pong = ping_pong;
    sound->queue_delay = queue_delay;
    return sound;
}

void
ToriDraw_SoundFree(struct ToriDraw_Sound* sound)
{
    if( !sound )
        return;
    TORIDRAW_FREE(sound->samples);
    TORIDRAW_FREE(sound);
}

void
ToriDraw_SceneSoundAdd(
    struct ToriDraw_Scene* scene,
    int sound_id,
    struct ToriDraw_Sound* sound)
{
    assert(scene);
    if( sound_id < 0 )
    {
        ToriDraw_SoundFree(sound);
        return;
    }
    assert(sound);

    /*
     * Grow *before* the search and never after it.
     *
     * `td_scene_maybe_grow_hmap` reallocates the map's slot buffer, so an entry
     * pointer taken before it dangles afterwards -- and the writes below would
     * land in freed memory while the copy that survived the rehash kept an
     * uninitialised `sound`. The symptom is not a crash: the clip is simply not
     * in the map, the next lookup misses, and the previous one leaks. It only
     * bites on the two adds that straddle a growth threshold, which is why it
     * survives casual testing.
     *
     * `td_scene_prepare_hmap_insert` already grows whenever the map is at 3/4,
     * so there is always room for the insert that follows.
     */
    td_scene_prepare_hmap_insert(scene->sounds_hmap);
    struct MapEntry_Sound* existing = (struct MapEntry_Sound*)ToriDraw_MapSearch(
        scene->sounds_hmap, &sound_id, TORIDRAW_MAP_FIND);
    struct MapEntry_Sound* entry;

    /*
     * A fresh slot's payload is uninitialised (the map's buffer is malloc'd and
     * INSERT only writes the key), so `entry->sound` is only meaningful when the
     * key was already present. FIND first, then INSERT -- they return the same
     * slot for an existing key.
     */
    if( existing && existing->sound )
    {
        /* Unload before free: the event carries the id, and a backend that
         * copied the samples needs to be told to drop its copy before this one
         * goes away. */
        td_scene_emit_sound(scene, TORIDRAW_EVENT_SOUND_UNLOAD, sound_id, existing->sound);
        ToriDraw_SoundFree(existing->sound);
        existing->sound = NULL;
    }

    entry = (struct MapEntry_Sound*)ToriDraw_MapSearch(
        scene->sounds_hmap, &sound_id, TORIDRAW_MAP_INSERT);
    if( !entry )
    {
        ToriDraw_SoundFree(sound);
        return;
    }

    entry->id = sound_id;
    entry->sound = sound;
    td_scene_emit_sound(scene, TORIDRAW_EVENT_SOUND_LOAD, sound_id, sound);
}

struct ToriDraw_Sound*
ToriDraw_SceneSoundGet(
    struct ToriDraw_Scene* scene,
    int sound_id)
{
    struct MapEntry_Sound* entry;

    assert(scene);
    if( sound_id < 0 || !scene->sounds_hmap )
        return NULL;
    entry = (struct MapEntry_Sound*)ToriDraw_MapSearch(
        scene->sounds_hmap, &sound_id, TORIDRAW_MAP_FIND);
    return entry ? entry->sound : NULL;
}

bool
ToriDraw_SceneSoundHas(
    struct ToriDraw_Scene* scene,
    int sound_id)
{
    return ToriDraw_SceneSoundGet(scene, sound_id) != NULL;
}

void
ToriDraw_SceneSoundRemove(
    struct ToriDraw_Scene* scene,
    int sound_id)
{
    struct MapEntry_Sound* entry;

    assert(scene);
    if( sound_id < 0 || !scene->sounds_hmap )
        return;
    entry = (struct MapEntry_Sound*)ToriDraw_MapSearch(
        scene->sounds_hmap, &sound_id, TORIDRAW_MAP_FIND);
    if( !entry || !entry->sound )
        return;
    td_scene_emit_sound(scene, TORIDRAW_EVENT_SOUND_UNLOAD, sound_id, entry->sound);
    ToriDraw_SoundFree(entry->sound);
    entry->sound = NULL;
    entry->id = -1;
}

void
ToriDraw_SceneSoundsReemitLoads(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_MapIter* iter;
    struct MapEntry_Sound* entry = NULL;

    assert(scene);
    if( !scene->sounds_hmap )
        return;
    iter = ToriDraw_MapIterNew(scene->sounds_hmap);
    while( (entry = (struct MapEntry_Sound*)ToriDraw_MapIterNext(iter)) )
    {
        if( entry->sound )
            td_scene_emit_sound(scene, TORIDRAW_EVENT_SOUND_LOAD, entry->id, entry->sound);
    }
    ToriDraw_MapIterFree(iter);
}

struct ToriDraw_Font*
ToriDraw_SceneFontGet(
    struct ToriDraw_Scene* scene,
    int font_id)
{
    assert(scene);

    struct MapEntry_Font* entry =
        (struct MapEntry_Font*)ToriDraw_MapSearch(scene->fonts_hmap, &font_id, TORIDRAW_MAP_FIND);
    if( !entry )
        return NULL;
    return entry->font;
}

bool
ToriDraw_SceneFontHas(
    struct ToriDraw_Scene* scene,
    int font_id)
{
    return ToriDraw_SceneFontGet(scene, font_id) != NULL;
}

void
ToriDraw_SceneCacheFontSet(
    struct ToriDraw_Scene* scene,
    int cache_font_id,
    struct ToriDraw_Font* font)
{
    assert(scene);
    if( cache_font_id < 0 || cache_font_id >= TORIDRAW_CACHE_FONT_SLOT_COUNT )
        return;
    scene->cache_fonts[cache_font_id] = font;
}

struct ToriDraw_Font*
ToriDraw_SceneCacheFontGet(
    struct ToriDraw_Scene* scene,
    int cache_font_id)
{
    assert(scene);
    if( cache_font_id < 0 || cache_font_id >= TORIDRAW_CACHE_FONT_SLOT_COUNT )
        return NULL;
    return scene->cache_fonts[cache_font_id];
}

void
ToriDraw_SceneModelAdd(
    struct ToriDraw_Scene* scene,
    int model_id,
    struct ToriDraw_ModelHandle model)
{
    td_scene_prepare_hmap_insert(scene->models_hmap);
    struct MapEntry_ToriModel* entry = (struct MapEntry_ToriModel*)ToriDraw_MapSearch(
        scene->models_hmap, &model_id, TORIDRAW_MAP_INSERT);
    if( !entry )
        return;
    /* No post-search grow: it reallocates the slot buffer and would dangle the
     * entry pointer the writes below use. `td_scene_prepare_hmap_insert` above
     * already guarantees room. See ToriDraw_SceneSoundAdd for what the dangling
     * write actually looks like when it happens. */

    static _Atomic uint64_t next_model_revision = 1;
    entry->id = model_id;
    entry->revision = atomic_fetch_add(&next_model_revision, 1);
    if( !entry->revision ) abort();
    entry->model = model;
    td_scene_ui_assets_changed(scene);
}

struct ToriDraw_ModelHandle
ToriDraw_SceneModelGet(
    struct ToriDraw_Scene* scene,
    int model_id)
{
    struct MapEntry_ToriModel* entry = (struct MapEntry_ToriModel*)ToriDraw_MapSearch(
        scene->models_hmap, &model_id, TORIDRAW_MAP_FIND);

    struct ToriDraw_ModelHandle model = { .kind = TORIDRAWMK_NONE };
    if( !entry )
        return model;

    return entry->model;
}

uint64_t
ToriDraw_SceneModelRevision(struct ToriDraw_Scene* scene, int model_id)
{
    struct MapEntry_ToriModel* entry = (struct MapEntry_ToriModel*)ToriDraw_MapSearch(
        scene->models_hmap, &model_id, TORIDRAW_MAP_FIND);
    return entry ? entry->revision : 0;
}

bool
ToriDraw_SceneModelHas(
    struct ToriDraw_Scene* scene,
    int model_id)
{
    return ToriDraw_ModelKindIsFull(ToriDraw_SceneModelGet(scene, model_id).kind);
}

struct ToriDraw_ModelHandle
ToriDraw_SceneModelRemove(
    struct ToriDraw_Scene* scene,
    int model_id)
{
    struct ToriDraw_ModelHandle none = { .kind = TORIDRAWMK_NONE };
    assert(scene);

    struct MapEntry_ToriModel* entry = (struct MapEntry_ToriModel*)ToriDraw_MapSearch(
        scene->models_hmap, &model_id, TORIDRAW_MAP_REMOVE);
    if( !entry )
        return none;

    td_scene_ui_assets_changed(scene);
    return entry->model;
}

void
ToriDraw_SceneModelsClearAll(struct ToriDraw_Scene* scene)
{
    bool changed;

    assert(scene);
    assert(scene->models_hmap);

    changed = ToriDraw_MapCount(scene->models_hmap) > 0;

    td_scene_free_models_map(scene->models_hmap);
    td_scene_map_reset(&scene->models_hmap, sizeof(struct MapEntry_ToriModel), 1024);
    if( changed )
        td_scene_ui_assets_changed(scene);
}

void
ToriDraw_SceneAnimationAdd(
    struct ToriDraw_Scene* scene,
    int anim_id,
    struct ToriDraw_Animation* animation)
{
    td_scene_prepare_hmap_insert(scene->animation_hmap);
    struct MapEntry_Animation* entry = (struct MapEntry_Animation*)ToriDraw_MapSearch(
        scene->animation_hmap, &anim_id, TORIDRAW_MAP_INSERT);
    if( !entry )
        return;
    /* No post-search grow: it reallocates the slot buffer and would dangle the
     * entry pointer the writes below use. `td_scene_prepare_hmap_insert` above
     * already guarantees room. See ToriDraw_SceneSoundAdd for what the dangling
     * write actually looks like when it happens. */

    /* First registration wins; a duplicate is freed instead of replacing it.
     *
     * The registry is not the only owner of a `ToriDraw_Animation*`. Scene
     * elements cache the resolved pointer directly (`element->animation`,
     * `element->secondary_animation`), and so does every render command already
     * built for this frame -- none of them are notified. Freeing the registered
     * animation to install a second copy of the SAME sequence therefore dangles
     * every element currently playing it, and the read that follows is
     * `animation->frames[frame].length` in ToriDraw_SceneElementApplyAnimation:
     * freed memory that reads <= 0 takes the hole-frame branch and resets the
     * model to its bind pose, and freed memory that reads > 0 poses it from a
     * garbage keyframe. "The model snaps back to bind pose now and then" is
     * exactly what that looks like.
     *
     * Duplicates are reachable because the load tasks dedupe against what is
     * *registered*, not against what is *in flight*: two SequenceLoad tasks for
     * one seq id can both be queued during the load window and both land here.
     * Nothing wants the second one -- the two decode the same archive to equal
     * data -- so keeping the pointer the elements already hold is both the safe
     * answer and the correct one. */
    if( entry->animation )
    {
        if( entry->animation != animation )
            ToriDraw_AnimationFree(animation);
        return;
    }

    entry->id = anim_id;
    entry->animation = animation;
    if( scene->animation_log_count == scene->animation_log_cap )
    {
        int cap = scene->animation_log_cap ? scene->animation_log_cap * 2 : 512;

        scene->animation_log =
            TORIDRAW_REALLOC(scene->animation_log, (size_t)cap * sizeof(*scene->animation_log));
        assert(scene->animation_log);
        scene->animation_log_cap = cap;
    }
    scene->animation_log[scene->animation_log_count++] = anim_id;
}

int const*
ToriDraw_SceneAnimationLog(
    struct ToriDraw_Scene const* scene,
    int* out_count)
{
    assert(scene);
    assert(out_count);
    *out_count = scene->animation_log_count;
    return scene->animation_log;
}

struct ToriDraw_Animation*
ToriDraw_SceneAnimationGet(
    struct ToriDraw_Scene* scene,
    int anim_id)
{
    struct MapEntry_Animation* entry = (struct MapEntry_Animation*)ToriDraw_MapSearch(
        scene->animation_hmap, &anim_id, TORIDRAW_MAP_FIND);
    if( !entry )
        return NULL;
    return entry->animation;
}

bool
ToriDraw_SceneAnimationHas(
    struct ToriDraw_Scene* scene,
    int anim_id)
{
    return ToriDraw_SceneAnimationGet(scene, anim_id) != NULL;
}

void
ToriDraw_SceneSetTexture(
    struct ToriDraw_Scene* scene,
    int id,
    struct ToriDraw_Texture* texture)
{
    assert(scene);
    /* Cache data can name any id; out of range is a runtime reject, not an
     * assert. PublishTextures hands ownership of `texture`, so free it here. */
    if( id < 0 || id >= TORIDRAW_TEXTURE_ID_CAPACITY )
    {
        if( texture )
            ToriDraw_TextureFree(texture);
        return;
    }

    struct ToriDraw_TextureState* tex_state = ToriDraw_SceneTexState(scene);
    if( !tex_state )
    {
        if( texture )
            ToriDraw_TextureFree(texture);
        return;
    }

    struct ToriDraw_TextureMap* map = &tex_state->texture_map;
    struct ToriDraw_Texture* const old = map->textures[id];

    if( old == texture )
        return;

    if( old )
    {
        td_scene_emit(scene, TORIDRAW_EVENT_TEX_UNLOAD, 0, 0, 0, id, NULL, NULL, NULL);
        ToriDraw_TextureFree(old);
        map->textures[id] = NULL;
    }

    if( texture )
    {
        map->textures[id] = texture;
        td_scene_emit(scene, TORIDRAW_EVENT_TEX_LOAD, 0, 0, 0, id, NULL, NULL, texture);
        if( id >= map->count )
            map->count = id + 1;
    }
    else if( id == map->count - 1 )
    {
        while( map->count > 0 && !map->textures[map->count - 1] )
            map->count--;
    }
}

void
ToriDraw_SceneClear(struct ToriDraw_Scene* scene)
{
    int i;
    int next;

    assert(scene);

    for( i = scene->elements.head; i != TORIDRAW_INTRUSIVE_NIL; i = next )
    {
        struct ToriDraw_SceneElement* element;

        next = scene->elements.nodes[i].next;
        element = td_scene_element_ptr(scene, i);
        if( !element )
            continue;

        if( element->anim_seq_id != -1 )
        {
            td_scene_emit(
                scene,
                TORIDRAW_EVENT_ANIM_UNLOAD,
                0,
                i,
                0,
                0,
                ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
                NULL,
                NULL);
        }
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_MODEL_UNLOAD,
            0,
            i,
            0,
            0,
            ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
            NULL,
            NULL);
        td_scene_dispose_element_model(element);
        td_scene_reset_element(element);
        ToriDraw_IntrusiveListRelease(&scene->elements, i);
    }

    scene->batch_building = false;
    scene->current_batch_id = 0;
    scene->current_batch_element_count = 0;
    scene->next_batch_id = 0;
    scene->anim_list_dirty = true;
    /* The reset takes a stage with it (a renderer drops both batches, and a
     * zoned one every zone). */
    scene->staged_batch_plus1 = 0;
    scene->staged_pool = -1;
    scene->staged_cursor = 0;
    scene->zones_sent_count = 0;
    td_zone_plan_free(scene->stage_zone_plan);
    scene->stage_zone_plan = NULL;

    td_scene_emit(scene, TORIDRAW_EVENT_SCENE_RESET, 0, 0, 0, 0, NULL, NULL, NULL);
}

/* Bury a model for ToriDraw_SceneGraveyardDrain. */
static void
td_scene_bury_model(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element)
{
    if( element->model.kind == TORIDRAWMK_NONE )
        return;
    if( scene->graveyard_count == scene->graveyard_cap )
    {
        int const cap = scene->graveyard_cap ? scene->graveyard_cap * 2 : 4096;
        struct ToriDraw_ModelHandle* grown = (struct ToriDraw_ModelHandle*)TORIDRAW_REALLOC(
            scene->graveyard, (size_t)cap * sizeof(*grown));
        assert(grown);
        scene->graveyard = grown;
        scene->graveyard_cap = cap;
    }
    scene->graveyard[scene->graveyard_count++] = element->model;
    element->model.kind = TORIDRAWMK_NONE;
    element->model.u.model.model = NULL;
}

int
ToriDraw_SceneGraveyardDrain(
    struct ToriDraw_Scene* scene,
    int max_models)
{
    assert(scene);
    assert(max_models > 0);
    while( scene->graveyard_count > 0 && max_models-- > 0 )
        ToriDraw_ModelHandleFree(scene->graveyard[--scene->graveyard_count]);
    return scene->graveyard_count;
}

static void
td_scene_clear_pool(
    struct ToriDraw_Scene* scene,
    int pool,
    bool defer_free);

void
ToriDraw_SceneClearPool(
    struct ToriDraw_Scene* scene,
    int pool)
{
    td_scene_clear_pool(scene, pool, false);
}

void
ToriDraw_SceneClearPoolDeferFree(
    struct ToriDraw_Scene* scene,
    int pool)
{
    td_scene_clear_pool(scene, pool, true);
}

static void
td_scene_clear_pool(
    struct ToriDraw_Scene* scene,
    int pool,
    bool defer_free)
{
    int i;
    int next;
    bool clear_retained_batch;

    assert(scene);
    assert(pool >= 0);
    assert(pool < 256);
    /* Only view 0's static geometry goes into the retained batch arena, so
     * only its clear may drop the arena wholesale; every other pool (a boat
     * deck's static half, any view's entities) is unloaded element by element
     * so the arena — and with it the mainland — is left alone. */
    clear_retained_batch = pool == TORIDRAW_SCENE_POOL_STATIC;

    for( i = scene->elements.head; i != TORIDRAW_INTRUSIVE_NIL; i = next )
    {
        struct ToriDraw_SceneElement* element;

        next = scene->elements.nodes[i].next;
        element = td_scene_element_ptr(scene, i);
        if( !element || element->pool != (uint8_t)pool )
            continue;

        /* An element whose loads were withheld was never seen by a renderer,
         * so there is nothing for it to unload. */
        if( !clear_retained_batch && !element->load_deferred && element->anim_seq_id != -1 )
        {
            td_scene_emit(
                scene,
                TORIDRAW_EVENT_ANIM_UNLOAD,
                0,
                i,
                0,
                0,
                ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
                NULL,
                NULL);
        }
        if( !clear_retained_batch && !element->load_deferred )
            td_scene_emit(
                scene,
                TORIDRAW_EVENT_MODEL_UNLOAD,
                0,
                i,
                0,
                0,
                ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
                NULL,
                NULL);
        if( defer_free )
            td_scene_bury_model(scene, element);
        else
            td_scene_dispose_element_model(element);
        td_scene_reset_element(element);
        ToriDraw_IntrusiveListRelease(&scene->elements, i);
    }

    scene->anim_list_dirty = true;

    /* The staged pool's clear before its adoption: the stage goes with it --
     * for a zoned renderer, the zones sent for it. */
    if( scene->staged_batch_plus1 != 0 && pool == scene->staged_pool )
    {
        if( scene->zone_commands )
        {
            td_zones_drop(scene, true);
            td_zone_plan_free(scene->stage_zone_plan);
            scene->stage_zone_plan = NULL;
        }
        else
            td_scene_emit(
                scene, TORIDRAW_EVENT_BATCH_CLEAR, (scene->staged_batch_plus1 - 1), 0, 0, 0, NULL, NULL, NULL);
        scene->staged_batch_plus1 = 0;
        scene->staged_pool = -1;
        scene->staged_cursor = 0;
    }

    if( pool == TORIDRAW_SCENE_POOL_STATIC )
    {
        /* A zoned renderer's drawn zones go zone by zone (a pending window
         * stays); the BATCH_CLEAR below still clears its retained models. */
        if( scene->zone_commands )
            td_zones_drop(scene, false);
        scene->batch_building = false;
        scene->current_batch_id = 0;
        scene->current_batch_element_count = 0;
        /* Ids restart, past a stage that is still to be swapped in. */
        scene->next_batch_id = scene->staged_batch_plus1 != 0
                                   ? scene->staged_batch_plus1
                                   : 0;
        /* Static geometry and all prebaked poses share one retained arena.
         * Clear it wholesale on a map rebuild instead of issuing thousands of
         * append-only per-element unloads. */
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_CLEAR,
            TORIDRAW_SCENE_INVALID_BATCH_ID,
            0,
            0,
            0,
            NULL,
            NULL,
            NULL);
    }
}

int
ToriDraw_SceneElementAdd(struct ToriDraw_Scene* scene)
{
    assert(scene);
    return td_scene_allocate_element_id(scene, TORIDRAW_SCENE_POOL_STATIC);
}

int
ToriDraw_SceneElementAddPool(
    struct ToriDraw_Scene* scene,
    int pool)
{
    assert(scene);
    return td_scene_allocate_element_id(scene, pool);
}

void
ToriDraw_SceneElementSetPool(
    struct ToriDraw_Scene* scene,
    int element_id,
    int pool)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    /* Same bound as the allocator: the tag is one byte, and a pool past the end
     * would wrap onto another view's elements and be freed on that view's
     * clear. */
    assert(pool >= 0);
    assert(pool < 256);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    element->pool = (uint8_t)pool;
}

int
ToriDraw_SceneElementPool(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    assert(scene);
    if( !td_scene_element_valid(scene, element_id) )
        return -1;
    return (int)td_scene_element_ptr(scene, element_id)->pool;
}

int
ToriDraw_SceneElementLiveCount(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->elements.live;
}

int
ToriDraw_ScenePoolCount(
    struct ToriDraw_Scene* scene,
    int pool)
{
    int n = 0;

    assert(scene);
    assert(pool >= 0);
    assert(pool < 256);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement const* element = td_scene_element_ptr(scene, id);
        if( element && element->pool == (uint8_t)pool )
            n++;
    }
    return n;
}

void
ToriDraw_SceneSetDeferredPool(
    struct ToriDraw_Scene* scene,
    int pool)
{
    assert(scene);
    assert(pool >= -1);
    assert(pool < 256);
    /* The batch arena is view 0's static pool's alone; deferring it would
     * leave the frame drawing elements no renderer has loaded. */
    assert(pool != TORIDRAW_SCENE_POOL_STATIC);
    /* One deferred pool at a time, set and cleared by its owner. */
    assert(pool == -1 || scene->deferred_pool_plus1 == 0);
    scene->deferred_pool_plus1 = pool + 1;
}

void
ToriDraw_SceneSetBatchStaging(
    struct ToriDraw_Scene* scene,
    bool supported)
{
    assert(scene);
    scene->batch_staging_supported = supported;
}

bool
ToriDraw_SceneBatchStagingSupported(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->batch_staging_supported;
}

void
ToriDraw_SceneSetZoneCommands(
    struct ToriDraw_Scene* scene,
    bool supported)
{
    assert(scene);
    /* Said by a renderer as it comes up, before the scene's static world is
     * sent to it: nothing of a batch is half way to it. */
    assert(!scene->batch_building);
    scene->zone_commands = supported;
}

bool
ToriDraw_SceneZoneCommands(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->zone_commands;
}

void
ToriDraw_SceneSetZoneWindow(
    struct ToriDraw_Scene* scene,
    int pool,
    int base_tile_x,
    int base_tile_z,
    int size_tiles)
{
    struct ToriDraw_ZoneWindow* window;
    assert(scene);
    assert(pool >= 0);
    assert(pool < 256);
    assert(size_tiles > 0);
    /* Zones are whole: a scene's base is a zone corner (World: (zone - 6) * 8,
     * or a map square's). A base inside a zone would place every zone-local
     * vertex off by the remainder. */
    assert(base_tile_x % TORIDRAW_ZONE_TILES == 0);
    assert(base_tile_z % TORIDRAW_ZONE_TILES == 0);
    window = pool == TORIDRAW_SCENE_POOL_STATIC ? &scene->zone_window_live : &scene->zone_window_stage;
    window->set = true;
    window->base_tile_x = base_tile_x;
    window->base_tile_z = base_tile_z;
    window->size_tiles = size_tiles;
}

void
ToriDraw_SceneSetStageRecordBytes(
    struct ToriDraw_Scene* scene,
    uint32_t bytes)
{
    assert(scene);
    scene->stage_record_bytes = bytes;
}

uint32_t
ToriDraw_SceneStageRecordBytes(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_record_bytes;
}

void
ToriDraw_SceneSetWorldPending(
    struct ToriDraw_Scene* scene,
    bool pending)
{
    assert(scene);
    scene->world_pending = pending;
}

bool
ToriDraw_SceneWorldPending(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->world_pending || scene->world_replace_queued;
}

void
ToriDraw_SceneWorldReplaceTaken(struct ToriDraw_Scene* scene)
{
    assert(scene);
    scene->world_replace_queued = false;
}

void
ToriDraw_SceneSetStageGpu(
    struct ToriDraw_Scene* scene,
    uint64_t in_use,
    uint64_t cap)
{
    assert(scene);
    scene->stage_gpu_in_use = in_use;
    scene->stage_gpu_cap = cap;
}

void
ToriDraw_SceneStageGpu(
    const struct ToriDraw_Scene* scene,
    uint64_t* out_in_use,
    uint64_t* out_cap)
{
    assert(scene);
    assert(out_in_use);
    assert(out_cap);
    *out_in_use = scene->stage_gpu_in_use;
    *out_cap = scene->stage_gpu_cap;
}

void
ToriDraw_SceneSetStageExpected(
    struct ToriDraw_Scene* scene,
    int records)
{
    assert(scene);
    assert(records >= 0);
    scene->stage_expected_records = records;
}

int
ToriDraw_SceneStageExpected(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_expected_records;
}

void
ToriDraw_SceneSetStagePoolPolicy(
    struct ToriDraw_Scene* scene,
    uint64_t cap,
    bool keep)
{
    assert(scene);
    scene->stage_pool_cap = cap;
    scene->stage_pool_keep = keep;
}

void
ToriDraw_SceneStagePoolPolicy(
    const struct ToriDraw_Scene* scene,
    uint64_t* out_cap,
    bool* out_keep)
{
    assert(scene);
    assert(out_cap);
    assert(out_keep);
    *out_cap = scene->stage_pool_cap;
    *out_keep = scene->stage_pool_keep;
}

void
ToriDraw_SceneStageBatchBegin(
    struct ToriDraw_Scene* scene,
    int pool)
{
    assert(scene);
    assert(scene->batch_staging_supported);
    assert(td_scene_pool_deferred(scene, pool));
    assert(scene->staged_batch_plus1 == 0);
    assert(!scene->batch_building);
    scene->staged_batch_plus1 = 1 + scene->next_batch_id++;
    scene->staged_pool = pool;
    scene->staged_cursor = 0;
    scene->staged_sent = false;
    scene->staged_prepared = false;
    scene->staged_whole = false;
    /* A zoned renderer is sent the stage as the zones of its window, nearest
     * the centre first, a few at a step; nothing opens a stage there. */
    if( scene->zone_commands )
    {
        assert(!scene->stage_zone_plan);
        scene->stage_zone_plan = td_zone_plan_new(scene, &scene->zone_window_stage, pool, false);
        return;
    }
    td_scene_emit(
        scene, TORIDRAW_EVENT_BATCH_STAGE_BEGIN, (scene->staged_batch_plus1 - 1), 0, 0, 0, NULL, NULL, NULL);
}

bool
ToriDraw_SceneStageBatchStep(
    struct ToriDraw_Scene* scene,
    int max_adds)
{
    int adds = 0;
    int looked = 0;

    assert(scene);
    assert(max_adds > 0);
    assert(scene->staged_batch_plus1 != 0);
    /* Zoned: whole zones, until a step's adds are spent (at least one zone a
     * step, however large). */
    if( scene->zone_commands )
    {
        struct ToriDraw_ZonePlan* plan = scene->stage_zone_plan;
        assert(plan);
        while( plan->cursor < plan->zone_count )
        {
            if( adds >= max_adds )
                return false;
            adds += td_zone_plan_send(scene, plan, plan->cursor, true);
            plan->cursor++;
            scene->staged_prepared = false;
            scene->staged_whole = false;
        }
        scene->staged_sent = true;
        return true;
    }
    /* By index rather than along the element list: the list changes between
     * steps (the live scene's entities come and go), an index does not. Up
     * to the slots ever made, not TORIDRAW_SCENE_MAX_ELEMENTS: past them
     * there is nothing to send. */
    while( scene->staged_cursor < scene->elements.count )
    {
        struct ToriDraw_SceneElement* element;
        int const id = scene->staged_cursor;

        if( adds >= max_adds || looked >= 8 * max_adds )
            return false;
        scene->staged_cursor++;
        looked++;
        element = td_scene_element_ptr(scene, id);
        if( !element || element->pool != (uint8_t)scene->staged_pool || !element->load_deferred ||
            element->stage_emitted )
            continue;
        element->stage_emitted = true;
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_MODEL_ADD,
            (scene->staged_batch_plus1 - 1),
            id,
            0,
            0,
            &element->model,
            NULL,
            NULL);
        adds++;
        scene->staged_prepared = false;
        scene->staged_whole = false;
    }
    scene->staged_sent = true;
    return true;
}

void
ToriDraw_SceneStageBatchMarkPrepared(
    struct ToriDraw_Scene* scene,
    int batch_id,
    bool whole)
{
    assert(scene);
    if( scene->staged_batch_plus1 == batch_id + 1 && scene->staged_sent )
    {
        scene->staged_prepared = true;
        scene->staged_whole = whole;
    }
}

void
ToriDraw_SceneStageBatchMarkUnprepared(
    struct ToriDraw_Scene* scene,
    int batch_id)
{
    assert(scene);
    if( scene->staged_batch_plus1 == batch_id + 1 )
    {
        scene->staged_prepared = false;
        scene->staged_whole = false;
    }
}

bool
ToriDraw_SceneStageBatchPrepared(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->staged_batch_plus1 != 0 && scene->staged_sent && scene->staged_prepared;
}

bool
ToriDraw_SceneStageBatchSent(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->staged_batch_plus1 != 0 && scene->staged_sent;
}

bool
ToriDraw_SceneStageBatchOpen(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->staged_batch_plus1 != 0;
}

int
ToriDraw_SceneStageBatchId(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->staged_batch_plus1 - 1;
}

void
ToriDraw_SceneStageBatchForget(struct ToriDraw_Scene* scene)
{
    assert(scene);
    scene->batch_staging_supported = false;
    /* So with zones: the next renderer says whether it takes them, and holds
     * none of the ones sent to this one. */
    scene->zone_commands = false;
    scene->zones_sent_count = 0;
    td_zone_plan_free(scene->stage_zone_plan);
    scene->stage_zone_plan = NULL;
    /* The renderer that was building a world goes with it; the next one
     * replays the scene and says again (trspk_bake). */
    scene->world_pending = false;
    scene->world_replace_queued = false;
    scene->stage_gpu_cap = 0u;
    if( scene->staged_batch_plus1 == 0 )
        return;
    /* What was sent went to the renderer that is gone: the adoption sends
     * the whole pool again, as an ordinary batch. */
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
        if( element && element->pool == (uint8_t)scene->staged_pool )
        {
            element->stage_emitted = false;
            element->zone_record_sent = false;
        }
    }
    scene->staged_batch_plus1 = 0;
    scene->staged_pool = -1;
    scene->staged_cursor = 0;
    scene->staged_sent = false;
    scene->staged_prepared = false;
    scene->staged_whole = false;
}

void
ToriDraw_SceneAdoptPool(
    struct ToriDraw_Scene* scene,
    int from_pool,
    int to_pool)
{
    bool batch;
    bool staged;
    /* An element of the stage sent to it again here: the renderer has to
     * bake it after the swap, so the swap is not of a whole stage. */
    bool resent = false;

    assert(scene);
    assert(from_pool >= 0);
    assert(from_pool < 256);
    assert(to_pool >= 0);
    assert(to_pool < 256);
    assert(from_pool != to_pool);
    /* Nothing may be mid-batch: the adoption's own batch is the one that
     * carries view 0's static geometry. */
    assert(!scene->batch_building);
    assert(!td_scene_pool_deferred(scene, to_pool));

    /* Into view 0's static pool, the loads go out as the world build a
     * blocking rebuild emits -- BATCH_BEGIN, a BATCH_MODEL_ADD per element,
     * BATCH_END -- so a retained renderer bakes them into its static arena
     * exactly as it bakes a build. Any other pool loads element by element,
     * as a boat deck always has. */
    batch = to_pool == TORIDRAW_SCENE_POOL_STATIC;
    /* Staged: the renderer has (most of) this batch already. What it lacks
     * goes into the stage, the stage is swapped in after the loop, and the
     * tracks' ANIM_LOADs below mark their elements on the stage as they would
     * on a batch built here. */
    staged = batch && scene->staged_batch_plus1 != 0 &&
             scene->staged_pool == from_pool;
    if( staged )
        scene->current_batch_id = (scene->staged_batch_plus1 - 1);
    else if( batch )
        ToriDraw_SceneBatchBegin(scene);
    /* Zoned and staged: the zones the steps had not sent yet go now, ahead of
     * the elements' tracks (an ANIM_LOAD hides its loc's record). */
    if( staged && scene->zone_commands )
    {
        struct ToriDraw_ZonePlan* plan = scene->stage_zone_plan;
        assert(plan);
        while( plan->cursor < plan->zone_count )
        {
            (void)td_zone_plan_send(scene, plan, plan->cursor, true);
            plan->cursor++;
        }
    }
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);

        if( !element || element->pool != (uint8_t)from_pool )
            continue;
        element->pool = (uint8_t)to_pool;
        element->zone_record_sent = false;
        if( !element->load_deferred )
            continue;
        element->load_deferred = false;
        if( staged && element->stage_emitted )
            element->stage_emitted = false;
        else if( staged && scene->zone_commands )
            /* Changed since its zone was sent (zones are immutable), or made
             * after the zones were planned: the per-element way, as any
             * runtime change of a zone's element is. */
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, 0, id, 0, 0, &element->model, NULL, NULL);
        else if( batch && scene->zone_commands )
        {
            /* Sent with its zone by the batch's END, its tracks after it. */
            element->pending_batch_add = true;
            continue;
        }
        else if( batch )
        {
            resent = resent || staged;
            td_scene_emit(
                scene,
                TORIDRAW_EVENT_BATCH_MODEL_ADD,
                scene->current_batch_id,
                id,
                0,
                0,
                &element->model,
                NULL,
                NULL);
        }
        else
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, 0, id, 0, 0, &element->model, NULL, NULL);
        /* Its tracks after its model, the order SetModel then SetAnimation
         * emits them in for a loc built in place. */
        for( int anim_index = 0; anim_index < 2 && !element->dynamic; anim_index++ )
        {
            struct ToriDraw_Animation* animation =
                anim_index == 0 ? element->animation : element->secondary_animation;
            int const before = scene->event_queue.count;
            if( !animation )
                continue;
            td_scene_emit(
                scene, TORIDRAW_EVENT_ANIM_LOAD, 0, id, 0, 0, &element->model, animation, NULL);
            if( scene->event_queue.count > before )
                scene->event_queue.events[scene->event_queue.count - 1].anim_index = anim_index;
        }
    }
    if( staged )
    {
        /* Not baked and up whole (unprepared, prepared with nothing baked, or
         * an element sent again above): the renderer takes the swap onto the
         * replace path, so this frame is blanked already. */
        if( scene->batch_staging_supported && (resent || !scene->staged_prepared || !scene->staged_whole) )
            scene->world_replace_queued = true;
        /* Zoned: the swap is the window's present. The caller made the new
         * scene's window the live pool's (WorldBuilder_HotSwap). */
        if( scene->zone_commands )
        {
            td_zones_present(scene, &scene->zone_window_live, true);
            td_zone_plan_free(scene->stage_zone_plan);
            scene->stage_zone_plan = NULL;
        }
        else
            td_scene_emit(
                scene, TORIDRAW_EVENT_BATCH_SWAP, (scene->staged_batch_plus1 - 1), 0, 0, 0, NULL, NULL, NULL);
        if( scene->next_batch_id < scene->staged_batch_plus1 )
            scene->next_batch_id = scene->staged_batch_plus1;
        scene->staged_batch_plus1 = 0;
        scene->staged_pool = -1;
        scene->staged_cursor = 0;
    }
    else if( batch )
        ToriDraw_SceneBatchEnd(scene);
    /* The adopted locs' sequences start ticking now. */
    scene->anim_list_dirty = true;
}

int
ToriDraw_SceneElementRemove(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);

    if( !td_scene_element_valid(scene, element_id) )
        return -1;

    element = td_scene_element_ptr(scene, element_id);
    td_scene_emit(
        scene,
        TORIDRAW_EVENT_MODEL_UNLOAD,
        0,
        element_id,
        0,
        0,
        element && ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
        NULL,
        NULL);

    td_scene_free_element_id(scene, element_id);
    return 0;
}

struct ToriDraw_SceneElement*
ToriDraw_SceneElementGet(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    return td_scene_element_ptr(scene, element_id);
}

void
ToriDraw_SceneElementPrefetchNode(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    int index;
    assert(scene);
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( index < 0 || index >= scene->elements.count )
        return;
    __builtin_prefetch(&scene->elements.nodes[index], 0, 1);
}

void
ToriDraw_SceneElementPrefetchData(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    int index;
    const void* data;
    assert(scene);
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( index < 0 || index >= scene->elements.count )
        return;
    data = scene->elements.nodes[index].data;
    if( data )
        __builtin_prefetch(data, 0, 1);
}

void
ToriDraw_SceneElementPrefetchDataBothLines(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    int index;
    const void* data;
    assert(scene);
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( index < 0 || index >= scene->elements.count )
        return;
    data = scene->elements.nodes[index].data;
    if( !data )
        return;
    __builtin_prefetch(data, 0, 1);
    __builtin_prefetch((const char*)data + 64, 0, 1);
}

static const struct ToriDraw_Model*
td_scene_element_prefetch_model_of(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    int index;
    const struct ToriDraw_SceneElement* element;
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( index < 0 || index >= scene->elements.count )
        return NULL;
    element = scene->elements.nodes[index].data;
    if( !element || !ToriDraw_ModelKindIsFull(element->model.kind) )
        return NULL;
    return element->model.u.model.model;
}

void
ToriDraw_SceneElementPrefetchModel(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    const struct ToriDraw_Model* model;
    assert(scene);
    model = td_scene_element_prefetch_model_of(scene, element_id);
    if( !model )
        return;
    /* flags, counts and the array pointers sit in the first two lines; the
     * bounds cylinder some 270 bytes in. */
    __builtin_prefetch(model, 0, 1);
    __builtin_prefetch((const char*)model + 64, 0, 1);
    __builtin_prefetch(&model->bounds_cylinder, 0, 1);
}

void
ToriDraw_SceneElementPrefetchArrays(
    const struct ToriDraw_Scene* scene,
    int element_id)
{
    const struct ToriDraw_Model* model;
    assert(scene);
    model = td_scene_element_prefetch_model_of(scene, element_id);
    if( !model )
        return;
    if( model->vertices_x )
        __builtin_prefetch(model->vertices_x, 0, 1);
    if( model->vertices_y )
        __builtin_prefetch(model->vertices_y, 0, 1);
    if( model->vertices_z )
        __builtin_prefetch(model->vertices_z, 0, 1);
    if( model->face_indices_a )
        __builtin_prefetch(model->face_indices_a, 0, 1);
    if( model->face_indices_b )
        __builtin_prefetch(model->face_indices_b, 0, 1);
    if( model->face_indices_c )
        __builtin_prefetch(model->face_indices_c, 0, 1);
}

bool
ToriDraw_SceneElementIsLive(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    return td_scene_element_valid(scene, element_id);
}

uint32_t
ToriDraw_SceneElementSerial(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    assert(scene);
    if( !td_scene_element_valid(scene, element_id) )
        return 0;
    return td_scene_element_ptr(scene, element_id)->serial;
}

int
ToriDraw_SceneElementSlotCount(struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->elements.count;
}

void
ToriDraw_SceneAnimListInvalidate(struct ToriDraw_Scene* scene)
{
    assert(scene);
    scene->anim_list_dirty = true;
}

int const*
ToriDraw_SceneAnimatedElements(
    struct ToriDraw_Scene* scene,
    int* out_count)
{
    assert(scene);
    assert(out_count);

    if( scene->anim_list_dirty )
    {
        /* Walk the live intrusive chain, not 0..elements.count. `count` is a
         * high-water slot index that never shrinks on free — scanning it made
         * every rebuild O(peak elements ever allocated), which climbed for the
         * life of a session whenever NPCs/spotanims churned through the pool. */
        int live = 0;
        for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
             id = scene->elements.nodes[id].next )
            live++;

        if( scene->anim_list_cap < live )
        {
            int cap = scene->anim_list_cap ? scene->anim_list_cap : 32;
            while( cap < live )
                cap <<= 1;
            {
                int* grown = (int*)TORIDRAW_REALLOC(scene->anim_list, (size_t)cap * sizeof(int));
                assert(grown);
                scene->anim_list = grown;
                scene->anim_list_cap = cap;
            }
        }

        scene->anim_list_count = 0;
        for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
             id = scene->elements.nodes[id].next )
        {
            struct ToriDraw_SceneElement const* element =
                (struct ToriDraw_SceneElement*)ToriDraw_IntrusiveListGet(&scene->elements, id);
            if( !element || element->anim_seq_id == -1 || element->anim_external )
                continue;
            /* Not ticked while deferred: a loc in a scene still being built
             * is in nobody's view, must not sound its frames, and starts its
             * sequence when it is adopted, as a loc built in place does. */
            if( td_scene_pool_deferred(scene, element->pool) )
                continue;
            scene->anim_list[scene->anim_list_count++] = id;
        }
        scene->anim_list_dirty = false;
    }

    *out_count = scene->anim_list_count;
    return scene->anim_list;
}

static void
td_scene_element_assign_model(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_ModelHandle model)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(ToriDraw_ModelKindIsFull(model.kind));
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    td_scene_dispose_element_model(element);
    element->model = model;
    td_scene_element_pose_invalidate(element);

    /* Ahead of the batch test: a deferred element is in no batch, open or not,
     * until its pool is adopted (ToriDraw_SceneAdoptPool). */
    if( td_scene_pool_deferred(scene, element->pool) )
    {
        /* Zoned, its record is in a zone already sent: the record is hidden
         * now, before the renderer could bake it from the model just freed
         * (zones are baked as they arrive, not at the swap). The adoption
         * sends the new model the per-element way. */
        if( scene->zone_commands && element->zone_record_sent )
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD, 0, element_id, 0, 0, NULL, NULL, NULL);
        element->load_deferred = true;
        element->stage_emitted = false;
    }
    else if( scene->batch_building )
        element->pending_batch_add = true;
    else
        td_scene_emit(
            scene, TORIDRAW_EVENT_MODEL_LOAD, 0, element_id, 0, 0, &element->model, NULL, NULL);
}

/*
 * Whether this element can pose the model it is holding. Only an element that
 * can be posed needs a bind pose, and in a loaded region almost none can: the
 * ~19k elements are overwhelmingly static scenery.
 */
static bool
td_scene_element_is_animated(const struct ToriDraw_SceneElement* element)
{
    assert(element);
    return element->animation != NULL || element->secondary_animation != NULL ||
           element->skeletal_animation != NULL || element->anim_seq_id > 0 ||
           element->anim2_seq_id > 0;
}

/*
 * The pose every keyframe composes against. Idempotent on purpose: a model that
 * already carries a bind pose keeps it, or whatever pose it is currently in
 * would become the new bind -- the same corruption from the other direction.
 */
static void
td_ensure_bind_pose(struct ToriDraw_ModelHandle* handle)
{
    struct ToriDraw_Model* model;

    assert(handle);
    if( handle->kind != TORIDRAWMK_MODEL )
        return;
    model = handle->u.model.model;
    if( !model || model->vertex_count <= 0 ||
        ToriDraw_ModelColdRead(model)->original_vertices_x )
        return;
    ToriDraw_ModelCaptureOriginalVertices(model);
}

void
ToriDraw_SceneElementSetModel(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_ModelHandle model)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    /*
     * Mounting a model is the last moment it is guaranteed to be at its bind
     * pose, and the first at which the renderer may animate it -- so it is
     * where the bind pose has to exist by. Without originals
     * ToriDraw_ModelAnimateReset silently returns and every keyframe composes
     * with the one before it, which looks like the model inflating into shards
     * rather than like anything missing.
     *
     * The case that reaches here is a model swapped UNDER a running animation
     * without the sequence being re-bound afterwards (a same-tick npc_changetype
     * + npc_anim that re-binds the sequence already playing), so the gate is
     * that the element is ALREADY animated. The opposite order -- model first,
     * animation after -- is covered where the element becomes animated:
     * SetAnimation, SetAnimationSeq and SetSecondaryAnimationSeq each capture.
     * Between the four, an element still cannot hold an unresettable model.
     *
     * The gate is what makes it affordable. Capturing for every element that
     * merely HAS a model meant three mallocs apiece across a whole region --
     * 3.3 MB of bind poses that nothing could ever read, in 58k heap blocks
     * whose per-block overhead the allocation tracker does not even see.
     */
    if( td_scene_element_is_animated(element) )
        td_ensure_bind_pose(&model);

    td_scene_element_assign_model(scene, element_id, model);
}

void
ToriDraw_SceneElementSetAnimation(
    struct ToriDraw_Scene* scene,
    int element_id,
    struct ToriDraw_Animation* animation,
    bool primary)
{
    struct ToriDraw_SceneElement* element;
    struct ToriDraw_Animation** slot;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    slot = primary ? &element->animation : &element->secondary_animation;
    /* Either branch changes what the next pose composes from: a new track,
     * or (below) the model reset to its bind pose. */
    td_scene_element_pose_invalidate(element);

    if( animation )
    {
        *slot = animation;
        /* Animated from here on, and SetModel declined to capture while it was
         * not. Whatever the model is holding now is its bind pose. */
        td_ensure_bind_pose(&element->model);
        /* A deferred element's track goes out with its model at adoption. */
        if( !element->dynamic && !td_scene_pool_deferred(scene, element->pool) )
        {
            struct ToriDraw_Event* event;
            int old_event_count = scene->event_queue.count;
            td_scene_emit(
                scene,
                TORIDRAW_EVENT_ANIM_LOAD,
                0,
                element_id,
                0,
                0,
                &element->model,
                animation,
                NULL);
            /* Retained renderers keep primary and secondary poses in separate
             * TRSPK pose tracks.  Preserve the track on the load event just as
             * BatchElementAddPose does for explicitly prebaked poses. */
            if( scene->event_queue.count > old_event_count )
            {
                event = &scene->event_queue.events[scene->event_queue.count - 1];
                event->anim_index = primary ? 0 : 1;
            }
        }
    }
    else
    {
        *slot = NULL;
        if( primary )
        {
            element->anim_seq_id = -1;
            element->is_skeletal = false;
            element->skeletal_animation = NULL;
            element->skeletal_play_frames = 0;
            scene->anim_list_dirty = true;
            if( element->model.kind == TORIDRAWMK_MODEL && element->model.u.model.model )
            {
                ToriDraw_ModelAnimateReset(element->model.u.model.model);
                /* The reset restores the AUTHORED bind pose; a model with a
                 * post-resize has to be put back into render scale or it
                 * springs to full size the moment its animation is dropped. */
                ToriDraw_ModelApplyPostTransforms(element->model.u.model.model);
                ToriDraw_ModelSetBoundsCylinder(element->model.u.model.model);
            }
        }
        if( !td_scene_pool_deferred(scene, element->pool) )
            td_scene_emit(
                scene, TORIDRAW_EVENT_ANIM_UNLOAD, 0, element_id, 0, 0, &element->model, NULL, NULL);
    }
}

void
ToriDraw_SceneElementSetAnimLoop(
    struct ToriDraw_Scene* scene,
    int element_id,
    bool loop)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    if( !td_scene_element_valid(scene, element_id) )
        return;

    element = td_scene_element_ptr(scene, element_id);
    if( element )
        element->anim_loop = loop;
}

void
ToriDraw_SceneElementSetAnimationSeq(
    struct ToriDraw_Scene* scene,
    int element_id,
    int seq_id)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    element->anim_seq_id = seq_id;
    element->anim_frame = 0;
    element->anim_cycle = 0;
    element->animation = NULL;
    element->is_skeletal = false;
    element->skeletal_animation = NULL;
    element->skeletal_play_frames = 0;
    scene->anim_list_dirty = true;
    td_scene_element_pose_invalidate(element);

    if( element->model.kind == TORIDRAWMK_MODEL )
    {
        struct ToriDraw_Model* model = element->model.u.model.model;
        ToriDraw_ModelAnimateReset(model);
        /* Capture before the resize: the bind pose every keyframe is applied to
         * is the model at its AUTHORED size (see post_resize). */
        ToriDraw_ModelCaptureOriginalVertices(model);
        ToriDraw_ModelApplyPostTransforms(model);
        ToriDraw_ModelSetBoundsCylinder(model);
    }
}

void
ToriDraw_SceneElementSetSecondaryAnimationSeq(
    struct ToriDraw_Scene* scene,
    int element_id,
    int seq_id)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    element->anim2_seq_id = seq_id;
    element->anim2_frame = 0;
    td_scene_element_pose_invalidate(element);
    if( seq_id <= 0 )
        element->secondary_animation = NULL;
    else
        td_ensure_bind_pose(&element->model);
}

void
ToriDraw_SceneElementPoseInvalidate(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);
    td_scene_element_pose_invalidate(element);
}

void
ToriDraw_SceneElementSetAnimFrames(
    struct ToriDraw_Scene* scene,
    int element_id,
    int primary_frame,
    int secondary_frame)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    element->anim_frame = primary_frame;
    element->anim2_frame = secondary_frame;
}

static void
td_scene_element_apply_animation(
    struct ToriDraw_SceneElement* element, int element_id,
    bool primary, int frame, bool reuse)
{
    struct ToriDraw_Model* model;
    assert(element);
    if( element->model.kind != TORIDRAWMK_MODEL )
        return;
    model = element->model.u.model.model;
    if( !model )
        return;

    if( element->is_skeletal )
    {
        struct ToriDraw_SkeletalAnim* skeletal = element->skeletal_animation;
        /* Skinning needs both halves: the palette and the model's per-vertex
         * bone influences. A skeletal seq bound to a model with no animaya skin
         * (a classic model, or one merged from parts that had none) has nothing
         * to pose — hold the rest pose rather than fault on the missing arrays. */
        const struct ToriDraw_ModelCold* skin = ToriDraw_ModelColdRead(model);
        if( !skeletal || skeletal->frame_count <= 0 || skin->animaya_vertex_count <= 0 ||
            !skin->animaya_group_counts || !skin->animaya_groups || !skin->animaya_scales )
            return;
        if( frame < 0 || frame >= skeletal->frame_count )
            frame = 0;

        /* Skeletal walkmerge (class394.method9194): an action seq with an
         * opcode-17 mask leaves the masked bones to the walk seq bound
         * beside it, when that walk is Animaya on the same rig. */
        const struct ToriDraw_SkeletalAnim* walk = NULL;
        int frame2 = 0;
        if( primary && element->animation && element->animation->maya_masks &&
            element->secondary_animation && element->secondary_animation->skeletal &&
            ToriDraw_SkeletalAnimSharesRig(skeletal, element->secondary_animation->skeletal) )
        {
            walk = element->secondary_animation->skeletal;
            frame2 = element->anim2_frame;
            if( frame2 < 0 || frame2 >= walk->frame_count )
                frame2 = 0;
        }
        if( td_scene_element_pose_matches(element, primary, frame, frame2, skeletal, walk, reuse) )
            return;
        if( walk )
            ToriDraw_ModelAnimateSkeletalMasked(
                model, skeletal, frame, walk, frame2, element->animation->maya_masks);
        else
            ToriDraw_ModelAnimateSkeletal(model, skeletal, frame);
        td_scene_element_pose_record(element, primary, frame, frame2, skeletal, walk);
    }
    else
    {
        struct ToriDraw_Animation* animation =
            primary ? element->animation : element->secondary_animation;
        if( !animation || !animation->base || !animation->frames || animation->frame_count <= 0 )
            return;
        if( frame < 0 || frame >= animation->frame_count )
            frame = 0;
        /* A sequence can carry hole frames (frame archive missing or zero
         * translators); hold the rest pose for those instead of asserting. */
        if( animation->frames[frame].length <= 0 )
        {
            ToriDraw_ModelAnimateReset(model);
            ToriDraw_ModelApplyPostTransforms(model);
            ToriDraw_ModelSetBoundsCylinder(model);
            element->posed_primary = -1;
            return;
        }

        /* The walkmerge blend below reads the secondary track; resolve what
         * it would use so the pose the model holds can be compared against
         * the one this call would produce before any of the work is done. */
        {
            struct ToriDraw_Animation* second = NULL;
            int frame2 = 0;
            if( primary && animation->walkmerge && element->secondary_animation &&
                element->secondary_animation->base && element->secondary_animation->frames &&
                element->secondary_animation->frame_count > 0 )
            {
                second = element->secondary_animation;
                frame2 = element->anim2_frame;
                if( frame2 < 0 || frame2 >= second->frame_count )
                    frame2 = 0;
                if( second->frames[frame2].length <= 0 )
                {
                    second = NULL;
                    frame2 = 0;
                }
            }
            if( td_scene_element_pose_matches(element, primary, frame, frame2, animation, second, reuse) )
                return;
            /* Remembered before the pose is applied: every path below leaves
             * the model at exactly this (track, frame) pair. */
            td_scene_element_pose_record(element, primary, frame, frame2, animation, second);
        }
        ToriDraw_ModelAnimateReset(model);

        /* Walkmerge blend: while a primary (action) seq with a walkmerge
         * mask plays and a secondary (walk) track is bound, the secondary
         * keeps driving the masked groups (reference maskAnimate). */
        if( primary && animation->walkmerge && element->secondary_animation &&
            element->secondary_animation->base && element->secondary_animation->frames &&
            element->secondary_animation->frame_count > 0 )
        {
            struct ToriDraw_Animation* second = element->secondary_animation;
            int frame2 = element->anim2_frame;
            if( frame2 < 0 || frame2 >= second->frame_count )
                frame2 = 0;
            if( second->frames[frame2].length > 0 )
            {
                ToriDraw_ModelAnimateFrameMasked(
                    model,
                    animation->base,
                    &animation->frames[frame],
                    &second->frames[frame2],
                    animation->walkmerge);
                return;
            }
        }

        ToriDraw_ModelAnimateFrame(model, animation->base, &animation->frames[frame]);

        /*
         * TORIRS_ANIM_STACK: how far this pose moved the model off its own bind
         * pose, measured absolutely.
         *
         * TORIRS_ANIM_BLOWUP below reports a >2x JUMP in the bounds radius,
         * which answers "what changed" but not "is this size legitimate" -- and
         * its per-element slot is `element_id & 255`, so the radius it compares
         * against can belong to a different element that happens to collide in
         * the low byte. Neither problem matters when the model is 6x its own
         * bind: that is not a jump relative to a neighbour, it is a pose that
         * cannot be right, and the bind pose to compare against is sitting in
         * original_vertices where nothing else can pollute it.
         *
         * A frame is applied to the reset bind pose (see the AnimateReset
         * above), so an oversized RESULT means either the transforms are wrong
         * for this model or the captured "bind" was itself a pose. Printing the
         * model pointer and vertex count separates those: the same element
         * reporting a growing extent for one model pointer is geometry
         * compounding, a bad frame is the same extent every time.
         */
        /*
         * No captured originals at all is the sharpest form of the same fault.
         * ToriDraw_ModelAnimateReset is gated on original_vertices_x, so a model
         * that never captured them silently RETURNS instead of restoring, and
         * the keyframe above composes with the previous frame's output forever.
         * The model does not animate, it accumulates.
         */
        /* All three of these run once per posed element per frame, so the
         * env probes are resolved once rather than per call. */
        static int anim_stack = -1;
        static int anim_blowup = -1;
        static int anim_debug = -1;
        if( anim_stack < 0 )
        {
            anim_stack = getenv("TORIRS_ANIM_STACK") != NULL;
            anim_blowup = getenv("TORIRS_ANIM_BLOWUP") != NULL;
            anim_debug = getenv("TORIRS_ANIM_DEBUG") != NULL;
        }

        const struct ToriDraw_ModelCold* bind = ToriDraw_ModelColdRead(model);
        if( anim_stack && !bind->original_vertices_x &&
            model->vertex_count > 0 )
            fprintf(
                stderr,
                "anim_stack: element=%d seq=%d frame=%d model=%p verts=%d -- NO "
                "captured bind pose, so AnimateReset is a no-op and every frame "
                "composes with the last; this model can only grow\n",
                element_id, element->anim_seq_id, frame, (void*)model,
                model->vertex_count);

        if( anim_stack && bind->original_vertices_x &&
            bind->original_vertices_y && bind->original_vertices_z &&
            model->vertex_count > 0 )
        {
            /* EVERY vertex, not a sample. The failure throws a HANDFUL of
             * vertices a long way -- that is what "stretched shards" is -- so a
             * strided scan reports a healthy span while the bounds cylinder,
             * which does see every vertex, reports six times more. Sampling
             * here hid the defect and made the model look innocent. */
            int const n = model->vertex_count;
            int bind_lo = bind->original_vertices_y[0];
            int bind_hi = bind_lo;
            int pose_lo = model->vertices_y[0];
            int pose_hi = pose_lo;
            int worst_v = 0, worst_d = 0;
            for( int i = 0; i < n; i++ )
            {
                int b = bind->original_vertices_y[i];
                int p = model->vertices_y[i];
                int d = p - b;
                if( d < 0 ) d = -d;
                if( b < bind_lo ) bind_lo = b;
                if( b > bind_hi ) bind_hi = b;
                if( p < pose_lo ) pose_lo = p;
                if( p > pose_hi ) pose_hi = p;
                if( d > worst_d ) { worst_d = d; worst_v = i; }
            }
            /* The bind pose is the AUTHORED size and the pose has already had
             * the model's post-resize applied (see post_resize), so the two
             * spans are in different scales -- a half-size npc would never trip
             * the ratio below and a double-size one would trip it on every
             * healthy frame. Compare the bind span the pose was actually built
             * from. */
            int bind_span = bind_hi - bind_lo;
            int const pose_span = pose_hi - pose_lo;
            if( bind->post_resize )
                bind_span = bind_span * bind->post_resize_height / 128;
            /* Her wake sequence legitimately reaches ~5x the bind span (she
             * rears up out of a coiled rest pose), which is why this is 8x and
             * not the 3x that looked generous on paper -- 3x reported every
             * healthy frame of every sequence. The broken pose is ~7.5x the
             * legitimate one, so 8x separates them cleanly. */
            if( bind_span > 0 && pose_span > bind_span * 8 )
                fprintf(
                    stderr,
                    "anim_stack: element=%d seq=%d frame=%d model=%p verts=%d -- "
                    "posed y-span %d vs bind span %d (bind %d..%d, posed %d..%d); "
                    "furthest vertex %d moved %d\n",
                    element_id, element->anim_seq_id, frame, (void*)model, n,
                    pose_span, bind_span, bind_lo, bind_hi, pose_lo, pose_hi,
                    worst_v, worst_d);
        }


        /*
         * TORIRS_ANIM_BLOWUP: name the sequence and frame whose transforms blow
         * a model's geometry out, and nothing else.
         *
         * This is the question left over once the magnitude cliffs are closed:
         * the model no longer vanishes, but a pose that reaches radius 43,425
         * is still wrong, and the only thing worth knowing is WHICH keyframe
         * did it. Edge-triggered on a large jump in the bounds radius, so a
         * whole session produces a handful of lines instead of one per pose --
         * TORIRS_ANIM_DEBUG's per-frame firehose is why this was never legible.
         */
        if( anim_blowup && model->has_bounds_cylinder )
        {
            /* Per ELEMENT. A single shared `last` compares one model's radius
             * against whatever was posed immediately before it, which fires on
             * every scene that draws two differently-sized models -- noise that
             * says nothing about any animation. */
            static int last_radius[256];
            static bool last_seen[256];
            int const key = element_id & 255;
            int const r = model->bounds_cylinder.radius;
            int const prev = last_seen[key] ? last_radius[key] : -1;

            if( prev >= 0 && (r > prev * 2 + 64 || prev > r * 2 + 64) )
                fprintf(
                    stderr,
                    "anim_blowup: element=%d seq=%d frame=%d radius %d -> %d "
                    "(min_y=%d max_y=%d bias=%d) -- this keyframe changed the "
                    "model's extent by more than 2x\n",
                    element_id, element->anim_seq_id, frame, prev, r,
                    model->bounds_cylinder.min_y, model->bounds_cylinder.max_y,
                    model->bounds_cylinder.min_z_depth_any_rotation);
            last_radius[key] = r;
            last_seen[key] = true;
        }

        /* TORIRS_ANIM_DEBUG: one line per (element, frame) with the resulting
         * bounds cylinder, to catch a keyframe whose decoded transforms blow
         * the model's geometry out to a radius the camera/culling can't
         * handle. See docs/rs2012_qbd_wakeup. */
        if( anim_debug && model->has_bounds_cylinder )
            fprintf(
                stderr,
                "anim: element=%d primary=%d seq=%d frame=%d verts=%d radius=%d min_y=%d "
                "max_y=%d\n",
                element_id,
                (int)primary,
                element->anim_seq_id,
                frame,
                model->vertex_count,
                model->bounds_cylinder.radius,
                model->bounds_cylinder.min_y,
                model->bounds_cylinder.max_y);
    }
}
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
#include "../../tools/perf/anim_chain_capture.u.c"
#endif

void
ToriDraw_SceneElementApplyAnimationResolved(
    struct ToriDraw_SceneElement* element, int element_id,
    bool primary, int frame, bool reuse)
{
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
    bool captured=anim_chain_before(element,element_id,primary,frame);
#endif
#if defined(TORIRS_POSE_VERIFY)
    static int verify_enabled=-1;
    static unsigned verified=0;
    if( verify_enabled<0 ) verify_enabled=getenv("TORIRS_POSE_VERIFY")!=NULL;
    struct ToriDraw_Model* reference=NULL;
    struct ToriDraw_SceneElement reference_element;
    if( verify_enabled && reuse && element->model.kind==TORIDRAWMK_MODEL && element->model.u.model.model )
    {
        reference=ToriDraw_ModelCopy(element->model.u.model.model);
        reference_element=*element;
        reference_element.model.u.model.model=reference;
    }
#endif
    td_scene_element_apply_animation(element,element_id,primary,frame,reuse);
#if defined(TORIRS_POSE_VERIFY)
    if( reference )
    {
        td_scene_element_apply_animation(&reference_element,element_id,primary,frame,false);
        const struct ToriDraw_Model* actual=element->model.u.model.model;
        size_t n=(size_t)actual->vertex_count*sizeof(vertexint_t);
        if( memcmp(actual->vertices_x,reference->vertices_x,n) ||
            memcmp(actual->vertices_y,reference->vertices_y,n) ||
            memcmp(actual->vertices_z,reference->vertices_z,n) ||
            (actual->face_alphas && memcmp(actual->face_alphas,reference->face_alphas,(size_t)actual->face_count)) ||
            actual->has_bounds_cylinder!=reference->has_bounds_cylinder ||
            memcmp(&actual->bounds_cylinder,&reference->bounds_cylinder,sizeof(actual->bounds_cylinder)) )
        {
            fprintf(stderr,"pose verification FAILED: element %d frame %d\n",element_id,frame);
            abort();
        }
        ToriDraw_ModelFree(reference);
        if( (++verified % 500u)==0 ) fprintf(stderr,"pose verification: %u real prepared poses matched reference\n",verified);
    }
#endif
#if defined(TORIRS_ANIM_CHAIN_CAPTURE)
    if( captured ) anim_chain_after(element);
#endif
}

void
ToriDraw_SceneElementApplyAnimation(struct ToriDraw_Scene* scene,
    int element_id, bool primary, int frame)
{
    assert(scene);
    assert(td_scene_element_valid(scene,element_id));
    ToriDraw_SceneElementApplyAnimationResolved(td_scene_element_ptr(scene,element_id),
        element_id,primary,frame,td_anim_skip_same_enabled()!=0);
}


void
ToriDraw_SceneElementSetPosition(
    struct ToriDraw_Scene* scene,
    int element_id,
    int x,
    int y,
    int z,
    int yaw)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    element->world_position.x = x;
    element->world_position.y = y;
    element->world_position.z = z;
    element->world_position.yaw = ToriDraw_NormalizeAngle(yaw);
    element->world_position.pitch = 0;
    element->world_position.roll = 0;
    element->stage_emitted = false;

    /* Zoned, every add of the batch goes with its zone at the END. */
    if( scene->batch_building && element->pending_batch_add && !scene->zone_commands )
    {
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_MODEL_ADD,
            scene->current_batch_id,
            element_id,
            0,
            0,
            &element->model,
            NULL,
            NULL);
        element->pending_batch_add = false;
    }
}

void
ToriDraw_SceneElementSetPositionPitchYaw(
    struct ToriDraw_Scene* scene,
    int element_id,
    int x,
    int y,
    int z,
    int pitch,
    int yaw)
{
    struct ToriDraw_SceneElement* element;

    assert(scene);
    assert(td_scene_element_valid(scene, element_id));

    element = td_scene_element_ptr(scene, element_id);
    assert(element);

    element->world_position.x = x;
    element->world_position.y = y;
    element->world_position.z = z;
    element->world_position.pitch = ToriDraw_NormalizeAngle(pitch);
    element->world_position.yaw = ToriDraw_NormalizeAngle(yaw);
    element->world_position.roll = 0;

    /* Zoned, every add of the batch goes with its zone at the END. */
    if( scene->batch_building && element->pending_batch_add && !scene->zone_commands )
    {
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_MODEL_ADD,
            scene->current_batch_id,
            element_id,
            0,
            0,
            &element->model,
            NULL,
            NULL);
        element->pending_batch_add = false;
    }
}

static void
td_scene_reemit_tracks(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element,
    int id);

void
ToriDraw_SceneBatchBegin(struct ToriDraw_Scene* scene)
{
    assert(scene);
    assert(!scene->batch_building);

    scene->batch_building = true;
    scene->current_batch_id = scene->next_batch_id++;
    scene->current_batch_element_count = 0;
    /* A retained renderer takes a BEGIN onto the replace path: this frame is
     * blanked already (ToriDraw_SceneWorldPending). */
    if( scene->batch_staging_supported )
        scene->world_replace_queued = true;

    /* Zoned: nothing opens; the END sends the batch's zones and presents
     * them. What is still drawn of the window before goes now. */
    if( scene->zone_commands )
    {
        td_zones_drop(scene, false);
        return;
    }
    td_scene_emit(
        scene, TORIDRAW_EVENT_BATCH_BEGIN, scene->current_batch_id, 0, 0, 0, NULL, NULL, NULL);
}

/* A zoned renderer's END: view 0's static elements waiting for their add, as
 * the zones of the live window, nearest its centre first; each animated loc's
 * tracks after every zone (its ANIM_LOAD hides the record it came with); then
 * the present. A waiting element of another pool (a deck built while view 0's
 * batch was open) is loaded the per-element way. */
static void
td_scene_batch_end_zones(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_ZonePlan* plan;
    plan = td_zone_plan_new(scene, &scene->zone_window_live, TORIDRAW_SCENE_POOL_STATIC, true);
    for( int k = 0; k < plan->zone_count; k++ )
        (void)td_zone_plan_send(scene, plan, k, false);
    for( int e = 0; e < plan->element_count; e++ )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, plan->elements[e]);
        if( element && !element->dynamic )
            td_scene_reemit_tracks(scene, element, plan->elements[e]);
    }
    for( int i = scene->elements.head; i != TORIDRAW_INTRUSIVE_NIL; i = scene->elements.nodes[i].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, i);
        if( !element || !element->pending_batch_add )
            continue;
        element->pending_batch_add = false;
        if( td_zone_element_sendable(element) )
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, 0, i, 0, 0, &element->model, NULL, NULL);
    }
    td_zones_present(scene, &scene->zone_window_live, false);
    td_zone_plan_free(plan);
}

struct ToriDraw_SceneBatchElementHandle
ToriDraw_SceneBatchAddElement(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_SceneBatchElementHandle invalid;
    struct ToriDraw_SceneBatchElementHandle handle;
    int element_id;

    TD_SCENE_BATCH_ELEMENT_HANDLE_INVALID(invalid, scene);

    assert(scene);
    assert(scene->batch_building);

    element_id = td_scene_allocate_element_id(scene, TORIDRAW_SCENE_POOL_STATIC);
    if( element_id < 0 )
        return invalid;

    scene->current_batch_element_count++;

    /* The placeholder no renderer bakes (a NONE model); zoned, the add goes
     * with its zone at the END. */
    if( !scene->zone_commands )
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_MODEL_ADD,
            scene->current_batch_id,
            element_id,
            0,
            0,
            NULL,
            NULL,
            NULL);

    handle.scene = scene;
    handle.batch_id = scene->current_batch_id;
    handle.id = element_id;
    return handle;
}

void
ToriDraw_SceneBatchEnd(struct ToriDraw_Scene* scene)
{
    int i;

    assert(scene);
    assert(scene->batch_building);

    if( scene->zone_commands )
    {
        td_scene_batch_end_zones(scene);
        scene->batch_building = false;
        scene->current_batch_element_count = 0;
        return;
    }
    for( i = scene->elements.head; i != TORIDRAW_INTRUSIVE_NIL; i = scene->elements.nodes[i].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, i);
        if( !element || !element->pending_batch_add )
            continue;
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_MODEL_ADD,
            scene->current_batch_id,
            i,
            0,
            0,
            &element->model,
            NULL,
            NULL);
        element->pending_batch_add = false;
    }

    td_scene_emit(
        scene, TORIDRAW_EVENT_BATCH_END, scene->current_batch_id, 0, 0, 0, NULL, NULL, NULL);

    scene->batch_building = false;
    scene->current_batch_element_count = 0;
}

void
ToriDraw_SceneBatchClear(
    struct ToriDraw_Scene* scene,
    int batch_id)
{
    assert(scene);
    td_scene_emit(scene, TORIDRAW_EVENT_BATCH_CLEAR, batch_id, 0, 0, 0, NULL, NULL, NULL);
}

void
ToriDraw_SceneBatchElementAddPose(
    struct ToriDraw_Scene* scene,
    int element_id,
    int anim_index,
    int pose_id,
    struct ToriDraw_ModelHandle baked)
{
    struct ToriDraw_Event* event;
    int old_event_count;

    assert(scene);
    assert(scene->batch_building);
    assert(baked.kind == TORIDRAWMK_MODEL);
    assert(td_scene_element_valid(scene, element_id));
    /* Nothing calls this (an animated loc's poses are announced by ANIM_LOAD
     * and baked on draw); a zoned renderer has no open batch to put a pose
     * in, so the call that first needs it must send it with its zone. */
    assert(!scene->zone_commands);

    old_event_count = scene->event_queue.count;
    td_scene_emit(
        scene,
        TORIDRAW_EVENT_BATCH_ANIM_ADD,
        scene->current_batch_id,
        element_id,
        pose_id,
        0,
        &baked,
        NULL,
        NULL);

    /* Back-patch anim_index onto the event we just pushed. */
    if( scene->event_queue.count > old_event_count )
    {
        event = &scene->event_queue.events[scene->event_queue.count - 1];
        event->anim_index = anim_index;
    }

    if( baked.u.model.model )
        td_scene_retain_pending_pose(scene, baked.u.model.model);
}

struct ToriDraw_EventQueue*
ToriDraw_SceneEvents(struct ToriDraw_Scene* scene)
{
    assert(scene);
    return &scene->event_queue;
}

void
ToriDraw_SceneSpritesReemitLoads(struct ToriDraw_Scene* scene)
{
    assert(scene);
    assert(scene->sprites_hmap);

    struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(scene->sprites_hmap);
    struct MapEntry_Sprite* entry = NULL;
    while( (entry = (struct MapEntry_Sprite*)ToriDraw_MapIterNext(iter)) )
    {
        if( entry->sprites && entry->count > 0 )
        {
            td_scene_emit_sprite(
                scene, TORIDRAW_EVENT_SPRITE_LOAD, entry->id, entry->sprites, entry->count);
        }
    }
    ToriDraw_MapIterFree(iter);
}

void
ToriDraw_SceneFontsReemitLoads(struct ToriDraw_Scene* scene)
{
    assert(scene);
    assert(scene->fonts_hmap);

    struct ToriDraw_MapIter* iter = ToriDraw_MapIterNew(scene->fonts_hmap);
    struct MapEntry_Font* entry = NULL;
    while( (entry = (struct MapEntry_Font*)ToriDraw_MapIterNext(iter)) )
    {
        if( entry->font )
            td_scene_emit_font(scene, TORIDRAW_EVENT_FONT_LOAD, entry->id, entry->font);
    }
    ToriDraw_MapIterFree(iter);
}

bool
ToriDraw_SceneBatchBuilding(struct ToriDraw_Scene const* scene)
{
    assert(scene);
    return scene->batch_building;
}

/* An element's tracks, after its model: the order SetModel then SetAnimation
 * emits them in for a loc built in place. */
static void
td_scene_reemit_tracks(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element,
    int id)
{
    for( int anim_index = 0; anim_index < 2; anim_index++ )
    {
        struct ToriDraw_Animation* animation =
            anim_index == 0 ? element->animation : element->secondary_animation;
        int const before = scene->event_queue.count;
        if( !animation )
            continue;
        td_scene_emit(
            scene, TORIDRAW_EVENT_ANIM_LOAD, 0, id, 0, 0, &element->model, animation, NULL);
        if( scene->event_queue.count > before )
            scene->event_queue.events[scene->event_queue.count - 1].anim_index = anim_index;
    }
}

void
ToriDraw_SceneSetRendererResources(
    struct ToriDraw_Scene* scene,
    bool on)
{
    assert(scene);
    scene->renderer_resources_off = !on;
}

void
ToriDraw_SceneReemitRendererLoads(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_TextureState* tex_state;

    assert(scene);
    /* A batch in progress has members whose BATCH_MODEL_ADD is still to come;
     * a MODEL_LOAD for them here would bake them twice. */
    assert(!scene->batch_building);

    tex_state = ToriDraw_SceneTexState(scene);
    if( tex_state )
    {
        struct ToriDraw_TextureMap* map = &tex_state->texture_map;
        for( int id = 0; id < map->count; id++ )
            if( map->textures[id] )
                td_scene_emit(
                    scene, TORIDRAW_EVENT_TEX_LOAD, 0, 0, 0, id, NULL, NULL, map->textures[id]);
    }

    /*
     * View 0's static pool goes out as the world build a rebuild emits --
     * BATCH_BEGIN, a BATCH_MODEL_ADD per element, BATCH_END -- exactly as
     * ToriDraw_SceneAdoptPool sends an adopted pool. Every other retained
     * model is a per-element MODEL_LOAD, as it was when it was made.
     *
     * The whole scene used to go out as MODEL_LOADs, "so the replay needs no
     * batch ids of its own". That put a renderer started by a switch on a
     * different path from one that was running when the scene was built: a
     * build is recorded, sized once and baked a slice at a time
     * (trspk_world_build.h); 26,000 MODEL_LOADs are baked whole on the frame
     * they arrive, into one retained buffer that doubles as it fills. On a
     * 2 GB tablet (2026-11-16) a switch asked for 198 MB in one block to
     * hold a 126 MB world, while still holding the 99 MB it was growing out
     * of, and the tab died there -- twice, on two different renderers.
     *
     * The batch gets an id of its own from ToriDraw_SceneBatchBegin; nothing
     * names the old one any more (the renderer that knew it is gone, and a
     * rebuild clears a renderer's build whatever its id).
     */
    ToriDraw_SceneBatchBegin(scene);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
        /* A deferred element's loads belong to its adoption, not to a
         * renderer that has only just started. */
        if( !element || element->dynamic || element->load_deferred ||
            element->pool != TORIDRAW_SCENE_POOL_STATIC ||
            !ToriDraw_ModelKindIsFull(element->model.kind) )
            continue;
        /* Zoned: sent with its zone, and its tracks after, by the END. */
        if( scene->zone_commands )
        {
            element->pending_batch_add = true;
            continue;
        }
        td_scene_emit(
            scene,
            TORIDRAW_EVENT_BATCH_MODEL_ADD,
            scene->current_batch_id,
            id,
            0,
            0,
            &element->model,
            NULL,
            NULL);
        td_scene_reemit_tracks(scene, element, id);
    }
    ToriDraw_SceneBatchEnd(scene);

    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
        if( !element || element->dynamic || element->load_deferred ||
            element->pool == TORIDRAW_SCENE_POOL_STATIC ||
            !ToriDraw_ModelKindIsFull(element->model.kind) )
            continue;
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, 0, id, 0, 0, &element->model, NULL, NULL);
        td_scene_reemit_tracks(scene, element, id);
    }
}

void
ToriDraw_SceneFrameEnd(struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < scene->pending_pose_count; i++ )
    {
        if( scene->pending_poses[i].model )
            ToriDraw_ModelFree(scene->pending_poses[i].model);
    }
    scene->pending_pose_count = 0;
    scene->event_queue.count = 0;
    scene->event_queue.spent++;
    /* A world load queues one event per element (~42,000 on a LostCity
     * region: 4 MB at 32-bit), and the queue used to keep that capacity for
     * the session while an ordinary frame queues a few dozen. Past
     * TORIDRAW_SCENE_EVENT_QUEUE_KEEP it goes back; the next load regrows it. */
    if( scene->event_queue.cap > TORIDRAW_SCENE_EVENT_QUEUE_KEEP )
    {
        TORIDRAW_FREE(scene->event_queue.events);
        scene->event_queue.events = NULL;
        scene->event_queue.cap = 0;
    }
}
