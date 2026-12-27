#include "coop/kinds/coop_archive_bytes.h"

_Static_assert(sizeof(int) == sizeof(int32_t), "file ids are copied as they are");

struct CoopParcel*
CoopArchiveBytes_New(struct RSCache_Dat2DiskArchive const* archive)
{
    struct CoopLayout layout = { 0 };
    struct CoopArchiveBytes head = { 0 };
    struct CoopParcel* answer;
    CoopOffset at;

    assert(archive);
    assert(archive->data_size >= 0);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.size = archive->data_size;
    head.file_count = archive->file_count > 0 ? archive->file_count : 0;
    head.data = CoopLayout_Add(&layout, (size_t)head.size);
    if( archive->file_ids && head.file_count > 0 )
        head.file_ids = CoopLayout_Add(&layout, (size_t)head.file_count * sizeof(int32_t));
    answer = CoopParcel_New(&layout);
    CoopParcel_Write(answer, at, &head, sizeof(head));
    CoopParcel_Write(answer, head.data, archive->data, (size_t)head.size);
    if( head.file_ids )
        CoopParcel_Write(answer, head.file_ids, archive->file_ids, (size_t)head.file_count * sizeof(int32_t));
    return answer;
}
