#ifndef TASK_TEST_H
#define TASK_TEST_H

/* What the module tests share: a check that names itself, and a parcel of one
 * number. */

#include "task/task_parcel.h"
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

static inline struct TaskParcel*
number(uint32_t value)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(value));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, &value, sizeof(value));
    return parcel;
}

static inline uint32_t
number_of(struct TaskParcel const* parcel)
{
    return *TASK_PARCEL_READ_ROOT(parcel, uint32_t);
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
