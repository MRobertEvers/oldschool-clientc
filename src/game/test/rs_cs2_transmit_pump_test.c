/*
 * RS_CS2_PumpTransmits' early-return guard, as a test.
 *
 * Why this file exists. The pump is the only thing that turns a server-side
 * change into a re-run of the clientscript hooks that repaint a panel, and its
 * guard was, for a long time, a hand-written condition list that had drifted
 * from the clear-down at the bottom of the same function:
 *
 *     if( !host->widgets_loaded_dirty && !host->var_transmit_dirty &&
 *         !host->inv_transmit_dirty && !host->misc_transmit_dirty &&
 *         !host->friend_transmit_dirty )
 *         return;
 *
 * `stat_transmit_dirty` is missing from that list and is cleared at the bottom.
 * The stat branch landed after the guard was written; `misc` and `friend` were
 * each appended later, and each appended only itself.
 *
 * The consequence is specific and was expensive to find. A tick carrying only
 * UPDATE_STAT — no varp, no container, no run-energy change, which is exactly
 * what an xp gain is — took the early return. The dispatch never ran, and
 * because the clear-down is *past* the return the flag was never cleared: it
 * sat set until some unrelated change happened to open the guard, at which
 * point one dispatch fired for however many stat changes had accumulated.
 * Measured on the real client before the fix: 447 consecutive ticks held on a
 * single `::setlevel`, and two stat changes delivered as one dispatch.
 *
 * Downstream, interface 122 (the XP-drop panel) drew nothing at all. That was
 * attributed for two lanes to a "non-terminating varc queue-shift loop in
 * clientscript 1004" — a CS2 VM bug that does not exist. Script 1004's loop is
 * 7-bounded by construction and is on the *timer* path, which a stat transmit
 * never enters. The defect was four missing characters in the line above.
 *
 * So what is checked here is the property the guard actually has to have, and
 * it is checked one flag at a time, because that is the only shape in which the
 * bug is visible: with any second flag also set, the guard opens and everything
 * downstream looks correct.
 *
 *   1. Each dirty flag, set ALONE, opens the guard.
 *   2. Each dirty flag, set ALONE, is cleared by the pump — the starvation half.
 *      A flag that survives its own pump is one that will accumulate.
 *   3. stat_transmit_dirty specifically reaches exactly its queued dispatch
 *      task — not the wildcard var dispatch that used to fan a stat-only XP
 *      update out through every visible var listener — driven
 *      through RS_CS2Host_NotifyStatChanged rather than by poking the field, so
 *      that the notify -> flag -> guard -> task chain is covered end to end.
 *      This is the XP-drop channel.
 *   4. The flag count is pinned, so that adding another dirty flag to the
 *      pump's table fails here until a case for it is added above. It has
 *      earned its keep once already: `chat_transmit_dirty` reached the pump's
 *      drain and its dispatch without reaching the GUARD, so a chat message
 *      arriving on an otherwise-quiet tick left the chatbox unredrawn until
 *      some unrelated transmit happened to open the early return.
 *
 * No cache files and no server: the pump path reads neither. The inventory
 * regression below uses only capacities inserted into the in-memory provider.
 */

#include "cs2vm2/cs2vm2.h"
#include "mem/torirs_mem.h"
#include "cs2vm2/cs2vm2_script.h"
#include "cs2vm2/cs2_opcode.h"
#include "3rd/rscache/src/datatypes/clientscript.h"
#include "engine/cache_provider.h"
#include "engine/uitree_anim.h"
#include "engine/torirs_component_from_rscache.h"
#include "engine/uitree_from_component.h"
#include "ui/uitree_build.h"
#include "render/torirs_frame.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_layout.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_animation.h"
#include "engine/dat2/dat2_buildcache.h"
#include "cfgstore/test/cfgstore_test_store.h"
#include "game/test/cs2_run_raised.h"
#include "game/rs_cs2_dispatch.h"
#include "cfgstore/test/cfgstore_test_store.h"
#include "game/rs_cs2_host.h"
#include "game/cs2_call.h"
#include "game/cs2_transmit.h"
#include "game/test/cs2_outbox_take.h"
#include "inv/inv_manager.h"
#include "task/task_runner.h"
#include "ui/uitree.h"
#include "varp/varp_manager.h"

#include <assert.h>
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

/* ==========================================================================
 * Harness
 * ========================================================================== */

struct Fixture
{
    struct UITree* tree;
    struct Dat2BuildCache* bc;
    struct InvManager invs;
    struct RS_CS2Host host;
    struct TaskRunner runner;
};

static void
fixture_init(struct Fixture* fx)
{
    struct CacheProvider* provider;

    memset(fx, 0, sizeof(*fx));
    fx->tree = UITree_New(256);
    fx->bc = dat2_buildcache_new();
    provider = dat2_buildcache_as_provider(fx->bc);
    struct RSCache profile;
    if( !RSCache_ProfileByName("osrs239", &profile) ) abort();
    CacheProvider_SetProfile(provider, &profile);
    InvManager_Init(&fx->invs);
    RS_CS2Host_Init(&fx->host, fx->tree, provider, &fx->invs, NULL, NULL, NULL);
    RS_CS2Host_MakeTables(&fx->host);

    /* A raised script takes its place among the main queue's tasks; there are
     * none here, and leaving io/px NULL keeps this test off the platform. */
    fx->runner.queue = ToriRS_TaskQueue_New();
    fx->host.main_queue = &fx->runner;
}

static void
fixture_free(struct Fixture* fx)
{
    ToriRS_TaskQueue_Free(fx->runner.queue);
    RS_CS2Host_Free(&fx->host);
    InvManager_Free(&fx->invs);
    UITree_Free(fx->tree);
    dat2_buildcache_free(fx->bc);
}

/* Drop everything the pump raised, so the next case's count is its own. */
static void
fixture_drop_raised(struct Fixture* fx)
{
    RS_CS2Records_Free(&fx->host.raised);
    RS_CS2Records_Free(&fx->host.outbox);
    RS_CS2Records_Free(&fx->host.resizes);
    RS_CS2Records_Free(&fx->host.picked_ops);
}

static int
raised_named_count(
    struct Fixture const* fx,
    char const* name)
{
    int n = 0;

    for( int i = 0; i < RS_CS2_RaisedCount(&fx->host); i++ )
        n += strcmp(RS_CS2_RaisedName(&fx->host, i), name) == 0;
    return n;
}

/* Clear every dirty flag by hand, so a case starts from a genuinely quiet
 * host rather than from whatever the previous case left behind. Deliberately
 * NOT done by calling the pump: the pump's clear-down is one of the things
 * under test, and using it to set up would let a broken clear-down hide. */
static void
host_quiesce(struct RS_CS2Host* host)
{
    host->widgets_loaded_dirty = 0;
    host->var_transmit_dirty = 0;
    host->var_changed_count = 0;
    host->var_changed_all = 0;
    host->inv_transmit_dirty = 0;
    host->inv_changed_count = 0;
    host->inv_changed_all = 0;
    host->stat_transmit_dirty = 0;
    host->stat_changed_count = 0;
    host->stat_changed_all = 0;
    host->misc_transmit_dirty = 0;
    host->friend_transmit_dirty = 0;
    host->chat_transmit_dirty = 0;
    host->clan_transmit_dirty = 0;
    host->stock_transmit_dirty = 0;
    host->active_offers_transmit_dirty = 0;
    host->clan_settings_transmit_dirty = 0;
    host->clan_channel_transmit_dirty = 0;
}

/* ==========================================================================
 * Part 1 — a quiet tick is free
 * ========================================================================== */

static void
test_quiet_tick(void)
{
    struct Fixture fx;

    printf("pump: a tick with nothing dirty queues nothing\n");

    fixture_init(&fx);
    host_quiesce(&fx.host);

    CHECK(RS_CS2_TransmitsPending(&fx.host) == 0, "a quiet host reports no pending transmits");
    RS_CS2_PumpTransmits(&fx.host);
    CHECK(RS_CS2_RaisedCount(&fx.host) == 0, "and the pump queues no tasks, got %d", RS_CS2_RaisedCount(&fx.host));

    fixture_free(&fx);
}

/* ==========================================================================
 * Inventory/equipment onLoad must see their type capacities before the first
 * UPDATE_INV_FULL.
 *
 * Interface group 387's equipment slots are not static inventory widgets.
 * Component 15's onLoad script 3281 starts with `inv_size(inv_94)` and loops
 * over that result; each iteration creates the three children for one slot and
 * registers script 545 as its onInvTransmit listener. If a fresh host reports
 * zero here, 3281 returns without registering anything, so the later
 * container-94 packet has no listener it can wake. The visible result is the
 * cache's untouched `*` operations and no slot graphics.
 * ========================================================================== */

/* The CS2 config store, built from the cache, on the fixture's provider; NULL
 * (and the test skips) when there is no cache (cfgstore_test_store.h). */
static bool
fixture_store(struct Fixture* fx)
{
    struct CfgStore* store = CfgStoreTest_BuildFromCache();
    if( !store )
    {
        printf("  skip: no cache for the config store (CFGSTORE_CACHE)\n");
        return false;
    }
    dat2_buildcache_as_provider(fx->bc)->cfgstore = store;
    return true;
}

static void
test_standard_sizes_exist_before_first_packet(void)
{
    struct Fixture fx;
    struct CS2VM2 vm;
    struct CS2VM2_Thread* thread;
    struct CS2VM_HostRequest request = { 0 };
    int size = -1;

    printf("pump: sidebar onLoads see type capacities before the first packet\n");

    fixture_init(&fx);
    if( !fixture_store(&fx) )
    {
        fixture_free(&fx);
        return;
    }
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &fx.host, RS_CS2Host_Exec);
    thread = CS2VM2_ThreadMain(&vm);

    CHECK(
        fx.invs.source_count == 0 && fx.invs.container_count == 0,
        "the host starts with zero live inventory sources and containers");

    request.kind = CS2VM_HOST_REQUEST_INV_SIZE;
    request.u.INV_SIZE.inv_id = INV_MANAGER_CONTAINER_BACKPACK;
    CHECK(
        RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK,
        "INV_SIZE(93) answers at once from the config store, no wait");
    CHECK(CS2VM2_PopInt(thread, &size) == CS2VM_EXECNO_OK, "INV_SIZE(93) pushes a result");
    CHECK(size == 28, "INV_SIZE(93) is the 28-slot type capacity, got %d", size);

    request.u.INV_SIZE.inv_id = INV_MANAGER_CONTAINER_WORN;
    CHECK(
        RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK,
        "INV_SIZE(94) answers at once from the config store, no wait");
    CHECK(CS2VM2_PopInt(thread, &size) == CS2VM_EXECNO_OK, "INV_SIZE(94) pushes a result");
    CHECK(size == 14, "INV_SIZE(94) is the 14-slot type capacity, got %d", size);
    CHECK(
        fx.invs.source_count == 0 && fx.invs.container_count == 0,
        "InvType lookups leave the live inventory manager completely unseeded");

    CS2VM2_Free(&vm);
    fixture_free(&fx);
}

/* ==========================================================================
 * A server-allocated inv (no InvType in the cache) answers INV_SIZE from the
 * capacity UPDATE_INV_FULL gave its container.
 *
 * Server-only shops (ardougne_silver_stall_shop, a bare line of
 * `pack/torirs/inv.pack`, size=3) have no cache record, so the type answers
 * 0. The test stands one in at id 2023. `shop_main_init` (1074) builds
 * `inv_size($shop)` grid cells once, so a 0 here was the Ardougne silver
 * stall opening empty with its stock resident. A cache inv still answers
 * from its type, never from the container.
 * ========================================================================== */

static void
test_server_allocated_inv_size_reads_the_container(void)
{
    enum { SERVER_INV = 2023, CACHE_INV = 93 };
    struct Fixture fx;
    struct CS2VM2 vm;
    struct CS2VM2_Thread* thread;
    struct CS2VM_HostRequest request = { 0 };
    int size = -1;

    printf("pump: a server-allocated inv's INV_SIZE is its transmitted capacity\n");

    fixture_init(&fx);
    if( !fixture_store(&fx) )
    {
        fixture_free(&fx);
        return;
    }
    CS2VM2_Init(&vm);
    CS2VM2_BindHost(&vm, &fx.host, RS_CS2Host_Exec);
    thread = CS2VM2_ThreadMain(&vm);

    request.kind = CS2VM_HOST_REQUEST_INV_SIZE;
    request.u.INV_SIZE.inv_id = SERVER_INV;

    /* Before any container: the miss answers 0, it does not invent one. */
    CHECK(RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK, "INV_SIZE(2023) answers at once");
    CHECK(CS2VM2_PopInt(thread, &size) == CS2VM_EXECNO_OK, "INV_SIZE(2023) pushes a result");
    CHECK(size == 0, "no type and no container is 0, got %d", size);

    /* UPDATE_INV_FULL sized the container at 3: that is the answer now. */
    InvManager_EnsureContainer(&fx.invs, SERVER_INV, 3, NULL);
    CHECK(
        RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK,
        "INV_SIZE(2023) completes with a resident container");
    CHECK(CS2VM2_PopInt(thread, &size) == CS2VM_EXECNO_OK, "INV_SIZE(2023) pushes a result");
    CHECK(size == 3, "INV_SIZE(2023) is the container's transmitted capacity 3, got %d", size);

    /* A cache type wins over a container that disagrees with it. */
    request.u.INV_SIZE.inv_id = CACHE_INV;
    InvManager_EnsureContainer(&fx.invs, CACHE_INV, 15, NULL);
    CHECK(
        RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK,
        "INV_SIZE(93) completes from its InvType");
    CHECK(CS2VM2_PopInt(thread, &size) == CS2VM_EXECNO_OK, "INV_SIZE(93) pushes a result");
    CHECK(size == 28, "a cache inv answers its type's 28, not the container's 15, got %d", size);

    CS2VM2_Free(&vm);
    fixture_free(&fx);
}

/* ==========================================================================
 * Part 2 — every flag, ALONE, opens the guard and is consumed
 *
 * One case per dirty flag the pump's table lists. `setter` sets ONLY that flag,
 * `is_set` reads it back. The pinned count in Part 4 is what makes forgetting
 * to add a case here loud.
 * ========================================================================== */

struct FlagCase
{
    char const* name;
    void (*set)(struct RS_CS2Host* host);
    int (*get)(struct RS_CS2Host const* host);
};

static void
set_widgets(struct RS_CS2Host* h)
{
    h->widgets_loaded_dirty = 1;
}
static int
get_widgets(struct RS_CS2Host const* h)
{
    return h->widgets_loaded_dirty;
}

static void
set_var(struct RS_CS2Host* h)
{
    h->var_transmit_dirty = 1;
    h->var_changed_all = 1;
}
static int
get_var(struct RS_CS2Host const* h)
{
    return h->var_transmit_dirty;
}

static void
set_inv(struct RS_CS2Host* h)
{
    h->inv_transmit_dirty = 1;
    h->inv_changed_all = 1;
}
static int
get_inv(struct RS_CS2Host const* h)
{
    return h->inv_transmit_dirty;
}

static void
set_stat(struct RS_CS2Host* h)
{
    h->stat_transmit_dirty = 1;
    h->stat_changed_all = 1;
}
static int
get_stat(struct RS_CS2Host const* h)
{
    return h->stat_transmit_dirty;
}

static void
set_misc(struct RS_CS2Host* h)
{
    h->misc_transmit_dirty = 1;
}
static int
get_misc(struct RS_CS2Host const* h)
{
    return h->misc_transmit_dirty;
}

static void
set_friend(struct RS_CS2Host* h)
{
    h->friend_transmit_dirty = 1;
}
static int
get_friend(struct RS_CS2Host const* h)
{
    return h->friend_transmit_dirty;
}

static void
set_chat(struct RS_CS2Host* h)
{
    h->chat_transmit_dirty = 1;
}

static int
get_chat(struct RS_CS2Host const* h)
{
    return h->chat_transmit_dirty;
}

static void
set_clan(struct RS_CS2Host* h)
{
    h->clan_transmit_dirty = 1;
}

static int
get_clan(struct RS_CS2Host const* h)
{
    return h->clan_transmit_dirty;
}

static void
set_stock(struct RS_CS2Host* h)
{
    h->stock_transmit_dirty = 1;
}

static int
get_stock(struct RS_CS2Host const* h)
{
    return h->stock_transmit_dirty;
}

static void
set_active_offers(struct RS_CS2Host* h)
{
    h->active_offers_transmit_dirty = 1;
}

static int
get_active_offers(struct RS_CS2Host const* h)
{
    return h->active_offers_transmit_dirty;
}

static void
set_clan_settings(struct RS_CS2Host* h)
{
    h->clan_settings_transmit_dirty = 1;
}

static int
get_clan_settings(struct RS_CS2Host const* h)
{
    return h->clan_settings_transmit_dirty;
}

static void
set_clan_channel(struct RS_CS2Host* h)
{
    h->clan_channel_transmit_dirty = 1;
}

static int
get_clan_channel(struct RS_CS2Host const* h)
{
    return h->clan_channel_transmit_dirty;
}

static struct FlagCase const g_flag_cases[] = {
    { "widgets_loaded_dirty", set_widgets, get_widgets },
    { "chat_transmit_dirty", set_chat, get_chat },
    { "var_transmit_dirty", set_var, get_var },
    { "inv_transmit_dirty", set_inv, get_inv },
    { "stat_transmit_dirty", set_stat, get_stat },
    { "misc_transmit_dirty", set_misc, get_misc },
    { "friend_transmit_dirty", set_friend, get_friend },
    { "clan_transmit_dirty", set_clan, get_clan },
    { "stock_transmit_dirty", set_stock, get_stock },
    { "active_offers_transmit_dirty", set_active_offers, get_active_offers },
    { "clan_settings_transmit_dirty", set_clan_settings, get_clan_settings },
    { "clan_channel_transmit_dirty", set_clan_channel, get_clan_channel },
};

static void
test_each_flag_alone(void)
{
    static enum UITreeHookKind const unlisted[] = {
        UITREE_HOOK_ON_MISC_TRANSMIT,          UITREE_HOOK_ON_FRIEND_TRANSMIT,
        UITREE_HOOK_ON_CHAT_TRANSMIT,          UITREE_HOOK_ON_CLAN_TRANSMIT,
        UITREE_HOOK_ON_STOCK_TRANSMIT,         UITREE_HOOK_ON_ACTIVE_OFFERS_TRANSMIT,
        UITREE_HOOK_ON_CLAN_SETTINGS_TRANSMIT, UITREE_HOOK_ON_CLAN_CHANNEL_TRANSMIT,
    };
    struct UITreeNodeSpec spec = { .type = UIELEM_RS_LAYER, .component_id = 0x150000 };
    int32_t node;
    size_t i;

    printf("pump: each dirty flag, set ALONE, opens the guard and is consumed\n");

    for( i = 0; i < sizeof(g_flag_cases) / sizeof(g_flag_cases[0]); i++ )
    {
        struct FlagCase const* c = &g_flag_cases[i];
        struct Fixture fx;

        fixture_init(&fx);
        /* One widget that listens on every channel without a list: each of
         * those flags raises its hook, and only its hook. */
        node = UITree_Push(fx.tree, -1, &spec);
        for( size_t h = 0; h < sizeof(unlisted) / sizeof(unlisted[0]); h++ )
            UITree_HookWriteAt(fx.tree, node, unlisted[h], 900 + (int)h, NULL, 0, 0, NULL, 0);
        host_quiesce(&fx.host);

        c->set(&fx.host);

        /* The guard. This is the assertion `stat` failed for months: with any
         * other flag also set it passes regardless, which is why every case
         * here sets exactly one. */
        CHECK(
            RS_CS2_TransmitsPending(&fx.host) != 0,
            "%s alone opens the early-return guard",
            c->name);

        RS_CS2_PumpTransmits(&fx.host);

        /* The starvation half: an unconsumed flag accumulates behind the guard
         * and eventually delivers a merged, mistimed dispatch. */
        CHECK(c->get(&fx.host) == 0, "%s alone is cleared by the pump", c->name);
        CHECK(
            RS_CS2_TransmitsPending(&fx.host) == 0,
            "%s alone leaves the host quiet afterwards",
            c->name);
        CHECK(
            RS_CS2_RaisedCount(&fx.host) == (i == 0 ? 3 : 1),
            "%s alone queues only its dispatch%s, got %d",
            c->name,
            i == 0 ? "es (inv + var + stat on unhide)" : "",
            RS_CS2_RaisedCount(&fx.host));

        fixture_free(&fx);
    }
}

static void
test_widgets_loaded_queues_stat_unhide(void)
{
    struct Fixture fx;
    struct UITreeNodeSpec spec = { 0 };
    int32_t listener;

    printf("pump: reopening the XP tracker resumes a stat update received while hidden\n");
    fixture_init(&fx);
    host_quiesce(&fx.host);
    fixture_drop_raised(&fx);

    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (728 << 16) | 3;
    listener = UITree_Push(fx.tree, -1, &spec);
    CHECK(listener >= 0, "XP tracker listener component");
    UITree_CompSetHide(fx.tree, listener, 1);
    /* The registry is heap-grown now, so a test that pokes slot 0 directly has
     * to give itself the slot first. */
    fx.host.stat_transmit_hooks =
        ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*fx.host.stat_transmit_hooks));
    assert(fx.host.stat_transmit_hooks);
    fx.host.stat_transmit_hook_cap = 1;
    fx.host.stat_transmit_hook_count = 1;
    fx.host.stat_transmit_hooks[0].component_id = spec.component_id;
    fx.host.stat_transmit_hooks[0].ref = UITree_RefAt(fx.tree, listener);
    fx.host.stat_transmit_hooks[0].script_id = 5451;

    RS_CS2Host_NotifyStatChanged(&fx.host, 0);
    RS_CS2_PumpTransmits(&fx.host);
    CHECK(Cs2_TestRunRaised(&fx.host, UINT64_MAX) == 1, "the stat pass runs and finds its listener hidden");
    CHECK(
        fx.host.stat_transmit_hooks[0].pending_unhide == 1,
        "the hidden skill update remains pending");

    UITree_CompSetHide(fx.tree, listener, 0);
    fx.host.widgets_loaded_dirty = 1;
    RS_CS2_PumpTransmits(&fx.host);

    CHECK(
        raised_named_count(&fx, "CS2StatTransmitUnhidePass") == 1,
        "widgets-loaded queues the stat unhide dispatch");
    fixture_free(&fx);
}

/* ==========================================================================
 * Part 3 — the XP-drop channel, end to end through the real notify
 * ========================================================================== */

static void
test_stat_notify_reaches_a_dispatch(void)
{
    struct Fixture fx;
    int const stat_attack = 0;

    printf("pump: a stat change alone reaches a queued dispatch (the XP-drop channel)\n");

    fixture_init(&fx);
    host_quiesce(&fx.host);
    fixture_drop_raised(&fx);

    /* Driven through the notify the packet layer actually calls
     * (rs_gameproto_exec.c calls this on every valid UPDATE_STAT) rather than
     * by poking the field, so the whole notify -> flag -> guard -> task chain
     * is covered. `stat_attack` is a wire slot index, not a game id: the test
     * needs "some skill changed", and which one is irrelevant here. */
    RS_CS2Host_NotifyStatChanged(&fx.host, stat_attack);

    CHECK(fx.host.stat_transmit_dirty != 0, "NotifyStatChanged marks the host dirty");
    CHECK(
        RS_CS2_TransmitsPending(&fx.host) != 0,
        "and a stat-only tick opens the guard — no varp, no container, no run energy");

    RS_CS2_PumpTransmits(&fx.host);

    CHECK(RS_CS2_RaisedCount(&fx.host) == 1, "the pump queues one dispatch, got %d tasks", RS_CS2_RaisedCount(&fx.host));
    CHECK(
        raised_named_count(&fx, "CS2StatTransmitPass") == 1,
        "the queued task is the stat dispatch");
    CHECK(
        raised_named_count(&fx, "CS2VarTransmitPass") == 0,
        "a stat-only XP update does not fan out through every var hook");
    CHECK(fx.host.stat_transmit_dirty == 0, "and consumes the flag rather than accumulating it");

    /* A second, immediately following quiet tick must not re-dispatch: that is
     * what tells the two halves (guard key, clear-down entry) apart. */
    fixture_drop_raised(&fx);
    RS_CS2_PumpTransmits(&fx.host);
    CHECK(RS_CS2_RaisedCount(&fx.host) == 0, "the next quiet tick queues nothing, got %d", RS_CS2_RaisedCount(&fx.host));

    fixture_free(&fx);
}

/* ==========================================================================
 * Part 4 — the count is pinned
 * ========================================================================== */

static void
test_flag_count_pinned(void)
{
    size_t const cases = sizeof(g_flag_cases) / sizeof(g_flag_cases[0]);

    printf("pump: the dirty-flag table and the cases above are the same size\n");

    /*
     * If this fires, a dirty flag was added to rs_cs2_dirty_flags() in
     * rs_cs2_dispatch.c and no case was added to g_flag_cases. Add one. The
     * whole reason the table exists is that this family of flags is added to
     * one at a time, by different people, months apart — the guard, the
     * clear-down and this test all drifted independently before, and this is
     * the join that stops the next one silently.
     */
    CHECK(
        RS_CS2_TransmitDirtyFlagCount() == cases,
        "pump consumes %zu dirty flags and %zu are exercised alone above",
        RS_CS2_TransmitDirtyFlagCount(),
        cases);
}

/* ==========================================================================
 * Part 5 — ClearHooks keeps gameframe on_op when a sibling pack closes
 * ========================================================================== */

static void
test_clear_hooks_preserves_compass_on_op(void)
{
    struct Fixture fx;
    struct UITreeNodeSpec spec;
    int32_t root;
    int32_t compass_parent;
    int32_t compass;
    int32_t panel;
    int32_t leaf;

    printf("pump: ClearHooksForInterfaceGroup preserves sibling on_op\n");

    fixture_init(&fx);

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (161 << 16) | 0;
    root = UITree_Push(fx.tree, -1, &spec);
    CHECK(root >= 0, "gameframe root");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (161 << 16) | 31;
    compass_parent = UITree_Push(fx.tree, root, &spec);
    CHECK(compass_parent >= 0, "compassclick");

    CHECK(
        UITree_CcCreate(fx.tree, compass_parent, (161 << 16) | 31, 4, 0) >= 0,
        "compass active");
    compass = UITree_CcCreate(fx.tree, compass_parent, (161 << 16) | 31, 4, 1);
    CHECK(compass >= 0, "compass dot");
    CHECK(
        UITree_CompComponentId(fx.tree, compass) == ((161 << 16) | 0x8001),
        "id 0xa18001");
    UITree_HookWriteAt(fx.tree, compass, UITREE_HOOK_ON_OP, 1050, NULL, 0, 0, NULL, 0);
    UITree_SyncHookMembership(fx.tree, compass);

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_LAYER;
    spec.component_id = (12 << 16) | 0;
    panel = UITree_Push(fx.tree, root, &spec);
    CHECK(panel >= 0, "bank");

    memset(&spec, 0, sizeof(spec));
    spec.type = UIELEM_RS_RECT;
    spec.component_id = (12 << 16) | 1;
    leaf = UITree_Push(fx.tree, panel, &spec);
    CHECK(leaf >= 0, "bank leaf");
    UITree_HookWriteAt(fx.tree, leaf, UITREE_HOOK_ON_TIMER, 99, NULL, 0, 0, NULL, 0);
    UITree_HookWriteAt(fx.tree, leaf, UITREE_HOOK_ON_CLICK, 88, NULL, 0, 0, NULL, 0);
    UITree_SyncHookMembership(fx.tree, leaf);

    RS_CS2Host_ClearHooksForInterfaceGroup(&fx.host, 12);

    CHECK(
        UITree_Hook(fx.tree, compass, UITREE_HOOK_ON_OP).script_id == 1050,
        "compass on_op survives ClearHooks(bank)");
    CHECK(
        UITree_Hook(fx.tree, leaf, UITREE_HOOK_ON_CLICK).script_id == 88,
        "bank on_click kept");
    CHECK(
        !UITree_HasHook(fx.tree, leaf, UITREE_HOOK_ON_TIMER),
        "bank on_timer cleared");
    CHECK(fx.tree->timer_hooks.count == 0, "timer live set empty");

    fixture_free(&fx);
}

static void
test_dynamic_drag_target_uses_parent_address(void)
{
    struct Fixture fx;
    struct UITreeNodeSpec spec = { 0 };
    int const parent_id = 0x12340005;
    int32_t parent;
    int32_t child;

    printf("pump: dynamic event_drop uses parent component plus sub-id\n");
    fixture_init(&fx);

    spec.type = UIELEM_RS_LAYER;
    spec.component_id = parent_id;
    parent = UITree_Push(fx.tree, -1, &spec);
    CHECK(parent >= 0, "drag-target parent");
    child = UITree_CcCreate(fx.tree, parent, parent_id, 5, 7);
    CHECK(child >= 0, "drag-target dynamic child");
    if( child >= 0 )
    {
        RS_CS2_SetEventDragTarget(
            &fx.host, fx.tree, UITree_CompComponentId(fx.tree, child));
        CHECK(fx.host.event_drag_target_id == parent_id, "event_drop is parent address");
        CHECK(fx.host.event_drag_target_child_index == 7, "event_dropsubid is child index");
    }

    fixture_free(&fx);
}

/* ==========================================================================
 * A script-side varp write announces itself — but only on a real change
 *
 * Interface 116's mute icon (clientscript 9255) writes %var3796 and then
 * re-syncs only the icon (9254). The four slider bobbles are re-coloured by
 * script 7101, which runs off var3796's *transmit hook* — the drag handlers
 * (9232/9238/9244/9250) call ~script9256 by hand precisely because they are
 * the path that does not rely on it. So a POP_VARP that does not notify leaves
 * every bobble grey after a mute or unmute.
 *
 * The other half is why this cannot simply notify unconditionally: a hook whose
 * script re-asserts the var it watches would re-trigger itself every tick, which
 * is what once had rev230's gameframe rebuilding its popout strip forever. The
 * equal-write case below is that guard.
 * ========================================================================== */

static void
test_script_varp_write_notifies_on_change_only(void)
{
    struct Fixture fx;
    struct VarPManager varps;
    struct VarBitType vb;

    printf("pump: a script varp write announces a real change, and only that\n");

    fixture_init(&fx);
    VarPManager_Init(&varps);
    /* The client declares varps 0..4095 (VarPManager_Fault). */
    {
        static struct VarPType types[4096];

        VarPManager_SetVarpTypes(&varps, types, 4096);
    }
    fx.host.varps = &varps;

    /* One varbit over varp 3796's low bits, so the varbit path can be driven
     * without a cache. */
    memset(&vb, 0, sizeof(vb));
    vb.basevar = 3796;
    vb.startbit = 0;
    vb.endbit = 7;
    VarPManager_SetVarbitTypes(&varps, &vb, 1);

    host_quiesce(&fx.host);
    RS_CS2Host_ScriptWriteVarp(&fx.host, 3796, 100);
    CHECK(
        VarPManager_GetVarp(&varps, 3796) == 100,
        "the write lands, got %d",
        VarPManager_GetVarp(&varps, 3796));
    CHECK(fx.host.var_transmit_dirty == 1, "a 0 -> 100 write marks the host dirty");

    /* The loop guard: same value again, nothing announced. */
    host_quiesce(&fx.host);
    RS_CS2Host_ScriptWriteVarp(&fx.host, 3796, 100);
    CHECK(
        fx.host.var_transmit_dirty == 0,
        "re-writing the same value announces nothing (the self-retrigger guard)");

    /* Muting is the case the bobbles depend on. */
    host_quiesce(&fx.host);
    RS_CS2Host_ScriptWriteVarp(&fx.host, 3796, 0);
    CHECK(fx.host.var_transmit_dirty == 1, "muting (100 -> 0) marks the host dirty");
    CHECK(
        fx.host.var_changed_all || fx.host.var_changed_count == 1,
        "and names varp 3796 as the changed id");

    /* A varbit write has to announce its BASE varp — hooks list varps, so
     * naming the varbit id would match nothing. */
    host_quiesce(&fx.host);
    RS_CS2Host_ScriptWriteVarbit(&fx.host, 0, 42);
    CHECK(fx.host.var_transmit_dirty == 1, "a varbit write marks the host dirty");
    CHECK(
        fx.host.var_changed_all ||
            (fx.host.var_changed_count == 1 && fx.host.var_changed_ids[0] == 3796),
        "and names the base varp, not the varbit id");

    host_quiesce(&fx.host);
    RS_CS2Host_ScriptWriteVarbit(&fx.host, 0, 42);
    CHECK(fx.host.var_transmit_dirty == 0, "an equal varbit write announces nothing");

    fx.host.varps = NULL;
    VarPManager_Free(&varps);
    fixture_free(&fx);
}

static void
test_var_trigger_ids_are_not_reinterpreted_as_varbits(void)
{
    static int const triggers[1] = { 1055 };
    struct RS_CS2TransmitHook hook;
    int changed = 1105;

    printf("pump: var trigger ids remain varps when their number also names a varbit\n");

    memset(&hook, 0, sizeof(hook));
    hook.trigger_ids = triggers;
    hook.trigger_count = 1;

    CHECK(
        !RS_CS2_VarTransmitTriggersMatch(&hook, &changed, 1),
        "varp 1105 does not falsely match trigger varp 1055");
    changed = 1055;
    CHECK(
        RS_CS2_VarTransmitTriggersMatch(&hook, &changed, 1),
        "varp 1055 still matches its exact trigger");
}

/* The var-transmit hook registered by IF_SETONVARTRANSMIT for `component_id`. */
static struct RS_CS2TransmitHook const*
register_var_hook(
    struct Fixture* fx,
    struct CS2VM2_Thread* thread,
    int component_id,
    int* triggers,
    int trigger_count)
{
    static int const no_int_args[1] = { 0 };
    struct CS2VM_HostRequest request;

    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_IF_SETONVARTRANSMIT;
    request.u.IF_SETONVARTRANSMIT.component_id = component_id;
    request.u.IF_SETONVARTRANSMIT.script_id = 4137;
    request.u.IF_SETONVARTRANSMIT.trigger_ids = triggers;
    request.u.IF_SETONVARTRANSMIT.trigger_count = trigger_count;
    request.u.IF_SETONVARTRANSMIT.int_args = no_int_args;
    CHECK(RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK, "IF_SETONVARTRANSMIT answers");
    for( int i = 0; i < fx->host.var_transmit_hook_count; i++ )
        if( fx->host.var_transmit_hooks[i].component_id == component_id )
            return &fx->host.var_transmit_hooks[i];
    return NULL;
}

/* A trigger list is kept whole. The quest list's one var-transmit hook names
 * ~270 quest varps; the host kept the first 32, so starting Gertrude's Cat
 * (varp 180, the 68th) never redrew the list (2026-12-02). */
static void
test_long_trigger_list_is_kept_whole(void)
{
    enum { COUNT = 300 };
    struct Fixture fx;
    int triggers[COUNT];
    int changed;
    int lists_before;
    struct RS_CS2TransmitHook const* hook;
    struct RS_CS2TransmitHook const* twin;

    printf("pump: a var-transmit trigger list longer than 32 is kept whole\n");
    fixture_init(&fx);
    struct UITreeNodeSpec spec = { .type = UIELEM_RS_LAYER, .component_id = 0x0190000,
                                   .width = 10, .height = 10 };
    UITree_Push(fx.tree, -1, &spec);
    spec.component_id = 0x0190001;
    UITree_Push(fx.tree, -1, &spec);
    struct CS2VM2* vm = CS2VM2_Acquire(fx.host.vms);
    CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(vm);

    /* Script order, not sorted, one repeat: what a decompiled list looks like. */
    for( int i = 0; i < COUNT; i++ )
        triggers[i] = 10000 - i * 7;
    triggers[67] = 180;
    triggers[COUNT - 1] = triggers[0];

    hook = register_var_hook(&fx, thread, 0x0190000, triggers, COUNT);
    CHECK(hook != NULL, "the hook is registered");
    CHECK(hook->trigger_count == COUNT - 1, "every distinct trigger is kept (%d)", hook->trigger_count);
    changed = 180;
    CHECK(RS_CS2_VarTransmitTriggersMatch(hook, &changed, 1), "the 68th trigger (varp 180) fires it");
    changed = 10000 - (COUNT - 2) * 7;
    CHECK(RS_CS2_VarTransmitTriggersMatch(hook, &changed, 1), "the last distinct trigger fires it");
    changed = 10000 - 67 * 7;
    CHECK(!RS_CS2_VarTransmitTriggersMatch(hook, &changed, 1), "the id that 180 replaced does not");
    changed = 3;
    CHECK(!RS_CS2_VarTransmitTriggersMatch(hook, &changed, 1), "a varp outside the list does not");

    lists_before = fx.host.trigger_lists.count;
    twin = register_var_hook(&fx, thread, 0x0190001, triggers, COUNT);
    hook = register_var_hook(&fx, thread, 0x0190000, triggers, COUNT);
    CHECK(twin != NULL && hook != NULL, "both hooks are registered");
    CHECK(twin->trigger_ids == hook->trigger_ids, "the same list is kept once, shared");
    CHECK(fx.host.trigger_lists.count == lists_before, "re-registering adds no list");

    CS2VM2_Release(vm);
    fixture_free(&fx);
}

/* The reference's per-listener rule (RS_CS2_TransmitHookDue): a listener reads
 * the changes since ITS OWN last look, not "something changed". */
static void
test_listener_reads_the_changes_since_its_own_look(void)
{
    static struct RS_CS2Host host;
    int const triggers[2] = { 115, 304 }; /* sorted, as an interned list is */
    uint32_t looked;
    int i;

    printf("pump: a listener is due by the changes since its own last look\n");

    memset(&host, 0, sizeof(host));
    host.var_change_serial = 1;
    host.inv_change_serial = 1;

    for( i = 0; i < 40; i++ )
        RS_CS2Host_NotifyVarChanged(&host, 7);
    CHECK(
        RS_CS2_TransmitHookDue(triggers, 2, 0, host.var_change_serial, host.var_changed_ring),
        "a listener that has never looked is due, whatever changed");

    looked = host.var_change_serial;
    RS_CS2Host_NotifyVarChanged(&host, 7);
    CHECK(
        !RS_CS2_TransmitHookDue(triggers, 2, looked, host.var_change_serial, host.var_changed_ring),
        "a varp outside its list does not make it due");
    CHECK(
        RS_CS2_TransmitHookDue(NULL, 0, looked, host.var_change_serial, host.var_changed_ring),
        "a listener with no list is due on any change");
    RS_CS2Host_NotifyVarChanged(&host, 115);
    CHECK(
        RS_CS2_TransmitHookDue(triggers, 2, looked, host.var_change_serial, host.var_changed_ring),
        "a varp in its list, two changes back, makes it due");

    looked = host.var_change_serial;
    for( i = 0; i < RS_CS2_HOST_CHANGE_RING; i++ )
        RS_CS2Host_NotifyVarChanged(&host, 7);
    CHECK(
        !RS_CS2_TransmitHookDue(triggers, 2, looked, host.var_change_serial, host.var_changed_ring),
        "a whole ring of other varps behind, it is still told which changed");
    RS_CS2Host_NotifyVarChanged(&host, 7);
    CHECK(
        RS_CS2_TransmitHookDue(triggers, 2, looked, host.var_change_serial, host.var_changed_ring),
        "one more than the ring holds, and it is simply due");

    looked = host.var_change_serial;
    RS_CS2Host_NotifyVarChanged(&host, -1);
    CHECK(
        RS_CS2_TransmitHookDue(triggers, 2, looked, host.var_change_serial, host.var_changed_ring),
        "a change that does not say what it was makes every listener due");

    looked = host.inv_change_serial;
    RS_CS2Host_NotifyInvChanged(&host, 93);
    CHECK(
        !RS_CS2_TransmitHookDue(triggers, 2, looked, host.inv_change_serial, host.inv_changed_ring),
        "containers go by the same rule: another container is not this listener's");
}

/* A script called now, and one raised whose widget's identity changes before its turn. */
static void
test_queued_callback_identity(void)
{
    struct Fixture fx;
    fixture_init(&fx);
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x160000,
                                 .width=100, .height=100};
    int parent = UITree_Push(fx.tree, -1, &spec);
    int source = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, 0);
    int id = UITree_CompComponentId(fx.tree, source);
    uint16_t opcodes[] = {CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_SETCOLOUR, CS2_OP_RETURN};
    int operands[] = {0x123456, 0, 0};
    char* strings[] = {NULL, NULL, NULL};
    struct CS2VM2_Script script = {.script_id=99999, .op_count=3, .opcodes=opcodes,
        .int_operands=operands, .string_operands=strings, .int_stack_depth=1};
    CS2VM2_ScriptPrepare(&script); /* what a loader does */
    struct RS_CS2Call call = RS_CS2_CallMake(script.script_id, id);
    call.script = &script;
    RS_CS2_Call(&fx.host, &call);
    CHECK(UITree_CompColour(fx.tree, source) == 0x123456, "live CS2 callback writes native color");
    RS_CS2_Raise(&fx.host, &call, NULL);
    UITree_CcDelete(fx.tree, source);
    fx.tree->next_dynamic_uid = (uint16_t)(id & 0xffff);
    int replacement = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, 0);
    CHECK(UITree_CompComponentId(fx.tree, replacement) == id, "callback fixture reuses native ID");
    CHECK(Cs2_TestRunRaised(&fx.host, UINT64_MAX) == 1, "the raised callback has its turn");
    CHECK(UITree_CompColour(fx.tree, replacement) == 0, "raised CS2 callback cannot write recycled native ID");
    uint16_t global_ops[] = {CS2_OP_PUSH_CONSTANT_INT, CS2_OP_PUSH_CONSTANT_INT,
                            CS2_OP_IF_SETCOLOUR, CS2_OP_RETURN};
    int global_operands[] = {0xabcdef, id, 0, 0};
    char* global_strings[] = {NULL, NULL, NULL, NULL};
    struct CS2VM2_Script global_script = {.script_id=99997, .op_count=4,
        .opcodes=global_ops, .int_operands=global_operands,
        .string_operands=global_strings, .int_stack_depth=2};
    CS2VM2_ScriptPrepare(&global_script); /* what a loader does */
    call = RS_CS2_CallMake(global_script.script_id, -1);
    call.script = &global_script;
    RS_CS2_Call(&fx.host, &call);
    CHECK(UITree_CompColour(fx.tree, replacement) == 0xabcdef,
          "unbound native script can explicitly address current component");
    fixture_free(&fx);
}

static void
test_transmit_registry_identity(void)
{
    struct Fixture fx;
    fixture_init(&fx);
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x170000,
                                 .width=100, .height=100};
    int parent = UITree_Push(fx.tree, -1, &spec);
    int source = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, 0);
    int id = UITree_CompComponentId(fx.tree, source);
    uint16_t opcodes[] = {CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_SETCOLOUR, CS2_OP_RETURN};
    int operands[] = {0x654321, 0, 0};
    char* strings[] = {NULL, NULL, NULL};
    struct CS2VM2_Script script = {.script_id=99998, .op_count=3, .opcodes=opcodes,
        .int_operands=operands, .string_operands=strings, .int_stack_depth=1};
    struct CS2VM2_Script* cached = ToriMem_Alloc(ToriMem_Script(), sizeof(*cached));
    CS2VM2_ScriptInit(cached);
    CHECK(CS2VM2_ScriptCopy(&script, cached), "cache callback bytecode");
    CacheProvider_ClientScriptAdd(fx.host.provider, script.script_id, cached);
    struct CS2VM2* vm = CS2VM2_Acquire(fx.host.vms);
    CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(vm);
    struct CS2VM_HostRequest request;
#define REGISTER(channel) do { \
    memset(&request, 0, sizeof(request)); \
    request.kind = CS2VM_HOST_REQUEST_CC_SETON##channel##TRANSMIT; \
    request.u.CC_SETON##channel##TRANSMIT.component_id = id; \
    request.u.CC_SETON##channel##TRANSMIT.script_id = script.script_id; \
    CHECK(RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK, "register " #channel " callback"); \
} while( 0 )
    REGISTER(INV);
    REGISTER(VAR);
    REGISTER(STAT);
    UITree_HookWriteAt(fx.tree, source, UITREE_HOOK_ON_MISC_TRANSMIT,
                  script.script_id, NULL, 0, 0, NULL, 0);
    UITree_ApplyRuntimeHook(fx.tree, id, UITREE_HOOK_ON_SUB_CHANGE, script.script_id, NULL, 0, 0, NULL, 0);
    RS_CS2_CallSubChangeHooks(&fx.host);
    CHECK(UITree_CompColour(fx.tree, source) == 0x654321, "a live widget's onSubChange runs");
    RS_CS2_RaiseTreeHooks(&fx.host, UITREE_HOOK_ON_MISC_TRANSMIT, 1);
    CHECK(RS_CS2_RaisedCount(&fx.host) == 1, "the misc listener is raised");
    UITree_CcDelete(fx.tree, source);
    fx.tree->next_dynamic_uid = (uint16_t)(id & 0xffff);
    int replacement = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, 0);
    CHECK(Cs2_TestRunRaised(&fx.host, UINT64_MAX) == 1, "and has its turn");
    CHECK(UITree_CompColour(fx.tree, replacement) == 0, "it cannot reach the widget that took its id");
    RS_CS2_CallSubChangeHooks(&fx.host);
    CHECK(UITree_CompColour(fx.tree, replacement) == 0, "nor can the dead widget's onSubChange");
    static enum RS_CS2TransmitChannel const channels[] = { RS_CS2_TRANSMIT_INV, RS_CS2_TRANSMIT_VAR,
                                                           RS_CS2_TRANSMIT_STAT };
    for( int i = 0; i < 3; ++i )
    {
        RS_CS2_TransmitPass(&fx.host, channels[i], 0, NULL, 0);
        CHECK(UITree_CompColour(fx.tree, replacement) == 0, "registry callback %d cannot reach replacement", i);
    }
    REGISTER(INV);
    REGISTER(VAR);
    REGISTER(STAT);
    for( int i = 0; i < 3; ++i )
    {
        UITree_SetColourAt(fx.tree, replacement, 0);
        RS_CS2_TransmitPass(&fx.host, channels[i], 0, NULL, 0);
        CHECK(UITree_CompColour(fx.tree, replacement) == 0x654321,
              "new registration %d gets initial update after ID reuse", i);
    }
    memset(&request, 0, sizeof(request));
    request.kind = CS2VM_HOST_REQUEST_CC_COPY;
    request.u.CC_COPY.parent_id = spec.component_id;
    request.u.CC_COPY.src_sub_id = 0;
    request.u.CC_COPY.dst_sub_id = 2;
    CHECK(RS_CS2Host_Exec(thread, &request) == CS2VM_EXECNO_OK, "native CC_COPY clones listener component");
    int copy = UITree_FindChildBySubid(fx.tree, parent, spec.component_id, 2);
    CHECK(copy >= 0, "copied listener exists");
    for( int i = 0; i < 3; ++i )
    {
        UITree_SetColourAt(fx.tree, copy, 0);
        RS_CS2_TransmitPass(&fx.host, channels[i], 0, NULL, 0);
        CHECK(UITree_CompColour(fx.tree, copy) == 0x654321,
              "copied native listener %d receives its initial update", i);
    }
#undef REGISTER
    CS2VM2_Release(vm);
    fixture_free(&fx);
}

/* What a script asks of a widget that dies before it is done: a resize finds
 * the widget gone, and so does an op; a script trigger was the server's from the
 * moment it was raised, as in the reference, and still goes. */
static void
test_queued_widget_operations(void)
{
    struct Fixture fx;
    fixture_init(&fx);
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x180000};
    int parent = UITree_Push(fx.tree, -1, &spec);
    int child = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, 0);
    int id = UITree_CompComponentId(fx.tree, child);
    struct CS2VM2* vm = CS2VM2_Acquire(fx.host.vms);
    CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(vm);
    for( int stale = 0; stale <= 1; ++stale )
    {
        struct CS2VM_HostRequest req = {.kind=CS2VM_HOST_REQUEST_IF_CALLONRESIZE};
        struct CS2VM2_Str* no_args = CS2VM2_StrEmpty(thread);
        struct RS_CS2ScriptTrigger trigger;
        struct RS_CS2WidgetOp op;

        fx.host.script_running = true;
        req.u.IF_CALLONRESIZE.component_id = id;
        CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_OK, "ask for a resize");
        req.kind = CS2VM_HOST_REQUEST_CC_TRIGGEROP;
        req.u.CC_TRIGGEROP.component_id = id;
        req.u.CC_TRIGGEROP.op_index = 3;
        CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_OK, "pick an op");
        memset(&req, 0, sizeof(req));
        req.kind = CS2VM_HOST_REQUEST_IF_SCRIPT_TRIGGER;
        req.u.IF_SCRIPT_TRIGGER.component_id = spec.component_id;
        req.u.IF_SCRIPT_TRIGGER.signature = no_args;
        CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_OK, "raise a script trigger");
        CHECK(fx.host.outbox.count == 1, "the op waits for the script's end");
        if( stale )
        {
            UITree_CcDelete(fx.tree, child);
            fx.tree->next_dynamic_uid = (uint16_t)(id & 0xffff);
            child = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, 0);
        }
        fx.host.script_running = false;
        RS_CS2_ScriptEnd(&fx.host);
        CHECK(fx.host.resizes.count == 1, "the resize waits for the layout");
        CHECK(RS_CS2_RaiseResizes(&fx.host) == !stale, "it is for the widget it was asked for, stale=%d", stale);
        CHECK(Cs2Outbox_TestTake(&fx.host.outbox, RS_CS2_OUT_SCRIPT_TRIGGER, &trigger, sizeof(trigger)),
              "the trigger first, stale=%d", stale);
        CHECK(trigger.component_id == spec.component_id && trigger.child == 0, "with what it was raised with");
        CHECK(Cs2Outbox_TestTake(&fx.host.outbox, RS_CS2_OUT_WIDGET_OP, &op, sizeof(op)) == !stale,
              "the op last, unless its widget is gone, stale=%d", stale);
        if( !stale )
            CHECK(op.component_id == id && op.target == spec.component_id && op.sub == 0 && op.op_index == 3,
                  "addressed as a menu row's packet is");
        CHECK(fx.host.outbox.count == 0, "and nothing else");
    }
    CS2VM2_Release(vm);
    fixture_free(&fx);
}

/* IF_TRIGGEROP (2928): (component, comsubid, op) resolves to the component or
 * its dynamic child (deob method7204) and picks that node's op, as CC_TRIGGEROP
 * does; a miss is the script's error (the deob throws), never a silent no-op. */
static void
test_if_triggerop_resolves_child(void)
{
    struct Fixture fx;
    fixture_init(&fx);
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x1a0000};
    int parent = UITree_Push(fx.tree, -1, &spec);
    /* A graphic (type 5) at comsubid 3, as steelborder_228's close X is. */
    int child = UITree_CcCreate(fx.tree, parent, spec.component_id, 5, 3);
    int child_id = UITree_CompComponentId(fx.tree, child);
    struct CS2VM2* vm = CS2VM2_Acquire(fx.host.vms);
    CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(vm);
    struct CS2VM_HostRequest req = {.kind=CS2VM_HOST_REQUEST_IF_TRIGGEROP};
    struct RS_CS2WidgetOp op = {0};

    req.u.IF_TRIGGEROP.component_id = spec.component_id;
    req.u.IF_TRIGGEROP.sub_id = 3;
    req.u.IF_TRIGGEROP.op_index = 1;
    CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_OK, "if_triggerop on (parent, 3) is accepted");
    CHECK(Cs2Outbox_TestTake(&fx.host.outbox, RS_CS2_OUT_WIDGET_OP, &op, sizeof(op)), "a child's op is picked");
    CHECK(op.component_id == child_id && op.op_index == 1,
          "it is the CHILD's (0x%08x op %d; want 0x%08x op 1)", op.component_id, op.op_index, child_id);

    req.u.IF_TRIGGEROP.sub_id = -1;
    req.u.IF_TRIGGEROP.op_index = 2;
    CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_OK, "if_triggerop on (component, -1) is accepted");
    CHECK(Cs2Outbox_TestTake(&fx.host.outbox, RS_CS2_OUT_WIDGET_OP, &op, sizeof(op)), "a component's op is picked");
    CHECK(op.component_id == spec.component_id && op.op_index == 2, "it is the component's own");

    req.u.IF_TRIGGEROP.sub_id = 7;
    CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_ERROR, "a comsubid with no child fails the script");
    req.u.IF_TRIGGEROP.component_id = 0x1b0000;
    req.u.IF_TRIGGEROP.sub_id = -1;
    CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_ERROR, "a component that is not open fails the script");
    CHECK(fx.host.outbox.count == 0 && fx.host.picked_ops.count == 0, "a refused if_triggerop leaves nothing");

    CS2VM2_Release(vm);
    fixture_free(&fx);
}

static void
register_test_transmit(struct CS2VM2_Thread* thread, int channel, int id, int script_id)
{
    struct CS2VM_HostRequest req = {0};
#define REGISTER_CASE(n, opcode_name) case n: \
    req.kind = CS2VM_HOST_REQUEST_##opcode_name; \
    req.u.opcode_name.component_id = id; req.u.opcode_name.script_id = script_id; break
    switch( channel )
    {
        REGISTER_CASE(0, CC_SETONINVTRANSMIT);
        REGISTER_CASE(1, CC_SETONVARTRANSMIT);
        REGISTER_CASE(2, CC_SETONSTATTRANSMIT);
    }
#undef REGISTER_CASE
    CHECK(RS_CS2Host_Exec(thread, &req) == CS2VM_EXECNO_OK, "register listener channel=%d", channel);
}

/* A listener's script that registers another one while the pass is on it: the
 * named-callback op reaches this, and it does what cc_setonvartransmit does. */
struct RegisterDuringPass
{
    struct RS_CS2Host* host;
    int channel;
    int component_id;
};

static void
register_during_pass(
    void* user,
    struct CS2VM2_Thread* running,
    char const* name)
{
    struct RegisterDuringPass const* r = user;
    struct CS2VM2* vm = CS2VM2_Acquire(r->host->vms);

    (void)running;
    (void)name;
    CS2VM2_BindHost(vm, r->host, RS_CS2Host_Exec);
    register_test_transmit(CS2VM2_ThreadMain(vm), r->channel, r->component_id, 99993);
    CS2VM2_Release(vm);
}

/* An onSubChange script that deletes the widget the next one was noted on, and
 * whose id a new widget takes. */
struct DeleteDuringPass
{
    struct UITree* tree;
    int parent;
    int doomed;
    int replacement;
};

static void
delete_during_pass(
    void* user,
    struct CS2VM2_Thread* running,
    char const* name)
{
    struct DeleteDuringPass* d = user;
    int const id = UITree_CompComponentId(d->tree, d->doomed);

    (void)running;
    (void)name;
    UITree_CcDelete(d->tree, d->doomed);
    d->tree->next_dynamic_uid = (uint16_t)(id & 0xffff);
    d->replacement = UITree_CcCreate(d->tree, d->parent, UITree_CompComponentId(d->tree, d->parent), 3, 1);
    CHECK(UITree_CompComponentId(d->tree, d->replacement) == id, "the id is taken by a new widget");
}

static void
cache_script(
    struct Fixture* fx,
    int script_id,
    uint16_t* ops,
    int* operands,
    char** strings,
    int op_count)
{
    struct CS2VM2_Script script = {.script_id=script_id, .op_count=op_count, .opcodes=ops,
        .int_operands=operands, .string_operands=strings, .int_stack_depth=1, .str_stack_depth=1};
    struct CS2VM2_Script* cached = ToriMem_Alloc(ToriMem_Script(), sizeof(*cached));

    assert(cached);
    CS2VM2_ScriptInit(cached);
    CHECK(CS2VM2_ScriptCopy(&script, cached), "script %d is cached", script_id);
    CacheProvider_ClientScriptAdd(fx->host.provider, script_id, cached);
}

/* One line an outbox: "resume 5" "op 3" "close". */
static void
outbox_text(
    struct RS_CS2Records const* outbox,
    char* out,
    size_t cap)
{
    size_t at = 0;

    out[0] = '\0';
    for( int i = 0; i < outbox->count; i++ )
    {
        struct RS_CS2Out const* record = (struct RS_CS2Out const*)RS_CS2Records_At(outbox, i);
        void const* payload = RS_CS2_OutPayload(record, (enum RS_CS2OutKind)record->kind);

        if( record->kind == RS_CS2_OUT_RESUME_PAUSEBUTTON )
            at += (size_t)snprintf(out + at, cap - at, "resume %d, ", *(int const*)payload);
        else if( record->kind == RS_CS2_OUT_WIDGET_OP )
            at += (size_t)snprintf(
                out + at, cap - at, "op %d, ", ((struct RS_CS2WidgetOp const*)payload)->op_index);
        else
            at += (size_t)snprintf(
                out + at, cap - at, "%s, ", RS_CS2_OutKindName((enum RS_CS2OutKind)record->kind));
    }
}

/* deob Statics.method4464's finally and method3476: the packets a script sends
 * itself, then its picked ops -- each op's own script before that op's packet,
 * and a nested script's end takes the ops still waiting -- then one close, which
 * a script that starts in between forgets. */
static void
test_script_end_order(void)
{
    uint16_t main_ops[] = {CS2_OP_IF_CLOSE, CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_TRIGGEROP,
        CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_TRIGGEROP, CS2_OP_PUSH_CONSTANT_INT,
        CS2_OP_IF_RESUME_PAUSEBUTTON, CS2_OP_IF_CLOSE, CS2_OP_RETURN};
    int main_args[] = {0, 3, 0, 4, 0, 1, 0, 0, 0};
    char* main_strings[9] = {NULL};
    uint16_t op_ops[] = {CS2_OP_PUSH_CONSTANT_INT, CS2_OP_IF_RESUME_PAUSEBUTTON, CS2_OP_RETURN};
    int op_args[] = {2, 0, 0};
    char* op_strings[3] = {NULL};
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x1d0000};
    struct RS_CS2Call call;
    struct Fixture fx;
    char got[256];
    int child;
    int id;

    printf("script end: the script's own packets, its picked ops, one close\n");
    fixture_init(&fx);
    cache_script(&fx, 99981, main_ops, main_args, main_strings, 9);
    cache_script(&fx, 99982, op_ops, op_args, op_strings, 3);
    child = UITree_CcCreate(fx.tree, UITree_Push(fx.tree, -1, &spec), spec.component_id, 3, 0);
    id = UITree_CompComponentId(fx.tree, child);

    call = RS_CS2_CallMake(99981, id);
    RS_CS2_Call(&fx.host, &call);
    outbox_text(&fx.host.outbox, got, sizeof(got));
    CHECK(strcmp(got, "resume 1, op 3, op 4, close_modal, ") == 0, "without an on-op script: %s", got);
    RS_CS2Records_Clear(&fx.host.outbox);

    UITree_ApplyRuntimeHook(fx.tree, id, UITREE_HOOK_ON_OP, 99982, NULL, 0, 0, NULL, 0);
    fx.host.event_op_index = 9;
    RS_CS2_Call(&fx.host, &call);
    outbox_text(&fx.host.outbox, got, sizeof(got));
    CHECK(strcmp(got, "resume 1, resume 2, resume 2, op 4, op 3, ") == 0, "with one: %s", got);
    CHECK(fx.host.event_op_index == 9, "the host's own event is as it was");
    CHECK(fx.host.raised.count == 0, "nothing was put off to another turn");
    fixture_free(&fx);
}

static void
test_sub_change_hook_deletes_the_next_ones_widget(void)
{
    uint16_t call_ops[] = {CS2_OP_PUSH_CONSTANT_STRING, CS2_OP_RUNELITE_CALLBACK, CS2_OP_RETURN};
    int call_args[] = {0, 0, 0};
    char call_name[] = "delete";
    char* call_strings[] = {call_name, NULL, NULL};
    uint16_t paint_ops[] = {CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_SETCOLOUR, CS2_OP_RETURN};
    int paint_args[] = {0x56789a, 0, 0};
    char* paint_strings[] = {NULL, NULL, NULL};
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x1c0000};
    struct DeleteDuringPass during = {0};
    struct Fixture fx;
    int first;

    printf("sub-change: a hook's script deletes the widget the next hook was on\n");
    fixture_init(&fx);
    cache_script(&fx, 99991, call_ops, call_args, call_strings, 3);
    cache_script(&fx, 99993, paint_ops, paint_args, paint_strings, 3);
    during.tree = fx.tree;
    during.parent = UITree_Push(fx.tree, -1, &spec);
    first = UITree_CcCreate(fx.tree, during.parent, spec.component_id, 3, 0);
    during.doomed = UITree_CcCreate(fx.tree, during.parent, spec.component_id, 3, 1);
    UITree_ApplyRuntimeHook(fx.tree, UITree_CompComponentId(fx.tree, first), UITREE_HOOK_ON_SUB_CHANGE,
        99991, NULL, 0, 0, NULL, 0);
    UITree_ApplyRuntimeHook(fx.tree, UITree_CompComponentId(fx.tree, during.doomed),
        UITREE_HOOK_ON_SUB_CHANGE, 99993, NULL, 0, 0, NULL, 0);
    fx.host.script_callback = delete_during_pass;
    fx.host.script_callback_user = &during;
    RS_CS2_CallSubChangeHooks(&fx.host);
    CHECK(during.replacement > 0 && UITree_CompColour(fx.tree, during.replacement) == 0,
          "the dead widget's onSubChange did not reach the one that took its id");
    fixture_free(&fx);
}

static void
test_registry_compaction_during_callback(void)
{
    for( int channel = 0; channel < 3; ++channel )
    {
        struct Fixture fx;
        fixture_init(&fx);
        struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x1a0000};
        int parent = UITree_Push(fx.tree, -1, &spec);
        int nodes[4];
        for( int i = 0; i < 4; ++i )
            nodes[i] = UITree_CcCreate(fx.tree, parent, spec.component_id, 3, i);
        uint16_t register_ops[] = {CS2_OP_PUSH_CONSTANT_STRING, CS2_OP_RUNELITE_CALLBACK, CS2_OP_RETURN};
        int register_args[] = {0, 0, 0};
        char register_name[] = "register";
        char* register_strings[] = {register_name, NULL, NULL};
        struct CS2VM2_Script register_script = {.script_id=99991, .op_count=3,
            .opcodes=register_ops, .int_operands=register_args, .string_operands=register_strings,
            .str_stack_depth=1};
        uint16_t paint_ops[] = {CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_SETCOLOUR, CS2_OP_RETURN};
        int paint_args[] = {0x56789a, 0, 0};
        char* paint_strings[] = {NULL, NULL, NULL};
        struct CS2VM2_Script paint_script = {.script_id=99993, .op_count=3,
            .opcodes=paint_ops, .int_operands=paint_args, .string_operands=paint_strings,
            .int_stack_depth=1};
        struct CS2VM2_Script* sources[] = {&register_script, &paint_script};
        for( int i = 0; i < 2; ++i )
        {
            struct CS2VM2_Script* cached = ToriMem_Alloc(ToriMem_Script(), sizeof(*cached));
            CS2VM2_ScriptInit(cached);
            CHECK(CS2VM2_ScriptCopy(sources[i], cached), "copy callback fixture");
            CacheProvider_ClientScriptAdd(fx.host.provider, cached->script_id, cached);
        }
        struct CS2VM2* vm = CS2VM2_Acquire(fx.host.vms);
        CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
        struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(vm);
        for( int i = 0; i < 3; ++i )
            register_test_transmit(thread, channel, UITree_CompComponentId(fx.tree, nodes[i]),
                                   i == 1 ? 99991 : 99993);
        UITree_CcDelete(fx.tree, nodes[0]);
        /* Adding D compacts the dead first entry: A and B move while the pass
         * is inside A's script. */
        struct RegisterDuringPass during = { &fx.host, channel, UITree_CompComponentId(fx.tree, nodes[3]) };
        fx.host.script_callback = register_during_pass;
        fx.host.script_callback_user = &during;
        RS_CS2_TransmitPass(&fx.host, (enum RS_CS2TransmitChannel)channel, 0, NULL, 0);
        fx.host.script_callback = NULL;
        CHECK(UITree_CompColour(fx.tree, nodes[2]) == 0x56789a,
              "compaction cannot skip original listener channel=%d", channel);
        CHECK(UITree_CompColour(fx.tree, nodes[3]) == 0,
              "new listener waits for next dispatch channel=%d", channel);
        RS_CS2_TransmitPass(&fx.host, (enum RS_CS2TransmitChannel)channel, 0, NULL, 0);
        CHECK(UITree_CompColour(fx.tree, nodes[3]) == 0x56789a,
              "new listener gets its initial update channel=%d", channel);
        CS2VM2_Release(vm);
        fixture_free(&fx);
    }
}

static void
test_hidden_focus_does_not_receive_keys(void)
{
    struct Fixture fx;
    fixture_init(&fx);
    struct UITreeNodeSpec spec = {.type=UIELEM_RS_LAYER, .component_id=0x1b0000};
    int parent = UITree_Push(fx.tree, -1, &spec);
    int field = UITree_CcCreate(fx.tree, parent, spec.component_id, 12, 0);
    int id = UITree_CompComponentId(fx.tree, field);
    UITree_SetTextAt(fx.tree, field, "a");
    UITree_InputSetFocusId(fx.tree, id);
    CHECK(RS_CS2_InputKey(&fx.host, NULL, -1, 'b'), "visible focused field receives typing");
    for( int mode = 0; mode < 2; ++mode )
    {
        UITree_SetTextAt(fx.tree, field, "ab");
        UITree_CompRsTextMut(fx.tree, field)->caret = 2;
        if( mode == 0 ) UITree_SetHideAt(fx.tree, parent, 1);
        if( mode == 1 ) UITree_SetMountHiddenAt(fx.tree, parent, 1);
        CHECK(!RS_CS2_InputKey(&fx.host, NULL, -1, 'x'), "unavailable focus rejects typing mode=%d", mode);
        CHECK(strcmp(UITree_CompRsText(fx.tree, field)->text, "ab") == 0,
              "unavailable focus preserves text mode=%d", mode);
        UITree_SetHideAt(fx.tree, parent, 0);
        UITree_SetMountHiddenAt(fx.tree, parent, 0);
    }
    CHECK(UITree_InputFocusId(fx.tree) == id, "visibility does not transfer logical focus");
    CHECK(RS_CS2_InputKey(&fx.host, NULL, -1, 'c'), "same field receives keys when available again");
    CHECK(strcmp(UITree_CompRsText(fx.tree, field)->text, "abc") == 0, "only available typing changed text");
    fixture_free(&fx);
}

/* A script gives a field the keys (cc_input_setfocus), as the settings' "Input"
 * does for the interface scaling. The op did nothing until 2026-12-31: the
 * number was typed into the search box, which listens to every key. */
static void
test_a_script_gives_a_field_the_keys(void)
{
    struct Fixture fx;
    struct UITreeNodeSpec spec = { .type = UIELEM_RS_LAYER, .component_id = 0x1b0000 };
    uint16_t paint_ops[] = { CS2_OP_PUSH_CONSTANT_INT, CS2_OP_CC_SETCOLOUR, CS2_OP_RETURN };
    int paint_args[] = { 0x445566, 0, 0 };
    char* paint_strings[] = { NULL, NULL, NULL };
    struct CS2VM_HostRequest ask = { .kind = CS2VM_HOST_REQUEST_CC_INPUT_SETFOCUS };
    struct CS2VM2* vm;
    struct CS2VM2_Thread* thread;
    int parent;
    int name;
    int number;

    printf("cc_input_setfocus\n");
    fixture_init(&fx);
    cache_script(&fx, 99993, paint_ops, paint_args, paint_strings, 3);
    parent = UITree_Push(fx.tree, -1, &spec);
    name = UITree_CcCreate(fx.tree, parent, spec.component_id, 12, 0);
    number = UITree_CcCreate(fx.tree, parent, spec.component_id, 12, 1);
    UITree_ApplyRuntimeHook(
        fx.tree,
        UITree_CompComponentId(fx.tree, name),
        UITREE_HOOK_ON_INPUT_FOCUS_CHANGED,
        99993,
        NULL,
        0,
        0,
        NULL,
        0);
    vm = CS2VM2_Acquire(fx.host.vms);
    CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
    thread = CS2VM2_ThreadMain(vm);

    UITree_InputSetFocusId(fx.tree, UITree_CompComponentId(fx.tree, name));
    ask.u.CC_INPUT_SETFOCUS.component_id = UITree_CompComponentId(fx.tree, number);
    ask.u.CC_INPUT_SETFOCUS.value = 1;
    CHECK(RS_CS2Host_Exec(thread, &ask) == CS2VM_EXECNO_OK, "the op runs");
    CHECK(
        UITree_InputFocusId(fx.tree) == UITree_CompComponentId(fx.tree, number),
        "the field has the keys");
    CHECK(Cs2_TestRunRaised(&fx.host, UINT64_MAX) == 1, "who had them is told, and nobody else");
    CHECK(UITree_CompColour(fx.tree, name) == 0x445566, "by its own hook");

    /* The settings' box: digits alone, no more than four. */
    ask = (struct CS2VM_HostRequest){ .kind = CS2VM_HOST_REQUEST_CC_INPUT_SETACCEPTMODE };
    ask.u.CC_INPUT_SETACCEPTMODE.component_id = UITree_CompComponentId(fx.tree, number);
    ask.u.CC_INPUT_SETACCEPTMODE.value = 3;
    (void)RS_CS2Host_Exec(thread, &ask);
    ask = (struct CS2VM_HostRequest){ .kind = CS2VM_HOST_REQUEST_CC_INPUT_SETLINEWIDTHLIMIT };
    ask.u.CC_INPUT_SETLINEWIDTHLIMIT.component_id = UITree_CompComponentId(fx.tree, number);
    ask.u.CC_INPUT_SETLINEWIDTHLIMIT.value = 4;
    (void)RS_CS2Host_Exec(thread, &ask);
    for( char const* key = "1a5-0k99"; *key; key++ )
        CHECK(
            RS_CS2_InputKey(&fx.host, NULL, -1, *key),
            "it takes every key, also those it has no use for");
    CHECK(
        strcmp(UITree_CompRsText(fx.tree, number)->text, "1509") == 0,
        "and shows four digits, got \"%s\"",
        UITree_CompRsText(fx.tree, number)->text);

    ask = (struct CS2VM_HostRequest){ .kind = CS2VM_HOST_REQUEST_CC_INPUT_SETFOCUS };
    ask.u.CC_INPUT_SETFOCUS.component_id = UITree_CompComponentId(fx.tree, number);
    (void)RS_CS2Host_Exec(thread, &ask);
    CHECK(UITree_InputFocusId(fx.tree) == -1, "0 takes them away again");
    CHECK(!RS_CS2_InputKey(&fx.host, NULL, -1, '7'), "the keys are everybody's");
    CS2VM2_Release(vm);
    fixture_free(&fx);
}

static void
test_widget_animation_instances(void)
{
    struct Fixture fx;
    fixture_init(&fx);
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct ToriDraw_Model* model = ToriDraw_ModelNew(1, 0, 0);
    model->vertices_x = calloc(1, sizeof(vertexint_t));
    model->vertices_y = calloc(1, sizeof(vertexint_t));
    model->vertices_z = calloc(1, sizeof(vertexint_t));
    struct ToriDraw_ModelCold* cold = ToriDraw_ModelColdWrite(model);
    cold->vertex_bones = calloc(1, sizeof(*cold->vertex_bones));
    cold->vertex_bones->bones_count = 1;
    cold->vertex_bones->bones = calloc(1, sizeof(boneint_t*));
    cold->vertex_bones->bones[0] = calloc(1, sizeof(boneint_t));
    cold->vertex_bones->bones_sizes = calloc(1, sizeof(boneint_t));
    cold->vertex_bones->bones_sizes[0] = 1;
    cold->animaya_vertex_count = 1;
    cold->animaya_group_counts = calloc(1, 1); cold->animaya_group_counts[0] = 1;
    cold->animaya_groups = calloc(1, sizeof(uint8_t*)); cold->animaya_groups[0] = calloc(1, 1);
    cold->animaya_scales = calloc(1, sizeof(uint8_t*)); cold->animaya_scales[0] = malloc(1);
    cold->animaya_scales[0][0] = 255;
    ToriDraw_ModelCaptureOriginalVertices(model);
    struct ToriDraw_ModelHandle handle = {.kind=TORIDRAWMK_MODEL, .u.model.model=model};
    ToriDraw_SceneModelAdd(scene, 101, handle);
    struct ToriDraw_Animation* anim = calloc(1, sizeof(*anim));
    anim->base = calloc(1, sizeof(*anim->base));
    anim->base->length = 1;
    anim->base->types = calloc(1, 1); anim->base->types[0] = 1;
    anim->base->bone_groups = calloc(1, sizeof(uint8_t*));
    anim->base->bone_groups[0] = calloc(1, 1);
    anim->base->bone_group_lengths = calloc(1, sizeof(uint16_t));
    anim->base->bone_group_lengths[0] = 1;
    anim->frame_count = 2; anim->frame_step = 2;
    anim->frames = calloc(2, sizeof(*anim->frames));
    for( int f = 0; f < 2; ++f )
    {
        struct ToriDraw_AnimFrame* frame = &anim->frames[f];
        frame->length = 1; frame->delay = 1;
        frame->groups = calloc(1, sizeof(int16_t));
        frame->x = calloc(1, sizeof(int16_t));
        frame->y = calloc(1, sizeof(int16_t));
        frame->z = calloc(1, sizeof(int16_t));
        frame->x[0] = (f+1)*100;
    }
    ToriDraw_SceneAnimationAdd(scene, 202, anim);
    for( int f = 0; f < 2; ++f )
    {
        struct UITreeNodeSpec spec = {.type=UIELEM_RS_MODEL, .component_id=0x1c0000+f,
                                     .x=f*60, .width=50, .height=50};
        spec.u.rs_model.gamecache_model_id = 101;
        spec.u.rs_model.active_model_id = -1;
        spec.u.rs_model.anim_seq_id = 202;
        spec.u.rs_model.anim_frame = f;
        spec.u.rs_model.anim_hold = 1;
        spec.u.rs_model.zoom = 128;
        UITree_Push(fx.tree, -1, &spec);
    }
    UITree_LayoutResolve(fx.tree, 0, 0, 200, 100);
    UITreeAnim_Advance(fx.tree, scene, 1);
    CHECK(model->vertices_x[0] == 0, "UI animation cannot mutate the shared model asset");
    struct UITreeHost ui_host = {0};
    struct UITreeEmitBuffer emit;
    UITree_EmitBufferInit(&emit);
    UITree_EmitWalk(fx.tree, &ui_host, &emit, -1);
    struct ToriRS_Frame frame;
    ToriRS_FrameInit(&frame);
    ToriRS_FrameSetScene(&frame, scene);
    ToriRS_FrameSetCanvas(&frame, 200, 100);
    ToriRS_FrameSetEmitBuffer(&frame, &emit);
    ToriRS_FrameBegin(&frame);
    struct ToriRS_RenderCommand cmd;
    struct ToriDraw_Model* drawn[2] = {0};
    int count = 0;
    while( ToriRS_FrameNextCommand(&frame, &cmd) )
        if( cmd.kind == TORIRSRC_DRAW_MODEL_WIDGET && count < 2 )
            drawn[count++] = cmd.u.model_widget.model.u.model.model;
    CHECK(count == 2, "both native model widgets reach rendering");
    if( count == 2 )
    {
        CHECK(drawn[0] != drawn[1] && drawn[0] != model && drawn[1] != model,
              "model widgets own independent animation poses");
        CHECK(drawn[0]->vertices_x[0] == 100 && drawn[1]->vertices_x[0] == 200,
              "each rendered widget keeps its requested frame");
    }
    ToriRS_FrameEnd(&frame);
    UITree_EmitBufferFree(&emit);
    UITree_CompSetIsDirty(fx.tree, 0, 0);
    uint32_t dirty = fx.tree->dirty_gen;
    UITree_ApplyModelAnim(fx.tree, 0x1c0000, 202);
    CHECK(fx.tree->dirty_gen == dirty, "restating animation is a quiet native no-op");
    struct CS2VM2* vm = CS2VM2_Acquire(fx.host.vms);
    CS2VM2_BindHost(vm, &fx.host, RS_CS2Host_Exec);
    struct CS2VM_HostRequest repeat = {.kind=CS2VM_HOST_REQUEST_CC_SETMODELANIM};
    repeat.u.CC_SETMODELANIM.component_id = 0x1c0000;
    repeat.u.CC_SETMODELANIM.field = CS2VM_WIDGET_INT_MODEL_ANIM;
    repeat.u.CC_SETMODELANIM.value = 202;
    CHECK(RS_CS2Host_Exec(CS2VM2_ThreadMain(vm), &repeat) == CS2VM_EXECNO_OK, "native animation restatement executes");
    CHECK(fx.tree->dirty_gen == dirty, "CS2 animation restatement does not add a wrapper invalidation");
    CS2VM2_Release(vm);
    struct ToriDraw_Animation* skeletal = calloc(1, sizeof(*skeletal));
    skeletal->frame_count = 2; skeletal->frame_step = 2;
    skeletal->is_skeletal = true;
    skeletal->skeletal = calloc(1, sizeof(*skeletal->skeletal));
    skeletal->skeletal->frame_count = 2; skeletal->skeletal->bone_count = 1;
    {
        float matrices[32] = { 0 };
        for( int i = 0; i < 2; ++i )
        {
            float* m = matrices + i*16;
            m[0] = m[5] = m[10] = m[15] = 1;
            m[12] = 300 + 100*i;
        }
        ToriDraw_SkeletalTrackFromArray(&skeletal->skeletal->palette, matrices, 2, 1);
    }
    ToriDraw_SceneAnimationAdd(scene, 303, skeletal);
    UITree_SetModelAnimationAt(fx.tree, 0, 303, 0, 0, 0);
    UITreeAnim_Advance(fx.tree, scene, 1);
    CHECK(UITree_CompRsModel(fx.tree, 0)->anim_frame == 1, "skeletal widget clock advances");
    struct ToriDraw_ModelHandle posed = UITreeAnim_ModelForDraw(scene,
        UITree_ModelRenderCacheMut(fx.tree, 0), 101, 303,
        UITree_CompRsModel(fx.tree, 0)->anim_frame);
    CHECK(posed.u.model.model->vertices_x[0] == 400, "skeletal widget uses native skinning");
    CHECK(model->vertices_x[0] == 0, "skeletal posing preserves the asset");
    struct UITreeModelRenderCache* cache = UITree_ModelRenderCacheMut(fx.tree, 0);
    struct ToriDraw_ModelHandle same = UITreeAnim_ModelForDraw(scene, cache, 101, 303, 1);
    CHECK(same.u.model.model == posed.u.model.model, "unchanged pose reuses its private model");
    uint64_t old_revision = ToriDraw_SceneModelRevision(scene, 101);
    struct ToriDraw_Model* replacement = ToriDraw_ModelCopy(model);
    replacement->vertices_x[0] = 7;
    ToriDraw_ModelColdRead(replacement)->original_vertices_x[0] = 7;
    struct ToriDraw_ModelHandle removed = ToriDraw_SceneModelRemove(scene, 101);
    ToriDraw_ModelHandleFree(removed);
    handle.u.model.model = replacement;
    ToriDraw_SceneModelAdd(scene, 101, handle);
    CHECK(ToriDraw_SceneModelRevision(scene, 101) != old_revision, "resource registration cannot reuse its revision");
    posed = UITreeAnim_ModelForDraw(scene, cache, 101, 202, 0);
    CHECK(posed.u.model.model->vertices_x[0] == 107, "resource replacement refreshes the private pose");
    struct ToriDraw_ModelHandle unanimated = UITreeAnim_ModelForDraw(scene, cache, 101, -1, 0);
    CHECK(unanimated.u.model.model == replacement && cache->data == NULL,
          "releasing animation exposes current asset and releases derived pose");
    struct ToriDraw_Model* uncaptured = ToriDraw_ModelCopy(replacement);
    free(uncaptured->cold->original_vertices_x); uncaptured->cold->original_vertices_x = NULL;
    free(uncaptured->cold->original_vertices_y); uncaptured->cold->original_vertices_y = NULL;
    free(uncaptured->cold->original_vertices_z); uncaptured->cold->original_vertices_z = NULL;
    handle.u.model.model = uncaptured;
    ToriDraw_SceneModelAdd(scene, 102, handle);
    (void)UITreeAnim_ModelForDraw(scene, cache, 102, 202, 0);
    posed = UITreeAnim_ModelForDraw(scene, cache, 102, 202, 1);
    CHECK(posed.u.model.model->vertices_x[0] == 207, "private pose captures a missing bind pose before animation");
    /* A sequence not registered yet is still loading: nothing is drawn. The
     * welcome screen's guardian (model1, seq 14746) used to show one frame of
     * its bind pose -- limp, high in the box -- before the sequence landed. */
    struct ToriDraw_ModelHandle loading = UITreeAnim_ModelForDraw(scene, cache, 101, 404, 0);
    CHECK(loading.kind == TORIDRAWMK_NONE, "a widget whose sequence is still loading is not drawn");
    /* The load task's unavailable sentinel (registered, no frames) will never
     * pose, so the rest pose is drawn. */
    ToriDraw_SceneAnimationAdd(scene, 404, calloc(1, sizeof(struct ToriDraw_Animation)));
    struct ToriDraw_ModelHandle rest = UITreeAnim_ModelForDraw(scene, cache, 101, 404, 0);
    CHECK(rest.u.model.model == replacement, "a widget whose sequence is unavailable draws its rest pose");
    fixture_free(&fx);
    ToriDraw_SceneFree(scene);
}

static int
model_test_host(void* user, struct UITreeHostRequest* req)
{
    (void)user;
    if( req->kind == UITREE_HOST_IS_ACTIVE ) return UITree_CompCs1Active(req->u.is_active.tree, req->u.is_active.node);
    return 0;
}

static void
test_cache_model_animation_variants(void)
{
    for( int dat2 = 0; dat2 < 2; ++dat2 )
    {
        struct ToriRS_Component* component;
        if( dat2 )
        {
            struct RSCache_Dat2Component source;
            RSCache_Dat2ComponentInit(&source);
            source.id=777; source.type=6; source.baseWidth=50; source.baseHeight=50;
            source.modelType=1; source.modelId=101; source.activeModelId=101;
            source.modelSeqId=202; source.activeAnimId=303;
            component=ToriRS_ComponentFromRSCacheDat2(&source);
        }
        else
        {
            IfDef source;
            RSCache_Dat1ComponentViewInit(&source);
            source.id=777; source.type=6; source.width=50; source.height=50;
            source.modelType=1; source.model=101; source.activeModelType=1; source.activeModel=101;
            source.anim=202; source.activeAnim=303;
            component=ToriRS_ComponentFromRSCacheDat1(&source);
        }
        struct UIBuildComponent build;
        UITree_FillBuildFromToriRS(&build, component);
        struct UITree* tree=UITree_New(1);
        int node=UITree_PushBuildComponent(tree,-1,&build,NULL,NULL,NULL);
        UITree_SetCS1ActiveAt(tree,node,1);
        UITree_LayoutResolve(tree,0,0,100,100);
        struct UITreeHost host={.request=model_test_host};
        struct UITreeEmitBuffer emit;
        UITree_EmitBufferInit(&emit);
        UITree_EmitWalk(tree,&host,&emit,-1);
        int sequence=-1;
        for( int i=0; i<emit.count; ++i )
            if( emit.cmds[i].kind==UITREE_EMIT_MODEL ) sequence=emit.cmds[i].model_anim_seq;
        CHECK(sequence==303, "cache active animation reaches native rendering dat2=%d",dat2);
        UITree_EmitBufferFree(&emit);
        UITree_Free(tree);
        ToriRS_ComponentFree(component);
    }
}

/* The cache counts a component's comparators apart from its scripts (rs377 has two with
 * comparators alone): what goes with it is all of either. */
static void
test_comparators_without_scripts_are_freed(void)
{
    static uint8_t const comparators[] = { 1, 0, 5, 2, 0, 7 };
    struct ToriRS_Component* component;
    size_t bare;
    intptr_t live;
    IfDef source;

    RSCache_Dat1ComponentViewInit(&source);
    source.id = 778;
    source.type = 6;
    component = ToriRS_ComponentFromRSCacheDat1(&source);
    bare = ToriRS_ComponentSizeOf(component);
    ToriRS_ComponentFree(component);
    live = ToriMem_LiveTotal();
    source.comparator_count = 2;
    source.comparators = comparators;
    component = ToriRS_ComponentFromRSCacheDat1(&source);
    CHECK(component->script_operand && component->script_operand[1] == 7, "its comparators are read");
    CHECK(ToriRS_ComponentSizeOf(component) == bare + 4 * sizeof(int), "and counted");
    ToriRS_ComponentFree(component);
    CHECK(ToriMem_LiveTotal() == live, "%ld bytes stay", (long)(ToriMem_LiveTotal() - live));
}


/*
 * ...and the IF_OPENTOP that follows the script must not throw that copy away.
 * The reference's IF_OPENTOP (class415.method9502) unloads no group, so the
 * posed welcome_screen is still loaded when its IF_OPENSUB arrives.
 */
static void
test_opentop_keeps_unopened_groups(void)
{
    struct UITree* tree = UITree_New(16);
    int const model_id = (378 << 16) | 55;

    printf("pump: an IF_OPENTOP rebuild keeps a group a script loaded but nobody opened\n");

    struct UITreeNodeSpec frame = { .type = UIELEM_RS_LAYER, .component_id = 165 << 16,
                                    .width = 200, .height = 200 };
    (void)UITree_Push(tree, -1, &frame);
    struct UITreeNodeSpec root = { .type = UIELEM_RS_LAYER, .component_id = 378 << 16,
                                   .width = 200, .height = 200 };
    int32_t const root_idx = UITree_Push(tree, -1, &root);
    (void)UITree_SetMountHiddenAt(tree, root_idx, 1);
    struct UITreeNodeSpec spec = { .type = UIELEM_RS_MODEL, .component_id = model_id,
                                   .width = 100, .height = 100 };
    spec.u.rs_model.gamecache_model_id = -1;
    spec.u.rs_model.active_model_id = -1;
    spec.u.rs_model.zoom = 1500;
    int32_t const idx = UITree_Push(tree, root_idx, &spec);
    (void)UITree_SetModelPoseAt(tree, idx, 0, 80, 2023, 1954, 0, 2000);

    UITree_ClearKeepingUnopenedGroups(tree);

    /* The new gameframe bakes after the kept group; it is the top level,
     * not the hidden group ahead of it in the root list. */
    struct UITreeNodeSpec next_frame = { .type = UIELEM_RS_LAYER, .component_id = 161 << 16,
                                         .width = 200, .height = 200 };
    int32_t const next_idx = UITree_Push(tree, -1, &next_frame);
    CHECK(UITree_RootIsDisplayable(tree, next_idx), "the new gameframe is displayable");
    CHECK(!UITree_RootIsDisplayable(tree, root_idx), "the kept group is not");

    CHECK(UITree_FindByComponentId(tree, 165 << 16) < 0, "the old gameframe is reclaimed");
    CHECK(UITree_FindByComponentId(tree, model_id) == idx, "the unopened group survives");
    CHECK(UITree_GroupPresent(tree, 378), "the kept group still answers as baked");
    CHECK(
        UITree_CompRsModel(tree, idx)->zoom == 2000 &&
            UITree_CompRsModel(tree, idx)->y_offset == 80,
        "the script's pose survives: zoom=%d yoff=%d",
        UITree_CompRsModel(tree, idx)->zoom,
        UITree_CompRsModel(tree, idx)->y_offset);
    bool in_models = false;
    for( int i = 0; i < tree->models.count; i++ )
        in_models |= tree->models.slots[i] == idx;
    CHECK(in_models, "the kept model node is registered again");

    UITree_Clear(tree);
    CHECK(UITree_FindByComponentId(tree, model_id) < 0, "a plain clear still takes everything");
    UITree_Free(tree);
}

int
main(void)
{
    printf("TEST: RS_CS2_PumpTransmits — the transmit dirty-flag guard\n");
    test_opentop_keeps_unopened_groups();

    test_queued_callback_identity();
    test_queued_widget_operations();
    test_if_triggerop_resolves_child();
    test_script_end_order();
    test_registry_compaction_during_callback();
    test_sub_change_hook_deletes_the_next_ones_widget();
    test_hidden_focus_does_not_receive_keys();
    test_a_script_gives_a_field_the_keys();
    test_widget_animation_instances();
    test_cache_model_animation_variants();
    test_comparators_without_scripts_are_freed();
    test_transmit_registry_identity();
    test_quiet_tick();
    test_standard_sizes_exist_before_first_packet();
    test_server_allocated_inv_size_reads_the_container();
    test_each_flag_alone();
    test_stat_notify_reaches_a_dispatch();
    test_widgets_loaded_queues_stat_unhide();
    test_flag_count_pinned();
    test_clear_hooks_preserves_compass_on_op();
    test_dynamic_drag_target_uses_parent_address();
    test_script_varp_write_notifies_on_change_only();
    test_var_trigger_ids_are_not_reinterpreted_as_varbits();
    test_listener_reads_the_changes_since_its_own_look();
    test_long_trigger_list_is_kept_whole();

    if( g_fail )
    {
        printf("pump: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("pump: all checks passed\n");
    return 0;
}
