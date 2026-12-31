/*
 * cs2_commands_v1: OldSchool before 241. The Grand Exchange values are on the
 * int stack; mobile_keyboardshowstring takes (string, int).
 */

#include "cs2_commands_forms.h"

static const struct RSCache_CS2CommandSig cs2_commands_v1_sigs[] = {
    CS2_COMMANDS_LAUNCH_GENERATED,
    { 3905, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false }, /* stockmarket_getofferprice */
    { 3908, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false }, /* stockmarket_getoffercompletedgold */
    { 3925, cs2_commands_one_int, 1, cs2_commands_one_int, 1, false }, /* tradingpost_getofferprice */
    { 3932, cs2_commands_one_int, 1, cs2_commands_two_ints, 2, false }, /* stockmarket_value */
    { 6522, cs2_commands_keyboard_v1, 2, NULL, 0, false }, /* mobile_keyboardshowstring */
};

const struct RSCache_CS2CommandsForm cs2_commands_v1 = {
    .name = "cs2_commands_v1",
    .sigs = cs2_commands_v1_sigs,
    .sig_count = (int)(sizeof(cs2_commands_v1_sigs) / sizeof(cs2_commands_v1_sigs[0])),
};
