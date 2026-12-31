/* The state of what exists so far, in compare/digest.h's words. */
#include "compare/digest.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/rs_cs2_host.h"
#include "game/rs_player_stats.h"
#include "game/world_changes.h"
#include "interface/interface.h"
#include "playerdata/inventories.h"
#include "playerdata/stats.h"
#include "playerdata/variables.h"

#include <assert.h>

int
GameCore_ServerTickCount(struct GameCore const* core)
{
    assert(core);
    return core->server_tick_count;
}

struct Digest
GameCore_CalculateDigest(
    struct GameCore const* core,
    FILE* dump)
{
    struct Digest digest = { .logic_cycle = core->step_count };
    uint64_t places = 0;

    assert(core);
    Digest_SetDomain(
        &digest, DIGEST_VARPS, Digest_Varps(PlayerData_GetVarps(core->player_data), dump));
    Digest_SetDomain(
        &digest,
        DIGEST_VARPS_SERVER,
        Digest_VarpsServer(PlayerData_GetVarps(core->player_data), dump));
    Digest_SetDomain(
        &digest, DIGEST_INVS, Digest_Invs(PlayerData_GetInventories(core->player_data), dump));
    Digest_SetDomain(
        &digest, DIGEST_STATS, Digest_Stats(PlayerData_GetStats(core->player_data), dump));
    GameCore_DigestWorld(core, &digest, dump);
    Digest_SetDomain(&digest, DIGEST_CS2, Digest_Cs2(PlayerData_GetVarcs(core->player_data), dump));
    digest.client_clock = core->cs2->client_clock;
    if( core->interface )
    {
        Digest_SetDomain(
            &digest, DIGEST_UI, Digest_Ui(Interface_GetTree(core->interface), &places, dump));
        Digest_SetDomain(&digest, DIGEST_UI_PLACE, places);
    }
    return digest;
}

void
GameCore_PrintDigest(
    struct GameCore const* core,
    FILE* dump)
{
    struct Digest const digest = GameCore_CalculateDigest(core, dump);

    Digest_PrintLine(&digest, core->server_tick_count);
}
