#ifndef WORLD_WIRE_PARTS_H
#define WORLD_WIRE_PARTS_H

/*
 * A world build as bytes, in two kinds of part: the REGION, which the game
 * reads into a World of its own and swaps in, and a ZONE, what is drawn of it,
 * which is put on elements the game has already. The writer is a WorldBuilder
 * with the region made, in any address space; the reader's elements are the
 * scene's that is drawn, and `map` says which is which.
 *
 * Writing is two passes of the same function over a ToriDraw_WireOut: counted,
 * then written into a block of that size.
 */

#include "toridraw_wire.h"

#include <stddef.h>
#include <stdint.h>

struct WorldBuilder;

/* An element's place; its index is the writer's scene's. */
struct WorldWireElement
{
    int32_t element;
    struct ToriDraw_Position position;
};

void
WorldBuilder_RegionPut(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out);

/* What is read next: the places, some at a time, then two larger pieces. */
enum WorldRegionReaderStep
{
    WORLD_REGION_READ_WORLD = 0,
    WORLD_REGION_READ_PAINTER,
    WORLD_REGION_READ_DONE,
    WORLD_REGION_READ_PLACES,
};

struct WorldRegionReader
{
    struct ToriDraw_WireIn in;
    struct WorldBuilder* builder;
    int elements_left;
    enum WorldRegionReaderStep next;
    /* By the writer's element index, the reader's; -1 none. */
    int* map;
    int map_limit;
};

/* Into `builder`'s world, its painter and its static pool, all empty. `bytes`
 * stay until the end. The configs of the locs that sound are there. */
void
WorldRegionReader_Begin(
    struct WorldRegionReader* self,
    struct WorldBuilder* builder,
    void const* bytes,
    size_t size);

enum WorldRegionReaderStep
WorldRegionReader_Next(struct WorldRegionReader const* self);

/* That one; of the places, at most `places`. */
void
WorldRegionReader_Step(
    struct WorldRegionReader* self,
    int places);

/* Accepts one that was only zeroed. */
void
WorldRegionReader_End(struct WorldRegionReader* self);

/* ---- a zone --------------------------------------------------------------- */

/* Window zones to make, in order; ToriMem_Scene's, the caller's to free. */
struct WorldZoneQueue
{
    int* zones;
    int count;
};

/* The locs whose configs zone `zone` is made from, those whose shape lights
 * it with them: each once. Returns how many; the first `cap` in `ids`. */
int
WorldBuilder_ZoneLocs(
    struct WorldBuilder* builder,
    int zone,
    int* ids,
    int cap);

/* The models it is made from that are not made yet: those configs are there. */
int
WorldBuilder_ZoneModels(
    struct WorldBuilder* builder,
    int zone,
    int* ids,
    int cap);

/* Make and light it: its records are there. */
void
WorldBuilder_ZoneMake(
    struct WorldBuilder* builder,
    int zone);

/* It, made. */
void
WorldBuilder_ZonePut(
    struct WorldBuilder* builder,
    int zone,
    struct ToriDraw_WireOut* out);

/* It is written: what no zone still to come needs of it is freed. */
void
WorldBuilder_ZonePutDone(
    struct WorldBuilder* builder,
    int zone);

/* Read a zone onto the live builder's scene, whose window was swapped in from
 * the region it belongs to, and give it to the renderer. How many of its locs
 * stand still for a sequence, or its matrices, that is not here
 * (WorldBuilder_LocSequencesMissing). */
int
WorldBuilder_ZoneGet(
    struct WorldBuilder* live,
    struct ToriDraw_WireIn* in,
    int const* map,
    int map_limit);

#endif
