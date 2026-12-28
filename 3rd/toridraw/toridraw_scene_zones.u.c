/*
 * The zones of the static worlds, by version (toridraw_scene_zones.h).
 * Included by toridraw_scene.c, whose events and elements it uses.
 */

#include "toridraw_scene_zones.h"

/* An id is a slot and which use of the slot it is. */
#define TD_ZONE_SLOT_BITS 14
#define TD_ZONE_SLOTS (1 << TD_ZONE_SLOT_BITS)
#define TD_ZONE_SERIAL_MASK ((1u << (32 - TD_ZONE_SLOT_BITS)) - 1u)

struct ToriDraw_SceneZone
{
    int view;
    int x;
    int z;
    uint32_t serial; /* of this use; 0: never used */
    bool live;
    bool landed;
    bool shown;
    bool changed;
    uint32_t tag;
    ToriDraw_ZoneId stand_in;
    /* The one this stands in for. */
    ToriDraw_ZoneId stands_for;
    int* elements;
    /* By element; NULL: none has one (a build in place). */
    uint32_t* names;
    int count;
    int cap;
    int freed;
    /* An element of it has, or had, a sequence. */
    bool moves;
};

/* ---- the table ------------------------------------------------------------ */

static struct ToriDraw_SceneZone*
td_zone_of_id(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    uint32_t const slot = id & (TD_ZONE_SLOTS - 1);
    struct ToriDraw_SceneZone* zone;

    if( id == TORIDRAW_ZONE_ID_NONE || slot >= (uint32_t)scene->zones_count )
        return NULL;
    zone = &scene->zones[slot];
    return zone->live && zone->serial == id >> TD_ZONE_SLOT_BITS ? zone : NULL;
}

/* One there must be. */
static struct ToriDraw_SceneZone*
td_zone_named(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    struct ToriDraw_SceneZone* zone;

    assert(scene);
    zone = td_zone_of_id(scene, id);
    assert(zone);
    return zone;
}

static struct ToriDraw_SceneZone*
td_zone_of_element(
    struct ToriDraw_Scene const* scene,
    struct ToriDraw_SceneElement const* element)
{
    return element->zone_plus1 ? &scene->zones[element->zone_plus1 - 1] : NULL;
}

static ToriDraw_ZoneId
td_zone_id(
    struct ToriDraw_Scene const* scene,
    struct ToriDraw_SceneZone const* zone)
{
    return zone->serial << TD_ZONE_SLOT_BITS | (uint32_t)(zone - scene->zones);
}

static int
td_zone_slot_take(struct ToriDraw_Scene* scene)
{
    int slot = scene->zones_free;

    for( ; slot < scene->zones_count; slot++ )
        if( !scene->zones[slot].live )
            break;
    if( slot == scene->zones_cap )
    {
        int const cap = scene->zones_cap ? scene->zones_cap * 2 : 256;
        struct ToriDraw_SceneZone* const grown = (struct ToriDraw_SceneZone*)TORIDRAW_REALLOC(
            scene->zones, (size_t)cap * sizeof(*grown));

        assert(grown);
        memset(grown + scene->zones_cap, 0, (size_t)(cap - scene->zones_cap) * sizeof(*grown));
        scene->zones = grown;
        scene->zones_cap = cap;
    }
    assert(slot < TD_ZONE_SLOTS);
    if( slot == scene->zones_count )
        scene->zones_count++;
    scene->zones_free = slot + 1;
    return slot;
}

ToriDraw_ZoneId
ToriDraw_SceneZoneNew(
    struct ToriDraw_Scene* scene,
    int view,
    int zone_x,
    int zone_z,
    int count)
{
    struct ToriDraw_SceneZone* zone;
    uint32_t serial;
    int slot;

    assert(scene);
    assert(view >= 0);
    assert(view < TORIDRAW_SCENE_POOL_VIEW_MAX);
    assert(count >= 0);
    /* It may move the table. */
    slot = td_zone_slot_take(scene);
    zone = &scene->zones[slot];
    serial = (zone->serial + 1u) & TD_ZONE_SERIAL_MASK;
    memset(zone, 0, sizeof(*zone));
    zone->serial = serial ? serial : 1u;
    zone->view = view;
    zone->x = zone_x;
    zone->z = zone_z;
    zone->live = true;
    zone->cap = count;
    if( count > 0 )
    {
        zone->elements = (int*)TORIDRAW_MALLOC((size_t)count * sizeof(*zone->elements));
        assert(zone->elements);
    }
    scene->zones_live++;
    return td_zone_id(scene, zone);
}

bool
ToriDraw_SceneZoneIsLive(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    assert(scene);
    return td_zone_of_id(scene, id) != NULL;
}

/* ---- its elements --------------------------------------------------------- */

static uint32_t
td_zone_name(
    struct ToriDraw_SceneZone const* zone,
    int at)
{
    return zone->names ? zone->names[at] : 0u;
}

static void
td_zone_member_add(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone* zone,
    int element_id,
    uint32_t name)
{
    struct ToriDraw_SceneElement* const element = td_scene_element_ptr(scene, element_id);

    assert(!zone->landed);
    assert(zone->count < zone->cap);
    assert(element);
    assert(!element->zone_plus1);
    if( name && !zone->names )
    {
        zone->names = (uint32_t*)TORIDRAW_CALLOC((size_t)zone->cap, sizeof(*zone->names));
        assert(zone->names);
    }
    zone->elements[zone->count] = element_id;
    if( zone->names )
        zone->names[zone->count] = name;
    zone->count++;
    element->zone_plus1 = (uint16_t)(zone - scene->zones + 1);
    element->stand = -1;
}

int
ToriDraw_SceneZoneElementAdd(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id,
    uint32_t name,
    struct ToriDraw_Position const* place)
{
    struct ToriDraw_SceneZone* const zone = td_zone_named(scene, id);
    int const element_id =
        td_scene_allocate_element_id(scene, TORIDRAW_SCENE_POOL_STATIC_VIEW(zone->view));
    struct ToriDraw_SceneElement* element;

    assert(place);
    assert(element_id >= 0);
    td_zone_member_add(scene, zone, element_id, name);
    element = td_scene_element_ptr(scene, element_id);
    element->world_position = *place;
    element->world_position.x += zone->x * TORIDRAW_ZONE_UNITS;
    element->world_position.z += zone->z * TORIDRAW_ZONE_UNITS;
    return element_id;
}

int
ToriDraw_SceneZoneElementCount(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    return td_zone_named(scene, id)->count;
}

int
ToriDraw_SceneZoneElementAt(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id,
    int at)
{
    struct ToriDraw_SceneZone const* const zone = td_zone_named(scene, id);

    assert(at >= zone->freed);
    assert(at < zone->count);
    return zone->elements[at];
}

uint32_t
ToriDraw_SceneZoneNameAt(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id,
    int at)
{
    struct ToriDraw_SceneZone const* const zone = td_zone_named(scene, id);

    assert(at >= 0);
    assert(at < zone->count);
    return td_zone_name(zone, at);
}

ToriDraw_ZoneId
ToriDraw_SceneElementZone(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* const element = td_scene_element_ptr(scene, element_id);

    return element && element->zone_plus1 ? td_zone_id(scene, td_zone_of_element(scene, element))
                                          : TORIDRAW_ZONE_ID_NONE;
}

/* ---- one for another ------------------------------------------------------ */

void
ToriDraw_SceneZonePair(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id,
    ToriDraw_ZoneId other_id)
{
    struct ToriDraw_SceneZone const* const zone = td_zone_named(scene, id);
    struct ToriDraw_SceneZone const* const other = td_zone_named(scene, other_id);
    int from = other->freed;

    /* Both are in the order of their builds: the next is nearly always the one
     * after the last. */
    for( int i = 0; i < zone->count; i++ )
    {
        struct ToriDraw_SceneElement* const element =
            td_scene_element_ptr(scene, zone->elements[i]);
        int at = td_zone_name(zone, i) ? from : other->count;

        while( at < other->count && td_zone_name(other, at) != td_zone_name(zone, i) )
            at++;
        element->stand = at < other->count ? other->elements[at] : -1;
        if( at < other->count )
            from = at + 1;
    }
}

void
ToriDraw_SceneZoneStandIn(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id,
    ToriDraw_ZoneId other_id)
{
    struct ToriDraw_SceneZone* const zone = td_zone_named(scene, id);
    struct ToriDraw_SceneZone* const other = td_zone_of_id(scene, other_id);

    assert(!zone->shown);
    zone->stand_in = other_id;
    if( other )
        other->stands_for = id;
}

/* The element drawn where `element` is, which is in a zone. */
static int
td_zone_element_shown(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement const* element,
    int element_id)
{
    struct ToriDraw_SceneZone const* const zone = td_zone_of_element(scene, element);
    struct ToriDraw_SceneZone const* other;
    struct ToriDraw_SceneElement const* stand;

    if( zone->shown )
        return element_id;
    other = td_zone_of_id(scene, zone->stand_in);
    if( !other || !other->shown || element->stand < 0 )
        return -1;
    stand = td_scene_element_ptr(scene, element->stand);
    return stand && td_zone_of_element(scene, stand) == other ? element->stand : -1;
}

/* The element a drawn one is drawn for: a pick, so once a frame. */
static int
td_zone_element_stands_for(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement const* element,
    int element_id)
{
    struct ToriDraw_SceneZone const* const zone = td_zone_of_element(scene, element);
    struct ToriDraw_SceneZone const* const later = td_zone_of_id(scene, zone->stands_for);

    if( !later || later->shown || later->stand_in != td_zone_id(scene, zone) )
        return element_id;
    for( int i = 0; i < later->count; i++ )
        if( td_scene_element_ptr(scene, later->elements[i])->stand ==
            ToriDraw_ElementIndexOfRaw(element_id) )
            return later->elements[i];
    return element_id;
}

int
ToriDraw_SceneElementShown(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* const element = td_scene_element_ptr(scene, element_id);

    return element && element->zone_plus1 ? td_zone_element_shown(scene, element, element_id)
                                          : element_id;
}

int
ToriDraw_SceneElementStandsFor(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* const element = td_scene_element_ptr(scene, element_id);

    return element && element->zone_plus1 ? td_zone_element_stands_for(scene, element, element_id)
                                          : element_id;
}

bool
ToriDraw_SceneElementWaits(
    struct ToriDraw_Scene* scene,
    int element_id)
{
    struct ToriDraw_SceneElement const* const element = td_scene_element_ptr(scene, element_id);

    return element && element->zone_plus1 && !td_zone_of_element(scene, element)->shown;
}

/* ---- the renderer --------------------------------------------------------- */

/* A record of its zone: the renderer draws it from there. */
static bool
td_zone_member_is_record(struct ToriDraw_SceneElement const* element)
{
    return ToriDraw_ModelKindIsFull(element->model.kind);
}

static void
td_zone_emit_records(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone const* zone)
{
    for( int i = 0; i < zone->count; i++ )
    {
        int const id = zone->elements[i];
        struct ToriDraw_SceneElement const* const element = td_scene_element_ptr(scene, id);
        struct ToriDraw_Event* event;

        if( !td_zone_member_is_record(element) )
            continue;
        td_scene_emit(scene, TORIDRAW_EVENT_ZONE_MODEL_ADD, id, 0, 0, &element->model, NULL, NULL);
        event = &scene->event_queue.events[scene->event_queue.count - 1];
        event->zone.x = zone->x;
        event->zone.z = zone->z;
        event->zone.tag = zone->tag;
    }
}

/* What the renderer holds under the zone's tag is its records, in order. */
static void
td_zone_emit_held(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone const* zone)
{
    int const first = scene->zone_keep_count;
    struct ToriDraw_Event* event;

    for( int i = 0; i < zone->count; i++ )
    {
        int const id = zone->elements[i];
        struct ToriDraw_SceneElement const* const element = td_scene_element_ptr(scene, id);
        struct ToriDraw_ZoneKeepEntry* entry;

        if( !td_zone_member_is_record(element) )
            continue;
        entry = td_zone_keep_entry_add(scene);
        entry->element_id = id;
        entry->face_count = ToriDraw_ModelRead(element->model)->face_count;
        entry->model = element->model;
        entry->animated = element->animation || element->secondary_animation;
    }
    td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_KEEP, zone->x, zone->z, zone->tag, 1);
    event = &scene->event_queue.events[scene->event_queue.count - 1];
    event->zone.keep_first = first;
    event->zone.keep_count = scene->zone_keep_count - first;
}

/* Each of its models by itself: another view's (a boat's deck) is drawn through a
 * transform of its own. */
static void
td_zone_send_apart(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone const* zone)
{
    for( int i = zone->freed; i < zone->count; i++ )
    {
        int const id = zone->elements[i];
        struct ToriDraw_SceneElement* const element = td_scene_element_ptr(scene, id);

        if( !td_zone_member_is_record(element) )
            continue;
        element->sent_alone = true;
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_LOAD, id, 0, 0, &element->model, NULL, NULL);
        td_scene_reemit_tracks(scene, element, id);
    }
}

/* The renderer is told of a landed zone. */
static void
td_zone_send(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone* zone,
    uint32_t held)
{
    assert(zone->landed);
    if( zone->view != 0 )
    {
        assert(!held);
        td_zone_send_apart(scene, zone);
        return;
    }
    if( !td_scene_zones_on(scene) || zone->count == 0 )
        return;
    zone->tag = held ? held : td_zone_tag_next(scene);
    if( held )
        td_zone_emit_held(scene, zone);
    else
    {
        td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_BEGIN, zone->x, zone->z, zone->tag, 0);
        td_zone_emit_records(scene, zone);
        td_scene_emit_zone(scene, TORIDRAW_EVENT_ZONE_END, zone->x, zone->z, zone->tag, 1);
    }
    /* A track after its model, which it hides. */
    for( int i = 0; i < zone->count; i++ )
        td_scene_reemit_tracks(
            scene, td_scene_element_ptr(scene, zone->elements[i]), zone->elements[i]);
}

void
ToriDraw_SceneZoneLanded(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id,
    uint32_t held)
{
    struct ToriDraw_SceneZone* const zone = td_zone_named(scene, id);

    assert(!zone->landed);
    /* It is what it was sent as. */
    assert(!held || !zone->changed);
    zone->landed = true;
    td_zone_send(scene, zone, held);
}

uint32_t
ToriDraw_SceneZoneTag(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    return td_zone_named(scene, id)->tag;
}

void
ToriDraw_SceneZonesPresent(
    struct ToriDraw_Scene* scene,
    int view,
    int base_tile_x,
    int base_tile_z,
    int size_tiles)
{
    struct ToriDraw_ZoneBase* base;

    assert(scene);
    assert(view >= 0);
    assert(view < TORIDRAW_SCENE_POOL_VIEW_MAX);
    base = &scene->zone_base[view];
    base->x = base_tile_x * (TORIDRAW_ZONE_UNITS / TORIDRAW_ZONE_TILES);
    base->z = base_tile_z * (TORIDRAW_ZONE_UNITS / TORIDRAW_ZONE_TILES);
    if( view != 0 )
        return;
    ToriDraw_SceneSetZoneWindow(scene, base_tile_x, base_tile_z, size_tiles);
    if( td_scene_zones_on(scene) )
        td_scene_emit_zone(
            scene,
            TORIDRAW_EVENT_WORLD_PRESENT,
            base_tile_x / TORIDRAW_ZONE_TILES,
            base_tile_z / TORIDRAW_ZONE_TILES,
            0u,
            (size_tiles + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES);
}

/* The next renderer has none of them. */
static void
td_zones_unsent(struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < scene->zones_count; i++ )
        scene->zones[i].tag = 0u;
}

static void
td_zones_send_again(struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < scene->zones_count; i++ )
        if( scene->zones[i].live && scene->zones[i].landed && scene->zones[i].freed == 0 )
            td_zone_send(scene, &scene->zones[i], 0u);
}

/* ---- shown ---------------------------------------------------------------- */

static void
td_zone_set_shown(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone* zone,
    bool shown)
{
    if( zone->shown == shown )
        return;
    zone->shown = shown;
    scene->zones_shown += shown ? 1 : -1;
    /* A sequence starts when its loc is seen. */
    for( int i = zone->freed; zone->moves && i < zone->count; i++ )
        td_anim_list_note(scene, zone->elements[i]);
}

void
ToriDraw_SceneZoneShow(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id,
    ToriDraw_ZoneId instead_of)
{
    struct ToriDraw_SceneZone* const zone = td_zone_named(scene, id);

    assert(zone->landed);
    if( instead_of != TORIDRAW_ZONE_ID_NONE )
        td_zone_set_shown(scene, td_zone_named(scene, instead_of), false);
    td_zone_set_shown(scene, zone, true);
}

bool
ToriDraw_SceneZoneShown(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    return td_zone_named(scene, id)->shown;
}

/* ---- changed -------------------------------------------------------------- */

static void
td_zone_set_changed(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone* zone)
{
    scene->zones_changed += !zone->changed;
    zone->changed = true;
}

void
ToriDraw_SceneZoneChange(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id)
{
    td_zone_set_changed(scene, td_zone_named(scene, id));
}

bool
ToriDraw_SceneZoneChanged(
    struct ToriDraw_Scene const* scene,
    ToriDraw_ZoneId id)
{
    return td_zone_named(scene, id)->changed;
}

static void
td_zone_element_changed(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement const* element)
{
    assert(element->zone_plus1);
    td_zone_set_changed(scene, td_zone_of_element(scene, element));
}

/* A record of the zone sent under `tag` is not what was sent. */
static void
td_zone_changed_by_tag(
    struct ToriDraw_Scene* scene,
    uint32_t tag)
{
    for( int i = 0; i < scene->zones_count; i++ )
        if( scene->zones[i].live && scene->zones[i].tag == tag )
            td_zone_set_changed(scene, &scene->zones[i]);
}

/* The game removes one of its elements. */
static void
td_zone_withdraw(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneElement* element,
    int element_id)
{
    struct ToriDraw_SceneZone* const zone = td_zone_of_element(scene, element);

    if( element->withdrawn )
        return;
    element->withdrawn = true;
    td_zone_set_changed(scene, zone);
    if( zone->tag )
    {
        if( element->animation || element->secondary_animation )
            td_scene_emit(scene, TORIDRAW_EVENT_ANIM_UNLOAD, element_id, 0, 0, NULL, NULL, NULL);
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD, element_id, 0, 0, NULL, NULL, NULL);
    }
    element->anim_seq_id = -1;
    element->animation = NULL;
    element->secondary_animation = NULL;
    td_anim_list_note(scene, element_id);
    td_scene_dispose_element_model(element);
}

/* ---- freed ---------------------------------------------------------------- */

static void
td_zone_free_element(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone const* zone,
    int id)
{
    struct ToriDraw_SceneElement* const element = td_scene_element_ptr(scene, id);

    /* What the renderer holds of it beside its record. */
    if( zone->tag && (element->animation || element->secondary_animation) )
        td_scene_emit(scene, TORIDRAW_EVENT_ANIM_UNLOAD, id, 0, 0, NULL, NULL, NULL);
    if( element->sent_alone )
        td_scene_emit(scene, TORIDRAW_EVENT_MODEL_UNLOAD, id, 0, 0, NULL, NULL, NULL);
    element->anim_seq_id = -1;
    td_scene_free_element_id(scene, id);
}

bool
ToriDraw_SceneZoneFree(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id,
    int count)
{
    struct ToriDraw_SceneZone* const zone = td_zone_named(scene, id);

    assert(count > 0);
    if( zone->freed == 0 )
    {
        td_zone_set_shown(scene, zone, false);
        if( zone->tag && td_scene_zones_on(scene) )
            td_scene_emit_zone(
                scene,
                zone->changed ? TORIDRAW_EVENT_ZONE_DROP : TORIDRAW_EVENT_ZONE_UNBIND,
                zone->x,
                zone->z,
                zone->tag,
                0);
    }
    for( ; count > 0 && zone->freed < zone->count; count--, zone->freed++ )
        td_zone_free_element(scene, zone, zone->elements[zone->freed]);
    if( zone->freed < zone->count )
        return false;
    TORIDRAW_FREE(zone->elements);
    TORIDRAW_FREE(zone->names);
    zone->elements = NULL;
    zone->names = NULL;
    zone->live = false;
    scene->zones_live--;
    if( (int)(zone - scene->zones) < scene->zones_free )
        scene->zones_free = (int)(zone - scene->zones);
    return true;
}

/* A view's static world goes whole. */
static void
td_zones_free_all(
    struct ToriDraw_Scene* scene,
    int view)
{
    for( int i = 0; i < scene->zones_count; i++ )
        if( scene->zones[i].live && scene->zones[i].view == view )
            (void)ToriDraw_SceneZoneFree(scene, td_zone_id(scene, &scene->zones[i]), INT32_MAX);
}

/* ---- a build in place ----------------------------------------------------- */

void
ToriDraw_SceneWorldBegin(struct ToriDraw_Scene* scene)
{
    assert(scene);
    assert(!scene->world_building);
    /* Its pool was cleared: another window's would be drawn from this one's
     * base. */
    assert(scene->zones_live == 0);
    scene->world_building = true;
}

/* The window's zone `element` is of, by where it is: one that reaches out of the
 * window, the nearest. */
static int
td_zone_place_of(
    struct ToriDraw_SceneElement const* element,
    int side)
{
    int x = element->world_position.x >> 10;
    int z = element->world_position.z >> 10;

    _Static_assert(TORIDRAW_ZONE_UNITS == 1 << 10, "a zone is so many units");
    x = x < 0 ? 0 : x >= side ? side - 1 : x;
    z = z < 0 ? 0 : z >= side ? side - 1 : z;
    return x + z * side;
}

static bool
td_zone_takes(struct ToriDraw_SceneElement const* element)
{
    return element && element->pool == TORIDRAW_SCENE_POOL_STATIC && !element->dynamic &&
           !element->zone_plus1;
}

void
ToriDraw_SceneWorldEnd(struct ToriDraw_Scene* scene)
{
    struct ToriDraw_ZoneWindow const window = scene->zone_window_live;
    int const side = (window.size_tiles + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    int const places = side * side;
    int* counts;
    ToriDraw_ZoneId* zones;

    assert(scene);
    assert(scene->world_building);
    assert(window.set);
    scene->world_building = false;
    counts = (int*)TORIDRAW_CALLOC((size_t)places, sizeof(*counts));
    zones = (ToriDraw_ZoneId*)TORIDRAW_CALLOC((size_t)places, sizeof(*zones));
    assert(counts);
    assert(zones);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
        if( td_zone_takes(td_scene_element_ptr(scene, id)) )
            counts[td_zone_place_of(td_scene_element_ptr(scene, id), side)]++;
    for( int i = 0; i < places; i++ )
        zones[i] = ToriDraw_SceneZoneNew(
            scene,
            0,
            window.base_tile_x / TORIDRAW_ZONE_TILES + i % side,
            window.base_tile_z / TORIDRAW_ZONE_TILES + i / side,
            counts[i]);
    ToriDraw_SceneZonesPresent(scene, 0, window.base_tile_x, window.base_tile_z, window.size_tiles);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement* const element = td_scene_element_ptr(scene, id);

        if( !td_zone_takes(element) )
            continue;
        td_zone_member_add(
            scene, td_zone_named(scene, zones[td_zone_place_of(element, side)]), id, 0u);
        element->world_position.x += scene->zone_base[0].x;
        element->world_position.z += scene->zone_base[0].z;
        td_anim_list_note(scene, id);
    }
    for( int i = 0; i < places; i++ )
    {
        ToriDraw_SceneZoneLanded(scene, zones[i], 0u);
        if( !scene->zones_told )
            ToriDraw_SceneZoneShow(scene, zones[i], TORIDRAW_ZONE_ID_NONE);
    }
    TORIDRAW_FREE(counts);
    TORIDRAW_FREE(zones);
}

void
ToriDraw_SceneSetZonesTold(
    struct ToriDraw_Scene* scene,
    bool told)
{
    assert(scene);
    scene->zones_told = told;
}

ToriDraw_ZoneId
ToriDraw_SceneZoneAt(
    struct ToriDraw_Scene const* scene,
    int zone_x,
    int zone_z)
{
    assert(scene);
    for( int i = 0; i < scene->zones_count; i++ )
        if( scene->zones[i].live && scene->zones[i].x == zone_x && scene->zones[i].z == zone_z )
            return td_zone_id(scene, &scene->zones[i]);
    return TORIDRAW_ZONE_ID_NONE;
}
