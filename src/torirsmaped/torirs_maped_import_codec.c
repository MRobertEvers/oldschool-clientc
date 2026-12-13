/*
 * REQ_IMPORT's payload and FACT_IMPORT's answer (torirs_maped_import.h, the
 * wire section): both directions, so the client, the server and the tests
 * agree by construction. Linked by the client (MAPED_CLIENT_SRCS) and by
 * every binary that carries the server (torirs_maped_import_wire.c reads the
 * request with it); no server state here.
 */

#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_import.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char* const k_feature_names[TORIRSMAPED_IMPORT_FEATURE_COUNT] = {
    "heights", "floors", "settings", "locs", "npcs", "objs",
};

const char*
ToriRSMapEdImport_FeatureName(uint32_t feature_bit)
{
    for( int i = 0; i < TORIRSMAPED_IMPORT_FEATURE_COUNT; i++ )
        if( feature_bit == (1u << i) )
            return k_feature_names[i];
    return "?";
}

uint32_t
ToriRSMapEdImport_FeatureParse(const char* name)
{
    assert(name);
    for( int i = 0; i < TORIRSMAPED_IMPORT_FEATURE_COUNT; i++ )
        if( strcmp(name, k_feature_names[i]) == 0 )
            return 1u << i;
    return 0;
}

const char*
ToriRSMapEdImport_ChoiceName(uint32_t choice)
{
    return choice == TORIRSMAPED_IMPORT_COPY   ? "copy"
           : choice == TORIRSMAPED_IMPORT_KEEP ? "keep"
           : choice == TORIRSMAPED_IMPORT_SKIP ? "skip"
                                               : "?";
}

int
ToriRSMapEdImport_ChoiceParse(const char* name)
{
    assert(name);
    if( strcmp(name, "copy") == 0 )
        return TORIRSMAPED_IMPORT_COPY;
    if( strcmp(name, "keep") == 0 )
        return TORIRSMAPED_IMPORT_KEEP;
    if( strcmp(name, "skip") == 0 )
        return TORIRSMAPED_IMPORT_SKIP;
    return -1;
}

const char*
ToriRSMapEdImport_ProblemName(uint32_t kind)
{
    switch( kind )
    {
    case TORIRSMAPED_IMPORT_P_RECORD_MISSING:
        return "record missing";
    case TORIRSMAPED_IMPORT_P_RECORD_DIFFERS:
        return "record differs";
    case TORIRSMAPED_IMPORT_P_FLOOR_MISSING:
        return "floor missing";
    case TORIRSMAPED_IMPORT_P_OVERLAP:
        return "overlap";
    case TORIRSMAPED_IMPORT_P_STRADDLE:
        return "straddles the edge";
    case TORIRSMAPED_IMPORT_P_SOURCE:
        return "source unreadable";
    case TORIRSMAPED_IMPORT_P_FROZEN:
        return "target frozen";
    case TORIRSMAPED_IMPORT_P_REQUEST:
        return "refused";
    case TORIRSMAPED_IMPORT_P_NOTE:
        return "note";
    }
    return "?";
}

void
ToriRSMapEdImport_RequestEncode(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdImportRequest* request)
{
    assert(out);
    assert(request);
    assert(request->choice_count >= 0);
    assert(request->choice_count <= TORIRSMAPED_IMPORT_CHOICES_MAX);

    ToriRSMapEd_PutU32(out, request->op);
    ToriRSMapEd_PutString(out, request->source);
    ToriRSMapEd_PutU32(out, (uint32_t)request->x0);
    ToriRSMapEd_PutU32(out, (uint32_t)request->z0);
    ToriRSMapEd_PutU32(out, (uint32_t)request->x1);
    ToriRSMapEd_PutU32(out, (uint32_t)request->z1);
    ToriRSMapEd_PutU32(out, request->levels);
    ToriRSMapEd_PutU32(out, (uint32_t)request->dx);
    ToriRSMapEd_PutU32(out, (uint32_t)request->dz);
    ToriRSMapEd_PutU32(out, request->features);
    ToriRSMapEd_PutU32(out, request->add);
    ToriRSMapEd_PutU32(out, request->record_default);
    ToriRSMapEd_PutU32(out, (uint32_t)request->choice_count);
    for( int i = 0; i < request->choice_count; i++ )
    {
        ToriRSMapEd_PutString(out, request->choices[i].type);
        ToriRSMapEd_PutString(out, request->choices[i].name);
        ToriRSMapEd_PutU32(out, request->choices[i].choice);
    }
    ToriRSMapEd_PutU32(out, request->floor_choice);
    ToriRSMapEd_PutU32(out, request->plan_hash);
}

int
ToriRSMapEdImport_RequestDecode(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdImportRequest* out)
{
    struct ToriRSMapEdReader reader;
    uint32_t count;

    assert(out);
    memset(out, 0, sizeof(*out));
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->op = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->source, sizeof(out->source));
    out->x0 = (int)ToriRSMapEd_GetU32(&reader);
    out->z0 = (int)ToriRSMapEd_GetU32(&reader);
    out->x1 = (int)ToriRSMapEd_GetU32(&reader);
    out->z1 = (int)ToriRSMapEd_GetU32(&reader);
    out->levels = ToriRSMapEd_GetU32(&reader);
    out->dx = (int)ToriRSMapEd_GetU32(&reader);
    out->dz = (int)ToriRSMapEd_GetU32(&reader);
    out->features = ToriRSMapEd_GetU32(&reader);
    out->add = ToriRSMapEd_GetU32(&reader);
    out->record_default = ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_IMPORT_CHOICES_MAX )
        return 0;
    out->choice_count = (int)count;
    for( uint32_t i = 0; i < count; i++ )
    {
        ToriRSMapEd_GetString(&reader, out->choices[i].type, sizeof(out->choices[i].type));
        ToriRSMapEd_GetString(&reader, out->choices[i].name, sizeof(out->choices[i].name));
        out->choices[i].choice = ToriRSMapEd_GetU32(&reader);
    }
    out->floor_choice = ToriRSMapEd_GetU32(&reader);
    out->plan_hash = ToriRSMapEd_GetU32(&reader);
    return ToriRSMapEd_ReaderDone(&reader);
}

void
ToriRSMapEdImport_AnswerEncode(
    struct ToriRSMapEdBuf* out,
    const struct ToriRSMapEdImportAnswer* answer)
{
    assert(out);
    assert(answer);

    ToriRSMapEd_PutU32(out, answer->status);
    ToriRSMapEd_PutU32(out, answer->op);
    ToriRSMapEd_PutString(out, answer->sentence);
    ToriRSMapEd_PutU32(out, answer->plan_hash);
    ToriRSMapEd_PutU32(out, answer->commands);
    ToriRSMapEd_PutU32(out, (uint32_t)answer->count_count);
    for( int i = 0; i < answer->count_count; i++ )
    {
        ToriRSMapEd_PutU32(out, answer->counts[i].feature);
        ToriRSMapEd_PutU32(out, answer->counts[i].added);
        ToriRSMapEd_PutU32(out, answer->counts[i].replaced);
        ToriRSMapEd_PutU32(out, answer->counts[i].removed);
        ToriRSMapEd_PutU32(out, answer->counts[i].dropped);
    }
    ToriRSMapEd_PutU32(out, (uint32_t)answer->problem_count);
    for( int i = 0; i < answer->problem_count; i++ )
    {
        const struct ToriRSMapEdImportProblem* p = &answer->problems[i];
        ToriRSMapEd_PutU32(out, p->kind);
        ToriRSMapEd_PutU32(out, p->allowed);
        ToriRSMapEd_PutU32(out, p->choice);
        ToriRSMapEd_PutU32(out, p->count);
        ToriRSMapEd_PutString(out, p->type);
        ToriRSMapEd_PutString(out, p->name);
        ToriRSMapEd_PutString(out, p->text);
    }
    ToriRSMapEd_PutU32(out, (uint32_t)answer->square_count);
    for( int i = 0; i < answer->square_count; i++ )
    {
        ToriRSMapEd_PutU32(out, (uint32_t)answer->squares[i][0]);
        ToriRSMapEd_PutU32(out, (uint32_t)answer->squares[i][1]);
    }
    ToriRSMapEd_PutU32(out, (uint32_t)answer->world_count);
    for( int i = 0; i < answer->world_count; i++ )
    {
        ToriRSMapEd_PutString(out, answer->worlds[i]);
        ToriRSMapEd_PutU32(out, answer->world_frozen[i]);
    }
}

int
ToriRSMapEdImport_AnswerDecode(
    const uint8_t* body,
    uint32_t length,
    struct ToriRSMapEdImportAnswer* out)
{
    struct ToriRSMapEdReader reader;
    uint32_t count;

    assert(out);
    memset(out, 0, sizeof(*out));
    if( !body )
    {
        out->status = 2; /* EDITOR_HOST_IO_ERROR */
        snprintf(out->sentence, sizeof(out->sentence), "Import: the editor server did not answer");
        return 0;
    }
    ToriRSMapEd_ReaderInit(&reader, body, length);
    out->status = ToriRSMapEd_GetU32(&reader);
    out->op = ToriRSMapEd_GetU32(&reader);
    ToriRSMapEd_GetString(&reader, out->sentence, sizeof(out->sentence));
    out->plan_hash = ToriRSMapEd_GetU32(&reader);
    out->commands = ToriRSMapEd_GetU32(&reader);
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_IMPORT_FEATURE_COUNT )
        return 0;
    out->count_count = (int)count;
    for( uint32_t i = 0; i < count; i++ )
    {
        out->counts[i].feature = ToriRSMapEd_GetU32(&reader);
        out->counts[i].added = ToriRSMapEd_GetU32(&reader);
        out->counts[i].replaced = ToriRSMapEd_GetU32(&reader);
        out->counts[i].removed = ToriRSMapEd_GetU32(&reader);
        out->counts[i].dropped = ToriRSMapEd_GetU32(&reader);
    }
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_IMPORT_PROBLEMS_MAX )
        return 0;
    out->problem_count = (int)count;
    for( uint32_t i = 0; i < count; i++ )
    {
        struct ToriRSMapEdImportProblem* p = &out->problems[i];
        p->kind = ToriRSMapEd_GetU32(&reader);
        p->allowed = ToriRSMapEd_GetU32(&reader);
        p->choice = ToriRSMapEd_GetU32(&reader);
        p->count = ToriRSMapEd_GetU32(&reader);
        ToriRSMapEd_GetString(&reader, p->type, sizeof(p->type));
        ToriRSMapEd_GetString(&reader, p->name, sizeof(p->name));
        ToriRSMapEd_GetString(&reader, p->text, sizeof(p->text));
    }
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_IMPORT_SQUARES_MAX )
        return 0;
    out->square_count = (int)count;
    for( uint32_t i = 0; i < count; i++ )
    {
        out->squares[i][0] = (int)ToriRSMapEd_GetU32(&reader);
        out->squares[i][1] = (int)ToriRSMapEd_GetU32(&reader);
    }
    count = ToriRSMapEd_GetU32(&reader);
    if( count > TORIRSMAPED_IMPORT_WORLDS_MAX )
        return 0;
    out->world_count = (int)count;
    for( uint32_t i = 0; i < count; i++ )
    {
        ToriRSMapEd_GetString(&reader, out->worlds[i], sizeof(out->worlds[i]));
        out->world_frozen[i] = ToriRSMapEd_GetU32(&reader) ? 1 : 0;
    }
    return ToriRSMapEd_ReaderDone(&reader);
}

int
ToriRSMapEdImport_AnswerText(
    const struct ToriRSMapEdImportAnswer* answer,
    char* out,
    size_t out_size)
{
    size_t at = 0;

    assert(answer);
    assert(out);
    assert(out_size > 0);
#define IMPORT_TEXT_PUT(...)                                                                                     \
    do                                                                                                           \
    {                                                                                                            \
        int n_ = snprintf(out + (at < out_size ? at : out_size - 1), at < out_size ? out_size - at : 1,          \
            __VA_ARGS__);                                                                                        \
        if( n_ > 0 )                                                                                             \
            at += (size_t)n_;                                                                                    \
    } while( 0 )
    out[0] = '\0';
    IMPORT_TEXT_PUT("%s\n", answer->sentence);
    for( int i = 0; i < answer->count_count; i++ )
    {
        const struct ToriRSMapEdImportCount* c = &answer->counts[i];
        IMPORT_TEXT_PUT("%-8s added %u, replaced %u, removed %u, dropped %u\n",
            ToriRSMapEdImport_FeatureName(c->feature), c->added, c->replaced, c->removed, c->dropped);
    }
    for( int i = 0; i < answer->problem_count; i++ )
    {
        const struct ToriRSMapEdImportProblem* p = &answer->problems[i];
        IMPORT_TEXT_PUT("problem: %s%s%s%s%s: %s", ToriRSMapEdImport_ProblemName(p->kind), p->type[0] ? " " : "",
            p->type, p->name[0] ? ":" : "", p->name, p->text);
        if( p->allowed )
        {
            IMPORT_TEXT_PUT(" [choice %s; may be", ToriRSMapEdImport_ChoiceName(p->choice));
            for( uint32_t c = 0; c < 3; c++ )
                if( p->allowed & (1u << c) )
                    IMPORT_TEXT_PUT(" %s", ToriRSMapEdImport_ChoiceName(c));
            IMPORT_TEXT_PUT("]");
        }
        IMPORT_TEXT_PUT("\n");
    }
    if( answer->square_count > 0 )
    {
        IMPORT_TEXT_PUT("squares:");
        for( int i = 0; i < answer->square_count; i++ )
            IMPORT_TEXT_PUT(" m%d_%d", answer->squares[i][0], answer->squares[i][1]);
        IMPORT_TEXT_PUT("\n");
    }
#undef IMPORT_TEXT_PUT
    return (int)at;
}
