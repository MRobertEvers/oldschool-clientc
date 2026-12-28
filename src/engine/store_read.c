#include "engine/store_read.h"

#include "task/workers/task_workers.h"
#include "task/kinds/task_archive_read.h"
#include "engine/cache_provider.h"
#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct Task_StoreRead
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    struct StoreRead* read;
    struct SealedAnswer answer;
};

/* The desk's name for reading `key`, or 0 for a key too long to be one: the
 * store still reads it once. */
static uint64_t
share_of(uint64_t key)
{
    return key + 1u < (uint64_t)1 << 56 ? key + 1u : 0u;
}

static enum ToriRS_TaskStep
Task_StoreRead_Step(
    struct ToriRS_Task* task_base,
    struct ToriRS_Pass* pass)
{
    struct Task_StoreRead* const task = (struct Task_StoreRead*)task_base;

    PT_BEGIN(&task->pt);
    TASK_AWAIT_TASK(task,
        CreateTask_SealedNow(task->provider->task_workers, TASK_KIND_ARCHIVE_READ, share_of(task->read->key),
            TaskArchiveRead_In(&task->read->key, 1), &task->answer));
    task->read->answer = task->answer.part;
    if( TASK_PARCEL_READ_ROOT(task->read->answer, struct TaskArchiveBytes)->status == TASK_NOT_RESIDENT )
        ToriRS_TaskNotResident(&task->task);
    PT_END(&task->pt);
}

static void
Task_StoreRead_Free(struct ToriRS_Task* task_base)
{
    ToriMem_Free(ToriMem_Assets(), task_base);
}

static struct ToriRS_TaskVTable Task_StoreRead_VTable = {
    .step = Task_StoreRead_Step,
    .free = Task_StoreRead_Free,
};

struct ToriRS_Task*
CreateTask_StoreRead(
    struct CacheProvider* provider,
    uint64_t key,
    struct StoreRead* read)
{
    struct Task_StoreRead* const task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));

    assert(task);
    assert(provider);
    assert(provider->task_workers);
    assert(read);
    assert(!read->answer);
    read->key = key;
    task->task.vtable = &Task_StoreRead_VTable;
    strcpy(task->task.name, "StoreRead");
    task->provider = provider;
    task->read = read;
    PT_INIT(&task->pt);
    return &task->task;
}

static struct TaskArchiveBytes const*
bytes_of(struct StoreRead const* read)
{
    struct TaskArchiveBytes const* head;

    assert(read);
    assert(read->answer);
    head = TASK_PARCEL_READ_ROOT(read->answer, struct TaskArchiveBytes);
    return head->status == TASK_OK ? head : NULL;
}

enum TaskStatus
StoreRead_Status(struct StoreRead const* read)
{
    assert(read);
    assert(read->answer);
    return (enum TaskStatus)TASK_PARCEL_READ_ROOT(read->answer, struct TaskArchiveBytes)->status;
}

struct RSCache_Dat2DiskArchive*
StoreRead_Dat2(struct StoreRead* read)
{
    if( !bytes_of(read) )
        return NULL;
    read->dat2 = TaskArchiveBytes_Archive(read->answer, read->key);
    return &read->dat2;
}

struct RSCache_Dat2DiskArchive*
StoreRead_KeepDat2(struct StoreRead* read)
{
    struct RSCache_Dat2DiskArchive const* const borrowed = StoreRead_Dat2(read);
    struct RSCache_Dat2DiskArchive* kept = NULL;

    if( borrowed && read->answer->lent.free )
    {
        kept = read->answer->lent.memory;
        RSCache_Dat2DiskArchiveRetain(kept);
    }
    else if( borrowed )
    {
        kept = RSCACHE_CALLOC(1, sizeof(*kept));
        assert(kept);
        *kept = *borrowed;
        kept->data = RSCACHE_MALLOC((size_t)borrowed->data_size + 1u);
        assert(kept->data);
        memcpy(kept->data, borrowed->data, (size_t)borrowed->data_size);
        if( borrowed->file_ids )
        {
            kept->file_ids = RSCACHE_MALLOC((size_t)borrowed->file_count * sizeof(int));
            assert(kept->file_ids);
            memcpy(kept->file_ids, borrowed->file_ids, (size_t)borrowed->file_count * sizeof(int));
        }
    }
    StoreRead_End(read);
    return kept;
}

char*
StoreRead_Dat1(
    struct StoreRead const* read,
    int* size)
{
    struct TaskArchiveBytes const* const head = bytes_of(read);

    assert(size);
    *size = head ? head->size : 0;
    return head ? TaskArchiveBytes_Data(read->answer) : NULL;
}

struct RSCache_FileListDat*
StoreRead_Jagfile(struct StoreRead const* read)
{
    struct TaskArchiveBytes const* const head = bytes_of(read);

    return head ? RSCache_FileListDatNewFromDecode(TaskArchiveBytes_Data(read->answer), head->size) : NULL;
}

struct RSCache_Dat1AnimBaseFrames*
StoreRead_AnimBaseFrames(struct StoreRead const* read)
{
    struct TaskArchiveBytes const* const head = bytes_of(read);

    return head ? RSCache_Dat1AnimBaseFramesNewDecode(TaskArchiveBytes_Data(read->answer), head->size) : NULL;
}

struct RSCache_ReferenceTable*
StoreRead_TakeListing(struct StoreRead* read)
{
    struct RSCache_ReferenceTable* table = NULL;

    if( bytes_of(read) )
        table = RSCache_ReferenceTableShare(read->answer->lent.memory);
    StoreRead_End(read);
    return table;
}

void
StoreRead_End(struct StoreRead* read)
{
    assert(read);
    TaskParcel_Free(read->answer);
    read->answer = NULL;
}
