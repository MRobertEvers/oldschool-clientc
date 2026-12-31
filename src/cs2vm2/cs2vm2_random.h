#ifndef CS2VM2_RANDOM_H
#define CS2VM2_RANDOM_H

/*
 * java.util.Random, exactly: array_randomise must shuffle the way the client
 * does for the same seeds, since a script may rely on the order being stable.
 * The scripts' own `random` uses the same one, seeded by whoever owns the
 * runtime, so that a session can be run again and draw the same numbers.
 */

#include <assert.h>
#include <stdint.h>

struct CS2VM2_Random
{
    uint64_t state;
};

static inline void
CS2VM2_RandomSeed(
    struct CS2VM2_Random* random,
    int64_t seed)
{
    assert(random);
    random->state = ((uint64_t)seed ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
}

/** Its next `bits` (1..32), as Random.next. */
static inline int32_t
CS2VM2_RandomNext(
    struct CS2VM2_Random* random,
    int bits)
{
    random->state = (random->state * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1);
    return (int32_t)(int64_t)(random->state >> (48 - bits));
}

/** 0 .. bound - 1, as Random.nextInt. */
static inline int32_t
CS2VM2_RandomNextInt(
    struct CS2VM2_Random* random,
    int32_t bound)
{
    int32_t bits;
    int32_t value;

    assert(bound > 0);
    if( (bound & -bound) == bound )
        return (int32_t)(((int64_t)bound * (int64_t)CS2VM2_RandomNext(random, 31)) >> 31);
    do
    {
        bits = CS2VM2_RandomNext(random, 31);
        value = bits % bound;
        /* Java's `bits - value + (bound - 1) < 0`: the sum overflowed. */
    } while( (int64_t)bits - value + (bound - 1) > INT32_MAX );
    return value;
}

#endif
