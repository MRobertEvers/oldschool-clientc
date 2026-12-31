/*
 * Scripts, with every script and interface of cache.osrs243: `make -C v4 test-scripts`. What no
 * recording shows by itself: that a change marks its listeners and no others, once, however often
 * it is told; who runs before whom; what becomes of one whose arguments or whose nodes go before
 * its turn; and every interface of the cache opened once, with what it runs then.
 */
#include "configs/configs.h"
#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_script.h"
#include "duelisteners/due_listeners.h"
#include "engine/cache_provider.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/interface_changes.h"
#include "game/rs_cs2_host.h"
#include "game/scripts_changes.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "scheduler/game_core_scheduler.h"
#include "scripts/scripts.h"
#include "test/run_frame.h"
#include "ui/uitree.h"
#include "ui/uitree_layout.h"
#include <sys/wait.h>

#include <rscache.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(is, ...)                                                                             \
    do                                                                                             \
    {                                                                                              \
        bool const holds = (is);                                                                   \
        printf(holds ? "ok   " : "FAIL ");                                                         \
        printf(__VA_ARGS__);                                                                       \
        printf("\n");                                                                              \
        if( !holds )                                                                               \
            exit(1);                                                                               \
    } while( 0 )

#define CHECK_QUIET(is)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define COMPONENT(group, child) ((group) << 16 | (child))

enum
{
    TOP = 161,
    GROUPS = 1100,     /* more than the cache has */
    GROUPS_SEEN = 900, /* that it has at least */
    CALLS_MOST = 4096,
    ENDLESS = 1005 /* any script of five instructions or more */
};

static struct PlatformX_IO* g_px;
static struct GameCore* g_core;
static uint64_t g_at = 1000000;

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static uint64_t
no_clock(void* user)
{
    return g_at;
}

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static struct GameHost g_host = { .now_us = no_clock };

static void
frame(void)
{
    run_frame(g_core, g_at, g_at + 20000);
    g_at += 20000;
}

/* What the first login opens around the scene. */
static void
open_gameframe(void)
{
    static int const in_slot[][2] = {
        { 96, 162 },
        { 33, 160 },
        { 93, 163 },
        { 3,  90  },
        { 2,  303 },
        { 76, 593 },
        { 77, 320 },
        { 78, 629 },
        { 79, 149 },
        { 80, 387 },
        { 81, 541 },
        { 82, 218 },
        { 83, 707 },
        { 84, 109 },
        { 85, 429 },
        { 86, 182 },
        { 87, 116 },
        { 88, 216 },
        { 89, 239 },
        { 9,  122 },
    };

    GameCore_OpenInterface(g_core, -1, TOP, 0);
    for( size_t i = 0; i < sizeof(in_slot) / sizeof(in_slot[0]); i++ )
        GameCore_OpenInterface(g_core, COMPONENT(TOP, in_slot[i][0]), in_slot[i][1], 1);
    for( int i = 0; i < 5; i++ )
        frame();
}

/* ---- who is due ---- */

static struct Call
{
    int script;
    int component;
    int first; /* its first argument */
} g_calls[CALLS_MOST];
static int g_call_count;

/* All that is due now, and none of it is run. */
static void
take_due(void)
{
    struct RS_CS2Call call;

    g_call_count = 0;
    while( DueListeners_TakeCall(g_core->due_listeners, &call) )
    {
        CHECK_QUIET(g_call_count < CALLS_MOST);
        g_calls[g_call_count++] =
            (struct Call){ call.script_id, call.component_id, call.count > 0 ? call.ints[0] : 0 };
    }
}

static bool
names(
    struct RS_CS2TransmitHook const* hook,
    int id)
{
    for( int i = 0; i < hook->trigger_count; i++ )
        if( hook->trigger_ids[i] == id )
            return true;
    return hook->trigger_count == 0;
}

/* Are the due ones those of the table that name `id` and are shown, in its order? Returns how
 * many. */
static int
are_the_listeners(
    struct RS_CS2TransmitHook const* hooks,
    int count,
    int id)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);
    int at = 0;

    for( int i = 0; i < count; i++ )
    {
        if( !names(&hooks[i], id) || hooks[i].script_id <= 0 ||
            UITree_ComponentOrAncestorHidden(tree, hooks[i].component_id) )
            continue;
        if( at >= g_call_count || g_calls[at].script != hooks[i].script_id ||
            g_calls[at].component != hooks[i].component_id )
            return -1;
        at++;
    }
    return at == g_call_count ? at : -1;
}

static void
test_marks(void)
{
    struct RS_CS2Host* const h = g_core->cs2;
    int runs = 0;
    int nobody = 0;
    int bad = 0;

    while( DueListeners_AddChanged(g_core->due_listeners) ) /* nothing is left of before */
        take_due();
    for( int varp = 0; varp < 4000; varp++ )
    {
        int due;

        for( int i = 0; i < 10; i++ )
            RS_CS2Host_NotifyVarChanged(g_core->cs2, varp);
        (void)DueListeners_AddChanged(g_core->due_listeners);
        take_due();
        due = are_the_listeners(h->var_transmit_hooks, h->var_transmit_hook_count, varp);
        bad += due < 0;
        runs += due > 0 ? due : 0;
        nobody += due == 0;
        bad += DueListeners_AddChanged(g_core->due_listeners); /* once */
    }
    CHECK(
        bad == 0 && runs > 200,
        "4000 varps told ten times: each its listeners, once, in their order (%d runs, %d varps "
        "have "
        "none, %d bad)",
        runs,
        nobody,
        bad);
    runs = 0;
    for( int stat = 0; stat < 24; stat++ )
    {
        int due;

        RS_CS2Host_NotifyStatChanged(g_core->cs2, stat);
        RS_CS2Host_NotifyStatChanged(g_core->cs2, stat);
        (void)DueListeners_AddChanged(g_core->due_listeners);
        take_due();
        due = are_the_listeners(h->stat_transmit_hooks, h->stat_transmit_hook_count, stat);
        bad += due < 0;
        runs += due > 0 ? due : 0;
    }
    CHECK(bad == 0 && runs > 24, "24 stats the same (%d runs)", runs);
    runs = 0;
    for( int inv = 0; inv < 1000; inv++ )
    {
        int due;

        RS_CS2Host_NotifyInvChanged(g_core->cs2, inv);
        (void)DueListeners_AddChanged(g_core->due_listeners);
        take_due();
        due = are_the_listeners(h->inv_transmit_hooks, h->inv_transmit_hook_count, inv);
        bad += due < 0;
        runs += due > 0 ? due : 0;
    }
    CHECK(bad == 0 && runs > 0, "1000 inventories the same (%d runs)", runs);
}

/* A hidden one sleeps through a change, and hears of it when it is shown. */
static void
test_hidden(void)
{
    struct RS_CS2Host* const h = g_core->cs2;
    struct UITree* const tree = Interface_GetTree(g_core->interface);
    struct RS_CS2TransmitHook const* hook = NULL;
    int component;
    int varp;
    int32_t node;
    int found = 0;

    for( int i = 0; i < h->var_transmit_hook_count && !hook; i++ )
        if( h->var_transmit_hooks[i].trigger_count > 0 && h->var_transmit_hooks[i].script_id > 0 &&
            !UITree_ComponentOrAncestorHidden(tree, h->var_transmit_hooks[i].component_id) )
            hook = &h->var_transmit_hooks[i];
    CHECK_QUIET(hook);
    component = hook->component_id;
    varp = hook->trigger_ids[0];
    node = UITree_FindByComponentId(tree, component);
    (void)UITree_SetHideAt(tree, node, 1);
    RS_CS2Host_NotifyVarChanged(g_core->cs2, varp);
    (void)DueListeners_AddChanged(g_core->due_listeners);
    take_due();
    for( int i = 0; i < g_call_count; i++ )
        found += g_calls[i].component == component;
    CHECK(found == 0, "one that is hidden does not run");
    (void)UITree_SetHideAt(tree, node, 0);
    GameCore_MarkComponentShown(g_core);
    (void)DueListeners_AddChanged(g_core->due_listeners);
    take_due();
    for( int i = 0; i < g_call_count; i++ )
        found += g_calls[i].component == component;
    CHECK(found == 1, "and does once it is shown");
}

/* A component of the top without a hook of that kind. */
static int32_t
free_node(
    enum UITreeHookKind kind,
    int skip)
{
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    for( int child = 0; child < 200; child++ )
    {
        int32_t const node = UITree_FindByComponentId(tree, COMPONENT(TOP, child));

        if( node >= 0 && UITree_Hook(tree, node, kind).script_id <= 0 &&
            !UITree_ComponentOrAncestorHidden(tree, COMPONENT(TOP, child)) && skip-- == 0 )
            return node;
    }
    CHECK_QUIET(!"a component without that hook");
    return -1;
}

static void
listen_with(
    int32_t node,
    enum UITreeHookKind kind,
    int script,
    int argument)
{
    struct UITree* const tree = Interface_GetTree(g_core->interface);

    CHECK_QUIET(UITree_ApplyRuntimeHook(
        tree, UITree_CompComponentId(tree, node), kind, script, &argument, 1, 0, NULL, 0));
}

static void
test_order(void)
{
    struct UITree* const tree = Interface_GetTree(g_core->interface);
    int32_t const timer = free_node(UITREE_HOOK_ON_TIMER, 0);
    int32_t const chat = free_node(UITREE_HOOK_ON_CHAT_TRANSMIT, 1);
    int at_timer = -1;
    int at_chat = -1;

    listen_with(timer, UITREE_HOOK_ON_TIMER, 11, 1);
    listen_with(chat, UITREE_HOOK_ON_CHAT_TRANSMIT, 12, 1);
    g_core->cs2->chat_transmit_dirty = 1;
    GameCore_BeginListenerCycle(g_core);
    (void)DueListeners_AddChanged(g_core->due_listeners);
    /* Another script would do this: it is set anew before its turn. */
    listen_with(timer, UITREE_HOOK_ON_TIMER, 11, 2);
    take_due();
    for( int i = 0; i < g_call_count; i++ )
    {
        if( g_calls[i].component == UITree_CompComponentId(tree, timer) )
            at_timer = i;
        if( g_calls[i].script == 12 )
            at_chat = i;
    }
    CHECK(
        at_timer >= 0 && at_chat > at_timer,
        "a timer runs before one that listens (%d, %d)",
        at_timer,
        at_chat);
    CHECK(g_calls[at_timer].first == 1, "with the arguments that it had when the cycle began");
    listen_with(timer, UITREE_HOOK_ON_TIMER, -1, 0);
    g_core->cs2->chat_transmit_dirty = 1;
    (void)DueListeners_AddChanged(g_core->due_listeners);
    listen_with(chat, UITREE_HOOK_ON_CHAT_TRANSMIT, -1, 0);
    take_due();
    CHECK(g_call_count > 0, "and one that is taken off after it was chosen still runs");
}

static void
test_gone(void)
{
    struct RS_CS2Host* const h = g_core->cs2;
    int const slot = COMPONENT(TOP, 96);
    int const group = 162; /* the chatbox, which is always shown */
    int of_it = 0;
    int left = 0;

    RS_CS2Host_NotifyVarChanged(g_core->cs2, -1);
    (void)DueListeners_AddChanged(g_core->due_listeners);
    take_due();
    for( int i = 0; i < g_call_count; i++ )
        of_it += g_calls[i].component >> 16 == group;
    CHECK(of_it > 0, "the chatbox listens for varps (%d of %d)", of_it, g_call_count);
    RS_CS2Host_NotifyVarChanged(g_core->cs2, -1);
    g_core->cs2->chat_transmit_dirty = 1;
    (void)DueListeners_AddChanged(g_core->due_listeners);
    GameCore_CloseInterface(g_core, slot);
    take_due();
    for( int i = 0; i < g_call_count; i++ )
        left += g_calls[i].component >> 16 == group;
    for( int i = 0; i < h->var_transmit_hook_count; i++ )
        left += h->var_transmit_hooks[i].component_id >> 16 == group;
    CHECK(left == 0, "closed before its turn: it does not run, and nobody of it is in the table");
    GameCore_OpenInterface(g_core, slot, group, 1);
    frame();
}

/* ---- who runs, as the ops of GameCore tell ---- */

static CS2VM2_HostExec_Fn g_exec;
static int g_asked;
static int g_ran[CALLS_MOST]; /* the components, of the scripts that asked something */
static int g_ran_count;

static int
listening_exec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request)
{
    static uint64_t last = UINT64_MAX;

    g_asked++;
    if( g_core->scripts.run_count != last && g_ran_count < CALLS_MOST )
        g_ran[g_ran_count++] = thread->active_component_id;
    last = g_core->scripts.run_count;
    return g_exec(thread, request);
}

/* Three components of the top begin to listen, the last of the file first. */
static void
test_slots(void)
{
    struct UITree* const tree = Interface_GetTree(g_core->interface);
    struct UITreeRuntimeScriptHook hook;
    int argv[UITREE_HOOK_ARG_MAX];
    int ids[3];
    int at[3] = { -1, -1, -1 };

    CHECK_QUIET(tree->sub_change_hooks.count > 0);
    hook = UITree_Hook(tree, tree->sub_change_hooks.slots[0], UITREE_HOOK_ON_SUB_CHANGE);
    for( int i = 2; i >= 0; i-- )
    {
        int const argc = UITree_HookArgsCopy(&hook, argv, UITREE_HOOK_ARG_MAX);
        int32_t const node = free_node(UITREE_HOOK_ON_SUB_CHANGE, i);

        ids[i] = UITree_CompComponentId(tree, node);
        CHECK_QUIET(hook.str_argc == 0);
        CHECK_QUIET(UITree_ApplyRuntimeHook(
            tree, ids[i], UITREE_HOOK_ON_SUB_CHANGE, hook.script_id, argv, argc, 0, NULL, 0));
        hook = UITree_Hook(tree, node, UITREE_HOOK_ON_SUB_CHANGE);
    }
    g_exec = g_core->scripts.exec;
    g_core->scripts.exec = listening_exec;
    g_ran_count = 0;
    GameCore_RunSubChangeHooks(g_core);
    g_core->scripts.exec = g_exec;
    for( int i = 0; i < g_ran_count; i++ )
        for( int k = 0; k < 3; k++ )
            if( g_ran[i] == ids[k] )
                at[k] = i;
    CHECK(
        at[0] >= 0 && at[1] > at[0] && at[2] > at[1],
        "a slot changes: who listens for it runs in the order of the file (%d, %d, %d of %d)",
        at[0],
        at[1],
        at[2],
        g_ran_count);
}

/* ---- all of the cache ---- */

static void
test_every_interface(void)
{
    int const slot = COMPONENT(TOP, 16);
    uint64_t const runs = g_core->scripts.run_count;
    uint64_t const began = now_us(NULL);
    uint64_t took;
    int opened = 0;

    g_exec = g_core->scripts.exec;
    g_core->scripts.exec = listening_exec;
    g_asked = 0;
    for( int group = 0; group < GROUPS; group++ )
    {
        if( group == TOP || !GameCore_FindComponentPack(g_core, group) ||
            UITree_InterfaceParentIsMountedGroup(Interface_GetTree(g_core->interface), group) )
            continue;
        GameCore_OpenInterface(g_core, slot, group, 0);
        GameCore_PostScriptsStep(g_core);
        Strand_RunAll(g_core->main_strand);
        opened++;
        CHECK_QUIET(
            Interface_GroupInSlot(g_core->interface, slot) == group ||
            !g_core->cs2->script_running);
    }
    GameCore_CloseInterface(g_core, slot);
    g_core->scripts.exec = g_exec;
    took = now_us(NULL) - began;
    CHECK(
        opened > GROUPS_SEEN && g_core->scripts.run_count - runs > 5000,
        "%d interfaces opened one after the other: %llu scripts, %d ops of GameCore, %llu ms",
        opened,
        (unsigned long long)(g_core->scripts.run_count - runs),
        g_asked,
        (unsigned long long)(took / 1000));
}

/* ---- the end of the session ---- */

static void
test_forget(void)
{
    g_core->cs2->chat_transmit_dirty = 1;
    RS_CS2Host_NotifyVarChanged(g_core->cs2, -1);
    CHECK(DueListeners_AddChanged(g_core->due_listeners), "something is due");
    GameCore_ResetScripts(g_core);
    take_due();
    CHECK(g_call_count == 0, "and is not, once the session has ended");
}

/* ---- what never comes to rest ---- */

/* Other instructions in the place of a script's own, in a process that is thrown away. */
static void
rewrite(
    int id,
    uint16_t const* ops,
    int const* operands,
    int count)
{
    struct CS2VM2_Script* const script =
        CacheProvider_ClientScriptGet(Configs_Provider(g_core->configs), id);

    CHECK_QUIET(script && script->op_count >= count);
    script->jit = NULL;
    memcpy(script->opcodes, ops, (size_t)count * sizeof(*ops));
    memcpy(script->int_operands, operands, (size_t)count * sizeof(*operands));
    CS2VM2_ScriptPrepare(script);
}

static void
for_ever(void)
{
    rewrite(ENDLESS, (uint16_t[]){ CS2_OP_BRANCH }, (int[]){ -1 }, 1);
    GameCore_RunScript(g_core, &(struct RS_CS2Call){ .script_id = ENDLESS, .component_id = -1 });
}

/* One who is shown and listens for a varp counts it one up. */
static void
wakes_itself(void)
{
    struct RS_CS2Host const* const h = g_core->cs2;
    struct RS_CS2TransmitHook const* hook = h->var_transmit_hooks;

    while(
        hook->trigger_count == 0 || hook->script_id <= 0 ||
        UITree_ComponentOrAncestorHidden(Interface_GetTree(g_core->interface), hook->component_id) )
        hook++;
    rewrite(
        hook->script_id,
        (uint16_t[]){
            CS2_OP_PUSH_VAR, CS2_OP_PUSH_CONSTANT_INT, CS2_OP_ADD, CS2_OP_POP_VAR, CS2_OP_RETURN },
        (int[]){ hook->trigger_ids[0], 1, 0, hook->trigger_ids[0], 0 },
        5);
    GameCore_SetVarp(g_core, hook->trigger_ids[0], 77);
    for( int i = 0; i < 3; i++ )
        frame();
}

/* A lookup that is asked three times a frame, and never keeps its answer. */
static void
walks_again(void)
{
    g_core->config.strict_lookups = true;
    for( int i = 0; i < 300; i++ )
    {
        for( int k = 0; k < 3; k++ )
            UITREE_SCAN_METER(Interface_GetTree(g_core->interface));
        frame();
    }
}

/* The client ends, in a build without asserts too, and what it says has `words`. */
static void
check_stops(
    void (*what)(void),
    char const* words)
{
    static char text[1 << 16];
    size_t got = 0;
    ssize_t n;
    int status = 0;
    int ends[2];
    pid_t child;

    memset(text, 0, sizeof(text));
    CHECK_QUIET(pipe(ends) == 0);
    child = fork();
    if( child == 0 )
    {
        dup2(ends[1], STDERR_FILENO);
        what();
        _exit(0);
    }
    close(ends[1]);
    while( got + 1 < sizeof(text) && (n = read(ends[0], text + got, sizeof(text) - 1 - got)) > 0 )
        got += (size_t)n;
    close(ends[0]);
    waitpid(child, &status, 0);
    if( !strstr(text, words) )
        printf("it said: %s\n", text);
    CHECK(
        WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT && strstr(text, words),
        "it ends, and says: %s",
        words);
}

static void
test_endless(void)
{
    check_stops(for_ever, "fatal: script 1005 does not end: 1000000 instructions");
    check_stops(wakes_itself, "round 256: script ");
    check_stops(wakes_itself, "fatal: the scripts do not come to rest");
    check_stops(walks_again, "times each; most of all walks_again");
}

int
main(void)
{
    struct GameConfig config = {
        .canvas_width = 1066,
        .canvas_height = 523,
        .frame_locked = true,
    };
    struct Revision* revision;
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    long long before;
    long long left;

    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !RSCache_ProfileByName("osrs243", &profile) )
    {
        printf("FAIL there is no cache.osrs243: nothing was tested\n");
        return 1;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    before = (long long)ToriMem_LiveTotal();
    revision = load_revision("manifests/manifest_osrs243_replay.ini");
    config.revision = revision;
    g_core = GameCore_New(&config, &g_host);
    while( !g_core->cs2 || GameCoreScheduler_CountTasks(g_core->scheduler) > 0 )
        frame();
    open_gameframe();
    test_marks();
    test_hidden();
    test_order();
    test_gone();
    test_slots();
    test_every_interface();
    test_forget();
    test_endless();
    free_game(g_core);
    Revision_Free(revision);
    ToriMem_PagePoolRelease();
    left = (long long)ToriMem_LiveTotal() - before;
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Shutdown();
    CHECK(left == 0, "every byte is given back (%lld left)", left);
    printf("scripts: PASS\n");
    return 0;
}
