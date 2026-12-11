/*
 * cs2_commands_launch_v1: the OldSchool launch build (revision 1, February
 * 2013). v1's rows (none of those commands exists in the launch client; the
 * shapes are the pre-241 ones), and the shapes its ScriptRunner gives the
 * commands that changed after it -- see cs2_commands_forms.h. The same
 * shapes as the cs2vm2 dialect OSRS_1 (src/cs2vm2/cs2vm2_opcode_stack.gen.h,
 * the _V1 and OSRS1_ rows), which test-cs2-dialect-osrs1 checks against
 * every script of cache.osrs1.
 */

#include "cs2_commands_forms.h"

static const enum RSCache_CS2_ProtoId cs2_commands_launch_v1_xy[] = { RSCACHE_CS2_PROTO_X,
                                                                     RSCACHE_CS2_PROTO_Y };
static const enum RSCache_CS2_ProtoId cs2_commands_launch_v1_wh[] = { RSCACHE_CS2_PROTO_WIDTH,
                                                                     RSCACHE_CS2_PROTO_HEIGHT };
static const enum RSCache_CS2_ProtoId cs2_commands_launch_v1_xy_com[] = {
    RSCACHE_CS2_PROTO_X, RSCACHE_CS2_PROTO_Y, RSCACHE_CS2_PROTO_COMPONENT
};
static const enum RSCache_CS2_ProtoId cs2_commands_launch_v1_wh_com[] = {
    RSCACHE_CS2_PROTO_WIDTH, RSCACHE_CS2_PROTO_HEIGHT, RSCACHE_CS2_PROTO_COMPONENT
};
static const enum RSCache_CS2_ProtoId cs2_commands_launch_v1_one_string[] = {
    RSCACHE_CS2_PROTO_STRING
};

static const struct RSCache_CS2CommandSig cs2_commands_launch_v1_sigs[] = {
    { 1000, cs2_commands_launch_v1_xy, 2, NULL, 0, true },      /* cc_setposition */
    { 1001, cs2_commands_launch_v1_wh, 2, NULL, 0, true },      /* cc_setsize */
    { 2000, cs2_commands_launch_v1_xy_com, 3, NULL, 0, false }, /* if_setposition */
    { 2001, cs2_commands_launch_v1_wh_com, 3, NULL, 0, false }, /* if_setsize */
    { 3201, cs2_commands_one_int, 1, NULL, 0, false },          /* sound_song */
    { 3601, cs2_commands_one_int, 1, cs2_commands_launch_v1_one_string, 1, false }, /* friend_getname */
    { 3622, cs2_commands_one_int, 1, cs2_commands_launch_v1_one_string, 1, false }, /* ignore_getname */
    { 5003, cs2_commands_one_int, 1, cs2_commands_launch_v1_one_string, 1, false }, /* history text */
    { 5004, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false },              /* history type */
    { 5008, cs2_commands_launch_v1_one_string, 1, NULL, 0, false }, /* chat_sendpublic */
    { 5010, cs2_commands_one_int, 1, cs2_commands_launch_v1_one_string, 1, false }, /* history name */
    { 5011, cs2_commands_one_int, 1, cs2_commands_launch_v1_one_string, 1, false }, /* history channel */
    { 5017, NULL, 0, cs2_commands_one_int, 1, false }, /* chat_gethistorylength */
    { 3905, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false },  /* stockmarket_getofferprice */
    { 3908, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false },  /* stockmarket_getoffercompletedgold */
    { 3925, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false },  /* tradingpost_getofferprice */
    { 3932, cs2_commands_one_int, 1, cs2_commands_two_ints, 2, false }, /* stockmarket_value */
    { 6522, cs2_commands_keyboard_v1, 2, NULL, 0, false },              /* mobile_keyboardshowstring */
};

const struct RSCache_CS2CommandsForm cs2_commands_launch_v1 = {
    .name = "cs2_commands_launch_v1",
    .sigs = cs2_commands_launch_v1_sigs,
    .sig_count = (int)(sizeof(cs2_commands_launch_v1_sigs) / sizeof(cs2_commands_launch_v1_sigs[0])),
};
