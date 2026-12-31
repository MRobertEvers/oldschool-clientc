/*
 * toridraw_trunc_div.h against the divide it replaces.
 *
 *   make -C src test-toridraw-trunc-div
 *
 * Every boundary a quotient can sit on (n = k*z - 1 .. k*z + 1 for both signs
 * of n and k), then random operands over the ranges toridraw_cull_point_contains
 * feeds it: a 64-bit numerator (a camera-space extent times the projection's
 * cot, scaled), a positive depth, a screen coordinate plus or minus a margin.
 * The predicate must equal `n / z <= k` / `n / z >= k` -- C's truncating
 * divide -- on every one.
 */
#include "toridraw_trunc_div.h"

#include <stdint.h>
#include <stdio.h>

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;

static uint64_t
rng(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return g_rng;
}

static long long
range(long long lo, long long hi)
{
    return lo + (long long)(rng() % (uint64_t)(hi - lo + 1));
}

static int
check(long long n, long long z, long long k)
{
    int bad = 0;
    if( toridraw_trunc_div_le(n, z, k) != (n / z <= k) )
    {
        printf("FAIL le n=%lld z=%lld k=%lld\n", n, z, k);
        bad = 1;
    }
    if( toridraw_trunc_div_ge(n, z, k) != (n / z >= k) )
    {
        printf("FAIL ge n=%lld z=%lld k=%lld\n", n, z, k);
        bad = 1;
    }
    return bad;
}

int
main(void)
{
    long long checked = 0;
    int bad = 0;

    for( long long z = 1; z <= 40; z++ )
        for( long long k = -30; k <= 30; k++ )
            for( long long d = -1; d <= 1; d++ )
                for( long long q = k - 1; q <= k + 1; q++ )
                {
                    bad |= check(q * z + d, z, k);
                    bad |= check(-(q * z + d), z, k);
                    checked += 2;
                }
    for( int i = 0; i < 4000000; i++ )
    {
        long long const z = range(1, (long long)1 << 31);
        long long const k = range(-(1 << 20), 1 << 20);
        long long n;
        switch( i & 3 )
        {
        case 0: n = range(-((long long)1 << 56), (long long)1 << 56); break;
        case 1: n = range(-((long long)1 << 24), (long long)1 << 24); break;
        case 2: n = k * z + range(-z, z); break;
        default: n = -(k * z) + range(-z, z); break;
        }
        bad |= check(n, z, k);
        checked++;
    }
    printf("toridraw_trunc_div: %lld cases, %s\n", checked, bad ? "FAILED" : "all agree with the divide");
    return bad;
}
