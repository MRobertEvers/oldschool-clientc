#include "dat1_config_obj.h"
#include "../rscache_alloc.h"

#include "../filelist.h"
#include "../forms/obj/obj_forms.h"
#include "../forms/parts/opstream.h"
#include "../rsbuffer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The decoder and the encoder are a canonical form now, obj_jag_v1
 * (src/forms/obj/obj_jag_v1.c), run by the opcode-stream driver. dat1 obj has
 * one layout, so these entry points name it directly and take no profile.
 */

void
RSCache_Dat1ConfigObjInit(struct RSCache_Dat1ConfigObj* obj)
{
    assert(obj);
    obj_jag_set_defaults(obj);
}

bool
RSCache_Dat1ConfigObjDecodeOp(
    struct RSCache_Dat1ConfigObj* obj,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    struct RSCache_OpState state;

    (void)flags; /* dat1 obj has no era-dependent opcode. */
    assert(obj);
    assert(buffer);
    RSCache_OpStateInit(&state, &obj_jag_v1);
    /* Records the opcode in `opcodes[]` for the encoder (every get does). */
    return RSCache_OpStreamDecodeOp(&obj_jag_v1, obj, opcode, buffer, &state);
}

struct RSCache_Dat1ConfigObj*
RSCache_Dat1ConfigObjDecodeOne(void* data, int size)
{
    struct RSCache_Dat1ConfigObj* obj = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigObj));
    struct RSCache_Buffer buffer;

    assert(obj);
    RSCache_BufferInit(&buffer, (uint8_t*)(data), (uint32_t)(size));
    /* The form inits the record (its record_init). */
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(&obj_jag_v1, obj, &buffer);
    /* Running out of bytes, an unknown opcode and a rejected one (past
     * RSCACHE_DAT1_OBJ_OPCODES_MAX) are malformed DATA: a failed decode, not an
     * assert (the pre-forms decoder asserted on all but the last). So is a
     * payload read that ran out: the reader latches it without advancing, so
     * a later byte can still read as the terminator (rsbuffer.h, Short reads). */
    if( end != RSCACHE_OP_END_TERMINATOR || RSCache_BufferShortRead(&buffer) )
    {
        RSCache_Dat1ConfigObjFree(obj);
        return NULL;
    }
    return obj;
}

struct RSCache_Dat1ConfigObjList*
RSCache_Dat1ConfigObjListNewDecode(
    char* index_data,
    int index_data_size,
    char* data,
    int data_size)
{
    struct RSCache_Dat1ConfigObjList* obj_list = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigObjList));
    assert(obj_list);
    memset(obj_list, 0, sizeof(struct RSCache_Dat1ConfigObjList));
    struct RSCache_FileListDatIndexed* filelist_indexed =
        RSCache_FileListDatIndexedNewFromDecode(index_data, index_data_size, data, data_size);

    obj_list->objs = RSCACHE_MALLOC(filelist_indexed->offset_count * sizeof(struct RSCache_Dat1ConfigObj*));
    if( filelist_indexed->offset_count > 0 )
        assert(obj_list->objs);
    obj_list->objs_count = filelist_indexed->offset_count;

    for( int i = 0; i < filelist_indexed->offset_count; i++ )
    {
        struct RSCache_Dat1ConfigObj* obj = RSCache_Dat1ConfigObjDecodeOne(
            filelist_indexed->data + filelist_indexed->offsets[i],
            filelist_indexed->data_size - filelist_indexed->offsets[i]);
        if( obj == NULL )
        {
            for( int j = 0; j < i; j++ )
                RSCache_Dat1ConfigObjFree(obj_list->objs[j]);
            RSCACHE_FREE(obj_list->objs);
            RSCACHE_FREE(obj_list);
            RSCache_FileListDatIndexedFree(filelist_indexed);
            return NULL;
        }

        obj_list->objs[i] = obj;
    }

    RSCache_FileListDatIndexedFree(filelist_indexed);

    return obj_list;
}

void
RSCache_Dat1ConfigObjFreeInplace(struct RSCache_Dat1ConfigObj* obj)
{
    if( !obj )
        return;
    RSCACHE_FREE(obj->name);
    RSCACHE_FREE(obj->desc);
    RSCACHE_FREE(obj->recol_s);
    RSCACHE_FREE(obj->recol_d);
    RSCACHE_FREE(obj->countobj);
    RSCACHE_FREE(obj->countco);
    for( int i = 0; i < 5; i++ )
    {
        RSCACHE_FREE(obj->op[i]);
        RSCACHE_FREE(obj->iop[i]);
        RSCACHE_FREE(obj->op_hidden[i]);
    }
    /* Not a full re-init: the caller owns the struct and may still read the
     * scalar fields. Only the owned pointers are cleared, so a second free is
     * a no-op rather than a double free. */
    obj->name = NULL;
    obj->desc = NULL;
    obj->recol_s = NULL;
    obj->recol_d = NULL;
    obj->recol_count = 0;
    obj->countobj = NULL;
    obj->countco = NULL;
    obj->countobj_count = 0;
    for( int i = 0; i < 5; i++ )
    {
        obj->op[i] = NULL;
        obj->iop[i] = NULL;
        obj->op_hidden[i] = NULL;
    }
}

void
RSCache_Dat1ConfigObjFree(struct RSCache_Dat1ConfigObj* obj)
{
    if( !obj )
        return;
    RSCache_Dat1ConfigObjFreeInplace(obj);
    RSCACHE_FREE(obj);
}

uint32_t
RSCache_Dat1ConfigObjEncodeBound(const struct RSCache_Dat1ConfigObj* obj)
{
    /* The terminator, plus each replayed opcode's code byte and payload. The
     * list may state an opcode more than once and the replay writes every
     * occurrence, a string included -- the pre-forms bound counted each
     * string once (bug O5). */
    uint32_t need = 1u;

    assert(obj);
    for( int i = 0; i < obj->opcode_count; i++ )
        need += 1u + obj_jag_payload_bound(obj, obj->opcodes[i]);
    return need;
}

uint32_t
RSCache_Dat1ConfigObjEncode(
    const struct RSCache_Dat1ConfigObj* obj,
    uint8_t* out,
    uint32_t out_capacity)
{
    struct RSCache_Buffer buffer;

    assert(obj);
    assert(out);
    if( out_capacity < RSCache_Dat1ConfigObjEncodeBound(obj) )
        return 0;
    RSCache_BufferInit(&buffer, out, out_capacity);
    /* Replays `opcodes[]`; 0 when it names a code this layout does not have. */
    return RSCache_OpStreamEncode(&obj_jag_v1, obj, &buffer);
}
