/*
 * REQ_LINKS's payload and FACT_LINKS's decoder (torirs_maped_links.h, "over
 * the wire"): the client's half. A unit of its own, beside the client's
 * request queue, so the asynchronous link's test can drive a links answer
 * without the server; the server writes FACT_LINKS in
 * torirs_maped_links_wire.c, field for field what this reads.
 */

#include "torirs_maped_links.h"

#include "mem/torirs_mem.h"
#include "torirs_maped.h"
#include "torirs_maped_buf.h"

#include <assert.h>
#include <string.h>

void
ToriRSMapEd_LinksQueryEncode(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdLinksQuery* query)
{
    assert(out);
    assert(query);
    ToriRSMapEd_PutU32(out, query->op);
    ToriRSMapEd_PutString(out, query->type);
    ToriRSMapEd_PutString(out, query->name);
    ToriRSMapEd_PutString(out, query->category);
    ToriRSMapEd_PutString(out, query->trigger);
    ToriRSMapEd_PutString(out, query->feature);
    ToriRSMapEd_PutString(out, query->quest);
    ToriRSMapEd_PutString(out, query->file);
    ToriRSMapEd_PutU32(out, (uint32_t)query->x);
    ToriRSMapEd_PutU32(out, (uint32_t)query->z);
    ToriRSMapEd_PutU32(out, (uint32_t)query->level);
    ToriRSMapEd_PutU32(out, (uint32_t)query->has_tile);
}

int
ToriRSMapEd_LinksAnswerDecode(
    uint32_t op,
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdLinksAnswer* out)
{
    struct ToriRSMapEdReader reader;
    uint32_t count;

    assert(out);
    memset(out, 0, sizeof(*out));
    out->status = EDITOR_HOST_IO_ERROR;
    /* null-sentinel: no answer (the request failed or timed out) */
    if( !body )
        return 0;
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->status = (int)ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->world, sizeof(out->world));
    ToriRSMapEd_GetString(&reader, out->why, sizeof(out->why));
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_LINKS_ROWS_MAX )
        reader.bad = 1;
    for( uint32_t i = 0; i < count && !reader.bad; i++ )
    {
        struct ToriRSMapEdLink* row = &out->rows[i];
        ToriRSMapEd_GetString(&reader, row->header, sizeof(row->header));
        ToriRSMapEd_GetString(&reader, row->trigger, sizeof(row->trigger));
        ToriRSMapEd_GetString(&reader, row->subject, sizeof(row->subject));
        ToriRSMapEd_GetString(&reader, row->rel, sizeof(row->rel));
        row->line = (int)ToriRSMapEd_GetU32(&reader);
        row->tier = (enum ToriRSMapEdLinkTier)ToriRSMapEd_GetU32(&reader);
        row->origin = (enum ToriRSMapEdLinkOrigin)ToriRSMapEd_GetU32(&reader);
        row->effective = (int)ToriRSMapEd_GetU32(&reader);
        row->config_rank = (int)ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, row->note, sizeof(row->note));
    }
    out->count = reader.bad ? 0 : (int)count;
    if( out->status == EDITOR_HOST_OK && op == TORIRSMAPED_LINKS_OP_PLAN_ADD )
    {
        out->rule = (int)ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, out->plan.rel, sizeof(out->plan.rel));
        ToriRSMapEd_GetString(&reader, out->plan.header, sizeof(out->plan.header));
        ToriRSMapEd_GetString(&reader, out->plan.note, sizeof(out->plan.note));
        ToriRSMapEd_GetString(&reader, out->plan.copy_of, sizeof(out->plan.copy_of));
        out->plan.copy_line = (int)ToriRSMapEd_GetU32(&reader);
        out->plan.rule = out->rule;
    }
    else if( out->status == EDITOR_HOST_OK && op == TORIRSMAPED_LINKS_OP_PLAN_COPY )
    {
        uint32_t size_plus;
        out->copy.status = (enum ToriRSMapEdCopyStatus)ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, out->copy.official, sizeof(out->copy.official));
        ToriRSMapEd_GetString(&reader, out->copy.copy, sizeof(out->copy.copy));
        ToriRSMapEd_GetString(&reader, out->copy.sources_text, sizeof(out->copy.sources_text));
        ToriRSMapEd_GetString(&reader, out->copy.hash, sizeof(out->copy.hash));
        ToriRSMapEd_GetString(&reader, out->copy.restate_in, sizeof(out->copy.restate_in));
        ToriRSMapEd_GetString(&reader, out->copy.why, sizeof(out->copy.why));
        out->copy_line = (int)ToriRSMapEd_GetU32(&reader);
        size_plus = ToriRSMapEd_GetU32(&reader);
        if( size_plus > 0 && !reader.bad )
        {
            uint32_t const size = size_plus - 1;
            if( reader.length - reader.at < size )
                reader.bad = 1;
            else
            {
                out->official_text = ToriMem_Alloc(ToriMem_Editor(), (size_t)size + 1);
                assert(out->official_text);
                memcpy(out->official_text, reader.data + reader.at, size);
                out->official_text[size] = '\0';
                out->official_length = size;
                reader.at += size;
            }
        }
    }
    if( !ToriRSMapEd_ReaderDone(&reader) )
    {
        ToriRSMapEd_LinksAnswerFree(out);
        memset(out, 0, sizeof(*out));
        out->status = EDITOR_HOST_IO_ERROR;
        return 0;
    }
    return 1;
}

void
ToriRSMapEd_LinksAnswerFree(struct ToriRSMapEdLinksAnswer* answer)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !answer )
        return;
    ToriMem_Free(ToriMem_Editor(), answer->official_text);
    answer->official_text = NULL;
    answer->official_length = 0;
}
