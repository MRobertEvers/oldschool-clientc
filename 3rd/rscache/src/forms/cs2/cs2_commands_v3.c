/*
 * cs2_commands_v3: OldSchool 243 on. The Grand Exchange values on the long
 * stack; mobile_keyboardshowstring takes (string, int, int) -- script 1838
 * pushes the third. The generated table still has 242's 6522, so this form
 * states it.
 */

#include "cs2_commands_forms.h"

static const struct RSCache_CS2CommandSig cs2_commands_v3_sigs[] = {
    CS2_COMMANDS_LAUNCH_GENERATED,
    CS2_COMMANDS_GE_LONGS,
    { 6522, cs2_commands_keyboard_v2, 3, NULL, 0, false }, /* mobile_keyboardshowstring */
};

const struct RSCache_CS2CommandsForm cs2_commands_v3 = {
    .name = "cs2_commands_v3",
    .sigs = cs2_commands_v3_sigs,
    .sig_count = (int)(sizeof(cs2_commands_v3_sigs) / sizeof(cs2_commands_v3_sigs[0])),
};
