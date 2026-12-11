#include "dat1_config_seq.h"
#include "../rscache_alloc.h"

#include "../forms/parts/opstream.h"
#include "../forms/seq/seq_forms.h"
#include "../rsbuffer.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The layout is a canonical form now: src/forms/seq/seq_jag_v1.c (SeqType.unpack,
 * LostCity JavaClient), run by the opcode-stream driver
 * (src/forms/parts/opstream.h). dat1 has one sequence layout and these entry
 * points take no profile, so they name that form directly. What stays here is
 * the public API, the record's lifetime and the seq.dat table framing.
 */

void
RSCache_Dat1ConfigSeqInit(struct RSCache_Dat1ConfigSeq* seq)
{
    assert(seq);
    seq_jag_init(seq);
}

bool
RSCache_Dat1ConfigSeqDecodeOp(
    struct RSCache_Dat1ConfigSeq* seq,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    struct RSCache_OpState state;

    (void)flags; /* dat1 seq has no era-dependent opcode. */
    assert(seq);
    assert(buffer);
    RSCache_OpStateInit(&state, &seq_jag_v1);
    return RSCache_OpStreamDecodeOp(&seq_jag_v1, seq, opcode, buffer, &state);
}

int
RSCache_Dat1ConfigSeqDecodeInplace(
    struct RSCache_Dat1ConfigSeq* seq,
    char* data,
    int data_size)
{
    struct RSCache_Buffer buffer;

    assert(seq);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    /* Inits the record; an unknown code is logged and ends the entry, since
     * entries are only sequentially addressable. */
    RSCache_OpStreamDecode(&seq_jag_v1, seq, &buffer);
    return (int)buffer.position;
}

void
RSCache_Dat1ConfigSeqFreeInplace(struct RSCache_Dat1ConfigSeq* seq)
{
    if( !seq )
        return;
    RSCACHE_FREE(seq->frames);
    RSCACHE_FREE(seq->iframes);
    RSCACHE_FREE(seq->delay);
    RSCACHE_FREE(seq->walkmerge);
    memset(seq, 0, sizeof(*seq));
}

struct RSCache_Dat1ConfigSeqList*
RSCache_Dat1ConfigSeqListNewDecode(
    char* data,
    int data_size)
{
    struct RSCache_Dat1ConfigSeqList* list;
    struct RSCache_Buffer buffer;
    int count;

    if( data_size <= 0 )
        return NULL;
    assert(data);

    list = RSCACHE_MALLOC(sizeof(*list));
    assert(list);
    memset(list, 0, sizeof(*list));

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    count = g2_12(&buffer);
    if( count <= 0 )
        return list;

    list->seqs = RSCACHE_CALLOC((size_t)count, sizeof(*list->seqs));
    assert(list->seqs);
    list->seqs_count = count;

    for( int i = 0; i < count; i++ )
    {
        buffer.position += (uint32_t)RSCache_Dat1ConfigSeqDecodeInplace(
            &list->seqs[i],
            (char*)buffer.data + buffer.position,
            (int)(buffer.size - buffer.position));
    }

    return list;
}

void
RSCache_Dat1ConfigSeqListFree(struct RSCache_Dat1ConfigSeqList* list)
{
    if( !list )
        return;
    for( int i = 0; i < list->seqs_count; i++ )
        RSCache_Dat1ConfigSeqFreeInplace(&list->seqs[i]);
    RSCACHE_FREE(list->seqs);
    RSCACHE_FREE(list);
}

uint32_t
RSCache_Dat1ConfigSeqEncodeBound(const struct RSCache_Dat1ConfigSeq* seq)
{
    assert(seq);
    uint32_t bound = 1; /* terminator */
    if( seq->frame_count > 0 )
        bound += 2u + (uint32_t)seq->frame_count * 6u;
    bound += 3; /* loops */
    int wm = seq_jag_walkmerge_count(seq);
    if( wm > 0 )
        bound += 2u + (uint32_t)wm;
    bound += 1; /* stretches */
    bound += 2; /* priority */
    bound += 3; /* replaceheldleft */
    bound += 3; /* replaceheldright */
    bound += 2; /* maxloops */
    bound += 2; /* preanim_move */
    bound += 2; /* postanim_move */
    bound += 2; /* duplicate_behavior */
    return bound;
}

uint32_t
RSCache_Dat1ConfigSeqEncode(
    const struct RSCache_Dat1ConfigSeq* seq,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(seq != NULL);
    assert(out != NULL);

    if( out_capacity < RSCache_Dat1ConfigSeqEncodeBound(seq) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    /* Each row writes its opcode only where the value differs from the
     * default: the record has no presence bits. */
    return RSCache_OpStreamEncode(&seq_jag_v1, seq, &buffer);
}

uint32_t
RSCache_Dat1ConfigSeqListEncodeBound(const struct RSCache_Dat1ConfigSeqList* list)
{
    assert(list);
    uint32_t bound = 2;
    for( int i = 0; i < list->seqs_count; i++ )
        bound += RSCache_Dat1ConfigSeqEncodeBound(&list->seqs[i]);
    return bound;
}

uint32_t
RSCache_Dat1ConfigSeqListEncode(
    const struct RSCache_Dat1ConfigSeqList* list,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(list != NULL);
    assert(out != NULL);

    if( out_capacity < RSCache_Dat1ConfigSeqListEncodeBound(list) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    p2_12(&buffer, list->seqs_count);
    for( int i = 0; i < list->seqs_count; i++ )
    {
        uint32_t written = RSCache_Dat1ConfigSeqEncode(
            &list->seqs[i],
            out + buffer.position,
            out_capacity - buffer.position);
        if( written == 0 && RSCache_Dat1ConfigSeqEncodeBound(&list->seqs[i]) != 0 )
            return 0;
        buffer.position += written;
    }
    return buffer.position;
}
