#include "coop/kinds/coop_archive_bytes.h"

#include <string.h>

_Static_assert(sizeof(int) == sizeof(int32_t), "file ids are copied as they are");

/* `head` with `data` and `file_ids` behind it, copied. */
static struct CoopParcel*
new_answer(
    struct CoopArchiveBytes head,
    char const* data,
    int const* file_ids)
{
    struct CoopLayout layout = { 0 };
    struct CoopParcel* answer;
    CoopOffset at;

    assert(head.size >= 0);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.is_lent = 0;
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

static struct CoopArchiveBytes
head_of(struct RSCache_Dat2DiskArchive const* archive)
{
    assert(archive);
    return (struct CoopArchiveBytes){ .size = archive->data_size,
                                      .file_count = archive->file_count > 0 ? archive->file_count : 0,
                                      .format = RSCACHE_ARCHIVE_FORMAT_DAT2,
                                      .revision = archive->revision,
                                      .table_id = archive->table_id,
                                      .archive_id = archive->archive_id };
}

struct CoopParcel*
CoopArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive)
{
    return new_answer(head_of(archive), archive->data, archive->file_ids);
}

struct CoopParcel*
CoopArchiveBytes_NewNothing(enum CoopStatus status)
{
    assert(status != COOP_OK);
    return new_answer((struct CoopArchiveBytes){ .status = (int32_t)status }, "", NULL);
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

static void
free_listing(void* table)
{
    RSCache_ReferenceTableFree(table);
}

struct CoopParcel*
CoopArchiveBytes_Lend(struct RSCache_Dat2DiskArchive* archive)
{
    return new_lent(head_of(archive), archive, free_dat2);
}

struct CoopParcel*
CoopArchiveBytes_LendStored(
    struct RSCache_Dat2DiskArchive* stored,
    int32_t const* key)
{
    struct CoopArchiveBytes head = head_of(stored);

    head.is_stored = 1;
    head.is_keyed = key != NULL;
    if( key )
        memcpy(head.key, key, sizeof(head.key));
    return new_lent(head, stored, free_dat2);
}

struct CoopParcel*
CoopArchiveBytes_Crossing(struct CoopParcel* answer)
{
    struct CoopArchiveBytes const* const head = COOP_PARCEL_READ_ROOT(answer, struct CoopArchiveBytes);
    struct CoopParcel* copy;

    /* A listing has no bytes: it stays. */
    assert(head->is_lent == 0 || answer->lent.free != free_listing);
    if( !head->is_lent )
        return answer;
    copy = new_answer(*head, CoopArchiveBytes_Data(answer), CoopArchiveBytes_Archive(answer, 0u).file_ids);
    CoopParcel_Free(answer);
    return copy;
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

    if( head->is_lent && head->format == RSCACHE_ARCHIVE_FORMAT_DAT2 )
        archive.file_ids = ((struct RSCache_Dat2DiskArchive const*)answer->lent.memory)->file_ids;
    else if( head->file_ids )
        archive.file_ids = (int*)COOP_PARCEL_READ_AT(answer, head->file_ids, int);
    return archive;
}
