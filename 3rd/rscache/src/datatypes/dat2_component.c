#include "dat2_component.h"
#include "../rscache_alloc.h"

#include "../filelist.h"
#include "../forms/misc/component_forms.h"
#include "../rsbuffer.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void
RSCache_Dat2ComponentInit(struct RSCache_Dat2Component* c)
{
    memset(c, 0, sizeof(*c));
    c->id = -1;
    c->layer = -1;
    c->type = -1;
    c->textFont = -1;
    c->modelSeqId = -1;
    c->modelId = -1;
    c->graphic = -1;
    c->activeGraphic = -1;
    c->linkedComponentId = -1;
    c->modelZoom = 100;
    c->aspect_ratio_w = 1;
    c->aspect_ratio_h = 1;
    c->showObjCount = true;
    c->lineWidth = 1;
    c->aShort49 = 3000;
    c->modelType = 1;
    c->anInt5890 = -1;
    c->anInt5930 = -1;
    c->clickMask = 0;
    c->textureId = -1;
    c->serverActiveProperties.events = 0;
    c->serverActiveProperties.targetMask = -1;
}

void
RSCache_Dat2ComponentFree(struct RSCache_Dat2Component* c)
{
    if( !c )
        return;

    RSCACHE_FREE(c->text);
    RSCACHE_FREE(c->pauseText);
    RSCACHE_FREE(c->name);
    RSCACHE_FREE(c->option);
    RSCACHE_FREE(c->activeText);
    RSCACHE_FREE(c->targetText);
    RSCACHE_FREE(c->opBase);
    RSCACHE_FREE(c->targetVerb);

    RSCACHE_FREE(c->objTypes);
    RSCACHE_FREE(c->objCounts);
    if( c->objOps )
    {
        for( int i = 0; i < 5; i++ )
            RSCACHE_FREE(c->objOps[i]);
        RSCACHE_FREE(c->objOps);
    }

    RSCACHE_FREE(c->invSlotOffsetX);
    RSCACHE_FREE(c->invSlotOffsetY);
    RSCACHE_FREE(c->invSlotGraphicId);

    component_free_script_vars(c->onLoad, c->onLoadLen);
    component_free_script_vars(c->onMouseOver, c->onMouseOverLen);
    component_free_script_vars(c->onMouseLeave, c->onMouseLeaveLen);
    component_free_script_vars(c->onTargetLeave, c->onTargetLeaveLen);
    component_free_script_vars(c->onTargetEnter, c->onTargetEnterLen);
    component_free_script_vars(c->onVarpTransmit, c->onVarpTransmitLen);
    component_free_script_vars(c->onInvTransmit, c->onInvTransmitLen);
    component_free_script_vars(c->onStatTransmit, c->onStatTransmitLen);
    component_free_script_vars(c->onTimer, c->onTimerLen);
    component_free_script_vars(c->onOp, c->onOpLen);
    component_free_script_vars(c->onMouseRepeat, c->onMouseRepeatLen);
    component_free_script_vars(c->onClick, c->onClickLen);
    component_free_script_vars(c->onClickRepeat, c->onClickRepeatLen);
    component_free_script_vars(c->onRelease, c->onReleaseLen);
    component_free_script_vars(c->onHold, c->onHoldLen);
    component_free_script_vars(c->onDrag, c->onDragLen);
    component_free_script_vars(c->onDragComplete, c->onDragCompleteLen);
    component_free_script_vars(c->onScrollWheel, c->onScrollWheelLen);
    component_free_script_vars(c->onVarcTransmit, c->onVarcTransmitLen);
    component_free_script_vars(c->onVarcstrTransmit, c->onVarcstrTransmitLen);

    RSCACHE_FREE(c->varpTriggers);
    RSCACHE_FREE(c->inventoryTriggers);
    RSCACHE_FREE(c->statTriggers);
    RSCACHE_FREE(c->varcTriggers);
    RSCACHE_FREE(c->varcstrTriggers);

    if( c->cs1Scripts )
    {
        for( int32_t i = 0; i < c->cs1ScriptsLen; i++ )
            RSCACHE_FREE(c->cs1Scripts[i]);
        RSCACHE_FREE(c->cs1Scripts);
    }
    RSCACHE_FREE(c->cs1ScriptsLengths);
    RSCACHE_FREE(c->cs1ComparisonOpcodes);
    RSCACHE_FREE(c->cs1ComparisonOperands);

    if( c->createdComponents )
    {
        for( int32_t i = 0; i < c->createdComponentsLen; i++ )
        {
            if( c->createdComponents[i] )
            {
                RSCache_Dat2ComponentFree(c->createdComponents[i]);
                RSCACHE_FREE(c->createdComponents[i]);
            }
        }
        RSCACHE_FREE(c->createdComponents);
    }

    if( c->ops )
    {
        for( int32_t i = 0; i < c->opsLen; i++ )
            RSCACHE_FREE(c->ops[i]);
        RSCACHE_FREE(c->ops);
    }
    RSCACHE_FREE(c->opCursors);
}

struct RSCache_Dat2ComponentDecodeRev
RSCache_Dat2ComponentDecodeRevOsrs(int32_t index_revision)
{
    /* The interfaces table's version is data: a timestamped table past the
     * 237 threshold carries i32 model ids. An unknown version keeps the narrow
     * reads, which is what every cache in this repo needs. */
    struct RSCache_Dat2ComponentDecodeRev rev = {
        .form = index_revision != RSCACHE_DAT2_COMPONENT_INDEX_REVISION_UNKNOWN &&
                        index_revision > RSCACHE_DAT2_COMPONENT_INDEX_REVISION_237
                    ? &component_osrs_v2
                    : &component_osrs_v1,
    };
    return rev;
}

struct RSCache_Dat2ComponentDecodeRev
RSCache_Dat2ComponentDecodeRev643(void)
{
    struct RSCache_Dat2ComponentDecodeRev rev = { .form = &component_rs2_v1 };
    return rev;
}

struct RSCache_Dat2ComponentDecodeRev
RSCache_Dat2ComponentDecodeRevFromProfile(
    const struct RSCache* cache,
    int32_t index_revision)
{
    /* The revision table answers outright; the index revision is not needed. */
    (void)index_revision;
    struct RSCache_Dat2ComponentDecodeRev rev = {
        .form = RSCache_ProfileRev(cache)->misc.component,
    };
    assert(rev.form);
    return rev;
}

void
RSCache_Dat2ComponentDecodeIf1(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf,
    struct RSCache_Dat2ComponentDecodeRev rev)
{
    assert(rev.form);
    rev.form->decode_if1(self, buf);
}

void
RSCache_Dat2ComponentDecodeIf3(
    struct RSCache_Dat2Component* self,
    struct RSCache_Buffer* buf,
    struct RSCache_Dat2ComponentDecodeRev rev)
{
    assert(rev.form);
    rev.form->decode_if3(self, buf);
}
uint32_t
RSCache_Dat2ComponentEncodeIf3Bound(const struct RSCache_Dat2Component* self)
{
    assert(self);
    /*
     * Covers *both* layouts, because one entry point encodes both. Sizing this
     * for IF3 alone is what the write-past-the-end assert in rsbuffer catches:
     * an IF1 type-2 widget carries 20 inventory slots and five object ops that
     * no IF3 component has.
     */
    uint32_t bound = 256;
    bound += (uint32_t)(self->text ? strlen(self->text) : 0) + 1;
    bound += (uint32_t)(self->name ? strlen(self->name) : 0) + 1;
    bound += (uint32_t)(self->targetVerb ? strlen(self->targetVerb) : 0) + 1;
    bound += 1;
    for( int32_t i = 0; i < self->opsLen; i++ )
        bound += (uint32_t)(self->ops && self->ops[i] ? strlen(self->ops[i]) : 0) + 1;

    /* --- IF1-only fields --- */
    bound += (uint32_t)(self->activeText ? strlen(self->activeText) : 0) + 1;
    bound += (uint32_t)(self->targetText ? strlen(self->targetText) : 0) + 1;
    bound += (uint32_t)(self->option ? strlen(self->option) : 0) + 1;
    bound += (uint32_t)self->cs1ComparisonLen * 3u + 1u;
    for( int32_t i = 0; i < self->cs1ScriptsLen; i++ )
        bound += (uint32_t)self->cs1ScriptsLengths[i] * 2u + 2u;
    bound += 1;
    /* 20 inventory slots at a flag plus eight bytes, and five object ops. */
    bound += 20u * 9u;
    if( self->objOps )
    {
        for( int i = 0; i < 5; i++ )
            bound += (uint32_t)(self->objOps[i] ? strlen(self->objOps[i]) : 0) + 1;
    }
    else
    {
        bound += 5;
    }

    bound += component_arguments_bound(self->onLoad, self->onLoadLen);
    bound += component_arguments_bound(self->onMouseOver, self->onMouseOverLen);
    bound += component_arguments_bound(self->onMouseLeave, self->onMouseLeaveLen);
    bound += component_arguments_bound(self->onTargetLeave, self->onTargetLeaveLen);
    bound += component_arguments_bound(self->onTargetEnter, self->onTargetEnterLen);
    bound += component_arguments_bound(self->onVarpTransmit, self->onVarpTransmitLen);
    bound += component_arguments_bound(self->onInvTransmit, self->onInvTransmitLen);
    bound += component_arguments_bound(self->onStatTransmit, self->onStatTransmitLen);
    bound += component_arguments_bound(self->onTimer, self->onTimerLen);
    bound += component_arguments_bound(self->onOp, self->onOpLen);
    bound += component_arguments_bound(self->onMouseRepeat, self->onMouseRepeatLen);
    bound += component_arguments_bound(self->onClick, self->onClickLen);
    bound += component_arguments_bound(self->onClickRepeat, self->onClickRepeatLen);
    bound += component_arguments_bound(self->onRelease, self->onReleaseLen);
    bound += component_arguments_bound(self->onHold, self->onHoldLen);
    bound += component_arguments_bound(self->onDrag, self->onDragLen);
    bound += component_arguments_bound(self->onDragComplete, self->onDragCompleteLen);
    bound += component_arguments_bound(self->onScrollWheel, self->onScrollWheelLen);

    bound += (uint32_t)(self->varpTriggersLen + self->inventoryTriggersLen +
                        self->statTriggersLen) *
                 4u +
             3u;

    /* --- RS2-only fields (component_rs2_v1); zero for any other record. The
     * fixed bytes RS2 adds (two hook and two trigger counts, the target
     * triplet, the nibble pair) sit inside the 256 above. --- */
    if( self->pauseText )
        bound += (uint32_t)strlen(self->pauseText) + 1;
    if( self->opBase )
        bound += (uint32_t)strlen(self->opBase) + 1;
    if( self->onVarcTransmitLen > 0 )
        bound += component_arguments_bound(self->onVarcTransmit, self->onVarcTransmitLen);
    if( self->onVarcstrTransmitLen > 0 )
        bound += component_arguments_bound(self->onVarcstrTransmit, self->onVarcstrTransmitLen);
    bound += (uint32_t)(self->varcTriggersLen + self->varcstrTriggersLen) * 4u;
    if( self->if3KeySlotMask )
        bound += 10u * 4u + 1u;
    if( self->opCursors && self->opCursorsLen > 0 )
        bound += 6u;
    return bound;
}

uint32_t
RSCache_Dat2ComponentEncodeIf3(
    const struct RSCache_Dat2Component* self,
    struct RSCache_Dat2ComponentDecodeRev rev,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(self);
    assert(out);
    assert(rev.form);
    assert(rev.form->encode);
    if( out_capacity < RSCache_Dat2ComponentEncodeIf3Bound(self) )
        return 0;
    return rev.form->encode(self, out, out_capacity);
}
void
RSCache_Dat2ComponentSetOp(
    struct RSCache_Dat2Component* self,
    int32_t i,
    const char* op)
{
    assert(i >= 0);
    int32_t need = i + 1;
    if( !self->ops || need > self->opsLen )
    {
        char** nops = RSCACHE_CALLOC((size_t)need, sizeof(char*));
        assert(nops);
        if( self->ops )
        {
            for( int32_t j = 0; j < self->opsLen; j++ )
                nops[j] = self->ops[j];
            RSCACHE_FREE(self->ops);
        }
        self->ops = nops;
        self->opsLen = need;
    }
    if( self->ops[i] )
        RSCACHE_FREE(self->ops[i]);
    self->ops[i] = op ? RSCache_Strdup(op) : NULL;
}

struct RSCache_Dat2Component*
RSCache_Dat2ComponentNewDecode(
    uint8_t* data,
    int data_size,
    int packed_id,
    struct RSCache_Dat2ComponentDecodeRev rev)
{
    /* An empty file is data, not a component: a decode failure. */
    if( data_size <= 0 )
        return NULL;
    assert(data != NULL);

    struct RSCache_Dat2Component* comp = RSCACHE_CALLOC(1, sizeof(struct RSCache_Dat2Component));
    assert(comp != NULL);

    struct RSCache_Buffer buf;
    RSCache_BufferInit(&buf, data, (uint32_t)data_size);
    RSCache_Dat2ComponentInit(comp);
    comp->id = packed_id;
    if( (unsigned char)data[0] == (unsigned char)255 )
        RSCache_Dat2ComponentDecodeIf3(comp, &buf, rev);
    else
        RSCache_Dat2ComponentDecodeIf1(comp, &buf, rev);
    /* A read that ran past the end (the record is truncated) or a record the
     * decoder refused (C1's grid) is a failure, not a component of zeros. */
    if( buf.short_read )
    {
        RSCache_Dat2ComponentFree(comp);
        RSCACHE_FREE(comp);
        return NULL;
    }
    return comp;
}

void
RSCache_Dat2ComponentPackFree(struct RSCache_Dat2ComponentPack* pack)
{
    if( !pack )
        return;

    if( pack->components )
    {
        for( int i = 0; i < pack->component_count; i++ )
        {
            if( pack->components[i] )
            {
                RSCache_Dat2ComponentFree(pack->components[i]);
                RSCACHE_FREE(pack->components[i]);
            }
        }
        RSCACHE_FREE(pack->components);
    }
    RSCACHE_FREE(pack);
}

struct RSCache_Dat2ComponentPack*
RSCache_Dat2ComponentPackNewFromFileList(
    struct RSCache_FileList* filelist,
    int interface_id,
    struct RSCache_Dat2ComponentDecodeRev rev,
    int const* file_ids)
{
    assert(filelist != NULL);
    assert(filelist->file_count > 0);

    struct RSCache_Dat2ComponentPack* pack = RSCACHE_CALLOC(1, sizeof(struct RSCache_Dat2ComponentPack));
    assert(pack != NULL);

    pack->component_count = filelist->file_count;
    pack->components = RSCACHE_CALLOC((size_t)filelist->file_count, sizeof(struct RSCache_Dat2Component*));
    assert(pack->components != NULL);

    /* Probed once: this loop runs for every component of every interface. */
    static int dump_bytes = -1;
    if( dump_bytes < 0 )
        dump_bytes = getenv("RSCACHE_DUMP_COMPONENT_BYTES") != NULL;

    for( int i = 0; i < filelist->file_count; i++ )
    {
        int file_id = file_ids ? file_ids[i] : i;
        int packed_id = (interface_id << 16) | (file_id & 0xFFFF);
        if( dump_bytes )
        {
            int dump_n = filelist->file_sizes[i] < 26 ? filelist->file_sizes[i] : 26;
            fprintf(stderr, "RAWBYTES iface=%d file=%d:", interface_id, file_id);
            for( int db = 0; db < dump_n; db++ )
                fprintf(stderr, " %02x", (unsigned char)filelist->files[i][db]);
            fprintf(stderr, "\n");
        }
        pack->components[i] = RSCache_Dat2ComponentNewDecode(
            (uint8_t*)filelist->files[i], filelist->file_sizes[i], packed_id, rev);
        if( !pack->components[i] )
        {
            /* One component that will not decode fails the interface. */
            RSCache_Dat2ComponentPackFree(pack);
            return NULL;
        }
    }

    return pack;
}

struct RSCache_Dat2ComponentPack*
RSCache_Dat2ComponentPackNewFromArchive(
    struct RSCache_Dat2DiskArchive* archive,
    int interface_id,
    struct RSCache_Dat2ComponentDecodeRev rev)
{
    assert(archive != NULL);
    struct RSCache_FileList* filelist =
        RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
    /* The archive is data: one that does not split is a decode failure. */
    if( !filelist || filelist->file_count <= 0 )
    {
        RSCache_FileListFree(filelist);
        return NULL;
    }

    /* archive->file_ids comes from the table's reference entry, so it carries the
     * real (possibly sparse) file ids that the uid must be built from. */
    struct RSCache_Dat2ComponentPack* pack =
        RSCache_Dat2ComponentPackNewFromFileList(filelist, interface_id, rev, archive->file_ids);
    RSCache_FileListFree(filelist);
    return pack;
}
