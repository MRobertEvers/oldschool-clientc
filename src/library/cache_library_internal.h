#ifndef CACHE_LIBRARY_INTERNAL_H
#define CACHE_LIBRARY_INTERNAL_H

/* What the client's half and a worker's half of the library share. */

#include "task/asyncio.h"
#include "task/task_port.h"
#include "engine/asset_requests.h"
#include "engine/world_builder/world_gather.h"
#include "library/cache_library.h"

struct CacheLibraryRecords;

/* A task and the records it was given. */
struct CacheLibraryHolder
{
    int32_t owner;
    int32_t id;
    int32_t run;
    struct CacheLibraryRecords* records;
};

/* A HAVE, with where its records are. */
struct CacheLibraryAnswer
{
    struct TaskMsg msg;
    void* records;
};

struct CacheLibrary
{
    /* The client's: what it borrows. NULL provider: a worker's. */
    struct CacheProvider* provider;
    struct ToriDraw_Scene* const* scene;
    struct ToriRS_TaskQueue* queue;
    /* Its half (cache_library_client.c), which a worker's program links none
     * of: what meets a NEED, and the vtable of the tasks that do. */
    void (*meet)(
        struct CacheLibrary* library,
        struct TaskMsg msg,
        int* join);
    struct ToriRS_TaskVTable const* tasks_vtable;
    /* A worker's: the cache it has open, and before it those that a task still
     * uses. */
    struct CacheLibraryRecords* open;
    /* Whom its tasks wait for: the client; or, the client's own, the store that
     * writes what they loaded. */
    struct ToriRS_TriggerOwner client;
    struct CacheLibraryHolder* holders;
    int holder_count;
    int holder_capacity;
    struct CacheLibraryAnswer* answers;
    int answer_count;
    int answer_capacity;
    struct TaskPort needs;
    /* Tasks of its own that have not ended. */
    struct CacheLibraryTask* tasks;
};

/* A need being met. */
struct CacheLibraryTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheLibrary* library;
    struct CacheLibraryTask* prev;
    struct CacheLibraryTask* next;
    /* The need, and what it says. */
    struct TaskMsg msg;
    /* A worker's: where it reads. */
    struct CacheLibraryRecords* records;
    /* Loads it waits for, and how each of `asked` ended. */
    int pending;
    struct AssetKey* asked;
    enum AssetOutcome* outcomes;
    int asked_count;
    /* The client's, for a worker: of `asked`, the squares that nobody has a key
     * of (NULL: this cache's need none); the one being asked about. */
    unsigned char* keyless;
    int key_at;
    struct ToriRS_IOAsk key_ask;
    /* A window's gather. */
    int gather_join;
    struct ToriRS_Task* gather;
    struct WorldGatherOut out;
    /* A worker's: the records it waits for the client to store, what the
     * client answered, and how often it was asked for as many. */
    struct ToriRS_Trigger answered;
    struct TaskParcel* told;
    int waits;
    /* Of what it asked for, what the client cannot have either. */
    struct CacheLibraryRecord* nowhere;
    int nowhere_count;
    int lacking;
    int stale;
    int rounds;
    /* The client's, for a worker: the store's writes up to here, when they have
     * landed, and how often that was looked for. */
    uint32_t store_serial;
    struct ToriRS_Trigger stored;
    int store_looks;
};

static inline struct CacheLibraryNeed const*
CacheLibraryTask_Need(struct CacheLibraryTask const* self)
{
    return TASK_PARCEL_READ_ROOT(self->msg.parcel, struct CacheLibraryNeed);
}

/* Queue a task that meets `msg` (its parcel taken) on `queue`; its end is
 * counted on `join`, when there is one. */
struct CacheLibraryTask*
CacheLibraryTask_Add(
    struct CacheLibrary* library,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TaskVTable* vtable,
    struct TaskMsg msg,
    int* join);

/* The part of its free that both halves have. */
void
CacheLibraryTask_End(
    struct CacheLibraryTask* self,
    struct Assets* assets);

/* Ask `assets` for `count` records, their outcomes kept. */
void
CacheLibraryTask_Ask(
    struct CacheLibraryTask* self,
    struct Assets* assets,
    struct CacheLibraryRecord const* records,
    int count);

/* The gather of the window `need` is, on `queue`. */
void
CacheLibraryTask_Gather(
    struct CacheLibraryTask* self,
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue,
    int textures_listed);

/* Say `have` to `self`'s loop; its task holds the records now. */
void
CacheLibrary_Answer(
    struct CacheLibraryTask* self,
    struct CacheProvider* provider,
    struct TaskParcel* have);

/* What both kinds start from. */
struct CacheLibrary*
CacheLibrary_New(void);

/* A worker's half. */
void
CacheLibraryWorker_Meet(
    struct CacheLibrary* library,
    struct TaskMsg msg);
void
CacheLibraryWorker_Told(
    struct CacheLibrary* library,
    struct TaskMsg msg);
void
CacheLibraryWorker_LetGo(struct CacheLibraryRecords* records);
void
CacheLibraryWorker_Close(struct CacheLibrary* library);

#endif
