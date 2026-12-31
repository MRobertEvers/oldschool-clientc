#include "maploading/map_loading.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

enum
{
    STEP_MS = 20,
    LATE_MAP_SECONDS = 10
};

/* What was asked for last. */
enum MapStage
{
    STAGE_NONE, /* nothing is being loaded */
    STAGE_REQUESTED,
    STAGE_RECORDS,
    STAGE_RECORDS_READ,
    STAGE_PREVIOUS_RELEASED,
    STAGE_BUILD_REGION,
    STAGE_COMPARE_ZONES,
    STAGE_INSTALL,
    STAGE_BUILD_ZONES /* it is the map in use */
};

static struct MapView*
get_view(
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
find_zone_index(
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
find_map_edges(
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
is_outdated_edge_zone(
    struct MapView const* v,
    int zone)
{
    return v->zones[zone].shown == MAP_ZONE_SHOWS_PREVIOUS_MAP &&
           (v->zones[zone].edges & ~find_map_edges(&v->window, zone));
}

/* What is made for it would not meet what is shown beside it. */
static bool
is_beside_outdated_zone(
    struct MapView const* v,
    int zone)
{
    int const x = v->window.base_x + zone % v->window.side;
    int const z = v->window.base_z + zone / v->window.side;

    if( v->zones[zone].shown != MAP_ZONE_NOT_SHOWN )
        return is_outdated_edge_zone(v, zone);
    for( int i = 0; i < 9; i++ )
    {
        int const beside = find_zone_index(v, x + i % 3 - 1, z + i / 3 - 1);

        if( beside >= 0 && is_outdated_edge_zone(v, beside) )
            return true;
    }
    return false;
}

/* The nine round the player, who is on the map in use, or round the middle. Until the new map is
 * installed, those of the old one: round where he will be, which after a teleport is outside it. */
static bool
are_zones_around_player_shown(
    struct MapView const* v,
    int view,
    struct MapPlayer player,
    bool is_installed)
{
    struct MapWindow const* const window = is_installed ? &v->window : &v->requested;
    int x = window->center_x;
    int z = window->center_z;

    if( is_installed && player.view < 0 )
        return true;
    if( player.view == view )
    {
        x = v->window.base_x + (player.x >> 3);
        z = v->window.base_z + (player.z >> 3);
    }
    for( int i = 0; i < 9; i++ )
    {
        int const zone = find_zone_index(v, x + i % 3 - 1, z + i / 3 - 1);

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
MapLoading_Reset(struct MapLoading* m)
{
    assert(m);
    for( int view = 0; view < MAP_VIEWS_MAX; view++ )
        MapLoading_RemoveView(m, view);
    assert(m->packet_count == 0);
}

void
MapLoading_RequestMap(
    struct MapLoading* m,
    int view,
    struct MapWindow const* window,
    uint64_t step)
{
    struct MapView* const v = get_view(m, view);

    assert(window);
    assert(window->side > 0);
    assert(v->stage == STAGE_NONE);
    v->is_requested = true;
    v->requested = *window;
    v->stage = STAGE_REQUESTED;
    v->request_number = m->map_count++;
    v->requested_step = step;
    v->next_zone = 0;
    v->zones_building = 0;
    v->edges_built = false;
    v->player_area_shown = false;
    v->releases_previous_first = false;
    MapLoading_DropOutsidePackets(m, view);
}

void
MapLoading_ReleasePreviousMapFirst(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage == STAGE_REQUESTED);
    v->releases_previous_first = true;
}

void
MapLoading_StopLoading(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    v->stage = STAGE_NONE;
    ToriMem_Free(ToriMem_Scene(), v->requested_zones);
    v->requested_zones = NULL;
}

void
MapLoading_ClearZones(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage != STAGE_BUILD_ZONES);
    ToriMem_Free(ToriMem_Scene(), v->zones);
    v->zones = NULL;
}

void
MapLoading_RemoveView(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage == STAGE_NONE);
    MapLoading_ClearZones(m, view);
    v->is_requested = false;
    MapLoading_DropOutsidePackets(m, view);
}

/* ---- what is next ---- */

/* A zone that is made and may be shown. -1: there is none. */
static int
find_zone_to_show(struct MapView* v)
{
    int const zones = v->window.side * v->window.side;

    for( ; v->next_zone < zones; v->next_zone++ )
        if( v->zones[v->next_zone].build_state == MAP_ZONE_BUILT &&
            (v->edges_built || !is_beside_outdated_zone(v, v->next_zone)) )
            return v->next_zone++;
    return -1;
}

/* The nearest to the player that is not shown and not asked for yet. -1: there is none. */
static int
find_zone_to_build(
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

        if( v->zones[zone].build_state != MAP_ZONE_NOT_REQUESTED ||
            v->zones[zone].shown == MAP_ZONE_SHOWN || (best >= 0 && dx * dx + dz * dz >= nearest) )
            continue;
        nearest = dx * dx + dz * dz;
        best = zone;
    }
    return best;
}

static bool
next_zone_request(
    struct MapView* v,
    int view,
    struct MapPlayer player,
    int zones_most,
    struct MapRequest* request)
{
    if( (request->zone = find_zone_to_show(v)) >= 0 )
    {
        request->kind = MAP_SHOW_ZONE;
        v->zones[request->zone] = (struct MapZone){
            .shown = MAP_ZONE_SHOWN,
            .build_state = MAP_ZONE_REQUESTED,
            .edges = find_map_edges(&v->window, request->zone),
        };
        return true;
    }
    if( v->zones_building < zones_most &&
        (request->zone = find_zone_to_build(v, view, player)) >= 0 )
    {
        request->kind = MAP_BUILD_ZONE;
        v->zones[request->zone].build_state = MAP_ZONE_REQUESTED;
        v->zones_building++;
        return true;
    }
    if( v->player_area_shown || !are_zones_around_player_shown(v, view, player, true) )
        return false;
    request->kind = MAP_PLAYER_AREA_SHOWN;
    v->player_area_shown = v->player_area_was_shown = true;
    return true;
}

static bool
is_any_shown(struct MapView const* v)
{
    for( int i = 0; v->zones && i < v->window.side * v->window.side; i++ )
        if( v->zones[i].shown != MAP_ZONE_NOT_SHOWN )
            return true;
    return false;
}

static void
hide_all_zones(struct MapView* v)
{
    memset(v->zones, 0, (size_t)(v->window.side * v->window.side) * sizeof(*v->zones));
    v->player_area_was_shown = false;
}

bool
MapLoading_NextRequest(
    struct MapLoading* m,
    int view,
    struct MapPlayer player,
    int zones_most,
    struct MapRequest* request)
{
    struct MapView* const v = get_view(m, view);

    assert(request);
    assert(zones_most > 0);
    *request = (struct MapRequest){ .map = v->request_number };
    switch( v->stage )
    {
    case STAGE_REQUESTED:
        if( v->releases_previous_first && is_any_shown(v) )
        {
            request->kind = MAP_READ_RECORDS;
            v->stage = STAGE_RECORDS;
            return true;
        }
        request->kind = MAP_BUILD_REGION;
        v->stage = STAGE_BUILD_REGION;
        return true;
    case STAGE_RECORDS_READ:
        request->kind = MAP_RELEASE_PREVIOUS_ZONES;
        hide_all_zones(v);
        v->stage = STAGE_PREVIOUS_RELEASED;
        return true;
    case STAGE_PREVIOUS_RELEASED:
        request->kind = MAP_BUILD_REGION;
        v->stage = STAGE_BUILD_REGION;
        return true;
    case STAGE_COMPARE_ZONES:
        request->kind = MAP_COMPARE_ZONES;
        request->zone = v->next_zone;
        v->next_zone += v->requested.side;
        if( request->zone < v->requested.side * v->requested.side )
            return true;
        request->kind = MAP_INSTALL;
        v->stage = STAGE_INSTALL;
        return true;
    case STAGE_BUILD_ZONES:
        return next_zone_request(v, view, player, zones_most, request);
    default:
        return false;
    }
}

/* ---- the answers ---- */

void
MapLoading_SetRecordsRead(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage == STAGE_RECORDS);
    v->stage = STAGE_RECORDS_READ;
}

void
MapLoading_SetRegionBuilt(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage == STAGE_BUILD_REGION);
    v->requested_zones = ToriMem_Calloc(
        ToriMem_Scene(),
        (size_t)(v->requested.side * v->requested.side),
        sizeof(*v->requested_zones));
    assert(v->requested_zones);
    v->stage = STAGE_COMPARE_ZONES;
}

void
MapLoading_ReuseZone(
    struct MapLoading* m,
    int view,
    int zone,
    bool all)
{
    struct MapView* const v = get_view(m, view);
    int const side = v->requested.side;
    int old;
    bool is_whole;

    assert(v->stage == STAGE_COMPARE_ZONES);
    assert(zone >= 0);
    assert(zone < side * side);
    old = find_zone_index(v, v->requested.base_x + zone % side, v->requested.base_z + zone / side);
    assert(old >= 0);
    assert(v->zones[old].shown != MAP_ZONE_NOT_SHOWN);
    is_whole = v->zones[old].shown == MAP_ZONE_SHOWN &&
               !(v->zones[old].edges & ~find_map_edges(&v->requested, zone));
    v->requested_zones[zone].shown = all && is_whole ? MAP_ZONE_SHOWN : MAP_ZONE_SHOWS_PREVIOUS_MAP;
    v->requested_zones[zone].edges = v->zones[old].edges;
}

void
MapLoading_SetInstalled(
    struct MapLoading* m,
    int view)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage == STAGE_INSTALL);
    ToriMem_Free(ToriMem_Scene(), v->zones);
    v->zones = v->requested_zones;
    v->window = v->requested;
    v->current_number = v->request_number;
    v->player_area_was_shown = false;
    v->requested_zones = NULL;
    v->is_requested = false;
    v->next_zone = v->window.side * v->window.side; /* none is made yet */
    v->stage = STAGE_BUILD_ZONES;
}

void
MapLoading_SetZoneBuilt(
    struct MapLoading* m,
    int view,
    int zone)
{
    struct MapView* const v = get_view(m, view);

    assert(v->stage == STAGE_BUILD_ZONES);
    assert(zone >= 0);
    assert(zone < v->window.side * v->window.side);
    assert(v->zones[zone].build_state == MAP_ZONE_REQUESTED);
    assert(v->zones[zone].shown != MAP_ZONE_SHOWN);
    v->zones[zone].build_state = MAP_ZONE_BUILT;
    v->zones_building--;
    v->next_zone = 0;
    v->edges_built = true;
    for( int i = 0; i < v->window.side * v->window.side; i++ )
        if( v->zones[i].build_state != MAP_ZONE_BUILT && is_outdated_edge_zone(v, i) )
            v->edges_built = false;
}

/* ---- asked ---- */

bool
MapLoading_IsZoneShown(
    struct MapLoading const* m,
    int view,
    int zone)
{
    struct MapView const* const v = get_view(m, view);

    assert(v->zones);
    assert(zone >= 0);
    assert(zone < v->window.side * v->window.side);
    return v->zones[zone].shown != MAP_ZONE_NOT_SHOWN;
}

bool
MapLoading_IsPlayerAreaPending(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player)
{
    struct MapView const* const v = get_view(m, view);

    return v->zones && !v->player_area_was_shown &&
           !are_zones_around_player_shown(v, view, player, true);
}

bool
MapLoading_WouldPlayerAreaBePending(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player)
{
    struct MapView const* const v = get_view(m, view);

    return v->is_requested &&
           (v->releases_previous_first || !are_zones_around_player_shown(v, view, player, false));
}

bool
MapLoading_IsPlayerAreaLate(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player,
    uint64_t step,
    int most_ms)
{
    struct MapView const* const v = get_view(m, view);

    return v->stage != STAGE_NONE && !v->player_area_shown &&
           (step - v->requested_step) * STEP_MS > (uint64_t)most_ms &&
           !are_zones_around_player_shown(v, view, player, v->stage == STAGE_BUILD_ZONES);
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

        if( v->stage == STAGE_NONE ||
            (step - v->requested_step) * STEP_MS != LATE_MAP_SECONDS * 1000 )
            continue;
        late->is_installed = v->stage == STAGE_BUILD_ZONES;
        late->window = late->is_installed ? v->window : v->requested;
        late->seconds = LATE_MAP_SECONDS;
        return true;
    }
    return false;
}
