#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_DEBUG_HALT_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_DEBUG_HALT_H

/*
 * Which parts of the world the script debugger has halted.
 *
 * A zone is halted while anything HOLDS it (docs/SCRIPT_DEBUGGER.md §4.1): a
 * held script thread holds the zones its entities stand in, a "pause zone"
 * holds one zone, an instance pause holds every zone of a map instance, and a
 * world pause holds everything. Holds are counted, so two threads halted in
 * one zone release it only when both have gone.
 *
 * Pure: no ToriRSServer, no sockets. Instance membership is asked of a
 * callback (`instance_of`, the server passes ToriRSServer_MapInstanceFind)
 * because an instance is a coordinate range, not an id an entity carries.
 *
 * COST
 *
 * ToriRSServer_DebugHaltIs is asked per entity per tick phase. With nothing
 * held it returns on one compare (`any == 0`); with holds it is one hash
 * probe, plus one instance lookup only while an instance is held.
 */

#include <stdint.h>

enum
{
    TORIRSSERVER_DEBUG_HALT_INSTANCES_MAX = 32,
};

typedef int (*ToriRSServerDebugInstanceOf)(
    int x,
    int z);

struct ToriRSServerDebugHaltZone
{
    /** Packed zone index + 1 (ToriRSServer_ZoneIndex); 0 is an empty slot,
     *  -1 a tombstone. */
    int32_t key;
    int32_t holds;
    /** The world tick the zone became halted, for the clock shift on release. */
    int32_t since_tick;
};

struct ToriRSServerDebugHalt
{
    struct ToriRSServerDebugHaltZone* zones;
    int32_t capacity;
    int32_t used;      /* live + tombstones, for the load factor */
    int32_t live;      /* zones with holds > 0 */

    int32_t world_holds;

    struct
    {
        int32_t handle;
        int32_t holds;
    } instances[TORIRSSERVER_DEBUG_HALT_INSTANCES_MAX];
    int32_t instance_count;

    /** Non-zero while anything at all is held: the fast path. */
    int32_t any;

    ToriRSServerDebugInstanceOf instance_of;
};

void
ToriRSServer_DebugHaltInit(
    struct ToriRSServerDebugHalt* halt,
    ToriRSServerDebugInstanceOf instance_of);

/** Frees the table. NULL ok. */
void
ToriRSServer_DebugHaltFree(struct ToriRSServerDebugHalt* halt);

/** Hold / release one zone by packed index. Returns the zone's hold count
 *  after the change; a release that reaches 0 has resumed it. Releasing a
 *  zone nobody holds is a caller bug and asserts. */
int
ToriRSServer_DebugHaltHoldZone(
    struct ToriRSServerDebugHalt* halt,
    int zone_index,
    int32_t tick);
int
ToriRSServer_DebugHaltReleaseZone(
    struct ToriRSServerDebugHalt* halt,
    int zone_index);

/** Hold count of one zone (its own holds only, not world/instance). */
int
ToriRSServer_DebugHaltZoneHolds(
    const struct ToriRSServerDebugHalt* halt,
    int zone_index);

/** The tick a held zone was first held at, or -1 when it is not held. */
int32_t
ToriRSServer_DebugHaltZoneSince(
    const struct ToriRSServerDebugHalt* halt,
    int zone_index);

void
ToriRSServer_DebugHaltHoldWorld(struct ToriRSServerDebugHalt* halt);
void
ToriRSServer_DebugHaltReleaseWorld(struct ToriRSServerDebugHalt* halt);

/** Instance handles are ToriRSServer_MapInstanceAlloc's (> 0). Holding more
 *  than TORIRSSERVER_DEBUG_HALT_INSTANCES_MAX distinct instances returns 0. */
int
ToriRSServer_DebugHaltHoldInstance(
    struct ToriRSServerDebugHalt* halt,
    int handle);
void
ToriRSServer_DebugHaltReleaseInstance(
    struct ToriRSServerDebugHalt* halt,
    int handle);

/** 1 when the tile is in a halted zone, a halted instance, or the world is
 *  halted. */
int
ToriRSServer_DebugHaltIs(
    const struct ToriRSServerDebugHalt* halt,
    int x,
    int z,
    int level);

#endif
