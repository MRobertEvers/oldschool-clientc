#ifndef RSCACHE_FORMS_CS2_COMMANDS_FORMS_H
#define RSCACHE_FORMS_CS2_COMMANDS_FORMS_H

/*
 * CS2 command signatures that differ between revisions.
 *
 * The command table (src/cs2/cs2_command.gen.h) is generated from one era's
 * sources; a few commands changed their stack shape at a known revision. A
 * commands form lists, for each such command, the shape a revision's client
 * has; RSCache_CS2_CommandApplyForm installs it as overrides ahead of the
 * generated table.
 *
 *   form              3905/3908/3925 (GE values)  3932     6522 keyboard
 *   cs2_commands_v1   -> int                      -> int,int (string, int)
 *   cs2_commands_v2   -> long (generated row)     -> int,long (string, int)
 *   cs2_commands_v3   -> long (generated row)     -> int,long (string, int, int)
 *
 * OldSchool 241 moved the Grand Exchange values to the long stack; 243 gave
 * mobile_keyboardshowstring a third int (script 1838 pushes it).
 *
 *   cs2_commands_launch_v1   the OldSchool launch build (revision 1): v1's
 *                            rows, and the launch client's shapes for the
 *                            commands whose stack changed after it (the
 *                            cs2vm2 dialect OSRS_1's _V1 families and its
 *                            OSRS1_ chat-history reads; tools/cs2_gen_opcodes/
 *                            canonical.py, VERSIONED / OSRS1_FAMILIES):
 *                              1000 / 1001  (x, y) / (w, h): no layout modes
 *                              2000 / 2001  the same, then the component
 *                              3201         sound_song (song)
 *                              3601 / 3622  friend/ignore_getname -> string
 *                              5003 / 5004 / 5010 / 5011
 *                                           (line) -> text / type / name /
 *                                           channel of a history line
 *                              5008         chat_sendpublic (string)
 *                              5017         chat_gethistorylength -> int
 *                            Every other form lists those opcodes as the
 *                            generated row, so applying one profile after
 *                            another leaves no launch shape behind.
 *
 * RSCACHE_CS2_COMMANDS_LATEST is the content tree's era. It is for a caller
 * with no cache to take a revision from (a compiler run on source alone) that
 * wants that era's shapes, and names it; a profile always goes through its
 * table's slot (RSCache_CS2_CommandApplyProfile).
 */

#include "../../cs2/cs2_types.h"

#include <stdbool.h>

struct RSCache_CS2CommandSig
{
    int opcode;
    /** Argument prototypes, or `arg_count < 0`: the generated row's shape
     *  (any override for the opcode is dropped). */
    const enum RSCache_CS2_ProtoId* args;
    int arg_count;
    const enum RSCache_CS2_ProtoId* defs;
    int def_count;
    /** The `.cc_*` form is accepted (as the generated cc_ rows are). */
    bool dot_capable;
};

struct RSCache_CS2CommandsForm
{
    const char* name;
    const struct RSCache_CS2CommandSig* sigs;
    int sig_count;
};

extern const struct RSCache_CS2CommandsForm cs2_commands_v1;
extern const struct RSCache_CS2CommandsForm cs2_commands_v2;
extern const struct RSCache_CS2CommandsForm cs2_commands_v3;
extern const struct RSCache_CS2CommandsForm cs2_commands_launch_v1;

/** The content tree's era (OldSchool 243). */
#define RSCACHE_CS2_COMMANDS_LATEST (&cs2_commands_v3)

#endif
