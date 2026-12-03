#ifndef TORIDRAW_TRUNC_DIV_H
#define TORIDRAW_TRUNC_DIV_H

/*
 * A truncating quotient compared with a bound, without the divide.
 *
 * C's `n / z` truncates toward zero. For z > 0 and every integer k:
 *
 *     trunc(n / z) <= k   <=>   n <  (k + 1) * z    (n >= 0: the floor)
 *                         <=>   n <=  k      * z    (n <  0: the ceiling)
 *     trunc(n / z) >= k   <=>   n >=  k      * z    (n >= 0)
 *                         <=>   n >  (k - 1) * z    (n <  0)
 *
 * Exact on every input whose products fit in a long long -- the same
 * predicate the divide answered, bit for bit, not an approximation. On ARMv7
 * a 64-bit divide is a call into the run-time library (__aeabi_ldivmod ->
 * __divmoddi4) and a 64-bit multiply is two instructions.
 *
 * toridraw_trunc_div_test.c checks both against the divide.
 */

#include <assert.h>
#include <stdbool.h>

static inline bool
toridraw_trunc_div_le(long long n, long long z, long long k)
{
    assert(z > 0);
    return n >= 0 ? n < (k + 1) * z : n <= k * z;
}

static inline bool
toridraw_trunc_div_ge(long long n, long long z, long long k)
{
    assert(z > 0);
    return n >= 0 ? n >= k * z : n > (k - 1) * z;
}

#endif
