/*
 * TaskWorker_WorldMapDecode: the work both implementations call -- an archive
 * of bytes, the split of the two archives into files, the areas they
 * describe, an area's compositemap record, the start of its overview PNG.
 * What the decode job (Task_Dat2WorldMapDecode before the pair) did with the
 * load's archives. See taskworker_worldmap_decode.h. Nothing here names the
 * App, the provider or the world map's areas: the worker module links it.
 */
#include "taskworker/taskworker_worldmap_decode.h"

#include "engine/png_decode.h"

#include <assert.h>
#include <string.h>

struct RSCache_Dat2DiskArchive*
TaskWorker_WorldMapDecode_ArchiveOfBytes(
    char const* bytes,
    int size,
    int32_t const* ids,
    int file_count)
{
    struct RSCache_Dat2DiskArchive* archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    assert(bytes);
    assert(size > 0);
    assert(file_count >= 0);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    archive->file_count = file_count;
    if( ids && file_count > 0 )
    {
        archive->file_ids = RSCACHE_MALLOC((size_t)file_count * sizeof(int));
        assert(archive->file_ids);
        for( int i = 0; i < file_count; i++ )
            archive->file_ids[i] = (int)ids[i];
    }
    return archive;
}

void
TaskWorker_WorldMapDecode_Split(
    struct TaskWorker_WorldMapDecodeFiles* files,
    int k,
    struct RSCache_Dat2DiskArchive const* archive,
    int32_t const* ids)
{
    assert(files);
    assert(k == 0 || k == 1);
    assert(archive);
    assert(!files->files[k]);
    if( archive->file_count <= 0 || (!ids && !archive->file_ids) )
        return;
    /* The split copies each file out; the archive's data is only read (an
     * archive the inline decode shares with its client stays read-only). */
    files->files[k] = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    if( !files->files[k] )
        return;
    files->file_count[k] = files->files[k]->file_count;
    files->file_ids[k] = ToriMem_Alloc(ToriMem_Assets(), (size_t)files->file_count[k] * sizeof(int));
    assert(files->file_ids[k]);
    for( int i = 0; i < files->file_count[k]; i++ )
        files->file_ids[k][i] = ids ? (int)ids[i] : archive->file_ids[i];
}

void
TaskWorker_WorldMapDecode_Entries(struct TaskWorker_WorldMapDecodeFiles* files)
{
    int n;

    assert(files);
    assert(!files->entries);
    n = files->file_count[0] + files->file_count[1];
    if( n == 0 )
        return;
    files->entries = ToriMem_Calloc(ToriMem_Assets(), (size_t)n, sizeof(*files->entries));
    assert(files->entries);
    for( int c = 0; c < files->file_count[0]; c++ )
    {
        struct TaskWorker_WorldMapDecodeEntry* e = &files->entries[files->entry_count++];

        e->id = files->file_ids[0][c];
        e->composite = c;
        e->texture = -1;
        for( int t = 0; t < files->file_count[1]; t++ )
        {
            if( files->file_ids[1][t] == e->id )
            {
                e->texture = t;
                break;
            }
        }
    }
    for( int t = 0; t < files->file_count[1]; t++ )
    {
        struct TaskWorker_WorldMapDecodeEntry* e;
        int shared = 0;

        for( int c = 0; c < files->file_count[0] && !shared; c++ )
            shared = files->file_ids[0][c] == files->file_ids[1][t];
        if( shared )
            continue;
        e = &files->entries[files->entry_count++];
        e->id = files->file_ids[1][t];
        e->composite = -1;
        e->texture = t;
    }
}

void
TaskWorker_WorldMapDecode_Composite(
    struct TaskWorker_WorldMapDecodeFiles const* files,
    struct TaskWorker_WorldMapDecodeEntry const* e,
    struct RSCache const* profile,
    struct RSCache_WorldMapArea* out)
{
    assert(files);
    assert(e);
    assert(profile);
    assert(out);
    assert(e->composite >= 0);
    assert(e->composite < files->file_count[0]);
    memset(out, 0, sizeof(*out));
    out->id = e->id;
    RSCache_WorldMapAreaDecodeIconsInplace(out, files->files[0]->files[e->composite],
        files->files[0]->file_sizes[e->composite], RSCache_WorldMapFlags(profile));
}

int
TaskWorker_WorldMapDecode_PngBegin(
    struct TaskWorker_WorldMapDecodeFiles const* files,
    struct TaskWorker_WorldMapDecodeEntry const* e,
    struct PngDecodeSteps* png)
{
    assert(files);
    assert(e);
    assert(png);
    assert(e->texture >= 0);
    assert(e->texture < files->file_count[1]);
    /* Opaque ARGB, in ASSET: the area owns it once attached, and
     * ToriRS_WorldMapAreasFree releases it. */
    return PngDecode_StepsBegin(png, ToriMem_Assets(), files->files[1]->files[e->texture],
               files->files[1]->file_sizes[e->texture], PNG_DECODE_ALPHA_OPAQUE)
               ? 1
               : 0;
}

void
TaskWorker_WorldMapDecode_FilesFree(struct TaskWorker_WorldMapDecodeFiles* files)
{
    assert(files);
    for( int k = 0; k < 2; k++ )
    {
        RSCache_FileListFree(files->files[k]);
        ToriMem_Free(ToriMem_Assets(), files->file_ids[k]);
    }
    ToriMem_Free(ToriMem_Assets(), files->entries);
    memset(files, 0, sizeof(*files));
}
