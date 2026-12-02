/*
 * TaskWorker_SampleDecode: the work both implementations call -- the setup's
 * memo key, an archive of bytes, the percussion widening, the parts. See
 * taskworker_sample_decode.h.
 */
#include "taskworker/taskworker_sample_decode.h"

#include "engine/torirs_sound_from_rscache.h"

#include <assert.h>
#include <string.h>

uint32_t
TaskWorker_SampleDecode_SetupKey(
    int setup_disk_table,
    int setup_id)
{
    assert(setup_disk_table >= 0);
    assert(setup_disk_table < 256);
    assert(setup_id >= 0);
    assert(setup_id < 65536);
    return 0x56000000u | ((uint32_t)setup_disk_table << 16) | (uint32_t)setup_id;
}

void
TaskWorker_SampleDecode_SetupFree(void* setup)
{
    RSCache_VorbisSetupFree(setup);
}

struct RSCache_Dat2DiskArchive*
TaskWorker_SampleDecode_ArchiveOfBytes(
    char const* bytes,
    int size)
{
    struct RSCache_Dat2DiskArchive* archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    assert(bytes);
    assert(size > 0);
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, bytes, (size_t)size);
    archive->data_size = size;
    return archive;
}

int16_t*
TaskWorker_SampleDecode_Widen(struct RSCache_SoundPcm const* pcm)
{
    int16_t* widened;

    assert(pcm);
    if( pcm->sample_count <= 0 )
        return NULL;
    /* ASSET: the bank adopts it. */
    widened = ToriMem_Alloc(ToriMem_Assets(), (size_t)pcm->sample_count * sizeof(int16_t));
    assert(widened);
    for( int i = 0; i < pcm->sample_count; i++ )
        widened[i] = (int16_t)(((int)pcm->samples[i] - 128) << 8);
    return widened;
}

int
TaskWorker_SampleDecode_PartFirst(int part)
{
    return part * TASKWORKER_SAMPLE_PART_SAMPLES_MAX;
}

int
TaskWorker_SampleDecode_PartSamples(
    struct TaskWorker_SampleDecodePcm const* head,
    int part)
{
    int const left = head->sample_count - TaskWorker_SampleDecode_PartFirst(part);

    return left < TASKWORKER_SAMPLE_PART_SAMPLES_MAX ? left : TASKWORKER_SAMPLE_PART_SAMPLES_MAX;
}

void
TaskWorker_SampleDecode_Prepare(void)
{
    /* A percussion sample renders an effect. */
    RSCache_SoundRenderPrepare();
}
