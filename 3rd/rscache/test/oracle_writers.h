#ifndef RSCACHE_TEST_ORACLE_WRITERS_H
#define RSCACHE_TEST_ORACLE_WRITERS_H

/*
 * EXEMPTION (D3), for every differential oracle: the writers as the
 * pre-change code had them.
 *
 * D3 made the fixed-width writers assert that a value fits (src/rsbuffer.h,
 * "Writers"); before, p1 / p2_12 / p3_123 (and their `_at` twins) cut a value
 * to its low bits. The oracles (the `.inc` files under test/<area>_oracle) are the old code
 * verbatim and some of it relied on that -- a signed field written with p2_12,
 * a -1 written as 0xFFFF. Include this after rsbuffer.h and before the oracle
 * so the old code keeps the writers it was written against; the new code is
 * compiled in rscache_unity.c and sees the asserting ones.
 *
 * Only the writers whose behaviour changed: p1s, p2s_12 and the smart writers
 * asserted their ranges before as well.
 */

#include "rsbuffer.h"

#undef p1
#undef p2_12
#undef p3_123
#undef p1_at
#undef p2_12_at
#define p1(buffer, value) RSCache_BufferP1((buffer), (int)((unsigned)(value) & 0xffu))
#define p2_12(buffer, value) RSCache_BufferP2_12((buffer), (int)((unsigned)(value) & 0xffffu))
#define p3_123(buffer, value) RSCache_BufferP3_123((buffer), (int)((unsigned)(value) & 0xffffffu))
#define p1_at(data, offset, value) RSCache_BufferP1_at((data), (offset), (int)((unsigned)(value) & 0xffu))
#define p2_12_at(data, offset, value)                                                              \
    RSCache_BufferP2_12_at((data), (offset), (int)((unsigned)(value) & 0xffffu))
/* Spelled out by name in some oracles. Function-like macros naming the
 * function they expand to do not recurse. */
#define RSCache_BufferP1(buffer, value) RSCache_BufferP1((buffer), (int)((unsigned)(value) & 0xffu))
#define RSCache_BufferP2_12(buffer, value)                                                         \
    RSCache_BufferP2_12((buffer), (int)((unsigned)(value) & 0xffffu))
#define RSCache_BufferP3_123(buffer, value)                                                        \
    RSCache_BufferP3_123((buffer), (int)((unsigned)(value) & 0xffffffu))

#endif
