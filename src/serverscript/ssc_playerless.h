#ifndef SRC_SERVERSCRIPT_SSC_PLAYERLESS_H
#define SRC_SERVERSCRIPT_SSC_PLAYERLESS_H

/*
 * Which npc scripts reach a command that needs a player before they have one.
 *
 * The engine runs an npc's spawn, its timer, its swing at another npc and the
 * queue entries an npc armed with NO player bound, and a command that needs one
 * (`mes`, `sound_synth`, a %varp) stops the script there: the heal, the hit or
 * the wave behind it never happens, and one line in the server's log is all
 * there is to see. A script that wants a player finds one first (`huntnext`,
 * `p_finduid`, `npc_findhero`) or asks `player_active`.
 *
 * This walks the compiled pack, every such trigger and every proc it reaches,
 * keeping one fact: is a player certainly bound here? It follows what a branch
 * on `huntnext = true` or on a proc's boolean says about that, and prunes a
 * branch on `npc_type` the trigger's own npc decides.
 */

#include "ssvm_provider.h"

struct SSC_PlayerlessFinding
{
    /** The trigger it is reached from; the first one found. */
    const struct SSVM_Script* root;
    /** The script and instruction that needs the player. */
    const struct SSVM_Script* script;
    /** The script `root` ran to get there, root last; NULL-terminated. */
    const struct SSVM_Script* chain[12];
    int pc;
    int line;
    int opcode;
};

typedef void (*SSC_PlayerlessFn)(
    void* context,
    const struct SSC_PlayerlessFinding* finding);

/** Calls `fn` once for each instruction found, in script id order of the roots.
 *  Returns how many. */
int
SSC_PlayerlessCheck(
    const struct SSVM_Provider* provider,
    SSC_PlayerlessFn fn,
    void* context);

#endif
