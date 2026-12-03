/*
 * The opcodes that used to decode as raw `_<number>` and now have handlers,
 * driven through the real VM dispatch into the real RS_CS2Host_Exec.
 *
 * Each case pins behaviour taken from a reference client, not from this
 * client's own code: the rev-239 Java deob (Statics.java) where it has a
 * handler, the native rev-216 client where it does not. The comment on each
 * names which.
 *
 *   210   cc_find_param         the first dynamic child matching two params
 *   216   if_query_refine       filters the children iterator by param
 *   1506  cc_getparentlayer     the layer, or the component an interface is
 *                               mounted into
 *   4127  safeparseint          Integer.parseInt, value then success flag
 *   7451, 7453..7456, 7460      the indexed minimenu family
 *   7800..7820                  hiscores, with no transport
 *   8020  enum_getinputs        the enum's keys as an array
 *   3630, 3639                  a friend-list sort through dispatch
 *
 * No cache: the provider is an empty dat2 build cache, and every config a case
 * reads is written by hand into a CS2 config store (cfgstore_test_synth.h),
 * which is where the ops read them; so nothing here can skip.
 */

#include "cs2vm2/cs2_opcode.h"
#include "mem/torirs_mem.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "cfgstore/test/cfgstore_test_synth.h"
#include "engine/torirs_types.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "net/rev/revpacket.h"
#include "game/rs_clan.h"
#include "game/rs_social.h"
#include "inv/inv_manager.h"
#include "toridraw_font.h"
#include "ui/uitree.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( cond )                                                                                 \
        {                                                                                          \
            printf("  ok   ");                                                                     \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
        else                                                                                       \
        {                                                                                          \
            printf("  FAIL ");                                                                     \
            printf(__VA_ARGS__);                                                                   \
            printf("\n       (%s at %s:%d)\n", #cond, __FILE__, __LINE__);                         \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

struct Fixture
{
    struct UITree* tree;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct InvManager invs;
    struct RS_CS2Host host;
    struct CS2VM2 vm;
    struct CS2VM2_Thread* thread;
    struct CS2VM2_Script script;
    uint16_t opcodes[16];
    int int_operands[16];
    char* string_operands[16];
};

static void
fixture_init(struct Fixture* fx)
{
    memset(fx, 0, sizeof(*fx));
    fx->tree = UITree_New(256);
    fx->bc = dat2_buildcache_new();
    fx->provider = dat2_buildcache_as_provider(fx->bc);
    /* Every provider the client makes carries its cache's identity, and
     * the host asks it (RS_CS2Host_GePricesAreLong: rev 241 on, Grand
     * Exchange prices are longs); CacheProvider_Profile asserts one is set.
     * The current revision's. */
    {
        struct RSCache profile;
        bool const known = RSCache_ProfileByName("osrs243", &profile);

        assert(known);
        (void)known;
        CacheProvider_SetProfile(fx->provider, &profile);
    }
    InvManager_Init(&fx->invs);
    RS_CS2Host_Init(&fx->host, fx->tree, fx->provider, &fx->invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(&fx->host);
    CS2VM2_Init(&fx->vm);
    CS2VM2_BindHost(&fx->vm, &fx->host, RS_CS2Host_Exec);
    fx->thread = CS2VM2_ThreadMain(&fx->vm);
}

static void
fixture_free(struct Fixture* fx)
{
    CS2VM2_Free(&fx->vm);
    RS_CS2Host_Free(&fx->host);
    InvManager_Free(&fx->invs);
    UITree_Free(fx->tree);
    dat2_buildcache_free(fx->bc);
}

/* A script step: an int constant, a string constant, or the opcode under test. */
struct Step
{
    int opcode;
    int int_operand;
    char const* string_operand;
};

/* A children iterator to install once the script is pushed -- starting a script
 * resets the iterator, so seeding it before `run` would be wiped. */
struct IteratorSeed
{
    int parent_id;
    int cursor;
    int count;
    int ids[8];
};
static struct IteratorSeed const* g_iterator_seed = NULL;

#define INT(v) { CS2_OP_PUSH_CONSTANT_INT, (v), NULL }
#define STR(s) { CS2_OP_PUSH_CONSTANT_STRING, 0, (s) }
#define OP(o) { (o), 0, NULL }

/* Run `steps` then RETURN on the fixture's thread, leaving whatever the steps
 * pushed on its stacks. Returns the run's exec code. */
static int
run(struct Fixture* fx, struct Step const* steps, int count)
{
    assert(count + 1 <= (int)(sizeof(fx->opcodes) / sizeof(fx->opcodes[0])));
    CS2VM2_ScriptInit(&fx->script);
    fx->script.script_id = 998216;
    fx->script.op_count = count + 1;
    fx->script.opcodes = fx->opcodes;
    fx->script.int_operands = fx->int_operands;
    fx->script.string_operands = fx->string_operands;
    for( int i = 0; i < count; i++ )
    {
        fx->opcodes[i] = (uint16_t)steps[i].opcode;
        fx->int_operands[i] = steps[i].int_operand;
        fx->string_operands[i] = (char*)steps[i].string_operand;
    }
    fx->opcodes[count] = (uint16_t)CS2_OP_RETURN;
    CS2VM2_ScriptPrepare(&fx->script); /* what a loader does */
    CS2VM2_PushCallScript(fx->thread, &fx->script);
    if( g_iterator_seed )
    {
        fx->thread->children_iter_parent = g_iterator_seed->parent_id;
        fx->thread->children_iter_index = g_iterator_seed->cursor;
        fx->thread->children_iter_count = g_iterator_seed->count;
        for( int i = 0; i < g_iterator_seed->count; i++ )
            fx->thread->children_iter_indices[i] = g_iterator_seed->ids[i];
    }
    return CS2VM2_RunScript(fx->thread);
}

static int
pop_int(struct Fixture* fx)
{
    int value = INT_MIN;
    CHECK(CS2VM2_PopInt(fx->thread, &value) == CS2VM_EXECNO_OK, "an int was pushed");
    return value;
}

static int32_t
push_layer(struct Fixture* fx, int32_t parent, int component_id)
{
    struct UITreeNodeSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = component_id;
    int32_t const idx = UITree_Push(fx->tree, parent, &spec);
    assert(idx >= 0);
    return idx;
}

/*
 * 216. class332.method7945: keep an entry when the component's param -- or the
 * ParamType default where it has none -- equals the value; keep the order;
 * leave the cursor alone; push the new count.
 */
static void
test_query_refine(void)
{
    struct Fixture fx;
    int const parent_id = (900 << 16) | 3;
    printf("216 if_query_refine\n");

    fixture_init(&fx);
    int32_t const root = push_layer(&fx, -1, (900 << 16) | 0);
    int32_t const parent = push_layer(&fx, root, parent_id);
    for( int sub = 0; sub < 3; sub++ )
    {
        int32_t const child = UITree_CcCreate(fx.tree, parent, parent_id, 5, sub);
        CHECK(child >= 0, "dynamic child %d created", sub);
    }

    {
        static struct CfgStoreSynth sy;
        memset(&sy, 0, sizeof(sy));
        CfgStoreSynth_ParamInt(&sy, 50, 7);
        CfgStoreSynth_ParamString(&sy, 51, NULL);
        fx.provider->cfgstore = CfgStoreSynth_Build(&sy);
    }

    int const child1 = fx.tree->components[UITree_FindChildBySubid(fx.tree, parent, parent_id, 1)].component_id;
    int const child0 = fx.tree->components[UITree_FindChildBySubid(fx.tree, parent, parent_id, 0)].component_id;
    UITree_ApplyComponentParam(fx.tree, child0, 50, 7, NULL);
    UITree_ApplyComponentParam(fx.tree, child1, 50, 9, NULL);
    UITree_ApplyComponentParam(fx.tree, child1, 51, 0, "a");

    /* Int value 7: child 0 by its entry, child 2 by the default. */
    struct IteratorSeed const seed = { parent_id, 1, 3, { 0, 1, 2 } };
    g_iterator_seed = &seed;
    struct Step const by_int[] = { INT(50), INT(7), INT(0), OP(CS2_OP_IF_QUERY_REFINE) };
    CHECK(run(&fx, by_int, 4) == CS2VM_EXECNO_DONE, "refine by an int runs");
    int count = pop_int(&fx);
    CHECK(count == 2, "two children match 7, one by the default, got %d", count);
    CHECK(fx.thread->children_iter_indices[0] == 0 && fx.thread->children_iter_indices[1] == 2,
        "survivors keep their order: 0 then 2");
    CHECK(fx.thread->children_iter_index == 1, "the walk cursor is not reset");

    /* Null value: only a string param with no entry and no default. */
    struct Step const by_null[] = { INT(51), INT(-1), OP(CS2_OP_IF_QUERY_REFINE) };
    CHECK(run(&fx, by_null, 3) == CS2VM_EXECNO_DONE, "refine by null runs");
    count = pop_int(&fx);
    CHECK(count == 2, "the two children with no string entry are null, got %d", count);

    /* String value, and an int never equals a string. */
    struct Step const by_string[] = { INT(51), STR("a"), INT(2), OP(CS2_OP_IF_QUERY_REFINE) };
    CHECK(run(&fx, by_string, 4) == CS2VM_EXECNO_DONE, "refine by a string runs");
    count = pop_int(&fx);
    CHECK(count == 1, "one child holds \"a\", got %d", count);
    CHECK(fx.thread->children_iter_indices[0] == 1, "and it is child 1");

    /* A long value has no stack here: the script aborts. */
    struct Step const by_long[] = { INT(50), INT(1), OP(CS2_OP_IF_QUERY_REFINE) };
    CHECK(run(&fx, by_long, 3) == CS2VM_EXECNO_ERROR, "a long base type aborts");
    g_iterator_seed = NULL;

    fixture_free(&fx);
}

/*
 * 210. Statics.java opcode 210 + method2627: the first dynamic child, in sub-id
 * order, whose param1 equals value1 and param2 equals value2 (a param below 0
 * is not compared) becomes the target and 1 is pushed; a miss pushes 0 and
 * leaves the target alone. This is how every ui_highlight script finds its own
 * box by (kind, id), so a tab flash that could not be found could not be
 * cleared either.
 */
static void
test_find_param(void)
{
    struct Fixture fx;
    int const layer_id = (900 << 16) | 3;
    printf("210 cc_find_param\n");

    fixture_init(&fx);
    int32_t const root = push_layer(&fx, -1, (900 << 16) | 0);
    int32_t const layer = push_layer(&fx, root, layer_id);
    /* Created out of sub-id order: the walk must still answer the lowest. */
    int const subs[3] = { 2, 0, 1 };
    for( int i = 0; i < 3; i++ )
        CHECK(UITree_CcCreate(fx.tree, layer, layer_id, 0, subs[i]) >= 0, "child %d created", subs[i]);

    {
        static struct CfgStoreSynth sy;
        memset(&sy, 0, sizeof(sy));
        CfgStoreSynth_ParamInt(&sy, 60, -1);
        CfgStoreSynth_ParamInt(&sy, 61, 5);
        CfgStoreSynth_ParamString(&sy, 62, NULL);
        fx.provider->cfgstore = CfgStoreSynth_Build(&sy);
    }

    int child[3];
    for( int sub = 0; sub < 3; sub++ )
        child[sub] = fx.tree->components[UITree_FindChildBySubid(fx.tree, layer, layer_id, sub)].component_id;
    /* Two tab highlights (kind 2) for tabs 1 and 2, and one of kind 1. */
    UITree_ApplyComponentParam(fx.tree, child[0], 60, 1, NULL);
    UITree_ApplyComponentParam(fx.tree, child[0], 61, 1, NULL);
    UITree_ApplyComponentParam(fx.tree, child[1], 60, 2, NULL);
    UITree_ApplyComponentParam(fx.tree, child[1], 61, 1, NULL);
    UITree_ApplyComponentParam(fx.tree, child[2], 60, 2, NULL);
    UITree_ApplyComponentParam(fx.tree, child[2], 61, 2, NULL);
    UITree_ApplyComponentParam(fx.tree, child[2], 62, 0, "b");

    /* (kind 2, id 2) is child 2, and only child 2: the id is compared too. */
    CS2VM2_SetActiveAndDotComponentId(fx.thread, layer_id);
    struct Step const both[] = {
        INT(layer_id), INT(60), INT(2), INT(61), INT(2), INT(0), INT(0), OP(CS2_OP_CC_FIND_PARAM)
    };
    CHECK(run(&fx, both, 8) == CS2VM_EXECNO_DONE, "a two-param find runs");
    CHECK(pop_int(&fx) == 1, "(kind 2, id 2) is found");
    CHECK(fx.thread->active_component_id == child[2], "and child 2 is the target");

    /* (kind 2, id 1) is child 1, not child 2 -- a stale tab's box is its own. */
    struct Step const other[] = {
        INT(layer_id), INT(60), INT(2), INT(61), INT(1), INT(0), INT(0), OP(CS2_OP_CC_FIND_PARAM)
    };
    CHECK(run(&fx, other, 8) == CS2VM_EXECNO_DONE, "a second find runs");
    CHECK(pop_int(&fx) == 1, "(kind 2, id 1) is found");
    CHECK(fx.thread->active_component_id == child[1], "and child 1 is the target");

    /* One param (param2 = -1, its selector -1): the LOWEST sub-id of kind 2. */
    struct Step const one[] = {
        INT(layer_id), INT(60), INT(2), INT(-1), INT(0), INT(-1), OP(CS2_OP_CC_FIND_PARAM)
    };
    CHECK(run(&fx, one, 7) == CS2VM_EXECNO_DONE, "a one-param find runs");
    CHECK(pop_int(&fx) == 1, "kind 2 is found");
    CHECK(fx.thread->active_component_id == child[1], "child 1, the lowest sub-id of kind 2");

    /* The ParamType default answers for a child with no entry: none has an
     * id of 5 of its own, and every child has one, so nothing matches 5. */
    struct Step const by_default[] = {
        INT(layer_id), INT(61), INT(5), INT(-1), INT(0), INT(-1), OP(CS2_OP_CC_FIND_PARAM)
    };
    CHECK(run(&fx, by_default, 7) == CS2VM_EXECNO_DONE, "a default find runs");
    CHECK(pop_int(&fx) == 0, "no child holds 5");
    CHECK(fx.thread->active_component_id == child[1], "a miss leaves the target alone");

    /* A string value, and the dot form targets the dot component. */
    struct Step const by_string[] = {
        INT(layer_id), INT(62), STR("b"), INT(-1), INT(2), INT(-1), { CS2_OP_CC_FIND_PARAM, 1, NULL }
    };
    CHECK(run(&fx, by_string, 7) == CS2VM_EXECNO_DONE, "a string find runs");
    CHECK(pop_int(&fx) == 1, "\"b\" is found");
    CHECK(fx.thread->dot_component_id == child[2], "and the dot form targets child 2");

    /* 211 if_query fills the iterator and pushes the count; it does not move
     * the target (Statics 211 only calls method7242). The highlight scripts
     * query the layer between creating a box and building its outline under
     * it, so a query that retargeted put the outline on the layer. */
    CS2VM2_SetActiveAndDotComponentId(fx.thread, child[2]);
    struct Step const query[] = { INT(0), INT(layer_id), INT(-1), OP(CS2_OP_IF_QUERY) };
    CHECK(run(&fx, query, 4) == CS2VM_EXECNO_DONE, "if_query runs");
    CHECK(pop_int(&fx) == 3, "if_query counts three children");
    CHECK(fx.thread->active_component_id == child[2], "if_query leaves the active component alone");

        /* An absent layer is a miss, not an abort. */
    struct Step const no_layer[] = {
        INT((901 << 16) | 3), INT(60), INT(2), INT(-1), INT(0), INT(-1), OP(CS2_OP_CC_FIND_PARAM)
    };
    CHECK(run(&fx, no_layer, 7) == CS2VM_EXECNO_DONE, "a find under no layer runs");
    CHECK(pop_int(&fx) == 0, "and finds nothing");

    fixture_free(&fx);
}

/* 1506. method8110: the layer, else the mount of the component's interface. */
static void
test_parent_layer(void)
{
    struct Fixture fx;
    printf("1506 cc_getparentlayer\n");

    fixture_init(&fx);
    int32_t const top = push_layer(&fx, -1, (161 << 16) | 0);
    int32_t const mount = push_layer(&fx, top, (161 << 16) | 5);
    int32_t const root = push_layer(&fx, mount, (900 << 16) | 0);
    (void)push_layer(&fx, root, (900 << 16) | 1);

    struct Step const get[] = { OP(CS2_OP_CC_GETPARENTLAYER) };
    CS2VM2_SetActiveAndDotComponentId(fx.thread, (900 << 16) | 1);
    CHECK(run(&fx, get, 1) == CS2VM_EXECNO_DONE, "runs");
    CHECK(pop_int(&fx) == ((900 << 16) | 0), "a component with a layer answers its layer");

    CS2VM2_SetActiveAndDotComponentId(fx.thread, (900 << 16) | 0);
    CHECK(run(&fx, get, 1) == CS2VM_EXECNO_DONE, "runs");
    CHECK(pop_int(&fx) == ((161 << 16) | 5), "an interface root answers the component it is mounted into");

    CS2VM2_SetActiveAndDotComponentId(fx.thread, (161 << 16) | 0);
    CHECK(run(&fx, get, 1) == CS2VM_EXECNO_DONE, "runs");
    CHECK(pop_int(&fx) == -1, "a top-level interface answers -1");

    fixture_free(&fx);
}

/* 4127. Statics.java:52960, Integer.parseInt's rules. */
static void
test_safe_parse_int(void)
{
    struct Case
    {
        char const* text;
        int value;
        int ok;
    } const cases[] = {
        { "123", 123, 1 },
        { "+5", 5, 1 },
        { "-2147483648", INT_MIN, 1 },
        { "2147483647", INT_MAX, 1 },
        { "2147483648", 0, 0 },
        { " 5", 0, 0 },
        { "12a", 0, 0 },
        { "", 0, 0 },
        { "-", 0, 0 },
        { "0x10", 0, 0 },
    };
    printf("4127 safeparseint\n");
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct Fixture fx;
        fixture_init(&fx);
        struct Step const steps[] = { STR(cases[i].text), OP(CS2_OP_SAFEPARSEINT) };
        CHECK(run(&fx, steps, 2) == CS2VM_EXECNO_DONE, "\"%s\" runs", cases[i].text);
        int const ok = pop_int(&fx);
        int const value = pop_int(&fx);
        CHECK(ok == cases[i].ok && value == cases[i].value,
            "\"%s\" -> (%d, %d), want (%d, %d)", cases[i].text, value, ok, cases[i].value, cases[i].ok);
        fixture_free(&fx);
    }
}

/* 7451, 7453..7456, 7460. The native client's ExecuteCommand7400To7499. */
static void
test_minimenu_indexed(void)
{
    struct Fixture fx;
    struct RS_ClientOpContext cancel;
    struct RS_ClientOpContext loc;
    struct RS_ClientOpContext player;
    printf("7451..7460 indexed minimenu\n");

    fixture_init(&fx);
    memset(&cancel, 0, sizeof(cancel));
    cancel.kind = -1;
    memset(&loc, 0, sizeof(loc));
    loc.kind = RS_CLIENTOP_LOC;
    loc.type = 1276;
    loc.coord = RS_CLIENTOP_COORD(0, 3200, 3200);
    memset(&player, 0, sizeof(player));
    player.kind = RS_CLIENTOP_PLAYER;
    player.uid = 42;
    RS_ClientOpMenuEntrySet(&fx.host.tables->clientop, 0, RS_MINIMENU_TYPE_NONE, &cancel);
    RS_ClientOpMenuEntrySet(&fx.host.tables->clientop, 1, RS_MINIMENU_TYPE_LOC, &loc);
    RS_ClientOpMenuEntrySet(&fx.host.tables->clientop, 2, RS_MINIMENU_TYPE_PLAYER, &player);
    fx.host.tables->clientop.menu_entry_count = 3;
    fx.host.tables->clientop.menu_hovered_index = 2;

    struct Step const type_at_1[] = { INT(1), OP(CS2_OP_MINIMENU_TYPEAT) };
    run(&fx, type_at_1, 2);
    CHECK(pop_int(&fx) == RS_MINIMENU_TYPE_LOC, "typeat(1) is the loc row's type");
    struct Step const type_at_9[] = { INT(9), OP(CS2_OP_MINIMENU_TYPEAT) };
    run(&fx, type_at_9, 2);
    CHECK(pop_int(&fx) == 0, "typeat out of range is 0");

    struct Step const loc_at_1[] = { INT(1), OP(CS2_OP_MINIMENU_FINDLOCAT) };
    run(&fx, loc_at_1, 2);
    CHECK(pop_int(&fx) == 1, "findlocat(1) finds the loc");
    CHECK(fx.host.tables->clientop.active[RS_CLIENTOP_LOC].type == 1276, "and makes it the active loc");

    struct Step const loc_at_2[] = { INT(2), OP(CS2_OP_MINIMENU_FINDLOCAT) };
    run(&fx, loc_at_2, 2);
    CHECK(pop_int(&fx) == 0, "findlocat on a player row is 0");
    CHECK(fx.host.tables->clientop.active[RS_CLIENTOP_LOC].type == 1276, "and leaves the active loc alone");

    struct Step const npc_at_1[] = { INT(1), OP(CS2_OP_MINIMENU_FINDNPCAT) };
    run(&fx, npc_at_1, 2);
    CHECK(pop_int(&fx) == 0, "findnpcat on a loc row is 0");

    struct Step const player_at_2[] = { INT(2), OP(CS2_OP_MINIMENU_FINDPLAYERAT) };
    run(&fx, player_at_2, 2);
    CHECK(pop_int(&fx) == 1, "findplayerat(2) finds the player");
    CHECK(fx.host.tables->clientop.active[RS_CLIENTOP_PLAYER].uid == 42, "and makes it the active player");

    struct Step const hovered[] = { OP(CS2_OP_MINIMENU_HOVERED_INDEX) };
    run(&fx, hovered, 1);
    CHECK(pop_int(&fx) == 2, "hovered_index answers the popup's hovered row");

    fixture_free(&fx);
}

/* 7800..7820 with no hiscores transport: a lookup fails, the getters say no data. */
static void
test_hiscores(void)
{
    struct Fixture fx;
    printf("7800..7820 hiscores\n");

    fixture_init(&fx);
    struct Step const status[] = { OP(CS2_OP_HISCORE_GETSTATUS) };
    run(&fx, status, 1);
    CHECK(pop_int(&fx) == 0, "status is 0 before any lookup");

    struct Step const lookup[] = { STR("bob"), INT(0), OP(CS2_OP_HISCORE_LOOKUP) };
    CHECK(run(&fx, lookup, 3) == CS2VM_EXECNO_DONE, "a lookup runs");
    CHECK(fx.thread->ints_stack_top == 0 && fx.thread->strs_stack_top == 0, "consuming its name and type");
    run(&fx, status, 1);
    CHECK(pop_int(&fx) == 3, "and fails: status 3");

    struct Step const skill_rank[] = { INT(0), OP(CS2_OP_HISCORE_GETSKILLRANK) };
    run(&fx, skill_rank, 2);
    CHECK(pop_int(&fx) == -1, "a skill rank with no data is -1");

    struct Step const overall_xp[] = { OP(CS2_OP_HISCORE_GETOVERALLXP) };
    run(&fx, overall_xp, 1);
    CHECK(pop_int(&fx) == -1 && pop_int(&fx) == -1, "overall xp with no data is -1, -1");

    struct Step const clear[] = { OP(CS2_OP_HISCORE_CLEAR) };
    run(&fx, clear, 1);
    run(&fx, status, 1);
    CHECK(pop_int(&fx) == 0, "clear resets the status");

    fixture_free(&fx);
}

/* 8020. Statics.java:57736: the keys, and a script error on a type mismatch. */
static void
test_enum_get_inputs(void)
{
    struct Fixture fx;
    printf("8020 enum_getinputs\n");

    fixture_init(&fx);
    {
        static struct CfgStoreSynth sy;
        static int const keys[3] = { 3, 1, 4 };
        static int const values[3] = { 0, 0, 0 };
        memset(&sy, 0, sizeof(sy));
        CfgStoreSynth_EnumInts(&sy, 77, 'i', 'i', keys, values, 3);
        fx.provider->cfgstore = CfgStoreSynth_Build(&sy);
    }

    struct Step const inputs[] = { INT('i'), INT(77), OP(CS2_OP_ENUM_GETINPUTS), OP(CS2_OP_ARRAY_SIZE) };
    CHECK(run(&fx, inputs, 4) == CS2VM_EXECNO_DONE, "enum_getinputs runs");
    CHECK(pop_int(&fx) == 3, "and its array holds the three keys");

    struct Step const inputs_again[] = { INT('i'), INT(77), OP(CS2_OP_ENUM_GETINPUTS) };
    run(&fx, inputs_again, 3);
    struct CS2VM2_Str* handle = NULL;
    CHECK(CS2VM2_PopStr(fx.thread, &handle) == CS2VM_EXECNO_OK, "an array handle was pushed");
    struct CS2VM2_Array const* array = (struct CS2VM2_Array const*)(void const*)handle;
    CHECK(array->size == 3 && array->cells.ints[0] == 3 && array->cells.ints[1] == 1 &&
              array->cells.ints[2] == 4,
        "in the enum's own order");

    struct Step const wrong_type[] = { INT('o'), INT(77), OP(CS2_OP_ENUM_GETINPUTS) };
    CHECK(run(&fx, wrong_type, 3) == CS2VM_EXECNO_ERROR, "a mismatched input type aborts the script");

    fixture_free(&fx);
}

/* 3630 + 3639 through dispatch: the chain reaches the store and apply sorts. */
static void
test_friend_sort_dispatch(void)
{
    struct Fixture fx;
    struct RS_Social social;
    int filter_modes[3] = { 0, 0, 0 };
    printf("3630/3639 friendlist sort through dispatch\n");

    fixture_init(&fx);
    RS_Social_Init(&social);
    RS_Social_AddFriend(&social, "amy", 1);
    RS_Social_AddFriend(&social, "zed", 1);
    RS_CS2Host_SetSocial(&fx.host, &social, filter_modes, 1);

    struct Step const sort[] = {
        OP(CS2_OP_FRIENDLIST_SORT_RESET),
        INT(0),
        OP(CS2_OP_FRIENDLIST_SORT_NAME),
        OP(CS2_OP_FRIENDLIST_SORT_APPLY),
    };
    CHECK(run(&fx, sort, 4) == CS2VM_EXECNO_DONE, "reset, name descending, apply runs");
    CHECK(fx.thread->ints_stack_top == 0, "the comparator consumed its boolean");
    CHECK(strcmp(social.friend_name[0], "zed") == 0, "the list is sorted by name descending");

    fixture_free(&fx);
}

/* 3903-3913 through dispatch: the slot UPDATE_STOCKMARKET_SLOT stored. */
static void
test_stockmarket_offer(void)
{
    struct Fixture fx;
    printf("3903-3913 Grand Exchange offer getters\n");

    fixture_init(&fx);
    fx.host.stockmarket[3] = (struct RS_CS2StockmarketOffer){
        .status = 8 | 5, .obj = 4151, .price = 1200, .count = 10, .completed_count = 4,
        .completed_gold = 4800,
    };
    struct Step const read[] = {
        INT(3), OP(CS2_OP_STOCKMARKET_GETOFFERTYPE),
        INT(3), OP(CS2_OP_STOCKMARKET_GETOFFERITEM),
        INT(3), OP(CS2_OP_STOCKMARKET_GETOFFERCOMPLETEDGOLD),
        INT(3), OP(CS2_OP_STOCKMARKET_ISOFFERFINISHED),
        INT(0), OP(CS2_OP_STOCKMARKET_ISOFFEREMPTY),
    };
    CHECK(run(&fx, read, 10) == CS2VM_EXECNO_DONE, "the getters run");
    CHECK(pop_int(&fx) == 1, "slot 0 is empty");
    CHECK(pop_int(&fx) == 1, "state 5 is finished");
    CHECK(pop_int(&fx) == 4151, "item");
    CHECK(pop_int(&fx) == 1, "status bit 8 is a sell offer");
    {
        int64_t gold = 0;

        /* Rev 241 on, a price is a long, on the long stack. */
        CHECK(CS2VM2_PopLong(fx.thread, &gold) == CS2VM_EXECNO_OK && gold == 4800, "completed gold, a long");
    }

    struct Step const outside[] = { INT(8), OP(CS2_OP_STOCKMARKET_GETOFFERPRICE) };
    CHECK(run(&fx, outside, 2) == CS2VM_EXECNO_ERROR, "slot 8 aborts the script, as the client throws");
    fixture_free(&fx);
}

/* 3914-3926: the list UPDATE_TRADINGPOST carries, sorted stably. */
static void
test_trading_post(void)
{
    struct Fixture fx;
    printf("3914-3926 trading post\n");

    fixture_init(&fx);
    fx.host.map_world = 302;
    struct PktTradingPostOffer offers[3] = {
        { "carl", "", 301, 1000000 - 61000, 5, 100 },
        { "anna", "old", 302, 1000000, 9, 50 },
        { "bert", "", 303, 1000000, 5, 75 },
    };
    struct PktUpdateTradingPost list = { 1, 1000000, 995, 1, 3, offers };
    RS_CS2Host_ApplyTradingPost(&fx.host, &list, 5000);

    fx.host.client.now_ms = 5000 + 3723000; /* 1h 2m 3s after the list arrived */
    struct Step const read[] = {
        OP(CS2_OP_TRADINGPOST_GETTOTALOFFERS),
        INT(1), OP(CS2_OP_TRADINGPOST_GETOFFERNAME),
        INT(1), OP(CS2_OP_TRADINGPOST_GETOFFERPREVIOUSNAME),
        INT(0), OP(CS2_OP_TRADINGPOST_GETOFFERAGE),
        INT(2), OP(CS2_OP_TRADINGPOST_GETOFFERITEM),
    };
    CHECK(run(&fx, read, 9) == CS2VM_EXECNO_DONE, "the getters run");
    CHECK(pop_int(&fx) == 995, "every offer answers the list's item");
    struct CS2VM2_Str* text = NULL;
    CHECK(CS2VM2_PopStr(fx.thread, &text) == CS2VM_EXECNO_OK && text &&
              strcmp(text->text, "1:03:04") == 0,
        "age is h:mm:ss on the server clock, got %s", text ? text->text : "(null)");
    CHECK(CS2VM2_PopStr(fx.thread, &text) == CS2VM_EXECNO_OK && text && strcmp(text->text, "old") == 0,
        "previous name");
    CHECK(CS2VM2_PopStr(fx.thread, &text) == CS2VM_EXECNO_OK && text && strcmp(text->text, "anna") == 0,
        "name");
    CHECK(pop_int(&fx) == 3, "three offers");

    /* Price ascending keeps carl before bert (both 5): the sort is stable. */
    struct Step const by_price[] = { INT(1), OP(CS2_OP_TRADINGPOST_SORTBY_PRICE) };
    CHECK(run(&fx, by_price, 2) == CS2VM_EXECNO_DONE, "sort by price");
    CHECK(strcmp(fx.host.trading_post.offers[0].name, "carl") == 0 &&
              strcmp(fx.host.trading_post.offers[1].name, "bert") == 0 &&
              strcmp(fx.host.trading_post.offers[2].name, "anna") == 0,
        "stable ascending price order");

    /* World ascending with the own world first. */
    struct Step const by_world[] = { INT(1), INT(1), OP(CS2_OP_TRADINGPOST_SORTFILTERBY_WORLD) };
    CHECK(run(&fx, by_world, 3) == CS2VM_EXECNO_DONE, "sort by world");
    CHECK(fx.host.trading_post.offers[0].world == 302 && fx.host.trading_post.offers[1].world == 301,
        "own world 302 first, then ascending");

    struct Step const outside[] = { INT(3), OP(CS2_OP_TRADINGPOST_GETOFFERWORLD) };
    CHECK(run(&fx, outside, 2) == CS2VM_EXECNO_ERROR, "an index past the list aborts");

    struct PktUpdateTradingPost const absent = { 0 };
    RS_CS2Host_ApplyTradingPost(&fx.host, &absent, 5000);
    struct Step const total[] = { OP(CS2_OP_TRADINGPOST_GETTOTALOFFERS) };
    CHECK(run(&fx, total, 1) == CS2VM_EXECNO_DONE && pop_int(&fx) == 0, "no list is zero offers");
    fixture_free(&fx);
}

/* 3890 / core 76: the varclan profile read through dispatch. */
static void
test_clan_reads(void)
{
    struct Fixture fx;
    printf("3850/3852/3890 clan reads through dispatch\n");

    fixture_init(&fx);
    struct Step const none[] = { OP(CS2_OP_CLANPROFILE_FIND), INT(0), OP(CS2_OP_ACTIVECLANCHANNEL_FIND_AFFINED) };
    CHECK(run(&fx, none, 3) == CS2VM_EXECNO_DONE, "finds run with nothing received");
    CHECK(pop_int(&fx) == 0, "no affined channel");
    CHECK(pop_int(&fx) == 0, "no clan profile");

    uint8_t const channel[] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 5, 'C', 0, 0, 2, 3, 0, 1,
        'a', 'm', 'y', 0, 7, 1, 0x2d,
    };
    CHECK(RS_ClanStore_ApplyChannelFull(&fx.host.clan, channel, (int)sizeof(channel)), "channel decodes");
    struct Step const read[] = {
        INT(0), OP(CS2_OP_ACTIVECLANCHANNEL_FIND_AFFINED),
        OP(CS2_OP_ACTIVECLANCHANNEL_GETUSERCOUNT),
        INT(0), OP(CS2_OP_ACTIVECLANCHANNEL_GETUSERWORLD),
    };
    CHECK(run(&fx, read, 5) == CS2VM_EXECNO_DONE, "the channel reads run");
    CHECK(pop_int(&fx) == 301, "user world");
    CHECK(pop_int(&fx) == 1, "one user");
    CHECK(pop_int(&fx) == 1, "affined 0 found");

    struct Step const unfound[] = { OP(CS2_OP_ACTIVECLANSETTINGS_GETCLANNAME) };
    CHECK(run(&fx, unfound, 1) == CS2VM_EXECNO_ERROR, "a settings getter with none found aborts");
    fixture_free(&fx);
}

/*
 * 3119 / 3228 / 3229 / 8520: which handler the host's dispatch reaches.
 *
 * The client-state commands share one long run of `case` labels in
 * rs_cs2_host_exec_dispatch, and the group commands were once set down inside
 * it with their own `return`: every label above them -- mes_typed through
 * translations_clear -- was answered by group_getvar, which under NDEBUG
 * pushes an int and does nothing else. translations_set therefore filled no
 * table, and chat printed "music track: @mes_hl_red@Dream" (2026-11-09).
 */
static void
test_client_state_dispatch(void)
{
    struct Fixture fx;
    char const line[] = "@mes_hl_red@Dream";
    int const line_len = (int)sizeof(line) - 1;
    int64_t group = 0;
    printf("3119/3228/3229/8520 client-state and group commands reach their own handlers\n");

    fixture_init(&fx);
    CHECK(ToriDraw_FontMarkupTokenLength(line, line_len, 0, NULL) == 0, "with no table, @mes_hl_red@ is text");

    struct Step const set[] = { STR("mes_hl_red"), STR("<col=ff3045>"), OP(CS2_OP_TRANSLATIONS_SET) };
    CHECK(run(&fx, set, 3) == CS2VM_EXECNO_DONE, "translations_set runs");
    CHECK(fx.thread->ints_stack_top == 0 && fx.thread->strs_stack_top == 0, "taking two strings and pushing nothing");
    CHECK(ToriDraw_FontMarkupTokenLength(line, line_len, 0, NULL) == 12, "and @mes_hl_red@ is now a token");

    struct Step const hide[] = { INT(0), OP(CS2_OP_RENDERSELF) };
    CHECK(fx.host.client.render_self, "the local player draws by default");
    CHECK(run(&fx, hide, 2) == CS2VM_EXECNO_DONE, "renderself(false) runs");
    CHECK(fx.thread->ints_stack_top == 0, "taking its boolean and pushing nothing");
    CHECK(!fx.host.client.render_self, "and the local player no longer draws");

    /* N2: what deadman_spectator_names (proc 2179, from clientscripts 2070 /
     * 2071) runs: reset, then friends (its argument 1) or others (2). The
     * mask the overhead names read (app_overlay_player_name_shown). */
    struct Step const others[] = { OP(CS2_OP_RESETDRAWPLAYERNAMES), INT(1), OP(CS2_OP_SETDRAWPLAYERNAMES_OTHERS) };
    CHECK(fx.host.client.draw_player_names == 0, "no names by default");
    CHECK(run(&fx, others, 3) == CS2VM_EXECNO_DONE, "resetdrawplayernames; setdrawplayernames_others(true) runs");
    CHECK(fx.host.client.draw_player_names == RS_CS2_DRAW_NAMES_OTHERS, "and names everyone else");
    struct Step const friends[] = { OP(CS2_OP_RESETDRAWPLAYERNAMES), INT(1), OP(CS2_OP_SETDRAWPLAYERNAMES_FRIENDS) };
    CHECK(run(&fx, friends, 3) == CS2VM_EXECNO_DONE, "the friends form runs");
    CHECK(fx.host.client.draw_player_names == RS_CS2_DRAW_NAMES_FRIENDS, "and names friends only");
    struct Step const self[] = { INT(1), OP(CS2_OP_SETDRAWPLAYERNAMES_SELF), INT(0),
                                 OP(CS2_OP_SETDRAWPLAYERNAMES_FRIENDS) };
    CHECK(run(&fx, self, 4) == CS2VM_EXECNO_DONE && fx.host.client.draw_player_names == RS_CS2_DRAW_NAMES_SELF,
        "each bit set and cleared on its own");

    struct Step const clear[] = { OP(CS2_OP_TRANSLATIONS_CLEAR) };
    CHECK(run(&fx, clear, 1) == CS2VM_EXECNO_DONE, "translations_clear runs");
    CHECK(fx.thread->ints_stack_top == 0, "pushing nothing");
    CHECK(ToriDraw_FontMarkupTokenLength(line, line_len, 0, NULL) == 0, "and the table is empty again");

    struct Step const get[] = { INT(0), OP(CS2_OP_GROUP_GET) };
    CHECK(run(&fx, get, 2) == CS2VM_EXECNO_DONE, "group_get runs");
    CHECK(CS2VM2_PopLong(fx.thread, &group) == CS2VM_EXECNO_OK && group == -1, "an empty slot is group -1");
    CHECK(fx.thread->ints_stack_top == 0, "and nothing else is left");
    fixture_free(&fx);
}

/*
 * minimenu_setblockmode / setaddmode / setprioritymode (7462, 7461, 7464):
 * native 216 Minimenu::SetOpProperty*Mode, a table of ten properties each. The
 * cache's phone modes are made of them -- tile marking is
 * minimenu_setblockmode(2, 0) and (4, 0), "no entity rows, no Walk here" -- and
 * they were unrouted: balanced no-ops that changed nothing, so "Mark tile"
 * never became the row under a tap.
 */
static void
test_minimenu_modes(void)
{
    struct Fixture fx;
    printf("7461/7462/7464 keep the minimenu's per-property modes\n");

    fixture_init(&fx);
    CHECK(fx.host.client.minimenu_block_mode[RS_MINIMENU_PROP_WALK] == RS_MINIMENU_MODE_NEVER &&
              fx.host.client.minimenu_block_mode[RS_MINIMENU_PROP_ENTITY] == RS_MINIMENU_MODE_NEVER,
        "nothing is blocked until a script says so");
    CHECK(fx.host.client.minimenu_add_mode[RS_MINIMENU_PROP_GLOBAL] == RS_MINIMENU_MODE_SHIFT &&
              fx.host.client.minimenu_add_mode[RS_MINIMENU_PROP_VISUAL] == RS_MINIMENU_MODE_NEVER &&
              fx.host.client.minimenu_add_mode[RS_MINIMENU_PROP_ENTITY] == RS_MINIMENU_MODE_ALWAYS,
        "a client op alone wants shift, the feedback adds no row, the rest add always");

    struct Step const block_walk[] = { INT(4), INT(0), OP(CS2_OP_MINIMENU_SETBLOCKMODE) };
    CHECK(run(&fx, block_walk, 3) == CS2VM_EXECNO_DONE, "minimenu_setblockmode(4, 0) runs");
    CHECK(fx.thread->ints_stack_top == 0, "taking its two ints and pushing nothing");
    CHECK(fx.host.client.minimenu_block_mode[RS_MINIMENU_PROP_WALK] == RS_MINIMENU_MODE_ALWAYS,
        "and Walk here is blocked");
    CHECK(fx.host.client.minimenu_add_mode[RS_MINIMENU_PROP_WALK] == RS_MINIMENU_MODE_ALWAYS,
        "in the block table only");

    struct Step const add_global[] = { INT(5), INT(0), OP(CS2_OP_MINIMENU_SETADDMODE) };
    CHECK(run(&fx, add_global, 3) == CS2VM_EXECNO_DONE, "minimenu_setaddmode(5, 0) runs");
    CHECK(fx.host.client.minimenu_add_mode[RS_MINIMENU_PROP_GLOBAL] == RS_MINIMENU_MODE_ALWAYS,
        "and a client op no longer wants shift");

    struct Step const priority[] = { INT(2), INT(3), OP(CS2_OP_MINIMENU_SETPRIORITYMODE) };
    CHECK(run(&fx, priority, 3) == CS2VM_EXECNO_DONE, "minimenu_setprioritymode(2, 3) runs");
    CHECK(fx.host.client.minimenu_priority_mode[RS_MINIMENU_PROP_ENTITY] == RS_MINIMENU_MODE_NOT_SHIFT,
        "into the priority table");

    struct Step const beyond[] = { INT(10), INT(0), OP(CS2_OP_MINIMENU_SETBLOCKMODE) };
    CHECK(run(&fx, beyond, 3) == CS2VM_EXECNO_DONE, "a property past the tenth runs");
    CHECK(fx.thread->ints_stack_top == 0, "balanced");
    CHECK(fx.host.client.minimenu_block_mode[RS_MINIMENU_PROP_EXAMINE] == RS_MINIMENU_MODE_NEVER,
        "and writes nothing");
    fixture_free(&fx);
}

int
main(void)
{
    test_client_state_dispatch();
    test_minimenu_modes();
    test_find_param();
    test_query_refine();
    test_parent_layer();
    test_safe_parse_int();
    test_minimenu_indexed();
    test_hiscores();
    test_enum_get_inputs();
    test_friend_sort_dispatch();
    test_stockmarket_offer();
    test_trading_post();
    test_clan_reads();

    if( g_fail )
    {
        printf("rs_cs2_client_parity_ops_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("rs_cs2_client_parity_ops_test: all checks passed\n");
    return 0;
}
