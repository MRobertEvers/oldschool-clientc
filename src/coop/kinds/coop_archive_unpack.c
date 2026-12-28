#include "coop/kinds/coop_archive_unpack.h"

#include "coop/kinds/coop_archive_bytes.h"
#include "mem/torimem_rscache.h"

#include <assert.h>
#include <string.h>

/* The key it is stored under, or NULL. */
static uint32_t const*
key_of(struct CoopArchiveBytes const* stored)
{
    return stored->is_keyed ? (uint32_t const*)stored->key : NULL;
}

enum ToriRS_TaskStep
CoopArchiveUnpack_Begin(struct CoopSealed* self)
{
    struct CoopArchiveUnpackState* const state = self->state;
    struct CoopArchiveBytes const* const stored = COOP_PARCEL_READ_ROOT(self->in, struct CoopArchiveBytes);
    uint8_t const* const container = (uint8_t const*)CoopArchiveBytes_Data(self->in);

    assert(stored->is_stored);
    self->left = RSCache_UnpackWork(container, (size_t)stored->size, key_of(stored));
    state->unpack = RSCache_UnpackBegin(container, (size_t)stored->size, key_of(stored));
    return CoopArchiveUnpack_Step(self);
}

/* The archive, as the library makes one. */
static struct RSCache_Dat2DiskArchive*
take(
    struct CoopSealed* self,
    struct CoopArchiveUnpackState* state)
{
    struct CoopArchiveBytes const* const head = COOP_PARCEL_READ_ROOT(self->in, struct CoopArchiveBytes);
    struct RSCache_Dat2DiskArchive const stored = CoopArchiveBytes_Archive(self->in, 0u);
    struct RSCache_Dat2DiskArchive* const archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    archive->table_id = head->table_id;
    archive->archive_id = head->archive_id;
    archive->revision = stored.revision;
    archive->file_count = stored.file_count;
    if( stored.file_ids )
    {
        archive->file_ids = RSCACHE_MALLOC((size_t)stored.file_count * sizeof(int));
        assert(archive->file_ids);
        memcpy(archive->file_ids, stored.file_ids, (size_t)stored.file_count * sizeof(int));
    }
    archive->data = (char*)RSCache_UnpackTake(state->unpack, &archive->data_size);
    return archive;
}

enum ToriRS_TaskStep
CoopArchiveUnpack_Step(struct CoopSealed* self)
{
    struct CoopArchiveUnpackState* const state = self->state;
    enum RSCache_UnpackStatus const status = RSCache_UnpackStep(state->unpack, self->work);
    struct RSCache_Dat2DiskArchive* archive;

    if( status == RSCACHE_UNPACK_FAIL )
        return CoopSealed_Fail(self);
    if( status == RSCACHE_UNPACK_MORE )
    {
        self->left -= self->work < self->left ? self->work : self->left;
        return TORIRS_STEP_MORE;
    }
    archive = take(self, state);
    if( !self->away )
    {
        self->emit = CoopArchiveBytes_Lend(archive);
        return TORIRS_STEP_DONE;
    }
    self->emit = CoopArchiveBytes_New(archive);
    RSCache_Dat2DiskArchiveFree(archive);
    return TORIRS_STEP_DONE;
}

void
CoopArchiveUnpack_Free(void* memory)
{
    RSCache_UnpackFree(((struct CoopArchiveUnpackState*)memory)->unpack);
}
