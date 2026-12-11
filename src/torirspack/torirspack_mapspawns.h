#ifndef TORIRSPACK_MAPSPAWNS_H
#define TORIRSPACK_MAPSPAWNS_H

/*
 * The server output's `mapspawns` index (src/torirsserver/torirs_mapspawns.h
 * has the bytes): the world's npc and obj spawns from the `.spawn` text,
 * through the server's own parser (src/torirsserver/torirs_spawn_text.h), with
 * names resolved against the layout and suppressions applied.
 *
 * The composition is the text loader's (ToriRSServer_ContentLoadSpawnsWithLanes):
 * every `.spawn` under `<content>/<[sources] spawns>` in the loader's walk
 * order, then, for each lane of `[sources] lanes` in its order, every `.spawn`
 * under `<content>/ported/<lane>/configs`; then every `-name` row of any of
 * them removes the spawns it names. The generated pack revconfig's `lanes` is
 * the set the server pack's stamp carries for a default bake (every lane whose
 * lane.ini says `default=on`, by name), so the index holds exactly what the
 * server loads from that pack.
 *
 * A name is a record of the npc (obj) type that the server output lists; a
 * `#<id>` row must name such a record too. Anything the server's loader would
 * count as a content error fails the build here, with the file and line; so
 * does a row off the map (x or z outside 0..16383), which the index cannot
 * place in a square.
 */

#include "torirspack_policy.h"

#include "../torirsserver/torirs_mapspawns.h"

#include "rscache_packrevconfig.h"

#include <stdio.h>

struct TorirsPack_Server;

/** What the build read, beside what the index holds. */
struct TorirsPack_MapSpawnsStats
{
    int files;
    int npc_rows;
    int obj_rows;
    int suppression_rows;
    int suppressed;
    int unmatched;
};

/**
 * Read the composition's spawns into `out` (in merge order, ready for
 * ToriRSMapSpawns_Encode). `spawns_dir` is relative to `content`. Every
 * problem is one error in `errors`; returns 1 when none was added. `out` is
 * filled either way and must be freed (ToriRSMapSpawns_Free).
 */
int
TorirsPack_MapSpawnsCollect(
    const struct RSCache_PackRevConfig* config,
    int output,
    const char* content,
    const char* spawns_dir,
    const char (*lanes)[128],
    int lane_count,
    struct ToriRSMapSpawns* out,
    struct TorirsPack_MapSpawnsStats* stats,
    struct TorirsPack_Errors* errors);

/**
 * Collect, encode, and hand the two groups to `server` (TorirsPack_ServerGroup).
 * `encoded` must outlive TorirsPack_ServerBuild. Prints the totals. 1, or 0
 * with every error printed.
 */
int
TorirsPack_MapSpawnsAdd(
    struct TorirsPack_Server* server,
    const struct RSCache_PackRevConfig* config,
    int output,
    const struct TorirsPack_Sources* sources,
    struct ToriRSMapSpawnsEncoded* encoded);

/** Decode the `mapspawns` index of the dat2 cache in `server_dir`. 1, or 0
 *  with a message. */
int
TorirsPack_MapSpawnsRead(
    const char* server_dir,
    struct ToriRSMapSpawns* out,
    int* out_squares);

/**
 * Every row (in order), event name, lane, file and count of `text` against
 * `index`. Prints each difference (the first 20 of a kind) to `out`; returns
 * the number of differences.
 */
int
TorirsPack_MapSpawnsCompare(
    const struct ToriRSMapSpawns* text,
    const struct ToriRSMapSpawns* index,
    FILE* out);

#endif
