/*
 * The conditions of the interfaces of 2004: `make -C v4 test-conditions`. Every interface of a real
 * cache is opened in the game, with its title and no server. Then the player's numbers change, many
 * times and in all the ways in which a packet or a click changes them; and after each step every
 * condition is what v3's evaluator says when it is asked anew.
 *
 * So what is tested is who tells: a function that changes a number and tells of it in no way, or by
 * the wrong kind, leaves a component as it was. There is a component of this test's own for each
 * opcode, for the cache may not have them all.
 *
 * The cache: test/cache_2004.h.
 */
#include "conditions/conditions.h"
#include "configs/configs.h"
#include "cs1vm/cs1_opcode.h"
#include "game/core.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "playerdata/player_data.h"
#include "playerdata/stats.h"
#include "ui/uitree.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

#include "test/game_2004.h"

enum
{
    ROUNDS = 1500,
    OPCODES = CS1_OP_PUSH_CONSTANT + 1,
    STATS = 21,
    OBJ = 995
};

static struct RS_CS1Host g_v3; /* it has seen nothing before */
static uint32_t g_dice = 4711;

static uint32_t
dice(uint32_t below)
{
    g_dice = g_dice * 1664525u + 1013904223u;
    return (g_dice >> 12) % below;
}

/* All that the cache has. A closed one stays, unseen (interface/interface.c). */
static int
open_all(void)
{
    int count = 0;

    CHECK(GameCore_Is2004Interface(g_core));
    GameCore_CreateGameframe(g_core);
    for( int place = 1; place < 65535; place++ )
        if( Configs_TranslateComponentId(g_core->configs, place) == (place << 16 | place) )
        {
            GameCore_OpenInterface(g_core, Interface_GetGameframeSlotId(FRAME_SLOT_MAIN), place, 0);
            count++;
        }
    CHECK(count > 100);
    return count;
}

static int const k_operands[OPCODES] = {
    [CS1_OP_STAT_LEVEL] = 1,       [CS1_OP_STAT_BASE_LEVEL] = 1, [CS1_OP_STAT_XP] = 1,
    [CS1_OP_INV_COUNT] = 2,        [CS1_OP_PUSH_VARP] = 1,       [CS1_OP_STAT_XP_REMAINING] = 1,
    [CS1_OP_PUSH_VARP_SCALED] = 1, [CS1_OP_INV_CONTAINS] = 2,    [CS1_OP_VARP_TESTBIT] = 2,
    [CS1_OP_PUSH_VARBIT] = 1,      [CS1_OP_PUSH_CONSTANT] = 1,
};

/* How many components of the cache have each. */
static void
count_opcodes(int used[OPCODES])
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    for( int i = 0; i < tree->cs1_scripts.count; i++ )
    {
        int32_t const node = tree->cs1_scripts.slots[i];

        for( int k = 0; k < UITree_CompScriptsCount(tree, node); k++ )
        {
            int const* const script = UITree_CompScripts(tree, node)[k];
            int const length = script ? UITree_CompScriptsLengths(tree, node)[k] : 0;

            for( int at = 0; at < length && script[at] != CS1_OP_RETURN;
                 at += 1 + k_operands[script[at]] )
            {
                CHECK(script[at] > 0 && script[at] < OPCODES);
                used[script[at]]++;
            }
        }
    }
}

/* The grid of an interface whose items are counted. */
static int g_grid;

/* One that has this opcode and no other that reads anything. */
static void
push_own(
    struct UITree* tree,
    int op)
{
    bool const counts = op == CS1_OP_INV_COUNT || op == CS1_OP_INV_CONTAINS;
    /* These say what is done with the next number. */
    bool const joins = op >= CS1_OP_ARITH_SUB && op <= CS1_OP_ARITH_MUL;
    int script[8] = { op, counts ? g_grid : 5, counts ? OBJ : 3 };
    int length = 1 + k_operands[op];
    int* scripts[1] = { script };
    int comparator = 1;
    int operand = 50;
    int32_t node;

    if( joins )
    {
        int const sum[] = { CS1_OP_PUSH_CONSTANT, 900, op, CS1_OP_PUSH_CONSTANT, 7 };

        memcpy(script, sum, sizeof(sum));
        length = 5;
    }
    script[length++] = CS1_OP_RETURN;
    node = UITree_Push(
        tree,
        -1,
        &(struct UITreeNodeSpec){ .type = UIELEM_RS_TEXT,
                                  .component_id = -1,
                                  .width = 10,
                                  .height = 10,
                                  .u.rs_text = { .text = "%1" } });
    CHECK(node >= 0);
    UITree_SetBehavior(
        tree,
        node,
        &(struct UITreeBehavior){ .scripts = scripts,
                                  .scripts_count = 1,
                                  .scripts_lengths = &length,
                                  .script_comparator = &comparator,
                                  .script_operand = &operand,
                                  .comparator_count = 1 });
}

static void
find_grid(void)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    for( int32_t node = 0; node < (int32_t)tree->component_count && !g_grid; node++ )
        if( !UITree_CompFreed(tree, node) && UITree_CompType(tree, node) == UIELEM_RS_INV )
            g_grid = UITree_CompComponentId(tree, node);
    CHECK(g_grid > 0);
}

/* What each reads, by the original (Client.getIfVar). Alone in a tree: beside others it would be
 * worked out for their sake, too. */
static void
test_what_is_read(void)
{
    static unsigned const k_reads[OPCODES] = {
        [CS1_OP_STAT_LEVEL] = CONDITION_STATS,       [CS1_OP_STAT_BASE_LEVEL] = CONDITION_STATS,
        [CS1_OP_STAT_XP] = CONDITION_STATS,          [CS1_OP_INV_COUNT] = CONDITION_INVENTORIES,
        [CS1_OP_PUSH_VARP] = CONDITION_VARPS,        [CS1_OP_STAT_XP_REMAINING] = CONDITION_STATS,
        [CS1_OP_PUSH_VARP_SCALED] = CONDITION_VARPS, [CS1_OP_COMBAT_LEVEL] = CONDITION_STATS,
        [CS1_OP_TOTAL_LEVEL] = CONDITION_STATS,      [CS1_OP_INV_CONTAINS] = CONDITION_INVENTORIES,
        [CS1_OP_RUNENERGY] = CONDITION_ENERGY,       [CS1_OP_RUNWEIGHT] = CONDITION_WEIGHT,
        [CS1_OP_VARP_TESTBIT] = CONDITION_VARPS,     [CS1_OP_PUSH_VARBIT] = CONDITION_VARPS,
        [CS1_OP_COORD_X] = CONDITION_PLACE,          [CS1_OP_COORD_Z] = CONDITION_PLACE,
    };

    for( int op = 1; op < OPCODES; op++ )
    {
        struct UITree* const tree = UITree_New(8);
        struct Conditions alone;

        push_own(tree, op);
        Conditions_Init(
            &alone,
            tree,
            Configs_Provider(g_core->configs),
            PlayerData_GetV3Data(g_core->player_data).inventories,
            PlayerData_GetV3Data(g_core->player_data).varps,
            PlayerData_GetV3Data(g_core->player_data).stats);
        for( unsigned kind = 1; kind < CONDITION_COMPONENTS; kind <<= 1 )
            CHECK(Conditions_DependOn(&alone, kind) == (k_reads[op] == kind));
        UITree_Free(tree);
    }
    printf("ok   what each opcode reads\n");
}

/* ---- what changes ---- */

static void
change_something(int how)
{
    int const big = (int)dice(100000);

    switch( how )
    {
    case 0:
        GameCore_SetStat(g_core, (int)dice(STATS), (int)dice(99) + 1, big * 13);
        break;
    case 1:
        GameCore_SetVarp(g_core, (int)dice(320), (int)dice(3) ? (int)dice(4) : big);
        break;
    case 2:
        GameCore_SetVarpOptimistic(g_core, (int)dice(320), (int)dice(2));
        break;
    case 3:
        GameCore_SetRunEnergy(g_core, (int)dice(101), big);
        break;
    case 4:
        GameCore_SetRunWeight(g_core, (int)dice(90) - 20);
        break;
    case 5:
    {
        int const objs[] = { dice(2) ? OBJ : 1, (int)dice(1000), -1 };
        int const counts[] = { big, 1, 0 };

        GameCore_SetInventory(g_core, g_grid, objs, counts, 3);
        break;
    }
    case 6:
        /* As he walks: who sees him move tells (GameCore_StepGameframe). */
        (void)PlayerData_SetTile(g_core->player_data, 3000 + (int)dice(400), 3000 + (int)dice(400));
        Conditions_MarkChanged(&g_core->conditions, CONDITION_PLACE);
        break;
    case 7:
        GameCore_SyncVarps(g_core);
        break;
    case 8:
        GameCore_ResetVarps(g_core);
        break;
    default:
        break; /* nothing: then nothing is another one */
    }
}

static bool
has_number(
    struct UITree const* tree,
    int32_t node)
{
    struct UITreeArmRsText const* const text =
        UITree_CompType(tree, node) == UIELEM_RS_TEXT ? UITree_CompRsText(tree, node) : NULL;

    return text && ((text->text && strchr(text->text, '%')) ||
                    (text->text_active && strchr(text->text_active, '%')));
}

/* How many. */
static int
check_all(void)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    for( int i = 0; i < tree->cs1_scripts.count; i++ )
    {
        int32_t const node = tree->cs1_scripts.slots[i];

        CHECK(UITree_CompCs1Active(tree, node) == RS_CS1Host_ComponentActive(&g_v3, node));
        for( int k = 0; has_number(tree, node) && k < UITree_CompScriptsCount(tree, node) &&
                        k < UITREE_CS1_VALUE_MAX;
             k++ )
            CHECK(UITree_CompCs1Values(tree, node)[k] == RS_CS1Host_ComponentValue(&g_v3, node, k));
    }
    return tree->cs1_scripts.count;
}

static uint64_t
sum_of_all(void)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);
    uint64_t sum = 0;

    for( int i = 0; i < tree->cs1_scripts.count; i++ )
    {
        int32_t const node = tree->cs1_scripts.slots[i];

        sum = sum * 31 + UITree_CompCs1Active(tree, node);
        for( int k = 0; k < UITREE_CS1_VALUE_MAX && UITree_CompScriptsCount(tree, node) > 0; k++ )
            sum = sum * 31 + (uint64_t)(int64_t)UITree_CompCs1Values(tree, node)[k];
    }
    return sum;
}

static void
test_changes(void)
{
    int seen[10] = { 0 }; /* a change of that sort was one that is seen */
    int count = 0;

    (void)Conditions_Update(&g_core->conditions);
    (void)check_all();
    for( int i = 0; i < ROUNDS; i++ )
    {
        int const how = (int)dice(10);
        uint64_t const before = sum_of_all();
        bool changed;

        change_something(how);
        changed = Conditions_Update(&g_core->conditions);
        count = check_all();
        CHECK(changed == (sum_of_all() != before));
        seen[how] += changed;
    }
    for( int how = 0; how < 9; how++ )
        CHECK(seen[how] > 0 || how == 7); /* the server's own varps come back after a click's */
    CHECK(seen[9] == 0);
    printf("ok   %d changes, %d conditions after each\n", ROUNDS, count);
}

int
main(void)
{
    int used[OPCODES] = { 0 };
    int interfaces;

    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    start_game();
    interfaces = open_all();
    count_opcodes(used);
    printf("ok   %d interfaces; opcodes in use:", interfaces);
    for( int op = 1; op < OPCODES; op++ )
        printf(" %d:%d", op, used[op]);
    printf("\n");
    find_grid();
    test_what_is_read();
    for( int op = 1; op < OPCODES; op++ )
        push_own(Interface_GetTree(g_core->interface), op);
    RS_CS1Host_Init(
        &g_v3,
        Interface_GetTree(g_core->interface),
        Configs_Provider(g_core->configs),
        PlayerData_GetV3Data(g_core->player_data).inventories,
        PlayerData_GetV3Data(g_core->player_data).varps,
        PlayerData_GetV3Data(g_core->player_data).stats);
    test_changes();
    end_game();
    printf("conditions: PASS\n");
    return 0;
}
