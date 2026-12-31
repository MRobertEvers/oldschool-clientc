#ifndef SRC_PLATFORM_PLATFORM_X_IO_JAG_H
#define SRC_PLATFORM_PLATFORM_X_IO_JAG_H

/*
 * The cache of a LostCity build from before on-demand: 225 (May 2004).
 *
 * Such a build has no idx1..4. Its client (LostCity_JavaClient branch 225,
 * client.load()) fetches eight jag archives over HTTP and nothing else:
 *
 *   - every model is in the `models` archive, as fourteen streams shared by all
 *     of them (ob_head.dat, ob_face1..5, ob_point1..5, ob_vertex1..2,
 *     ob_axis; Model.unpack), and so is every animation (frame_head,
 *     frame_tran1..2, frame_del; base_head, base_type, base_label);
 *   - the map squares come over the GAME connection: REBUILD_NORMAL names each
 *     square with its two checksums, the client asks for the files it lacks
 *     (REBUILD_GETMAPS), and the server streams them in DATA_LAND / DATA_LOC
 *     chunks (client.read(), packets 237, 132, 220, 80, 20);
 *   - there is no versionlist: archive 5 of the checksum table is `models`.
 *
 * This module answers the dat1 tables in the shape the later builds' caches
 * have, so nothing above the IO can tell it from an on-demand world:
 *
 *   table 0 file 5   a versionlist made here: `anim_version` (1 for every
 *                    animation base the archive holds frames for);
 *   table 1 file N   model N in the classic one-file layout (the streams' N
 *                    slices end to end and the 18-byte trailer -- the layout
 *                    later builds store, which the dat1 decoder reads);
 *   table 2 file A   a run of one animation base's frames, with the base, in
 *                    the on-demand archive layout (head, tran1, tran2, del,
 *                    base, 8-byte trailer) -- one archive per base, cut where
 *                    a base outgrows the layout's u16 lengths; the
 *                    versionlist's anim_version names them, which is how the
 *                    sequence loader finds them;
 *   table 4          the square's file as the server sent it, unpacked
 *                    (`4-byte length + headerless bzip2`), parked until it
 *                    has arrived.
 *
 * The jag archives themselves (tables 0 files 1..8 bar 5) are the on-demand
 * source's HTTP routes, unchanged: PlatformXIOOnDemand owns this module and
 * calls it for what differs (platform_x_io_ondemand.c, `od->jag`).
 *
 * Map archive ids: square (x, z) -> ((x << 8 | z) << 1) + kind, kind 0 terrain
 * and 1 locs.
 */

#include <stdint.h>

struct RSCache_Dat1DiskArchive;
struct RSCache_MapSquares;

struct PlatformXIOJag;

/**
 * Index the `models` jag archive (its bytes as the web port serves them; the
 * module keeps its own decode). Returns NULL when the archive is not one --
 * a server that answered something else is a runtime state the caller
 * reports.
 */
struct PlatformXIOJag*
PlatformXIOJag_New(
    char* models_jag,
    int models_jag_size);

void
PlatformXIOJag_Free(struct PlatformXIOJag* jag);

/** The versionlist this era has none of (table 0 file 5); lib:rscache's,
 *  freed by RSCache_Dat1DiskArchiveFree. */
struct RSCache_Dat1DiskArchive*
PlatformXIOJag_VersionList(struct PlatformXIOJag* jag);

/** Table 1 file `model_id`, or NULL when the archive has no such model. */
struct RSCache_Dat1DiskArchive*
PlatformXIOJag_Model(
    struct PlatformXIOJag* jag,
    int model_id);

/** Table 2 file `archive_id`, or NULL when there is no such archive. */
struct RSCache_Dat1DiskArchive*
PlatformXIOJag_AnimBase(
    struct PlatformXIOJag* jag,
    int archive_id);

/* --- map squares --------------------------------------------------------- */

/** The squares the last rebuild named; never NULL (empty before one). */
struct RSCache_MapSquares*
PlatformXIOJag_MapSquares(struct PlatformXIOJag* jag);

/**
 * A REBUILD_NORMAL's squares and checksums (`crcs[2 * i]` terrain,
 * `[2 * i + 1]` locs; 0 = the square has no such file). Becomes the square
 * table; a file still held whose checksum matches is kept, every other is
 * forgotten. Writes the files the server must send into the `out_*` arrays
 * (at most `cap`) and returns how many: the REBUILD_GETMAPS list.
 */
int
PlatformXIOJag_MapExpect(
    struct PlatformXIOJag* jag,
    int count,
    int32_t const* squares,
    int32_t const* crcs,
    int32_t* out_kind,
    int32_t* out_x,
    int32_t* out_z,
    int cap);

/** A DATA_LAND / DATA_LOC chunk: `data_length` bytes at `offset` of a file of
 *  `total`. */
void
PlatformXIOJag_MapChunk(
    struct PlatformXIOJag* jag,
    int kind,
    int map_x,
    int map_z,
    int offset,
    int total,
    uint8_t const* data,
    int data_length);

/** DATA_LAND_DONE / DATA_LOC_DONE: the file is whole. */
void
PlatformXIOJag_MapDone(
    struct PlatformXIOJag* jag,
    int kind,
    int map_x,
    int map_z);

/**
 * Table 4 file `archive_id`: 1 with `*out` the unpacked file, or with `*out`
 * NULL when no square the rebuild named has it; 0 while it is still on its
 * way.
 */
int
PlatformXIOJag_MapPoll(
    struct PlatformXIOJag* jag,
    int archive_id,
    struct RSCache_Dat1DiskArchive** out);

#endif
