/*
 * The client's kinds of sealed task in a real browser: the page's half of
 * web/test/task_browser.html. The set task_kinds_test wrote is run on the page's
 * thread and over the platform's carrier on the real Web Worker (torirs_worker.js
 * and its module); every task must give the same bytes on both.
 * tools/web/task_browser_test.mjs runs the page in headless Chrome.
 */
#include "task/workers/task_carrier_platform.h"
#include "task/kinds/task_kinds.h"
#include "task/test/task_kinds_run.h"
#include "platform/platform_worker_thread.h"

#include <emscripten.h>
#include <stdio.h>

static struct KindsSet g_set;
static struct KindsRun* g_run;
static struct TaskCarrier* g_carrier;
static struct ToriPlatform_WorkerThread* g_thread;
static char g_json[512];

/* Returns how many tasks the set has. */
EMSCRIPTEN_KEEPALIVE int
cwt_load(
    void const* saved,
    int bytes)
{
    TaskKinds_Prepare();
    KindsSet_Load(&g_set, saved, (size_t)bytes);
    return g_set.case_count;
}

EMSCRIPTEN_KEEPALIVE void
cwt_begin(int on_worker)
{
    if( on_worker )
    {
        g_thread = ToriPlatform_WorkerThread_New();
        ToriPlatform_WorkerThread_Start(g_thread);
        g_carrier = TaskCarrierPlatform_New(g_thread);
    }
    g_run = KindsRun_New(&g_set, g_carrier);
}

/* How many have ended. */
EMSCRIPTEN_KEEPALIVE int
cwt_step(void)
{
    return KindsRun_Step(g_run);
}

EMSCRIPTEN_KEEPALIVE void
cwt_kill(void)
{
    ToriPlatform_WorkerThread_Kill(g_thread);
}

/* What came of it. The page's own run says what the others must give; how many
 * of those are what the native run gave is told beside it (a Vorbis sample is
 * floating point, and may differ in its last bit; a model or a sequence is laid
 * out for this machine's pointers, and does). */
EMSCRIPTEN_KEEPALIVE char const*
cwt_end(int is_reference)
{
    int here;
    int worker;
    int again;
    int differ = 0;
    int parts = 0;

    for( int i = 0; i < g_set.case_count; i++ )
    {
        int of_case;
        uint32_t const hash = KindsRun_Hash(g_run, i, &of_case);

        differ += hash != g_set.cases[i].want;
        parts += of_case;
        if( is_reference )
            g_set.cases[i].want = hash;
    }
    KindsRun_Counts(g_run, &here, &worker, &again);
    KindsRun_Free(g_run);
    TaskCarrierPlatform_Free(g_carrier);
    ToriPlatform_WorkerThread_Free(g_thread);
    g_carrier = NULL;
    g_thread = NULL;
    snprintf(g_json, sizeof(g_json),
        "{\"tasks\":%d,\"parts\":%d,\"differ\":%d,\"here\":%d,\"worker\":%d,\"again\":%d}", g_set.case_count, parts,
        differ, here, worker, again);
    return g_json;
}

int
main(void)
{
    return 0;
}
