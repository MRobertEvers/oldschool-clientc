#include "task/kinds/task_archive_bytes.h"

#include <string.h>

_Static_assert(sizeof(int) == sizeof(int32_t), "file ids are copied as they are");

/* `head` with `data` and `file_ids` behind it, copied. */
static struct TaskParcel*
new_answer(
    struct TaskArchiveBytes head,
    char const* data,
    int const* file_ids)
{
    struct TaskLayout layout = { 0 };
    struct TaskParcel* answer;
    TaskOffset at;

    assert(head.size >= 0);
    at = TaskLayout_Add(&layout, sizeof(head));
    head.is_lent = 0;
    head.data = TaskLayout_Add(&layout, (size_t)head.size);
    if( file_ids && head.file_count > 0 )
        head.file_ids = TaskLayout_Add(&layout, (size_t)head.file_count * sizeof(int32_t));
    answer = TaskParcel_New(&layout);
    TaskParcel_Write(answer, at, &head, sizeof(head));
    TaskParcel_Write(answer, head.data, data, (size_t)head.size);
    if( head.file_ids )
        TaskParcel_Write(answer, head.file_ids, file_ids, (size_t)head.file_count * sizeof(int32_t));
    return answer;
}

static struct TaskArchiveBytes
head_of(struct RSCache_Dat2DiskArchive const* archive)
{
    assert(archive);
    return (struct TaskArchiveBytes){ .size = archive->data_size,
                                      .file_count = archive->file_count > 0 ? archive->file_count : 0,
                                      .format = RSCACHE_ARCHIVE_FORMAT_DAT2,
                                      .revision = archive->revision,
                                      .table_id = archive->table_id,
                                      .archive_id = archive->archive_id };
}

struct TaskParcel*
TaskArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive)
{
    return new_answer(head_of(archive), archive->data, archive->file_ids);
}

struct TaskParcel*
TaskArchiveBytes_NewNothing(enum TaskStatus status)
{
    assert(status != TASK_OK);
    return new_answer((struct TaskArchiveBytes){ .status = (int32_t)status }, "", NULL);
}

static struct TaskParcel*
new_lent(
    struct TaskArchiveBytes head,
    void* archive,
    void (*free)(void* archive))
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const answer = TaskParcel_New(&layout);

    head.is_lent = 1;
    TaskParcel_Write(answer, at, &head, sizeof(head));
    TaskParcel_Lend(answer, archive, (size_t)head.size + (size_t)head.file_count * sizeof(int32_t), free);
    return answer;
}

static void
free_dat2(void* archive)
{
    RSCache_Dat2DiskArchiveFree(archive);
}

static void
free_dat1(void* archive)
{
    RSCache_Dat1DiskArchiveFree(archive);
}

static void
free_listing(void* table)
{
    RSCache_ReferenceTableFree(table);
}

struct TaskParcel*
TaskArchiveBytes_Lend(struct RSCache_Dat2DiskArchive* archive)
{
    return new_lent(head_of(archive), archive, free_dat2);
}

struct TaskParcel*
TaskArchiveBytes_LendStored(
    struct RSCache_Dat2DiskArchive* stored,
    int32_t const* key)
{
    struct TaskArchiveBytes head = head_of(stored);

    head.is_stored = 1;
    head.is_keyed = key != NULL;
    if( key )
        memcpy(head.key, key, sizeof(head.key));
    return new_lent(head, stored, free_dat2);
}

struct TaskParcel*
TaskArchiveBytes_Crossing(struct TaskParcel* answer)
{
    struct TaskArchiveBytes const* const head = TASK_PARCEL_READ_ROOT(answer, struct TaskArchiveBytes);
    struct TaskParcel* copy;

    /* A listing has no bytes: it stays. */
    assert(head->is_lent == 0 || answer->lent.free != free_listing);
    if( !head->is_lent )
        return answer;
    copy = new_answer(*head, TaskArchiveBytes_Data(answer), TaskArchiveBytes_Archive(answer, 0u).file_ids);
    TaskParcel_Free(answer);
    return copy;
}

struct TaskParcel*
TaskArchiveBytes_LendDat1(struct RSCache_Dat1DiskArchive* archive)
{
    assert(archive);
    return new_lent((struct TaskArchiveBytes){ .size = archive->data_size,
                        .file_count = archive->file_count > 0 ? archive->file_count : 0,
                        .format = (int32_t)archive->format,
                        .revision = archive->revision },
        archive, free_dat1);
}

struct TaskParcel*
TaskArchiveBytes_LendListing(struct RSCache_ReferenceTable* table)
{
    struct TaskLayout layout = { 0 };
    struct TaskArchiveBytes const head = { .is_lent = 1 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* const answer = TaskParcel_New(&layout);

    assert(table);
    TaskParcel_Write(answer, at, &head, sizeof(head));
    TaskParcel_Lend(answer, table, RSCache_ReferenceTableBytes(table), free_listing);
    return answer;
}

/* ---- reading one ------------------------------------------------------------- */

char*
TaskArchiveBytes_Data(struct TaskParcel const* answer)
{
    struct TaskArchiveBytes const* const head = TASK_PARCEL_READ_ROOT(answer, struct TaskArchiveBytes);

    if( !head->is_lent )
        return (char*)TASK_PARCEL_READ_AT(answer, head->data, char);
    if( head->format == RSCACHE_ARCHIVE_FORMAT_DAT2 )
        return ((struct RSCache_Dat2DiskArchive const*)answer->lent.memory)->data;
    return ((struct RSCache_Dat1DiskArchive const*)answer->lent.memory)->data;
}

struct RSCache_Dat2DiskArchive
TaskArchiveBytes_Archive(
    struct TaskParcel const* answer,
    uint64_t key)
{
    struct TaskArchiveBytes const* const head = TASK_PARCEL_READ_ROOT(answer, struct TaskArchiveBytes);
    struct RSCache_Dat2DiskArchive archive = { .data = TaskArchiveBytes_Data(answer),
        .data_size = head->size,
        .archive_id = TaskArchiveBytes_KeyArchive(key),
        .table_id = TaskArchiveBytes_KeyTable(key),
        .revision = head->revision,
        .file_count = head->file_count };

    if( head->is_lent && head->format == RSCACHE_ARCHIVE_FORMAT_DAT2 )
        archive.file_ids = ((struct RSCache_Dat2DiskArchive const*)answer->lent.memory)->file_ids;
    else if( head->file_ids )
        archive.file_ids = (int*)TASK_PARCEL_READ_AT(answer, head->file_ids, int);
    return archive;
}
