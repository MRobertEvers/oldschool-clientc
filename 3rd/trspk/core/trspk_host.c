#include "trspk_host.h"

#include "toridraw_scene.h"
#include "trspk_bake.h"

#include <assert.h>
#include <stddef.h>

/* The zone meant, its bake in *out_bake; TRSPK_ZONE_CAP: no renderer has it. */
static uint32_t
trspk_host_find(
    int zone_x,
    int zone_z,
    uint32_t tag,
    struct TRSPK_Bake** out_bake)
{
    *out_bake = trspk_bake_host_active();
    return *out_bake ? trspk_zone_named((*out_bake)->zones, zone_x, zone_z, tag) : TRSPK_ZONE_CAP;
}

/* The zone whose part is next. */
static uint32_t
trspk_host_cut(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part,
    struct TRSPK_Bake** out_bake)
{
    uint32_t const z = trspk_host_find(zone_x, zone_z, tag, out_bake);
    struct TRSPK_Zone* zone;
    assert(z < TRSPK_ZONE_CAP);
    zone = &(*out_bake)->zones->zones[z];
    assert(zone->state == TRSPK_ZONE_WAITING);
    assert(part >= 0);
    assert((uint32_t)part == zone->parts_up);
    (void)part;
    return z;
}

bool
trspk_host_streams(void)
{
    return trspk_bake_host_active() != NULL;
}

uint32_t
trspk_host_losses(void)
{
    return trspk_bake_host_losses();
}

void
trspk_host_player(
    int zone_x,
    int zone_z)
{
    struct TRSPK_Bake* const bake = trspk_bake_host_active();
    if( !bake )
        return;
    bake->zones->player_said = true;
    bake->zones->player_x = zone_x;
    bake->zones->player_z = zone_z;
}

int
trspk_host_zone_parts(
    int zone_x,
    int zone_z,
    uint32_t tag,
    struct TRSPK_ZonePart const** out_parts)
{
    struct TRSPK_Bake* bake;
    uint32_t const z = trspk_host_find(zone_x, zone_z, tag, &bake);
    struct TRSPK_Zone* zone;
    assert(out_parts);
    *out_parts = NULL;
    if( z == TRSPK_ZONE_CAP || bake->zones->zones[z].state == TRSPK_ZONE_RECEIVING )
        return -1;
    zone = &bake->zones->zones[z];
    *out_parts = zone->part_sizes;
    return (int)zone->part_count;
}

bool
trspk_host_zone_held(
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_Bake* bake;
    uint32_t const z = trspk_host_find(zone_x, zone_z, tag, &bake);
    return z < TRSPK_ZONE_CAP && bake->zones->zones[z].bound &&
           bake->zones->zones[z].state == TRSPK_ZONE_UPLOADED;
}

bool
trspk_host_zone_claim(
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_Bake* const bake = trspk_bake_host_active();
    return bake && trspk_zone_claim(bake, zone_x, zone_z, tag);
}

void
trspk_host_hide_changed(struct ToriDraw_Scene* scene)
{
    struct TRSPK_Bake* const bake = trspk_bake_host_active();
    struct ToriDraw_EventQueue const* waiting;
    assert(scene);
    assert(bake);
    waiting = ToriDraw_SceneEvents(scene);
    for( int i = 0; i < waiting->count; i++ )
    {
        enum ToriDraw_EventKind const kind = waiting->events[i].kind;
        if( kind == TORIDRAW_EVENT_MODEL_UNLOAD || kind == TORIDRAW_EVENT_MODEL_LOAD )
            trspk_zone_hide(bake, waiting->events[i].element_id);
    }
}

void
trspk_host_zone_bake(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part,
    uint32_t from,
    uint32_t amount)
{
    struct TRSPK_Bake* bake;
    uint32_t const z = trspk_host_cut(zone_x, zone_z, tag, part, &bake);
    if( from == 0u )
        trspk_bake_part_start(bake, z, (uint32_t)part);
    /* One part at a time, to its send. */
    assert(bake->zones->baking == z);
    assert(bake->zones->baking_part == (uint32_t)part);
    trspk_bake_part_records(bake, from + amount);
}

bool
trspk_host_zone_buffer(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part)
{
    struct TRSPK_Bake* bake;
    uint32_t const z = trspk_host_cut(zone_x, zone_z, tag, part, &bake);
    assert(bake->zones->baking == z);
    (void)z;
    return trspk_bake_part_buffer(bake);
}

bool
trspk_host_zone_send(
    int zone_x,
    int zone_z,
    uint32_t tag,
    int part)
{
    struct TRSPK_Bake* bake;
    uint32_t const z = trspk_host_cut(zone_x, zone_z, tag, part, &bake);
    assert(bake->zones->baking == z);
    (void)z;
    return trspk_bake_part_send(bake);
}
