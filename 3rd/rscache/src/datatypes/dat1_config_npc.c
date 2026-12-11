#include "dat1_config_npc.h"
#include "../rscache_alloc.h"

#include "../filelist.h"
#include "../forms/npc/npc_forms.h"
#include "../forms/parts/opstream.h"
#include "../rsbuffer.h"

#include <assert.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The decoder and the encoder are a canonical form now: src/forms/npc/
 * npc_jag_v1.c, run by the opcode-stream driver (src/forms/parts/opstream.h).
 * What stays here is the public API forwarding to it, the indexed list, and
 * the record's lifetime. dat1 has one npc layout, so nothing takes a profile.
 */

void
RSCache_Dat1ConfigNpcInit(struct RSCache_Dat1ConfigNpc* npc)
{
    assert(npc);
    npc_jag_init(npc);
}

bool
RSCache_Dat1ConfigNpcDecodeOp(
    struct RSCache_Dat1ConfigNpc* npc,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    (void)flags; /* dat1 npc has no era-dependent opcode. */
    assert(npc);
    assert(buffer);

    struct RSCache_OpState state;
    RSCache_OpStateInit(&state, &npc_jag_v1);
    return RSCache_OpStreamDecodeOp(&npc_jag_v1, npc, opcode, buffer, &state);
}

struct RSCache_Dat1ConfigNpc*
RSCache_Dat1ConfigNpcDecodeOne(struct RSCache_Buffer* buffer)
{
    assert(buffer);
    struct RSCache_Dat1ConfigNpc* npc = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigNpc));
    assert(npc);

    /* The form zeroes and defaults the record (record_init). */
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(&npc_jag_v1, npc, buffer);
    if( end == RSCACHE_OP_END_EXHAUSTED )
    {
        assert(false && "Buffer position exceeded data size");
        RSCache_Dat1ConfigNpcFree(npc);
        return NULL;
    }
    if( end == RSCACHE_OP_END_UNKNOWN )
    {
        /* npc.dat is addressed through npc.idx, so an unknown opcode costs
         * only this record -- but it still means the layout is wrong. */
        assert(false && "Unrecognized opcode");
    }
    return npc;
}

struct RSCache_Dat1ConfigNpcList*
RSCache_Dat1ConfigNpcListNewDecode(
    char* index_data,
    int index_data_size,
    char* data,
    int data_size)
{
    struct RSCache_Dat1ConfigNpcList* npc_list = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1ConfigNpcList));
    memset(npc_list, 0, sizeof(struct RSCache_Dat1ConfigNpcList));

    struct RSCache_FileListDatIndexed* filelist_indexed =
        RSCache_FileListDatIndexedNewFromDecode(index_data, index_data_size, data, data_size);

    npc_list->npcs = RSCACHE_MALLOC(filelist_indexed->offset_count * sizeof(struct RSCache_Dat1ConfigNpc*));
    memset(npc_list->npcs, 0, filelist_indexed->offset_count * sizeof(struct RSCache_Dat1ConfigNpc));

    npc_list->npcs_count = filelist_indexed->offset_count;

    struct RSCache_Buffer buffer;
    for( int i = 0; i < filelist_indexed->offset_count; i++ )
    {
        RSCache_BufferInit(
            &buffer,
            (uint8_t*)(filelist_indexed->data + filelist_indexed->offsets[i]),
            (uint32_t)(filelist_indexed->data_size - filelist_indexed->offsets[i]));

        struct RSCache_Dat1ConfigNpc* npc = RSCache_Dat1ConfigNpcDecodeOne(&buffer);
        if( npc == NULL )
        {
            assert(false && "Failed to decode npc");
            return NULL;
        }
        npc_list->npcs[i] = npc;
    }

    RSCache_FileListDatIndexedFree(filelist_indexed);

    return npc_list;
}

void
RSCache_Dat1ConfigNpcFreeInplace(struct RSCache_Dat1ConfigNpc* npc)
{
    if( !npc )
        return;
    RSCACHE_FREE(npc->name);
    RSCACHE_FREE(npc->desc);
    RSCACHE_FREE(npc->models);
    RSCACHE_FREE(npc->heads);
    RSCACHE_FREE(npc->recol_s);
    RSCACHE_FREE(npc->recol_d);
    for( int i = 0; i < 5; i++ )
        RSCACHE_FREE(npc->op[i]);
    /* Only the owned pointers are cleared, not the scalars: the caller still
     * owns the struct and may read it. A second free is then a no-op. */
    npc->name = NULL;
    npc->desc = NULL;
    npc->models = NULL;
    npc->models_count = 0;
    npc->heads = NULL;
    npc->heads_count = 0;
    npc->recol_s = NULL;
    npc->recol_d = NULL;
    npc->recol_count = 0;
    for( int i = 0; i < 5; i++ )
        npc->op[i] = NULL;
}

void
RSCache_Dat1ConfigNpcFree(struct RSCache_Dat1ConfigNpc* npc)
{
    if( !npc )
        return;
    RSCache_Dat1ConfigNpcFreeInplace(npc);
    RSCACHE_FREE(npc);
}

void
RSCache_Dat1ConfigNpcListFree(struct RSCache_Dat1ConfigNpcList* list)
{
    if( !list )
        return;
    if( list->npcs )
    {
        for( int i = 0; i < list->npcs_count; i++ )
            RSCache_Dat1ConfigNpcFree(list->npcs[i]);
        RSCACHE_FREE(list->npcs);
    }
    RSCACHE_FREE(list);
}

uint32_t
RSCache_Dat1ConfigNpcEncodeBound(const struct RSCache_Dat1ConfigNpc* npc)
{
    assert(npc);

    /* Generous upper bound: opcode + payload for every field, terminator. */
    uint32_t bound = 1; /* terminator */
    if( npc->models_count > 0 )
        bound += 2u + (uint32_t)npc->models_count * 2u;
    if( npc->name )
        bound += 2u + (uint32_t)strlen(npc->name);
    if( npc->desc )
        bound += 2u + (uint32_t)strlen(npc->desc);
    bound += 2; /* size */
    bound += 3; /* readyanim */
    bound += 3; /* walkanim */
    bound += 9; /* walkanim set */
    bound += 1; /* animHasAlpha */
    for( int i = 0; i < 5; i++ )
    {
        if( npc->op[i] )
            bound += 2u + (uint32_t)strlen(npc->op[i]);
        else
            bound += 2u + 6u; /* "hidden" */
    }
    if( npc->recol_count > 0 )
        bound += 2u + (uint32_t)npc->recol_count * 4u;
    if( npc->heads_count > 0 )
        bound += 2u + (uint32_t)npc->heads_count * 2u;
    bound += 3 * 3; /* resizex/y/z */
    bound += 1;     /* minimap */
    bound += 3;     /* vislevel */
    bound += 3;     /* resizeh */
    bound += 3;     /* resizev */
    bound += 1;     /* alwaysontop */
    bound += 2;     /* ambient */
    bound += 2;     /* contrast */
    bound += 3;     /* headicon */
    bound += 3;     /* turnspeed */
    return bound;
}

uint32_t
RSCache_Dat1ConfigNpcEncode(
    const struct RSCache_Dat1ConfigNpc* npc,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(npc != NULL);
    assert(out != NULL);

    if( out_capacity < RSCache_Dat1ConfigNpcEncodeBound(npc) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(&npc_jag_v1, npc, &buffer);
}
