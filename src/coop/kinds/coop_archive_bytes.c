#include "coop/kinds/coop_archive_bytes.h"

_Static_assert(sizeof(int) == sizeof(int32_t), "file ids are copied as they are");

static struct CoopParcel*
new_answer(
    char const* data,
    int size,
    int const* file_ids,
    int file_count,
    int revision,
    enum RSCache_ArchiveFormat format)
{
    struct CoopLayout layout = { 0 };
    struct CoopArchiveBytes head = { 0 };
    struct CoopParcel* answer;
    CoopOffset at;

    assert(size >= 0);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.size = size;
    head.file_count = file_count > 0 ? file_count : 0;
    head.format = format;
    head.revision = revision;
    head.data = CoopLayout_Add(&layout, (size_t)head.size);
    if( file_ids && head.file_count > 0 )
        head.file_ids = CoopLayout_Add(&layout, (size_t)head.file_count * sizeof(int32_t));
    answer = CoopParcel_New(&layout);
    CoopParcel_Write(answer, at, &head, sizeof(head));
    CoopParcel_Write(answer, head.data, data, (size_t)head.size);
    if( head.file_ids )
        CoopParcel_Write(answer, head.file_ids, file_ids, (size_t)head.file_count * sizeof(int32_t));
    return answer;
}

struct CoopParcel*
CoopArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive)
{
    assert(archive);
    return new_answer(
        archive->data, archive->data_size, archive->file_ids, archive->file_count, archive->revision,
        RSCACHE_ARCHIVE_FORMAT_DAT2);
}

struct CoopParcel*
CoopArchiveBytes_NewPacked(
    void const* container,
    int size)
{
    assert(container);
    assert(size > 0);
    return new_answer(container, size, NULL, 0, 0, RSCACHE_ARCHIVE_FORMAT_DAT2);
}

struct CoopParcel*
CoopArchiveBytes_NewDat1(struct RSCache_Dat1DiskArchive const* archive)
{
    assert(archive);
    return new_answer(
        archive->data, archive->data_size, NULL, archive->file_count, archive->revision, archive->format);
}

struct CoopParcel*
CoopArchiveBytes_NewNothing(enum CoopStatus status)
{
    struct CoopParcel* const answer = new_answer("", 0, NULL, 0, 0, RSCACHE_ARCHIVE_FORMAT_DAT2);

    assert(status != COOP_OK);
    COOP_PARCEL_ROOT(answer, struct CoopArchiveBytes)->status = (int32_t)status;
    return answer;
}

static struct CoopParcel*
new_lent(
    struct CoopArchiveBytes head,
    void* archive,
    void (*free)(void* archive))
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* const answer = CoopParcel_New(&layout);

    head.is_lent = 1;
    CoopParcel_Write(answer, at, &head, sizeof(head));
    CoopParcel_Lend(answer, archive, (size_t)head.size + (size_t)head.file_count * sizeof(int32_t), free);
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

struct CoopParcel*
CoopArchiveBytes_Lend(struct RSCache_Dat2DiskArchive* archive)
{
    assert(archive);
    return new_lent((struct CoopArchiveBytes){ .size = archive->data_size,
                        .file_count = archive->file_count > 0 ? archive->file_count : 0,
                        .format = RSCACHE_ARCHIVE_FORMAT_DAT2,
                        .revision = archive->revision },
        archive, free_dat2);
}

struct CoopParcel*
CoopArchiveBytes_LendDat1(struct RSCache_Dat1DiskArchive* archive)
{
    assert(archive);
    return new_lent((struct CoopArchiveBytes){ .size = archive->data_size,
                        .file_count = archive->file_count > 0 ? archive->file_count : 0,
                        .format = (int32_t)archive->format,
                        .revision = archive->revision },
        archive, free_dat1);
}

static void
free_listing(void* table)
{
    RSCache_ReferenceTableFree(table);
}

struct CoopParcel*
CoopArchiveBytes_LendListing(struct RSCache_ReferenceTable* table)
{
    struct CoopLayout layout = { 0 };
    struct CoopArchiveBytes const head = { .is_lent = 1 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* const answer = CoopParcel_New(&layout);

    assert(table);
    CoopParcel_Write(answer, at, &head, sizeof(head));
    CoopParcel_Lend(answer, table, RSCache_ReferenceTableBytes(table), free_listing);
    return answer;
}

/* ---- reading one ------------------------------------------------------------- */

char*
CoopArchiveBytes_Data(struct CoopParcel const* answer)
{
    struct CoopArchiveBytes const* const head = COOP_PARCEL_READ_ROOT(answer, struct CoopArchiveBytes);

    if( !head->is_lent )
        return (char*)COOP_PARCEL_READ_AT(answer, head->data, char);
    if( head->format == RSCACHE_ARCHIVE_FORMAT_DAT2 )
        return ((struct RSCache_Dat2DiskArchive const*)answer->lent.memory)->data;
    return ((struct RSCache_Dat1DiskArchive const*)answer->lent.memory)->data;
}

struct RSCache_Dat2DiskArchive
CoopArchiveBytes_Archive(
    struct CoopParcel const* answer,
    uint64_t key)
{
    struct CoopArchiveBytes const* const head = COOP_PARCEL_READ_ROOT(answer, struct CoopArchiveBytes);
    struct RSCache_Dat2DiskArchive archive = { .data = CoopArchiveBytes_Data(answer),
        .data_size = head->size,
        .archive_id = CoopArchiveBytes_KeyArchive(key),
        .table_id = CoopArchiveBytes_KeyTable(key),
        .revision = head->revision,
        .file_count = head->file_count };

    if( head->is_lent )
        archive.file_ids = ((struct RSCache_Dat2DiskArchive const*)answer->lent.memory)->file_ids;
    else if( head->file_ids )
        archive.file_ids = (int*)COOP_PARCEL_READ_AT(answer, head->file_ids, int);
    return archive;
}
