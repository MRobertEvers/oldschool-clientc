#include "game/made_up_tasks.h"

#include "game/core.h"
#include "game/game_host.h"
#include "ledger/ledger_kinds.h"
#include "mem/torirs_mem.h"
#include "scheduler/game_core_scheduler.h"

#include <assert.h>
#include <stdio.h>

#define PIECES 20
#define PACKETS 20
#define PACKET_US 100
#define PACKETS_EVERY 30 /* steps: a tick of the server */

struct MadeUp
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int kind;
    int at;
};

static void
burn(
    struct GameCore const* core,
    uint64_t us)
{
    uint64_t const until = core->host->now_us(core->host->user) + us;

    while( core->host->now_us(core->host->user) < until )
        ;
}

static void
made_up_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_Task*
made_up_new(
    struct GameCore* core,
    struct ToriRS_TaskVTable const* table,
    char const* name)
{
    struct MadeUp* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = table;
    snprintf(self->task.name, sizeof(self->task.name), "%s", name);
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

static enum ToriRS_TaskStep
work_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct MadeUp* const self = (struct MadeUp*)task;

    PT_BEGIN(&self->pt);
    for( self->at = 0; self->at < PIECES; self->at++ )
    {
        TASK_YIELD_BEFORE(self, self->kind, 1);
        burn(self->core, (uint64_t)self->core->config.made_up_piece_us);
    }
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable const k_work = { .step = work_step, .free = made_up_free };

static enum ToriRS_TaskStep
packet_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct MadeUp* const self = (struct MadeUp*)task;

    PT_BEGIN(&self->pt);
    burn(self->core, PACKET_US);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable const k_packet = { .step = packet_step, .free = made_up_free };

void
MadeUpTasks_Start(struct GameCore* core)
{
    assert(core);
    if( core->config.made_up_tasks == 0 )
        return;
    for( int i = 0; i < core->config.made_up_tasks; i++ )
    {
        struct ToriRS_Task* const task = made_up_new(core, &k_work, "Made up work");

        ((struct MadeUp*)task)->kind = i % 2 ? LEDGER_DECODE : LEDGER_BUILD;
        GameCoreScheduler_Start(core->scheduler, task);
    }
}

void
MadeUpTasks_Packets(struct GameCore* core)
{
    assert(core);
    if( core->config.made_up_tasks > 0 && core->steps % PACKETS_EVERY == 0 )
        for( int i = 0; i < PACKETS; i++ )
            Strand_Post(core->main, made_up_new(core, &k_packet, "Made up packet"));
}
