#ifndef TASKWORKER_TASKWORKER_H
#define TASKWORKER_TASKWORKER_H

/*
 * WORK THAT MAY RUN ON A WORKER THREAD: the Task_X / TaskWorker_X pair.
 *
 * A job that may leave the game thread is written as two tasks that talk:
 *
 *   the CLIENT   an ordinary task (a loader, a continuation). It may touch
 *                the provider, the world, the App and the network. It opens
 *                a conversation with a worker half, sends it messages one at
 *                a time and awaits each reply (TASKWORKER_CLIENT_AWAIT), then
 *                installs what came back.
 *   the WORKER   TaskWorker_X: a protothread that touches nothing but its own
 *   HALF         state, the bytes it is sent, and the PERSISTED store (the
 *                cache as written to disk or to the browser's database; never
 *                the network). It speaks only when spoken to: one message in,
 *                one reply out. It never sends first and never waits for the
 *                game thread.
 *
 * Every message and every reply is serialized bytes, in every placement, so
 * the one code path is the one tested everywhere:
 *
 *   INLINE   the worker half runs on the game thread as the client's awaited
 *            child, in the client's own pass: time-sliced with it when the
 *            client is detached (its queue gives a slice), unsliced when it
 *            is attached (its queue drains). Its store reads go through the
 *            game thread's own read-only store.
 *   THREAD   a worker thread hosts it: a native thread, or a Web Worker with
 *            its own WebAssembly instance and memory. Messages cross as
 *            blocks (moved natively; copied out, transferred as an
 *            ArrayBuffer and copied in, in the browser).
 *
 * WHERE IT RUNS is decided once, at the open, by the service the client's
 * batch names (ToriRS_IOBatch::workers), and nowhere else:
 *
 *   THREAD   only if the client is DETACHED (Task_Detached: on the deferred
 *            queue), the run is not frame-locked (the App says so every pump:
 *            TaskWorker_ServicePump), the platform gave a worker
 *            (platform/platform_worker.h) and no worker has died this
 *            session. An ATTACHED client -- something on the main queue awaits
 *            it -- cannot get a thread: the open does not offer one.
 *   INLINE   everything else.
 *
 * A worker that runs out of memory dies (rscache and every half allocate
 * through ToriMem, which aborts rather than return NULL): that is a worker
 * LOST, and its clients run inline. Admission is in total: the open
 * conversations' peak_bytes never exceed the worker's heap.
 *
 * THE PLACEMENT IS FIXED AT THE OPEN. A task never moves between queues, so a
 * detached client stays detached: its thread conversation runs until its
 * reply arrives, it is closed (a freed or cancelled client: the reply is
 * dropped when it lands), or the worker is lost. Something that needs the
 * same work NOW (an audio deadline: CacheProvider_SoundRenderFinish) asks
 * again as an attached asker, in a conversation of its own, inline; the
 * thread's answer, when it comes, finds the work done and is discarded.
 * There is no message to hurry or recall work.
 *
 * A thread conversation goes inline in exactly two cases: its worker is lost
 * (it died, or was refused), or the run becomes frame-locked (a party host
 * locking: TaskWorker_ServicePump with threads not allowed). The client
 * starts again inline from the start bytes it kept, as the pair's
 * declaration says (TaskWorker_Restart, below), and the thread's reply, if
 * any comes, is dropped.
 *
 * One message out per client: a send while one is out asserts. A client that
 * is freed or cancelled closes its conversation (TaskWorker_ClientClose, in
 * its deallocator); a reply already on its way is dropped when it lands.
 *
 * WRITING A PAIR touches its own files and one line of
 * taskworker_kinds.h:
 *   - its message ops and reply layouts (plain structs, no pointers);
 *   - TaskWorker_X_ClientY(io, client, ...): serialize, TaskWorker_ClientSend;
 *     and a typed reader for each reply;
 *   - the worker half: a task whose struct starts with
 *     `struct TaskWorker_Half half;`, made from its start bytes by its type
 *     row's `create`, written with TASKWORKER_AWAIT_MESSAGE, TaskWorker_Reply,
 *     TASKWORKER_STORE_READ and PT_TASK_YIELD_IF_SPENT -- and nothing that
 *     parks (no trigger, count or cycle: a worker thread has no trigger
 *     layer), and no game IO item.
 *
 * The test is game/test/taskworker_test.c (make test-taskworker).
 */

#include "asyncio.h"
#include "taskworker/taskworker_kinds.h"

#include <stddef.h>
#include <stdint.h>

/* ---- the pairs ------------------------------------------------------------ */

enum TaskWorker_Kind
{
    TASKWORKER_KIND_NONE = 0,
#define TASKWORKER_KIND(upper, camel) TASKWORKER_KIND_##upper,
    TASKWORKER_KINDS
#undef TASKWORKER_KIND
        TASKWORKER_KIND_COUNT
};

struct TaskWorker_Inbox;

/*
 * WHAT A RESTART REPLAYS. A conversation that started on a thread restarts
 * inline when its worker is lost or the run locks, in a FRESH worker half. What that half must be given to answer as the lost one would
 * have is the pair's declaration, and each is made true by the infrastructure
 * rather than promised:
 *
 *   TASKWORKER_STATELESS  every message is answered by a fresh half, in every
 *                         placement (inline the client makes one per send; a
 *                         worker program replaces the half before each SEND).
 *                         A half cannot carry state from one message to the
 *                         next because it never sees two, so a restart gives
 *                         the fresh half the message out and nothing else.
 *                         The sound render is one.
 *   TASKWORKER_STATEFUL   one half answers the whole conversation and may
 *                         keep state between messages. The client keeps every
 *                         message it sent since the open, and a restart
 *                         REPLAYS them into the fresh half before the message
 *                         out; replies to replayed messages are discarded.
 *                         The half's state after a message must follow from
 *                         its start bytes and the messages (and the store,
 *                         which only grows): a replayed message must get a
 *                         reply with the op it got the first time, and the
 *                         half must not end during the replay -- both
 *                         asserted. The log is bounded: at most
 *                         TASKWORKER_REPLAY_MESSAGES_MAX messages and
 *                         TASKWORKER_REPLAY_BYTES_MAX bytes since the open,
 *                         asserted at the send (send ids and small requests;
 *                         large data belongs in replies, which are not kept).
 */
enum TaskWorker_Restart
{
    TASKWORKER_STATELESS = 1,
    TASKWORKER_STATEFUL,
};

#define TASKWORKER_REPLAY_MESSAGES_MAX 64
#define TASKWORKER_REPLAY_BYTES_MAX (64 * 1024)

/* One row per pair (TaskWorker_<Camel>_Type, defined in the pair's .c). */
struct TaskWorker_Type
{
    char const* name;
    /* enum TaskWorker_Restart: what a restart replays (above). */
    int conversation;
    /* Worst-case live bytes of one worker half: what a worker must have room
     * for (platform/platform_worker.h's heap). */
    size_t peak_bytes;
    /* Make the worker half from its start bytes, which are borrowed: copy
     * what it keeps. Returns its task, and its inbox in *inbox_out. Runs on
     * the thread that will run the half. */
    struct ToriRS_Task* (*create)(void const* start, int start_size, struct TaskWorker_Inbox** inbox_out);
    /* Build whatever static tables its half reads lazily, on the game thread
     * before a worker thread starts (TaskWorker_PrepareStatics). NULL: none. */
    void (*prepare)(void);
};

/* The row for `kind` (asserts it is one). */
struct TaskWorker_Type const*
TaskWorker_TypeOf(int kind);

/* ---- blocks: every message, reply and start --------------------------------- */

/*
 * The header in front of every block. A block is handed around as a pointer
 * to its payload; the header rides in front so a block crosses a thread or the
 * browser's postMessage as the one allocation it is, with no second copy to
 * frame it. Plain integers: both sides are one build.
 */
struct TaskWorker_Wire
{
    int32_t what;         /* enum TaskWorker_WireWhat */
    uint32_t conversation;
    int32_t code;         /* OPEN: the kind; SEND, REPLY: the op */
    int32_t flags;        /* REPLY: TASKWORKER_REPLY_CLOSED */
    int32_t size;         /* payload bytes after the header */
    int32_t reserved;     /* keeps the payload 8-aligned */
};

enum TaskWorker_WireWhat
{
    TASKWORKER_WIRE_NONE = 0,
    /* game thread -> worker */
    TASKWORKER_WIRE_CONFIG, /* payload: struct TaskWorker_StoreConfig */
    TASKWORKER_WIRE_OPEN,   /* payload: the start bytes */
    TASKWORKER_WIRE_SEND,   /* payload: the message */
    TASKWORKER_WIRE_CLOSE,  /* no payload; only ever sent with no message out */
    /* worker -> game thread */
    TASKWORKER_WIRE_REPLY,  /* payload: the reply */
};

/* The worker half ended with this reply: the conversation is over. */
#define TASKWORKER_REPLY_CLOSED 1

/* A new block of `size` payload bytes (0 allowed), header zeroed. Never NULL. */
void*
TaskWorker_Threaded_BlockNew(int size);

/* A new block holding a copy of `bytes`. */
void*
TaskWorker_Threaded_BlockCopy(
    void const* bytes,
    int size);

/* Free a block (NULL accepted). */
void
TaskWorker_Threaded_BlockFree(void* block);

/* Its payload size. */
int
TaskWorker_Threaded_BlockSize(void const* block);

/* Its header, and back. */
struct TaskWorker_Wire*
TaskWorker_Threaded_BlockWire(void* block);
void*
TaskWorker_Threaded_WireBlock(struct TaskWorker_Wire* wire);

/* A wire block of `size` bytes in all (header included), for a platform that
 * received one as bytes (the browser's copy in). Returns the header. */
struct TaskWorker_Wire*
TaskWorker_Threaded_WireNew(int size);

/* ---- the persisted store ---------------------------------------------------- */

/*
 * What a worker's store reads from: the cache as the game thread persisted
 * it. A plain struct: it is sent to a worker as the CONFIG message.
 *
 *   native   `dir`, the dat2 cache directory (main_file_cache.dat2/.idxN),
 *            opened read-only by the worker's own handles.
 *   browser  the page's IndexedDB "groups" store; the database name and the
 *            cache's generation key are given to the worker by the page that
 *            starts it (`dir` unused).
 */
struct TaskWorker_StoreConfig
{
    /* RSCACHE_EPOCH_DAT2, or 0: no store (every read answers "not stored"). */
    int epoch;
    char dir[512];
};

/* A read of one stored container, as the store holds it (compression byte,
 * lengths, payload: what an idx record addresses). */
struct TaskWorker_StoreRead
{
    int state; /* TASKWORKER_READ_* */
    uint32_t id;
    /* DONE: the container (a block, the half's until TaskWorker_StoreRelease
     * or its next read), or NULL: not stored. */
    void* bytes;
};

#define TASKWORKER_READ_NONE 0
#define TASKWORKER_READ_PENDING 1
#define TASKWORKER_READ_DONE 2

/* ---- the worker half -------------------------------------------------------- */

struct TaskWorker_Program;

/*
 * A worker half's mailbox, in its own struct: the message it is answering and
 * the reply it gave. Written by the placement that hosts it (the client's
 * await, inline; the worker program, on a thread) and by the half.
 */
struct TaskWorker_Inbox
{
    /* Whose store and memo the half reads (the game thread's, inline). */
    struct TaskWorker_Program* program;
    /* The message in hand: borrowed from the placement until it is replied
     * to. */
    int has_message;
    int op;
    void const* message;
    int message_size;
    /* Parked at TASKWORKER_AWAIT_MESSAGE. */
    int awaiting;
    /* The half has taken the message in hand (past its await). */
    int in_hand;
    /* The reply to the message in hand (TaskWorker_Reply), until the
     * placement takes it. */
    int replied;
    int reply_op;
    void* reply;
    /* Its persisted reads: asked together (TaskWorker_StoreAsk), awaited
     * together (TASKWORKER_STORE_AWAIT), released together. */
    struct TaskWorker_StoreRead* reads;
    int read_count;
    int read_cap;
    /* How many of them have not landed. */
    int reads_pending;
    /* Inline only: the trigger the client waits on while reads are pending,
     * fired when the last lands (NULL on a thread, where the program polls). */
    struct ToriRS_Trigger* read_wake;
};

/* The head of every worker half's struct. */
struct TaskWorker_Half
{
    struct ToriRS_Task task;
    struct TaskWorker_Inbox inbox;
};

/*
 * Wait for the next message. Asserts the last one was replied to: a worker
 * speaks once per message. A suspension point (no park: the placement sees
 * `awaiting` and does not run it until a message is in hand).
 */
#define TASKWORKER_AWAIT_MESSAGE(pt, inbox)                                                        \
    do                                                                                             \
    {                                                                                              \
        assert(!(inbox)->in_hand || (inbox)->replied);                                             \
        (inbox)->awaiting = 1;                                                                     \
        while( !(inbox)->has_message || (inbox)->replied )                                         \
            PT_YIELD(pt);                                                                          \
        (inbox)->awaiting = 0;                                                                     \
        (inbox)->in_hand = 1;                                                                      \
    } while( 0 )

/* The message in hand: its op, and its bytes (borrowed until the reply). */
int
TaskWorker_MessageOp(struct TaskWorker_Inbox const* inbox);
void const*
TaskWorker_Message(
    struct TaskWorker_Inbox const* inbox,
    int* size);

/* Reply to the message in hand. MOVES `block` (a TaskWorker_Threaded_BlockNew block,
 * or NULL for an empty reply). Never waits. Once per message. */
void
TaskWorker_Reply(
    struct TaskWorker_Inbox* inbox,
    int op,
    void* block);

/*
 * THE PERSISTED STORE, as a half reads it: ask for as many containers as it
 * needs, then await them together. A container is (table: an on-disk table
 * id, 255 for the reference tables; archive; flags: the store's space, 0 for
 * dat2), as the store holds it (compression byte, lengths, payload). The
 * store only: never the network.
 *
 * Asking many at once is how a half lets the platform's harness read them in
 * one go (platform/platform_worker_io.h: the browser's harness POOLS every
 * read asked before it next yields into one IndexedDB transaction; a disk
 * answers each at once from files it keeps open). A half that needs one
 * answer before it knows the next asks one.
 *
 *   int slot = TaskWorker_StoreAsk(inbox, table, archive, 0);  (any number)
 *   TASKWORKER_STORE_AWAIT(pt, inbox);   a suspension point while any is out
 *   bytes = TaskWorker_StoreBytesAt(inbox, slot, &size);  NULL: not stored
 *   TaskWorker_StoreRelease(inbox);      every slot, before the next asks
 */
int
TaskWorker_StoreAsk(
    struct TaskWorker_Inbox* inbox,
    int table,
    int archive,
    int flags);

#define TASKWORKER_STORE_AWAIT(pt, inbox)                                                          \
    do                                                                                             \
    {                                                                                              \
        while( (inbox)->reads_pending > 0 )                                                        \
            PT_YIELD(pt);                                                                          \
    } while( 0 )

/* The container slot `slot` found (borrowed until the release), or NULL: not
 * stored. Asserts it has landed. */
void const*
TaskWorker_StoreBytesAt(
    struct TaskWorker_Inbox const* inbox,
    int slot,
    int* size);

/* One container: release what was held, ask, await. Afterwards
 * TaskWorker_StoreBytes says what it found. */
#define TASKWORKER_STORE_READ(pt, inbox, table, archive, flags)                                    \
    do                                                                                             \
    {                                                                                              \
        TaskWorker_StoreRelease(inbox);                                                            \
        TaskWorker_StoreAsk((inbox), (table), (archive), (flags));                                 \
        TASKWORKER_STORE_AWAIT(pt, inbox);                                                         \
    } while( 0 )

/* The container a one-container read found (borrowed), or NULL: not
 * stored. Asserts exactly one was asked. */
void const*
TaskWorker_StoreBytes(
    struct TaskWorker_Inbox const* inbox,
    int* size);

/* Done with every slot. Asserts none is still out; accepts an inbox with no
 * reads. */
void
TaskWorker_StoreRelease(struct TaskWorker_Inbox* inbox);

/*
 * The decoded reference table of on-disk `table`, as this program last kept
 * it (TaskWorker_ProgramKeepRefTable), or NULL. A program decodes a table
 * once; the halves it hosts share it read-only, and it is kept until the
 * program ends: for a worker thread, its idle stop; for the inline program,
 * the session. It MUST be dropped when the cache's table changes under a
 * running client -- a live reload (CACHE_INVALIDATE of 255/table) -- which
 * nothing does yet: until then a reloaded effect's file count can be stale.
 * The sound pair is safe across JS5 hydration (a group the table does not
 * list answers MISSING, and the client reads it on the game thread).
 */
struct RSCache_ReferenceTable*
TaskWorker_ProgramRefTable(
    struct TaskWorker_Program* program,
    int table);

/* Keep `decoded` (taken) as on-disk `table`'s reference table. */
void
TaskWorker_ProgramKeepRefTable(
    struct TaskWorker_Program* program,
    int table,
    struct RSCache_ReferenceTable* decoded);

/*
 * Something else a pair decodes once per program and its halves share
 * read-only (the music samples' Vorbis setup, the world rebuild's split
 * config groups): by a key the pair chooses,
 * kept until the program ends, as a reference table is, with the same caveat
 * for a live reload. Made from the store's bytes (or the same bytes a client
 * read and stored), so a fresh program makes it again the same.
 */
void*
TaskWorker_ProgramKept(
    struct TaskWorker_Program* program,
    uint32_t key);

/* Keep `value` (taken) under `key`, which must not be kept yet; the program
 * frees it with `free_value` when it ends. */
void
TaskWorker_ProgramKeep(
    struct TaskWorker_Program* program,
    uint32_t key,
    void* value,
    void (*free_value)(void*));

#define TASKWORKER_PROGRAM_KEPT_MAX 8

/* The half is going away: forget its read, if one is out. */
void
TaskWorker_InboxRetire(struct TaskWorker_Inbox* inbox);

/* ---- the client ------------------------------------------------------------- */

enum TaskWorker_Placement
{
    TASKWORKER_PLACE_NONE = 0,
    TASKWORKER_PLACE_INLINE,
    TASKWORKER_PLACE_THREAD,
};

struct TaskWorker_Service;

/*
 * The client's end of a conversation, embedded in the client task. Zeroed
 * storage is a closed client.
 */
struct TaskWorker_Client
{
    int kind;
    int placement; /* enum TaskWorker_Placement */
    struct TaskWorker_Service* service;
    /* The task this client is in (set at the open): the one that waits. */
    struct ToriRS_Task* task;
    /* Kept until the close: a restart opens again from them. */
    void* start;
    /* The message out, kept until its reply lands: a restart sends it again. */
    int out;
    int op;
    void* message;
    /* The last reply: the client's to read until its next send or close. */
    int replied;
    int reply_op;
    void* reply;
    /* The worker half ended: nothing more may be sent. */
    int ended;
    /* The run became frame-locked while this conversation was on the
     * thread: it goes inline at its next step or send. */
    int locked;
    /* How many times it went inline after starting on a thread. */
    int restarts;
    /* THREAD: the service's id for it; its worker died. */
    uint32_t conversation;
    int lost;
    /* What it parks on: a thread's reply, or (inline) its half's store read. */
    struct ToriRS_Trigger wake;
    /* INLINE: the worker half, run by the await. */
    struct ToriRS_Task* half;
    struct TaskWorker_Inbox* inbox;
    /* The half holds a replayed message, not the one out. */
    int feeding_replay;
    /* The inline half has answered a message (a STATELESS pair's next
     * message gets a fresh one). */
    int half_answered;
    /* STATEFUL: every message since the open and the op of its reply, for a
     * restart to replay; and how far the fresh half has been replayed. */
    int log_count;
    int log_bytes;
    int replay_at;
    int log_ops[TASKWORKER_REPLAY_MESSAGES_MAX];
    int log_reply_ops[TASKWORKER_REPLAY_MESSAGES_MAX];
    void* log_messages[TASKWORKER_REPLAY_MESSAGES_MAX];
};

/*
 * Open a conversation with a `kind` worker half. MOVES `start` (a block).
 * Decides the placement (above) from the task `io` is running and the service
 * `io` names. Never yields: a thread's worker half is made there, from the
 * start bytes, when the OPEN arrives.
 */
void
TaskWorker_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start);

/* The same, admitted at `peak_bytes` (0: the type row's peak_bytes): a pair
 * whose worst case follows its input (a world rebuild's scene) names it. */
void
TaskWorker_ClientOpenPeak(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start,
    size_t peak_bytes);

/*
 * Would a conversation opened now from the task `io` is running get a THREAD
 * (the client detached, the run not frame-locked, the platform gave a worker,
 * no worker lost, and admission has room for `peak_bytes`; 0: the type row's
 * peak_bytes)? Starts nothing and admits nothing: a client that asks and then
 * opens is placed by the open. What a client asks to choose between the
 * threaded pair and its direct code on the game thread.
 */
int
TaskWorker_ClientWouldThread(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t peak_bytes);

/* Send one message. MOVES `message` (a block, or NULL for an empty one).
 * Asserts no message is out and the half has not ended. Never yields. */
void
TaskWorker_ClientSend(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int op,
    void* message);

/*
 * One step of the await: 1 when the reply to the message out has landed (the
 * client may read it); 0 when the client must yield, having asked to park
 * (a thread's reply, a store read) or carried up its inline half's slice
 * stop. TASKWORKER_CLIENT_AWAIT is a loop over this.
 */
int
TaskWorker_ClientStep(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/*
 * AWAIT the reply to the message just sent. A suspension point (parks with
 * the wait kind WORKER while a thread computes or a store read is out); see
 * PT_TASK_AWAITSELF for what a suspension point costs. Not a switch: no
 * case label is captured.
 */
#define TASKWORKER_CLIENT_AWAIT(task, pt, io, client)                                              \
    do                                                                                             \
    {                                                                                              \
        while( !TaskWorker_ClientStep((task), (io), (client)) )                                    \
            PT_YIELD(pt);                                                                          \
    } while( 0 )

/* The reply to the last message: its op and bytes (borrowed until the next
 * send or the close; NULL for an empty reply). Asserts one has landed. */
void const*
TaskWorker_ClientReply(
    struct TaskWorker_Client const* client,
    int* op,
    int* size);

/*
 * The client's owner needs the work NOW and must not wait on the thread for
 * it (the world job at a full rebuild window, which would otherwise hold the
 * packet pump behind a worker): the conversation goes inline at its next step,
 * by the same restart a frame-locked run takes (`locked`), replaying its log
 * into a fresh half on this thread. Nothing is sent to the worker; its reply,
 * if one comes, is dropped. Accepts a client that is not on a thread (no-op).
 */
void
TaskWorker_ClientGoInline(struct TaskWorker_Client* client);

/* Is a conversation open (between the open and the close)? */
int
TaskWorker_ClientOpened(struct TaskWorker_Client const* client);

/*
 * End the conversation, whatever state it is in: a client's deallocator
 * calls this (a closed or never-opened client is accepted). A thread's reply
 * still on its way is dropped when it lands; nothing is sent to the worker
 * while it works.
 */
void
TaskWorker_ClientClose(struct TaskWorker_Client* client);

/* ---- the service: the game thread's end ------------------------------------- */

struct TaskWorker_Stats
{
    int opens_inline;
    int opens_thread;
    int sends_inline;
    int sends_thread;
    int replies_thread;
    int replies_dropped;
    int restarts;
    /* Clients a run that became frame-locked moved inline. */
    int locked_restarts;
    int lost;
    int workers_started;
    int workers_stopped;
};

/* A service reading `config`'s store (copied). */
struct TaskWorker_Service*
TaskWorker_ServiceNew(struct TaskWorker_StoreConfig const* config);

/* Stops its worker; every client must have closed first (asserts). */
void
TaskWorker_ServiceFree(struct TaskWorker_Service* service);

/*
 * The game thread's turn, every pump: land every reply that has arrived (the
 * client's wake fires; one for a conversation that was dropped is freed),
 * notice a worker that died (its clients wake LOST and run inline), and stop
 * a worker idle for longer than the idle limit. `threads_allowed`: may a new
 * open go to a thread now (the App: not frame-locked). `now_ms`: a monotonic
 * clock, for the idle limit.
 */
void
TaskWorker_ServicePump(
    struct TaskWorker_Service* service,
    int threads_allowed,
    uint64_t now_ms);

/* Stop a worker after this long with no conversation (default
 * TASKWORKER_IDLE_MS; TORIRS_WORKER_IDLE_MS overrides). */
void
TaskWorker_ServiceSetIdleMs(
    struct TaskWorker_Service* service,
    uint64_t idle_ms);

#define TASKWORKER_IDLE_MS 30000

/* Counters (tests, the exit report). */
struct TaskWorker_Stats const*
TaskWorker_ServiceStats(struct TaskWorker_Service const* service);

/* Is a worker running now (started, not stopped or lost)? */
int
TaskWorker_ServiceHasWorker(struct TaskWorker_Service const* service);

/* Test hook: make the worker die as a crash would (no reply, state DEAD). */
void
TaskWorker_ServiceKillWorker(struct TaskWorker_Service* service);

/* The game thread's program: the inline placement's store and memo. */
struct TaskWorker_Program*
TaskWorker_ServiceInlineProgram(struct TaskWorker_Service* service);

/* ---- the worker program: a worker thread's end ------------------------------ */

/*
 * The task runner without the App: it hosts worker halves, delivers their
 * messages, runs them in turns (each a slice, round the halves, so one long
 * job shares the thread instead of holding it), and collects their replies.
 * No main queue, no frame, no trigger layer, no network. The same C on a
 * native thread and in a Web Worker; on the game thread only its store and
 * memo are used (the inline placement's).
 */
struct TaskWorker_Program*
TaskWorker_ProgramNew(void);

void
TaskWorker_ProgramFree(struct TaskWorker_Program* program);

/* Read `config`'s store from here on (copied). */
void
TaskWorker_ProgramConfigure(
    struct TaskWorker_Program* program,
    struct TaskWorker_StoreConfig const* config);

/* A message from the game thread (CONFIG, OPEN, SEND, CLOSE). MOVES the
 * wire block. */
void
TaskWorker_ProgramMessage(
    struct TaskWorker_Program* program,
    struct TaskWorker_Wire* wire);

/* Run the halves that can run, each for one slice of `slice_us`. Returns 1
 * when one can still run, 0 when every half waits (on a message or a
 * store read). */
int
TaskWorker_ProgramTurn(
    struct TaskWorker_Program* program,
    uint64_t slice_us);

/* A reply to send to the game thread (a REPLY wire block, the caller's), or
 * NULL. */
struct TaskWorker_Wire*
TaskWorker_ProgramTakeReply(struct TaskWorker_Program* program);

/* How many batches its store's harness has made so far (an IndexedDB
 * transaction in the browser, a read natively): what TORIRS_REBUILD_TIMING
 * prints beside the reads. */
int
TaskWorker_ProgramStoreBatches(struct TaskWorker_Program* program);

/* How many halves it hosts. */
int
TaskWorker_ProgramHosted(struct TaskWorker_Program const* program);

/* A store read landed (the browser's answer; `container` is a block, taken,
 * or NULL: not stored). Ignored for a read whose half has gone. */
void
TaskWorker_ProgramStoreLanded(
    struct TaskWorker_Program* program,
    uint32_t id,
    void* container);

/* The slice a worker program's turn gives each half. */
#define TASKWORKER_TURN_SLICE_US 2000

/* Microseconds on a monotonic clock, on whatever thread asks. */
uint64_t
TaskWorker_NowUs(void);

/*
 * Make the statics the worker halves read ready, on the game thread, before
 * any worker thread starts (a lazily built table written from two threads is
 * a race). The platform's thread start calls it.
 */
void
TaskWorker_PrepareStatics(void);

#endif
