#include "task/kinds/task_model_decode.h"

#include "task/kinds/task_archive_bytes.h"
#include "engine/torirs_model_from_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct TaskParcel*
TaskModelDecode_In(
    struct RSCache const* profile,
    int model_id)
{
    struct TaskModelDecodeIn head = { 0 };
    struct TaskLayout layout = { 0 };
    struct TaskParcel* in;
    TaskOffset at;

    assert(profile);
    at = TaskLayout_Add(&layout, sizeof(head));
    head.profile = TaskCacheProfile_Of(profile);
    head.key = RSCache_IsDat1(profile)
                   ? TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_MODELS, model_id)
                   : TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_MODELS, model_id);
    in = TaskParcel_New(&layout);
    TaskParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* The part that is `cached` as the client keeps it. */
static struct TaskParcel*
new_part(struct RSCache_Model const* cached)
{
    struct TaskLayout layout = { 0 };
    struct TaskModelDecodeOut head = { .format_version = cached->format_version,
        .bytes = (uint32_t)ToriRS_ModelBlockBytes(cached) };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* part;

    head.block = TaskLayout_Add(&layout, head.bytes);
    part = TaskParcel_New(&layout);
    TaskParcel_Write(part, at, &head, sizeof(head));
    ToriRS_ModelPack(ToriRS_ModelInBlock(cached, TASK_PARCEL_AT(part, head.block, char), head.bytes));
    return part;
}

struct ToriRS_Model*
TaskModelDecode_Open(struct TaskParcel const* part)
{
    struct TaskModelDecodeOut const* out;
    void* block;

    assert(part);
    out = TASK_PARCEL_READ_ROOT(part, struct TaskModelDecodeOut);
    block = ToriMem_Alloc(ToriMem_Assets(), out->bytes);
    assert(block);
    memcpy(block, TASK_PARCEL_READ_AT(part, out->block, char), out->bytes);
    return ToriRS_ModelUnpack(block);
}

enum ToriRS_TaskStep
TaskModelDecode_Begin(struct TaskSealed* self)
{
    TaskSealed_Ask(self, TASK_PARCEL_READ_ROOT(self->in, struct TaskModelDecodeIn)->key);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
TaskModelDecode_Step(struct TaskSealed* self)
{
    struct TaskModelDecodeIn const* const in = TASK_PARCEL_READ_ROOT(self->in, struct TaskModelDecodeIn);
    struct RSCache profile;
    struct RSCache_Model* cached;

    if( self->answers[0].status != TASK_OK )
        return TaskSealed_Fail(self);
    profile = TaskCacheProfile_Bind(&in->profile);
    cached = RSCache_ModelNewDecodeProfile(&profile, (uint8_t*)TaskArchiveBytes_Data(self->answers[0].parcel),
        TASK_PARCEL_READ_ROOT(self->answers[0].parcel, struct TaskArchiveBytes)->size);
    if( !cached )
        return TaskSealed_Fail(self);
    self->emit = new_part(cached);
    RSCache_ModelFree(cached);
    return TORIRS_STEP_DONE;
}
