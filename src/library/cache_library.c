#include "library/cache_library_internal.h"

#include "engine/cache_provider.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* ---- a library ------------------------------------------------------------ */

struct CacheLibrary*
CacheLibrary_New(void)
{
    struct CacheLibrary* const library = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*library));

    assert(library);
    ToriRS_TriggerOwner_Init(&library->client, TORIRS_OWNER_EXTERNAL, "client's library");
    return library;
}

struct CacheLibrary*
CacheLibrary_NewWorker(void)
{
    return CacheLibrary_New();
}

void
CacheLibrary_Free(struct CacheLibrary* library)
{
    if( !library )
        return;
    if( !library->provider )
        CacheLibraryWorker_Close(library);
    assert(!library->tasks);
    for( int i = 0; i < library->answer_count; i++ )
        CoopParcel_Free(library->answers[i].msg.parcel);
    ToriMem_Free(ToriMem_Assets(), library->answers);
    ToriMem_Free(ToriMem_Assets(), library->holders);
    CoopPort_Clear(&library->needs);
    ToriRS_TriggerOwner_End(&library->client, 0);
    ToriMem_Free(ToriMem_Assets(), library);
}

/* ---- who holds what ------------------------------------------------------- */

static void
let_go(
    struct CacheLibrary* library,
    struct CoopMsg const* msg)
{
    for( int i = library->holder_count - 1; i >= 0; i-- )
    {
        struct CacheLibraryHolder const holder = library->holders[i];

        if( holder.owner != msg->owner || holder.id != msg->id || holder.run != msg->run )
            continue;
        library->holders[i] = library->holders[--library->holder_count];
        if( library->provider )
            CacheProvider_TrimRelease(library->provider);
        else
            CacheLibraryWorker_LetGo(holder.records);
    }
}

void
CacheLibrary_Answer(
    struct CacheLibraryTask* self,
    struct CacheProvider* provider,
    struct CoopParcel* have)
{
    struct CacheLibrary* const library = self->library;
    struct CoopMsg msg = self->msg;

    assert(have);
    msg.type = COOP_MSG_HAVE;
    msg.parcel = have;
    /* The client answers a worker's library, which holds its own. */
    if( !library->provider || self->msg.loop == 0 )
    {
        if( library->holder_count == library->holder_capacity )
        {
            library->holder_capacity = library->holder_capacity ? library->holder_capacity * 2 : 16;
            library->holders = ToriMem_Realloc(
                ToriMem_Assets(),
                library->holders,
                (size_t)library->holder_capacity * sizeof(*library->holders));
            assert(library->holders);
        }
        library->holders[library->holder_count++] =
            (struct CacheLibraryHolder){ msg.owner, msg.id, msg.run, self->records };
        CacheProvider_TrimHold(provider);
    }
    if( library->answer_count == library->answer_capacity )
    {
        library->answer_capacity = library->answer_capacity ? library->answer_capacity * 2 : 16;
        library->answers = ToriMem_Realloc(
            ToriMem_Assets(),
            library->answers,
            (size_t)library->answer_capacity * sizeof(*library->answers));
        assert(library->answers);
    }
    library->answers[library->answer_count++] = (struct CacheLibraryAnswer){ msg, provider };
}

/* ---- messages ------------------------------------------------------------- */

void
CacheLibrary_Take(
    struct CacheLibrary* library,
    struct CoopMsg msg,
    int* join)
{
    assert(library);
    if( msg.type == COOP_MSG_LET_GO )
        let_go(library, &msg);
    else if( msg.type == COOP_MSG_HAVE )
    {
        assert(!library->provider);
        CacheLibraryWorker_Told(library, msg);
    }
    else
    {
        assert(msg.type == COOP_MSG_NEED);
        assert(msg.parcel);
        if( library->provider )
            library->meet(library, msg, join);
        else
            CacheLibraryWorker_Meet(library, msg);
    }
}

int
CacheLibrary_NextHave(
    struct CacheLibrary* library,
    struct CoopMsg* have,
    void** records)
{
    assert(library);
    assert(have);
    assert(records);
    if( library->answer_count == 0 )
        return 0;
    *have = library->answers[0].msg;
    *records = library->answers[0].records;
    library->answer_count--;
    memmove(
        library->answers,
        library->answers + 1,
        (size_t)library->answer_count * sizeof(*library->answers));
    return 1;
}

int
CacheLibrary_NextNeed(
    struct CacheLibrary* library,
    struct CoopMsg* need)
{
    assert(library);
    assert(need);
    return CoopPort_Take(&library->needs, need);
}

/* ---- a need being met ----------------------------------------------------- */

struct CacheLibraryTask*
CacheLibraryTask_Add(
    struct CacheLibrary* library,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TaskVTable* vtable,
    struct CoopMsg msg,
    int* join)
{
    struct CacheLibraryTask* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = vtable;
    strcpy(self->task.name, "CacheLibrary");
    self->library = library;
    self->msg = msg;
    self->next = library->tasks;
    if( self->next )
        self->next->prev = self;
    library->tasks = self;
    ToriRS_Trigger_Init(&self->answered, "the client's answer");
    PT_INIT(&self->pt);
    if( join )
        (void)ToriRS_TaskQueue_AddParallelPoolSubTask(queue, &self->task, join);
    else
        ToriRS_TaskQueue_Add(queue, &self->task);
    return self;
}

void
CacheLibraryTask_End(
    struct CacheLibraryTask* self,
    struct Assets* assets)
{
    if( self->pending > 0 )
        Assets_Unjoin(assets, &self->pending);
    WorldLoadGatherOut_Reset(&self->out);
    ToriRS_Trigger_Retire(&self->answered);
    ToriMem_Free(ToriMem_Assets(), self->asked);
    ToriMem_Free(ToriMem_Assets(), self->outcomes);
    ToriMem_Free(ToriMem_Assets(), self->nowhere);
    CoopParcel_Free(self->told);
    CoopParcel_Free(self->msg.parcel);
    if( self->prev )
        self->prev->next = self->next;
    else
        self->library->tasks = self->next;
    if( self->next )
        self->next->prev = self->prev;
    ToriMem_Free(ToriMem_Assets(), self);
}

void
CacheLibraryTask_Ask(
    struct CacheLibraryTask* self,
    struct Assets* assets,
    struct CacheLibraryRecord const* records,
    int count)
{
    size_t const n = (size_t)(count > 0 ? count : 1);

    assert(self->pending == 0);
    ToriMem_Free(ToriMem_Assets(), self->asked);
    ToriMem_Free(ToriMem_Assets(), self->outcomes);
    self->asked = ToriMem_Alloc(ToriMem_Assets(), n * sizeof(*self->asked));
    self->outcomes = ToriMem_Alloc(ToriMem_Assets(), n * sizeof(*self->outcomes));
    assert(self->asked);
    assert(self->outcomes);
    self->asked_count = count;
    for( int i = 0; i < count; i++ )
    {
        self->asked[i] = AssetKey_Make(records[i].kind, records[i].id, records[i].variant);
        (void)Assets_AwaitOutcome(assets, self->asked[i], &self->pending, &self->outcomes[i]);
    }
}

void
CacheLibraryTask_Gather(
    struct CacheLibraryTask* self,
    struct CacheProvider* provider,
    struct ToriRS_TaskQueue* queue,
    int textures_listed)
{
    struct CacheLibraryNeed const* const need = CacheLibraryTask_Need(self);
    int squares[CACHE_LIBRARY_SQUARES_MAX * 2];

    assert(need->what == CACHE_LIBRARY_WINDOW);
    assert(need->square_count <= CACHE_LIBRARY_SQUARES_MAX);
    for( int i = 0; i < need->square_count * 2; i++ )
        squares[i] = need->squares[i];
    WorldLoadGatherOut_Reset(&self->out);
    self->out.textures_listed = textures_listed;
    self->out.models_listed = 1;
    memset(&self->report, 0, sizeof(self->report));
    self->gather = CreateTask_WorldGatherFor(
        provider,
        queue,
        squares,
        need->square_count,
        need->zone_x,
        need->zone_z,
        need->scene_size,
        need->instance ? need->templates : NULL,
        &self->report,
        &self->out);
    (void)Task_SpawnOn(&self->task, queue, self->gather, &self->gather_join);
}

int
CacheLibrary_Owns(
    struct CacheLibrary const* library,
    struct ToriRS_Task const* task)
{
    assert(library);
    assert(task);
    return library->tasks_vtable && task->vtable == library->tasks_vtable;
}
