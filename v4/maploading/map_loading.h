#ifndef V4_MAP_LOADING_H
#define V4_MAP_LOADING_H

/*
 * The loading of maps: what is to be done next for the map that is wanted, of each view: the big
 * map, which may be an instance, and every boat's deck.
 *
 * A map is a square of zones of 8 x 8 tiles. First its region is made: all that the game must know
 * of it. Then it is installed. Then its zones are made, which is what is drawn, the nearest to the
 * player first. Until it is installed, the map before is used and drawn.
 *
 * It has all that is known of this: which zones are shown, are being made or are made, since when a
 * map is wanted, and the packets that wait for it. It makes, loads and draws nothing: for that it
 * asks, and GameCore answers. Of a zone it knows its number (x + z * side), of a packet the zone.
 *
 *     MapLoading_WantMap(m, view, &window, step);
 *     while( MapLoading_NextRequest(m, view, player, most, &request) )
 *         do what it asks, and answer with the function that stands beside its kind
 *
 * and again after each answer that came later. MapLoading_StopLoading when that is over, or when
 * nobody wants the map any more: what it has shown until then stays, for the next one to keep.
 *
 * KEPT ZONES. What the old map shows and the new one has too is shown on from the first picture of
 * the new one. A zone that was at the edge of the old map ends in light and ground as if nothing
 * came behind it. If something does now, it is made again, and shown as it was until then.
 *
 * SEAMS. Such a zone made again does not meet one that is not, nor does a new zone beside it. So
 * these wait for each other, and are shown in one picture.
 *
 * PACKETS. One for a zone that only the wanted map has waits until that is installed, and so does
 * what comes after it for the same zone.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum
{
    MAP_VIEWS_MAX = 64
};

/* In zones of the world. */
struct MapWindow
{
    int base_x; /* the south-west one */
    int base_z;
    int side;
    int middle_x; /* where the player is when it is wanted */
    int middle_z;
};

struct MapPlayer
{
    int view; /* on whose map he is. -1: there is no player */
    int x;    /* a tile of that map */
    int z;
};

/* ---- what it asks for ----
 *
 * Each is given once. */

enum MapRequestKind
{
    MAP_MAKE_REGION, /* MapLoading_SetRegionMade */
    /* `zone` and those behind it, `side` in all: MapLoading_KeepZone for each that the old map
     * shows, if the new one has the same there. */
    MAP_COMPARE_ZONES,
    MAP_INSTALL,   /* MapLoading_SetInstalled */
    MAP_MAKE_ZONE, /* MapLoading_SetZoneMade */
    MAP_SHOW_ZONE, /* the one that was made, instead of what is shown there. No answer */
    MAP_NEAR_SHOWN /* nothing: the zones round the player are shown from now on. For the log */
};

struct MapRequest
{
    enum MapRequestKind kind;
    int zone;
    uint64_t map; /* its number: no two maps have the same */
};

/* A zone of a map. */
struct MapZone
{
    uint8_t shown; /* enum MapZoneShown */
    uint8_t made;  /* enum MapZoneMade */
    /* On which sides what is shown was the last zone of its map: a bit for each. */
    uint8_t edges;
};

/* A packet's place, and since when it waits. */
struct MapPacketPlace
{
    int view;
    int zone_x;
    int zone_z;
    bool ends_with_map; /* it is about something that no other map has */
    uint64_t cycle;
};

struct MapView
{
    /* The map in use. `zones` NULL: nothing of one is shown. */
    struct MapWindow window;
    struct MapZone* zones;
    uint64_t in_use; /* its number */
    bool was_near;   /* the zones round the player have been shown: from then on what is not there
                        yet is empty */
    /* The one that is wanted. `is_wanted` until it is installed, whether it is being loaded or
     * not. */
    bool is_wanted;
    struct MapWindow wanted;
    struct MapZone* wanted_zones; /* once its region is made */
    /* ---- while it is loaded ---- */
    int stage; /* enum MapStage */
    uint64_t number;
    uint64_t wanted_at;
    int next;        /* zone to compare, or to look at for MAP_SHOW_ZONE */
    int asked;       /* zones that are being made */
    bool seams_made; /* all that wait for each other */
    bool near_shown; /* since then: he may have walked on to what is not shown yet */
};

struct MapLoading
{
    struct MapView views[MAP_VIEWS_MAX];
    uint64_t maps; /* so many were wanted */
    /* In the order in which they came. */
    struct MapPacketPlace* packets;
    uint8_t* packet_bytes;
    size_t packet_size;
    int packet_count;
    int packet_cap;
};

enum MapZoneShown
{
    MAP_ZONE_NOT_SHOWN,
    MAP_ZONE_SHOWS_OLD, /* as the map before had it, until its own is made */
    MAP_ZONE_SHOWN
};

enum MapZoneMade
{
    MAP_ZONE_NOT_ASKED,
    MAP_ZONE_ASKED,
    MAP_ZONE_MADE /* and not shown yet */
};

/* `packet_size`: of the bytes that MapLoading_KeepPacket is given. */
void
MapLoading_Init(
    struct MapLoading* m,
    size_t packet_size);
/* As after MapLoading_Init: nothing is wanted, shown or waits. Nothing may be being loaded. */
void
MapLoading_Clear(struct MapLoading* m);

/* ---- a map ---- */

/* `step`: now, in steps of 20 ms. Packets for what is not in it are forgotten. None may be being
 * loaded for this view. */
void
MapLoading_WantMap(
    struct MapLoading* m,
    int view,
    struct MapWindow const* window,
    uint64_t step);
void
MapLoading_StopLoading(
    struct MapLoading* m,
    int view);
/* Nothing of the view's map is shown any more. */
void
MapLoading_ForgetZones(
    struct MapLoading* m,
    int view);
/* The view is gone: its map, the wanted one, and the packets. */
void
MapLoading_ForgetView(
    struct MapLoading* m,
    int view);

/* False: nothing, until one of the answers comes. `zones_most`: so many are made at the same
 * time. */
bool
MapLoading_NextRequest(
    struct MapLoading* m,
    int view,
    struct MapPlayer player,
    int zones_most,
    struct MapRequest* request);

void
MapLoading_SetRegionMade(
    struct MapLoading* m,
    int view);
/* Of the wanted map: what the old one shows there is good for it. `all`: nothing is different and
 * nothing was missing. Else it is made again. */
void
MapLoading_KeepZone(
    struct MapLoading* m,
    int view,
    int zone,
    bool all);
void
MapLoading_SetInstalled(
    struct MapLoading* m,
    int view);
void
MapLoading_SetZoneMade(
    struct MapLoading* m,
    int view,
    int zone);

/* Of the map in use. */
bool
MapLoading_IsZoneShown(
    struct MapLoading const* m,
    int view,
    int zone);
/* There is nothing of the map in use to be seen yet: the zones round the player are not shown, and
 * never were. */
bool
MapLoading_IsNearAwaited(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player);
/* The wanted map would begin like that now: not all of what is round the player is shown. */
bool
MapLoading_WillAwaitNear(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player);
/* A map is being loaded for more than `most_ms`, and the zones round the player have not been
 * shown since. */
bool
MapLoading_IsNearLate(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player,
    uint64_t step,
    int most_ms);

/* A map that is being loaded for so long that the log is to say so. In every step:
 *
 *     struct LateMap late = { .view = -1 };
 *     while( MapLoading_NextLateMap(m, step, &late) ) ...
 *
 * Each map is one of them in one step only. */
struct LateMap
{
    int view;
    struct MapWindow window;
    int seconds;
    bool is_installed;
};
bool
MapLoading_NextLateMap(
    struct MapLoading const* m,
    uint64_t step,
    struct LateMap* late);

/* ---- packets that wait: waiting_packets.c ---- */

/* One waits for this zone: so what comes after it waits too. */
bool
MapLoading_HasPacketFor(
    struct MapLoading const* m,
    int view,
    int zone_x,
    int zone_z);
/* A map is wanted for the view. If it does not have the zone, the packet is forgotten. `packet` is
 * copied. */
void
MapLoading_KeepPacket(
    struct MapLoading* m,
    struct MapPacketPlace const* place,
    void const* packet);
/* The map is installed: what waited for it, in the order in which it came. All of them are taken:
 *
 *     struct MapPacket packet = { 0 };
 *     while( MapLoading_TakePacket(m, view, &packet) ) ... */
struct MapPacket
{
    int next;
    uint64_t cycle;    /* when it came */
    void const* bytes; /* good until the next call */
};
bool
MapLoading_TakePacket(
    struct MapLoading* m,
    int view,
    struct MapPacket* packet);
/* Of the view: those that the wanted map has no place for, or all if none is wanted. */
void
MapLoading_DropPackets(
    struct MapLoading* m,
    int view);

#endif
