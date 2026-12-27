#ifndef COOP_TEST_H
#define COOP_TEST_H

/* What the module tests share: a check that names itself, and a parcel of one
 * number. */

#include "coop/coop_parcel.h"
#include "mem/torirs_mem.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int g_failures;

#define CHECK(condition, what)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what);                                  \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static inline struct CoopParcel*
number(uint32_t value)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(value));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, &value, sizeof(value));
    return parcel;
}

static inline uint32_t
number_of(struct CoopParcel const* parcel)
{
    return *COOP_PARCEL_READ_ROOT(parcel, uint32_t);
}

/* Every test frees what it made: a module that leaks fails its own test. */
static inline int
test_end(char const* name)
{
    ToriMem_PagePoolRelease();
    CHECK(ToriMem_LiveTotal() == 0, "something was not freed");
    printf("%s: %s\n", name, g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}

#endif
