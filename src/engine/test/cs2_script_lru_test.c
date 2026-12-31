/*
 * The provider's LRU of prepared client scripts (engine/cache_provider.h,
 * clientscript_lru), through the real provider and the real VM, with a
 * provider whose ClientScriptDecode assembles a script and counts the decodes:
 *
 *   - a miss is decoded and prepared synchronously, and kept;
 *   - the bound holds: past it the least recently asked-for script goes;
 *   - a script asked for again is the most recent and outlives older ones;
 *   - a script on a live VM's call stack (a thread parked mid-script) is never
 *     evicted, even past the bound; it goes once the VM is released;
 *   - eviction frees everything the prepared form owns (ToriMem_Script back to
 *     where it was);
 *   - a script the cache does not have is NULL, and is not kept.
 *
 *   make -C src test-cs2-script-lru
 */

#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond, label)                                                                         \
    do                                                                                             \
    {                                                                                              \
        if( cond )                                                                                 \
            printf("  ok: %s\n", label);                                                           \
        else                                                                                       \
        {                                                                                          \
            printf("  FAIL: %s\n", label);                                                         \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

/* Script 1 gosubs script 50; every other id just returns. Id 999 is absent. */
enum
{
    SCRIPT_CALLER = 1,
    SCRIPT_CALLEE = 50,
    SCRIPT_ABSENT = 999,
};

static int g_decodes;

static struct CS2VM2_Script*
test_decode(
    struct CacheProvider* provider,
    int script_id)
{
    struct CS2VM2_Script* script;
    int const n = script_id == SCRIPT_CALLER ? 2 : 1;

    (void)provider;
    if( script_id == SCRIPT_ABSENT )
        return NULL;
    g_decodes++;
    script = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*script));
    assert(script);
    CS2VM2_ScriptInit(script);
    script->script_id = script_id;
    script->op_count = n;
    script->opcodes = ToriMem_Calloc(ToriMem_Script(), (size_t)n, sizeof(uint16_t));
    script->int_operands = ToriMem_Calloc(ToriMem_Script(), (size_t)n, sizeof(int));
    assert(script->opcodes);
    assert(script->int_operands);
    if( script_id == SCRIPT_CALLER )
    {
        script->opcodes[0] = (uint16_t)CS2_OP_GOSUB_WITH_PARAMS;
        script->int_operands[0] = SCRIPT_CALLEE;
    }
    script->opcodes[n - 1] = (uint16_t)CS2_OP_RETURN;
    CS2VM2_ScriptPrepare(script);
    return script;
}

static struct CacheProviderVTable g_vtable = {
    .ClientScriptDecode = test_decode,
};

/* The host: the first gosub parks the thread ("not ready"); later ones push
 * the callee from the provider. */
static struct CacheProvider* g_provider;
/* Set: the next gosub asks for ten other scripts before it answers. */
static int g_flood;

static int
test_host_exec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request)
{
    struct CS2VM2_Script* callee;

    assert(request->kind == CS2VM_HOST_REQUEST_GOSUB_WITH_PARAMS);
    for( int id = 2000; g_flood && id < 2010; id++ )
        (void)CacheProvider_ClientScriptGet(g_provider, id);
    g_flood = 0;
    callee = CacheProvider_ClientScriptGet(g_provider, request->u.GOSUB_WITH_PARAMS.script_id);
    assert(callee);
    return CS2VM2_PushCallScript(thread, callee);
}

int
main(void)
{
    struct CacheProvider* provider;
    intptr_t baseline;

    ToriMem_Init();
    provider = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*provider));
    assert(provider);
    CacheProvider_InitEngineCaches(provider);
    provider->vtable = &g_vtable;
    g_provider = provider;
    baseline = ToriMem_Script()->live_bytes;

    printf("a miss is decoded now and kept\n");
    {
        struct CS2VM2_Script* a = CacheProvider_ClientScriptGet(provider, 7);
        CHECK(a && a->script_id == 7, "script 7 decoded on the call");
        CHECK(g_decodes == 1, "one decode");
        CHECK(CacheProvider_ClientScriptGet(provider, 7) == a, "asked again: the same script");
        CHECK(g_decodes == 1, "no second decode");
        CHECK(CacheProvider_ClientScriptGet(provider, SCRIPT_ABSENT) == NULL, "an absent script is NULL");
        CHECK(!CacheProvider_ClientScriptHas(provider, SCRIPT_ABSENT), "and not had");
        CHECK(CacheProvider_ClientScriptCount(provider) == 1, "the absent one is not kept");
    }

    printf("the bound holds, least recent first\n");
    CacheProvider_ClientScriptsCleanup(provider);
    g_decodes = 0;
    CacheProvider_SetClientScriptBound(provider, 3);
    for( int id = 10; id < 20; id++ )
        (void)CacheProvider_ClientScriptGet(provider, id);
    CHECK(CacheProvider_ClientScriptCount(provider) == 3, "three kept of ten");
    CHECK(g_decodes == 10, "ten decodes");
    CHECK(CacheProvider_ClientScriptPeek(provider, 19) && CacheProvider_ClientScriptPeek(provider, 18) &&
              CacheProvider_ClientScriptPeek(provider, 17),
        "the three most recent are kept");
    CHECK(!CacheProvider_ClientScriptPeek(provider, 10), "the oldest is gone");
    (void)CacheProvider_ClientScriptGet(provider, 10);
    CHECK(g_decodes == 11, "an evicted script is decoded again when asked for");

    printf("a script asked for again outlives older ones\n");
    CacheProvider_ClientScriptsCleanup(provider);
    (void)CacheProvider_ClientScriptGet(provider, 1001);
    (void)CacheProvider_ClientScriptGet(provider, 1002);
    (void)CacheProvider_ClientScriptGet(provider, 1003);
    (void)CacheProvider_ClientScriptGet(provider, 1001);
    (void)CacheProvider_ClientScriptGet(provider, 1004);
    CHECK(CacheProvider_ClientScriptPeek(provider, 1001) != NULL, "1001, asked again, is kept");
    CHECK(CacheProvider_ClientScriptPeek(provider, 1002) == NULL, "1002 is the one evicted");

    printf("eviction frees everything the prepared form owns\n");
    CacheProvider_ClientScriptsCleanup(provider);
    CHECK(ToriMem_Script()->live_bytes == baseline, "ToriMem_Script back where it started");

    printf("a script on a live VM's call stack is never evicted\n");
    provider->clientscript_vms = CS2VM2_RuntimeNew(); /* what its host does */
    CacheProvider_SetClientScriptBound(provider, 2);
    {
        struct CS2VM2* vm = CS2VM2_Acquire(provider->clientscript_vms);
        struct CS2VM2_Thread* t = CS2VM2_ThreadMain(vm);
        struct CS2VM2_ThreadError err = { 0 };
        struct CS2VM2_Script* caller = CacheProvider_ClientScriptGet(provider, SCRIPT_CALLER);
        enum CS2VM2_ThreadStatus status;

        CS2VM2_BindHost(vm, NULL, test_host_exec);
        CS2VM2_ThreadStart(t, caller);
        g_flood = 1;
        status = CS2VM2_ThreadRun(t, &err);
        CHECK(status == CS2VM2_THREAD_DONE, "it runs on after ten scripts were decoded under it");
        CHECK(CacheProvider_ClientScriptPeek(provider, SCRIPT_CALLER) == caller,
            "the running caller was kept, at the same address");
        CHECK(CacheProvider_ClientScriptCount(provider) == 2 && !CacheProvider_ClientScriptPeek(provider, 2009),
            "it and its callee fill the bound; the ten went around it");
        CS2VM2_Release(vm);
        (void)CacheProvider_ClientScriptGet(provider, 3000);
        CHECK(CacheProvider_ClientScriptPeek(provider, SCRIPT_CALLER) == NULL,
            "released, it is evicted like any other");
        CHECK(CacheProvider_ClientScriptCount(provider) == 2, "back at the bound");
    }

    CacheProvider_ClientScriptsCleanup(provider);
    CS2VM2_RuntimeFree(provider->clientscript_vms);
    provider->clientscript_vms = NULL;
    CHECK(ToriMem_Script()->live_bytes == baseline, "and again once the VM is gone");

    CacheProvider_FreeEngineCaches(provider);
    ToriMem_Free(ToriMem_Assets(), provider);
    printf(g_fail ? "cs2_script_lru_test: %d FAILED\n" : "cs2_script_lru_test: PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
