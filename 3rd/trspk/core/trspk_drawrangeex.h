#ifndef TRSPK_DRAWRANGEEX_H
#define TRSPK_DRAWRANGEEX_H

#include "trspk_ibo.h"

#include <stdint.h>

struct TRSPK_DrawRangeList;
struct TRSPK_IBOChain;
struct TRSPK_Triangles;

/* The chain's indices into `dst`, and its draw ranges: one per run of equal
 * triangle configs within a node. A group whose `triangles_by_group` entry is
 * NULL has no configs to split on: each of its nodes is one range. */
uint32_t
trspk_drawrangeex_build16(
    struct TRSPK_DrawRangeList* draw_ranges,
    const struct TRSPK_Triangles* const triangles_by_group[TRSPK_DRAW_GROUP_COUNT],
    const struct TRSPK_IBOChain* ibo_chain,
    uint16_t* dst);

uint32_t
trspk_drawrangeex_build32(
    struct TRSPK_DrawRangeList* draw_ranges,
    const struct TRSPK_Triangles* const triangles_by_group[TRSPK_DRAW_GROUP_COUNT],
    const struct TRSPK_IBOChain* ibo_chain,
    uint32_t* dst);

#endif
