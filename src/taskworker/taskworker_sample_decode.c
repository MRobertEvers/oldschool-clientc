/*
 * TaskWorker_SampleDecode's facade: the client's functions, one shape for both
 * implementations. The open asks TaskWorker_ClientChoose once and opens
 * TaskWorker_Threaded_SampleDecode (a block start, serialized messages, the PCM
 * in parts) or TaskWorker_Inline_SampleDecode (the start struct, the PCM whole);
 * every later call goes to the one opened. See taskworker_sample_decode.h.
 */
#include "taskworker/taskworker_sample_decode.h"

#include <assert.h>
#include <string.h>

void
TaskWorker_SampleDecode_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    struct RSCache const* profile,
    int source,
    int sample_id,
    int setup_id,
    void const* setup,
    int setup_size,
    void const* sample,
    int sample_size)
{
    struct TaskWorker_SampleDecodeStart* start;
    char* tail;

    assert(io);
    assert(client);
    assert(profile);
    assert(kind == TASKWORKER_KIND_MUSIC_SAMPLE_DECODE || kind == TASKWORKER_KIND_SOUND_SAMPLE_DECODE);
    assert(source == TASKWORKER_SAMPLE_VORBIS || source == TASKWORKER_SAMPLE_EFFECT);
    assert(setup_size >= 0);
    assert(sample_size >= 0);
    assert(setup || setup_size == 0);
    assert(sample || sample_size == 0);
    if( TaskWorker_ClientChoose(io, kind, 0) == TASKWORKER_IMPL_INLINE )
    {
        struct TaskWorker_Inline_SampleDecodeStart direct;

        memset(&direct, 0, sizeof(direct));
        direct.profile = *profile;
        direct.kind = kind;
        direct.source = source;
        direct.sample_id = sample_id;
        direct.setup_id = setup_id;
        direct.setup = setup;
        direct.setup_size = setup_size;
        direct.sample = sample;
        direct.sample_size = sample_size;
        TaskWorker_Inline_Open(io, client, kind, &direct);
        return;
    }
    start = TaskWorker_Threaded_BlockNew((int)sizeof(*start) + setup_size + sample_size);
    start->profile = *profile;
    RSCache_ProfileToWire(&start->profile); /* the thread may be another module's */
    start->source = source;
    start->sample_id = sample_id;
    start->setup_id = setup_id;
    start->setup_size = setup_size;
    start->sample_size = sample_size;
    tail = (char*)(start + 1);
    if( setup_size > 0 )
        memcpy(tail, setup, (size_t)setup_size);
    if( sample_size > 0 )
        memcpy(tail + setup_size, sample, (size_t)sample_size);
    TaskWorker_Threaded_Open(io, client, kind, start, 0);
}

void
TaskWorker_SampleDecode_ClientDecode(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
        TaskWorker_Inline_Ask(client, TASKWORKER_SAMPLE_DECODE);
    else
        TaskWorker_Threaded_Send(io, client, TASKWORKER_SAMPLE_DECODE, NULL);
}

int
TaskWorker_SampleDecode_ClientStatus(struct TaskWorker_Client const* client)
{
    int op;
    int size;

    (void)TaskWorker_ClientReply(client, &op, &size);
    /* A thread lost: the client reads the bytes and opens again. */
    return op == TASKWORKER_REPLY_LOST ? TASKWORKER_SAMPLE_MISSING : op;
}

int
TaskWorker_SampleDecode_ClientTakeDecoded(
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult* out)
{
    int op;
    int size;
    void const* reply;
    int count;

    assert(out);
    if( TaskWorker_ClientImpl(client) == TASKWORKER_IMPL_INLINE )
    {
        assert(TaskWorker_SampleDecode_ClientStatus(client) == TASKWORKER_SAMPLE_DECODED);
        TaskWorker_Inline_SampleDecode_Take(client, out);
        return 0;
    }
    reply = TaskWorker_ClientReply(client, &op, &size);
    assert(op == TASKWORKER_SAMPLE_DECODED);
    assert(reply);
    assert(size >= (int)sizeof(out->head));
    memset(out, 0, sizeof(*out));
    memcpy(&out->head, reply, sizeof(out->head));
    assert(out->head.sample_count >= 0);
    assert(out->head.part_count >= 1);
    if( out->head.sample_count > 0 )
    {
        /* ASSET: the bank or the sound adopts or copies it. */
        out->samples = ToriMem_Alloc(ToriMem_Assets(), (size_t)out->head.sample_count * sizeof(int16_t));
        assert(out->samples);
    }
    count = TaskWorker_SampleDecode_PartSamples(&out->head, 0);
    assert(size == (int)sizeof(out->head) + (count > 0 ? count : 0) * (int)sizeof(int16_t));
    if( count > 0 )
        memcpy(out->samples, (char const*)reply + sizeof(out->head), (size_t)count * sizeof(int16_t));
    out->parts_taken = 1;
    return out->parts_taken < out->head.part_count;
}

void
TaskWorker_SampleDecode_ClientPart(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    struct TaskWorker_SampleDecodeResult const* out)
{
    int32_t* index;

    assert(out);
    assert(out->parts_taken >= 1);
    assert(out->parts_taken < out->head.part_count);
    /* Only a thread's answer comes in parts. */
    assert(TaskWorker_ClientImpl(client) != TASKWORKER_IMPL_INLINE);
    index = TaskWorker_Threaded_BlockNew((int)sizeof(*index));
    *index = out->parts_taken;
    TaskWorker_Threaded_Send(io, client, TASKWORKER_SAMPLE_PART, index);
}

int
TaskWorker_SampleDecode_ClientTakePart(
    struct TaskWorker_Client const* client,
    struct TaskWorker_SampleDecodeResult* out)
{
    int op;
    int size;
    void const* reply = TaskWorker_ClientReply(client, &op, &size);
    int count;

    assert(out);
    if( op == TASKWORKER_REPLY_LOST )
        return -1;
    assert(op == TASKWORKER_SAMPLE_PART_SAMPLES);
    assert(reply);
    assert(out->parts_taken < out->head.part_count);
    count = TaskWorker_SampleDecode_PartSamples(&out->head, out->parts_taken);
    assert(count > 0);
    assert(size == count * (int)sizeof(int16_t));
    (void)count;
    memcpy(out->samples + TaskWorker_SampleDecode_PartFirst(out->parts_taken), reply, (size_t)size);
    out->parts_taken++;
    return out->parts_taken < out->head.part_count;
}

void
TaskWorker_SampleDecode_ResultRelease(struct TaskWorker_SampleDecodeResult* out)
{
    assert(out);
    ToriMem_Free(ToriMem_Assets(), out->samples);
    memset(out, 0, sizeof(*out));
}
