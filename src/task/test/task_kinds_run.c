#include "task/test/task_kinds_run.h"

#include "task/task_clock.h"
#include "task/task_hub.h"
#include "task/kinds/task_archive_bytes.h"
#include "task/kinds/task_kinds.h"
#include "mem/torirs_mem.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- the set -------------------------------------------------------------- */

void
KindsSet_Add(
    struct KindsSet* set,
    int kind,
    struct TaskParcel* in)
{
    assert(set->case_count < KINDS_CASES_MAX);
    set->cases[set->case_count].kind = kind;
    set->cases[set->case_count++].in = in;
}

void
KindsSet_Free(struct KindsSet* set)
{
    for( int i = 0; i < set->case_count; i++ )
        TaskParcel_Free(set->cases[i].in);
    for( int i = 0; i < set->key_count; i++ )
        TaskParcel_Free(set->bytes[i]);
    memset(set, 0, sizeof(*set));
}

/* A row of the file; its parcel's bytes, header and all, follow. */
struct SavedRow
{
    uint64_t key;
    /* -1: a key's bytes. */
    int32_t kind;
    uint32_t want;
};

void*
KindsSet_Save(
    struct KindsSet const* set,
    size_t* bytes)
{
    char* saved = NULL;
    size_t size = 0;

    for( int i = 0; i < set->case_count + set->key_count; i++ )
    {
        int const is_key = i >= set->case_count;
        int const at = is_key ? i - set->case_count : i;
        struct TaskParcel const* const parcel = is_key ? set->bytes[at] : set->cases[at].in;
        struct SavedRow row = { 0 };

        row.kind = is_key ? -1 : set->cases[at].kind;
        row.key = is_key ? set->keys[at] : 0;
        row.want = is_key ? 0 : set->cases[at].want;
        saved = realloc(saved, size + sizeof(row) + parcel->size);
        assert(saved);
        memcpy(saved + size, &row, sizeof(row));
        memcpy(saved + size + sizeof(row), parcel, parcel->size);
        size += sizeof(row) + parcel->size;
    }
    *bytes = size;
    return saved;
}

void
KindsSet_Load(
    struct KindsSet* set,
    void const* saved,
    size_t bytes)
{
    char const* at = saved;
    char const* const end = at + bytes;

    memset(set, 0, sizeof(*set));
    while( at < end )
    {
        struct SavedRow row;
        struct TaskParcel head;
        struct TaskLayout layout;
        struct TaskParcel* parcel;

        memcpy(&row, at, sizeof(row));
        at += sizeof(row);
        memcpy(&head, at, sizeof(head));
        layout.size = head.size;
        parcel = TaskParcel_New(&layout);
        memcpy(parcel + 1, at + sizeof(head), head.size - sizeof(head));
        at += head.size;
        if( row.kind < 0 )
        {
            assert(set->key_count < KINDS_STORE_MAX);
            set->keys[set->key_count] = row.key;
            set->bytes[set->key_count++] = parcel;
            continue;
        }
        KindsSet_Add(set, row.kind, parcel);
        set->cases[set->case_count - 1].want = row.want;
    }
}

/* ---- a run ---------------------------------------------------------------- */

struct KindsRun
{
    struct KindsSet const* set;
    /* An answer is lent, as the game's own thread is given it. */
    int lends;
    struct TaskHub hub;
    struct TaskDesk desk;
    struct TaskAwait awaits[KINDS_CASES_MAX];
    uint32_t hash[KINDS_CASES_MAX];
    int parts[KINDS_CASES_MAX];
};

struct KindsRun*
KindsRun_New(
    struct KindsSet const* set,
    struct TaskCarrier* carrier)
{
    struct KindsRun* const run = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*run));

    assert(run);
    run->set = set;
    run->lends = !carrier;
    TaskHub_Init(&run->hub, TaskKinds(), TASK_KIND_COUNT, 8u << 20, 1u << 18, carrier);
    TaskDesk_Init(&run->desk, 0);
    TaskHub_AddDesk(&run->hub, &run->desk);
    if( carrier )
        TaskDispatch_SetRoom(&run->hub.dispatch, 1, 16u << 20);
    for( int i = 0; i < set->case_count; i++ )
    {
        run->hash[i] = 2166136261u;
        TaskDesk_Await(&run->desk, set->cases[i].kind, 0, TaskParcel_Copy(set->cases[i].in), 0,
            &run->awaits[i]);
    }
    return run;
}

static uint32_t
add_part(
    uint32_t hash,
    struct TaskParcel const* part)
{
    unsigned char const* const bytes = (unsigned char const*)(part + 1);

    for( size_t i = 0; i < part->size - sizeof(*part); i++ )
        hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}

/* A part that is an archive, as it is read: a lent one is not in the parcel. */
static uint32_t
add_archive(
    uint32_t hash,
    struct TaskParcel const* part)
{
    struct RSCache_Dat2DiskArchive const archive = TaskArchiveBytes_Archive(part, 0u);

    for( int i = 0; i < archive.data_size; i++ )
        hash = (hash ^ (unsigned char)archive.data[i]) * 16777619u;
    for( int i = 0; archive.file_ids && i < archive.file_count; i++ )
        hash = (hash ^ (uint32_t)archive.file_ids[i]) * 16777619u;
    return (hash ^ (uint32_t)archive.revision) * 16777619u;
}

static int
is_archive(int kind)
{
    return kind == TASK_KIND_ARCHIVE_READ || kind == TASK_KIND_ARCHIVE_UNPACK;
}

/* The bytes as an archive of its own, lent. */
static struct TaskParcel*
new_lent(
    struct TaskParcel const* bytes,
    uint64_t key)
{
    struct RSCache_Dat2DiskArchive const from = TaskArchiveBytes_Archive(bytes, key);
    struct RSCache_Dat2DiskArchive* const archive = RSCACHE_MALLOC(sizeof(*archive));

    assert(archive);
    *archive = from;
    archive->data = RSCACHE_MALLOC((size_t)from.data_size + 1u);
    assert(archive->data);
    memcpy(archive->data, from.data, (size_t)from.data_size);
    if( from.file_ids )
    {
        archive->file_ids = RSCACHE_MALLOC((size_t)from.file_count * sizeof(int));
        assert(archive->file_ids);
        memcpy(archive->file_ids, from.file_ids, (size_t)from.file_count * sizeof(int));
    }
    return TaskArchiveBytes_Lend(archive);
}

static void
answer(
    struct KindsRun* run,
    uint64_t key)
{
    for( int i = 0; i < run->set->key_count; i++ )
        if( run->set->keys[i] == key )
        {
            TaskStore_Arrive(&run->hub.store, key, TASK_OK,
                run->lends ? new_lent(run->set->bytes[i], key) : TaskParcel_Copy(run->set->bytes[i]));
            return;
        }
    TaskStore_Arrive(&run->hub.store, key, TASK_ABSENT, NULL);
}

int
KindsRun_Step(struct KindsRun* run)
{
    uint64_t const end_us = TaskClock_NowUs() + 2000u;
    struct TaskAwait* await;
    struct TaskRun* here;
    uint64_t key;
    int ended = 0;

    do
    {
        (void)TaskHub_Listen(&run->hub);
        (void)TaskHub_Turn(&run->hub);
        while( TaskStore_NextRead(&run->hub.store, 1, &key) || TaskStore_NextRead(&run->hub.store, 0, &key) )
            answer(run, key);
        while( (await = TaskDesk_NextWoken(&run->desk)) )
        {
            int const at = (int)(await - run->awaits);
            struct TaskParcel* part;

            while( (part = TaskAwait_TakePart(await, 0)) )
            {
                run->hash[at] = is_archive(run->set->cases[at].kind) ? add_archive(run->hash[at], part)
                                                                                : add_part(run->hash[at], part);
                run->parts[at]++;
                TaskParcel_Free(part);
            }
        }
        here = TaskLoop_Next(&run->hub.here, 0, 0);
        if( here )
            TaskLoop_Step(&run->hub.here, here);
    } while( here && TaskClock_NowUs() < end_us );
    for( int i = 0; i < run->set->case_count; i++ )
        ended += run->awaits[i].waiting == 0;
    return ended;
}

uint32_t
KindsRun_Hash(
    struct KindsRun const* run,
    int at,
    int* parts)
{
    *parts = run->parts[at];
    return run->hash[at];
}

void
KindsRun_Counts(
    struct KindsRun const* run,
    int* here,
    int* worker,
    int* again)
{
    *here = run->hub.dispatch.given_here;
    *worker = run->hub.dispatch.given_worker;
    *again = run->hub.dispatch.run_again;
}

void
KindsRun_Free(struct KindsRun* run)
{
    for( int i = 0; i < run->set->case_count; i++ )
        TaskDesk_LetGo(&run->desk, &run->awaits[i]);
    TaskDesk_Clear(&run->desk);
    TaskHub_Clear(&run->hub);
    ToriMem_Free(ToriMem_Assets(), run);
}
