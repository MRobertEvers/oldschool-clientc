#ifndef TORIDRAW_WIRE_SECTIONS_H
#define TORIDRAW_WIRE_SECTIONS_H

/*
 * A stream read a little at a time: as SECTIONS of items, so many of them a
 * unit, so that how many units there are is known before the first is read and
 * the reading can stop between any two. A section with no items has no unit.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

struct ToriDraw_WireSection
{
    uint8_t const* at;
    uint32_t count;
    uint32_t per_unit;
};

/* Where the reading is: a section, and units of it read. */
struct ToriDraw_WireCursor
{
    int section;
    uint32_t units;
};

static inline uint32_t
ToriDraw_WireSectionUnits(struct ToriDraw_WireSection const* section)
{
    assert(section->count == 0 || section->per_unit > 0);
    return section->count ? (section->count + section->per_unit - 1u) / section->per_unit : 0u;
}

static inline uint32_t
ToriDraw_WireSectionsUnits(
    struct ToriDraw_WireSection const* sections,
    int count)
{
    uint32_t units = 0;

    for( int i = 0; i < count; i++ )
        units += ToriDraw_WireSectionUnits(&sections[i]);
    return units;
}

/* The items to read next, of one section: at most *units units of it, which are
 * taken off. False: *units is used up, or there is no more. */
static inline bool
ToriDraw_WireSectionsNext(
    struct ToriDraw_WireSection const* sections,
    int count,
    struct ToriDraw_WireCursor* cursor,
    uint32_t* units,
    int* section,
    uint32_t* from,
    uint32_t* to)
{
    struct ToriDraw_WireSection const* s;
    uint32_t n;

    while( cursor->section < count &&
           cursor->units == ToriDraw_WireSectionUnits(&sections[cursor->section]) )
    {
        cursor->section++;
        cursor->units = 0;
    }
    if( cursor->section == count || *units == 0 )
        return false;
    s = &sections[cursor->section];
    n = ToriDraw_WireSectionUnits(s) - cursor->units;
    n = n < *units ? n : *units;
    *section = cursor->section;
    *from = cursor->units * s->per_unit;
    cursor->units += n;
    *units -= n;
    *to = cursor->units * s->per_unit;
    *to = *to < s->count ? *to : s->count;
    return true;
}

/* What the writer's elements are here. */
struct ToriDraw_WireMap
{
    /* By the writer's index, the index here; -1: none. */
    int const* elements;
    int limit;
    /* Above every index here. */
    int slots;
    /* The bits of an id that are its index; the others stay. */
    uint32_t index_mask;
};

/* -1: none. */
static inline int
ToriDraw_WireMapElement(
    struct ToriDraw_WireMap const* map,
    int element_id)
{
    uint32_t const index = (uint32_t)element_id & map->index_mask;

    if( element_id < 0 || index >= (uint32_t)map->limit || map->elements[index] < 0 )
        return -1;
    return (int)(((uint32_t)element_id & ~map->index_mask) | (uint32_t)map->elements[index]);
}

#endif
