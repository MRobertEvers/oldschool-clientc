#include "maploading/map_loading.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

enum
{
    STEP_MS = 20,
    LATE_SECONDS = 10
};

/* What was asked for last. */
enum MapStage
{
    STAGE_NONE, /* nothing is being loaded */
    STAGE_WANTED,
    STAGE_REGION,
    STAGE_COMPARE,
    STAGE_INSTALL,
    STAGE_ZONES /* it is the map in use */
};

static struct MapView*
view_of(
    struct MapLoading const* m,
    int view)
{
    assert(m);
    assert(view >= 0);
    assert(view < MAP_VIEWS_MAX);
    return (struct MapView*)&m->views[view];
}

/* ---- zones ---- */

/* Of the map in use. -1: it is not in it. */
static int
zone_at(
    struct MapView const* v,
    int zone_x,
    int zone_z)
{
    int const x = zone_x - v->window.base_x;
    int const z = zone_z - v->window.base_z;

    return !v->zones || x < 0 || z < 0 || x >= v->window.side || z >= v->window.side
               ? -1
               : x + z * v->window.side;
}

/* Which sides of the map it is at. */
static uint8_t
edges_of(
    struct MapWindow const* window,
    int zone)
{
    int const x = zone % window->side;
    int const z = zone / window->side;
    int const last = window->side - 1;

    return (uint8_t)((x == 0) | (x == last) << 1 | (z == 0) << 2 | (z == last) << 3);
}

/* It is from the edge of the old map, and what comes behind it is in this one. */
static bool
is_cut_off(
    struct MapView const* v,
    int zone)
{
    return v->zones[zone].shown == MAP_ZONE_SHOWS_OLD &&
           (v->zones[zone].edges & ~edges_of(&v->window, zone));
}

/* What is made for it would not meet what is shown beside it. */
static bool
is_at_seam(
    struct MapView const* v,
    int zone)
{
    int const x = v->window.base_x + zone % v->window.side;
    int const z = v->window.base_z + zone / v->window.side;

    if( v->zones[zone].shown != MAP_ZONE_NOT_SHOWN )
        return is_cut_off(v, zone);
    for( int i = 0; i < 9; i++ )
    {
        int const beside = zone_at(v, x + i % 3 - 1, z + i / 3 - 1);

        if( beside >= 0 && is_cut_off(v, beside) )
            return true;
    }
    return false;
}

/* The nine round the player, who is on the map in use, or round the middle. Until the new map is
 * installed, those of the old one: round where he will be, which after a teleport is outside it. */
static bool
are_near_shown(
    struct MapView const* v,
    int view,
    struct MapPlayer player,
    bool is_installed)
{
    struct MapWindow const* const window = is_installed ? &v->window : &v->wanted;
    int x = window->middle_x;
    int z = window->middle_z;

    if( is_installed && player.view < 0 )
        return true;
    if( player.view == view )
    {
        x = v->window.base_x + (player.x >> 3);
        z = v->window.base_z + (player.z >> 3);
    }
    for( int i = 0; i < 9; i++ )
    {
        int const zone = zone_at(v, x + i % 3 - 1, z + i / 3 - 1);

        /* Beyond the edge of the new one there is nothing to wait for. */
        if( zone < 0 ? !is_installed : v->zones[zone].shown == MAP_ZONE_NOT_SHOWN )
            return false;
    }
    return true;
}

/* ---- begun and ended ---- */

void
MapLoading_Init(
    struct MapLoading* m,
    size_t packet_size)
{
    assert(m);
    assert(packet_size > 0);
    memset(m, 0, sizeof(*m));
    m->packet_size = packet_size;
}

void
MapLoading_Clear(struct MapLoading* m)
{
    assert(m);
    for( int view = 0; view < MAP_VIEWS_MAX; view++ )
        MapLoading_ForgetView(m, view);
    assert(m->packet_count == 0);
}

void
MapLoading_WantMap(
    struct MapLoading* m,
    int view,
    struct MapWindow const* window,
    uint64_t step)
{
    struct MapView* const v = view_of(m, view);

    assert(window);
    assert(window->side > 0);
    assert(v->stage == STAGE_NONE);
    v->is_wanted = true;
    v->wanted = *window;
    v->stage = STAGE_WANTED;
    v->number = m->maps++;
    v->wanted_at = step;
    v->next = 0;
    v->asked = 0;
    v->seams_made = false;
    v->near_shown = false;
    MapLoading_DropPackets(m, view);
}

void
MapLoading_StopLoading(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = view_of(m, view);

    v->stage = STAGE_NONE;
    ToriMem_Free(ToriMem_Scene(), v->wanted_zones);
    v->wanted_zones = NULL;
}

void
MapLoading_ForgetZones(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = view_of(m, view);

    assert(v->stage != STAGE_ZONES);
    ToriMem_Free(ToriMem_Scene(), v->zones);
    v->zones = NULL;
}

void
MapLoading_ForgetView(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = view_of(m, view);

    assert(v->stage == STAGE_NONE);
    MapLoading_ForgetZones(m, view);
    v->is_wanted = false;
    MapLoading_DropPackets(m, view);
}

/* ---- what is next ---- */

/* A zone that is made and may be shown. -1: there is none. */
static int
next_to_show(struct MapView* v)
{
    int const zones = v->window.side * v->window.side;

    for( ; v->next < zones; v->next++ )
        if( v->zones[v->next].made == MAP_ZONE_MADE && (v->seams_made || !is_at_seam(v, v->next)) )
            return v->next++;
    return -1;
}

/* The nearest to the player that is not shown and not asked for yet. -1: there is none. */
static int
next_to_make(
    struct MapView const* v,
    int view,
    struct MapPlayer player)
{
    int const side = v->window.side;
    int const x = player.view == view ? player.x : side * 4;
    int const z = player.view == view ? player.z : side * 4;
    int nearest = 0;
    int best = -1;

    for( int zone = 0; zone < side * side; zone++ )
    {
        int const dx = zone % side * 8 + 4 - x;
        int const dz = zone / side * 8 + 4 - z;

        if( v->zones[zone].made != MAP_ZONE_NOT_ASKED || v->zones[zone].shown == MAP_ZONE_SHOWN ||
            (best >= 0 && dx * dx + dz * dz >= nearest) )
            continue;
        nearest = dx * dx + dz * dz;
        best = zone;
    }
    return best;
}

static bool
next_of_zones(
    struct MapView* v,
    int view,
    struct MapPlayer player,
    int zones_most,
    struct MapRequest* request)
{
    if( (request->zone = next_to_show(v)) >= 0 )
    {
        request->kind = MAP_SHOW_ZONE;
        v->zones[request->zone] = (struct MapZone){
            .shown = MAP_ZONE_SHOWN,
            .made = MAP_ZONE_ASKED,
            .edges = edges_of(&v->window, request->zone),
        };
        return true;
    }
    if( v->asked < zones_most && (request->zone = next_to_make(v, view, player)) >= 0 )
    {
        request->kind = MAP_MAKE_ZONE;
        v->zones[request->zone].made = MAP_ZONE_ASKED;
        v->asked++;
        return true;
    }
    if( v->near_shown || !are_near_shown(v, view, player, true) )
        return false;
    request->kind = MAP_NEAR_SHOWN;
    v->near_shown = v->was_near = true;
    return true;
}

bool
MapLoading_NextRequest(
    struct MapLoading* m,
    int view,
    struct MapPlayer player,
    int zones_most,
    struct MapRequest* request)
{
    struct MapView* const v = view_of(m, view);

    assert(request);
    assert(zones_most > 0);
    *request = (struct MapRequest){ .map = v->number };
    switch( v->stage )
    {
    case STAGE_WANTED:
        request->kind = MAP_MAKE_REGION;
        v->stage = STAGE_REGION;
        return true;
    case STAGE_COMPARE:
        request->kind = MAP_COMPARE_ZONES;
        request->zone = v->next;
        v->next += v->wanted.side;
        if( request->zone < v->wanted.side * v->wanted.side )
            return true;
        request->kind = MAP_INSTALL;
        v->stage = STAGE_INSTALL;
        return true;
    case STAGE_ZONES:
        return next_of_zones(v, view, player, zones_most, request);
    default:
        return false;
    }
}

/* ---- the answers ---- */

void
MapLoading_SetRegionMade(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = view_of(m, view);

    assert(v->stage == STAGE_REGION);
    v->wanted_zones = ToriMem_Calloc(
        ToriMem_Scene(), (size_t)(v->wanted.side * v->wanted.side), sizeof(*v->wanted_zones));
    assert(v->wanted_zones);
    v->stage = STAGE_COMPARE;
}

void
MapLoading_KeepZone(
    struct MapLoading* m,
    int view,
    int zone,
    bool all)
{
    struct MapView* const v = view_of(m, view);
    int const side = v->wanted.side;
    int old;
    bool is_whole;

    assert(v->stage == STAGE_COMPARE);
    assert(zone >= 0);
    assert(zone < side * side);
    old = zone_at(v, v->wanted.base_x + zone % side, v->wanted.base_z + zone / side);
    assert(old >= 0);
    assert(v->zones[old].shown != MAP_ZONE_NOT_SHOWN);
    is_whole = v->zones[old].shown == MAP_ZONE_SHOWN &&
               !(v->zones[old].edges & ~edges_of(&v->wanted, zone));
    v->wanted_zones[zone].shown = all && is_whole ? MAP_ZONE_SHOWN : MAP_ZONE_SHOWS_OLD;
    v->wanted_zones[zone].edges = v->zones[old].edges;
}

void
MapLoading_SetInstalled(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = view_of(m, view);

    assert(v->stage == STAGE_INSTALL);
    ToriMem_Free(ToriMem_Scene(), v->zones);
    v->zones = v->wanted_zones;
    v->window = v->wanted;
    v->in_use = v->number;
    v->was_near = false;
    v->wanted_zones = NULL;
    v->is_wanted = false;
    v->next = v->window.side * v->window.side; /* none is made yet */
    v->stage = STAGE_ZONES;
}

void
MapLoading_SetZoneMade(
    struct MapLoading* m,
    int view,
    int zone)
{
    struct MapView* const v = view_of(m, view);

    assert(v->stage == STAGE_ZONES);
    assert(zone >= 0);
    assert(zone < v->window.side * v->window.side);
    assert(v->zones[zone].made == MAP_ZONE_ASKED);
    assert(v->zones[zone].shown != MAP_ZONE_SHOWN);
    v->zones[zone].made = MAP_ZONE_MADE;
    v->asked--;
    v->next = 0;
    v->seams_made = true;
    for( int i = 0; i < v->window.side * v->window.side; i++ )
        if( v->zones[i].made != MAP_ZONE_MADE && is_cut_off(v, i) )
            v->seams_made = false;
}

/* ---- asked ---- */

bool
MapLoading_IsZoneShown(
    struct MapLoading const* m,
    int view,
    int zone)
{
    struct MapView const* const v = view_of(m, view);

    assert(v->zones);
    assert(zone >= 0);
    assert(zone < v->window.side * v->window.side);
    return v->zones[zone].shown != MAP_ZONE_NOT_SHOWN;
}

bool
MapLoading_IsNearAwaited(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player)
{
    struct MapView const* const v = view_of(m, view);

    return v->zones && !v->was_near && !are_near_shown(v, view, player, true);
}

bool
MapLoading_WillAwaitNear(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player)
{
    struct MapView const* const v = view_of(m, view);

    return v->is_wanted && !are_near_shown(v, view, player, false);
}

bool
MapLoading_IsNearLate(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player,
    uint64_t step,
    int most_ms)
{
    struct MapView const* const v = view_of(m, view);

    return v->stage != STAGE_NONE && !v->near_shown &&
           (step - v->wanted_at) * STEP_MS > (uint64_t)most_ms &&
           !are_near_shown(v, view, player, v->stage == STAGE_ZONES);
}

bool
MapLoading_NextLateMap(
    struct MapLoading const* m,
    uint64_t step,
    struct LateMap* late)
{
    assert(m);
    assert(late);
    while( ++late->view < MAP_VIEWS_MAX )
    {
        struct MapView const* const v = &m->views[late->view];

        if( v->stage == STAGE_NONE || (step - v->wanted_at) * STEP_MS != LATE_SECONDS * 1000 )
            continue;
        late->is_installed = v->stage == STAGE_ZONES;
        late->window = late->is_installed ? v->window : v->wanted;
        late->seconds = LATE_SECONDS;
        return true;
    }
    return false;
}
