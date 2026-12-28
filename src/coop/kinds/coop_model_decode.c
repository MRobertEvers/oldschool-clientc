#include "coop/kinds/coop_model_decode.h"

#include "coop/kinds/coop_archive_bytes.h"
#include "engine/torirs_model_from_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct CoopParcel*
CoopModelDecode_In(
    struct RSCache const* profile,
    int model_id)
{
    struct CoopModelDecodeIn head = { 0 };
    struct CoopLayout layout = { 0 };
    struct CoopParcel* in;
    CoopOffset at;

    assert(profile);
    at = CoopLayout_Add(&layout, sizeof(head));
    head.profile = CoopProfile_Of(profile);
    head.key = RSCache_IsDat1(profile)
                   ? CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1, RSCACHE_DAT1_DISK_TABLE_MODELS, model_id)
                   : CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_MODELS, model_id);
    in = CoopParcel_New(&layout);
    CoopParcel_Write(in, at, &head, sizeof(head));
    return in;
}

/* The part that is `cached` as the client keeps it. */
static struct CoopParcel*
new_part(struct RSCache_Model const* cached)
{
    struct CoopLayout layout = { 0 };
    struct CoopModelDecodeOut head = { .format_version = cached->format_version,
        .bytes = (uint32_t)ToriRS_ModelBlockBytes(cached) };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* part;

    head.block = CoopLayout_Add(&layout, head.bytes);
    part = CoopParcel_New(&layout);
    CoopParcel_Write(part, at, &head, sizeof(head));
    ToriRS_ModelPack(ToriRS_ModelInBlock(cached, COOP_PARCEL_AT(part, head.block, char), head.bytes));
    return part;
}

struct ToriRS_Model*
CoopModelDecode_Open(struct CoopParcel const* part)
{
    struct CoopModelDecodeOut const* out;
    void* block;

    assert(part);
    out = COOP_PARCEL_READ_ROOT(part, struct CoopModelDecodeOut);
    block = ToriMem_Alloc(ToriMem_Assets(), out->bytes);
    assert(block);
    memcpy(block, COOP_PARCEL_READ_AT(part, out->block, char), out->bytes);
    return ToriRS_ModelUnpack(block);
}

enum ToriRS_TaskStep
CoopModelDecode_Begin(struct CoopSealed* self)
{
    CoopSealed_Ask(self, COOP_PARCEL_READ_ROOT(self->in, struct CoopModelDecodeIn)->key);
    return TORIRS_STEP_WAIT;
}

enum ToriRS_TaskStep
CoopModelDecode_Step(struct CoopSealed* self)
{
    struct CoopModelDecodeIn const* const in = COOP_PARCEL_READ_ROOT(self->in, struct CoopModelDecodeIn);
    struct RSCache profile;
    struct RSCache_Model* cached;

    if( self->answers[0].status != COOP_OK )
        return CoopSealed_Fail(self);
    profile = CoopProfile_Bind(&in->profile);
    cached = RSCache_ModelNewDecodeProfile(&profile, (uint8_t*)CoopArchiveBytes_Data(self->answers[0].parcel),
        COOP_PARCEL_READ_ROOT(self->answers[0].parcel, struct CoopArchiveBytes)->size);
    if( !cached )
        return CoopSealed_Fail(self);
    self->emit = new_part(cached);
    RSCache_ModelFree(cached);
    return TORIRS_STEP_DONE;
}
