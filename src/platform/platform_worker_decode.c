/*
 * The worker thread's IO channel: decompress a stored archive there. Both
 * ends: the game thread's sender (ToriPlatform_WorkerDecode_*, the IO
 * executor's) and the worker thread's server (ToriPlatform_WorkerDecodeServer_*,
 * the host's). See platform_worker_decode.h.
 *
 * The server reads through the worker IO harness's load executor
 * (platform_worker_io.h): the same read, reference-table check and
 * decompression a worker program's load tasks get, NOT_RESIDENT where the
 * store does not hold the group. Only the decoded bytes come back; the game
 * thread takes the archive's metadata from its own reference table.
 */
#include "platform/platform_worker_decode.h"

#include "asyncio.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_io.h"
#include "platform/platform_worker_thread.h"
#include "taskworker/taskworker.h"

#include <rscache.h>

#include "dat2disk.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What a block on the IO channel is (TaskWorker_Wire::what there). */
enum
{
    WORKER_IO_CONFIG = 1,     /* game -> worker: struct WorkerIOConfig */
    WORKER_IO_DECOMPRESS = 2, /* game -> worker: struct WorkerIOAsk */
    WORKER_IO_ANSWER = 3,     /* worker -> game: struct WorkerIOAnswer + the bytes */
};

struct WorkerIOConfig
{
    struct RSCache profile;
    char dir[512];
};

struct WorkerIOAsk
{
    uint32_t token;
    int32_t table;
    int32_t archive;
    int32_t pad;
};

struct WorkerIOAnswer
{
    uint32_t token;
    int32_t status;
    int32_t size;
    /* Microseconds the server spent on it, from taking it up to its answer
     * (its store read and decompression): the rest of the trip is the wait. */
    int32_t work_us;
};

/* ---- the game thread's end ------------------------------------------------ */

struct DecodeFlight
{
    uint32_t token;
    int table;
    int archive;
    uint64_t sent_us;
};

struct ToriPlatform_WorkerDecode
{
    struct ToriPlatform_WorkerThread* thread;
    struct WorkerIOConfig config;
    /* The thread start the far side was configured for (0: none yet). */
    uint32_t generation;
    uint32_t next_token;
    struct DecodeFlight* flight;
    int flight_count;
    int flight_cap;
    /* TORIRS_WORKER_DECODE=0: never send (the inline path only). */
    int off;
    /* TORIRS_WORKER_DECODE_TRACE=1: a line per answer. */
    int trace;
    struct ToriPlatform_WorkerDecodeStats stats;
};

struct ToriPlatform_WorkerDecode*
ToriPlatform_WorkerDecode_New(
    struct ToriPlatform_WorkerThread* thread,
    struct RSCache const* profile,
    char const* dir)
{
    struct ToriPlatform_WorkerDecode* decode;
    char const* env;

    assert(thread);
    assert(profile);
    /* The worker's executor reads tables by this profile's game. */
    assert(RSCache_ProfileIsIdentified(profile));
    assert(dir);
    decode = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*decode));
    assert(decode);
    decode->thread = thread;
    decode->config.profile = *profile;
    snprintf(decode->config.dir, sizeof(decode->config.dir), "%s", dir);
    decode->next_token = 1;
    env = getenv("TORIRS_WORKER_DECODE");
    decode->off = env && env[0] == '0';
    env = getenv("TORIRS_WORKER_DECODE_TRACE");
    decode->trace = env && env[0] == '1';
    return decode;
}

void
ToriPlatform_WorkerDecode_Free(struct ToriPlatform_WorkerDecode* decode)
{
    if( !decode )
        return;
    /* At exit commands may still be out; their items went with their tasks. */
    ToriMem_Free(ToriMem_Net(), decode->flight);
    ToriMem_Free(ToriMem_Net(), decode);
}

int
ToriPlatform_WorkerDecode_Could(
    struct ToriPlatform_WorkerDecode* decode,
    struct ToriRS_IOBatch const* io,
    struct ToriRS_IOItem const* item)
{
    struct ToriPlatform_WorkerThread* thread;

    assert(io);
    assert(item);
    assert(decode);
    if( decode->off )
        return 0;
    if( item->kind != TORIRS_IOK_CACHE || item->u.cache.flags != TORIRS_IO_CACHE_DAT2 || item->u.cache.keyed )
        return 0;
    thread = decode->thread;
    if( !ToriPlatform_WorkerThread_Allowed(thread) || ToriPlatform_WorkerThread_Lost(thread) ||
        ToriPlatform_WorkerThread_Budget(thread)->workers <= 0 )
        return 0;
    /* What the main queue is draining on is decompressed now -- unless its
     * reader took the thread's latency on (the boot's warm-up, behind the
     * loading bar); a batch that cannot say is served inline. */
    if( !io->needed_now )
        return 0;
    if( !item->u.cache.off_thread_ok && io->needed_now(io->needed_now_ud, item) )
        return 0;
    return 1;
}

static void
decode_post(
    struct ToriPlatform_WorkerDecode* decode,
    int what,
    void const* bytes,
    int size)
{
    struct TaskWorker_Wire* wire = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockCopy(bytes, size));

    wire->what = what;
    ToriPlatform_WorkerThread_Post(decode->thread, TORIPLATFORM_WORKER_CHANNEL_IO, wire);
}

uint32_t
ToriPlatform_WorkerDecode_Send(
    struct ToriPlatform_WorkerDecode* decode,
    int table,
    int archive)
{
    struct WorkerIOAsk ask;
    uint32_t generation = 0;

    assert(decode);
    assert(table >= 0);
    assert(archive >= 0);
    if( !ToriPlatform_WorkerThread_Worker(decode->thread, &generation) )
        return 0;
    /* A thread started since the server was configured (or never) has none. */
    if( generation != decode->generation )
    {
        decode->generation = generation;
        decode_post(decode, WORKER_IO_CONFIG, &decode->config, (int)sizeof(decode->config));
    }
    memset(&ask, 0, sizeof(ask));
    ask.token = decode->next_token++;
    if( decode->next_token == 0 )
        decode->next_token = 1;
    ask.table = table;
    ask.archive = archive;
    decode_post(decode, WORKER_IO_DECOMPRESS, &ask, (int)sizeof(ask));
    if( decode->flight_count == decode->flight_cap )
    {
        decode->flight_cap = decode->flight_cap ? decode->flight_cap * 2 : 16;
        decode->flight =
            ToriMem_Realloc(ToriMem_Net(), decode->flight, (size_t)decode->flight_cap * sizeof(*decode->flight));
        assert(decode->flight);
    }
    decode->flight[decode->flight_count].token = ask.token;
    decode->flight[decode->flight_count].table = table;
    decode->flight[decode->flight_count].archive = archive;
    decode->flight[decode->flight_count].sent_us = TaskWorker_NowUs();
    decode->flight_count++;
    decode->stats.sent++;
    return ask.token;
}

/* The flight entry for `token` taken out; its wait counted. */
static void
flight_end(
    struct ToriPlatform_WorkerDecode* decode,
    int at,
    int status,
    int size,
    uint64_t work_us)
{
    uint64_t const waited = TaskWorker_NowUs() - decode->flight[at].sent_us;
    uint64_t const queued = waited > work_us ? waited - work_us : 0;

    if( queued > decode->stats.queue_us_max )
        decode->stats.queue_us_max = queued;
    if( decode->trace )
        fprintf(stderr, "worker_decode: %d/%d status=%d bytes=%d waited=%.2fms work=%.2fms\n", decode->flight[at].table,
            decode->flight[at].archive, status, size, (double)waited / 1000.0, (double)work_us / 1000.0);
    decode->stats.wait_us_total += waited;
    if( waited > decode->stats.wait_us_max )
        decode->stats.wait_us_max = waited;
    decode->flight[at] = decode->flight[--decode->flight_count];
}

int
ToriPlatform_WorkerDecode_Take(
    struct ToriPlatform_WorkerDecode* decode,
    struct ToriPlatform_WorkerDecodeResult* out)
{
    struct TaskWorker_Wire* wire;
    struct WorkerIOAnswer const* answer;
    int at;

    assert(decode);
    assert(out);
    memset(out, 0, sizeof(*out));
    if( decode->flight_count == 0 )
        return 0;
    /* The thread died: what was out will not come. */
    if( ToriPlatform_WorkerThread_State(decode->thread) == PLATFORM_WORKER_DEAD )
    {
        out->token = decode->flight[0].token;
        out->status = TORIPLATFORM_WORKER_DECODE_LOST;
        flight_end(decode, 0, out->status, 0, 0);
        decode->stats.lost++;
        return 1;
    }
    wire = ToriPlatform_WorkerThread_Take(decode->thread, TORIPLATFORM_WORKER_CHANNEL_IO);
    if( !wire )
        return 0;
    /* The only thing the server sends. */
    assert(wire->what == WORKER_IO_ANSWER);
    assert(wire->size >= (int)sizeof(*answer));
    answer = TaskWorker_Threaded_WireBlock(wire);
    for( at = 0; at < decode->flight_count; at++ )
        if( decode->flight[at].token == answer->token )
            break;
    assert(at < decode->flight_count && "an answer for a command that was not sent");
    out->token = answer->token;
    out->status = answer->status;
    if( answer->status == TORIPLATFORM_WORKER_DECODE_OK )
    {
        assert(wire->size == (int)sizeof(*answer) + answer->size);
        out->size = answer->size;
        /* lib:rscache: the archive the executor makes takes it as its data. */
        out->bytes = RSCACHE_MALLOC(answer->size > 0 ? (size_t)answer->size : 1);
        assert(out->bytes);
        memcpy(out->bytes, (char const*)(answer + 1), (size_t)answer->size);
        decode->stats.decoded++;
        decode->stats.bytes_back += (uint64_t)answer->size;
    }
    else if( answer->status == TORIPLATFORM_WORKER_DECODE_NOT_RESIDENT )
        decode->stats.not_resident++;
    else
        decode->stats.failed++;
    flight_end(decode, at, out->status, out->size, (uint64_t)(answer->work_us > 0 ? answer->work_us : 0));
    TaskWorker_Threaded_WireFree(wire);
    return 1;
}

int
ToriPlatform_WorkerDecode_InFlight(struct ToriPlatform_WorkerDecode const* decode)
{
    assert(decode);
    return decode->flight_count;
}

struct ToriPlatform_WorkerDecodeStats
ToriPlatform_WorkerDecode_Stats(struct ToriPlatform_WorkerDecode const* decode)
{
    assert(decode);
    return decode->stats;
}

void
ToriPlatform_WorkerDecode_Report(
    struct ToriPlatform_WorkerDecode const* decode,
    char const* when)
{
    struct ToriPlatform_WorkerDecodeStats const* st;

    assert(decode);
    assert(when);
    st = &decode->stats;
    fprintf(stderr,
        "worker_decode: %s: sent %u decoded %u not_resident %u failed %u lost %u; %.2f MB back; wait max %.2f ms "
        "(queued at most %.2f ms) mean %.2f ms\n",
        when, st->sent, st->decoded, st->not_resident, st->failed, st->lost, (double)st->bytes_back / 1048576.0,
        (double)st->wait_us_max / 1000.0, (double)st->queue_us_max / 1000.0,
        st->sent ? (double)st->wait_us_total / 1000.0 / (double)(st->decoded + st->not_resident + st->failed + st->lost)
                 : 0.0);
}

/* ---- the worker thread's end ---------------------------------------------- */

struct ServerCommand
{
    uint32_t token;
    int table;
    int archive;
};

struct ToriPlatform_WorkerDecodeServer
{
    int configured;
    struct WorkerIOConfig config;
    struct ToriPlatform_WorkerIOExec* exec;
    /* Commands not started, in order. */
    struct ServerCommand* queue;
    int queue_head;
    int queue_count;
    int queue_cap;
    /* The one command being served, its read's item and batch. */
    int busy;
    struct ServerCommand current;
    uint64_t current_t0;
    struct ToriRS_IOItem item;
    struct ToriRS_IOItem* active[1];
    struct ToriRS_IOBatch batch;
    /* Answers not taken. */
    struct TaskWorker_Wire** replies;
    int reply_head;
    int reply_count;
    int reply_cap;
};

struct ToriPlatform_WorkerDecodeServer*
ToriPlatform_WorkerDecodeServer_New(void)
{
    struct ToriPlatform_WorkerDecodeServer* server = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*server));

    assert(server);
    return server;
}

void
ToriPlatform_WorkerDecodeServer_Free(struct ToriPlatform_WorkerDecodeServer* server)
{
    if( !server )
        return;
    /* A read still out lands nowhere once the executor is gone: a thread
     * stopped mid-command drops it (its store reads are the module's). */
    if( server->exec && ToriPlatform_WorkerIOExec_InFlight(server->exec) == 0 )
        ToriPlatform_WorkerIOExec_Free(server->exec);
    for( int i = 0; i < server->reply_count; i++ )
        TaskWorker_Threaded_WireFree(server->replies[server->reply_head + i]);
    ToriMem_Free(ToriMem_Assets(), server->replies);
    ToriMem_Free(ToriMem_Assets(), server->queue);
    ToriMem_Free(ToriMem_Assets(), server);
}

static void
server_reply(
    struct ToriPlatform_WorkerDecodeServer* server,
    struct TaskWorker_Wire* wire)
{
    if( server->reply_head + server->reply_count == server->reply_cap )
    {
        if( server->reply_head > 0 )
        {
            memmove(server->replies, server->replies + server->reply_head,
                (size_t)server->reply_count * sizeof(*server->replies));
            server->reply_head = 0;
        }
        if( server->reply_count == server->reply_cap )
        {
            server->reply_cap = server->reply_cap ? server->reply_cap * 2 : 8;
            server->replies =
                ToriMem_Realloc(ToriMem_Assets(), server->replies, (size_t)server->reply_cap * sizeof(*server->replies));
            assert(server->replies);
        }
    }
    server->replies[server->reply_head + server->reply_count++] = wire;
}

static void
server_answer(
    struct ToriPlatform_WorkerDecodeServer* server,
    uint32_t token,
    int status,
    char const* bytes,
    int size)
{
    uint64_t const work_us = TaskWorker_NowUs() - server->current_t0;
    struct WorkerIOAnswer* answer;
    struct TaskWorker_Wire* wire;

    if( status != TORIPLATFORM_WORKER_DECODE_OK )
        size = 0;
    answer = TaskWorker_Threaded_BlockNew((int)sizeof(*answer) + size);
    answer->token = token;
    answer->status = status;
    answer->size = size;
    answer->work_us = work_us > INT32_MAX ? INT32_MAX : (int32_t)work_us;
    if( size > 0 )
        memcpy(answer + 1, bytes, (size_t)size);
    wire = TaskWorker_Threaded_BlockWire(answer);
    wire->what = WORKER_IO_ANSWER;
    wire->channel = TORIPLATFORM_WORKER_CHANNEL_IO;
    server_reply(server, wire);
}

void
ToriPlatform_WorkerDecodeServer_Message(
    struct ToriPlatform_WorkerDecodeServer* server,
    struct TaskWorker_Wire* wire)
{
    void const* payload;

    assert(server);
    assert(wire);
    assert(wire->channel == TORIPLATFORM_WORKER_CHANNEL_IO);
    payload = TaskWorker_Threaded_WireBlock(wire);
    if( wire->what == WORKER_IO_CONFIG )
    {
        assert(wire->size == (int)sizeof(struct WorkerIOConfig));
        /* Sent once per thread start, before any command. */
        assert(!server->busy);
        memcpy(&server->config, payload, sizeof(server->config));
        server->config.dir[sizeof(server->config.dir) - 1] = '\0';
        server->configured = 1;
        ToriPlatform_WorkerIOExec_Free(server->exec);
        server->exec = ToriPlatform_WorkerIOExec_New(server->config.dir, &server->config.profile);
    }
    else
    {
        struct WorkerIOAsk ask;

        assert(wire->what == WORKER_IO_DECOMPRESS);
        assert(wire->size == (int)sizeof(ask));
        memcpy(&ask, payload, sizeof(ask));
        if( server->queue_head + server->queue_count == server->queue_cap )
        {
            if( server->queue_head > 0 )
            {
                memmove(server->queue, server->queue + server->queue_head,
                    (size_t)server->queue_count * sizeof(*server->queue));
                server->queue_head = 0;
            }
            if( server->queue_count == server->queue_cap )
            {
                server->queue_cap = server->queue_cap ? server->queue_cap * 2 : 16;
                server->queue =
                    ToriMem_Realloc(ToriMem_Assets(), server->queue, (size_t)server->queue_cap * sizeof(*server->queue));
                assert(server->queue);
            }
        }
        server->queue[server->queue_head + server->queue_count].token = ask.token;
        server->queue[server->queue_head + server->queue_count].table = ask.table;
        server->queue[server->queue_head + server->queue_count].archive = ask.archive;
        server->queue_count++;
    }
    TaskWorker_Threaded_WireFree(wire);
}

/* The current command's read has landed: answer it, and keep nothing. */
static void
server_finish(struct ToriPlatform_WorkerDecodeServer* server)
{
    struct ToriRS_IOItem* item = &server->item;
    struct RSCache_Dat2DiskArchive* archive = item->data;

    if( item->error_code == 0 && archive )
        server_answer(server, server->current.token, TORIPLATFORM_WORKER_DECODE_OK, archive->data, archive->data_size);
    else if( item->error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        server_answer(server, server->current.token, TORIPLATFORM_WORKER_DECODE_NOT_RESIDENT, NULL, 0);
    else
    {
        /* Not a missing group (NOT_RESIDENT): the store's bytes or its
         * listing disagree with what the game thread asked for. Said once
         * here; the game thread decodes its own bytes. */
        fprintf(stderr, "worker_decode: the worker could not decompress table %d group %d (error %d); decoded on the game thread\n",
            server->current.table, server->current.archive, item->error_code);
        server_answer(server, server->current.token, TORIPLATFORM_WORKER_DECODE_FAILED, NULL, 0);
    }
    if( archive )
        RSCache_Dat2DiskArchiveFree(archive);
    memset(item, 0, sizeof(*item));
    /* The executor shares the archives it answered (its recent list): this
     * channel holds nothing between commands. */
    ToriPlatform_WorkerIOExec_Forget(server->exec);
    server->busy = 0;
}

int
ToriPlatform_WorkerDecodeServer_Turn(
    struct ToriPlatform_WorkerDecodeServer* server,
    uint64_t slice_us)
{
    uint64_t const t0 = TaskWorker_NowUs();

    assert(server);
    for( ;; )
    {
        if( server->busy )
        {
            /* Its read is still out (the browser's store): its landing asks
             * for the next turn. */
            if( server->item.pending )
                return 0;
            server_finish(server);
        }
        if( server->queue_count == 0 )
            return 0;
        if( TaskWorker_NowUs() - t0 >= slice_us )
            return 1;
        /* CONFIG always comes first on a thread's channel. */
        assert(server->configured);
        server->current = server->queue[server->queue_head++];
        server->queue_count--;
        if( server->queue_count == 0 )
            server->queue_head = 0;
        memset(&server->item, 0, sizeof(server->item));
        server->item.kind = TORIRS_IOK_CACHE;
        server->item.u.cache.epoch = 0;
        server->item.u.cache.table_id = server->current.table;
        server->item.u.cache.archive_id = server->current.archive;
        server->item.u.cache.flags = TORIRS_IO_CACHE_DAT2;
        server->active[0] = &server->item;
        memset(&server->batch, 0, sizeof(server->batch));
        server->batch.active = server->active;
        server->batch.active_count = 1;
        server->batch.active_capacity = 1;
        server->busy = 1;
        server->current_t0 = TaskWorker_NowUs();
        ToriPlatform_WorkerIOExec_Process(server->exec, &server->batch);
        server->batch.active_count = 0;
    }
}

struct TaskWorker_Wire*
ToriPlatform_WorkerDecodeServer_TakeReply(struct ToriPlatform_WorkerDecodeServer* server)
{
    struct TaskWorker_Wire* wire;

    assert(server);
    if( server->reply_count == 0 )
        return NULL;
    wire = server->replies[server->reply_head++];
    server->reply_count--;
    if( server->reply_count == 0 )
        server->reply_head = 0;
    return wire;
}

/* ---- the IO subsystem's row on the platform's worker thread ----------------- */

static void*
decode_subsystem_start(void)
{
    return ToriPlatform_WorkerDecodeServer_New();
}

static void
decode_subsystem_stop(void* state)
{
    ToriPlatform_WorkerDecodeServer_Free(state);
}

static void
decode_subsystem_message(
    void* state,
    struct TaskWorker_Wire* wire)
{
    ToriPlatform_WorkerDecodeServer_Message(state, wire);
}

static int
decode_subsystem_turn(
    void* state,
    uint64_t slice_us)
{
    return ToriPlatform_WorkerDecodeServer_Turn(state, slice_us);
}

static struct TaskWorker_Wire*
decode_subsystem_take_reply(void* state)
{
    return ToriPlatform_WorkerDecodeServer_TakeReply(state);
}

/* THE IO SUBSYSTEM (platform/platform_worker.h): the platform's own commands
 * on its worker thread, beside the task subsystem and not through it. Its
 * blocks are the IO executor's (ToriPlatform_WorkerDecode_*), on
 * TORIPLATFORM_WORKER_CHANNEL_IO. */
struct ToriPlatform_WorkerSubsystem const ToriPlatform_WorkerDecode_Subsystem = {
    .name = "io",
    .channel = TORIPLATFORM_WORKER_CHANNEL_IO,
    .start = decode_subsystem_start,
    .stop = decode_subsystem_stop,
    .message = decode_subsystem_message,
    .turn = decode_subsystem_turn,
    .take_reply = decode_subsystem_take_reply,
};
