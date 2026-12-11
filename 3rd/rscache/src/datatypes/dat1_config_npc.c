#include "dat1_config_npc.h"
#include "../rscache_alloc.h"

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
 * What stays here is the public API forwarding to it and the record's
 * lifetime. (The indexed-list decoder had no callers and overran its own
 * allocation -- N1 -- so it is gone; dat1_buildcache.c walks npc.idx itself.) dat1 has one npc layout, so nothing takes a profile.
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

    /* The form zeroes and defaults the record (record_init). Malformed data is
     * a decode failure, not a contract violation (N6: this asserted). npc.dat
     * is addressed through npc.idx, so a bad entry costs only itself. A
     * payload read that ran out is one too: the reader latches it without
     * advancing, so a later byte can still read as the terminator. */
    bool was_short = RSCache_BufferShortRead(buffer);
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(&npc_jag_v1, npc, buffer);
    if( end != RSCACHE_OP_END_TERMINATOR || (!was_short && RSCache_BufferShortRead(buffer)) )
    {
        RSCache_Dat1ConfigNpcFree(npc);
        return NULL;
    }
    return npc;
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
    {
        RSCACHE_FREE(npc->op[i]);
        RSCACHE_FREE(npc->op_hidden[i]);
    }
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
    {
        npc->op[i] = NULL;
        npc->op_hidden[i] = NULL;
    }
}

void
RSCache_Dat1ConfigNpcFree(struct RSCache_Dat1ConfigNpc* npc)
{
    if( !npc )
        return;
    RSCache_Dat1ConfigNpcFreeInplace(npc);
    RSCACHE_FREE(npc);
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
        /* A slot is written from `op`, else from `op_hidden`. */
        if( npc->op[i] )
            bound += 2u + (uint32_t)strlen(npc->op[i]);
        else if( npc->op_hidden[i] )
            bound += 2u + (uint32_t)strlen(npc->op_hidden[i]);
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
