/*
 * TaskWorker_Inline_SoundRender: the direct render on the game thread, as the
 * loaders' render job did it before the render was a pair (23f65367e9's
 * parent: Task_Dat2SoundRender / Task_Dat1SoundRender). The client reads the
 * record with its own IO; the facade decodes it as it asks (a small parse, the
 * loader's step); this task trims, renders in steps of
 * TORIRS_SOUND_RENDER_STEP_SAMPLES samples of work -- checking the client's
 * slice after each -- and keeps the PCM, which the client takes whole. No
 * block, no copy. See taskworker_sound_render.h.
 */
#include "taskworker/taskworker_sound_render.h"

#include "engine/torirs_sound_from_rscache.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <string.h>

struct TaskWorker_Inline_SoundRender
{
    struct TaskWorker_InlineTask head;
    struct pt pt;
    struct RSCache profile;
    int sound_id;
    /* The decoded record (the ask's), and its trim's lead-in; a dat1 bank's
     * effect is borrowed (not freed here). */
    struct RSCache_SoundEffect* effect;
    int effect_borrowed;
    int queue_delay;
    struct RSCache_SoundRender* render;
    /* RENDERED: the PCM, until the client takes it. */
    struct RSCache_SoundPcm pcm;
    int has_pcm;
};

static struct TaskWorker_Inline_SoundRender*
inline_of(struct TaskWorker_Client const* client)
{
    return (struct TaskWorker_Inline_SoundRender*)TaskWorker_Inline_Task(client);
}

static int
TaskWorker_Inline_SoundRender_Run(
    struct ToriRS_Task* task_base,
    struct ToriRS_IOBatch* io)
{
    struct TaskWorker_Inline_SoundRender* self = (struct TaskWorker_Inline_SoundRender*)task_base;

    PT_BEGIN(&self->pt);

    TASKWORKER_INLINE_AWAIT_ASK(&self->pt, &self->head);
    if( self->head.op == TASKWORKER_SOUND_RENDER_ID )
    {
        /* No store on this thread: the client reads the record. */
        TaskWorker_Inline_Answer(&self->head, TASKWORKER_SOUND_MISSING);
        TASKWORKER_INLINE_AWAIT_ASK(&self->pt, &self->head);
    }
    assert(self->head.op == TASKWORKER_SOUND_RENDER_RECORD || self->head.op == TASKWORKER_SOUND_RENDER_TRIMMED);

    if( !self->effect )
    {
        TaskWorker_Inline_Answer(&self->head, TASKWORKER_SOUND_NOT_EFFECT);
        PT_EXIT(&self->pt);
    }
    self->render = RSCache_SoundRenderNew(&self->profile, self->effect);
    if( !self->render )
    {
        if( TaskWorker_SoundRender_AudioDebug() )
            TORIRS_LOG("%s sound: effect %d has no audible tone\n",
                RSCache_IsDat1(&self->profile) ? "dat1" : "dat2",
                self->sound_id);
        TaskWorker_Inline_Answer(&self->head, TASKWORKER_SOUND_NO_TONE);
        PT_EXIT(&self->pt);
    }
    while( !RSCache_SoundRenderStep(self->render, TORIRS_SOUND_RENDER_STEP_SAMPLES) )
        TASK_YIELD_IF_SPENT(&self->head.task, &self->pt, io);
    RSCache_SoundRenderTake(self->render, &self->pcm);
    self->has_pcm = 1;
    TaskWorker_Inline_Answer(&self->head, TASKWORKER_SOUND_RENDERED);

    PT_END(&self->pt);
}

static void
TaskWorker_Inline_SoundRender_Free(struct ToriRS_Task* task_base)
{
    struct TaskWorker_Inline_SoundRender* self = (struct TaskWorker_Inline_SoundRender*)task_base;

    if( self->has_pcm )
        RSCache_SoundPcmRelease(&self->pcm);
    RSCache_SoundRenderFree(self->render);
    if( !self->effect_borrowed )
        RSCache_SoundEffectFree(self->effect);
    ToriMem_Free(ToriMem_Assets(), self);
}

static struct ToriRS_TaskVTable TaskWorker_Inline_SoundRender_VTable = {
    .run = TaskWorker_Inline_SoundRender_Run,
    .free = TaskWorker_Inline_SoundRender_Free,
};

static struct TaskWorker_InlineTask*
TaskWorker_Inline_SoundRender_Create(void const* start_struct)
{
    struct TaskWorker_SoundRenderStart const* start = start_struct;
    struct TaskWorker_Inline_SoundRender* self;

    assert(start);
    self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));
    assert(self);
    self->head.task.vtable = &TaskWorker_Inline_SoundRender_VTable;
    strcpy(self->head.task.name, "TaskWorker_Inline_SoundRender");
    self->profile = TaskWorker_WireProfile_Bind(&start->profile);
    self->sound_id = start->sound_id;
    PT_INIT(&self->pt);
    return &self->head;
}

struct TaskWorker_InlineType const TaskWorker_Inline_SoundRender_Type = {
    .name = "TaskWorker_Inline_SoundRender",
    .create = TaskWorker_Inline_SoundRender_Create,
};

/* ---- the facade's asks and readers ------------------------------------------- */

void
TaskWorker_Inline_SoundRender_AskId(struct TaskWorker_Client* client)
{
    TaskWorker_Inline_Ask(client, TASKWORKER_SOUND_RENDER_ID);
}

void
TaskWorker_Inline_SoundRender_AskRecord(
    struct TaskWorker_Client* client,
    void const* record,
    int record_size)
{
    struct TaskWorker_Inline_SoundRender* self = inline_of(client);

    assert(record);
    assert(record_size > 0);
    assert(!self->effect);
    self->effect = TaskWorker_SoundRender_DecodeRecord(&self->profile, self->sound_id, record, record_size);
    /* Trim before rendering: it moves the tone starts, which size the render
     * (ToriRS_SoundFromRSCache's order). */
    if( self->effect )
        self->queue_delay = RSCache_SoundEffectTrim(self->effect);
    TaskWorker_Inline_Ask(client, TASKWORKER_SOUND_RENDER_RECORD);
}

void
TaskWorker_Inline_SoundRender_AskTrimmed(
    struct TaskWorker_Client* client,
    int queue_delay,
    void const* record,
    int record_size)
{
    struct TaskWorker_Inline_SoundRender* self = inline_of(client);

    assert(record);
    assert(record_size > 0);
    assert(!self->effect);
    self->queue_delay = queue_delay;
    self->effect = RSCache_SoundEffectNewDecode(&self->profile, (char*)record, record_size);
    if( !self->effect )
        TORIRS_LOG("dat1 sound: effect %d did not decode\n", self->sound_id);
    TaskWorker_Inline_Ask(client, TASKWORKER_SOUND_RENDER_TRIMMED);
}

void
TaskWorker_Inline_SoundRender_AskEffect(
    struct TaskWorker_Client* client,
    struct RSCache_SoundEffect const* effect,
    int queue_delay)
{
    struct TaskWorker_Inline_SoundRender* self = inline_of(client);

    assert(effect);
    assert(!self->effect);
    /* RSCache_SoundRenderNew reads it const; the bank keeps it. */
    self->effect = (struct RSCache_SoundEffect*)effect;
    self->effect_borrowed = 1;
    self->queue_delay = queue_delay;
    TaskWorker_Inline_Ask(client, TASKWORKER_SOUND_RENDER_TRIMMED);
}

void
TaskWorker_Inline_SoundRender_View(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SoundRenderPcmView* out)
{
    struct TaskWorker_Inline_SoundRender* self = inline_of(client);

    assert(out);
    assert(self->has_pcm);
    memset(out, 0, sizeof(*out));
    out->head.queue_delay = self->queue_delay;
    out->head.sample_count = self->pcm.sample_count > 0 ? self->pcm.sample_count : 0;
    out->head.sample_rate = self->pcm.sample_rate;
    out->head.loop_start = self->pcm.loop_start;
    out->head.loop_end = self->pcm.loop_end;
    out->samples = (uint8_t const*)self->pcm.samples;
}

struct ToriRS_Sound*
TaskWorker_Inline_SoundRender_TakeSound(
    struct TaskWorker_Client* client,
    int sound_id)
{
    struct TaskWorker_Inline_SoundRender* self = inline_of(client);
    struct ToriRS_Sound* sound;

    assert(self->has_pcm);
    /* ToriRS_SoundFromRSCachePcm takes the PCM: the sound's, or freed. */
    sound = ToriRS_SoundFromRSCachePcm(sound_id, &self->pcm, self->queue_delay);
    memset(&self->pcm, 0, sizeof(self->pcm));
    self->has_pcm = 0;
    return sound;
}

int
TaskWorker_Inline_SoundRender_Rendering(struct TaskWorker_Client const* client)
{
    struct TaskWorker_Inline_SoundRender* self = inline_of(client);

    return client->out && !client->replied && self->head.asked && self->effect != NULL;
}

/* ---- an audio deadline's render, now ------------------------------------------ */

struct ToriRS_Sound*
TaskWorker_SoundRender_RenderNow(
    struct TaskWorker_Service* service,
    struct RSCache const* profile,
    int sound_id)
{
    struct TaskWorker_Program* program;
    struct RSCache_ReferenceTable* table;
    struct RSCache_SoundEffect* effect;
    struct RSCache_SoundRender* render;
    struct RSCache_SoundPcm pcm;
    struct ToriRS_Sound* sound;
    void* bytes;
    int size;
    int missing;
    int disk_table;
    int delay;

    assert(service);
    assert(profile);
    /* dat1 has no stored record per effect. */
    if( RSCache_IsDat1(profile) )
        return NULL;
    program = TaskWorker_ServiceInlineProgram(service);
    disk_table = RSCache_Dat2DiskTableForGame(profile->game, RSCACHE_DAT2_TABLE_SOUND_EFFECTS);
    table = TaskWorker_ProgramRefTable(program, disk_table);
    if( !table )
    {
        bytes = TaskWorker_ProgramReadNow(program, 255, disk_table, &size);
        table = TaskWorker_SoundRender_RefTableOfContainer(bytes, size, disk_table);
        ToriMem_Free(ToriMem_Assets(), bytes);
        if( !table )
            return NULL;
        TaskWorker_ProgramKeepRefTable(program, disk_table, table);
    }
    if( !RSCache_ReferenceTableHasArchive(table, sound_id) )
        return NULL;
    bytes = TaskWorker_ProgramReadNow(program, disk_table, sound_id, &size);
    effect = TaskWorker_SoundRender_EffectOfContainer(profile, table, disk_table, sound_id, bytes, size, &missing);
    ToriMem_Free(ToriMem_Assets(), bytes);
    if( !effect )
        return NULL;
    delay = RSCache_SoundEffectTrim(effect);
    render = RSCache_SoundRenderNew(profile, effect);
    if( !render )
    {
        RSCache_SoundEffectFree(effect);
        return NULL;
    }
    /* Whole, here: the deadline is now. */
    while( !RSCache_SoundRenderStep(render, TORIRS_SOUND_RENDER_STEP_SAMPLES) )
        ;
    RSCache_SoundRenderTake(render, &pcm);
    sound = ToriRS_SoundFromRSCachePcm(sound_id, &pcm, delay);
    RSCache_SoundRenderFree(render);
    RSCache_SoundEffectFree(effect);
    return sound;
}
