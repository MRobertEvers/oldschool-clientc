#ifndef TASKWORKER_TASKWORKER_H
#define TASKWORKER_TASKWORKER_H

/*
 * WORK THAT MAY RUN ON A WORKER THREAD: the Task_X / TaskWorker_X pair, and
 * its TWO IMPLEMENTATIONS.
 *
 * A job that may leave the game thread has a CLIENT -- an ordinary task (a
 * loader, a continuation) that may touch the provider, the world, the App and
 * the network -- and talks to the job only through its pair's awaited
 * functions, TaskWorker_X_Client*: open, ask (one at a time), await the answer
 * (TASKWORKER_CLIENT_AWAIT), read it, install it, close. Behind those
 * functions the job is done by one of two implementations, chosen ONCE, at the
 * open, by TaskWorker_ClientChoose, and nowhere else:
 *
 *   TaskWorker_Threaded_X  the job on a WORKER THREAD: a worker half
 *                          (TaskWorker_Threaded_X_*) hosted by a worker
 *                          program on a native thread or in a Web Worker,
 *                          spoken to in serialized blocks; it reads the
 *                          PERSISTED store (the cache as written to disk or to
 *                          the browser's database; never the network). The
 *                          client copies each reply into its own memory.
 *   TaskWorker_Inline_X    the job's DIRECT CODE on the game thread
 *                          (TaskWorker_Inline_X_*): a plain task the client's
 *                          await runs as its child, time-sliced by the
 *                          client's own queue (its batch's slice when it is
 *                          detached, run straight through when something
 *                          awaits it) -- as the job ran before it was a pair.
 *                          No serialization, no worker half, no block: its
 *                          inputs are the client's (what the game thread read
 *                          with its own IO), its result stays in its own
 *                          struct and the client reads it there.
 *
 * Both call the SAME work functions (the decode, the render, the build); the
 * threaded half adds only its store reads and the serialization. A pair
 * registers both, one row each (TaskWorker_Threaded_<Camel>_Type and
 * TaskWorker_Inline_<Camel>_Type, below): the client links the table of
 * inline rows, so a pair with one implementation does not link.
 *
 * THE CHOICE (TaskWorker_ClientChoose; TaskWorker_ClientWouldThread asks it
 * without starting anything):
 *
 *   THREADED  only if the client is DETACHED (Task_Detached: on the deferred
 *             queue), the run is not frame-locked (the App says so every
 *             pump: TaskWorker_ServicePump), the platform gave a worker
 *             (platform/platform_worker.h), no worker has died this session,
 *             and ADMISSION has room for the conversation's peak bytes (the
 *             row's, or the client's figure: TaskWorker_Threaded_Open's
 *             peak_bytes). An ATTACHED client -- something on the main queue
 *             awaits it -- never gets a thread.
 *   INLINE    everything else.
 *
 * A worker that runs out of memory dies (rscache and every half allocate
 * through ToriMem, which aborts rather than return NULL): that is a worker
 * LOST. Admission is in total: the open conversations' peak_bytes never exceed
 * the worker's heap.
 *
 * A THREADED CONVERSATION THAT LOSES ITS THREAD -- its worker died, the run
 * became frame-locked (a party host locking), or its owner needs the work now
 * (TaskWorker_ClientGoInline) -- ENDS: its await returns at once with the
 * reply op TASKWORKER_REPLY_LOST and no bytes, and the thread's reply, if one
 * comes, is dropped. The pair's facade says what LOST means to its clients
 * (the audio pairs: "do it here", the client reads the input itself and asks
 * again, which goes to TaskWorker_Inline). Nothing runs a worker half on the
 * game thread in a real session.
 *
 * A TEST SERVICE (TaskWorker_ServiceNewTest) adds a third placement for the
 * contract tests: TASKWORKER_IMPL_TEST_SERIAL, a worker half run on the game
 * thread with every message and reply serialized (taskworker_test_serial.c),
 * where a real service would choose INLINE; and its THREADED conversations
 * that lose their thread start again there, replaying what the pair's
 * declaration says (TaskWorker_Restart). A real service cannot reach it.
 *
 * THE PLACEMENT IS FIXED AT THE OPEN. A task never moves between queues.
 * Something that needs the same work NOW (an audio deadline:
 * CacheProvider_SoundRenderFinish) finishes an inline job under way; it never
 * waits on a thread. One message out per client: a send while one is out
 * asserts. A client that is freed or cancelled closes its conversation
 * (TaskWorker_ClientClose, in its deallocator).
 *
 * WRITING A PAIR touches its own files and one line of taskworker_kinds.h:
 *   - taskworker_<pair>.h / .c: the facade, TaskWorker_X_Client*: it asks
 *     TaskWorker_ClientChoose and opens TaskWorker_Inline_Open or
 *     TaskWorker_Threaded_Open; each ask goes to the one it opened; typed
 *     readers read the answer from either;
 *   - taskworker_<pair>_work.c: the work both implementations call;
 *   - taskworker_<pair>_threaded.c: the worker half, a task whose struct
 *     starts with `struct TaskWorker_Half half;`, made from its start bytes by
 *     its row's `create`, written with TASKWORKER_AWAIT_MESSAGE,
 *     TaskWorker_Reply, TASKWORKER_STORE_READ and PT_TASK_YIELD_IF_SPENT --
 *     and nothing that parks (no trigger, count or cycle: a worker thread has
 *     no trigger layer), and no game IO item;
 *   - taskworker_<pair>_inline.c: the direct code, a task whose struct starts
 *     with `struct TaskWorker_InlineTask head;`, made by its row's `create`
 *     from the facade's start struct (borrowed, not serialized), written with
 *     TASKWORKER_INLINE_AWAIT_ASK, TaskWorker_Inline_Answer and
 *     TASK_YIELD_IF_SPENT, and nothing that parks or queues IO (the client
 *     reads; the job computes).
 *
 * The machinery's files: taskworker_internal.h lists them. The tests are
 * taskworker/test/taskworker_test.c (make test-taskworker).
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
 * WHAT A HALF MAY KEEP BETWEEN MESSAGES, and what a TEST service's restart
 * replays (a real THREADED conversation that loses its thread ends LOST and is
 * never restarted). Each is made true by the infrastructure rather than
 * promised:
 *
 *   TASKWORKER_STATELESS  every message is answered by a fresh half (a worker
 *                         program replaces the half before each SEND; the
 *                         serialized test placement makes one per send). A
 *                         half cannot carry state from one message to the
 *                         next, so a restart gives the fresh half the message
 *                         out and nothing else. The sound render is one.
 *   TASKWORKER_STATEFUL   one half answers the whole conversation and may
 *                         keep state between messages. A test service's
 *                         client keeps every message it sent since the open,
 *                         and a restart REPLAYS them into a fresh serialized
 *                         half before the message out; replies to replayed
 *                         messages are discarded. The half's state after a
 *                         message must follow from its start bytes and the
 *                         messages (and the store, which only grows): a
 *                         replayed message must get a reply with the op it
 *                         got the first time, and the half must not end
 *                         during the replay -- both asserted. The log is
 *                         bounded: at most TASKWORKER_REPLAY_MESSAGES_MAX
 *                         messages and TASKWORKER_REPLAY_BYTES_MAX bytes since
 *                         the open, asserted at the send.
 */
enum TaskWorker_Restart
{
    TASKWORKER_STATELESS = 1,
    TASKWORKER_STATEFUL,
};

#define TASKWORKER_REPLAY_MESSAGES_MAX 64
#define TASKWORKER_REPLAY_BYTES_MAX (64 * 1024)

/*
 * TaskWorker_Threaded's row, one per pair (TaskWorker_Threaded_<Camel>_Type,
 * defined in the pair's _threaded.c): the worker half. Linked into every
 * program that hosts halves (the client, the worker module, the tests).
 */
struct TaskWorker_Type
{
    char const* name;
    /* enum TaskWorker_Restart: what a half may keep between messages (and
     * what a test service's restart replays). */
    int conversation;
    /* Worst-case live bytes of one worker half: what admission holds for it
     * against the worker's heap (platform/platform_worker.h), unless the
     * client names its own figure at the open. */
    size_t peak_bytes;
    /* Make the worker half from its start bytes, which are borrowed: copy
     * what it keeps. Returns its task, and its inbox in *inbox_out. Runs on
     * the thread that will run the half. */
    struct ToriRS_Task* (*create)(void const* start, int start_size, struct TaskWorker_Inbox** inbox_out);
    /* Build whatever static tables its half reads lazily, on the game thread
     * before a worker thread starts (TaskWorker_PrepareStatics). NULL: none. */
    void (*prepare)(void);
};

/* The threaded row for `kind` (asserts it is one). */
struct TaskWorker_Type const*
TaskWorker_TypeOf(int kind);

struct TaskWorker_InlineTask;

/*
 * TaskWorker_Inline's row, one per pair (TaskWorker_Inline_<Camel>_Type,
 * defined in the pair's _inline.c): the direct code. Linked into the client
 * and the tests (taskworker_inline.c's table names every kind's), not into a
 * worker module.
 */
struct TaskWorker_InlineType
{
    char const* name;
    /* Make the direct task from the facade's start struct (borrowed; a plain
     * struct of the pair's, which may hold pointers: it never crosses a
     * thread). NULL for a pair whose client runs its direct code itself
     * rather than through TaskWorker_Inline_Open (the world rebuild: the
     * world job's own sliced build); the row then only names it. */
    struct TaskWorker_InlineTask* (*create)(void const* start);
};

/* The inline row for `kind` (asserts it is one). */
struct TaskWorker_InlineType const*
TaskWorker_Inline_TypeOf(int kind);

/* ---- TaskWorker_Threaded's blocks: every message, reply and start --------- */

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
    int32_t channel;      /* the worker thread's channel (platform_worker_thread.h): 0 = TASKS; keeps the payload 8-aligned */
};

enum TaskWorker_WireWhat
{
    TASKWORKER_WIRE_NONE = 0,
    /* game thread -> worker */
    TASKWORKER_WIRE_CONFIG, /* payload: struct TaskWorker_StoreConfig */
    TASKWORKER_WIRE_OPEN,   /* payload: the start bytes */
    TASKWORKER_WIRE_SEND,   /* payload: the message */
    TASKWORKER_WIRE_CLOSE,  /* no payload; with a message out, the half is dropped mid-work and that message answered CLOSED */
    /* worker -> game thread */
    TASKWORKER_WIRE_REPLY,  /* payload: the reply */
};

/* The worker half ended with this reply: the conversation is over. */
#define TASKWORKER_REPLY_CLOSED 1

/* A new block of `size` payload bytes (0 allowed), header zeroed. Never NULL. */
void*
TaskWorker_Threaded_BlockNew(int size);

/* TaskWorker_Threaded_BlockNew without zeroing the payload: for a block the
 * caller writes whole before it is sent. */
void*
TaskWorker_Threaded_BlockNewUninit(int size);

/* A new block holding a copy of `bytes`. */
void*
TaskWorker_Threaded_BlockCopy(
    void const* bytes,
    int size);

/* Blocks made so far in this process, on every thread: a session with no
 * worker makes none (the exit report prints it). */
uint64_t
TaskWorker_Threaded_BlocksMade(void);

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

/* The same with its payload left as the allocator gives it (the header is
 * zeroed): for a block about to be written whole -- a copy in, a part. */
struct TaskWorker_Wire*
TaskWorker_Threaded_WireNewUninit(int size);

/* Free a wire block, header first (NULL accepted): every wire is freed here
 * (a big one is a page). */
void
TaskWorker_Threaded_WireFree(struct TaskWorker_Wire* wire);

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
struct Assets;
struct CacheProvider;
struct CacheProviderBudgets;
struct ToriPlatform_WorkerIOExec;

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
    /* The count of the half's tasks on its program's runner it awaits
     * (TASKWORKER_RUNNER_AWAIT): the half does not run while it is above 0. */
    int const* runner_wait;
    /* The half reached its program's runner (TaskWorker_ProgramRunner): one
     * of the runner's users until the half is freed. */
    int runner_user;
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
 * One stored container read NOW, outside any half: a copy in the Assets group
 * (the caller frees it) and its size, or NULL when it is not stored or the
 * store cannot answer at once (the browser's database answers later: NULL).
 */
void*
TaskWorker_ProgramReadNow(
    struct TaskWorker_Program* program,
    int table,
    int archive,
    int* size);

/*
 * The decoded reference table of on-disk `table`, as this program last kept
 * it (TaskWorker_ProgramKeepRefTable), or NULL. A program decodes a table
 * once; the halves it hosts share it read-only, and it is kept until the
 * program ends (for a worker thread, the thread's end; for the game thread's
 * program, the session) or the store is replaced under it
 * (TaskWorker_ProgramStoreReplaced: a new cache generation, noticed by the
 * harness). A CACHE_INVALIDATE of one table inside a generation is not seen
 * here: a reloaded effect's file count can be stale until the thread ends. The sound pair is safe across JS5 hydration (a group the table does
 * not list answers MISSING, and the client reads it on the game thread).
 */
struct RSCache_ReferenceTable*
TaskWorker_ProgramRefTable(
    struct TaskWorker_Program* program,
    int table);

/*
 * The cache the program reads was REPLACED (a new generation: the native
 * files swapped under the same path, the browser's cache key changed). The
 * harness says so (platform_worker_io.h) and reopens; every memo of the old
 * store -- reference tables, kept setups and config groups -- is never handed
 * out again (a lookup misses, the half reads the new store) and is freed once
 * no half is hosted (a half in flight may still borrow it).
 */
void
TaskWorker_ProgramStoreReplaced(struct TaskWorker_Program* program);

/* How many times its store was replaced. */
uint32_t
TaskWorker_ProgramGeneration(struct TaskWorker_Program const* program);

/* Keep `decoded` (taken) as on-disk `table`'s reference table. */
void
TaskWorker_ProgramKeepRefTable(
    struct TaskWorker_Program* program,
    int table,
    struct RSCache_ReferenceTable* decoded);

/*
 * Something else a pair decodes once per program and its halves share
 * read-only, which has no game-thread mechanism to reuse (the music samples'
 * Vorbis setup): by a key the pair chooses,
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

/*
 * THE PROGRAM'S RUNNER: the game thread's loading path, its own instances. A
 * worker program owns at most one, made the first time a half asks for it
 * and freed with the program (or, after its store was replaced, once no half
 * uses it and nothing of it is in flight):
 *
 *   queue     a task queue that is its own runner (its own trigger state);
 *   io        the IO batch its tasks queue their reads in;
 *   assets    an Assets table on that trigger state, with the cache loaders;
 *   provider  a dat2 cache provider instance (dat2_buildcache_new) whose
 *             asset and compute queue is `queue`, the cache's profile, the
 *             worker's budgets (TaskWorker_RunnerBudgets), no audio loads and
 *             no boot-mark hook;
 *   exec      the worker IO executor over the persisted store
 *             (ToriPlatform_WorkerIOExec): a record the store lacks ends its
 *             load NOT_RESIDENT, and nothing is fetched.
 *
 * A half puts a task on `queue` (ToriRS_TaskQueue_AddParallelPoolSubTask with
 * a count of its own) and awaits it with TASKWORKER_RUNNER_AWAIT; the program
 * steps the runner beside its halves (its own loop, taskworker_threaded_runner.c:
 * a pass runs every task that can run, then the executor takes the pass's
 * reads). Everything it allocates is made on the program's thread, so the
 * worker cap counts it (mem/torirs_mem.h).
 */
struct TaskWorker_Runner
{
    struct ToriRS_TaskQueue* queue;
    struct ToriRS_IOBatch* io;
    struct Assets* assets;
    struct CacheProvider* provider;
    struct ToriPlatform_WorkerIOExec* exec;
    /* Passes that sent reads to the executor, since the runner was made. */
    uint32_t read_passes;
};

/* The worker's provider budgets (struct CacheProviderBudgets, from
 * measurement: taskworker_threaded_runner.c). */
struct CacheProviderBudgets
TaskWorker_RunnerBudgets(void);

/* The runner of the program `inbox`'s half reads, made now if it has none,
 * for a cache of `profile` (a struct RSCache). The half is one of its users
 * from here until it is freed. */
struct TaskWorker_Runner*
TaskWorker_ProgramRunner(
    struct TaskWorker_Inbox* inbox,
    void const* profile);

/*
 * Wait until `*join` (the half's count of its tasks on the runner) is 0. A
 * suspension point (no park: the placement sees `runner_wait` and does not run
 * the half until the count has dropped; the program steps the runner
 * meanwhile).
 */
#define TASKWORKER_RUNNER_AWAIT(pt, inbox, join)                                                   \
    do                                                                                             \
    {                                                                                              \
        (inbox)->runner_wait = (join);                                                             \
        while( *(join) > 0 )                                                                       \
            PT_YIELD(pt);                                                                          \
        (inbox)->runner_wait = NULL;                                                               \
    } while( 0 )

/* The half is going away: forget its read, if one is out. */
void
TaskWorker_InboxRetire(struct TaskWorker_Inbox* inbox);

/* ---- the client ------------------------------------------------------------- */

/* Which implementation a client's conversation is (enum TaskWorker_Impl). */
enum TaskWorker_Impl
{
    TASKWORKER_IMPL_NONE = 0,
    /* TaskWorker_Threaded: a worker half on a worker thread. */
    TASKWORKER_IMPL_THREADED,
    /* TaskWorker_Inline: the pair's direct code on the game thread. */
    TASKWORKER_IMPL_INLINE,
    /* A TEST service's: a worker half on the game thread, serialized. */
    TASKWORKER_IMPL_TEST_SERIAL,
};

/* The reply op of a THREADED conversation that lost its thread (above). */
#define TASKWORKER_REPLY_LOST (-1)

struct TaskWorker_Service;

/*
 * The client's end of a conversation, embedded in the client task. Zeroed
 * storage is a closed client.
 */
struct TaskWorker_Client
{
    int kind;
    int impl; /* enum TaskWorker_Impl */
    struct TaskWorker_Service* service;
    /* The task this client is in (set at the open): the one that waits. */
    struct ToriRS_Task* task;
    /* An ask is out, and its answer has landed (both implementations). */
    int out;
    int replied;
    int reply_op;
    /* The conversation is over: nothing more may be asked. */
    int ended;

    /* ---- TaskWorker_Threaded (and the test placement) ---- */
    /* The start, kept until the close: a facade that goes inline reads it
     * (TaskWorker_Threaded_Start), a test restart opens again from it. */
    void* start;
    /* The message out, kept until its reply lands. */
    int op;
    void* message;
    /* The last reply: the client's to read until its next send or close. */
    void* reply;
    /* The run became frame-locked, or the owner asked to go inline, while
     * this conversation was on the thread: it ends LOST (a test service's
     * restarts serialized) at its next step or send. */
    int locked;
    /* It ended LOST (TASKWORKER_REPLY_LOST). */
    int thread_lost;
    /* A test service's: a thread loss restarts serialized instead of ending
     * LOST. */
    int serial_fallback;
    /* How many times it restarted serialized after starting on a thread. */
    int restarts;
    /* THREADED: the service's id for it; its worker died. */
    uint32_t conversation;
    int lost;
    /* What it parks on: a thread's reply, or (test placement) a store read. */
    struct ToriRS_Trigger wake;
    /* TEST_SERIAL: the worker half, run by the await. */
    struct ToriRS_Task* half;
    struct TaskWorker_Inbox* inbox;
    /* The half holds a replayed message, not the one out. */
    int feeding_replay;
    /* The serialized half has answered a message (a STATELESS pair's next
     * message gets a fresh one). */
    int half_answered;
    /* STATEFUL, test only: every message since the open and the op of its
     * reply, for a restart to replay; and how far the fresh half has been
     * replayed. */
    int log_count;
    int log_bytes;
    int replay_at;
    int log_ops[TASKWORKER_REPLAY_MESSAGES_MAX];
    int log_reply_ops[TASKWORKER_REPLAY_MESSAGES_MAX];
    void* log_messages[TASKWORKER_REPLAY_MESSAGES_MAX];

    /* ---- TaskWorker_Inline ---- */
    /* The direct task (the pair's TaskWorker_Inline_X), run by the await. */
    struct TaskWorker_InlineTask* inline_task;
};

/*
 * THE ONE PLACE THAT CHOOSES. Which implementation would a conversation of
 * `kind` opened now from the task `io` is running get: TASKWORKER_IMPL_THREADED
 * (the rule above; the worker is started here if none runs, so the open that
 * follows cannot fail), TASKWORKER_IMPL_INLINE, or in a test service
 * TASKWORKER_IMPL_TEST_SERIAL where a real one says INLINE. `peak_bytes`: what
 * admission must hold for it (0: the threaded row's peak_bytes). The facade
 * opens what it says, at once (TaskWorker_Inline_Open or
 * TaskWorker_Threaded_Open), with no yield between.
 */
int
TaskWorker_ClientChoose(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t peak_bytes);

/*
 * Would TaskWorker_ClientChoose say THREADED now? Starts nothing and admits
 * nothing (a worker not yet running counts as one the platform would give).
 * What a client asks ahead of the open, to plan for one implementation.
 */
int
TaskWorker_ClientWouldThread(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t peak_bytes);

/*
 * The same, asked before the client exists, for a client that will be a
 * DETACHED task with `service`'s batch (a job planning its root: the world
 * rebuild at the REBUILD, app_world_job.c). Only a plan: the client still
 * asks TaskWorker_ClientChoose at its open, and that answer is the one that
 * holds.
 */
int
TaskWorker_ClientWouldThreadDetached(
    struct TaskWorker_Service* service,
    int kind,
    size_t peak_bytes);

/*
 * THE PLAN THAT HOLDS: TaskWorker_ClientWouldThreadDetached's answer, and
 * when it is yes the room it found is RESERVED for the client until its
 * open, so nothing admitted in between (an audio conversation opened by the
 * same packets) can take it. Returns the bytes reserved (0: no thread; the
 * client is the inline implementation from the start). The client opens with
 * TaskWorker_ClientChooseReserved, which gives the reservation back and
 * chooses in one step; a client that never opens gives it back with
 * TaskWorker_ClientReserveRelease (0 accepted).
 */
size_t
TaskWorker_ClientReserve(
    struct TaskWorker_Service* service,
    int kind);

void
TaskWorker_ClientReserveRelease(
    struct TaskWorker_Service* service,
    size_t reserved_bytes);

/* TaskWorker_ClientChoose for a client that holds a reservation: the room it
 * reserved is given back and the choice made in the same step (*reserved is
 * zeroed). THREADED unless the worker was lost meanwhile. */
int
TaskWorker_ClientChooseReserved(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t* reserved_bytes);

/* The implementation the client's conversation is (TASKWORKER_IMPL_NONE when
 * closed). */
int
TaskWorker_ClientImpl(struct TaskWorker_Client const* client);

/*
 * One step of the await: 1 when the answer to the ask out has landed (the
 * client may read it); 0 when the client must yield, having asked to park (a
 * thread's reply, a test half's store read) or carried up its inline task's
 * slice stop. TASKWORKER_CLIENT_AWAIT is a loop over this.
 */
int
TaskWorker_ClientStep(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

/*
 * AWAIT the answer to the ask just made. A suspension point (parks with the
 * wait kind WORKER while a thread computes); see PT_TASK_AWAITSELF for what a
 * suspension point costs. Not a switch: no case label is captured.
 */
#define TASKWORKER_CLIENT_AWAIT(task, pt, io, client)                                              \
    do                                                                                             \
    {                                                                                              \
        while( !TaskWorker_ClientStep((task), (io), (client)) )                                    \
            PT_YIELD(pt);                                                                          \
    } while( 0 )

/* The answer's op (either implementation; TASKWORKER_REPLY_LOST for a thread
 * lost) and, THREADED or test, its bytes (borrowed until the next send or the
 * close; NULL for an empty reply and always for INLINE, whose result is in its
 * task). Asserts one has landed. */
void const*
TaskWorker_ClientReply(
    struct TaskWorker_Client const* client,
    int* op,
    int* size);

/*
 * THREADED (or test): the reply to the last message, TAKEN -- the client owns
 * the block from here (TaskWorker_Threaded_BlockFree it; NULL for an empty
 * reply) and may send its next message before it has read this one: one
 * message out, one reply, as ever, and the worker answers the next while the
 * client reads. Asserts one has landed.
 */
void*
TaskWorker_ClientTakeReply(
    struct TaskWorker_Client* client,
    int* op,
    int* size);

/*
 * The client's owner needs the work NOW and must not wait on the thread for
 * it: a THREADED conversation ends LOST at its next step (a test service's
 * restarts serialized). Nothing is sent to the worker; its reply, if one
 * comes, is dropped. Accepts a client that is not on a thread (no-op).
 */
void
TaskWorker_ClientGoInline(struct TaskWorker_Client* client);

/* Did the answer in hand say the thread was lost (TASKWORKER_REPLY_LOST)? */
int
TaskWorker_ClientThreadLost(struct TaskWorker_Client const* client);

/* Is a conversation open (between the open and the close)? */
int
TaskWorker_ClientOpened(struct TaskWorker_Client const* client);

/*
 * End the conversation, whatever state it is in: a client's deallocator calls
 * this (a closed or never-opened client is accepted). A thread's reply still
 * on its way is dropped when it lands; an inline task is freed.
 */
void
TaskWorker_ClientClose(struct TaskWorker_Client* client);

/* ---- TaskWorker_Threaded: the client's side --------------------------------- */

/*
 * Open what TaskWorker_ClientChoose just said THREADED (or, in a test
 * service, TEST_SERIAL) for. MOVES `start` (a block). `peak_bytes` as Choose
 * was given it. Never yields: the worker half is made on its thread, from
 * the start bytes, when the OPEN arrives.
 */
void
TaskWorker_Threaded_Open(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start,
    size_t peak_bytes);

/* Send one message. MOVES `message` (a block, or NULL for an empty one).
 * Asserts no message is out and the half has not ended. Never yields. A
 * conversation whose thread is gone answers LOST at once. */
void
TaskWorker_Threaded_Send(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int op,
    void* message);

/*
 * Has a THREADED conversation no thread to send its next message to (its
 * worker died, the run locked, it ended LOST)? What a facade asks before an
 * ask, to go to TaskWorker_Inline instead (TaskWorker_Inline_Reopen). 0 for a
 * conversation that would restart serialized, and for any other
 * implementation.
 */
int
TaskWorker_Threaded_Gone(struct TaskWorker_Client* client);

/*
 * Admit a THREADED conversation at `peak_bytes` from now on, in place of the
 * figure it was opened with: a pair whose worst case is known only after a
 * first answer (the world rebuild, on GATHERED: TaskWorker_WorldRebuild_PeakBytes)
 * lowers or raises it. 1 when it fits beside the other open conversations
 * (or the conversation is not on a thread); 0 when it does not: nothing
 * changes, and the client should end the conversation and do the work with
 * its TaskWorker_Inline.
 */
int
TaskWorker_Threaded_Readmit(
    struct TaskWorker_Client* client,
    size_t peak_bytes);

/* The start a THREADED or test conversation was opened with (borrowed). */
void const*
TaskWorker_Threaded_Start(
    struct TaskWorker_Client const* client,
    int* size);

/* ---- TaskWorker_Inline: the client's side and the direct task's ------------- */

/*
 * The head of every TaskWorker_Inline task (the pair's direct code). The
 * facade sets the task's inputs in its own struct and asks
 * (TaskWorker_Inline_Ask); the task answers with a status
 * (TaskWorker_Inline_Answer) and keeps its result in its own struct, where
 * the facade's readers read it.
 */
struct TaskWorker_InlineTask
{
    struct ToriRS_Task task;
    /* The service of the client that opened it (its inline memo). */
    struct TaskWorker_Service* service;
    /* An ask in hand, and its op. */
    int asked;
    int op;
    /* Answered: `status` is the pair's. */
    int answered;
    int status;
};

/* Open what TaskWorker_ClientChoose just said INLINE for: the inline row's
 * `create` from `start` (borrowed). Never yields. */
void
TaskWorker_Inline_Open(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void const* start);

/* A THREADED conversation whose thread is gone (TaskWorker_Threaded_Gone)
 * goes inline: it is closed, and `client` opened as TaskWorker_Inline_Open
 * would from `start`. */
void
TaskWorker_Inline_Reopen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void const* start);

/* The direct task (asserts the client is INLINE). */
struct TaskWorker_InlineTask*
TaskWorker_Inline_Task(struct TaskWorker_Client const* client);

/* Ask the direct task `op`, its inputs already set. Asserts nothing is out. */
void
TaskWorker_Inline_Ask(
    struct TaskWorker_Client* client,
    int op);

/* In the direct task: wait for the next ask. A suspension point with no park
 * (the await sees `answered` and does not run it until the next ask). */
#define TASKWORKER_INLINE_AWAIT_ASK(pt, head)                                                      \
    do                                                                                             \
    {                                                                                              \
        while( !(head)->asked )                                                                    \
            PT_YIELD(pt);                                                                          \
    } while( 0 )

/* In the direct task: answer the ask in hand with `status`. Once per ask. */
void
TaskWorker_Inline_Answer(
    struct TaskWorker_InlineTask* head,
    int status);

/*
 * Something the direct code decodes once per session and its tasks share
 * read-only (the Vorbis setup), by a key the pair chooses: the game thread's
 * counterpart of TaskWorker_ProgramKept, kept by the service until it is
 * freed or the cache's generation changes (TaskWorker_ServiceCacheGeneration).
 */
void*
TaskWorker_Inline_Kept(
    struct TaskWorker_Service* service,
    uint32_t key);

/* Keep `value` (taken) under `key`, which must not be kept yet. */
void
TaskWorker_Inline_Keep(
    struct TaskWorker_Service* service,
    uint32_t key,
    void* value,
    void (*free_value)(void*));

/* ---- the service: the game thread's end ------------------------------------- */

struct TaskWorker_Stats
{
    /* Conversations opened, by implementation. */
    int opens_thread;
    int opens_inline;
    int opens_serial;
    /* Asks: to a thread, to an inline task, to a serialized half. */
    int sends_thread;
    int asks_inline;
    int sends_serial;
    int replies_thread;
    int replies_dropped;
    /* Test conversations restarted serialized. */
    int restarts;
    /* Clients a run that became frame-locked (or their owner) took off the
     * thread. */
    int locked_restarts;
    /* Workers that died. */
    int lost;
    /* THREADED conversations that ended LOST. */
    int threads_lost;
    /* Opens a thread was refused for want of admission room alone. */
    int refused_room;
    /* Thread starts this service configured its program on. */
    int workers_started;
    /* The platform gave no worker (asked, and its budget was 0). */
    int no_worker;
};

/* A service reading `config`'s store (copied): what a session makes. */
struct TaskWorker_Service*
TaskWorker_ServiceNew(struct TaskWorker_StoreConfig const* config);

/* A TEST service: the same, and it reaches the serialized placement
 * (TASKWORKER_IMPL_TEST_SERIAL, above). Only the tests make one. */
struct TaskWorker_Service*
TaskWorker_ServiceNewTest(struct TaskWorker_StoreConfig const* config);

/* Send on the App's worker thread (platform_worker_thread.h: this service is
 * its TASKS channel) instead of one of the service's own. Before any use. */
struct ToriPlatform_WorkerThread;
void
TaskWorker_ServiceUseThread(
    struct TaskWorker_Service* service,
    struct ToriPlatform_WorkerThread* thread);

/* Every client must have closed first (asserts). Stops the thread only if it
 * is the service's own (a test's); the App's is the App's to stop. */
void
TaskWorker_ServiceFree(struct TaskWorker_Service* service);

/*
 * The game thread's turn, every pump: land every reply that has arrived (the
 * client's wake fires; one for a conversation that was dropped is freed),
 * and notice a worker that died (its clients wake and end LOST). An idle
 * service leaves the thread up: the thread is the platform's
 * (platform/platform_worker_thread.h), stopped only with the App.
 * `threads_allowed`: may a new open go to a thread now (the App: not
 * frame-locked). `now_ms`: a monotonic clock (the service's now).
 */
void
TaskWorker_ServicePump(
    struct TaskWorker_Service* service,
    int threads_allowed,
    uint64_t now_ms);

/* Counters (tests, the exit report). */
struct TaskWorker_Stats const*
TaskWorker_ServiceStats(struct TaskWorker_Service const* service);

/* One line of them on stderr, `taskworker: ...` (the session's exit report),
 * with the blocks made in this process (TaskWorker_Threaded_BlocksMade). */
void
TaskWorker_ServicePrintStats(struct TaskWorker_Service const* service);

/* Is a worker running now (started, not stopped or lost)? */
int
TaskWorker_ServiceHasWorker(struct TaskWorker_Service const* service);

/* Test hook: make the worker die as a crash would (no reply, state DEAD). */
void
TaskWorker_ServiceKillWorker(struct TaskWorker_Service* service);

/* The game thread's program: the persisted store as the game thread reads it
 * and a memo -- the serialized test placement's, and an audio deadline's
 * read-now (TaskWorker_SoundRender_RenderNow). Made when first asked. */
struct TaskWorker_Program*
TaskWorker_ServiceInlineProgram(struct TaskWorker_Service* service);

/* Has that program been made (a real session never makes it)? */
int
TaskWorker_ServiceInlineProgramMade(struct TaskWorker_Service const* service);

/* ---- the worker program: a worker thread's end ------------------------------ */

/*
 * The task runner without the App: it hosts worker halves, delivers their
 * messages, runs them in turns (each a slice, round the halves, so one long
 * job shares the thread instead of holding it), and collects their replies.
 * No main queue, no frame, no trigger layer, no network. The same C on a
 * native thread and in a Web Worker; on the game thread only its store and
 * memo are used (the serialized test placement's, the audio deadline's read-now).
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

/* The store reads its halves have asked since it started, and how many of
 * them found nothing stored (counters the program keeps anyway: the client
 * monitor's worker rows read them at a STATS). */
void
TaskWorker_ProgramStoreCounts(
    struct TaskWorker_Program const* program,
    int* out_reads,
    int* out_misses);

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
