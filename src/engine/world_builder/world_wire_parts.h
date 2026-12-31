#ifndef WORLD_WIRE_PARTS_H
#define WORLD_WIRE_PARTS_H

/*
 * A world build as bytes, in two kinds of part: the REGION, which the game
 * reads into a World of its own and swaps in, and a ZONE, what is drawn of it,
 * which is put on elements the game has already. The writer is a WorldBuilder
 * with the region made, in any address space; the reader's elements are the
 * scene's that is drawn, and the region's reader says which is which.
 *
 * Writing is two passes of the same function over a ToriDraw_WireOut: counted,
 * then written into a block of that size.
 */

#include "engine/world_builder/world_builder.h"
#include "painters/painters.h"
#include "toridraw_scene_zones.h"
#include "toridraw_wire.h"
#include "toridraw_wire_sections.h"
#include "world/world_wire.h"

#include <stddef.h>
#include <stdint.h>

struct ToriMem_Group;

/* An element: its index in the writer's scene, its name (toridraw_scene_zones.h)
 * and its place, x and z from its zone's corner. */
struct WorldWireElement
{
    int32_t element;
    uint32_t name;
    struct ToriDraw_Position place;
};

void
WorldBuilder_RegionPut(
    struct WorldBuilder* builder,
    struct ToriDraw_WireOut* out);

enum WorldRegionSection
{
    WORLD_REGION_EMPTY = 0,
    WORLD_REGION_PLACES,
    WORLD_REGION_WORLD,
    WORLD_REGION_PAINTER,
    WORLD_REGION_REST,
    WORLD_REGION_SECTIONS
};

/*
 * A region on this side, for as long as anything is made of it or stands on it:
 * its bytes looked over (Begin), read into a World some units at a time, and
 * which element is which.
 */
struct WorldRegionReader
{
    struct ToriDraw_WireSection sections[WORLD_REGION_SECTIONS];
    struct ToriDraw_WireCursor cursor;
    /* The window. */
    int kind;
    int zone_x;
    int zone_z;
    int scene_size;
    int chunk_count;
    int const* chunks;
    int side;
    struct WorldZoneFacts facts;
    /* Its elements, by zone (x + z * side). */
    int element_count;
    int32_t* zone_first;
    void const* elements;
    struct World_WireReader world;
    struct PainterWireReader painter;
    void const* hidden;
    size_t hidden_bytes;
    /* By the writer's element index, the one here; -1 none. */
    int* map;
    int limit;
    int slots;
    /* By place, the scene's zone there: this region's own, or a carried one. */
    ToriDraw_ZoneId* zones;
    /* Where the places are read. */
    int place;
    int place_at;
};

/* `bytes` stay until all of it is read; which element is which, and how many a place
 * has (zone_first), until the End. */
void
WorldRegionReader_Begin(
    struct WorldRegionReader* self,
    void const* bytes,
    size_t size);

uint32_t
WorldRegionReader_Units(struct WorldRegionReader const* self);

/* What stands at place `place` of it is what the scene's `zone` has, name by
 * name. */
bool
WorldRegionReader_ZoneIs(
    struct WorldRegionReader const* self,
    struct ToriDraw_Scene const* scene,
    int place,
    ToriDraw_ZoneId zone);

/*
 * The next `units`, into `builder`'s world and painter, both new. `carried`, by
 * place, the same at every call: the zone whose elements the place's are, one
 * that ZoneIs, or NONE: it is given a zone of its own, of places alone. The
 * configs of the locs that sound are there.
 */
void
WorldRegionReader_Read(
    struct WorldRegionReader* self,
    struct WorldBuilder* builder,
    ToriDraw_ZoneId const* carried,
    uint32_t units);

/* Accepts one that was only zeroed. The zones are the caller's to free. */
void
WorldRegionReader_End(struct WorldRegionReader* self);

/* ---- a zone --------------------------------------------------------------- */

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

/* The region is written, and is not again: what its zones do not need is freed. */
void
WorldBuilder_RegionPutDone(struct WorldBuilder* builder);

/* It is written: what no zone still to come needs of it is freed. */
void
WorldBuilder_ZonePutDone(
    struct WorldBuilder* builder,
    int zone);

/* What a made zone says of itself before it is read. */
struct WorldZoneHead
{
    /* Of what is drawn of it: the same bytes, the same number. */
    uint64_t content;
    int32_t zone;
    int32_t models;
    /* Its models' faces, for what it will take on a GPU. */
    int32_t faces;
    /* It lacks something a later build may have (WorldZoneFacts_Lacks). */
    int32_t lacks;
};

/* A zone being read onto its elements. */
struct WorldZoneReader
{
    struct ToriDraw_WireIn in;
    struct WorldZoneHead head;
    int32_t const* elements;
    int at;
    struct ToriMem_Group* mem;
};

/* `bytes` stay until the End. */
void
WorldZoneReader_Begin(
    struct WorldZoneReader* self,
    void const* bytes,
    size_t size);

/* The models that begin before byte `to`, onto the elements the region it was
 * made of gives them, in `live`'s scene; true with the last. The ids of
 * sequences it wants and nobody has yet are noted (WorldBuilder_SequencesWanted). */
bool
WorldZoneReader_Read(
    struct WorldZoneReader* self,
    struct WorldBuilder* live,
    struct WorldRegionReader const* region,
    size_t to);

/* Accepts one that was only zeroed, or not read to its end. */
void
WorldZoneReader_End(struct WorldZoneReader* self);

#endif
