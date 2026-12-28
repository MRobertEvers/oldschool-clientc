/*
 * The zones of view 0's static world, by version (toridraw_scene_zones.h).
 * Included by toridraw_scene.c, whose events and elements it uses.
 */

#include "toridraw_scene_zones.h"

/* An id is a slot and which use of the slot it is. */
#define TD_ZONE_SLOT_BITS 14
#define TD_ZONE_SLOTS (1 << TD_ZONE_SLOT_BITS)
#define TD_ZONE_SERIAL_MASK ((1u << (32 - TD_ZONE_SLOT_BITS)) - 1u)

struct ToriDraw_SceneZoneMember
{
    int element;
    uint32_t name;
};

struct ToriDraw_SceneZone
{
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
    struct ToriDraw_SceneZoneMember* members;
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
    int zone_x,
    int zone_z,
    int count)
{
    struct ToriDraw_SceneZone* zone;
    uint32_t serial;
    int slot;

    assert(scene);
    assert(count >= 0);
    /* It may move the table. */
    slot = td_zone_slot_take(scene);
    zone = &scene->zones[slot];
    serial = (zone->serial + 1u) & TD_ZONE_SERIAL_MASK;
    memset(zone, 0, sizeof(*zone));
    zone->serial = serial ? serial : 1u;
    zone->x = zone_x;
    zone->z = zone_z;
    zone->live = true;
    zone->cap = count;
    if( count > 0 )
    {
        zone->members = (struct ToriDraw_SceneZoneMember*)TORIDRAW_MALLOC(
            (size_t)count * sizeof(*zone->members));
        assert(zone->members);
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
    zone->members[zone->count].element = element_id;
    zone->members[zone->count].name = name;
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
    int const element_id = td_scene_allocate_element_id(scene, TORIDRAW_SCENE_POOL_STATIC);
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
    return zone->members[at].element;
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
    return zone->members[at].name;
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
            td_scene_element_ptr(scene, zone->members[i].element);
        int at = zone->members[i].name ? from : other->count;

        while( at < other->count && other->members[at].name != zone->members[i].name )
            at++;
        element->stand = at < other->count ? other->members[at].element : -1;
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
        if( td_scene_element_ptr(scene, later->members[i].element)->stand ==
            ToriDraw_ElementIndexOfRaw(element_id) )
            return later->members[i].element;
    return element_id;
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
        int const id = zone->members[i].element;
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
        int const id = zone->members[i].element;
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

/* The renderer is told of a landed zone. */
static void
td_zone_send(
    struct ToriDraw_Scene* scene,
    struct ToriDraw_SceneZone* zone,
    uint32_t held)
{
    assert(zone->landed);
    if( !td_scene_zones_on(scene) )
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
            scene, td_scene_element_ptr(scene, zone->members[i].element), zone->members[i].element);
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
    int base_tile_x,
    int base_tile_z,
    int size_tiles)
{
    assert(scene);
    ToriDraw_SceneSetZoneWindow(scene, base_tile_x, base_tile_z, size_tiles);
    scene->zone_base_x = base_tile_x * (TORIDRAW_ZONE_UNITS / TORIDRAW_ZONE_TILES);
    scene->zone_base_z = base_tile_z * (TORIDRAW_ZONE_UNITS / TORIDRAW_ZONE_TILES);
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
        td_anim_list_note(scene, zone->members[i].element);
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

void
ToriDraw_SceneZoneChange(
    struct ToriDraw_Scene* scene,
    ToriDraw_ZoneId id)
{
    td_zone_named(scene, id)->changed = true;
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
    td_zone_of_element(scene, element)->changed = true;
}

/* A record of the zone sent under `tag` is not what was sent. */
static void
td_zone_changed_by_tag(
    struct ToriDraw_Scene* scene,
    uint32_t tag)
{
    for( int i = 0; i < scene->zones_count; i++ )
        if( scene->zones[i].live && scene->zones[i].tag == tag )
            scene->zones[i].changed = true;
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
    zone->changed = true;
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
        td_zone_free_element(scene, zone, zone->members[zone->freed].element);
    if( zone->freed < zone->count )
        return false;
    TORIDRAW_FREE(zone->members);
    zone->members = NULL;
    zone->live = false;
    scene->zones_live--;
    if( (int)(zone - scene->zones) < scene->zones_free )
        scene->zones_free = (int)(zone - scene->zones);
    return true;
}

/* View 0's static world goes whole. */
static void
td_zones_free_all(struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < scene->zones_count; i++ )
        if( scene->zones[i].live )
            (void)ToriDraw_SceneZoneFree(scene, td_zone_id(scene, &scene->zones[i]), INT32_MAX);
}
