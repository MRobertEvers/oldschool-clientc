/*
 * TaskWorker_SoundRender: the work both implementations call -- the record's
 * place in its archive, its decode, the debug switch, the statics. See
 * taskworker_sound_render.h.
 */
#include "taskworker/taskworker_sound_render.h"

#include "engine/torirs_sound_from_rscache.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

void
TaskWorker_SoundRender_RecordOf(
    struct RSCache_Dat2DiskArchive const* archive,
    char const** record,
    int* size,
    struct RSCache_FileList** group_out)
{
    assert(archive);
    assert(record);
    assert(size);
    assert(group_out);
    *record = archive->data;
    *size = archive->data_size;
    *group_out = NULL;
    /* file_count arrives filled: from the reference table, by the executor on
     * the game thread and by the worker's own read of it. */
    if( archive->file_count > 1 )
    {
        struct RSCache_FileList* group =
            RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( group && group->file_count > 0 )
        {
            *record = group->files[0];
            *size = group->file_sizes[0];
        }
        *group_out = group;
    }
}

/* TORIRS_AUDIO_DEBUG, read once on the game thread before any worker thread
 * starts (TaskWorker_SoundRender_Prepare) and only read after: a worker that
 * called getenv would race the game thread's setenv (the embedded server sets
 * its environment; on Windows that rewrites the CRT's block). */
static int s_audio_debug = -1;

int
TaskWorker_SoundRender_AudioDebug(void)
{
    if( s_audio_debug < 0 )
        s_audio_debug = getenv("TORIRS_AUDIO_DEBUG") != NULL;
    return s_audio_debug;
}

struct RSCache_SoundEffect*
TaskWorker_SoundRender_DecodeRecord(
    struct RSCache const* profile,
    int sound_id,
    char const* record,
    int record_size)
{
    struct RSCache_SoundEffect* effect;

    assert(profile);
    assert(record);
    if( RSCache_SoundIsSampleBlob(record, record_size) )
    {
        if( TaskWorker_SoundRender_AudioDebug() )
            TORIRS_LOG("dat2 sound: effect %d is a compressed sample, not decoded\n", sound_id);
        return NULL;
    }
    effect = RSCache_SoundEffectNewDecode(profile, (char*)record, record_size);
    if( !effect )
        TORIRS_LOG("dat2 sound: effect %d did not decode\n", sound_id);
    else if( effect->_consumed != record_size )
        TORIRS_LOG("dat2 sound: effect %d consumed %d of %d bytes\n", sound_id, effect->_consumed, record_size);
    return effect;
}

struct RSCache_ReferenceTable*
TaskWorker_SoundRender_RefTableOfContainer(
    void const* bytes,
    int size,
    int disk_table)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_ReferenceTable* table = NULL;

    /* Not stored: no table. */
    if( size <= 0 )
        return NULL;
    assert(bytes);
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    archive->table_id = 255;
    archive->archive_id = disk_table;
    if( RSCache_ArchiveDecryptDecompress(archive, NULL) )
        table = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
    RSCache_Dat2DiskArchiveFree(archive);
    return table;
}

struct RSCache_SoundEffect*
TaskWorker_SoundRender_EffectOfContainer(
    struct RSCache const* profile,
    struct RSCache_ReferenceTable* table,
    int disk_table,
    int sound_id,
    void const* bytes,
    int size,
    int* missing)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* group = NULL;
    struct RSCache_SoundEffect* effect;
    char const* record;
    int record_size;

    assert(profile);
    assert(table);
    assert(missing);
    *missing = 1;
    /* Not stored. */
    if( size <= 0 )
        return NULL;
    assert(bytes);
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    archive->table_id = disk_table;
    archive->archive_id = sound_id;
    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) ||
        !RSCache_Dat2DiskArchiveInitMetadataFromTable(table, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    *missing = 0;
    TaskWorker_SoundRender_RecordOf(archive, &record, &record_size, &group);
    effect = TaskWorker_SoundRender_DecodeRecord(profile, sound_id, record, record_size);
    if( group )
        RSCache_FileListFree(group);
    RSCache_Dat2DiskArchiveFree(archive);
    return effect;
}

void
TaskWorker_SoundRender_Prepare(void)
{
    RSCache_SoundRenderPrepare();
    (void)TaskWorker_SoundRender_AudioDebug();
}
