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
#include "toridraw_zone_check.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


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
 * TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE, so this only ever grows toward it --
 * unless `past_cap`: the static world's events, which are never dropped
 * (td_scene_emit). */
static void
td_event_queue_reserve(
    struct ToriDraw_EventQueue* queue,
    bool past_cap)
{
    struct ToriDraw_Event* grown;
    int next;

    assert(queue);
    assert(past_cap || queue->count < TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE);
    if( queue->count < queue->cap )
        return;

    /* 3/2, not 2x. Doubling carries up to 100% dead capacity at the moment it
     * grows, and this queue stops at its high-water for the rest of the
     * session -- the last doubling overshot to the 32768-entry cap and held
     * 2.75 MB against a count well under it. 3/2 bounds the slack at 50% and
     * is still amortised O(1). */
    next = queue->cap ? queue->cap + queue->cap / 2 : 256;
    if( next > TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE && queue->cap < TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        next = TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE;
    grown = TORIDRAW_REALLOC(queue->events, (size_t)next * sizeof(*queue->events));
    assert(grown);
    queue->events = grown;
    queue->cap = next;
}

/* The static world's events: a renderer that missed one would hold a zone
 * the scene never drops, or be told to drop or present one it never had (an
 * assert there, and in a release build a zone table out of step with the
 * scene for good). They are queued past the cap; what the cap protects
 * against -- a queue nothing drains -- they cannot be: a window is at most
 * TORIDRAW_ZONE_WINDOW_MAX_SIDE squared zones and its elements. */
static bool
td_scene_event_is_world(enum ToriDraw_EventKind kind)
{
    return kind == TORIDRAW_EVENT_ZONE_BEGIN || kind == TORIDRAW_EVENT_ZONE_MODEL_ADD ||
           kind == TORIDRAW_EVENT_ZONE_END || kind == TORIDRAW_EVENT_ZONE_DROP ||
           kind == TORIDRAW_EVENT_ZONE_KEEP || kind == TORIDRAW_EVENT_WORLD_PRESENT ||
           kind == TORIDRAW_EVENT_WORLD_CLEAR || kind == TORIDRAW_EVENT_SCENE_RESET;
}

static void
td_scene_emit(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int element_id,
    int pose_id,
    int texture_id,
    const struct ToriDraw_ModelHandle* model,
    struct ToriDraw_Animation* animation,
    struct ToriDraw_Texture* texture)
{
    struct ToriDraw_Event event;
    bool const world = td_scene_event_is_world(kind);

    assert(scene);
    if( !world && scene->event_queue.count >= TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
        return;
    /* Nothing running reads these (ToriDraw_SceneSetRendererResources). */
    if( scene->renderer_resources_off && kind != TORIDRAW_EVENT_SCENE_RESET )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = kind;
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

    td_event_queue_reserve(&scene->event_queue, world);
    scene->event_queue.events[scene->event_queue.count++] = event;
}

/* ---- THE STATIC WORLD, AS ZONES ----------------------------------------------
 *
 * A retained renderer (3rd/trspk/core/trspk_zone.h) is sent view 0's static
 * world as zones -- the only way it reaches one: the elements of a window
 * grouped by the 8 x 8-tile zone their position falls in, the zones nearest
 * the window's centre (the player's zone at the rebuild) first, then
 * WORLD_PRESENT. The CPU scene is not zoned: elements, pools and the swap are
 * as ever; only what is SENT is grouped. An element belongs to the zone of
 * its position (a model straddling a zone edge, to the zone of its placement
 * point), clamped into the window. A zone's members are in the order their
 * elements were made (the element list appends), which the builder makes the
 * same for the same content wherever the window is.
 *
 * REUSE, BY RULES (as RuneLite's GPU plugin keeps a zone across loadScene). A
 * zone of the window to come is KEPT -- not sent; the renderer re-binds the
 * zone it holds at that coordinate to the new scene's elements, in order
 * (ZONE_KEEP) -- when:
 *   - the renderer holds the drawn window's zone at that world coordinate,
 *     every add of it delivered (not lost_add);
 *   - nothing made it DIRTY since it was sent (ToriDraw_SceneZoneMarkDirty:
 *     a varp re-resolved one of its multilocs, which a build of the same
 *     inputs now resolves otherwise; a record left with no element at a keep
 *     or a stage's adoption);
 *   - the REUSE RULE allows it: the builder's rule on the two windows' build
 *     facts (ToriDraw_SceneSetZoneReuseRule / _SetZoneFacts; the world
 *     builder's, world_zone_facts.u.c: the scene edge, large and
 *     edge-reaching locs, missing assets, build options, instance
 *     templates). No facts for either window: nothing is kept;
 *   - its members now are what the held zone's adds were, one for one by
 *     face count (the sanity check: if the rules are right it holds; a
 *     mismatch is sent after all, counted in zone_keep_fallbacks, and aborts
 *     under the cross-check).
 * Nothing is hashed or compared of the content itself, except under
 * TORIRS_ZONE_REUSE_CHECK=1 (toridraw_zone_check.c), which proves the rules
 * by comparing every keep against what would have been sent.
 *
 * What the renderer holds is what this scene sent it (zones_sent): the drawn
 * window's zones, which retire when view 0's static pool is cleared (their
 * elements are gone; WORLD_CLEAR tells the renderer so) and are kept by the
 * next window or dropped after its present; and a stage's, sent for the window
 * to come. Two zones of one coordinate can be live until a present: each zone
 * sent carries a serial TAG that names it (never 0; nothing about what it
 * holds).
 *
 * A stage decides a zone's keep when its step reaches it and sends nothing for
 * it; the adoption sends the keeps, after the clear retired the drawn window,
 * ahead of the elements' tracks and the present. A build in place decides and
 * keeps at its End. Nothing is planned while no renderer reads the scene's
 * events (Soft3D: td_scene_zones_on). */

/* A retained renderer reads the scene's events: zones are planned and sent. */
static bool
td_scene_zones_on(const struct ToriDraw_Scene* scene)
{
    return !scene->renderer_resources_off;
}

struct ToriDraw_ZonePlan
{
    /* The window, in zones. */
    int base_x;
    int base_z;
    int size;
    /* The pool its elements were picked from. */
    int pool;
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
    /* By element (as `elements`): its model's face count when its zone was
     * planned for sending or keeping, -1 when it was not one of the zone's
     * records then (removed or changed since the plan, or not reached yet). */
    int* faces;
    /* By zone in sending order: the tag it was sent under (0: not sent), and
     * whether it is a zone the renderer holds, kept. */
    uint32_t* tags;
    uint8_t* kept;
    /* The window's build facts (the reuse rule's), taken from what its
     * builder published; unset: none, nothing is kept. */
    struct ToriDraw_ZoneFacts facts;
};

static void
td_zone_facts_release(struct ToriDraw_ZoneFacts* facts)
{
    TORIDRAW_FREE(facts->bytes);
    memset(facts, 0, sizeof(*facts));
}

static void
td_zone_plan_free(struct ToriDraw_ZonePlan* plan)
{
    if( !plan )
        return;
    TORIDRAW_FREE(plan->elements);
    TORIDRAW_FREE(plan->first);
    TORIDRAW_FREE(plan->order);
    TORIDRAW_FREE(plan->faces);
    TORIDRAW_FREE(plan->tags);
    TORIDRAW_FREE(plan->kept);
    td_zone_facts_release(&plan->facts);
    TORIDRAW_FREE(plan);
}

/* What a zone sent keeps of itself: its adds' face counts, and the
 * cross-check's copies. */
static void
td_zone_sent_release(struct ToriDraw_ZoneSent* sent)
{
    TORIDRAW_FREE(sent->faces);
    sent->faces = NULL;
    if( sent->check )
    {
        for( int i = 0; i < sent->records; i++ )
            ToriDraw_ZoneCheckRecordFree(&sent->check[i]);
        TORIDRAW_FREE(sent->check);
        sent->check = NULL;
    }
    sent->records = 0;
}

/* Every zone sent forgotten (a renderer replaced, a scene reset). */
static void
td_zones_sent_forget(struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < scene->zones_sent_count; i++ )
        td_zone_sent_release(&scene->zones_sent[i]);
    scene->zones_sent_count = 0;
}

/* The facts a window planned now is built with: those its builder published
 * for `pool` for this very window (taken); or, for view 0's static pool with
 * none published, the drawn window's when this is the same window (the drawn
 * scene sent again: a renderer's replay). */
static void
td_zone_facts_take(
    struct ToriDraw_Scene* scene,
    int pool,
    const struct ToriDraw_ZoneWindow* window,
    struct ToriDraw_ZoneFacts* out)
{
    memset(out, 0, sizeof(*out));
    for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING; i++ )
    {
        struct ToriDraw_ZoneFacts* facts = &scene->zone_facts_pending[i];
        if( !facts->set || facts->pool != pool )
            continue;
        if( facts->base_tile_x == window->base_tile_x && facts->base_tile_z == window->base_tile_z &&
            facts->size_tiles == window->size_tiles )
        {
            *out = *facts;
            memset(facts, 0, sizeof(*facts));
        }
        else
            /* Published for another window of the pool: stale. */
            td_zone_facts_release(facts);
        return;
    }
    if( pool == TORIDRAW_SCENE_POOL_STATIC && scene->zone_facts_drawn.set &&
        scene->zone_facts_drawn.base_tile_x == window->base_tile_x &&
        scene->zone_facts_drawn.base_tile_z == window->base_tile_z &&
        scene->zone_facts_drawn.size_tiles == window->size_tiles )
    {
        *out = scene->zone_facts_drawn;
        out->bytes = TORIDRAW_MALLOC(out->size);
        assert(out->bytes);
        memcpy(out->bytes, scene->zone_facts_drawn.bytes, out->size);
    }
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
 * that pool; `pending`: those waiting for their zone add, else those whose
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
    plan->pool = pick_pool;
    zones = plan->size * plan->size;
    counts = (int*)TORIDRAW_MALLOC((size_t)(zones + 1) * sizeof(*counts));
    dist = (int*)TORIDRAW_MALLOC((size_t)zones * sizeof(*dist));
    plan->first = (int*)TORIDRAW_MALLOC((size_t)(zones + 1) * sizeof(*plan->first));
    plan->order = (int*)TORIDRAW_MALLOC((size_t)zones * sizeof(*plan->order));
    plan->tags = (uint32_t*)TORIDRAW_MALLOC((size_t)zones * sizeof(*plan->tags));
    plan->kept = (uint8_t*)TORIDRAW_MALLOC((size_t)zones * sizeof(*plan->kept));
    assert(counts);
    assert(dist);
    assert(plan->first);
    assert(plan->order);
    assert(plan->tags);
    assert(plan->kept);
    memset(counts, 0, (size_t)(zones + 1) * sizeof(*counts));
    memset(plan->tags, 0, (size_t)zones * sizeof(*plan->tags));
    memset(plan->kept, 0, (size_t)zones * sizeof(*plan->kept));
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
            if( pending ? !element->pending_zone_add : !element->load_deferred || element->stage_emitted )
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
    /* Elements grouped by zone in sending order, each zone's in the order
     * they were made (the list's: a stable bucketing of it). */
    {
        int* fill = counts;
        int total = 0;
        int* sorted;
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
    }
    plan->faces = (int*)TORIDRAW_MALLOC((size_t)(plan->element_count > 0 ? plan->element_count : 1) *
                                        sizeof(*plan->faces));
    assert(plan->faces);
    for( int e = 0; e < plan->element_count; e++ )
        plan->faces[e] = -1;
    plan->zone_count = zones;
    TORIDRAW_FREE(counts);
    TORIDRAW_FREE(dist);
    return plan;
}

/* Who is one of a zone's records: a stage's member not sent yet, one whose
 * zone a stage step decided to keep, or a build in place's waiting for its
 * add. */
enum TD_ZoneMember
{
    TD_ZONE_MEMBER_STAGED,
    TD_ZONE_MEMBER_KEPT,
    TD_ZONE_MEMBER_IN_PLACE,
};

/* Element `id` of `plan`, if it is one of its zone's records now: live, a
 * full static model of the plan's pool, and `member`. NULL: removed, or
 * changed out of the plan since it was made (the adoption, or the End, sends
 * it the per-element way). */
static struct ToriDraw_SceneElement*
td_zone_plan_member(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_ZonePlan* plan,
    int id,
    enum TD_ZoneMember member)
{
    struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
    if( !element || element->pool != (uint8_t)plan->pool || !td_zone_element_sendable(element) )
        return NULL;
    if( member == TD_ZONE_MEMBER_STAGED )
        return element->load_deferred && !element->stage_emitted ? element : NULL;
    if( member == TD_ZONE_MEMBER_KEPT )
        return element->load_deferred && element->stage_emitted ? element : NULL;
    return element->pending_zone_add ? element : NULL;
}

/* Zone k of `plan`'s records now: its `member`s in sending order, each one's
 * face count noted (`faces`; -1 for an element that is not one). Returns the
 * records. */
static int
td_zone_plan_members(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    enum TD_ZoneMember member)
{
    int records = 0;
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement* element = td_zone_plan_member(scene, plan, plan->elements[e], member);
        plan->faces[e] = -1;
        if( !element )
            continue;
        plan->faces[e] = ToriDraw_ModelRead(element->model)->face_count;
        records++;
    }
    return records;
}

/* Zone-local: the element's place from zone k of `plan`'s origin, what the
 * add's translation makes of it (render/torirs_frame.c). */
static struct ToriDraw_Position
td_zone_plan_local(
    const struct ToriDraw_ZonePlan* plan,
    int k,
    const struct ToriDraw_SceneElement* element)
{
    int const index = plan->order[k];
    struct ToriDraw_Position local = element->world_position;
    local.x -= (index % plan->size) * TORIDRAW_ZONE_UNITS;
    local.z -= (index / plan->size) * TORIDRAW_ZONE_UNITS;
    return local;
}

static void
td_scene_emit_zone(
    struct ToriDraw_Scene* scene,
    enum ToriDraw_EventKind kind,
    int x,
    int z,
    uint32_t tag,
    int size)
{
    int const before = scene->event_queue.count;
    struct ToriDraw_Event* event;
    /* Zones are planned only while a renderer reads them (td_scene_zones_on). */
    assert(td_scene_zones_on(scene));
    td_scene_emit(scene, kind, -1, 0, 0, NULL, NULL, NULL);
    /* A world event is never dropped (td_scene_event_is_world). */
    assert(scene->event_queue.count == before + 1);
    (void)before;
    event = &scene->event_queue.events[scene->event_queue.count - 1];
    event->zone.x = x;
    event->zone.z = z;
    event->zone.tag = tag;
    event->zone.size = size;
}

static struct ToriDraw_ZoneSent*
td_zones_sent_add(
    struct ToriDraw_Scene* scene,
    int x,
    int z,
    uint32_t tag,
    bool staged)
{
    struct ToriDraw_ZoneSent* sent;
    if( scene->zones_sent_count == scene->zones_sent_cap )
    {
        int const cap = scene->zones_sent_cap ? scene->zones_sent_cap * 2 : 256;
        struct ToriDraw_ZoneSent* grown =
            (struct ToriDraw_ZoneSent*)TORIDRAW_REALLOC(scene->zones_sent, (size_t)cap * sizeof(*grown));
        assert(grown);
        scene->zones_sent = grown;
        scene->zones_sent_cap = cap;
    }
    sent = &scene->zones_sent[scene->zones_sent_count++];
    memset(sent, 0, sizeof(*sent));
    sent->x = x;
    sent->z = z;
    sent->tag = tag;
    sent->staged = staged;
    return sent;
}

/* The zone sent at (x, z) under `tag`, -1 none (dropped). */
static int
td_zones_sent_find(
    const struct ToriDraw_Scene* scene,
    int x,
    int z,
    uint32_t tag)
{
    for( int i = 0; i < scene->zones_sent_count; i++ )
        if( scene->zones_sent[i].x == x && scene->zones_sent[i].z == z && scene->zones_sent[i].tag == tag )
            return i;
    return -1;
}

/* The drawn window's zone at (x, z) -- drawn still (a stage deciding), or
 * retiring since its elements were cleared -- that a window to come may
 * keep. -1: none. */
static int
td_zones_sent_held(
    const struct ToriDraw_Scene* scene,
    int x,
    int z)
{
    for( int i = 0; i < scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent const* sent = &scene->zones_sent[i];
        if( sent->x == x && sent->z == z && !sent->staged && sent->presented )
            return i;
    }
    return -1;
}

/* The next zone's tag: a serial, never 0. */
static uint32_t
td_zone_tag_next(struct ToriDraw_Scene* scene)
{
    if( scene->zone_tag_next == 0u )
        scene->zone_tag_next = 1u;
    return scene->zone_tag_next++;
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
        struct ToriDraw_ZoneSent sent = scene->zones_sent[i];
        if( sent.staged != staged )
        {
            scene->zones_sent[kept++] = sent;
            continue;
        }
        td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.tag, 0);
        td_zone_sent_release(&sent);
    }
    scene->zones_sent_count = kept;
}

/* ZONE_DROP for the drawn zones that are not retiring: their elements are
 * live, so no window keeps them (a build in place with no clear before it). */
static void
td_zones_drop_bound(struct ToriDraw_Scene* scene)
{
    int kept = 0;
    for( int i = 0; i < scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent sent = scene->zones_sent[i];
        if( sent.staged || sent.retiring )
        {
            scene->zones_sent[kept++] = sent;
            continue;
        }
        td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.tag, 0);
        td_zone_sent_release(&sent);
    }
    scene->zones_sent_count = kept;
}

/* View 0's static pool was cleared: the drawn window's zones retire (the
 * renderer unbinds their records at the WORLD_CLEAR that follows), kept by
 * the next window that has them or dropped after its present. */
static void
td_zones_retire(struct ToriDraw_Scene* scene)
{
    int kept = 0;
    for( int i = 0; i < scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent sent = scene->zones_sent[i];
        if( !sent.staged && !sent.presented )
        {
            /* A build in place's not presented: nothing will. */
            td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.tag, 0);
            td_zone_sent_release(&sent);
            continue;
        }
        if( !sent.staged )
            sent.retiring = true;
        scene->zones_sent[kept++] = sent;
    }
    scene->zones_sent_count = kept;
}

/* The cross-check (TORIRS_ZONE_REUSE_CHECK=1) of a keep the rules allowed:
 * zone k of `plan`'s members now, one for one, bake what the held zone's adds
 * did; any difference aborts, naming the zone, the record and the field. */
static void
td_zone_check_keep(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    const struct ToriDraw_ZoneSent* held)
{
    int i = 0;
    char what[160];
    assert(held->check || held->records == 0);
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement* element;
        struct ToriDraw_Position local;
        if( plan->faces[e] < 0 )
            continue;
        element = td_scene_element_ptr(scene, plan->elements[e]);
        assert(element);
        assert(i < held->records);
        /* An animated element's record is hidden as soon as the window is
         * taken (its tracks' ANIM_LOAD follows the keep): never drawn from
         * the zone, so what it holds is not compared. */
        if( element->animation || element->secondary_animation )
        {
            scene->zone_checked_animated++;
            i++;
            continue;
        }
        local = td_zone_plan_local(plan, k, element);
        if( !ToriDraw_ZoneCheckRecordSame(&held->check[i], element->model, &local, what, sizeof(what)) )
        {
            fprintf(stderr,
                "zone reuse check: zone %d,%d kept by the rules differs from what would be sent: record %d of %d "
                "(kept element %d, now element %d): %s\n",
                held->x, held->z, i, held->records, held->check[i].element_id, plan->elements[e], what);
            fflush(stderr);
            abort();
        }
        i++;
    }
    scene->zone_checked_keeps++;
    scene->zone_checked_records += i;
}

/*
 * Zone k of `plan` (its `records` members' face counts just noted): the
 * drawn zone the window to come may keep in its place, by the rules (the
 * comment above). -1: send it.
 */
static int
td_zone_reusable(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    int records)
{
    int const index = plan->order[k];
    int const x = plan->base_x + index % plan->size;
    int const z = plan->base_z + index / plan->size;
    struct ToriDraw_ZoneSent const* sent;
    int held;
    int i = 0;
    if( scene->zone_reuse_off )
        return -1;
    held = td_zones_sent_held(scene, x, z);
    if( held < 0 )
        return -1;
    sent = &scene->zones_sent[held];
    if( sent->lost_add || sent->dirty )
    {
        scene->zone_dirty_refused++;
        return -1;
    }
    if( !scene->zone_reuse_rule || !plan->facts.set || !scene->zone_facts_drawn.set ||
        !scene->zone_reuse_rule(scene->zone_facts_drawn.bytes, plan->facts.bytes, x, z) )
    {
        scene->zone_rule_refused++;
        return -1;
    }
    /* The sanity check: the members are the held zone's records, one for
     * one. The rules hold the content equal; this holds them honest. */
    if( records == sent->records )
    {
        for( int e = plan->first[k]; e < plan->first[k + 1] && i <= records; e++ )
        {
            if( plan->faces[e] < 0 )
                continue;
            if( plan->faces[e] != sent->faces[i] )
                break;
            i++;
        }
    }
    if( records != sent->records || i != records )
    {
        if( scene->zone_reuse_check )
        {
            fprintf(stderr,
                "zone reuse check: zone %d,%d kept by the rules has %d members where the drawn one had %d records "
                "(first mismatch at record %d)\n",
                x, z, records, sent->records, i);
            fflush(stderr);
            abort();
        }
        scene->zone_keep_fallbacks++;
        return -1;
    }
    if( scene->zone_reuse_check )
        td_zone_check_keep(scene, plan, k, sent);
    return held;
}

/*
 * ZONE_KEEP of zone k of `plan`: the renderer's zone `sent` (in zones_sent)
 * is the window to come's -- the stage's (`staged`) or a build in place's --
 * its records the zone's members as planned, each one the element it is now,
 * or -1: removed or changed since (a stage's member: zones are immutable, the
 * adoption loads it the per-element way and the record is drawn no more; the
 * zone is dirty from here).
 */
static void
td_zone_emit_keep(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    int sent,
    bool staged)
{
    int const index = plan->order[k];
    int const first = scene->zone_keep_count;
    int count = 0;
    bool gone = false;
    struct ToriDraw_Event* event;
    assert(sent >= 0);
    assert(sent < scene->zones_sent_count);
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        int const id = plan->elements[e];
        struct ToriDraw_SceneElement* element;
        struct ToriDraw_ZoneKeepEntry* entry;
        if( plan->faces[e] < 0 )
            continue;
        element = td_zone_plan_member(scene, plan, id, staged ? TD_ZONE_MEMBER_KEPT : TD_ZONE_MEMBER_IN_PLACE);
        if( scene->zone_keep_count == scene->zone_keep_cap )
        {
            int const cap = scene->zone_keep_cap ? scene->zone_keep_cap * 2 : 1024;
            struct ToriDraw_ZoneKeepEntry* grown = (struct ToriDraw_ZoneKeepEntry*)TORIDRAW_REALLOC(
                scene->zone_keep_entries, (size_t)cap * sizeof(*grown));
            assert(grown);
            scene->zone_keep_entries = grown;
            scene->zone_keep_cap = cap;
        }
        entry = &scene->zone_keep_entries[scene->zone_keep_count++];
        memset(entry, 0, sizeof(*entry));
        entry->face_count = plan->faces[e];
        entry->element_id = element ? id : -1;
        if( element )
            entry->model = element->model;
        else
            gone = true;
        count++;
    }
    plan->tags[k] = scene->zones_sent[sent].tag;
    td_scene_emit_zone(scene,
        TORIDRAW_EVENT_ZONE_KEEP,
        plan->base_x + index % plan->size,
        plan->base_z + index / plan->size,
        scene->zones_sent[sent].tag,
        0);
    event = &scene->event_queue.events[scene->event_queue.count - 1];
    event->zone.keep_first = first;
    event->zone.keep_count = count;
    scene->zones_sent[sent].retiring = false;
    scene->zones_sent[sent].staged = staged;
    /* A record that names no element is drawn no more: the zone holds
     * something no window built from these inputs sends. */
    if( gone )
        scene->zones_sent[sent].dirty = true;
}

/* Zone k of `plan` sent: BEGIN, its `member`s' adds (those `faces` says,
 * noted just before), END, under a new tag. The elements are marked sent (a
 * stage's: stage_emitted, else their zone add no longer pending). */
static void
td_zone_plan_emit(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    enum TD_ZoneMember member,
    int records)
{
    int const index = plan->order[k];
    int const dx = index % plan->size;
    int const dz = index / plan->size;
    int const x = plan->base_x + dx;
    int const z = plan->base_z + dz;
    bool const staged = member != TD_ZONE_MEMBER_IN_PLACE;
    uint32_t const tag = td_zone_tag_next(scene);
    struct ToriDraw_ZoneSent* sent;
    int r = 0;
    plan->tags[k] = tag;
    plan->kept[k] = 0;
    td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_BEGIN, x, z, tag, 0);
    sent = td_zones_sent_add(scene, x, z, tag, staged);
    sent->records = records;
    sent->faces = (int*)TORIDRAW_MALLOC((size_t)(records > 0 ? records : 1) * sizeof(*sent->faces));
    assert(sent->faces);
    if( scene->zone_reuse_check )
    {
        sent->check = (struct ToriDraw_ZoneCheckRecord*)TORIDRAW_MALLOC(
            (size_t)(records > 0 ? records : 1) * sizeof(*sent->check));
        assert(sent->check);
    }
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        int const id = plan->elements[e];
        struct ToriDraw_SceneElement* element;
        struct ToriDraw_Event* event;
        int before;
        if( plan->faces[e] < 0 )
            continue;
        element = td_scene_element_ptr(scene, id);
        /* A member as noted: noted on this very call's caller. */
        assert(element);
        assert(r < records);
        sent->faces[r] = plan->faces[e];
        if( sent->check )
        {
            struct ToriDraw_Position const local = td_zone_plan_local(plan, k, element);
            ToriDraw_ZoneCheckRecordTake(&sent->check[r], id, element->model, &local);
        }
        r++;
        before = scene->event_queue.count;
        td_scene_emit(scene, TORIDRAW_EVENT_ZONE_MODEL_ADD, id, 0, 0, &element->model, NULL, NULL);
        assert(scene->event_queue.count == before + 1);
        (void)before;
        event = &scene->event_queue.events[scene->event_queue.count - 1];
        event->zone.x = x;
        event->zone.z = z;
        event->zone.tag = tag;
        event->zone.origin_x = dx * TORIDRAW_ZONE_UNITS;
        event->zone.origin_z = dz * TORIDRAW_ZONE_UNITS;
        if( staged )
        {
            element->stage_emitted = true;
            element->zone_record_sent = true;
        }
        else
            element->pending_zone_add = false;
    }
    assert(r == records);
    td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_END, x, z, tag, 0);
}

/* Zone k of `plan` (its place in the sending order): kept when the rules
 * allow -- a build in place's ZONE_KEEP at once; a stage's at its adoption
 * (td_zone_plan_keep_all): its members are marked sent and nothing goes now
 * -- else sent, BEGIN, its adds, END. Returns its records (a step's spend). */
static int
td_zone_plan_send(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    int k,
    bool staged)
{
    enum TD_ZoneMember const member = staged ? TD_ZONE_MEMBER_STAGED : TD_ZONE_MEMBER_IN_PLACE;
    int const records = td_zone_plan_members(scene, plan, k, member);
    int const sent = td_zone_reusable(scene, plan, k, records);
    if( sent < 0 )
    {
        td_zone_plan_emit(scene, plan, k, member, records);
        return records;
    }
    plan->kept[k] = 1;
    if( !staged )
        td_zone_emit_keep(scene, plan, k, sent, false);
    for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
    {
        struct ToriDraw_SceneElement* element;
        if( plan->faces[e] < 0 )
            continue;
        element = td_scene_element_ptr(scene, plan->elements[e]);
        assert(element);
        if( staged )
            element->stage_emitted = true;
        else
            element->pending_zone_add = false;
    }
    return records;
}

/* The adoption of a stage: the keeps its steps decided, now that the clear
 * retired the drawn window. A zone whose drawn one went meanwhile (a build in
 * place between the step and the adoption kept or dropped it), or was made
 * dirty since, is sent after all, over its members unchanged since. A zone
 * the steps sent whose member changed after it went (sent the per-element
 * way by the adoption, its record hidden) is dirty from here. */
static void
td_zone_plan_keep_all(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan)
{
    for( int k = 0; k < plan->zone_count; k++ )
    {
        int const index = plan->order[k];
        int const x = plan->base_x + index % plan->size;
        int const z = plan->base_z + index / plan->size;
        int sent;
        if( !plan->kept[k] )
        {
            int at;
            if( plan->tags[k] == 0u )
                continue;
            at = td_zones_sent_find(scene, x, z, plan->tags[k]);
            if( at < 0 )
                continue;
            for( int e = plan->first[k]; e < plan->first[k + 1]; e++ )
                if( plan->faces[e] >= 0 && !td_zone_plan_member(scene, plan, plan->elements[e], TD_ZONE_MEMBER_KEPT) )
                    scene->zones_sent[at].dirty = true;
            continue;
        }
        sent = td_zones_sent_held(scene, x, z);
        if( sent >= 0 && scene->zones_sent[sent].retiring && !scene->zones_sent[sent].dirty &&
            !scene->zones_sent[sent].lost_add )
            td_zone_emit_keep(scene, plan, k, sent, true);
        else
        {
            td_zone_plan_emit(scene, plan, k, TD_ZONE_MEMBER_KEPT, td_zone_plan_members(scene, plan, k, TD_ZONE_MEMBER_KEPT));
            scene->zone_keep_fallbacks++;
        }
    }
}

/* WORLD_PRESENT of `window`: the zones sent or kept for it -- the staged
 * pool's (`staged`), or a build in place's -- are the drawn window's from
 * here, and `plan`'s facts the drawn window's facts; then the retiring zones
 * no window kept are dropped. */
static void
td_zones_present(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_ZonePlan* plan,
    const struct ToriDraw_ZoneWindow* window,
    bool staged)
{
    int const size = (window->size_tiles + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    int kept = 0;
    scene->zone_keep_fallbacks_presented = scene->zone_keep_fallbacks;
    scene->zone_keep_fallbacks = 0;
    scene->zone_rule_refused_presented = scene->zone_rule_refused;
    scene->zone_rule_refused = 0;
    scene->zone_dirty_refused_presented = scene->zone_dirty_refused;
    scene->zone_dirty_refused = 0;
    if( scene->zone_reuse_check )
    {
        fprintf(stderr,
            "zone reuse check: window %d,%d: %d keeps compared (%d records, %d of them animated and not "
            "compared), all the same as would be sent; %d refused by the rule, %d dirty, %d fallbacks\n",
            window->base_tile_x / TORIDRAW_ZONE_TILES, window->base_tile_z / TORIDRAW_ZONE_TILES,
            scene->zone_checked_keeps, scene->zone_checked_records, scene->zone_checked_animated,
            scene->zone_rule_refused_presented, scene->zone_dirty_refused_presented,
            scene->zone_keep_fallbacks_presented);
        scene->zone_checked_keeps = 0;
        scene->zone_checked_records = 0;
        scene->zone_checked_animated = 0;
    }
    td_zone_facts_release(&scene->zone_facts_drawn);
    if( plan )
    {
        scene->zone_facts_drawn = plan->facts;
        memset(&plan->facts, 0, sizeof(plan->facts));
    }
    td_scene_emit_zone(scene,
        TORIDRAW_EVENT_WORLD_PRESENT,
        window->base_tile_x / TORIDRAW_ZONE_TILES,
        window->base_tile_z / TORIDRAW_ZONE_TILES,
        0u,
        size);
    for( int i = 0; i < scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent sent = scene->zones_sent[i];
        if( sent.retiring )
        {
            td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_DROP, sent.x, sent.z, sent.tag, 0);
            td_zone_sent_release(&sent);
            continue;
        }
        if( sent.staged == staged )
        {
            sent.presented = true;
            sent.staged = false;
        }
        scene->zones_sent[kept++] = sent;
    }
    scene->zones_sent_count = kept;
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
    td_event_queue_reserve(&scene->event_queue, false);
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
    td_event_queue_reserve(&scene->event_queue, false);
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
    td_event_queue_reserve(&scene->event_queue, false);
    scene->event_queue.events[scene->event_queue.count++] = event;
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
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_UNLOAD,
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

    td_zones_sent_forget(scene);
    TORIDRAW_FREE(scene->zones_sent);
    scene->zones_sent = NULL;
    scene->zones_sent_cap = 0;
    td_zone_plan_free(scene->stage_zone_plan);
    scene->stage_zone_plan = NULL;
    for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING; i++ )
        td_zone_facts_release(&scene->zone_facts_pending[i]);
    td_zone_facts_release(&scene->zone_facts_drawn);
    TORIDRAW_FREE(scene->zone_keep_entries);
    scene->zone_keep_entries = NULL;
    scene->zone_keep_count = 0;
    scene->zone_keep_cap = 0;

    td_scene_free_all_elements(scene);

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
        td_scene_emit(scene, TORIDRAW_EVENT_TEX_UNLOAD, 0, 0, id, NULL, NULL, NULL);
        ToriDraw_TextureFree(old);
        map->textures[id] = NULL;
    }

    if( texture )
    {
        map->textures[id] = texture;
        td_scene_emit(scene, TORIDRAW_EVENT_TEX_LOAD, 0, 0, id, NULL, NULL, texture);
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
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_UNLOAD,
                i,
                0,
                0,
                ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
                NULL,
                NULL);
        }
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD,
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

    scene->world_building = false;
    scene->anim_list_dirty = true;
    /* The reset takes a stage with it (the renderer drops every zone,
     * pending or drawn, at the WORLD_CLEAR it becomes). */
    scene->stage_id_plus1 = 0;
    scene->staged_pool = -1;
    td_zones_sent_forget(scene);
    td_zone_plan_free(scene->stage_zone_plan);
    scene->stage_zone_plan = NULL;
    /* Nothing of the scene the facts described is left. */
    for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING; i++ )
        td_zone_facts_release(&scene->zone_facts_pending[i]);
    td_zone_facts_release(&scene->zone_facts_drawn);

    td_scene_emit(scene, TORIDRAW_EVENT_SCENE_RESET, 0, 0, 0, NULL, NULL, NULL);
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
    bool clear_world;

    assert(scene);
    assert(pool >= 0);
    assert(pool < 256);
    /* Only view 0's static geometry is the renderer's zones, so only its
     * clear may drop the static world wholesale (ZONE_DROPs and a
     * WORLD_CLEAR); every other pool (a boat deck's static half, any view's
     * entities) is unloaded element by element, so the mainland is left
     * alone. */
    clear_world = pool == TORIDRAW_SCENE_POOL_STATIC;

    for( i = scene->elements.head; i != TORIDRAW_INTRUSIVE_NIL; i = next )
    {
        struct ToriDraw_SceneElement* element;

        next = scene->elements.nodes[i].next;
        element = td_scene_element_ptr(scene, i);
        if( !element || element->pool != (uint8_t)pool )
            continue;

        /* An element whose loads were withheld was never seen by a renderer,
         * so there is nothing for it to unload. */
        if( !clear_world && !element->load_deferred && element->anim_seq_id != -1 )
        {
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_UNLOAD,
                i,
                0,
                0,
                ToriDraw_ModelKindIsFull(element->model.kind) ? &element->model : NULL,
                NULL,
                NULL);
        }
        if( !clear_world && !element->load_deferred )
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD,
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

    /* Facts published for what the pool held are stale: the next build of
     * it publishes its own. */
    for( int f = 0; f < TORIDRAW_ZONE_FACTS_PENDING; f++ )
        if( scene->zone_facts_pending[f].set && scene->zone_facts_pending[f].pool == pool )
            td_zone_facts_release(&scene->zone_facts_pending[f]);

    /* The staged pool's clear before its adoption (a cancelled rebuild): the
     * stage goes with it, and the zones sent for it are dropped. */
    if( scene->stage_id_plus1 != 0 && pool == scene->staged_pool )
    {
        td_zones_drop(scene, true);
        td_zone_plan_free(scene->stage_zone_plan);
        scene->stage_zone_plan = NULL;
        scene->stage_id_plus1 = 0;
        scene->staged_pool = -1;
    }

    if( clear_world )
    {
        /* The drawn zones retire (a pending window stays, for its present):
         * the next window keeps those it has and drops the rest after its
         * present. The WORLD_CLEAR unbinds their records from the elements
         * just freed and clears the retained per-element models of the pool
         * wholesale, instead of thousands of per-element unloads. */
        if( td_scene_zones_on(scene) )
            td_zones_retire(scene);
        scene->world_building = false;
        td_scene_emit(scene, TORIDRAW_EVENT_WORLD_CLEAR, 0, 0, 0, NULL, NULL, NULL);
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
    /* View 0's static pool is the drawn window's; deferring it would leave
     * the frame drawing elements no renderer has loaded. */
    assert(pool != TORIDRAW_SCENE_POOL_STATIC);
    /* One deferred pool at a time, set and cleared by its owner. */
    assert(pool == -1 || scene->deferred_pool_plus1 == 0);
    scene->deferred_pool_plus1 = pool + 1;
}

void
ToriDraw_SceneSetStageSupported(
    struct ToriDraw_Scene* scene,
    bool supported)
{
    assert(scene);
    scene->stage_supported = supported;
}

bool
ToriDraw_SceneStageSupported(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_supported;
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
    /* The largest window a renderer's zone table holds beside a stage
     * (TRSPK_ZONE_CAP), and the largest scene the painter addresses. A
     * larger scene is refused here, where it is made, not by the renderer
     * running out of zones part way through it. */
    assert(size_tiles <= TORIDRAW_ZONE_WINDOW_MAX_SIDE * TORIDRAW_ZONE_TILES);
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
ToriDraw_SceneSetZoneReuse(
    struct ToriDraw_Scene* scene,
    bool on)
{
    assert(scene);
    scene->zone_reuse_off = !on;
}

void
ToriDraw_SceneSetZoneReuseCheck(
    struct ToriDraw_Scene* scene,
    bool on)
{
    assert(scene);
    scene->zone_reuse_check = on;
}

void
ToriDraw_SceneSetZoneReuseRule(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneReuseRule rule)
{
    assert(scene);
    scene->zone_reuse_rule = rule;
}

void
ToriDraw_SceneSetZoneFacts(
    struct ToriDraw_Scene* scene,
    int pool,
    int base_tile_x,
    int base_tile_z,
    int size_tiles,
    const void* facts,
    size_t bytes)
{
    struct ToriDraw_ZoneFacts* slot = NULL;
    assert(scene);
    assert(pool >= 0);
    assert(pool < 256);
    assert(facts);
    assert(bytes > 0u);
    assert(size_tiles > 0);
    for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING && !slot; i++ )
        if( scene->zone_facts_pending[i].set && scene->zone_facts_pending[i].pool == pool )
            slot = &scene->zone_facts_pending[i];
    for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING && !slot; i++ )
        if( !scene->zone_facts_pending[i].set )
            slot = &scene->zone_facts_pending[i];
    /* Full: a deck's (a world-entity view's pool: never zoned, its facts
     * never taken) makes room. View 0's static pool's and the deferred
     * pool's (a stage's) are never given up. */
    for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING && !slot; i++ )
        if( scene->zone_facts_pending[i].pool != TORIDRAW_SCENE_POOL_STATIC &&
            !td_scene_pool_deferred(scene, scene->zone_facts_pending[i].pool) )
            slot = &scene->zone_facts_pending[i];
    assert(slot);
    td_zone_facts_release(slot);
    slot->bytes = TORIDRAW_MALLOC(bytes);
    assert(slot->bytes);
    memcpy(slot->bytes, facts, bytes);
    slot->size = bytes;
    slot->set = true;
    slot->pool = pool;
    slot->base_tile_x = base_tile_x;
    slot->base_tile_z = base_tile_z;
    slot->size_tiles = size_tiles;
}

void
ToriDraw_SceneZoneMarkDirty(
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z)
{
    assert(scene);
    for( int i = 0; i < scene->zones_sent_count; i++ )
        if( scene->zones_sent[i].x == zone_x && scene->zones_sent[i].z == zone_z )
            scene->zones_sent[i].dirty = true;
}

int
ToriDraw_SceneZoneKeepFallbacks(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->zone_keep_fallbacks_presented;
}

int
ToriDraw_SceneZoneRuleRefused(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->zone_rule_refused_presented;
}

int
ToriDraw_SceneZoneDirtyRefused(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->zone_dirty_refused_presented;
}

struct ToriDraw_ZoneKeepEntry*
ToriDraw_SceneZoneKeepEntries(
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_Event* event)
{
    struct ToriDraw_ZoneKeepEntry* entries;
    assert(scene);
    assert(event);
    assert(event->kind == TORIDRAW_EVENT_ZONE_KEEP);
    assert(event->zone.keep_first >= 0);
    assert(event->zone.keep_first + event->zone.keep_count <= scene->zone_keep_count);
    entries = scene->zone_keep_entries + event->zone.keep_first;
    /* An element that went, or took another model, since the event was
     * queued (the frame's later logic) is the record of nothing: its change
     * is on its way the per-element way, and the zone holds a record no
     * build sends (dirty). */
    for( int i = 0; i < event->zone.keep_count; i++ )
    {
        struct ToriDraw_ZoneKeepEntry* entry = &entries[i];
        struct ToriDraw_SceneElement const* element;
        if( entry->element_id < 0 )
            continue;
        element = td_scene_element_ptr(scene, entry->element_id);
        if( !element || element->dynamic || element->model.kind != entry->model.kind ||
            element->model.u.model.model != entry->model.u.model.model )
        {
            int const at = td_zones_sent_find(scene, event->zone.x, event->zone.z, event->zone.tag);
            entry->element_id = -1;
            memset(&entry->model, 0, sizeof(entry->model));
            if( at >= 0 )
                scene->zones_sent[at].dirty = true;
        }
    }
    return entries;
}

void
ToriDraw_SceneZoneAddLost(
    struct ToriDraw_Scene* scene,
    int x,
    int z,
    uint32_t tag)
{
    int at;
    assert(scene);
    at = td_zones_sent_find(scene, x, z, tag);
    if( at >= 0 )
        scene->zones_sent[at].lost_add = true;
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
ToriDraw_SceneStageBegin(
    struct ToriDraw_Scene* scene,
    int pool)
{
    assert(scene);
    assert(scene->stage_supported);
    assert(td_scene_pool_deferred(scene, pool));
    assert(scene->stage_id_plus1 == 0);
    assert(!scene->world_building);
    scene->stage_id_plus1 = 1 + scene->next_stage_id++;
    scene->staged_pool = pool;
    scene->staged_sent = false;
    scene->staged_prepared = false;
    scene->staged_whole = false;
    /* The stage is the zones of its window, nearest the centre first, sent a
     * few at a step; nothing else opens it. */
    assert(!scene->stage_zone_plan);
    if( td_scene_zones_on(scene) )
    {
        scene->stage_zone_plan = td_zone_plan_new(scene, &scene->zone_window_stage, pool, false);
        td_zone_facts_take(scene, pool, &scene->zone_window_stage, &scene->stage_zone_plan->facts);
    }
}

bool
ToriDraw_SceneStageStep(
    struct ToriDraw_Scene* scene,
    int max_adds)
{
    struct ToriDraw_ZonePlan* plan;
    int adds = 0;

    assert(scene);
    assert(max_adds > 0);
    assert(scene->stage_id_plus1 != 0);
    plan = scene->stage_zone_plan;
    /* Whole zones, until a step's adds are spent (at least one zone a step,
     * however large). */
    while( plan && plan->cursor < plan->zone_count )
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

void
ToriDraw_SceneStageMarkPrepared(
    struct ToriDraw_Scene* scene,
    int stage_id,
    bool whole,
    int zones_received)
{
    int zones_sent = 0;
    assert(scene);
    assert(zones_received >= 0);
    if( scene->stage_id_plus1 != stage_id + 1 || !scene->staged_sent )
        return;
    /* The word covers what the renderer has received: every zone sent for
     * the stage, or it is not yet the stage's whole (a frame step that drew
     * nothing read none of the last step's events). */
    for( int i = 0; i < scene->zones_sent_count; i++ )
        zones_sent += scene->zones_sent[i].staged ? 1 : 0;
    if( zones_received < zones_sent )
        return;
    scene->staged_prepared = true;
    scene->staged_whole = whole;
}

void
ToriDraw_SceneStageMarkUnprepared(
    struct ToriDraw_Scene* scene,
    int stage_id)
{
    assert(scene);
    if( scene->stage_id_plus1 == stage_id + 1 )
    {
        scene->staged_prepared = false;
        scene->staged_whole = false;
    }
}

bool
ToriDraw_SceneStagePrepared(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_id_plus1 != 0 && scene->staged_sent && scene->staged_prepared;
}

bool
ToriDraw_SceneStageSent(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_id_plus1 != 0 && scene->staged_sent;
}

bool
ToriDraw_SceneStageOpen(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_id_plus1 != 0;
}

int
ToriDraw_SceneStageId(const struct ToriDraw_Scene* scene)
{
    assert(scene);
    return scene->stage_id_plus1 - 1;
}

void
ToriDraw_SceneStageForget(struct ToriDraw_Scene* scene)
{
    assert(scene);
    scene->stage_supported = false;
    /* The renderer that held the zones is gone: the next one holds none of
     * them, and is sent the scene whole (ToriDraw_SceneReemitRendererLoads).
     * The drawn window's facts stay: the scene they describe is unchanged. */
    td_zones_sent_forget(scene);
    td_zone_plan_free(scene->stage_zone_plan);
    scene->stage_zone_plan = NULL;
    /* The renderer that was building a world goes with it; the next one
     * replays the scene and says again (trspk_bake). */
    scene->world_pending = false;
    scene->world_replace_queued = false;
    scene->stage_gpu_cap = 0u;
    if( scene->stage_id_plus1 == 0 )
        return;
    /* What was sent went to the renderer that is gone: the adoption sends
     * the pool's window again, as a build in place's. */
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
    scene->stage_id_plus1 = 0;
    scene->staged_pool = -1;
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
    bool world;
    bool staged;

    assert(scene);
    assert(from_pool >= 0);
    assert(from_pool < 256);
    assert(to_pool >= 0);
    assert(to_pool < 256);
    assert(from_pool != to_pool);
    /* Nothing may be mid-build: the adoption's own build is the one that
     * carries view 0's static geometry. */
    assert(!scene->world_building);
    assert(!td_scene_pool_deferred(scene, to_pool));

    /* Into view 0's static pool, the elements are its static world: sent as
     * a build in place's zones at the End -- or, staged, the stage's zones
     * the steps had not sent yet, then its present. Any other pool loads
     * element by element, as a boat deck always has. */
    world = to_pool == TORIDRAW_SCENE_POOL_STATIC;
    staged = world && scene->stage_id_plus1 != 0 && scene->staged_pool == from_pool;
    if( world && !staged )
    {
        /* The pool's build facts are the window's now (a stage not opened:
         * crowded, or forgotten by a renderer switch). */
        for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING; i++ )
        {
            struct ToriDraw_ZoneFacts* facts = &scene->zone_facts_pending[i];
            if( facts->set && facts->pool == TORIDRAW_SCENE_POOL_STATIC )
                td_zone_facts_release(facts);
        }
        for( int i = 0; i < TORIDRAW_ZONE_FACTS_PENDING; i++ )
            if( scene->zone_facts_pending[i].set && scene->zone_facts_pending[i].pool == from_pool )
                scene->zone_facts_pending[i].pool = TORIDRAW_SCENE_POOL_STATIC;
        ToriDraw_SceneWorldBegin(scene);
    }
    /* Staged: the zones the steps had not sent yet go now, ahead of the
     * elements' tracks (an ANIM_LOAD hides its loc's record). */
    if( staged && scene->stage_zone_plan )
    {
        struct ToriDraw_ZonePlan* plan = scene->stage_zone_plan;
        while( plan->cursor < plan->zone_count )
        {
            (void)td_zone_plan_send(scene, plan, plan->cursor, true);
            plan->cursor++;
        }
        /* The zones its steps found the renderer holds, kept now that the
         * clear retired the drawn window -- ahead of the tracks too. */
        td_zone_plan_keep_all(scene, plan);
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
        else if( staged )
            /* Changed since its zone was sent (zones are immutable), or made
             * after the zones were planned: the per-element way, as any
             * runtime change of a zone's element is. */
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, id, 0, 0, &element->model, NULL, NULL);
        else if( world )
        {
            /* Sent with its zone by the End, its tracks after it. */
            element->pending_zone_add = true;
            continue;
        }
        else
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, id, 0, 0, &element->model, NULL, NULL);
        /* Its tracks after its model, the order SetModel then SetAnimation
         * emits them in for a loc built in place. */
        for( int anim_index = 0; anim_index < 2 && !element->dynamic; anim_index++ )
        {
            struct ToriDraw_Animation* animation =
                anim_index == 0 ? element->animation : element->secondary_animation;
            int const before = scene->event_queue.count;
            if( !animation )
                continue;
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_LOAD, id, 0, 0, &element->model, animation, NULL);
            if( scene->event_queue.count > before )
                scene->event_queue.events[scene->event_queue.count - 1].anim_index = anim_index;
        }
    }
    if( staged )
    {
        /* Not baked and up whole (unprepared, or prepared with nothing
         * baked): the renderer takes the present onto the replace path, so
         * this frame is blanked already. */
        if( scene->stage_supported && (!scene->staged_prepared || !scene->staged_whole) )
            scene->world_replace_queued = true;
        /* The swap is the window's present. The caller made the new scene's
         * window the live pool's (WorldBuilder_HotSwap). */
        if( td_scene_zones_on(scene) )
            td_zones_present(scene, scene->stage_zone_plan, &scene->zone_window_live, true);
        td_zone_plan_free(scene->stage_zone_plan);
        scene->stage_zone_plan = NULL;
        scene->stage_id_plus1 = 0;
        scene->staged_pool = -1;
    }
    else if( world )
        ToriDraw_SceneWorldEnd(scene);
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
    td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD,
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

    /* Ahead of the build test: a deferred element is in no build, open or
     * not, until its pool is adopted (ToriDraw_SceneAdoptPool). */
    if( td_scene_pool_deferred(scene, element->pool) )
    {
        /* Its record is in a staged zone already sent: the record is hidden
         * now, before the renderer could bake it from the model just freed
         * (zones are baked as they arrive, not at the swap). The adoption
         * sends the new model the per-element way. */
        if( element->zone_record_sent )
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD, element_id, 0, 0, NULL, NULL, NULL);
        element->load_deferred = true;
        element->stage_emitted = false;
    }
    else if( scene->world_building )
        element->pending_zone_add = true;
    else
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, element_id, 0, 0, &element->model, NULL, NULL);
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
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_LOAD,
                element_id,
                0,
                0,
                &element->model,
                animation,
                NULL);
            /* Retained renderers keep primary and secondary poses in separate
             * TRSPK pose tracks: the track goes on the load event. */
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
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_UNLOAD, element_id, 0, 0, &element->model, NULL, NULL);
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
         * handle. See docs/archive/2026-08/rs2012_qbd_wakeup. */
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
}

static void
td_scene_reemit_tracks(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element,
    int id);

void
ToriDraw_SceneWorldBegin(struct ToriDraw_Scene* scene)
{
    assert(scene);
    assert(!scene->world_building);

    scene->world_building = true;
    /* A retained renderer takes the window onto the replace path: this
     * frame is blanked already (ToriDraw_SceneWorldPending). */
    if( scene->stage_supported )
        scene->world_replace_queued = true;
    /* Nothing is sent before the End, which keeps the window's zones the
     * reuse rules allow, sends the rest, and presents them. What is
     * still drawn of the window before goes now, unless its elements were
     * cleared (retiring: the End may keep it). */
    if( td_scene_zones_on(scene) )
        td_zones_drop_bound(scene);
}

/* The End of a build in place: view 0's static elements waiting for their
 * add, as the zones of the live window, nearest its centre first -- each
 * kept where the reuse rules allow (a retiring zone: td_zones_retire), the
 * window judged by the facts its builder published for view 0's static pool;
 * each animated loc's tracks after every zone (its ANIM_LOAD hides the record
 * it came with); then the present. A waiting element of another pool (a deck
 * built while view 0's build was open) is loaded the per-element way. With
 * no renderer reading the scene (Soft3D) nothing is planned or sent. */
static void
td_scene_world_end_zones(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_ZonePlan* plan = NULL;
    if( td_scene_zones_on(scene) )
    {
        plan = td_zone_plan_new(scene, &scene->zone_window_live, TORIDRAW_SCENE_POOL_STATIC, true);
        td_zone_facts_take(scene, TORIDRAW_SCENE_POOL_STATIC, &scene->zone_window_live, &plan->facts);
        for( int k = 0; k < plan->zone_count; k++ )
            (void)td_zone_plan_send(scene, plan, k, false);
        for( int e = 0; e < plan->element_count; e++ )
        {
            struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, plan->elements[e]);
            if( element && !element->dynamic )
                td_scene_reemit_tracks(scene, element, plan->elements[e]);
        }
    }
    for( int i = scene->elements.head; i != TORIDRAW_INTRUSIVE_NIL; i = scene->elements.nodes[i].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, i);
        if( !element || !element->pending_zone_add )
            continue;
        element->pending_zone_add = false;
        if( td_zone_element_sendable(element) )
            td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, i, 0, 0, &element->model, NULL, NULL);
    }
    if( plan )
    {
        td_zones_present(scene, plan, &scene->zone_window_live, false);
        td_zone_plan_free(plan);
    }
}

void
ToriDraw_SceneWorldEnd(struct ToriDraw_Scene* scene)
{
    assert(scene);
    assert(scene->world_building);
    td_scene_world_end_zones(scene);
    scene->world_building = false;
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
ToriDraw_SceneWorldBuilding(struct ToriDraw_Scene const* scene)
{
    assert(scene);
    return scene->world_building;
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
        td_scene_emit(scene, TORIDRAW_EVENT_ANIM_LOAD, id, 0, 0, &element->model, animation, NULL);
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
    /* A build in place has members whose zone add is still to come; a
     * MODEL_LOAD for them here would bake them twice. */
    assert(!scene->world_building);

    tex_state = ToriDraw_SceneTexState(scene);
    if( tex_state )
    {
        struct ToriDraw_TextureMap* map = &tex_state->texture_map;
        for( int id = 0; id < map->count; id++ )
            if( map->textures[id] )
                td_scene_emit(scene, TORIDRAW_EVENT_TEX_LOAD, 0, 0, id, NULL, NULL, map->textures[id]);
    }

    /*
     * View 0's static pool goes out as a build in place's zones -- exactly as
     * ToriDraw_SceneAdoptPool sends an adopted pool -- and every other
     * retained model as a per-element MODEL_LOAD, as it was when it was made.
     * (Every element as a MODEL_LOAD put a renderer started by a switch on a
     * different path from one that was running when the scene was built:
     * 26,000 MODEL_LOADs baked whole on the frame they arrived, into one
     * retained buffer that doubled as it filled; a 2 GB tablet died there,
     * 2026-11-16.)
     *
     * A scene whose world was never built (the login screen, before any
     * rebuild set the window) has no window to send: nothing is sent and
     * nothing presented, and the frame is not blanked for a window that is
     * not coming.
     */
    if( scene->zone_window_live.set )
    {
        ToriDraw_SceneWorldBegin(scene);
        for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
             id = scene->elements.nodes[id].next )
        {
            struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
            /* A deferred element's loads belong to its adoption, not to a
             * renderer that has only just started. Sent with its zone, and
             * its tracks after, by the End. */
            if( !element || element->dynamic || element->load_deferred ||
                element->pool != TORIDRAW_SCENE_POOL_STATIC || !ToriDraw_ModelKindIsFull(element->model.kind) )
                continue;
            element->pending_zone_add = true;
        }
        ToriDraw_SceneWorldEnd(scene);
    }
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* element = td_scene_element_ptr(scene, id);
        if( !element || element->dynamic || element->load_deferred ||
            element->pool == TORIDRAW_SCENE_POOL_STATIC ||
            !ToriDraw_ModelKindIsFull(element->model.kind) )
            continue;
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, id, 0, 0, &element->model, NULL, NULL);
        td_scene_reemit_tracks(scene, element, id);
    }
}

void
ToriDraw_SceneFrameEnd(struct ToriDraw_Scene* scene)
{
    assert(scene);
    scene->event_queue.count = 0;
    /* The ZONE_KEEPs' records went with their events. */
    scene->zone_keep_count = 0;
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
