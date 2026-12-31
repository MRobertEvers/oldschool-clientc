#include "cs2vm2_runtime.h"

#include "cs2vm2.h"
#include "cs2vm2_profiling.h"
#include "cs2vm2_script.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct CS2VM2_Runtime*
CS2VM2_RuntimeNew(void)
{
    struct CS2VM2_Runtime* rt = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*rt));

    assert(rt);
    rt->client_type = 10;
    CS2VM2_RandomSeed(&rt->random, 0);
    /* A build without CS2VM2_PROFILING says that TORIRS_CS2_PROFILE has
     * nothing to report. */
    CS2VM2_ProfNotice();
    return rt;
}

void
CS2VM2_RuntimeFree(struct CS2VM2_Runtime* rt)
{
    if( !rt )
        return;
    assert(!rt->live);
    CS2VM2_PoolDrain(rt);
    ToriMem_Free(ToriMem_Script(), rt->watch);
    ToriMem_Free(ToriMem_Script(), rt);
}

bool
CS2VM2_ScriptWatch(
    struct CS2VM2_Runtime* rt,
    int script_id,
    bool on)
{
    assert(rt);
    if( script_id < 0 || script_id >= CS2VM2_SCRIPT_WATCH_MAX )
        return false;
    if( on )
    {
        if( !rt->watch )
        {
            rt->watch = ToriMem_Calloc(ToriMem_Script(), CS2VM2_SCRIPT_WATCH_MAX, sizeof(*rt->watch));
            assert(rt->watch);
        }
        assert(rt->watch[script_id] < UINT8_MAX);
        if( rt->watch[script_id]++ == 0 )
            rt->watch_count++;
        return true;
    }
    if( !rt->watch || rt->watch[script_id] == 0 )
        return true;
    if( --rt->watch[script_id] == 0 )
        rt->watch_count--;
    if( rt->watch_count == 0 )
    {
        ToriMem_Free(ToriMem_Script(), rt->watch);
        rt->watch = NULL;
    }
    return true;
}

void
CS2VM2_TraceCaptureBegin(
    struct CS2VM2_Runtime* rt,
    struct CS2VM2_TraceRecord* out,
    int capacity)
{
    assert(rt);
    assert(out);
    rt->trace_capture = out;
    rt->trace_capacity = capacity;
    rt->trace_count = 0;
}

int
CS2VM2_TraceCaptureEnd(struct CS2VM2_Runtime* rt)
{
    int const count = rt->trace_count;

    rt->trace_capture = NULL;
    rt->trace_capacity = 0;
    rt->trace_count = 0;
    return count;
}

void
CS2VM2_ScriptsInUseMark(
    struct CS2VM2_Runtime const* rt,
    uint32_t stamp)
{
    assert(rt);
    for( struct CS2VM2* vm = rt->live; vm; vm = vm->live_next )
    {
        for( int t = 0; t < CS2VM2_MAX_THREADS; t++ )
        {
            struct CS2VM2_Thread const* thread = &vm->threads[t];
            for( int f = 0; f < thread->frame_sp; f++ )
            {
                struct CS2VM2_Frame const* frame = thread->frames[f];
                if( frame && frame->script )
                    frame->script->in_use_stamp = stamp;
            }
        }
    }
}

void
CS2VM2_ScriptRetire(
    struct CS2VM2_Runtime* rt,
    struct CS2VM2_Script* script)
{
    assert(script);
    if( script->remembered && rt )
        rt->script_epoch++;
    script->remembered = false;
    CS2VM2_ScriptFree(script);
}
