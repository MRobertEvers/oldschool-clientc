/*
 * The loading of maps by itself: no GameCore, no World, no Scene, no cache. This test does what it
 * asks for, as the WorldWindow Task does, and knows of a zone its number alone. It is linked with
 * maploading/ and ToriMem.
 */
#include "maploading/map_loading.h"
#include "mem/torirs_mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

enum
{
    SIDE = 13,
    ZONES = SIDE * SIDE,
    BIG_MAP = 0,
    DECK = 5,
    AHEAD = 12
};

static struct MapLoading g_maps;
static struct MapPlayer const k_nobody = { .view = -1 };

/* One that loads: the requests since the last answer, and what is being made. */
struct Loader
{
    int view;
    int zones_most;
    struct MapPlayer player;
    int making[ZONES]; /* the oldest first */
    int making_count;
    int kept;         /* zones that are kept */
    int redone;       /* of those: made again */
    int shown[ZONES]; /* in their order */
    int shown_count;
    bool region;
    bool install;
    bool near_shown;
    /* The zones that are other ones in the new map. NULL: none is. */
    bool const* other;
};

static struct MapWindow
window_round(
    int x,
    int z,
    int side)
{
    return (struct MapWindow){ x - side / 2, z - side / 2, side, x, z };
}

/* The zone of the map in use, -1: it has it not. */
static int
zone_in_use(
    int view,
    int x,
    int z)
{
    struct MapView const* const v = &g_maps.views[view];

    x -= v->window.base_x;
    z -= v->window.base_z;
    return !v->zones || x < 0 || z < 0 || x >= v->window.side || z >= v->window.side
               ? -1
               : x + z * v->window.side;
}

static void
compare_row(
    struct Loader* l,
    int first)
{
    struct MapWindow const* const wanted = &g_maps.views[l->view].requested;

    for( int zone = first; zone < first + wanted->side; zone++ )
    {
        int const old = zone_in_use(
            l->view, wanted->base_x + zone % wanted->side, wanted->base_z + zone / wanted->side);

        if( old < 0 || !MapLoading_IsZoneShown(&g_maps, l->view, old) ||
            (l->other && l->other[zone]) )
            continue;
        MapLoading_ReuseZone(&g_maps, l->view, zone, true);
        l->kept++;
        l->redone +=
            g_maps.views[l->view].requested_zones[zone].shown == MAP_ZONE_SHOWS_PREVIOUS_MAP;
    }
}

/* All that is asked for now. */
static void
take_requests(struct Loader* l)
{
    struct MapRequest r;

    while( MapLoading_NextRequest(&g_maps, l->view, l->player, l->zones_most, &r) )
    {
        if( r.kind == MAP_BUILD_REGION )
            l->region = true;
        else if( r.kind == MAP_COMPARE_ZONES )
            compare_row(l, r.zone);
        else if( r.kind == MAP_INSTALL )
            l->install = true;
        else if( r.kind == MAP_BUILD_ZONE )
        {
            for( int i = 0; i < l->making_count; i++ )
                CHECK(l->making[i] != r.zone);
            l->making[l->making_count++] = r.zone;
            CHECK(l->making_count <= l->zones_most);
        }
        else if( r.kind == MAP_SHOW_ZONE )
            l->shown[l->shown_count++] = r.zone;
        else
        {
            CHECK(r.kind == MAP_PLAYER_AREA_SHOWN);
            CHECK(!l->near_shown);
            l->near_shown = true;
        }
    }
}

static void
begin(
    struct Loader* l,
    int view,
    struct MapWindow const* window,
    uint64_t step)
{
    *l = (struct Loader){ .view = view, .zones_most = AHEAD, .player = k_nobody };
    MapLoading_RequestMap(&g_maps, view, window, step);
    take_requests(l);
    CHECK(l->region);
    CHECK(!l->install);
}

static void
make_region(struct Loader* l)
{
    MapLoading_SetRegionBuilt(&g_maps, l->view);
    take_requests(l);
    CHECK(l->install);
    CHECK(l->making_count == 0);
}

static void
install(struct Loader* l)
{
    MapLoading_SetInstalled(&g_maps, l->view);
    take_requests(l);
}

static void
make_zone(struct Loader* l)
{
    int const zone = l->making[0];

    CHECK(l->making_count > 0);
    memmove(l->making, l->making + 1, (size_t)--l->making_count * sizeof(l->making[0]));
    MapLoading_SetZoneBuilt(&g_maps, l->view, zone);
    take_requests(l);
}

static int
count_shown(int view)
{
    struct MapView const* const v = &g_maps.views[view];
    int count = 0;

    for( int i = 0; v->zones && i < v->window.side * v->window.side; i++ )
        count += v->zones[i].shown == MAP_ZONE_SHOWN;
    return count;
}

static void
finish(struct Loader* l)
{
    while( l->making_count > 0 )
        make_zone(l);
    CHECK(
        count_shown(l->view) ==
        g_maps.views[l->view].window.side * g_maps.views[l->view].window.side);
    CHECK(l->near_shown);
    MapLoading_StopLoading(&g_maps, l->view);
}

static int
distance(
    int zone,
    int x,
    int z)
{
    int const dx = zone % SIDE * 8 + 4 - x;
    int const dz = zone / SIDE * 8 + 4 - z;

    return dx * dx + dz * dz;
}

/* ---- the first map, and a teleport ---- */

static void
test_first_map(void)
{
    struct MapWindow const window = window_round(400, 400, SIDE);
    struct Loader l;
    int last = 0;

    begin(&l, BIG_MAP, &window, 0);
    make_region(&l);
    CHECK(l.kept == 0);
    l.player = (struct MapPlayer){ BIG_MAP, 50, 53 };
    install(&l);
    CHECK(l.making_count == AHEAD);
    CHECK(!l.near_shown);
    while( l.making_count > 0 )
    {
        int const zone = l.making[0];

        /* Nothing else is shown there, so each is shown as soon as it is made. */
        CHECK(distance(zone, 50, 53) >= last);
        last = distance(zone, 50, 53);
        make_zone(&l);
        CHECK(l.shown[l.shown_count - 1] == zone);
        CHECK(l.near_shown == (l.shown_count >= 9));
    }
    CHECK(l.shown_count == ZONES);
    finish(&l);
    OK("the first map: %d zones, the nearest to the player first, each shown when it is made",
       l.shown_count);
}

static void
test_teleport(void)
{
    struct MapWindow const window = window_round(300, 500, SIDE);
    struct Loader l;

    begin(&l, BIG_MAP, &window, 100);
    CHECK(count_shown(BIG_MAP) == ZONES); /* the old one is drawn */
    make_region(&l);
    CHECK(l.kept == 0);
    CHECK(count_shown(BIG_MAP) == ZONES);
    install(&l);
    CHECK(count_shown(BIG_MAP) == 0);
    /* Without a player, from the middle on. */
    CHECK(l.making[0] == SIDE / 2 * SIDE + SIDE / 2);
    finish(&l);
    CHECK(l.shown_count == ZONES);
    OK("a teleport: nothing of the old map is kept, and that is shown until the new one is in");
}

/* ---- no memory for two maps ---- */

static enum MapRequestKind
next_kind(int view)
{
    struct MapRequest r;

    CHECK(MapLoading_NextRequest(&g_maps, view, k_nobody, 1, &r));
    return r.kind;
}

static void
test_old_map_dropped_first(void)
{
    struct MapWindow const window = window_round(406, 400, SIDE);
    struct Loader l = { .view = BIG_MAP, .zones_most = 1, .player = k_nobody };
    struct MapRequest r;

    MapLoading_RequestMap(&g_maps, BIG_MAP, &window, 150);
    MapLoading_ReleasePreviousMapFirst(&g_maps, BIG_MAP);
    /* While the new map's records are read the old map is shown, zone by zone the same. */
    CHECK(next_kind(BIG_MAP) == MAP_READ_RECORDS);
    CHECK(!MapLoading_NextRequest(&g_maps, BIG_MAP, k_nobody, 1, &r));
    CHECK(count_shown(BIG_MAP) == ZONES);
    CHECK(!MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, k_nobody));
    /* Though the new map has most of the same zones, the world will be away for a while. */
    CHECK(MapLoading_WouldPlayerAreaBePending(&g_maps, BIG_MAP, k_nobody));
    MapLoading_SetRecordsRead(&g_maps, BIG_MAP);
    CHECK(next_kind(BIG_MAP) == MAP_RELEASE_PREVIOUS_ZONES);
    CHECK(count_shown(BIG_MAP) == 0);
    CHECK(MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, (struct MapPlayer){ BIG_MAP, 52, 52 }));
    CHECK(next_kind(BIG_MAP) == MAP_BUILD_REGION);
    make_region(&l);
    CHECK(l.kept == 0);
    install(&l);
    CHECK(l.making_count == 1);
    finish(&l);
    CHECK(l.shown_count == ZONES);
    /* Wanted again before anything is shown: there is no old map to drop. */
    MapLoading_RequestMap(&g_maps, BIG_MAP, &window, 160);
    MapLoading_ReleasePreviousMapFirst(&g_maps, BIG_MAP);
    CHECK(next_kind(BIG_MAP) == MAP_READ_RECORDS);
    MapLoading_SetRecordsRead(&g_maps, BIG_MAP);
    CHECK(next_kind(BIG_MAP) == MAP_RELEASE_PREVIOUS_ZONES);
    MapLoading_StopLoading(&g_maps, BIG_MAP);
    MapLoading_RequestMap(&g_maps, BIG_MAP, &window, 170);
    MapLoading_ReleasePreviousMapFirst(&g_maps, BIG_MAP);
    CHECK(next_kind(BIG_MAP) == MAP_BUILD_REGION);
    l = (struct Loader){ .view = BIG_MAP, .zones_most = 1, .player = k_nobody };
    make_region(&l);
    install(&l);
    finish(&l);
    OK("no memory for two maps: the records are read, the old zones go, then the new map is made");
}

/* ---- over the edge ---- */

/* Six zones to the east. The easternmost column of the old map was made as if nothing were behind
 * it: it is made again, and shown with all that touches it in one picture. */
static void
test_walk(void)
{
    struct MapWindow const window = window_round(306, 500, SIDE);
    struct Loader l;
    int seam = SIDE - 1 - 6; /* that column, in the new map */
    int before = -1;

    begin(&l, BIG_MAP, &window, 200);
    make_region(&l);
    CHECK(l.kept == (SIDE - 6) * SIDE);
    CHECK(l.redone == SIDE);
    l.player = (struct MapPlayer){ BIG_MAP, 52, 52 };
    install(&l);
    CHECK(count_shown(BIG_MAP) == (SIDE - 7) * SIDE);
    while( l.making_count > 0 )
    {
        int const had = l.shown_count;
        int seams = 0;

        make_zone(&l);
        for( int i = had; i < l.shown_count; i++ )
            seams += l.shown[i] % SIDE == seam;
        CHECK(seams == 0 || (seams == SIDE && before < 0));
        if( seams == SIDE )
            before = had;
        for( int i = had; before < 0 && i < l.shown_count; i++ )
            CHECK(l.shown[i] % SIDE > seam + 1);
    }
    CHECK(before >= 0);
    CHECK(l.shown_count == 7 * SIDE); /* and no other: the rest is kept */
    finish(&l);
    OK("a walk over the edge: %d zones kept, %d of them made again and shown at once, after %d "
       "others",
       l.kept,
       l.redone,
       before);
}

/* A zone that is another one there (an instance) is not kept, and one that lacks something is. */
static void
test_other_zones(void)
{
    struct MapWindow const window = window_round(306, 500, SIDE);
    static bool other[ZONES];
    struct Loader l;

    for( int i = 0; i < ZONES; i += 2 )
        other[i] = true;
    begin(&l, BIG_MAP, &window, 300);
    l.other = other;
    make_region(&l);
    CHECK(l.kept == ZONES / 2);
    CHECK(l.redone == 0);
    install(&l);
    CHECK(count_shown(BIG_MAP) == ZONES / 2);
    finish(&l);
    CHECK(l.shown_count == ZONES - ZONES / 2);
    OK("the same place with other zones: %d are made anew", l.shown_count);
}

/* ---- dropped ---- */

/* At every point at which it may be: the next one has what was shown until then. */
static void
test_dropped(void)
{
    struct MapWindow const here = window_round(306, 500, SIDE);
    struct MapWindow const there = window_round(309, 503, SIDE);
    struct Loader l;
    int shown;

    begin(&l, BIG_MAP, &there, 400);
    MapLoading_StopLoading(&g_maps, BIG_MAP); /* before its region */
    begin(&l, BIG_MAP, &there, 401);
    make_region(&l);
    MapLoading_StopLoading(&g_maps, BIG_MAP); /* before it is installed */
    CHECK(count_shown(BIG_MAP) == ZONES);
    begin(&l, BIG_MAP, &there, 402);
    make_region(&l);
    install(&l);
    for( int i = 0; i < 40; i++ )
        make_zone(&l);
    MapLoading_StopLoading(&g_maps, BIG_MAP); /* in the middle of its zones */
    shown = count_shown(BIG_MAP);
    CHECK(shown > (SIDE - 4) * (SIDE - 4));
    CHECK(shown < ZONES);
    begin(&l, BIG_MAP, &there, 403);
    make_region(&l);
    CHECK(l.kept - l.redone == shown);
    install(&l);
    finish(&l);
    CHECK(l.shown_count == ZONES - shown);
    begin(&l, BIG_MAP, &here, 404);
    make_region(&l);
    install(&l);
    finish(&l);
    OK("a map dropped in four places: the next one keeps the %d zones that it had shown", shown);
}

/* ---- two at once ---- */

static void
test_two_maps(void)
{
    enum
    {
        DECK_SIDE = 2
    };
    struct MapWindow const sea = window_round(200, 200, SIDE);
    struct MapWindow const deck = window_round(1000, 10, DECK_SIDE);
    struct Loader l[2];

    begin(&l[0], BIG_MAP, &sea, 500);
    begin(&l[1], DECK, &deck, 500);
    CHECK(g_maps.views[BIG_MAP].request_number != g_maps.views[DECK].request_number);
    make_region(&l[1]);
    make_region(&l[0]);
    /* He is on the deck: of the big map the middle is near, and not that tile. */
    l[0].player = l[1].player = (struct MapPlayer){ DECK, 3, 3 };
    install(&l[0]);
    install(&l[1]);
    CHECK(l[0].making[0] == SIDE / 2 * SIDE + SIDE / 2);
    CHECK(l[1].making_count == DECK_SIDE * DECK_SIDE);
    CHECK(l[1].making[0] == 0);
    for( int i = 0; i < 8; i++ )
        make_zone(&l[0]);
    CHECK(!l[0].near_shown);
    CHECK(MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, l[0].player, 600, 1000));
    finish(&l[1]);
    make_zone(&l[0]);
    CHECK(l[0].near_shown);
    MapLoading_RemoveView(&g_maps, DECK); /* the boat has gone */
    CHECK(!g_maps.views[DECK].zones);
    finish(&l[0]);
    OK("a deck and the sea at the same time: each has its own zones, and the deck goes first");
}

/* ---- packets ---- */

static void
keep(
    int view,
    int x,
    int z,
    bool ends_with_map,
    uint64_t cycle,
    int packet)
{
    struct MapPacketTarget const place = { view, x, z, ends_with_map, cycle };

    MapLoading_DeferPacket(&g_maps, &place, &packet);
}

static int
take(
    int view,
    int out[],
    uint64_t cycles[])
{
    struct MapPacket packet = { 0 };
    int count = 0;

    while( MapLoading_TakeDeferredPacket(&g_maps, view, &packet) )
    {
        memcpy(&out[count], packet.bytes, sizeof(out[0]));
        cycles[count++] = packet.cycle;
    }
    return count;
}

static void
test_packets(void)
{
    struct MapWindow const first = window_round(100, 100, SIDE);
    struct MapWindow const second = window_round(103, 100, SIDE);
    struct MapWindow const deck = window_round(1000, 10, 2);
    struct Loader l[2];
    int packets[300];
    uint64_t cycles[300];

    begin(&l[0], BIG_MAP, &first, 700);
    keep(BIG_MAP, 95, 100, false, 10, 1);
    keep(BIG_MAP, 105, 100, false, 11, 2);
    keep(BIG_MAP, 105, 100, true, 12, 3);
    keep(BIG_MAP, 107, 100, false, 13, 4); /* outside */
    CHECK(MapLoading_HasDeferredPacket(&g_maps, BIG_MAP, 105, 100));
    CHECK(!MapLoading_HasDeferredPacket(&g_maps, BIG_MAP, 105, 101));
    CHECK(!MapLoading_HasDeferredPacket(&g_maps, BIG_MAP, 107, 100));
    CHECK(!MapLoading_HasDeferredPacket(&g_maps, DECK, 105, 100));
    /* Another map: the first is outside of it, and the third was an effect. */
    MapLoading_StopLoading(&g_maps, BIG_MAP);
    keep(BIG_MAP, 104, 100, false, 14, 5); /* nothing is being loaded, and it is wanted still */
    begin(&l[0], BIG_MAP, &second, 701);
    begin(&l[1], DECK, &deck, 701);
    keep(DECK, 999, 9, false, 15, 6);
    for( int i = 0; i < 200; i++ )
        keep(BIG_MAP, 97 + i % SIDE, 100, false, (uint64_t)(20 + i), 100 + i);
    make_region(&l[0]);
    make_region(&l[1]);
    install(&l[0]);
    CHECK(take(BIG_MAP, packets, cycles) == 202);
    CHECK(packets[0] == 2 && cycles[0] == 11);
    CHECK(packets[1] == 5 && cycles[1] == 14);
    for( int i = 0; i < 200; i++ )
        CHECK(packets[2 + i] == 100 + i && cycles[2 + i] == (uint64_t)(20 + i));
    CHECK(take(BIG_MAP, packets, cycles) == 0);
    CHECK(!MapLoading_HasDeferredPacket(&g_maps, BIG_MAP, 105, 100));
    install(&l[1]);
    CHECK(take(DECK, packets, cycles) == 1);
    CHECK(packets[0] == 6);
    CHECK(!g_maps.packets);
    finish(&l[0]);
    finish(&l[1]);
    MapLoading_RequestMap(&g_maps, DECK, &deck, 702);
    keep(DECK, 999, 9, false, 16, 7);
    MapLoading_StopLoading(&g_maps, DECK);
    MapLoading_RemoveView(&g_maps, DECK);
    CHECK(g_maps.packet_count == 0);
    OK("packets wait for their map, in their order and with their time; an effect ends with the "
       "map, and so does what the new one has no place for");
}

/* ---- late ---- */

static void
test_late(void)
{
    struct MapWindow const window = window_round(700, 700, SIDE);
    struct Loader l;
    int said = 0;

    begin(&l, BIG_MAP, &window, 1000);
    CHECK(!MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, k_nobody, 1050, 1000));
    CHECK(MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, k_nobody, 1051, 1000));
    for( uint64_t step = 1000; step < 3000; step++ )
    {
        struct LateMap late = { .view = -1 };

        while( MapLoading_NextLateMap(&g_maps, step, &late) )
        {
            CHECK(late.view == BIG_MAP);
            CHECK(late.seconds == 10);
            CHECK(late.window.center_x == 700);
            CHECK(!late.is_installed);
            CHECK(step == 1500);
            said++;
        }
    }
    CHECK(said == 1);
    make_region(&l);
    l.player = (struct MapPlayer){ BIG_MAP, 52, 52 };
    install(&l);
    CHECK(MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, l.player, 1100, 1000));
    for( int i = 0; i < 9; i++ )
        make_zone(&l);
    CHECK(!MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, l.player, 1100, 1000));
    /* He walks on to what is not there yet: he has seen the map, and no box comes. */
    l.player.x = 100;
    CHECK(!MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, l.player, 1100, 1000));
    finish(&l);
    CHECK(!MapLoading_IsPlayerAreaLate(&g_maps, BIG_MAP, l.player, 9000, 1000));
    OK("a late map: the box until the zones round the player are shown, and one line in the log");
}

/* ---- nothing to be seen yet: the last picture of the old map stands ---- */

static void
test_awaited(void)
{
    struct MapWindow const window = window_round(300, 700, SIDE);
    struct MapWindow const near = window_round(305, 700, SIDE);
    struct MapWindow const far = window_round(500, 700, SIDE);
    struct Loader l;

    begin(&l, BIG_MAP, &window, 1000);
    CHECK(!MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, k_nobody));
    make_region(&l);
    l.player = (struct MapPlayer){ BIG_MAP, 52, 52 };
    install(&l);
    CHECK(MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, l.player));
    for( int i = 0; i < 9; i++ )
        make_zone(&l);
    CHECK(!MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, l.player));
    /* He walks on to what is not there yet: he has seen the map, and it stays. */
    l.player.x = 100;
    CHECK(!MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, l.player));
    finish(&l);
    CHECK(!MapLoading_WouldPlayerAreaBePending(&g_maps, BIG_MAP, l.player));
    /* The next map, on foot: what is round him goes along. */
    l.player.x = 92;
    begin(&l, BIG_MAP, &near, 1100);
    l.player = (struct MapPlayer){ BIG_MAP, 88, 52 };
    CHECK(!MapLoading_WouldPlayerAreaBePending(&g_maps, BIG_MAP, l.player));
    /* The new one is late, and he is over the edge of the old one before it comes. */
    l.player.x = 104;
    CHECK(MapLoading_WouldPlayerAreaBePending(&g_maps, BIG_MAP, l.player));
    make_region(&l);
    CHECK(MapLoading_WouldPlayerAreaBePending(&g_maps, BIG_MAP, l.player));
    install(&l);
    l.player.x -= 5 * 8;
    CHECK(MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, l.player));
    finish(&l);
    CHECK(!MapLoading_IsPlayerAreaPending(&g_maps, BIG_MAP, l.player));
    /* A teleport. */
    begin(&l, BIG_MAP, &far, 1200);
    l.player = (struct MapPlayer){ BIG_MAP, 52 + (500 - 305) * 8, 52 };
    CHECK(MapLoading_WouldPlayerAreaBePending(&g_maps, BIG_MAP, l.player));
    MapLoading_StopLoading(&g_maps, BIG_MAP);
    MapLoading_RemoveView(&g_maps, BIG_MAP);
    OK("nothing of the new map is there: known before it is put in, by where the player is");
}

int
main(void)
{
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    before = (long long)ToriMem_LiveTotal();
    MapLoading_Init(&g_maps, sizeof(int));
    test_first_map();
    test_old_map_dropped_first();
    test_teleport();
    test_walk();
    test_other_zones();
    test_dropped();
    test_two_maps();
    test_packets();
    test_late();
    test_awaited();
    MapLoading_Reset(&g_maps);
    CHECK((long long)ToriMem_LiveTotal() == before);
    ToriMem_Shutdown();
    printf("maploading_alone: PASS\n");
    return 0;
}
