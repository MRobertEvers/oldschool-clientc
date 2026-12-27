#include "coop/kinds/coop_archive_bytes.h"

_Static_assert(sizeof(int) == sizeof(int32_t), "file ids are copied as they are");

static struct CoopParcel*
new_answer(
    char const* data,
    int size,
    int const* file_ids,
    int file_count,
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
        archive->data, archive->data_size, archive->file_ids, archive->file_count, RSCACHE_ARCHIVE_FORMAT_DAT2);
}

struct CoopParcel*
CoopArchiveBytes_NewDat1(struct RSCache_Dat1DiskArchive const* archive)
{
    assert(archive);
    return new_answer(archive->data, archive->data_size, NULL, archive->file_count, archive->format);
}
