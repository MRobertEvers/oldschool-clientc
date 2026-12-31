#ifndef RS_CS1_HOST_H
#define RS_CS1_HOST_H

#include "cs1vm/cs1vm.h"
#include "game/rs_player_stats.h"

#include <stdbool.h>

struct UITree;
struct CacheProvider;
struct InvManager;
struct VarPManager;

/*
 * Game-side CS1VM host: resolves the VM's state reads against the UI tree, the
 * inventory/varp managers, and the player stat store. Mirrors RS_CS2Host —
 * never reads disk and never waits.
 */
struct RS_CS1Host
{
    struct UITree* tree;
    struct CacheProvider* provider;
    struct InvManager* invs;          /* may be NULL */
    struct VarPManager* varps;        /* may be NULL */
    struct RS_PlayerStats* stats;     /* may be NULL -> defaults */

    struct CS1VM vm;

    /*
     * Put the interface group of `component_id` into the tree NOW, from
     * resident interface data; false when the cache has no such group. The
     * app's (dat2: GroupMount_Inline). An inventory opcode that names a
     * component of a group that is not mounted calls it and reads the
     * component, as the reference decodes the group synchronously
     * (Statics.method4840 op 4 -> method7918). NULL (dat1, a test): the
     * component's own container is counted, mounted or not.
     */
    bool (*mount_group)(void* user, int component_id);
    void* mount_user;
};

void
RS_CS1Host_Init(
    struct RS_CS1Host* host,
    struct UITree* tree,
    struct CacheProvider* provider,
    struct InvManager* invs,
    struct VarPManager* varps,
    struct RS_PlayerStats* stats);

/** CS1VM host_exec callback. Expects CS1VM_USER(vm) == RS_CS1Host*. */
void
RS_CS1Host_Exec(
    struct CS1VM* vm,
    struct CS1VM_HostRequest* request);

/** getIfActive for one component; one without scripts is not active. */
bool
RS_CS1Host_ComponentActive(
    struct RS_CS1Host* host,
    int component);

/** getIfVar for %N substitution; 0 for a component without scripts. */
int
RS_CS1Host_ComponentValue(
    struct RS_CS1Host* host,
    int component,
    int script_index);

/** Evaluate every component that carries value scripts, into the active state
 *  and the %N values its node keeps: what the reference does as it draws. True
 *  when one of them is not what it was. */
bool
RS_CS1Host_EvalTree(struct RS_CS1Host* host);

#endif /* RS_CS1_HOST_H */
