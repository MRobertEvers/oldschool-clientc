#ifndef DECOR_BUILDMAP_H
#define DECOR_BUILDMAP_H

#include <stdint.h>

enum DecorDisplacementKind
{
    DECOR_DISPLACEMENT_KIND_NONE = 0,
    DECOR_DISPLACEMENT_KIND_STRAIGHT,
    DECOR_DISPLACEMENT_KIND_DIAGONAL,
    DECOR_DISPLACEMENT_KIND_STRAIGHT_ONWALL_OFFSET,
    DECOR_DISPLACEMENT_KIND_DIAGONAL_ONWALL_OFFSET,
};

/* One wall decoration, and the tile whose wall offset displaces it. */
struct DecorBuildEntry
{
    int cell;
    int element_id;
    int8_t displacement_kind;
    int8_t orientation;
};

/*
 * A build's wall decorations: the wall offset per tile (2 bytes a cell), and
 * the decorations as a list -- a few hundred in a region -- rather than two
 * slots in every one of the 43,264 cells (16 bytes each, nearly all empty),
 * which every rebuild held until it ended.
 */
struct DecorBuildMap
{
    struct DecorBuildEntry* entries;
    int entry_count;
    int entry_cap;
    int16_t* offsets;

    int size_x;
    int size_z;
    int levels;
};

struct DecorBuildMap*
decor_buildmap_new(
    int size_x,
    int size_z,
    int levels);

void
decor_buildmap_free(struct DecorBuildMap* build_map);

int
decor_buildmap_get_wall_offset(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level);

void
decor_buildmap_set_wall_offset(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level,
    int wall_offset);

void
decor_buildmap_add_element(
    struct DecorBuildMap* build_map,
    int x,
    int z,
    int level,
    int element_id,
    int orientation,
    enum DecorDisplacementKind displacement_kind);

/* The decoration entries, in the order they were added, and the wall
 * offset of an entry's tile. */
int
decor_buildmap_entry_count(struct DecorBuildMap const* build_map);

struct DecorBuildEntry const*
decor_buildmap_entry(
    struct DecorBuildMap const* build_map,
    int index);

int
decor_buildmap_entry_wall_offset(
    struct DecorBuildMap const* build_map,
    struct DecorBuildEntry const* entry);

#endif
