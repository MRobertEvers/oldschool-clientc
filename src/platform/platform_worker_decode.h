#ifndef PLATFORM_WORKER_DECODE_H
#define PLATFORM_WORKER_DECODE_H

/*
 * THE WORKER THREAD'S IO CHANNEL: decompress a stored archive there.
 *
 * The first platform command on the worker thread (platform_worker_thread.h,
 * channel TORIPLATFORM_WORKER_CHANNEL_IO). No task, pair or client is in it:
 * the game thread's IO executor (platform_x_io.c, platform_web_io.js) is the
 * only sender, and the load tasks do not know.
 *
 *   game thread                              worker thread
 *   executor: a dat2 read misses its
 *   decoded-archive LRU, and
 *   ToriPlatform_WorkerDecode_Wanted ->
 *   ToriPlatform_WorkerDecode_Send     -->   ToriPlatform_WorkerDecodeServer:
 *     (table, group; the item pending)       reads the PERSISTED container
 *                                            itself (the worker IO harness's
 *                                            load executor), decompresses it
 *   executor's pump:                   <--   the decoded bytes, or NOT
 *   ToriPlatform_WorkerDecode_Take             RESIDENT / failed
 *     -> the archive (metadata from the
 *        game thread's own reference
 *        table), into the LRU, the item
 *        answered.
 *
 * WHEN A READ GOES TO THE THREAD (ToriPlatform_WorkerDecode_Could, then the
 * size), all of:
 *   - a worker thread can be had, the run is not frame-locked, and it has
 *     not died this session;
 *   - a plain dat2 group (not a keyed map square, not dat1);
 *   - its stored container is at least TORIPLATFORM_WORKER_DECODE_MIN_BYTES
 *     (below that the decompression is well under a millisecond and the
 *     round trip is not worth it);
 *   - the MAIN queue is not draining on it: its batch says so
 *     (ToriRS_IOBatch::needed_now -- the App's: the parked main-queue head's
 *     wait does not reach the item's task), or its reader took the thread's
 *     latency on (IOItem_Cache::off_thread_ok: the boot's config warm-up,
 *     behind the loading bar). A batch without the question (the main
 *     queue's own, a test's) never sends.
 *   - the store the worker reads HOLDS it now: natively a write lands before
 *     it returns; in the browser a group the page fetched this session is in
 *     the database only once its batched write has committed
 *     (torirs_hostio.js groupLanded), and until then the page decompresses
 *     it (the worker would answer NOT_RESIDENT: measured, three answers in
 *     ten sessions, each a group first fetched moments before).
 * Otherwise the executor decompresses inline, exactly as before this
 * existed. An answer other than the decoded bytes -- NOT RESIDENT (not in the
 * store yet: a group fetched this session whose write has not landed),
 * failed, or the thread lost -- is decompressed inline then, from the bytes
 * the executor has, so the result is the same archive either way.
 *
 * The thread's cap covers this channel too: a command holds one container
 * and its decoded bytes while it runs, and nothing after its answer.
 */

#include <stdint.h>

struct RSCache;
struct ToriPlatform_WorkerThread;
struct ToriRS_IOBatch;
struct ToriRS_IOItem;
struct TaskWorker_Wire;

/* The smallest stored container sent to the thread. */
#define TORIPLATFORM_WORKER_DECODE_MIN_BYTES (64 * 1024)

/* Answers (ToriPlatform_WorkerDecodeResult::status). */
#define TORIPLATFORM_WORKER_DECODE_OK 0
#define TORIPLATFORM_WORKER_DECODE_FAILED (-1)
/* = TORIRS_IO_ERR_NOT_RESIDENT */
#define TORIPLATFORM_WORKER_DECODE_NOT_RESIDENT (-404)
/* The thread died (or was stopped) with the command out. */
#define TORIPLATFORM_WORKER_DECODE_LOST (-9)

/* ---- the game thread's end ---------------------------------------------- */

struct ToriPlatform_WorkerDecode;

struct ToriPlatform_WorkerDecodeResult
{
    uint32_t token;
    int status;
    /* OK: the decoded bytes (RSCACHE_MALLOC'd, taken) and their size. */
    char* bytes;
    int size;
};

struct ToriPlatform_WorkerDecodeStats
{
    uint32_t sent;
    uint32_t decoded;
    uint32_t not_resident;
    uint32_t failed;
    uint32_t lost;
    uint64_t bytes_back;
    /* From the send to the answer taken, microseconds. */
    uint64_t wait_us_max;
    uint64_t wait_us_total;
    /* Of a wait, the most that was not the server's own work: in the
     * mailbox, behind the other subsystem's turn, and back. */
    uint64_t queue_us_max;
};

/* The IO channel of `thread` for a cache of `profile` stored at `dir`
 * (natively the cache directory; the browser's store is the worker
 * module's, and `dir` is a label). */
struct ToriPlatform_WorkerDecode*
ToriPlatform_WorkerDecode_New(
    struct ToriPlatform_WorkerThread* thread,
    struct RSCache const* profile,
    char const* dir);

/* Free it (the thread is the platform's: it stays). Accepts NULL. */
void
ToriPlatform_WorkerDecode_Free(struct ToriPlatform_WorkerDecode* decode);

/* Could the read of `item` (a CACHE item of `io`) go to the thread -- every
 * part of the rule above but the size, which the executor knows only once
 * it holds the container (it sends one of TORIPLATFORM_WORKER_DECODE_MIN_BYTES
 * or more)? `decode` may be NULL (no thread given: no). */
int
ToriPlatform_WorkerDecode_Could(
    struct ToriPlatform_WorkerDecode* decode,
    struct ToriRS_IOBatch const* io,
    struct ToriRS_IOItem const* item);

/* Send logical dat2 table `table`, group `archive` to the thread: a token
 * (never 0) its answer will carry, or 0 when no thread could be had
 * (decompress inline). */
uint32_t
ToriPlatform_WorkerDecode_Send(
    struct ToriPlatform_WorkerDecode* decode,
    int table,
    int archive);

/* One answer, or 0. A command whose thread died answers LOST. */
int
ToriPlatform_WorkerDecode_Take(
    struct ToriPlatform_WorkerDecode* decode,
    struct ToriPlatform_WorkerDecodeResult* out);

/* Commands sent and not yet taken. */
int
ToriPlatform_WorkerDecode_InFlight(struct ToriPlatform_WorkerDecode const* decode);

struct ToriPlatform_WorkerDecodeStats
ToriPlatform_WorkerDecode_Stats(struct ToriPlatform_WorkerDecode const* decode);

/* One `worker_decode: <when>: ...` line of the counters on stderr. */
void
ToriPlatform_WorkerDecode_Report(
    struct ToriPlatform_WorkerDecode const* decode,
    char const* when);

/* ---- the worker thread's end (platform_worker_host.c) ---------------------- */

struct ToriPlatform_WorkerDecodeServer;

struct ToriPlatform_WorkerDecodeServer*
ToriPlatform_WorkerDecodeServer_New(void);

void
ToriPlatform_WorkerDecodeServer_Free(struct ToriPlatform_WorkerDecodeServer* server);

/* A block on the IO channel. MOVES it. */
void
ToriPlatform_WorkerDecodeServer_Message(
    struct ToriPlatform_WorkerDecodeServer* server,
    struct TaskWorker_Wire* wire);

/* Serve what is ready, one command at a time, for at most `slice_us`.
 * 1 when a command can still be served now (not waiting on a read). */
int
ToriPlatform_WorkerDecodeServer_Turn(
    struct ToriPlatform_WorkerDecodeServer* server,
    uint64_t slice_us);

/* An answer to send back, or NULL. */
struct TaskWorker_Wire*
ToriPlatform_WorkerDecodeServer_TakeReply(struct ToriPlatform_WorkerDecodeServer* server);

#endif
