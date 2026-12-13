/*
 * TaskWorker_SoundRender's facade: the client's functions, one shape for both
 * implementations. The open asks TaskWorker_ClientChoose once and opens
 * TaskWorker_Threaded_SoundRender (a block start, serialized messages) or
 * TaskWorker_Inline_SoundRender (the start struct, direct asks); every later
 * call goes to the one opened. See taskworker_sound_render.h.
 */
#include "taskworker/taskworker_sound_render.h"

#include "engine/torirs_sound_from_rscache.h"

#include <assert.h>
#include <string.h>

void
TaskWorker_SoundRender_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache const* profile,
    int sound_id)
{
    struct TaskWorker_SoundRenderStart start;

    assert(io);
    assert(client);
    assert(profile);
    memset(&start, 0, sizeof(start));
    start.profile = *profile;
    start.sound_id = sound_id;
    if( TaskWorker_ClientChoose(io, TASKWORKER_KIND_SOUND_RENDER, 0) == TASKWORKER_IMPL_INLINE )
    {
        TaskWorker_Inline_Open(io, client, TASKWORKER_KIND_SOUND_RENDER, &start);
        return;
    }
    /* The thread may be another module's (a web worker): the profile names
     * its table by position there (RSCache_ProfileToWire). */
    RSCache_ProfileToWire(&start.profile);
    TaskWorker_Threaded_Open(
        io, client, TASKWORKER_KIND_SOUND_RENDER, TaskWorker_Threaded_BlockCopy(&start, (int)sizeof(start)), 0);
}

/* A threaded conversation with no thread left goes inline, from the start it
 * was opened with, before it is asked anything more. */
static void
go_inline_if_gone(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    struct TaskWorker_SoundRenderStart start;
    int size;
    void const* bytes;

    if( !TaskWorker_Threaded_Gone(client) )
        return;
    bytes = TaskWorker_Threaded_Start(client, &size);
    assert(size == (int)sizeof(start));
    memcpy(&start, bytes, sizeof(start));
    RSCache_ProfileFromWire(&start.profile);
    TaskWorker_Inline_Reopen(io, client, &start);
}

void
TaskWorker_SoundRender_ClientRenderId(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    go_inline_if_gone(io, client);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
        TaskWorker_Inline_SoundRender_AskId(client);
    else
        TaskWorker_Threaded_Send(io, client, TASKWORKER_SOUND_RENDER_ID, NULL);
}

void
TaskWorker_SoundRender_ClientRenderRecord(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void const* record,
    int record_size)
{
    assert(record);
    assert(record_size > 0);
    go_inline_if_gone(io, client);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
        TaskWorker_Inline_SoundRender_AskRecord(client, record, record_size);
    else
        TaskWorker_Threaded_Send(
            io, client, TASKWORKER_SOUND_RENDER_RECORD, TaskWorker_Threaded_BlockCopy(record, record_size));
}

void
TaskWorker_SoundRender_ClientRenderTrimmed(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int queue_delay,
    void const* record,
    int record_size)
{
    struct TaskWorker_SoundRenderTrimmed* head;

    assert(record);
    assert(record_size > 0);
    go_inline_if_gone(io, client);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
    {
        TaskWorker_Inline_SoundRender_AskTrimmed(client, queue_delay, record, record_size);
        return;
    }
    head = TaskWorker_Threaded_BlockNew((int)sizeof(*head) + record_size);
    head->queue_delay = queue_delay;
    memcpy(head + 1, record, (size_t)record_size);
    TaskWorker_Threaded_Send(io, client, TASKWORKER_SOUND_RENDER_TRIMMED, head);
}

void
TaskWorker_SoundRender_ClientRenderEffect(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct RSCache_SoundEffect const* effect,
    int queue_delay)
{
    struct TaskWorker_SoundRenderTrimmed* head;
    struct RSCache profile;
    uint32_t bound;
    uint32_t size;

    assert(effect);
    go_inline_if_gone(io, client);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
    {
        TaskWorker_Inline_SoundRender_AskEffect(client, effect, queue_delay);
        return;
    }
    /* A thread is sent the record encoded, behind its lead-in. */
    profile = ((struct TaskWorker_SoundRenderStart const*)client->start)->profile;
    RSCache_ProfileFromWire(&profile);
    bound = RSCache_SoundEffectEncodeBound(effect);
    head = TaskWorker_Threaded_BlockNew((int)sizeof(*head) + (int)bound);
    size = RSCache_SoundEffectEncode(&profile, effect, (uint8_t*)(head + 1), bound);
    assert(size > 0);
    assert(size <= bound);
    head->queue_delay = queue_delay;
    /* The block is the bound's size; the message is what was encoded. */
    TaskWorker_Threaded_Send(io, client, TASKWORKER_SOUND_RENDER_TRIMMED,
        TaskWorker_Threaded_BlockCopy(head, (int)sizeof(*head) + (int)size));
    TaskWorker_Threaded_BlockFree(head);
}

int
TaskWorker_SoundRender_ClientStatus(struct TaskWorker_Client const* client)
{
    int op;
    int size;

    (void)TaskWorker_ClientReply(client, &op, &size);
    /* A thread lost: the client reads the record and asks again, inline. */
    return op == TASKWORKER_REPLY_LOST ? TASKWORKER_SOUND_MISSING : op;
}

int
TaskWorker_SoundRender_ClientRenderReply(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SoundRenderPcmView* out)
{
    int op;
    int size;
    void const* reply;

    assert(out);
    memset(out, 0, sizeof(*out));
    op = TaskWorker_SoundRender_ClientStatus(client);
    if( op != TASKWORKER_SOUND_RENDERED )
        return op;
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
    {
        TaskWorker_Inline_SoundRender_View(client, out);
        return op;
    }
    reply = TaskWorker_ClientReply(client, &op, &size);
    assert(reply);
    assert(size >= (int)sizeof(out->head));
    memcpy(&out->head, reply, sizeof(out->head));
    assert(size == (int)sizeof(out->head) + out->head.sample_count);
    out->samples = (uint8_t const*)reply + sizeof(out->head);
    return op;
}

struct ToriRS_Sound*
TaskWorker_SoundRender_ClientTakeSound(
    struct TaskWorker_Client* client,
    int sound_id)
{
    struct TaskWorker_SoundRenderPcmView pcm;

    if( TaskWorker_SoundRender_ClientStatus(client) != TASKWORKER_SOUND_RENDERED )
        return NULL;
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
        return TaskWorker_Inline_SoundRender_TakeSound(client, sound_id);
    (void)TaskWorker_SoundRender_ClientRenderReply(client, &pcm);
    return ToriRS_SoundFromWorkerPcm(sound_id, &pcm);
}

int
TaskWorker_SoundRender_ClientRendering(struct TaskWorker_Client const* client)
{
    assert(client);
    if( TaskWorker_ClientImpl(client) != TASKWORKER_IMPL_INLINE )
        return 0;
    return TaskWorker_Inline_SoundRender_Rendering(client);
}
