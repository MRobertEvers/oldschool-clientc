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
 *     MapLoading_RequestMap(m, view, &window, step);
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
 * ONE MAP IN MEMORY. A client that is short of memory has no room for the zones of two maps. It
 * says so (MapLoading_ReleasePreviousMapFirst), and then what the new map is made from is read
 * while the old one is still shown, all zones of the old one are freed, and only then is the new
 * one made. Until the zones round the player are shown nothing of the world can be drawn.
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
    int center_x; /* where the player is when it is wanted */
    int center_z;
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
    MAP_READ_RECORDS, /* all that the map is made from. MapLoading_SetRecordsRead */
    /* Free every zone of the map in use: none is shown from here on. No answer */
    MAP_RELEASE_PREVIOUS_ZONES,
    MAP_BUILD_REGION, /* MapLoading_SetRegionBuilt */
    /* `zone` and those behind it, `side` in all: MapLoading_ReuseZone for each that the old map
     * shows, if the new one has the same there. */
    MAP_COMPARE_ZONES,
    MAP_INSTALL,          /* MapLoading_SetInstalled */
    MAP_BUILD_ZONE,       /* MapLoading_SetZoneBuilt */
    MAP_SHOW_ZONE,        /* the one that was made, instead of what is shown there. No answer */
    MAP_PLAYER_AREA_SHOWN /* nothing: the zones round the player are shown from now on. For the log
                           */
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
    uint8_t shown;       /* enum MapZoneShown */
    uint8_t build_state; /* enum MapZoneBuildState */
    /* On which sides what is shown was the last zone of its map: a bit for each. */
    uint8_t edges;
};

/* A packet's place, and since when it waits. */
struct MapPacketTarget
{
    int view;
    int zone_x;
    int zone_z;
    bool is_for_this_map_only; /* it is about something that no other map has */
    uint64_t cycle;
};

struct MapView
{
    /* The map in use. `zones` NULL: nothing of one is shown. */
    struct MapWindow window;
    struct MapZone* zones;
    uint64_t current_number;    /* its number */
    bool player_area_was_shown; /* the zones round the player have been shown: from then on what is
                      not there yet is empty */
    /* The one that is wanted. `is_requested` until it is installed, whether it is being loaded or
     * not. */
    bool is_requested;
    struct MapWindow requested;
    struct MapZone* requested_zones; /* once its region is made */
    /* ---- while it is loaded ---- */
    int stage; /* enum MapStage */
    bool releases_previous_first;
    uint64_t request_number;
    uint64_t requested_step;
    int next_zone;          /* zone to compare, or to look at for MAP_SHOW_ZONE */
    int zones_building;     /* zones that are being made */
    bool edges_built;       /* all that wait for each other */
    bool player_area_shown; /* since then: he may have walked on to what is not shown yet */
};

struct MapLoading
{
    struct MapView views[MAP_VIEWS_MAX];
    uint64_t map_count; /* so many were wanted */
    /* In the order in which they came. */
    struct MapPacketTarget* packets;
    uint8_t* packet_bytes;
    size_t packet_size;
    int packet_count;
    int packet_cap;
};

enum MapZoneShown
{
    MAP_ZONE_NOT_SHOWN,
    MAP_ZONE_SHOWS_PREVIOUS_MAP, /* as the map before had it, until its own is made */
    MAP_ZONE_SHOWN
};

enum MapZoneBuildState
{
    MAP_ZONE_NOT_REQUESTED,
    MAP_ZONE_REQUESTED,
    MAP_ZONE_BUILT /* and not shown yet */
};

/* `packet_size`: of the bytes that MapLoading_DeferPacket is given. */
void
MapLoading_Init(
    struct MapLoading* m,
    size_t packet_size);
/* Back to the state after MapLoading_Init. Nothing may be loading. */
void
MapLoading_Reset(struct MapLoading* m);

/* ---- a map ---- */

/* The server has sent a new map for this view, at step `step` (20 ms each). Drops deferred
 * packets for zones that it does not have. Nothing may be loading for this view. */
void
MapLoading_RequestMap(
    struct MapLoading* m,
    int view,
    struct MapWindow const* window,
    uint64_t step);
/* After MapLoading_RequestMap, before the first request: there is no memory for the zones of
 * both. */
void
MapLoading_ReleasePreviousMapFirst(
    struct MapLoading* m,
    int view);
void
MapLoading_StopLoading(
    struct MapLoading* m,
    int view);
/* No zone of the view's map is shown any more. */
void
MapLoading_ClearZones(
    struct MapLoading* m,
    int view);
/* The view was removed: its maps and deferred packets go. */
void
MapLoading_RemoveView(
    struct MapLoading* m,
    int view);

/* The next thing GameCore has to do for this view's map. `zones_most`: how many zones may be
 * built at once. False: nothing until something is answered. */
bool
MapLoading_NextRequest(
    struct MapLoading* m,
    int view,
    struct MapPlayer player,
    int zones_most,
    struct MapRequest* request);

void
MapLoading_SetRecordsRead(
    struct MapLoading* m,
    int view);
void
MapLoading_SetRegionBuilt(
    struct MapLoading* m,
    int view);
/* What the old map shows in this zone of the requested map fits. `all`: exactly, and nothing was
 * missing; else the zone is built again but the old one is shown until then. */
void
MapLoading_ReuseZone(
    struct MapLoading* m,
    int view,
    int zone,
    bool all);
void
MapLoading_SetInstalled(
    struct MapLoading* m,
    int view);
void
MapLoading_SetZoneBuilt(
    struct MapLoading* m,
    int view,
    int zone);

/* Whether the zone of the current map is visible. */
bool
MapLoading_IsZoneShown(
    struct MapLoading const* m,
    int view,
    int zone);
/* Nothing of the current map can be seen yet: the zones around the player are not shown, and
 * never were. */
bool
MapLoading_IsPlayerAreaPending(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player);
/* If the requested map were installed now, zones around the player would be missing. */
bool
MapLoading_WouldPlayerAreaBePending(
    struct MapLoading const* m,
    int view,
    struct MapPlayer player);
/* The map has been loading for more than `most_ms`, and the zones around the player are still
 * missing. */
bool
MapLoading_IsPlayerAreaLate(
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

/* Goes over the maps that have been loading for ten seconds in this step, for the log. */
bool
MapLoading_NextLateMap(
    struct MapLoading const* m,
    uint64_t step,
    struct LateMap* late);

/* ---- packets that wait: deferred_packets.c ---- */

/* A packet for this zone waits already, so later ones for it have to wait too. */
bool
MapLoading_HasDeferredPacket(
    struct MapLoading const* m,
    int view,
    int zone_x,
    int zone_z);
/* Keeps a copy of the packet until the requested map is installed. Dropped if that map does not
 * have the zone. */
void
MapLoading_DeferPacket(
    struct MapLoading* m,
    struct MapPacketTarget const* place,
    void const* packet);
/* The map is installed: what waited for it, in the order in which it came. All of them are taken:
 *
 *     struct MapPacket packet = { 0 };
 *     while( MapLoading_TakeDeferredPacket(m, view, &packet) ) ... */
struct MapPacket
{
    int next;
    uint64_t cycle;    /* when it came */
    void const* bytes; /* good until the next call */
};

/* The view's deferred packets in the order in which they came, once the map is installed.
 * `packet` starts zeroed. False: no more, and all are removed. */
bool
MapLoading_TakeDeferredPacket(
    struct MapLoading* m,
    int view,
    struct MapPacket* packet);
/* Drops the view's deferred packets for zones outside of the requested map, or all if none is
 * requested. */
void
MapLoading_DropOutsidePackets(
    struct MapLoading* m,
    int view);

#endif
