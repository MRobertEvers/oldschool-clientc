/*
 * Prototype lists the cs2_commands_v* forms share. Data only.
 */

#include "cs2_commands_forms.h"

#include <stddef.h>

static const enum RSCache_CS2_ProtoId cs2_commands_one_int[] = { RSCACHE_CS2_PROTO_INT };
static const enum RSCache_CS2_ProtoId cs2_commands_two_ints[] = { RSCACHE_CS2_PROTO_INT,
                                                                  RSCACHE_CS2_PROTO_INT };
static const enum RSCache_CS2_ProtoId cs2_commands_keyboard_v1[] = { RSCACHE_CS2_PROTO_STRING,
                                                                     RSCACHE_CS2_PROTO_INT };
static const enum RSCache_CS2_ProtoId cs2_commands_keyboard_v2[] = {
    RSCACHE_CS2_PROTO_STRING, RSCACHE_CS2_PROTO_INT, RSCACHE_CS2_PROTO_INT
};

/* The Grand Exchange values on the long stack: the generated rows. */
#define CS2_COMMANDS_GE_LONGS \
    { 3905, NULL, -1, NULL, 0 }, /* stockmarket_getofferprice */ \
        { 3908, NULL, -1, NULL, 0 }, /* stockmarket_getoffercompletedgold */ \
        { 3925, NULL, -1, NULL, 0 }, /* tradingpost_getofferprice */ \
        { 3932, NULL, -1, NULL, 0 } /* stockmarket_value */
