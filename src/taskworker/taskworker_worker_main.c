/*
 * The worker module's entry (torirs_worker_module.js / .wasm): one worker
 * program (taskworker.h), driven by torirs_worker.js in a Web Worker. This
 * module links the worker program, the pairs and the cache format, and
 * nothing of the App: a worker half that named the provider, the world or
 * the renderer would not link here.
 *
 * The program is this module's one root: one module instance is one worker.
 */
#include "mem/torimem_rscache.h"
#include "taskworker/taskworker.h"

#include <assert.h>
#include <emscripten.h>

static struct TaskWorker_Program* s_program;

EMSCRIPTEN_KEEPALIVE void
tw_start(void)
{
    assert(!s_program);
    /* rscache allocates through ToriMem here as in the client (main.c): a
     * failed allocation dies instead of handing a decoder a NULL, which wasm
     * would write through silently (address 0 is memory there). The module
     * aborts, the Web Worker reports an error, the page marks it DEAD and its
     * clients restart inline: out of memory is "worker lost". */
    ToriMem_InstallRSCache();
    TaskWorker_PrepareStatics();
    s_program = TaskWorker_ProgramNew();
}

/* A wire block that arrived (TaskWorker_Threaded_WireNew'd by the script). Taken. */
EMSCRIPTEN_KEEPALIVE void
tw_message(struct TaskWorker_Wire* wire)
{
    assert(s_program);
    TaskWorker_ProgramMessage(s_program, wire);
}

/* One turn: 1 when a half can still run. */
EMSCRIPTEN_KEEPALIVE int
tw_turn(void)
{
    assert(s_program);
    return TaskWorker_ProgramTurn(s_program, TASKWORKER_TURN_SLICE_US);
}

/* A reply to post, or 0; the script copies it out and frees it. */
EMSCRIPTEN_KEEPALIVE struct TaskWorker_Wire*
tw_take_reply(void)
{
    assert(s_program);
    return TaskWorker_ProgramTakeReply(s_program);
}

/* A wire block's bytes in all, header included. */
EMSCRIPTEN_KEEPALIVE int
tw_wire_total(struct TaskWorker_Wire const* wire)
{
    assert(wire);
    return (int)sizeof(*wire) + wire->size;
}

EMSCRIPTEN_KEEPALIVE int
tw_hosted(void)
{
    assert(s_program);
    return TaskWorker_ProgramHosted(s_program);
}

int
main(void)
{
    return 0;
}
