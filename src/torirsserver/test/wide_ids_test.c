/*
 * 32-bit content ids on the server (docs/PACK_REVCONFIG.md, "32-bit ids on the
 * server"), exercised with synthetic server-only ids: nothing in a real pack is
 * at or above 0x01000000 yet, so this is the only place the range runs.
 *
 *   - the id-to-slot mapping (torirs_server_idslot.h);
 *   - an inventory of ours, numbered inside the client's 15-bit field, is
 *     sent whole, and one past the field aborts;
 *   - a player's varp at 0x01000000 + n: set, read, the old 16-bit sentinel's
 *     id beside it, written to a save BY NAME and read back;
 *   - `%varp` / `.%varp` on a server-only varp, compiled and run through the
 *     real script host, the operand's secondary flag at bit 30;
 *   - `db_getfield` through a server column handle on a server-only dbtable;
 *   - obj, npc, loc, healthbar, idk and seq tables and the shop index holding a
 *     server-only record in one row, found by id;
 *   - the wire: a server-only id handed to a packet encoder aborts;
 *   - minted: a pinned id the world's stated gameval table does not name (not
 *     for varp, whose table names fewer than the cache holds), and every
 *     server-only id (ToriRSServer_ContentSymbolIsMinted).
 *
 * No cache and no content tree: the symbols come from a scratch tree this
 * writes under the build directory. Built with asserts on whatever the build
 * flavour (the wire checks ARE asserts).
 *
 *   make -C src test-torirsserver-wide-ids
 */
#include "torirs_server.h"
#include "torirs_server_wire.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "rsprot_buf.h"
#include "torirs_server_content.h"
#include "torirs_server_db.h"
#include "torirs_server_idslot.h"
#include "rscache_nameids.h"
#include "torirs_server_packcheck.h"
#include "torirs_server_save.h"
#include "torirs_server_scene.h"
#include "torirs_server_servpack.h"
#include "torirs_server_shop.h"

#include <rscache.h>
#include <datatypes/dat2_config_loc.h>

#include "ss_dbcolumn.h"
#include "ssc.h"
#include "ssvm.h"
#include "ssvm_provider.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef NDEBUG
#error "wide_ids_test checks asserts; build it without NDEBUG"
#endif

static int g_pass;
static int g_fail;

#define CHECK(cond, msg)                                                                \
    do                                                                                  \
    {                                                                                   \
        if( cond )                                                                      \
        {                                                                               \
            g_pass++;                                                                   \
            printf("  ok   %s\n", (msg));                                               \
        }                                                                               \
        else                                                                            \
        {                                                                               \
            g_fail++;                                                                   \
            printf("  FAIL %s (%s:%d)\n", (msg), __FILE__, __LINE__);                   \
        }                                                                               \
    } while( 0 )

#define WIDE_VARP (TORIRSSERVER_ID_SERVER_BASE + 5)
/* 0x0100FFFF: its low 16 bits are the old empty-slot sentinel. */
#define WIDE_VARP_SENTINEL (TORIRSSERVER_ID_SERVER_BASE + 0xFFFF)
#define LOW_VARP 7
#define WIDE_TABLE (TORIRSSERVER_ID_SERVER_BASE + 3)
#define WIDE_ROW (TORIRSSERVER_ID_SERVER_BASE + 16)
#define WIDE_COLUMN 2

/* ------------------------------------------------------------------ */
/* The mapping                                                         */
/* ------------------------------------------------------------------ */

static void
test_idslot(void)
{
    struct ToriRSServerIdSlots slots;
    int32_t client_only[] = { 0, 4, 9 };
    int32_t mixed[] = { 0, 4, 9, TORIRSSERVER_ID_SERVER_BASE + 2, TORIRSSERVER_ID_SERVER_BASE };
    int fits;

    printf("id-to-slot mapping\n");

    fits = ToriRSServer_IdSlotsFit(client_only, 3, 0, 100, 120, &slots);
    CHECK(fits, "client-range ids fit their ceiling");
    CHECK(slots.client_top == 100 && slots.server_count == 0,
          "with no server-only id the mapping is the identity up to the ceiling");
    CHECK(ToriRSServer_IdSlot(&slots, 99) == 99, "an id below the ceiling is its own slot");
    CHECK(ToriRSServer_IdSlot(&slots, 100) == -1, "an id at the ceiling maps nowhere");
    CHECK(ToriRSServer_IdSlot(&slots, TORIRSSERVER_ID_SERVER_BASE) == -1,
          "nor does a server-only id the pack does not hold");

    fits = ToriRSServer_IdSlotsFit(mixed, 5, 0, 100, 120, &slots);
    CHECK(fits, "a pack with server-only ids fits");
    CHECK(slots.client_top == 10, "client_top is one past the highest client-range id");
    CHECK(slots.server_count == 3, "server_count covers the highest server-only index");
    CHECK(ToriRSServer_IdSlot(&slots, 4) == 4, "a client-range id keeps its number as its slot");
    CHECK(ToriRSServer_IdSlot(&slots, TORIRSSERVER_ID_SERVER_BASE) == 10,
          "0x01000000 lands on client_top");
    CHECK(ToriRSServer_IdSlot(&slots, TORIRSSERVER_ID_SERVER_BASE + 2) == 12,
          "0x01000002 lands two past it");
    CHECK(ToriRSServer_IdSlot(&slots, TORIRSSERVER_ID_SERVER_BASE + 3) == -1,
          "one past the last server-only id maps nowhere");
    CHECK(ToriRSServer_IdSlot(&slots, 10) == -1,
          "a client-range id past client_top would share a server slot, so maps nowhere");
    CHECK(ToriRSServer_IdAtSlot(&slots, 12) == TORIRSSERVER_ID_SERVER_BASE + 2,
          "IdAtSlot inverts IdSlot");
    CHECK(ToriRSServer_IdAtSlot(&slots, 13) == -1, "and is -1 past the mapping");

    fits = ToriRSServer_IdSlotsFit(mixed, 5, 50, 100, 120, &slots);
    CHECK(fits && slots.client_top == 50, "client_top never drops below the floor");
    fits = ToriRSServer_IdSlotsFit(mixed, 5, 118, 118, 120, &slots);
    CHECK(!fits, "ids that need more slots than the storage has do not fit");

    ToriRSServer_IdSlotsDense(mixed, 5, &slots);
    CHECK(ToriRSServer_IdSlotsUsed(&slots) == 13,
          "a dense table holds the client range and the server-only ids after it");
    ToriRSServer_IdSlotsDense(client_only, 3, &slots);
    CHECK(ToriRSServer_IdSlotsUsed(&slots) == 10,
          "and with none it is sized exactly as before: highest id + 1");
}

/* ------------------------------------------------------------------ */
/* Per-player varps                                                    */
/* ------------------------------------------------------------------ */

/* The varp mapping a pack holding WIDE_VARP and WIDE_VARP_SENTINEL calls for,
 * with the client's varps below TORIRSSERVER_VARP_COUNT. */
static void
install_varp_mapping(void)
{
    int32_t ids[] = { LOW_VARP, WIDE_VARP, WIDE_VARP_SENTINEL };
    struct ToriRSServerIdSlots slots;
    int fits;

    /* 0xFFFF + 1 server-only slots do not fit TORIRSSERVER_VARP_SERVER_ONLY_MAX;
     * that limit is the point of the second case, so the sentinel id is
     * mapped by hand: the mapping is per-index, and an index of 0xFFFF needs
     * the storage to hold it. */
    fits = ToriRSServer_IdSlotsFit(ids, 2, TORIRSSERVER_VARP_COUNT - 1, TORIRSSERVER_VARP_COUNT,
                                   TORIRSSERVER_VARP_SLOTS, &slots);
    CHECK(fits, "a pack with one server-only varp fits the varp storage");
    ToriRSServer_VarpSlotsSet(&slots);
    fits = ToriRSServer_IdSlotsFit(ids, 3, TORIRSSERVER_VARP_COUNT - 1, TORIRSSERVER_VARP_COUNT,
                                   TORIRSSERVER_VARP_SLOTS, &slots);
    CHECK(!fits, "an index past TORIRSSERVER_VARP_SERVER_ONLY_MAX is refused, not wrapped");
}

static void
test_player_varps(struct ToriRSServerPlayer* player)
{
    struct ToriRSServerVarps varps;

    printf("player varps at 32-bit ids\n");

    install_varp_mapping();
    CHECK(ToriRSServer_VarpSlot(LOW_VARP) == LOW_VARP, "a client varp is still its own slot");
    /* client_top is the floor the pack states (the client's varp count, here
     * TORIRSSERVER_VARP_COUNT - 1), not the highest client varp it names. */
    CHECK(ToriRSServer_VarpSlots()->client_top == TORIRSSERVER_VARP_COUNT - 1,
          "client_top is the client's varp count");
    CHECK(ToriRSServer_VarpSlot(WIDE_VARP) == TORIRSSERVER_VARP_COUNT - 1 + 5,
          "the server-only varp folds on past the client range");
    CHECK(ToriRSServer_VarpAtSlot(TORIRSSERVER_VARP_COUNT - 1 + 5) == WIDE_VARP,
          "and the slot walk finds it again");

    ToriRSServer_VarpPut(player, LOW_VARP, 11);
    ToriRSServer_VarpPut(player, WIDE_VARP, 77);
    CHECK(ToriRSServer_Varp(player, WIDE_VARP) == 77, "a server-only varp reads back");
    CHECK(ToriRSServer_Varp(player, LOW_VARP) == 11, "beside a client varp");
    CHECK(ToriRSServer_Varp(player, WIDE_VARP & 0xFFFF) == 0,
          "its low 16 bits name a different varp, which is unset");

    /* The map itself, at ids a 16-bit store could not tell apart. */
    memset(&varps, 0, sizeof(varps));
    ToriRSServer_VarpsPut(&varps, WIDE_VARP_SENTINEL, 5);
    ToriRSServer_VarpsPut(&varps, 0xFFFF, 6);
    ToriRSServer_VarpsPut(&varps, 0x7FFFFFFE, 8);
    CHECK(ToriRSServer_VarpsGet(&varps, WIDE_VARP_SENTINEL) == 5,
          "0x0100FFFF stores and reads (the old sentinel's low bits)");
    CHECK(ToriRSServer_VarpsGet(&varps, 0xFFFF) == 6, "0xFFFF is an id like any other now");
    CHECK(ToriRSServer_VarpsGet(&varps, 0x7FFFFFFE) == 8, "so is the top of the int range");
    CHECK(varps.count == 3, "three distinct entries");
    ToriRSServer_VarpsPut(&varps, 0xFFFF, 0);
    CHECK(ToriRSServer_VarpsGet(&varps, WIDE_VARP_SENTINEL) == 5 && varps.count == 2,
          "removing 0xFFFF leaves 0x0100FFFF");
    ToriRSServer_VarpsFree(&varps);
}

/* ------------------------------------------------------------------ */
/* Saved by name, read back                                            */
/* ------------------------------------------------------------------ */

static int
write_text(
    const char* path,
    const char* text)
{
    FILE* file = fopen(path, "wb");

    if( !file )
        return 0;
    fputs(text, file);
    fclose(file);
    return 1;
}

static void
test_save_by_name(
    struct ToriRSServerPlayer* player,
    const char* scratch)
{
    char tree[512];
    char path[600];
    char save[600];
    char command[1200];
    FILE* file;
    char line[256];
    int named = 0;
    int numbered = 0;

    printf("a server-only varp saved by name and read back\n");

    snprintf(tree, sizeof(tree), "%s/tree", scratch);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s/configs/osrs243 %s/pack/osrs243", tree, tree,
             tree);
    CHECK(system(command) == 0, "scratch content tree made");
    /* Its id tables are pack/<rev>/, the revision meta.ini names. */
    snprintf(path, sizeof(path), "%s/meta.ini", tree);
    CHECK(write_text(path, "[cache]\nrev_name = osrs243\n"), "its meta.ini written");
    snprintf(path, sizeof(path), "%s/pack/osrs243/varp.pack", tree);
    snprintf(line, sizeof(line), "%d=low_test_varp\n%d=wide_test_varp\n", LOW_VARP, WIDE_VARP);
    CHECK(write_text(path, line), "its varp table written");
    CHECK(ToriRSServer_ContentLoadSymbols(tree) >= 2, "the tree's symbols load");
    CHECK(ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, "wide_test_varp") == WIDE_VARP,
          "the server-only varp's name resolves to its 32-bit id");

    snprintf(save, sizeof(save), "%s/wide.ini", scratch);
    remove(save);
    /* A checkpoint writes every varp off its default; a logout save only the
     * scope=perm ones, which needs the pack's varp defs. The varp loop is the
     * same. */
    CHECK(ToriRSServer_SavePlayerCheckpoint(player, save), "the checkpoint is written");

    file = fopen(save, "rb");
    CHECK(file != NULL, "and can be opened");
    if( file )
    {
        char wide_line[64];
        char number_line[64];

        snprintf(wide_line, sizeof(wide_line), "wide_test_varp = 77");
        snprintf(number_line, sizeof(number_line), "%d = 77", WIDE_VARP);
        while( fgets(line, sizeof(line), file) )
        {
            if( strncmp(line, wide_line, strlen(wide_line)) == 0 )
                named = 1;
            if( strncmp(line, number_line, strlen(number_line)) == 0 )
                numbered = 1;
        }
        fclose(file);
    }
    CHECK(named, "the save names the varp: `wide_test_varp = 77`");
    CHECK(!numbered, "and does not write its number");

    ToriRSServer_VarpPut(player, WIDE_VARP, 0);
    ToriRSServer_VarpPut(player, LOW_VARP, 0);
    CHECK(ToriRSServer_Varp(player, WIDE_VARP) == 0, "cleared before the load");
    CHECK(ToriRSServer_LoadPlayer(player, save), "the save loads");
    CHECK(ToriRSServer_Varp(player, WIDE_VARP) == 77, "the server-only varp is back at 77");
    CHECK(ToriRSServer_Varp(player, LOW_VARP) == 11, "and the client varp at 11");
}

/* 1 when `what` aborts (SIGABRT) in a child. */
static int
aborts(
    void (*what)(struct ToriRSServerPlayer*),
    struct ToriRSServerPlayer* player)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    fflush(stderr);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        /* The assert's message is the expected outcome, not noise. */
        if( !freopen("/dev/null", "w", stderr) )
            _exit(3);
        what(player);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

/* ------------------------------------------------------------------ */
/* Minted: what the cache's gameval table does not name                 */
/* ------------------------------------------------------------------ */

/* A tree whose world states the cache's gameval tables of loc and varp
 * (`gameval_<ns>.memberpack` in its [statements]), or none (`stated` 0). */
static void
minted_tree(
    const char* tree,
    int stated)
{
    char path[700];
    char command[1600];
    char server_line[128];

    snprintf(command, sizeof(command),
             "rm -rf %s && mkdir -p %s/pack/osrs243 %s/gamevals/osrs243 %s/configs/osrs243", tree,
             tree, tree, tree);
    CHECK(system(command) == 0, "scratch content tree made");
    snprintf(path, sizeof(path), "%s/meta.ini", tree);
    CHECK(write_text(path, "[cache]\nrev_name = osrs243\n"), "its meta.ini written");
    snprintf(path, sizeof(path), "%s/pack/osrs243/loc.pack", tree);
    CHECK(write_text(path, "// a cache loc and one content added\n0=cache_loc\n7=added_loc\n"),
          "its loc table written");
    snprintf(path, sizeof(path), "%s/pack/osrs243/varp.pack", tree);
    snprintf(server_line, sizeof(server_line), "%d=cache_varp\n%d=added_varp\nserver_varp\n", LOW_VARP,
             LOW_VARP + 1);
    CHECK(write_text(path, server_line), "its varp table written");
    snprintf(path, sizeof(path), "%s/gamevals/osrs243/gameval_loc.memberpack", tree);
    CHECK(write_text(path, "// Jagex's loc names\n0=record_0\n"), "the cache's gameval loc table");
    snprintf(path, sizeof(path), "%s/gamevals/osrs243/gameval_varp.memberpack", tree);
    snprintf(server_line, sizeof(server_line), "%d=record_%d\n", LOW_VARP, LOW_VARP);
    CHECK(write_text(path, server_line), "the cache's gameval varp table");
    snprintf(path, sizeof(path), "%s/pack/osrs243/pack_revconfig_osrs243.ini", tree);
    CHECK(write_text(path,
                     stated ? "[sources]\ncontent = ../..\nrev = osrs243\n\n[statements]\n"
                              "gameval_loc.memberpack = ../../gamevals/osrs243/gameval_loc.memberpack\n"
                              "gameval_varp.memberpack = ../../gamevals/osrs243/gameval_varp.memberpack\n"
                            : "[sources]\ncontent = ../..\nrev = osrs243\n\n[statements]\n"),
          "its pack revconfig written");
}

/* Inventories of ours: stated in the band the wire carries, server-only, and
 * the two table lines no packet could carry or no build could keep still. */
static void
test_inventory_table(const char* scratch)
{
    char path[700];
    char err[1600];
    struct RSCache_NameIds ids;
    const struct RSCache_NameId* row;

    printf("an inventory of ours states an id the client's field carries\n");
    snprintf(path, sizeof(path), "%s/inv.pack", scratch);
    CHECK(write_text(path, "93=inv\n28673=our_other_shop\n28672=our_shop\n"), "an inventory table");
    CHECK(RSCache_NameIdsLoadTable(path, "inv", &ids, err, sizeof(err)), "it loads");
    row = RSCache_NameIdsFind(&ids, "our_other_shop");
    CHECK(row && row->id == RSCACHE_SERVER_ONLY_INV_BAND + 1 && !row->pinned,
          "ours has the id its line states, and is server-only");
    CHECK(ids.high_water == 93 && ids.server_next == RSCACHE_SERVER_ONLY_INV_BAND + 2,
          "the client's mark is the client's, and the next of ours is after ours");
    RSCache_NameIdsFree(&ids);
    CHECK(write_text(path, "93=inv\nour_shop\n"), "a bare inventory");
    CHECK(!RSCache_NameIdsLoadTable(path, "inv", &ids, err, sizeof(err)) &&
              strstr(err, "inv.pack:2: `our_shop`"),
          "is refused, by name and line");
    CHECK(write_text(path, "32768=our_shop\n"), "an inventory past 15 bits");
    CHECK(!RSCache_NameIdsLoadTable(path, "inv", &ids, err, sizeof(err)) &&
              strstr(err, "the last one the wire carries"),
          "is refused");
}

/* A pack's manifest row of the ids of ours it was built with: a name appended
 * later agrees, a name taken out before does not. */
static void
test_manifest_ids(const char* scratch)
{
    char tree[600];
    char table[700];
    char manifest[700];
    char row[256];
    char command[1500];

    printf("a pack built with other ids is refused\n");
    snprintf(tree, sizeof(tree), "%s/ids", scratch);
    snprintf(table, sizeof(table), "%s/pack/osrs243/varp.pack", tree);
    snprintf(manifest, sizeof(manifest), "%s/pack.manifest", tree);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s/pack/osrs243", tree, tree);
    CHECK(system(command) == 0, "scratch tree made");
    snprintf(command, sizeof(command), "%s/meta.ini", tree);
    CHECK(write_text(command, "[cache]\nrev_name = osrs243\n"), "its meta.ini written");
    CHECK(write_text(table, "5=cache_varp\nfirst\nsecond\nthird\n"), "its varp table written");
    CHECK(RSCache_NameIdsManifestRow(table, "pack/osrs243/varp.pack", row, sizeof(row)) > 0,
          "the table has a row");
    CHECK(RSCache_NameIdsManifestRow(table, "pack/osrs243/5_maps.pack", command, sizeof(command)) == 0,
          "a file that places groups has none");
    CHECK(write_text(manifest, row), "a pack's manifest carries it");
    ToriRSServer_ContentLoadSymbols(tree);
    CHECK(ToriRSServer_PackIdsCheck("test pack", tree), "the same table agrees");
    CHECK(write_text(table, "5=cache_varp\nfirst\nsecond\nthird\nfourth\n"), "a name appended");
    ToriRSServer_ContentLoadSymbols(tree);
    CHECK(ToriRSServer_PackIdsCheck("test pack", tree), "still agrees: nothing moved");
    CHECK(write_text(table, "5=cache_varp\nsecond\nthird\nfourth\n"), "the first name taken out");
    ToriRSServer_ContentLoadSymbols(tree);
    CHECK(!ToriRSServer_PackIdsCheck("test pack", tree), "refused: the others moved");
}

/* A number of ours in a save is nobody's: kept, never read as a record. */
static void
save_nameless(struct ToriRSServerPlayer* player)
{
    char buf[32];

    (void)player;
    ToriRSServer_SaveName(TORIRSSERVER_PACK_INV, RSCACHE_SERVER_ONLY_INV_MAX, buf, sizeof(buf));
}

static void
test_save_numbers(
    struct ToriRSServerPlayer* player,
    const char* scratch)
{
    char tree[600];
    char path[700];
    char command[1500];

    printf("a save never reads or writes a number of ours\n");
    snprintf(tree, sizeof(tree), "%s/numbers", scratch);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s/pack/osrs243", tree, tree);
    CHECK(system(command) == 0, "scratch tree made");
    snprintf(path, sizeof(path), "%s/meta.ini", tree);
    CHECK(write_text(path, "[cache]\nrev_name = osrs243\n"), "its meta.ini written");
    snprintf(path, sizeof(path), "%s/pack/osrs243/inv.pack", tree);
    CHECK(write_text(path, "93=inv\n28672=our_shop\n"), "its inv table written");
    ToriRSServer_ContentLoadSymbols(tree);
    CHECK(ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, "our_shop") == 28672, "ours is read by name");
    CHECK(ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, "93") == 93, "a number of the client's is its own");
    CHECK(ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, "28672") == TORIRSSERVER_SAVE_ID_UNKNOWN,
          "a number of ours is held, not read");
    CHECK(ToriRSServer_SaveId(TORIRSSERVER_PACK_INV, "16777285") == TORIRSSERVER_SAVE_ID_UNKNOWN,
          "and so is one of the old band");
    CHECK(aborts(save_nameless, player), "an inventory of ours with no name is not written");
}

static void
test_minted(const char* scratch)
{
    char tree[512];
    int server_varp;

    printf("minted: an id the cache's gameval table does not name\n");
    snprintf(tree, sizeof(tree), "%s/minted", scratch);
    minted_tree(tree, 1);
    CHECK(ToriRSServer_ContentLoadSymbols(tree) >= 5, "the tree's symbols load");
    CHECK(!ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_LOC, 0),
          "a loc the gameval names is the cache's");
    CHECK(ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_LOC, 7),
          "a pinned loc it does not name is minted");
    CHECK(!ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_VARP, LOW_VARP),
          "a varp the gameval names is the cache's");
    CHECK(!ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_VARP, LOW_VARP + 1),
          "a pinned varp it does not name is the cache's too: Jagex's varp table "
          "names fewer than its cache holds, so it is not read");
    server_varp = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, "server_varp");
    CHECK(server_varp >= (int)TORIRSSERVER_ID_SERVER_BASE, "the bare varp is server-only");
    CHECK(ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_VARP, server_varp),
          "and minted");

    minted_tree(tree, 0);
    CHECK(ToriRSServer_ContentLoadSymbols(tree) >= 5, "the tree with no gameval statement loads");
    CHECK(!ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_LOC, 7),
          "with no gameval stated, a pinned loc reads as the cache's");
    server_varp = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_VARP, "server_varp");
    CHECK(ToriRSServer_ContentSymbolIsMinted(TORIRSSERVER_PACK_VARP, server_varp),
          "and a bare varp is still minted");
}

/* ------------------------------------------------------------------ */
/* Compiled scripts, run on the real host                              */
/* ------------------------------------------------------------------ */

struct Fixture
{
    struct SSC_Symbols symbols;
    struct SSC_Compiler* compiler;
    struct SSVM_Provider provider;
    struct SSVM_Env env;
    char dir[600];
};

static int
host_command(
    struct SSVM_State* state,
    int opcode,
    int dot)
{
    if( ToriRSServer_OpsDb(state, opcode, dot) )
        return 1;
    return ToriRSServer_ScriptCommand(state, opcode, dot);
}

static int
fixture_compile(
    struct Fixture* fixture,
    struct ToriRSServer* srv,
    const char* scratch,
    const char* source)
{
    char path[800];
    char command[1400];
    struct SSC_Diag diag;
    struct SSVM_Error err;

    memset(fixture, 0, sizeof(*fixture));
    snprintf(fixture->dir, sizeof(fixture->dir), "%s/scripts", scratch);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s/src", fixture->dir,
             fixture->dir);
    if( system(command) != 0 )
        return 0;
    snprintf(path, sizeof(path), "%s/src/test.rs2", fixture->dir);
    if( !write_text(path, source) )
        return 0;

    SSC_SymbolsInit(&fixture->symbols);
    SSC_SymbolsAdd(&fixture->symbols, "wide_test_varp", WIDE_VARP, SSC_SYM_VARP, NULL);
    SSC_SymbolsAdd(&fixture->symbols, "low_test_varp", LOW_VARP, SSC_SYM_VARP, NULL);
    SSC_SymbolsAdd(&fixture->symbols, "wide_row", WIDE_ROW, SSC_SYM_DBROW, NULL);
    SSC_SymbolsAdd(&fixture->symbols, "wide_table:level",
                   SS_DbColumnRef(WIDE_TABLE, WIDE_COLUMN), SSC_SYM_DBCOLUMN, "int");
    fixture->compiler = SSC_New(&fixture->symbols);
    memset(&diag, 0, sizeof(diag));
    if( !SSC_CompileDir(fixture->compiler, fixture->dir, &diag) )
    {
        printf("  FAIL compile: %s:%d: %s\n", diag.file, diag.line, diag.message);
        g_fail++;
        return 0;
    }
    if( !SSC_Write(fixture->compiler, fixture->dir, &diag) )
    {
        printf("  FAIL write: %s\n", diag.message);
        g_fail++;
        return 0;
    }
    SSVM_ErrorClear(&err);
    if( !SSVM_ProviderLoadDir(&fixture->provider, fixture->dir, &err) )
    {
        printf("  FAIL reading back what was just written: %s\n", err.message);
        g_fail++;
        return 0;
    }
    SSVM_EnvInit(&fixture->env, &fixture->provider);
    SSVM_EnvBindHost(&fixture->env, srv, host_command);
    return 1;
}

static void
fixture_close(struct Fixture* fixture)
{
    SSVM_EnvFree(&fixture->env);
    SSVM_ProviderFree(&fixture->provider);
    SSC_Free(fixture->compiler);
    SSC_SymbolsFree(&fixture->symbols);
}

/* Run `name` with `primary` and `secondary` bound; the top int, or -1 having
 * failed. */
static int32_t
run_int(
    struct Fixture* fixture,
    const char* name,
    struct ToriRSServerPlayer* primary,
    struct ToriRSServerPlayer* secondary)
{
    const struct SSVM_Script* script = SSVM_ProviderGetByName(&fixture->provider, name);
    struct SSVM_State* state;
    enum SSVM_Exec status;
    int32_t out = -1;

    if( !script )
    {
        printf("  FAIL no script %s\n", name);
        g_fail++;
        return -1;
    }
    state = SSVM_StateAlloc(&fixture->env, script, NULL, 0, NULL, 0);
    assert(state);
    SSVM_SetActive(state, SSVM_ENT_PLAYER, SSVM_PRIMARY, primary);
    if( secondary )
        SSVM_SetActive(state, SSVM_ENT_PLAYER, SSVM_SECONDARY, secondary);
    status = SSVM_Execute(state);
    if( status != SSVM_FINISHED )
    {
        printf("  FAIL %s: %s\n", name, SSVM_Backtrace(state));
        g_fail++;
    }
    else if( state->isp > 0 )
        out = state->int_stack[state->isp - 1];
    SSVM_StateRelease(state);
    return out;
}

/* The operand of the first `opcode` in `name`, or -1. */
static int32_t
first_operand(
    struct Fixture* fixture,
    const char* name,
    int opcode)
{
    const struct SSVM_Script* script = SSVM_ProviderGetByName(&fixture->provider, name);

    if( !script )
        return -1;
    for( int i = 0; i < script->op_count; i++ )
        if( script->opcodes[i] == opcode )
            return script->int_operands[i];
    return -1;
}

/* 1 when `name` has an `opcode` whose operand is `operand`. */
static int
has_operand(
    struct Fixture* fixture,
    const char* name,
    int opcode,
    int32_t operand)
{
    const struct SSVM_Script* script = SSVM_ProviderGetByName(&fixture->provider, name);

    if( !script )
        return 0;
    for( int i = 0; i < script->op_count; i++ )
        if( script->opcodes[i] == opcode && script->int_operands[i] == operand )
            return 1;
    return 0;
}

static void
test_scripts(
    struct ToriRSServer* srv,
    struct ToriRSServerPlayer* primary,
    struct ToriRSServerPlayer* secondary,
    const char* scratch)
{
    struct Fixture fixture;
    struct ToriRSServerDbTable* table;
    struct ToriRSServerDbRow* row;
    struct ToriRSServerDbValue value;
    int is_string[1] = { 0 };

    printf("scripts on 32-bit ids, through the real host\n");

    /* A server-only dbtable with one row. */
    ToriRSServer_DbFree();
    table = ToriRSServer_DbEnsureTable(WIDE_TABLE, "wide_table", 0);
    assert(table);
    ToriRSServer_DbColumnDefine(table, WIDE_COLUMN, "level", 1, is_string);
    row = ToriRSServer_DbEnsureRow(WIDE_ROW, "wide_row", WIDE_TABLE);
    assert(row);
    value.value = 4321;
    ToriRSServer_DbRowColumnSet(row, WIDE_COLUMN, &value, 1);

    if( !fixture_compile(&fixture, srv, scratch,
                         "[proc,wide_set]\n"
                         "%wide_test_varp = 900;\n"
                         ".%wide_test_varp = 901;\n"
                         "%low_test_varp = 12;\n"
                         ".%low_test_varp = 13;\n"
                         "\n"
                         "[proc,wide_get]()(int)\n"
                         "return(%wide_test_varp);\n"
                         "\n"
                         "[proc,wide_get_secondary]()(int)\n"
                         "return(.%wide_test_varp);\n"
                         "\n"
                         "[proc,wide_db]()(int)\n"
                         "return(db_getfield(wide_row, wide_table:level, 0));\n") )
        return;

    CHECK(fixture.provider.compiler_version == SSVM_COMPILER_VERSION_WIDE_IDS,
          "the pack carries the wide-id compiler version");
    CHECK(first_operand(&fixture, "[proc,wide_get]", SS_OP_PUSH_VARP) == WIDE_VARP,
          "%wide_test_varp compiles to its full 32-bit id");
    CHECK(first_operand(&fixture, "[proc,wide_get_secondary]", SS_OP_PUSH_VARP) ==
              (WIDE_VARP | (1 << 30)),
          ".%wide_test_varp carries the secondary flag at bit 30");

    run_int(&fixture, "[proc,wide_set]", primary, secondary);
    CHECK(ToriRSServer_Varp(primary, WIDE_VARP) == 900,
          "%wide_test_varp = 900 wrote the primary player's server-only varp");
    CHECK(ToriRSServer_Varp(secondary, WIDE_VARP) == 901,
          ".%wide_test_varp = 901 wrote the secondary player's");
    CHECK(ToriRSServer_Varp(primary, LOW_VARP) == 12 && ToriRSServer_Varp(secondary, LOW_VARP) == 13,
          "and a client varp's primary/secondary writes land as before");
    CHECK(run_int(&fixture, "[proc,wide_get]", primary, secondary) == 900,
          "%wide_test_varp reads it back");
    CHECK(run_int(&fixture, "[proc,wide_get_secondary]", primary, secondary) == 901,
          ".%wide_test_varp reads the secondary's");

    CHECK(has_operand(&fixture, "[proc,wide_db]", SS_OP_PUSH_CONSTANT_INT,
                      SS_DbColumnRef(WIDE_TABLE, WIDE_COLUMN)),
          "wide_table:level compiles to its server column handle");
    CHECK(has_operand(&fixture, "[proc,wide_db]", SS_OP_PUSH_CONSTANT_INT, WIDE_ROW),
          "and wide_row to its full 32-bit id");
    CHECK(run_int(&fixture, "[proc,wide_db]", primary, secondary) == 4321,
          "db_getfield through the column handle reads the server-only table's row");

    fixture_close(&fixture);
    ToriRSServer_DbFree();
}


/* ------------------------------------------------------------------ */
/* Config tables: a server-only record costs one row                   */
/* ------------------------------------------------------------------ */

#define WIDE_RECORD (TORIRSSERVER_ID_SERVER_BASE + 2)

/* Three records -- ids 0, 3 and 0x01000002 -- of one config kind, each body
 * `opcode, payload..., 0`. Ids ascending, as the server pack hands them. */
struct Fixture3
{
    int ids[3];
    uint8_t* files[3];
    uint32_t sizes[3];
    uint8_t bodies[3][32];
    struct ToriRSServerKindRecords records;
};

static void
fixture3(
    struct Fixture3* f,
    const uint8_t* body_low,
    uint32_t low_size,
    const uint8_t* body_wide,
    uint32_t wide_size)
{
    assert(low_size <= sizeof(f->bodies[0]));
    assert(wide_size <= sizeof(f->bodies[0]));
    memset(f, 0, sizeof(*f));
    f->ids[0] = 0;
    f->ids[1] = 3;
    f->ids[2] = WIDE_RECORD;
    memcpy(f->bodies[0], body_low, low_size);
    memcpy(f->bodies[1], body_low, low_size);
    memcpy(f->bodies[2], body_wide, wide_size);
    for( int i = 0; i < 3; i++ )
    {
        f->files[i] = f->bodies[i];
        f->sizes[i] = i == 2 ? wide_size : low_size;
    }
    f->records.count = 3;
    f->records.capacity = 3;
    f->records.ids = f->ids;
    f->records.files = f->files;
    f->records.sizes = f->sizes;
}

/* Rows a table needs for ids {0, 3, 0x01000002}: 0..3 for the client range,
 * then 0x01000000..0x01000002 -- the mapping is per offset past the base. */
#define FIXTURE3_ROWS 7

static void
test_config_tables(void)
{
    /* opcode 2 = name, as a NUL-terminated string, then the 0 terminator. */
    static const uint8_t named_low[] = { 2, 'L', 'o', 'w', 0, 0 };
    static const uint8_t named_wide[] = { 2, 'W', 'i', 'd', 'e', 0, 0 };
    struct Fixture3 f;

    printf("config tables: a server-only record is one row, not 16M\n");

    /* obj */
    fixture3(&f, named_low, sizeof(named_low), named_wide, sizeof(named_wide));
    CHECK(ToriRSServer_ObjInfoLoadRecords(&f.records) == 3, "obj: three records decode");
    CHECK(strcmp(ToriRSServer_ObjInfo(WIDE_RECORD)->name, "Wide") == 0,
          "obj: 0x01000002 is found by id");
    CHECK(strcmp(ToriRSServer_ObjInfo(3)->name, "Low") == 0, "obj: and 3 as before");
    CHECK(ToriRSServer_IdSlotsUsed(ToriRSServer_ObjInfoSlots()) == FIXTURE3_ROWS,
          "obj: the table is 7 rows, not 0x01000003");
    CHECK(ToriRSServer_ObjInfoCount() == 4, "obj: ObjInfoCount bounds the client range (4)");
    CHECK(strcmp(ToriRSServer_ObjInfo(WIDE_RECORD + 1)->name, "Low") != 0 &&
              strcmp(ToriRSServer_ObjInfo(WIDE_RECORD + 1)->name, "Wide") != 0,
          "obj: the next server-only id is unknown");
    ToriRSServer_ObjInfoFree();

    /* npc */
    fixture3(&f, named_low, sizeof(named_low), named_wide, sizeof(named_wide));
    CHECK(ToriRSServer_NpcInfoLoadRecords(&f.records) == 3, "npc: three records decode");
    CHECK(ToriRSServer_NpcInfoKnown(WIDE_RECORD) &&
              strcmp(ToriRSServer_NpcInfo(WIDE_RECORD)->name, "Wide") == 0,
          "npc: 0x01000002 is found by id");
    CHECK(ToriRSServer_NpcInfoRows() == FIXTURE3_ROWS, "npc: 7 rows hold it");
    CHECK(ToriRSServer_NpcInfoCount() == 4, "npc: NpcInfoCount bounds the client range (4)");
    CHECK(!ToriRSServer_NpcInfoKnown(WIDE_RECORD & 0xFFFF), "npc: its low bits name nothing");
    ToriRSServer_NpcInfoFree();

    /* loc: the info tables and the scene's raw config store */
    fixture3(&f, named_low, sizeof(named_low), named_wide, sizeof(named_wide));
    CHECK(ToriRSServer_LocInfoLoadRecords(&f.records) == 3, "loc: three records decode");
    CHECK(ToriRSServer_LocKnown(WIDE_RECORD), "loc: 0x01000002 is known");
    CHECK(!ToriRSServer_LocKnown(WIDE_RECORD + 1), "loc: 0x01000003 is not");
    CHECK(ToriRSServer_LocName(WIDE_RECORD) &&
              strcmp(ToriRSServer_LocName(WIDE_RECORD), "Wide") == 0,
          "loc: and named");
    CHECK(ToriRSServer_IdSlotsUsed(ToriRSServer_LocInfoSlots()) == FIXTURE3_ROWS,
          "loc: its known bit is slot 6");
    CHECK(ToriRSServer_LocInfoKnownBits() < TORIRSSERVER_ID_SERVER_BASE,
          "loc: the bitmap is sized by slot, not by id");
    ToriRSServer_LocInfoFree();
    CHECK(ToriRSServer_SceneLocConfigsLoadRecords(&f.records) == FIXTURE3_ROWS,
          "loc: the scene's config store is 7 entries");
    {
        struct RSCache_Dat2ConfigLoc* loc = ToriRSServer_SceneLocConfigDecode(WIDE_RECORD);

        CHECK(loc && loc->name && strcmp(loc->name, "Wide") == 0,
              "loc: the scene decodes 0x01000002's record by id");
        if( loc )
            RSCache_Dat2ConfigLocFree(loc);
        CHECK(ToriRSServer_SceneLocConfigDecode(1) == NULL, "loc: and nothing at 1");
    }
    ToriRSServer_SceneLocConfigsFree();

    /* healthbar: opcode 14 = width (u8) */
    {
        static const uint8_t bar_low[] = { 14, 30, 0 };
        static const uint8_t bar_wide[] = { 14, 40, 0 };

        fixture3(&f, bar_low, sizeof(bar_low), bar_wide, sizeof(bar_wide));
        CHECK(ToriRSServer_HealthbarInfoLoadRecords(&f.records) == FIXTURE3_ROWS,
              "healthbar: the table is 7 entries");
        CHECK(ToriRSServer_HealthbarWidth(WIDE_RECORD) == 40, "healthbar: 0x01000002 is 40 wide");
        CHECK(ToriRSServer_HealthbarWidth(3) == 30, "healthbar: 3 is 30");
        ToriRSServer_HealthbarInfoFree();
    }

    /* idk: opcode 1 = body part (u8) */
    {
        static const uint8_t kit_low[] = { 1, 2, 0 };
        static const uint8_t kit_wide[] = { 1, 4, 0 };

        fixture3(&f, kit_low, sizeof(kit_low), kit_wide, sizeof(kit_wide));
        CHECK(ToriRSServer_ContentIdkLoadRecords(&f.records) == 3, "idk: three kits state a part");
        CHECK(ToriRSServer_ContentIdkBodypart(WIDE_RECORD) == 4, "idk: 0x01000002 is part 4");
        CHECK(ToriRSServer_ContentIdkBodypart(3) == 2, "idk: 3 is part 2");
        CHECK(ToriRSServer_ContentIdkSlotsUsed() == FIXTURE3_ROWS, "idk: the table is 7 entries");
    }

    /* seq: opcode 5 = forced priority (u8) */
    {
        static const uint8_t seq_low[] = { 5, 3, 0 };
        static const uint8_t seq_wide[] = { 5, 9, 0 };

        fixture3(&f, seq_low, sizeof(seq_low), seq_wide, sizeof(seq_wide));
        ToriRSServer_SeqInfoLoadRecords(&f.records);
        CHECK(ToriRSServer_SeqPriority(WIDE_RECORD) == 9, "seq: 0x01000002 has priority 9");
        CHECK(ToriRSServer_SeqPriority(3) == 3, "seq: 3 has priority 3");
        CHECK(ToriRSServer_IdSlotsUsed(ToriRSServer_SeqInfoSlots()) == FIXTURE3_ROWS,
              "seq: the tables are 7 entries");
        ToriRSServer_SeqInfoFree();
    }

    /* shop: an inv's row, found by id through the two-range index */
    {
        struct ToriRSServerShopDef* def;

        ToriRSServer_ShopReset();
        def = ToriRSServer_ShopDefBegin((int)RSCACHE_SERVER_ONLY_INV_BAND + 2);
        CHECK(def && ToriRSServer_ShopDef((int)RSCACHE_SERVER_ONLY_INV_BAND + 2) == def,
              "shop: an inv of ours' row is found by id");
        CHECK(ToriRSServer_ShopDef(2) == NULL, "shop: its low bits name no row");
        CHECK(ToriRSServer_ShopIndexCells() <= 1024,
              "shop: the index holds the offset past the base, not the base");
        ToriRSServer_ShopReset();
    }
}

/* ------------------------------------------------------------------ */
/* The wire                                                            */
/* ------------------------------------------------------------------ */

static void
send_wide_varp(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendVarpSmall(player, WIDE_VARP, 1);
}

static void
send_wide_varp_large(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendVarpLarge(player, WIDE_VARP, 100000);
}

static void
send_wide_obj(struct ToriRSServerPlayer* player)
{
    struct ToriRSServerItem slots[2];

    memset(slots, 0, sizeof(slots));
    slots[0].obj_id = 995;
    slots[0].count = 1;
    slots[1].obj_id = TORIRSSERVER_ID_SERVER_BASE + 1;
    slots[1].count = 1;
    ToriRSServer_SendInvFull(player, -1, 93, TORIRSSERVER_INV_OWN, slots, 2);
}

static void
send_wide_inv(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendInvFull(player, -1, RSCACHE_SERVER_ONLY_INV_MAX + 1, TORIRSSERVER_INV_OWN, NULL, 0);
}

static void
send_wide_inv_partial(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendInvPartial(player, -1, RSCACHE_SERVER_ONLY_INV_MAX + 1, TORIRSSERVER_INV_OWN, NULL, 0, 0);
}

static void
send_wide_inv_stop(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendInvStopTransmit(player, -1, TORIRSSERVER_ID_SERVER_BASE + 1, TORIRSSERVER_INV_OWN);
}

/* The first and the last inventory of ours, the player's own and another's, by every
 * packet that names one. */
static void
send_our_invs(struct ToriRSServerPlayer* player)
{
    static const int k_ids[] = { RSCACHE_SERVER_ONLY_INV_BAND, RSCACHE_SERVER_ONLY_INV_MAX };

    for( int i = 0; i < 4; i++ )
    {
        enum ToriRSServerInvCopy const copy = i < 2 ? TORIRSSERVER_INV_OWN : TORIRSSERVER_INV_OTHER;

        ToriRSServer_SendInvFull(player, -1, k_ids[i & 1], copy, NULL, 0);
        ToriRSServer_SendInvPartial(player, -1, k_ids[i & 1], copy, NULL, 0, 0);
        ToriRSServer_SendInvStopTransmit(player, -1, k_ids[i & 1], copy);
    }
}

/* Another player's copy is no way past the check on the id itself. */
static void
send_wide_inv_other(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendInvFull(player, -1, RSCACHE_SERVER_ONLY_INV_MAX + 1, TORIRSSERVER_INV_OTHER, NULL, 0);
}

static void
send_wide_npchead(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendIfSetnpchead(player, 0x00010002, TORIRSSERVER_ID_SERVER_BASE + 7);
}

static void
send_client_varp(struct ToriRSServerPlayer* player)
{
    /* No wire bound: the encoder drops the packet after its checks. */
    ToriRSServer_SendVarpSmall(player, LOW_VARP, 1);
}

static void
test_wire(struct ToriRSServerPlayer* player)
{
    printf("the wire refuses server-only ids\n");
    /* The band: what a namespace whose tables were not loaded falls back to
     * (the scripts above loaded a tree whose tables pin these wide ids). */
    for( int k = 0; k < TORIRSSERVER_PACK_COUNT; k++ )
        ToriRSServer_ContentSetServerOnlyBase((enum ToriRSServerPackKind)k, -1);

    /* A varp is never written past the client's varp array: the encoder drops
     * it there (the selftest's "official-client varp boundary" captures that
     * nothing goes out), and every server-only varp is past it. With no array
     * bound loaded the guard is what stops it. */
    if( ToriRSServer_VarpClientCount() > 0 )
    {
        CHECK(!aborts(send_wide_varp, player), "VARP_SMALL drops a server-only varp at the array");
        CHECK(!aborts(send_wide_varp_large, player), "VARP_LARGE drops it too");
    }
    else
    {
        CHECK(aborts(send_wide_varp, player), "VARP_SMALL with a server-only varp aborts");
        CHECK(aborts(send_wide_varp_large, player), "VARP_LARGE with a server-only varp aborts");
    }
    CHECK(aborts(send_wide_obj, player), "UPDATE_INV_FULL with a server-only obj aborts");
    CHECK(aborts(send_wide_inv, player), "UPDATE_INV_FULL for an inv past 15 bits aborts");
    CHECK(aborts(send_wide_inv_partial, player), "UPDATE_INV_PARTIAL for one aborts");
    CHECK(aborts(send_wide_inv_stop, player), "UPDATE_INV_STOPTRANSMIT for one aborts");
    CHECK(aborts(send_wide_inv_other, player), "and so does another player's copy of one");
    CHECK(!aborts(send_our_invs, player), "an inventory of ours is sent, own and another player's");
    CHECK(aborts(send_wide_npchead, player), "IF_SETNPCHEAD with a server-only npc aborts");
    CHECK(!aborts(send_client_varp, player), "a client varp passes the same check");
}

/*
 * The wire's guard asks each namespace where its server-only ids start
 * (ToriRSServer_ContentServerOnlyBase): the band as the name tables number
 * them, or a server cache's client-id bound on a cache boot, which is below
 * the band. These ids fit a 24-bit client field without complaint, which is
 * the point: nothing but the guard stands between them and a client that
 * names a different record.
 */
#define NS_SERVER_BASE 6273

static void
send_ns_varp(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendVarpSmall(player, NS_SERVER_BASE + 4, 1);
}

static void
send_ns_seq(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendIfSetanim(player, 0x00010002, NS_SERVER_BASE + 1);
}

static void
send_ns_client_varp(struct ToriRSServerPlayer* player)
{
    ToriRSServer_SendVarpSmall(player, NS_SERVER_BASE - 1, 1);
}

static void
send_ns_npc_as_other(struct ToriRSServerPlayer* player)
{
    /* The npc namespace's server-only ids start elsewhere: this one is
     * client-range there. */
    ToriRSServer_SendIfSetnpchead(player, 0x00010002, NS_SERVER_BASE + 4);
}

static void
test_wire_namespaces(struct ToriRSServerPlayer* player)
{
    printf("the wire refuses server-only ids below the band\n");
    ToriRSServer_ContentSetServerOnlyBase(TORIRSSERVER_PACK_VARP, NS_SERVER_BASE);
    /* A cache boot sets inv's to the client's bound too: ours are past it and
     * are sent all the same. */
    ToriRSServer_ContentSetServerOnlyBase(TORIRSSERVER_PACK_INV, 1037);
    ToriRSServer_ContentSetServerOnlyBase(TORIRSSERVER_PACK_SEQ, NS_SERVER_BASE);
    ToriRSServer_ContentSetServerOnlyBase(TORIRSSERVER_PACK_NPC, 2 * NS_SERVER_BASE);

    CHECK(aborts(send_ns_varp, player), "VARP_SMALL with a varp past its namespace's pins aborts");
    CHECK(!aborts(send_our_invs, player), "an inventory of ours passes on a cache boot");
    CHECK(aborts(send_ns_seq, player), "IF_SETANIM with such a seq aborts");
    CHECK(!aborts(send_ns_client_varp, player), "the varp below it passes");
    CHECK(!aborts(send_ns_npc_as_other, player), "each namespace has its own start");
    CHECK(ToriRSServer_WireLeakCount() == 0, "and nothing leaked in this process");

    for( int k = 0; k < TORIRSSERVER_PACK_COUNT; k++ )
        ToriRSServer_ContentSetServerOnlyBase((enum ToriRSServerPackKind)k, -1);
}

/*
 * The appearance block per encoding (docs/PACK_REVCONFIG.md, "Wide ids on the
 * client"): the server's writer against the client's reader. v5 is osrs243's;
 * the v6_wide_* encodings are its derived revisions', where a worn obj or a
 * transmog npc above 65,535 is four bytes.
 */
/* A player wearing `weapon` (-1: nothing), drawn as `transmog` (-1: none),
 * with one body kit past 255 -- the kit the classic tags cannot carry. */
static struct ToriRSServerPlayer*
appearance_fixture(
    int weapon,
    int transmog)
{
    struct ToriRSServerPlayer* player = (struct ToriRSServerPlayer*)calloc(1, sizeof(*player));

    assert(player);
    for( int i = 0; i < TORIRSSERVER_WORN_SLOTS; i++ )
        player->worn[i].obj_id = -1;
    for( int i = 0; i < TORIRSSERVER_APPEARANCE_SLOTS; i++ )
        player->appearance_kit[i] = -1;
    player->appearance_kit[4] = 300;
    player->worn[3].obj_id = weapon;
    player->transmog_npc = transmog;
    snprintf(player->display_name, sizeof(player->display_name), "Wide");
    return player;
}

static int
appearance_round_trip(
    const char* wire_name,
    int weapon,
    int transmog,
    struct PktPlayerAppearance* out)
{
    const struct ToriRSServerWire* wire = ToriRSServer_WireByName(wire_name);
    struct ToriRSServerPlayer* player = appearance_fixture(weapon, transmog);
    uint8_t bytes[512];
    struct RsprotBuf buf;
    int ok;

    assert(wire);
    rsprot_buf_wrap(&buf, bytes, sizeof(bytes));
    ToriRSServer_AppearanceWrite(&buf, player, wire);
    ok = !buf.err &&
         PktPlayerAppearance_DecodeAs(out, (enum AppearanceEncoding)wire->appearance, bytes,
                                      (int)buf.wpos);
    free(player);
    return ok;
}

/*
 * The block each narrow 239+ wire wrote before the wide-id branch
 * (claude/sleepy-einstein-illrjo at cf1cb42b, put_appearance_v5 over this
 * fixture with weapon 4151, no transmog): every one of them wrote v5. A wire
 * whose encoding is left unstated, or stated wrong, changes these bytes.
 */
static const char k_appearance_golden_v5[] =
    "00ffff0000001837022c0000000000000000000000022c000000000000000000"
    "0000000000000000000000000000000000576964650000000000000000000000";

static void
test_appearance_per_wire(void)
{
    printf("every narrow 239+ wire writes the appearance block it wrote before\n");
    for( int i = 0; i < ToriRSServer_WireCount(); i++ )
    {
        const struct ToriRSServerWire* wire = ToriRSServer_WireAt(i);
        struct ToriRSServerPlayer* player;
        uint8_t bytes[512];
        char hex[1100];
        char what[160];
        struct RsprotBuf buf;

        /* The 239+ block (wire_is_v5); a derived revision's wide encodings are
         * the round trips' business. */
        if( wire->revision < 239 || strchr(wire->name, '_') )
            continue;
        player = appearance_fixture(4151, -1);
        rsprot_buf_wrap(&buf, bytes, sizeof(bytes));
        ToriRSServer_AppearanceWrite(&buf, player, wire);
        free(player);
        for( int b = 0; b < (int)buf.wpos; b++ )
            snprintf(hex + 2 * b, 3, "%02x", bytes[b]);
        hex[2 * buf.wpos] = '\0';
        snprintf(what, sizeof(what), "%s: the appearance block is the pre-branch v5 bytes",
                 wire->name);
        CHECK(!buf.err && strcmp(hex, k_appearance_golden_v5) == 0, what);
        if( strcmp(hex, k_appearance_golden_v5) != 0 )
            printf("       got %s\n", hex);
    }
}

/* The seven animations: a seq past 65,535 round-trips in the wide encoding,
 * and none (-1) stays none in both. */
static int
appearance_anim_round_trip(
    const char* wire_name,
    int readyanim,
    struct PktPlayerAppearance* out)
{
    const struct ToriRSServerWire* wire = ToriRSServer_WireByName(wire_name);
    struct ToriRSServerPlayer* player = appearance_fixture(4151, -1);
    uint8_t bytes[512];
    struct RsprotBuf buf;
    int ok;

    assert(wire);
    player->readyanim = readyanim;
    player->runanim = -1;
    rsprot_buf_wrap(&buf, bytes, sizeof(bytes));
    ToriRSServer_AppearanceWrite(&buf, player, wire);
    ok = !buf.err &&
         PktPlayerAppearance_DecodeAs(out, (enum AppearanceEncoding)wire->appearance, bytes,
                                      (int)buf.wpos);
    free(player);
    return ok;
}

static void
test_appearance(void)
{
    struct PktPlayerAppearance a;

    printf("the appearance block carries wide ids in the wide encodings\n");

    CHECK(appearance_round_trip("osrs243", 4151, -1, &a) &&
              a.slots[3] == Appearance_PackObj(4151) && a.npc_id == -1,
          "v5: a worn obj round-trips");
    CHECK(appearance_round_trip("osrs243", -1, 3080, &a) && a.npc_id == 3080,
          "v5: a transmog npc round-trips");
    CHECK(appearance_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 70001, -1, &a) &&
              a.slots[3] == Appearance_PackObj(70001),
          "v6_wide: worn obj 70001 round-trips");
    /* A transmog ends the equipment array: the npc is all that is drawn. */
    CHECK(appearance_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 4151, 3080, &a) && a.npc_id == 3080,
          "v6_wide: a narrow transmog npc round-trips");
    CHECK(appearance_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 4151, -1, &a) &&
              a.slots[3] == Appearance_PackObj(4151) && a.npc_id == -1,
          "v6_wide: a narrow worn obj round-trips");
    CHECK(appearance_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 4151, 70001, &a) && a.npc_id == 70001,
          "v6_wide: transmog npc 70001 round-trips");
    CHECK(appearance_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 70001, -1, &a) &&
              a.slots[3] == Appearance_PackObj(70001),
          "v6_wide: worn obj 70001 round-trips");
    CHECK(appearance_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 70001, 70002, &a) &&
              a.npc_id == 70002,
          "v6_wide: transmog npc 70002 round-trips");
    CHECK(appearance_anim_round_trip("osrs243_loc_npc_obj_seq_varp_varbit", 70003, &a) &&
              a.readyanim == 70003 && a.runanim == -1,
          "v6_wide: ready anim 70003 round-trips, and none stays none");
    CHECK(appearance_anim_round_trip("osrs243", 808, &a) && a.readyanim == 808 &&
              a.runanim == -1,
          "v5: a narrow ready anim round-trips, and none stays none");
}

int
main(
    int argc,
    char** argv)
{
    const char* scratch = argc > 1 ? argv[1] : "wide_ids_test_scratch";
    struct ToriRSServer* srv;
    struct ToriRSServerPlayer* primary;
    struct ToriRSServerPlayer* secondary;
    char command[700];

    snprintf(command, sizeof(command), "rm -rf %s && mkdir -p %s", scratch, scratch);
    if( system(command) != 0 )
    {
        fprintf(stderr, "wide_ids: cannot make %s\n", scratch);
        return 1;
    }

    srv = (struct ToriRSServer*)calloc(1, sizeof(*srv));
    primary = (struct ToriRSServerPlayer*)calloc(1, sizeof(*primary));
    secondary = (struct ToriRSServerPlayer*)calloc(1, sizeof(*secondary));
    assert(srv);
    assert(primary);
    assert(secondary);
    primary->world = srv;
    secondary->world = srv;

    test_idslot();
    test_player_varps(primary);
    test_save_by_name(primary, scratch);
    test_scripts(srv, primary, secondary, scratch);
    test_config_tables();
    test_wire(primary);
    test_wire_namespaces(primary);
    test_appearance();
    test_appearance_per_wire();
    test_inventory_table(scratch);
    test_manifest_ids(scratch);
    test_save_numbers(primary, scratch);
    test_minted(scratch);

    ToriRSServer_VarpsFree(&primary->varps);
    ToriRSServer_VarpsFree(&secondary->varps);
    ToriRSServer_ContentFree();
    free(primary);
    free(secondary);
    free(srv);
    snprintf(command, sizeof(command), "rm -rf %s", scratch);
    if( system(command) != 0 )
        printf("  note: could not remove %s\n", scratch);

    printf("wide ids: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
