/*
 * The hook store under churn: random binds, rebinds, unbinds, kind clears,
 * whole-node releases and node copies across many nodes and every kind,
 * checked against a plain shadow model. The arena must compact along the way,
 * a released handle must be handed out again, and a checkpoint taken in the
 * middle must read back the same hooks as the live tree.
 */
#include "test_harness.h"
#include "ui/uitree.h"
#include "ui/uitree_checkpoint.h"
#include "ui/uitree_hook.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define STORE_NODES 48
#define STORE_STR_LEN 72

struct ShadowHook
{
    int script_id;
    int argc;
    int argv[UITREE_HOOK_ARG_MAX];
    int str_argc;
    uint64_t str_mask;
    char strs[UITREE_HOOK_STR_ARG_MAX][STORE_STR_LEN];
};

struct ShadowNode
{
    struct ShadowHook kinds[UITREE_HOOK_KIND_COUNT];
};

static struct ShadowNode g_shadow[STORE_NODES];
static uint32_t g_rng;

static uint32_t
store_rand(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng >> 8;
}

static int
store_pick(int n)
{
    return (int)(store_rand() % (uint32_t)n);
}

static uint64_t
shadow_mask(struct ShadowNode const* node)
{
    uint64_t mask = 0;
    for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
        if( node->kinds[k].script_id > 0 )
            mask |= UITREE_HOOK_BIT(k);
    return mask;
}

/* A random binding into `h`; also the arguments to hand the store. */
static void
shadow_random_hook(
    struct ShadowHook* h,
    char const** strv)
{
    memset(h, 0, sizeof(*h));
    h->script_id = 1 + store_pick(30000);
    /* Mostly short lists, now and then a long one past the cap. */
    h->argc = store_pick(8) == 0 ? store_pick(UITREE_HOOK_ARG_MAX + 1) : store_pick(5);
    for( int i = 0; i < h->argc; i++ )
        h->argv[i] = (int)store_rand() - (1 << 23);
    h->str_argc = store_pick(4) == 0 ? store_pick(UITREE_HOOK_STR_ARG_MAX + 1) : 0;
    h->str_mask = h->str_argc ? (uint64_t)store_rand() << 20 | store_rand() : 0;
    for( int i = 0; i < h->str_argc; i++ )
    {
        int const len = store_pick(6) == 0 ? STORE_STR_LEN - 1 : store_pick(12);
        for( int j = 0; j < len; j++ )
            h->strs[i][j] = (char)('a' + store_pick(26));
        h->strs[i][len] = '\0';
        strv[i] = h->strs[i];
    }
}

static int g_store_bad;

static void
store_check_node(
    struct UITree const* tree,
    int c,
    struct ShadowNode const* node,
    char const* when)
{
    uint64_t const mask = shadow_mask(node);
    if( UITree_HookMask(tree, c) != mask )
    {
        if( g_store_bad++ < 5 )
            printf("  %s: node %d mask %llx, want %llx\n", when, c,
                (unsigned long long)UITree_HookMask(tree, c), (unsigned long long)mask);
        return;
    }
    if( (mask == 0) != (UITree_CompHooks(tree, c) == 0) )
    {
        if( g_store_bad++ < 5 )
            printf("  %s: node %d holds a run iff it has a hook\n", when, c);
        return;
    }
    for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
    {
        struct ShadowHook const* want = &node->kinds[k];
        struct UITreeRuntimeScriptHook h = UITree_Hook(tree, c, (enum UITreeHookKind)k);
        int ok = UITree_HasHook(tree, c, (enum UITreeHookKind)k) == (want->script_id > 0);
        if( want->script_id <= 0 )
            ok = ok && !UITree_HookIsSet(&h);
        else
        {
            int const argc = want->argc > UITREE_HOOK_ARG_MAX ? UITREE_HOOK_ARG_MAX : want->argc;
            ok = ok && h.script_id == want->script_id && h.argc == argc && h.str_argc == want->str_argc &&
                 h.str_mask == want->str_mask;
            for( int i = 0; ok && i < argc; i++ )
                ok = UITree_HookArg(&h, i) == want->argv[i];
            for( int i = 0; ok && i < want->str_argc; i++ )
                ok = strcmp(UITree_HookStr(&h, i), want->strs[i]) == 0;
            if( ok )
            {
                char const* strv[UITREE_HOOK_STR_ARG_MAX];
                for( int i = 0; i < want->str_argc; i++ )
                    strv[i] = want->strs[i];
                ok = UITree_HookEquals(&h, want->script_id, want->argv, want->argc, want->str_mask, strv,
                    want->str_argc);
            }
        }
        if( !ok )
        {
            if( g_store_bad++ < 5 )
                printf("  %s: node %d kind %s reads back wrong\n", when, c,
                    UITree_HookKindName((enum UITreeHookKind)k));
            return;
        }
    }
}

static void
store_check_all(
    struct UITree const* tree,
    int32_t const* nodes,
    char const* when)
{
    for( int n = 0; n < STORE_NODES; n++ )
        store_check_node(tree, nodes[n], &g_shadow[n], when);
}

void
test_hook_store_churn(void)
{
    printf("TEST: hook store churn\n");

    int const parent_id = (162 << 16) | 1;
    struct UITree* tree = UITree_New(64);
    TEST_ASSERT(tree != NULL, "UITree_New");
    int32_t const parent = UITree_TestPushXy(tree, -1, UIELEM_RS_LAYER, parent_id, 0, 0, 100, 100);
    TEST_ASSERT(parent >= 0, "push parent");

    int32_t nodes[STORE_NODES];
    for( int n = 0; n < STORE_NODES; n++ )
    {
        nodes[n] = UITree_CcCreate(tree, parent, parent_id, UIELEM_RS_RECT, n);
        TEST_ASSERT(nodes[n] >= 0, "create node");
    }
    memset(g_shadow, 0, sizeof(g_shadow));
    g_rng = 0x5eed1234u;
    g_store_bad = 0;

    int compactions = 0;
    int handle_reuses = 0;
    int releases = 0;
    int copies = 0;
    int checkpoints = 0;
    uint32_t moves_before = tree->runs.moves;

    for( int step = 0; step < 40000; step++ )
    {
        int const n = store_pick(STORE_NODES);
        int const c = nodes[n];
        int const op = store_pick(100);
        uint32_t const dead_before = tree->runs.dead;
        uint16_t const freed = (uint16_t)tree->runs.free_head;
        uint16_t const had = UITree_CompHooks(tree, c);

        if( op < 55 )
        {
            /* Bind or rebind one kind. */
            int const k = store_pick(UITREE_HOOK_KIND_COUNT);
            char const* strv[UITREE_HOOK_STR_ARG_MAX];
            struct ShadowHook* h = &g_shadow[n].kinds[k];
            shadow_random_hook(h, strv);
            UITree_HookWriteAt(tree, c, (enum UITreeHookKind)k, h->script_id, h->argv, h->argc, h->str_mask,
                h->str_argc ? strv : NULL, h->str_argc);
            if( had == 0 && freed != 0 )
            {
                TEST_ASSERT(UITree_CompHooks(tree, c) == freed, "a node's first hook takes the freed handle");
                handle_reuses++;
            }
        }
        else if( op < 80 )
        {
            /* Unbind one kind (often one the node has). */
            uint64_t const mask = shadow_mask(&g_shadow[n]);
            int k = store_pick(UITREE_HOOK_KIND_COUNT);
            for( int tries = 0; mask && tries < 8 && !(mask & UITREE_HOOK_BIT(k)); tries++ )
                k = store_pick(UITREE_HOOK_KIND_COUNT);
            UITree_HookWriteAt(tree, c, (enum UITreeHookKind)k, 0, NULL, 0, 0, NULL, 0);
            memset(&g_shadow[n].kinds[k], 0, sizeof(g_shadow[n].kinds[k]));
            if( had != 0 && shadow_mask(&g_shadow[n]) == 0 )
                TEST_ASSERT(UITree_CompHooks(tree, c) == 0 && tree->runs.free_head == had,
                    "unbinding the last kind releases the handle");
        }
        else if( op < 88 )
        {
            /* Clear a random set of kinds at once. */
            uint64_t const kinds = ((uint64_t)store_rand() << 24 | store_rand()) & (UITREE_HOOK_BIT(UITREE_HOOK_KIND_COUNT) - 1);
            UITree_HooksClearKinds(tree, c, kinds);
            for( int k = 0; k < UITREE_HOOK_KIND_COUNT; k++ )
                if( kinds & UITREE_HOOK_BIT(k) )
                    memset(&g_shadow[n].kinds[k], 0, sizeof(g_shadow[n].kinds[k]));
        }
        else if( op < 93 )
        {
            /* The node goes: every hook released. */
            UITree_HooksRelease(tree, c);
            memset(&g_shadow[n], 0, sizeof(g_shadow[n]));
            if( had != 0 )
            {
                TEST_ASSERT(tree->runs.free_head == had, "a released node's handle heads the free list");
                releases++;
            }
        }
        else if( op < 98 )
        {
            /* Copy another node's hooks onto this one (cc_copy's shape). */
            int const m = store_pick(STORE_NODES);
            if( m != n )
            {
                UITree_HooksRelease(tree, c);
                UITree_HooksCopy(tree, c, nodes[m]);
                g_shadow[n] = g_shadow[m];
                if( shadow_mask(&g_shadow[m]) )
                    TEST_ASSERT(UITree_CompHooks(tree, c) != UITree_CompHooks(tree, nodes[m]),
                        "a copy has its own run");
                copies++;
            }
        }
        else
        {
            /* A checkpoint mid-churn reads back the same hooks, and stays put
             * while the live tree moves on. */
            struct UITree* cp = UITree_CheckpointTake(tree);
            TEST_ASSERT(cp != NULL, "checkpoint");
            int equal = 1;
            for( int i = 0; i < STORE_NODES; i++ )
            {
                char const* kind_name = NULL;
                equal = equal && UITree_HooksEqualAcross(tree, nodes[i], cp, nodes[i], &kind_name);
            }
            TEST_ASSERT(equal, "the checkpoint carries the same hooks");
            store_check_all(cp, nodes, "checkpoint");
            int const k = store_pick(UITREE_HOOK_KIND_COUNT);
            char const* unused = NULL;
            int const before = UITree_HooksEqualAcross(tree, c, cp, c, &unused);
            /* Past the random ids, and new each time: never the binding already there. */
            int const fresh = 40000 + checkpoints;
            UITree_HookWriteAt(tree, c, (enum UITreeHookKind)k, fresh, NULL, 0, 0, NULL, 0);
            store_check_node(cp, c, &g_shadow[n], "checkpoint untouched");
            memset(&g_shadow[n].kinds[k], 0, sizeof(g_shadow[n].kinds[k]));
            g_shadow[n].kinds[k].script_id = fresh;
            {
                char const* kind_name = NULL;
                TEST_ASSERT(before && !UITree_HooksEqualAcross(tree, c, cp, c, &kind_name), "a live write differs");
                TEST_ASSERT(kind_name && strcmp(kind_name, UITree_HookKindName((enum UITreeHookKind)k)) == 0,
                    "the difference names the kind");
            }
            UITree_CheckpointFree(cp);
            checkpoints++;
        }

        if( tree->runs.dead < dead_before && dead_before > 0 )
            compactions++;
        if( (step & 63) == 0 )
            store_check_all(tree, nodes, "churn");
        TEST_ASSERT(tree->runs.dead <= tree->runs.used, "dead bytes within used");
        if( g_store_bad )
            break;
    }
    store_check_all(tree, nodes, "end");
    TEST_ASSERT(g_store_bad == 0, "every hook reads back as the shadow says");
    TEST_ASSERT(compactions > 0, "the arena compacted under churn");
    TEST_ASSERT(handle_reuses > 0, "a freed handle was handed out again");
    TEST_ASSERT(releases > 0 && copies > 0 && checkpoints > 0, "every operation ran");
    TEST_ASSERT(tree->runs.moves != moves_before, "writes move the arena");
    printf("  compactions=%d reuses=%d releases=%d copies=%d checkpoints=%d handles=%u used=%u dead=%u\n",
        compactions, handle_reuses, releases, copies, checkpoints, tree->runs.handles, tree->runs.used,
        tree->runs.dead);

    /* Never more handles than nodes that ever held a run at once (handle 0 is
     * none, so `handles` counts one past the last). */
    TEST_ASSERT(tree->runs.handles <= STORE_NODES + 1, "handles are reused, not leaked");

    /* Everything released: no handle in use. */
    for( int n = 0; n < STORE_NODES; n++ )
        UITree_HooksRelease(tree, nodes[n]);
    {
        uint32_t live = 0;
        for( uint32_t h = 1; h < tree->runs.handles; h++ )
            live += tree->runs.len[h] != 0;
        TEST_ASSERT(live == 0, "every run released with its node");
    }
    UITree_Free(tree);
}
