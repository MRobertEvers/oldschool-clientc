/*
 * cs2_commands_v2: OldSchool 241 and 242. The Grand Exchange values moved to
 * the long stack (the generated rows); mobile_keyboardshowstring still takes
 * (string, int).
 */

#include "cs2_commands_forms.h"

static const struct RSCache_CS2CommandSig cs2_commands_v2_sigs[] = {
    CS2_COMMANDS_LAUNCH_GENERATED,
    CS2_COMMANDS_GE_LONGS,
    { 6522, cs2_commands_keyboard_v1, 2, NULL, 0, false }, /* mobile_keyboardshowstring */
};

const struct RSCache_CS2CommandsForm cs2_commands_v2 = {
    .name = "cs2_commands_v2",
    .sigs = cs2_commands_v2_sigs,
    .sig_count = (int)(sizeof(cs2_commands_v2_sigs) / sizeof(cs2_commands_v2_sigs[0])),
};
