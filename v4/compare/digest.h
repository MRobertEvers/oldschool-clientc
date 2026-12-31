#ifndef V4_COMPARE_DIGEST_H
#define V4_COMPARE_DIGEST_H

/*
 * The yardstick: one 64-bit value for each of ten domains of the client's state, so that two
 * clients that play the same recording can be compared after every server tick
 * (v4/tools/compare.py). Test equipment: the platform calls it for a replay that was asked for
 * digests, the game never does.
 *
 * A digest is of what the SERVER made true, and of what scripts kept. What a client works out in
 * order to draw is left out: layout, interpolation, animation phase, scene handles. Collections
 * whose order in memory is that in which they were allocated are added up without order; the npc
 * list, whose order is state, is hashed in order.
 *
 * THE MOMENT. The digest of tick T is of the state after every server packet of the ticks before T
 * and before any packet of T, a tick ending with its SERVER_TICK_END. So the first is T = 1 and the
 * last is the number of ticks in the recording. In frames, of one client cycle (20 ms) each:
 *
 *     the game begins in cycle 0, the one in which the login is answered and the first packets
 *     come; in cycle n every packet with t_ms <= n * 20 is handed over (t_ms: the recording's time;
 *     a silence
 *       of 5 s or more is cut to 5 s: then the time jumps to the next packet's);
 *     cycle n runs: packets, scripts, what the cycle itself does (timers), the scripts of that;
 *     whatever had to be loaded for it is there, and what waited for that has been done. The clock
 *       stands meanwhile: no cycle runs, no packet comes;
 *     was the last packet of tick T - 1 in it, the digest of T is taken now, before cycle n + 1. If
 *     two
 *       ticks end in one cycle, the packets of the second wait for that and come in cycle n + 1.
 *
 * The scripts' clock (clientclock) is then 104 + n, less the cycles that ended with a tick open: in
 * those no timer runs (over a whole recording that is 0 to 10). A tick is open from its first
 * packet that latches (gameproto_packet_latches) to its SERVER_TICK_END.
 *
 * What the recorder did himself is in the recording too, and v3 plays two things of it, right
 * behind the packet they came after: he answered a chatbox prompt (RESUME_P_*DIALOG: the prompt
 * closes, script meslayer_close(1, 1, 0)), and he changed his window's class (WINDOW_STATUS). At a
 * recorded RECONNECT, or a world hop, the comparison ends.
 *
 * A client that takes it some cycles off differs in `cs2` and `ui`, whose scripts read the clock.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct GameProtoRevTable;
struct InvManager;
struct RS_EntitySync;
struct RS_PlayerStats;
struct RS_RebuildRegion;
struct UITree;
struct VarCManager;
struct VarPManager;
struct World;

enum DigestDomain
{
    DIGEST_VARPS = 0,
    DIGEST_INVS,
    DIGEST_STATS,
    DIGEST_UI,
    DIGEST_CS2,
    DIGEST_PLAYERS,
    DIGEST_PLAYER_TABLE,
    DIGEST_NPCS,
    DIGEST_ZONES,
    DIGEST_SCENE,
    /* v3 has it not: `ui` with every node named by its place, and of what is open alone
     * (Digest_Ui). */
    DIGEST_UI_PLACE,
    /* Nor this: `varps` as the server said them, without what scripts wrote
     * (Digest_VarpsServer). */
    DIGEST_VARPS_SERVER,
    DIGEST_COUNT
};

/* Zeroed, then filled with Digest_SetDomain. A domain that was not set is not printed. */
struct Digest
{
    uint64_t v[DIGEST_COUNT];
    bool has[DIGEST_COUNT];
    /* Printed, not compared: the scripts' clock, and the cycles since the start. */
    int client_clock;
    unsigned long long logic_cycle;
};

/* Each writes to `dump` what it hashed, one item a line, the item's name first; NULL: no dump. A
 * dump holds what players wrote, so it stays on this machine. */
uint64_t
Digest_Varps(
    struct VarPManager const* varps,
    FILE* dump);
uint64_t
Digest_VarpsServer(
    struct VarPManager const* varps,
    FILE* dump);
uint64_t
Digest_Invs(
    struct InvManager const* invs,
    FILE* dump);
uint64_t
Digest_Stats(
    struct RS_PlayerStats const* stats,
    FILE* dump);
/* v3's value names the parent of a node by its id. If that parent is itself made by a script, its
 * id only counts what was made before it, and headbars and labels count too: the same interface in
 * two clients, or drawn and not drawn in one, has another value. `*out_places` is without that.
 *
 * It also leaves out every interface that is not open now: each node under a root that is
 * mount-hidden. When a packet names a component of such a one, the real client and v4 unpack it,
 * and v3 keeps the value beside the tree; and what stays open while its top is away v3 throws away
 * and makes anew. What was written into one counts from the moment it is opened. What is open and
 * where is hashed as well, so an interface that only one client has open is a difference. The dump
 * has the nodes that were left out as `uishut`, and how many.
 *
 * compare.py takes the interfaces as equal if one of the two values is, and says so if it was the
 * second alone. */
uint64_t
Digest_Ui(
    struct UITree const* tree,
    uint64_t* out_places,
    FILE* dump);
/* What scripts keep between them: the varcs. */
uint64_t
Digest_Cs2(
    struct VarCManager const* varcs,
    FILE* dump);
uint64_t
Digest_Players(
    struct World const* world,
    struct RS_EntitySync const* sync,
    FILE* dump);
/* What the decoder of PLAYER_INFO keeps: a wrong one shows only when the next packet is misread.
 * Only for a revision whose table has player_info_state_save. */
uint64_t
Digest_PlayerTable(
    struct GameProtoRevTable const* rev,
    FILE* dump);
uint64_t
Digest_Npcs(
    struct World const* world,
    struct RS_EntitySync const* sync,
    FILE* dump);
uint64_t
Digest_Zones(
    struct World const* world,
    FILE* dump);
/* `loaded`: a map has been put in since the start. */
uint64_t
Digest_Scene(
    struct World const* world,
    struct RS_RebuildRegion const* region,
    bool loaded,
    FILE* dump);

void
Digest_SetDomain(
    struct Digest* digest,
    enum DigestDomain domain,
    uint64_t value);
/* "varps", "invs", "stats", "ui", "cs2", "players", "ptable", "npcs", "zones", "scene",
 * "uiplace", "varserv". */
char const*
Digest_Name(enum DigestDomain domain);
/* v3's line, on stderr: replay: digest tick=<T> <domain>=<hex> ... (clientclock <n>, logic cycle
 * <n>) */
void
Digest_PrintLine(
    struct Digest const* digest,
    int tick);

#endif
