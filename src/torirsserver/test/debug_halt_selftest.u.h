/*
 * The script debugger's halt gates, in a built world (docs/SCRIPT_DEBUGGER.md
 * §4). test-torirsserver-dap drives the debugger over its socket with no
 * world; this is the other half: a real npc and the real player in a zone the
 * registry holds, ticked by ToriRSServer_WorldTick.
 *
 *  - a halted npc takes no turn and does not move, and its deadlines wait
 *    (they move a tick later each tick it is held);
 *  - a halted player takes no turn and their deadlines wait too;
 *  - nothing outside can step into the zone;
 *  - once released, the clocks run again from where they were.
 *
 * `TORIRSSERVER_SELFTEST_DEBUG_HALT_ONLY=1` runs it alone.
 */

#include "../torirs_server_debug.h"
#include "../torirs_server_debug_halt.h"
#include "../torirs_server_mapinstance.h"
#include "../torirs_server_zone.h"

static void
selftest_debug_halt(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* player)
{
    struct ToriRSServerDebugHalt halt;
    struct ToriRSServerDebugHalt* const saved_halt = srv->debug_halt;
    struct ToriRSServerNpc* npc = NULL;
    int slot = -1;
    int x;
    int z;
    int level;
    int zone;
    int roam;
    int delay;
    int player_delay;
    int const ticks = 10;

    fprintf(stderr, "ToriRSServer selftest: the script debugger's halt gates\n");
    for( int i = 0; i < srv->npc_slot_max && slot < 0; i++ )
    {
        struct ToriRSServerNpc* n = &srv->npcs[i];

        if( n->active && n->def && n->death_tick < 0 && !n->active_script &&
            ToriRSServer_MapInstanceFind(n->x, n->z) <= 0 )
            slot = i;
    }
    SELFTEST_CHECK(slot >= 0, "the world has an idle npc to halt");
    if( slot < 0 )
        return;
    npc = &srv->npcs[slot];
    x = npc->x;
    z = npc->z;
    level = npc->level;
    zone = ToriRSServer_ZoneIndex(x, z, level);

    ToriRSServer_DebugHaltInit(&halt, ToriRSServer_MapInstanceFind);
    srv->debug_halt = &halt;
    ToriRSServer_DebugHaltSetActive(&halt);

    /* The player stands in the same zone: halted with the npc. */
    selftest_park_player(srv, x, z);
    selftest_tick(srv);

    npc->next_roam_tick = srv->tick + 3;
    npc->delayed_until = srv->tick + 2;
    roam = npc->next_roam_tick;
    delay = npc->delayed_until;
    player->delayed_until = srv->tick + 4;
    player_delay = player->delayed_until;
    ToriRSServer_DebugHaltHoldZone(&halt, zone, srv->tick);

    for( int i = 0; i < ticks; i++ )
        selftest_tick(srv);
    SELFTEST_CHECK(npc->x == x && npc->z == z && npc->level == level,
                   "a halted npc stays where it was (%d,%d now %d,%d)", x, z, npc->x, npc->z);
    SELFTEST_CHECK(npc->next_roam_tick == roam + ticks,
                   "its roam waits a tick per halted tick (%d, then %d)", roam, npc->next_roam_tick);
    SELFTEST_CHECK(npc->delayed_until == delay + ticks,
                   "its delay waits too (%d, then %d)", delay, npc->delayed_until);
    SELFTEST_CHECK(player->delayed_until == player_delay + ticks,
                   "a halted player's delay waits (%d, then %d)", player_delay,
                   player->delayed_until);
    SELFTEST_CHECK(ToriRSServer_DebugHaltRefusesStep((x & ~7) - 1, z, x & ~7, z, level),
                   "nothing outside steps into the halted zone");
    SELFTEST_CHECK(!ToriRSServer_DebugHaltRefusesStep(x, z, x, z, level),
                   "inside it, the debugger's own moves are not refused");

    ToriRSServer_DebugHaltReleaseZone(&halt, zone);
    selftest_tick(srv);
    SELFTEST_CHECK(player->delayed_until == player_delay + ticks,
                   "released, the player's delay runs from where it was");
    SELFTEST_CHECK(npc->next_roam_tick <= roam + ticks || npc->next_roam_tick > srv->tick,
                   "released, the npc's roam clock runs again");

    srv->debug_halt = saved_halt;
    ToriRSServer_DebugHaltSetActive(saved_halt);
    ToriRSServer_DebugHaltFree(&halt);
    player->delayed_until = 0;
    selftest_park_player(srv, g_home_x, g_home_z);
    selftest_tick(srv);
}
