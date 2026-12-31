/*
 * Two clients on two threads (cs2vm2/cs2vm2_runtime.h): each has its runtime,
 * its scripts and its VMs, and answers what it answers alone.
 *
 * A client here says who it is, watches one of its scripts, runs a gosub it
 * comes to remember, frees that callee and runs its replacement, draws random
 * numbers and captures a trace. Everything it saw
 * goes into one digest. The digests of two clients run one after the other
 * must be those of the same two run at once; under ThreadSanitizer
 * (test-cs2-two-clients-tsan) nothing they touch may be shared.
 */

#include "cs2vm2/cs2_opcode.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_host.h"
#include "cs2vm2/cs2vm2_script.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ROUNDS 400
#define TRACE_MAX 256

struct Client
{
    int client_type;
    int64_t seed;
    /* What the gosub to 300 finds; it is freed and made again each round. */
    struct CS2VM2_Script* callee;
    uint64_t digest;
    int hooks;
    int asks;
    int failed;
};

struct Ins
{
    int op;
    int operand;
};

static struct CS2VM2_Script*
assemble(
    int script_id,
    int int_args,
    struct Ins const* ins,
    int count)
{
    struct CS2VM2_Script* script = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*script));

    assert(script);
    script->script_id = script_id;
    script->int_argument_count = int_args;
    script->local_int_count = int_args;
    script->local_string_count = 1;
    script->op_count = count;
    script->opcodes = ToriMem_Calloc(ToriMem_Script(), (size_t)count, sizeof(*script->opcodes));
    script->int_operands = ToriMem_Calloc(ToriMem_Script(), (size_t)count, sizeof(*script->int_operands));
    assert(script->opcodes);
    assert(script->int_operands);
    for( int i = 0; i < count; i++ )
    {
        script->opcodes[i] = (uint16_t)ins[i].op;
        script->int_operands[i] = ins[i].operand;
    }
    CS2VM2_ScriptPrepare(script); /* what a loader does */
    return script;
}

static void
mix(
    struct Client* client,
    int value)
{
    client->digest = (client->digest ^ (uint32_t)value) * 0x100000001B3ULL;
}

static int
host_exec(
    struct CS2VM2_Thread* thread,
    struct CS2VM_HostRequest* request)
{
    struct Client* client = (struct Client*)thread->vm->user;

    if( request->kind != CS2VM_HOST_REQUEST_GOSUB_WITH_PARAMS )
        return CS2VM_EXECNO_ERROR;
    client->asks++;
    return CS2VM2_PushCallScript(thread, client->callee);
}

static void
hook(
    void* user,
    struct CS2VM2_Thread* thread,
    int script_id,
    enum CS2VM2_ScriptHookPhase phase,
    int invoked,
    int int_count,
    int string_count)
{
    struct Client* client = (struct Client*)user;

    (void)thread;
    (void)string_count;
    client->hooks++;
    mix(client, script_id + (int)phase * 1000 + invoked * 10000 + int_count);
}

static void
run(
    struct Client* client,
    struct CS2VM2_Runtime* rt,
    struct CS2VM2_Script* script)
{
    struct CS2VM2* vm = CS2VM2_Acquire(rt);
    struct CS2VM2_Thread* thread = CS2VM2_ThreadMain(vm);
    struct CS2VM2_ThreadError error;

    CS2VM2_BindHost(vm, client, host_exec);
    CS2VM2_ThreadStart(thread, script);
    if( CS2VM2_ThreadRun(thread, &error) != CS2VM2_THREAD_DONE )
        client->failed = 1;
    for( int i = 0; i < thread->ints_stack_top; i++ )
        mix(client, thread->ints_stack[i]);
    CS2VM2_Release(vm);
}

static void*
client_main(void* user)
{
    /* return clienttype, 300(7, 8), random(1000), randominc(6). */
    struct Ins const main_ins[] = {
        { CS2_OP_CLIENTTYPE, 0 },
        { CS2_OP_PUSH_CONSTANT_INT, 7 },
        { CS2_OP_PUSH_CONSTANT_INT, 8 },
        { CS2_OP_GOSUB_WITH_PARAMS, 300 },
        { CS2_OP_PUSH_CONSTANT_INT, 1000 },
        { CS2_OP_RANDOM, 0 },
        { CS2_OP_PUSH_CONSTANT_INT, 6 },
        { CS2_OP_RANDOMINC, 0 },
        { CS2_OP_RETURN, 0 },
    };
    struct Ins const callee_ins[] = {
        { CS2_OP_PUSH_INT_LOCAL, 0 },
        { CS2_OP_PUSH_INT_LOCAL, 1 },
        { CS2_OP_ADD, 0 },
        { CS2_OP_RETURN, 0 },
    };
    struct Client* client = (struct Client*)user;
    struct CS2VM2_Runtime* rt = CS2VM2_RuntimeNew();
    struct CS2VM2_Script* script = assemble(100, 0, main_ins, 9);
    struct CS2VM2_TraceRecord* trace = ToriMem_Calloc(ToriMem_Script(), TRACE_MAX, sizeof(*trace));

    assert(trace);
    rt->client_type = client->client_type;
    rt->script_hook = hook;
    rt->script_hook_user = client;
    CS2VM2_RandomSeed(&rt->random, client->seed);
    CS2VM2_ScriptWatch(rt, client->client_type == 10 ? 300 : 100, true);
    for( int round = 0; round < ROUNDS; round++ )
    {
        int steps;

        client->callee = assemble(300, 2, callee_ins, 4);
        CS2VM2_TraceCaptureBegin(rt, trace, TRACE_MAX);
        run(client, rt, script);
        steps = CS2VM2_TraceCaptureEnd(rt);
        mix(client, steps);
        for( int i = 0; i < steps; i++ )
            mix(client, trace[i].script_id * 31 + trace[i].pc);
        run(client, rt, script);
        CS2VM2_ScriptRetire(rt, client->callee);
        ToriMem_Free(ToriMem_Script(), client->callee);
    }
    CS2VM2_ScriptRetire(rt, script);
    ToriMem_Free(ToriMem_Script(), script);
    ToriMem_Free(ToriMem_Script(), trace);
    CS2VM2_RuntimeFree(rt);
    return NULL;
}

int
main(void)
{
    struct Client const start[2] = { { .client_type = 10, .seed = 1 }, { .client_type = 7, .seed = 2 } };
    struct Client alone[2] = { start[0], start[1] };
    struct Client both[2] = { start[0], start[1] };
    pthread_t threads[2];
    int failures = 0;

    for( int i = 0; i < 2; i++ )
        (void)client_main(&alone[i]);
    for( int i = 0; i < 2; i++ )
        if( pthread_create(&threads[i], NULL, client_main, &both[i]) != 0 )
            return 1;
    for( int i = 0; i < 2; i++ )
        pthread_join(threads[i], NULL);

    for( int i = 0; i < 2; i++ )
    {
        printf("client %d: %016llx alone, %016llx beside the other, %d hooks, %d asks\n", start[i].client_type,
               (unsigned long long)alone[i].digest, (unsigned long long)both[i].digest, both[i].hooks,
               both[i].asks);
        failures += alone[i].failed || both[i].failed;
        failures += alone[i].digest != both[i].digest;
        failures += both[i].hooks != 2 * 2 * ROUNDS;
        /* Asked once for every callee made: remembered for the second run. */
        failures += both[i].asks != ROUNDS;
    }
    failures += alone[0].digest == alone[1].digest;
    printf("two_clients_test: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
