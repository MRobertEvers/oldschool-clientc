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
    { 3905, NULL, -1, NULL, 0, false }, /* stockmarket_getofferprice */ \
        { 3908, NULL, -1, NULL, 0, false }, /* stockmarket_getoffercompletedgold */ \
        { 3925, NULL, -1, NULL, 0, false }, /* tradingpost_getofferprice */ \
        { 3932, NULL, -1, NULL, 0, false } /* stockmarket_value */

/* The commands only the launch build (cs2_commands_launch_v1) reshapes, as
 * the generated rows: every later form lists them so an earlier launch
 * override does not survive a profile change. */
#define CS2_COMMANDS_LAUNCH_GENERATED \
    { 1000, NULL, -1, NULL, 0, false }, /* cc_setposition */ \
        { 1001, NULL, -1, NULL, 0, false }, /* cc_setsize */ \
        { 2000, NULL, -1, NULL, 0, false }, /* if_setposition */ \
        { 2001, NULL, -1, NULL, 0, false }, /* if_setsize */ \
        { 3201, NULL, -1, NULL, 0, false }, /* sound_song */ \
        { 3601, NULL, -1, NULL, 0, false }, /* friend_getname */ \
        { 3622, NULL, -1, NULL, 0, false }, /* ignore_getname */ \
        { 5003, NULL, -1, NULL, 0, false }, /* chat_gethistory_bytypeandline_pre195 */ \
        { 5004, NULL, -1, NULL, 0, false }, /* chat_gethistory_byuid_pre195 */ \
        { 5008, NULL, -1, NULL, 0, false }, /* chat_sendpublic */ \
        { 5010, NULL, -1, NULL, 0, false }, /* chat_sendclan */ \
        { 5011, NULL, -1, NULL, 0, false }, /* chat_gethistoryclan */ \
        { 5017, NULL, -1, NULL, 0, false } /* chat_gethistorylength */
