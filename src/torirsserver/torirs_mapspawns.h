#ifndef TORIRSSERVER_TORIRS_MAPSPAWNS_H
#define TORIRSSERVER_TORIRS_MAPSPAWNS_H

/*
 * The `mapspawns` index of the server cache: the world's npc and obj spawns,
 * names already resolved and suppressions already applied
 * (docs/PACK_REVCONFIG.md, "Map spawns"). Written by the server's packer
 * (src/torirspack/torirspack_mapspawns.c), read by the server
 * (ToriRSServer_ContentLoadSpawnsFromCache). This module is the byte format
 * only: no cache access, no server dependency.
 *
 * The index (34 on osrs243, `34_mapspawns.pack`) stores name hashes; a reader
 * finds its two groups by name:
 *
 *   group `spawns`, one file, id 0: the roster's frame. All integers
 *   big-endian.
 *
 *       u32 version            TORIRS_MAPSPAWNS_VERSION (1)
 *       u32 npc_count          rows in the npc roster
 *       u32 obj_count          rows in the obj list
 *       u32 square_count       files of `spawn_squares`
 *       u32 file_count         .spawn files the build read (below)
 *       u32 event_count        event names (below), <= 32
 *       u32 lane_count         lanes the build merged (below)
 *       u32 suppression_rows   `-name` rows the build read
 *       u32 suppressed         spawns those rows removed
 *       event_count x  name, 0         an npc row's `event` indexes this
 *                                      list: interned in the order the
 *                                      build met each `event=` header
 *       lane_count  x  name, 0         ported/<lane> merged after the base
 *       file_count  x  u8  origin      0: under the spawns directory
 *                                      (`[sources] spawns`), 1: a lane's
 *                                      (`ported/<lane>/configs`)
 *                      path, 0         relative to the spawns directory
 *                                      (origin 0) or to the content root
 *                                      (origin 1), `/`-separated
 *                      u32 npc_first, u32 npc_count
 *                      u32 obj_first, u32 obj_count
 *                                      the file's surviving rows: a range of
 *                                      the roster and of the obj list
 *       Files are in merge order; their ranges tile both lists in order.
 *
 *   group `spawn_squares`: one file per map square holding at least one row,
 *   file id = (x >> 6) << 8 | (z >> 6):
 *
 *       u32 npc_count
 *       npc_count x  u32 order     the row's index in the roster
 *                    u32 npc_id
 *                    u16 x, u16 z  absolute tile, in this square
 *                    u8  level     0..3
 *                    u8  event     index into the event names; 0xFF: none
 *       u32 obj_count
 *       obj_count x  u32 order     the row's index in the obj list
 *                    u32 obj_id
 *                    u32 count     >= 1
 *                    u16 x, u16 z
 *                    u8  level
 *
 *   Rows in a square ascend by `order`. Every order of 0..npc_count-1 (and
 *   0..obj_count-1) appears in exactly one square: the reader puts each row
 *   back at its order, so the roster and the obj list come back exactly as
 *   the text loader merges them.
 */

#include "torirs_spawn_text.h"

#include <stddef.h>
#include <stdint.h>

#define TORIRS_MAPSPAWNS_GROUP "spawns"
#define TORIRS_MAPSPAWNS_GROUP_SQUARES "spawn_squares"
#define TORIRS_MAPSPAWNS_VERSION 1u
#define TORIRS_MAPSPAWNS_NO_EVENT 0xFFu
#define TORIRS_MAPSPAWNS_LANES_MAX 32
#define TORIRS_MAPSPAWNS_LANE_NAME 128
/** World tiles a row may stand on: 0..16383 (a square id fits 16 bits). */
#define TORIRS_MAPSPAWNS_TILE_LIMIT 16384

enum
{
    TORIRS_MAPSPAWNS_ORIGIN_SPAWNS = 0,
    TORIRS_MAPSPAWNS_ORIGIN_LANE = 1,
};

struct ToriRSMapSpawnsFile
{
    int origin;
    char* path;
    uint32_t npc_first;
    uint32_t npc_count;
    uint32_t obj_first;
    uint32_t obj_count;
};

/** The whole index, decoded: the roster and the obj list in merge order. */
struct ToriRSMapSpawns
{
    int npc_count;
    struct ToriRSServerMapNpcSpawn* npcs;
    int obj_count;
    struct ToriRSServerMapObjSpawn* objs;
    struct ToriRSSpawnEvents events;
    int lane_count;
    char lanes[TORIRS_MAPSPAWNS_LANES_MAX][TORIRS_MAPSPAWNS_LANE_NAME];
    int file_count;
    struct ToriRSMapSpawnsFile* files;
    uint32_t suppression_rows;
    uint32_t suppressed;
};

/** Release what the struct owns (NULL is fine); leaves it zeroed. */
void
ToriRSMapSpawns_Free(struct ToriRSMapSpawns* spawns);

/** The square a tile is in: (x >> 6) << 8 | (z >> 6). */
uint32_t
ToriRSMapSpawns_SquareId(
    int x,
    int z);

/** The encoded groups: `info` is `spawns` file 0; `squares` ascend by id. */
struct ToriRSMapSpawnsEncoded
{
    uint8_t* info;
    uint32_t info_size;
    int square_count;
    uint32_t* square_ids;
    uint8_t** squares;
    uint32_t* square_sizes;
};

void
ToriRSMapSpawns_EncodedFree(struct ToriRSMapSpawnsEncoded* encoded);

/**
 * Encode `spawns`. Every row must be on a tile in 0..16383 with level 0..3,
 * an obj count >= 1, an event < the event count, and the file ranges must
 * tile both lists (all asserted: the packer checks rows with their file and
 * line before it gets here).
 */
void
ToriRSMapSpawns_Encode(
    const struct ToriRSMapSpawns* spawns,
    struct ToriRSMapSpawnsEncoded* out);

/**
 * Decode the index from its files: `info` (`spawns` file 0) and the
 * `spawn_squares` files. 1, or 0 with `why` when any byte is out of place: a
 * short or long file, an unknown version, a row outside its square, an order
 * out of range, repeated or missing, an event past the names, file ranges
 * that do not tile the lists. On 0 `out` is freed.
 */
int
ToriRSMapSpawns_Decode(
    const uint8_t* info,
    uint32_t info_size,
    int square_count,
    const uint32_t* square_ids,
    const uint8_t* const* squares,
    const uint32_t* square_sizes,
    struct ToriRSMapSpawns* out,
    char* why,
    size_t why_size);

#endif
