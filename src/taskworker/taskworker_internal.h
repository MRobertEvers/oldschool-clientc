#ifndef TASKWORKER_INTERNAL_H
#define TASKWORKER_INTERNAL_H

/*
 * The machinery's private structs and the functions its files share. Not for
 * pairs or clients: they include taskworker.h.
 *
 *   taskworker.c                  the type rows, the statics, the clock
 *   taskworker_threaded_block.c   TaskWorker_Threaded blocks: every message,
 *                                 reply and start that crosses to a thread
 *   taskworker_threaded_program.c the worker program (a thread's end) and the
 *                                 worker half's inbox, store and memo
 *   taskworker_threaded.c         the service's thread end: the worker's
 *                                 start and stop, transport, admission,
 *                                 conversations, loss; the client's threaded
 *                                 side
 *   taskworker_test_serial.c      the serialized TEST placement: a worker half
 *                                 run on the game thread with serialized
 *                                 replies, and a test restart's replay
 *   taskworker_inline.c           TaskWorker_Inline: the inline rows' table,
 *                                 the runner of a pair's direct task, the
 *                                 inline memo
 *   taskworker_client.c           the client's front: the one choice
 *                                 (TaskWorker_ClientChoose), the await, the
 *                                 close, whichever implementation
 */

#include "taskworker/taskworker.h"

#include "platform/platform_worker.h"
#include "platform/platform_worker_thread.h"

#include <stddef.h>
#include <stdint.h>

struct ToriPlatform_WorkerIO;
struct TaskWorker_RunnerOps;

/* A store read out, by id: the half and the slot it is for. */
struct TaskWorker_ReadEntry
{
    uint32_t id;
    int slot;
    struct TaskWorker_Inbox* inbox;
};

/* A worker half a worker thread hosts. */
struct TaskWorker_Hosted
{
    uint32_t conversation;
    int kind;
    struct ToriRS_Task* half;
    struct TaskWorker_Inbox* inbox;
    /* The SEND block it is answering (its inbox borrows the payload). */
    void* message;
    /* The OPEN's start bytes: a STATELESS pair's half is made fresh from
     * them before each SEND it has not answered yet. */
    void* start;
    /* Its half has answered a message. */
    int answered;
};

/* A worker program (taskworker.h): a thread's halves, store and memo. */
struct TaskWorker_Program
{
    struct TaskWorker_StoreConfig config;
    /* The platform's backing (platform_worker_io.h), made on the first read. */
    struct ToriPlatform_WorkerIO* store;
    uint32_t next_read_id;
    struct TaskWorker_ReadEntry* reads;
    int read_count;
    int read_cap;
    /* The store's generation: bumped when the cache is replaced under the
     * program (TaskWorker_ProgramStoreReplaced). A memo of an older one is
     * never handed out again, and is freed once no half is hosted (a half
     * in flight may still borrow it). */
    uint32_t generation;
    /* Decoded reference tables, by on-disk table, and their generation. */
    struct RSCache_ReferenceTable* ref_tables[256];
    uint32_t ref_generation[256];
    /* What pairs keep besides (TaskWorker_ProgramKeep). */
    struct
    {
        uint32_t key;
        uint32_t generation;
        void* value;
        void (*free_value)(void*);
    } kept[TASKWORKER_PROGRAM_KEPT_MAX];
    int kept_count;
    /* Halves alive that read this program (hosted on its thread, or the
     * serialized placement's on the game thread): a retired memo waits for
     * none to be left. */
    int halves;
    /* Memos of an older generation, freed when no half is alive. */
    struct
    {
        void* value;
        void (*free_value)(void*);
    } retired[2 * TASKWORKER_PROGRAM_KEPT_MAX + 256];
    int retired_count;
    /* A worker thread's: the halves it hosts, and the batch they run in. */
    struct TaskWorker_Hosted* hosted;
    int hosted_count;
    int hosted_cap;
    struct ToriRS_IOBatch* io;
    /* Replies waiting to be posted. */
    struct TaskWorker_Wire** outbox;
    int outbox_count;
    int outbox_cap;
    /* Where the next turn starts (round the halves). */
    int turn_at;
    /* Counters. */
    int store_reads;
    int store_misses;

    /* Its runner (TaskWorker_ProgramRunner), reached through `runner_ops` so
     * a program whose halves never ask for one links none of it (the
     * contract's test, a module without the world rebuild). */
    struct TaskWorker_Runner* runner;
    struct TaskWorker_RunnerOps const* runner_ops;
    /* Halves alive that reached it. */
    int runner_users;
    /* The store was replaced under it: freed once it is unused and drained,
     * and the next ask makes a new one. */
    int runner_stale;
};

/* What the program does with its runner, set by the runner's file when it
 * makes one (taskworker_threaded_runner.c). */
struct TaskWorker_RunnerOps
{
    /* One stretch of passes until `deadline_us` (0: until nothing can run
     * now). 1: a task can still run now. */
    int (*step)(
        struct TaskWorker_Runner* runner,
        uint64_t deadline_us);
    /* Nothing queued and nothing in flight: it may be freed. */
    int (*drained)(struct TaskWorker_Runner const* runner);
    void (*free)(struct TaskWorker_Runner* runner);
};

/* Free the program's runner when it is stale, unused and drained. */
void
taskworker_program_runner_reap(struct TaskWorker_Program* program);

struct TaskWorker_Conversation
{
    uint32_t id;
    /* NULL once its client let it go: its reply is dropped. */
    struct TaskWorker_Client* client;
    /* Its pair's peak_bytes, admitted against the worker's heap; 0 once it
     * was told to close (the worker frees it before reading anything sent
     * after the CLOSE). */
    size_t peak_bytes;
    /* Let go with a message out: CLOSE was posted then, so the dropped
     * reply posts none. */
    int closing;
};

/* The game thread's end of the machinery: one per session. */
struct TaskWorker_Service
{
    struct TaskWorker_StoreConfig config;
    /* Made by TaskWorker_ServiceNewTest: reaches the serialized placement. */
    int test;
    /* The serialized test placement's store and memo. */
    struct TaskWorker_Program* inline_program;
    /* TaskWorker_Inline's memo (TaskWorker_Inline_Keep). */
    struct
    {
        uint32_t key;
        void* value;
        void (*free_value)(void*);
    } inline_kept[TASKWORKER_PROGRAM_KEPT_MAX];
    int inline_kept_count;
    /* The worker thread (platform_worker_thread.h), this service its TASKS
     * channel's sender: the App's (TaskWorker_ServiceUseThread), or one of
     * its own made at the first need (`owns_thread`). `worker` is the
     * thread's platform worker while this channel holds it, NULL otherwise;
     * `thread_generation` the start the program was last configured for. */
    struct ToriPlatform_WorkerThread* thread;
    int owns_thread;
    uint32_t thread_generation;
    struct Platform_Worker* worker;
    int budget_asked;
    struct Platform_WorkerBudget budget;
    /* A worker died: no thread again this session. */
    int worker_lost;
    int threads_allowed;
    uint64_t now_ms;
    uint32_t next_conversation;
    struct TaskWorker_Conversation* conversations;
    int conversation_count;
    int conversation_cap;
    /* The sum of the open conversations' peak_bytes: what the worker's heap
     * must hold at once. */
    size_t admitted_bytes;
    /* Room held for a client that will open (TaskWorker_ClientReserve), so
     * nothing admitted between its plan and its open takes it. */
    size_t reserved_bytes;
    /* Who fires a client's wake: the thread's reply, or a store read. */
    struct ToriRS_TriggerOwner thread_owner;
    struct ToriRS_TriggerOwner store_owner;
    struct TaskWorker_Stats stats;
};

/* ---- shared between the files ------------------------------------------------ */

/* The whole of a wire block, header included: what a platform posts. */
int
taskworker_wire_total(struct TaskWorker_Wire const* wire);

/* Make a worker half of `kind` from `start` (borrowed), reading `program`. */
struct ToriRS_Task*
taskworker_half_new(
    struct TaskWorker_Program* program,
    int kind,
    void const* start,
    int start_size,
    struct TaskWorker_Inbox** inbox_out);

/* Free a worker half, whatever it holds. */
void
taskworker_half_free(
    struct ToriRS_Task* half,
    struct TaskWorker_Inbox* inbox);

/* Hand `message` (borrowed) to a half awaiting one. */
void
taskworker_inbox_deliver(
    struct TaskWorker_Inbox* inbox,
    int op,
    void const* message);

/* The placement has taken the reply: the message is done with. */
void*
taskworker_inbox_take_reply(
    struct TaskWorker_Inbox* inbox,
    int* op);

/* One run of a worker half in `io` (asserts it neither parked nor queued a
 * game IO item). */
int
taskworker_half_run(
    struct ToriRS_Task* half,
    struct ToriRS_IOBatch* io);

int
taskworker_half_ended(int res);

/* The service's thread end (taskworker_threaded.c). */
int
taskworker_threaded_worker_alive(struct TaskWorker_Service* service);

void
taskworker_threaded_let_go(
    struct TaskWorker_Service* service,
    struct TaskWorker_Client* client);

/* Would a conversation of `peak_bytes` get a thread now? Starts nothing.
 * `count_refusal`: count a refusal for room alone (an open's ask, not a
 * probe's). */
int
taskworker_threaded_admits(
    struct TaskWorker_Service* service,
    size_t peak_bytes,
    int count_refusal);

/* The worker to open on, starting one if none runs; NULL when the rule says
 * no thread. */
struct Platform_Worker*
taskworker_threaded_worker(
    struct TaskWorker_Service* service,
    size_t peak_bytes);

/* The client's threaded (and test) side, for the front (taskworker_client.c). */
int
taskworker_threaded_step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

void
taskworker_threaded_close(struct TaskWorker_Client* client);

/* The inline side (taskworker_inline.c). */
int
taskworker_inline_step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

void
taskworker_inline_close(struct TaskWorker_Client* client);

void
taskworker_inline_memo_free(struct TaskWorker_Service* service);

/* Park `task` on the client's wake, primed by `owner` if it is not. */
void
taskworker_client_park(
    struct ToriRS_Task* task,
    struct TaskWorker_Client* client,
    struct ToriRS_TriggerOwner* owner);

/* The serialized placement (taskworker_test_serial.c). */
void
taskworker_serial_fresh_half(struct TaskWorker_Client* client);

void
taskworker_serial_open(struct TaskWorker_Client* client);

int
taskworker_serial_step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client);

#endif
