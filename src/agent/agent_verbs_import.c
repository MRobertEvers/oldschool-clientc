/*
 * The agent server's import verbs (docs/AGENT_API.md "Import a chunk"):
 * import_plan, import_apply and import_open. Each is the Import chunk
 * panel's Editor_Import_Start (editor/panels/edpanels.h) with the request
 * spelt as arguments; the plan's counts and problems are answered as data,
 * and the panel shows the same answer.
 *
 * The editor server plans and applies (REQ_IMPORT), so plan and apply are
 * ops that wait, frame by frame, for Editor_Import_Take -- the window never
 * waits on the server for them.
 */

#include "agent/agent_verbs.h"

#if !defined(__EMSCRIPTEN__)

#include "agent/agent_json.h"
#include "editor/editor_ui.h"
#include "editor/panels/edpanels.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped_import.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** How long an import verb waits for the server (a whole square may take a
 *  while to read and apply). */
#define AGENT_IMPORT_TIMEOUT_MS 180000

/** The import verb waiting for its answer: one at a time. */
static struct
{
    uint32_t serial;
    struct Editor_ImportResult* result;
} g_import_op;

/** A list argument: a string "a,b", an array of numbers, or one number, as
 *  text "a,b" into `out`. 1 present, 0 absent, -1 wrong (error written). */
static int
import_arg_list(
    struct AgentCtx* ctx,
    const char* key,
    char* out,
    size_t out_size)
{
    const struct AgentJsonValue* value = AgentJson_Get(ctx->request, key);
    size_t at = 0;

    out[0] = '\0';
    if( !value )
        return 0;
    if( value->type == AGENT_JSON_STRING )
    {
        snprintf(out, out_size, "%s", value->string);
        return 1;
    }
    if( value->type == AGENT_JSON_NUMBER )
    {
        snprintf(out, out_size, "%d", (int)value->number);
        return 1;
    }
    if( value->type == AGENT_JSON_ARRAY )
    {
        for( int i = 0; i < value->count && at < out_size; i++ )
        {
            const struct AgentJsonValue* e = AgentJson_At(ctx->request, value, i);
            if( e->type == AGENT_JSON_NUMBER )
                at += (size_t)snprintf(out + at, out_size - at, "%s%d", i ? "," : "", (int)e->number);
            else if( e->type == AGENT_JSON_STRING )
                at += (size_t)snprintf(out + at, out_size - at, "%s%s", i ? "," : "", e->string);
        }
        return 1;
    }
    Agent_ReplyError(ctx, "\"%s\" must be a list (\"a,b\"), a number or a string", key);
    return -1;
}

/** The request the arguments spell; 0 with the error written. */
static int
import_request_from_args(
    struct AgentCtx* ctx,
    uint32_t op,
    struct ToriRSMapEdImportRequest* out)
{
    const char* source = NULL;
    const char* square = NULL;
    const char* records = NULL;
    char list[512];
    int got;


    memset(out, 0, sizeof(*out));
    out->op = op;
    out->levels = 0xFu;
    out->features = TORIRSMAPED_IMPORT_F_ALL;
    out->record_default = TORIRSMAPED_IMPORT_COPY;
    out->floor_choice = TORIRSMAPED_IMPORT_SKIP;

    if( Agent_ArgString(ctx, "source", &source) <= 0 )
    {
        if( !source )
            Agent_ReplyError(ctx, "name the source world: source=osrs243 (any world under pack/, frozen ones too)");
        return 0;
    }
    snprintf(out->source, sizeof(out->source), "%s", source);
    got = Agent_ArgString(ctx, "square", &square);
    if( got < 0 )
        return 0;
    if( got > 0 )
    {
        int mx;
        int mz;
        char tail;
        if( sscanf(square, "m%d_%d%c", &mx, &mz, &tail) != 2 || mx < 0 || mz < 0 )
        {
            Agent_ReplyError(ctx, "square \"%s\" is not m<x>_<z> (m50_50)", square);
            return 0;
        }
        out->x0 = mx * 64;
        out->z0 = mz * 64;
        out->x1 = out->x0 + 64;
        out->z1 = out->z0 + 64;
    }
    else if( Agent_NeedInt(ctx, "x0", &out->x0) == 0 || Agent_NeedInt(ctx, "z0", &out->z0) == 0
             || Agent_NeedInt(ctx, "x1", &out->x1) == 0 || Agent_NeedInt(ctx, "z1", &out->z1) == 0 )
        return 0;
    if( Agent_ArgInt(ctx, "dx", &out->dx) < 0 || Agent_ArgInt(ctx, "dz", &out->dz) < 0 )
        return 0;

    got = import_arg_list(ctx, "levels", list, sizeof(list));
    if( got < 0 )
        return 0;
    if( got > 0 )
    {
        char* save = NULL;
        out->levels = 0;
        for( char* tok = strtok_r(list, ",", &save); tok; tok = strtok_r(NULL, ",", &save) )
        {
            int const level = atoi(tok);
            if( level < 0 || level > 3 )
            {
                Agent_ReplyError(ctx, "level %d: levels are 0 to 3", level);
                return 0;
            }
            out->levels |= 1u << level;
        }
    }
    got = import_arg_list(ctx, "features", list, sizeof(list));
    if( got < 0 )
        return 0;
    if( got > 0 )
    {
        char* save = NULL;
        out->features = 0;
        for( char* tok = strtok_r(list, ",", &save); tok; tok = strtok_r(NULL, ",", &save) )
        {
            uint32_t const bit = ToriRSMapEdImport_FeatureParse(tok);
            if( !bit && strcmp(tok, "all") != 0 )
            {
                Agent_ReplyError(ctx, "feature \"%s\" is none of heights, floors, settings, locs, npcs, objs, all",
                    tok);
                return 0;
            }
            out->features |= bit ? bit : TORIRSMAPED_IMPORT_F_ALL;
        }
    }
    got = import_arg_list(ctx, "add", list, sizeof(list));
    if( got < 0 )
        return 0;
    if( got > 0 )
    {
        char* save = NULL;
        for( char* tok = strtok_r(list, ",", &save); tok; tok = strtok_r(NULL, ",", &save) )
        {
            uint32_t const bit = ToriRSMapEdImport_FeatureParse(tok);
            if( !(bit & TORIRSMAPED_IMPORT_F_MERGEABLE) )
            {
                Agent_ReplyError(ctx, "add=\"%s\": only locs, npcs and objs take ADD (terrain replaces)", tok);
                return 0;
            }
            out->add |= bit;
        }
    }
    got = Agent_ArgString(ctx, "records", &records);
    if( got < 0 )
        return 0;
    if( got > 0 )
    {
        int const choice = ToriRSMapEdImport_ChoiceParse(records);
        if( choice < 0 )
        {
            Agent_ReplyError(ctx, "records=\"%s\" is none of copy, keep, skip", records);
            return 0;
        }
        out->record_default = (uint32_t)choice;
    }
    /* choice=<type>:<name>=<copy|keep|skip>[,...] */
    got = import_arg_list(ctx, "choice", list, sizeof(list));
    if( got < 0 )
        return 0;
    if( got > 0 )
    {
        char* save = NULL;
        for( char* tok = strtok_r(list, ",", &save); tok; tok = strtok_r(NULL, ",", &save) )
        {
            char* colon = strchr(tok, ':');
            char* eq = colon ? strchr(colon, '=') : NULL;
            int choice;
            struct ToriRSMapEdImportRecordChoice* row;
            if( !colon || !eq || out->choice_count >= TORIRSMAPED_IMPORT_CHOICES_MAX )
            {
                Agent_ReplyError(ctx, "choice \"%s\" is not <type>:<name>=<copy|keep|skip> (loc:barrel=skip)", tok);
                return 0;
            }
            *colon = '\0';
            *eq = '\0';
            choice = ToriRSMapEdImport_ChoiceParse(eq + 1);
            if( choice < 0 )
            {
                Agent_ReplyError(ctx, "choice for %s:%s is \"%s\": copy, keep or skip", tok, colon + 1, eq + 1);
                return 0;
            }
            row = &out->choices[out->choice_count++];
            snprintf(row->type, sizeof(row->type), "%s", tok);
            snprintf(row->name, sizeof(row->name), "%s", colon + 1);
            row->choice = (uint32_t)choice;
        }
    }
    /* The hash is a u32 (as plan_hash answers it), past an int's range. */
    {
        const struct AgentJsonValue* value = AgentJson_Get(ctx->request, "hash");
        if( value && value->type != AGENT_JSON_NUMBER )
        {
            Agent_ReplyError(ctx, "\"hash\" must be the number a plan answered as plan_hash");
            return 0;
        }
        if( value )
            out->plan_hash = (uint32_t)(long long)value->number;
    }

    return 1;
}

static void
import_reply(
    struct AgentCtx* ctx,
    const struct Editor_ImportResult* result)
{
    const struct ToriRSMapEdImportAnswer* a = &result->answer;
    struct AgentJsonWriter* out = Agent_ReplyBegin(ctx);
    char* text;

    AgentJsonW_KBool(out, "done", result->ok != 0);
    AgentJsonW_KInt(out, "status", (int)a->status);
    AgentJsonW_KStr(out, "op", a->op == TORIRSMAPED_IMPORT_OP_APPLY ? "apply" : "plan");
    AgentJsonW_KStr(out, "sentence", a->sentence);
    AgentJsonW_KInt(out, "plan_hash", (long long)a->plan_hash);
    AgentJsonW_KInt(out, "commands", (int)a->commands);
    AgentJsonW_Key(out, "counts");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < a->count_count; i++ )
    {
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "feature", ToriRSMapEdImport_FeatureName(a->counts[i].feature));
        AgentJsonW_KInt(out, "added", (int)a->counts[i].added);
        AgentJsonW_KInt(out, "replaced", (int)a->counts[i].replaced);
        AgentJsonW_KInt(out, "removed", (int)a->counts[i].removed);
        AgentJsonW_KInt(out, "dropped", (int)a->counts[i].dropped);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_Key(out, "problems");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < a->problem_count; i++ )
    {
        const struct ToriRSMapEdImportProblem* p = &a->problems[i];
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "kind", ToriRSMapEdImport_ProblemName(p->kind));
        AgentJsonW_KStr(out, "type", p->type);
        AgentJsonW_KStr(out, "name", p->name);
        AgentJsonW_KStr(out, "text", p->text);
        AgentJsonW_KInt(out, "count", (int)p->count);
        if( p->allowed )
        {
            AgentJsonW_KStr(out, "choice", ToriRSMapEdImport_ChoiceName(p->choice));
            AgentJsonW_Key(out, "choices");
            AgentJsonW_ArrBegin(out);
            for( uint32_t c = 0; c < 3; c++ )
                if( p->allowed & (1u << c) )
                    AgentJsonW_Str(out, ToriRSMapEdImport_ChoiceName(c));
            AgentJsonW_ArrEnd(out);
        }
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    AgentJsonW_Key(out, "squares");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < a->square_count; i++ )
    {
        char key[32];
        snprintf(key, sizeof(key), "m%d_%d", a->squares[i][0], a->squares[i][1]);
        AgentJsonW_Str(out, key);
    }
    AgentJsonW_ArrEnd(out);
    text = ToriMem_Alloc(ToriMem_Editor(), 32768);
    assert(text);
    (void)ToriRSMapEdImport_AnswerText(a, text, 32768);
    AgentJsonW_KStr(out, "text", text);
    ToriMem_Free(ToriMem_Editor(), text);
    Agent_ReplyEnd(ctx);
}

static int
import_op_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    int state;

    if( !eui )
    {
        Agent_ReplyError(ctx, "the editor closed while the import verb waited for its server");
        return 1;
    }
    state = Editor_Import_Take(eui, g_import_op.serial, g_import_op.result);
    if( state == 0 )
    {
        if( ctx->now_ms < op->deadline_ms )
            return 0;
        Agent_ReplyError(ctx, "the editor server did not answer the import in %d ms", AGENT_IMPORT_TIMEOUT_MS);
        return 1;
    }
    if( state < 0 )
    {
        Agent_ReplyError(ctx, "%s", g_import_op.result->answer.sentence);
        return 1;
    }
    import_reply(ctx, g_import_op.result);
    return 1;
}

static enum AgentVerbResult
import_verb(
    struct AgentCtx* ctx,
    uint32_t op_kind)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct ToriRSMapEdImportRequest* request;
    struct AgentOp* op;
    enum AgentVerbResult verdict = AGENT_VERB_DONE;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !g_import_op.result )
    {
        g_import_op.result = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*g_import_op.result));
        assert(g_import_op.result);
    }
    request = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*request));
    assert(request);
    if( !import_request_from_args(ctx, op_kind, request) )
    {
        ToriMem_Free(ToriMem_Editor(), request);
        return AGENT_VERB_DONE;
    }
    if( op_kind == TORIRSMAPED_IMPORT_OP_APPLY && request->plan_hash == 0 )
        request->plan_hash = Editor_Import_LastPlanHash(eui);
    /* The panel shows what the agent asks (and its answer). */
    (void)Editor_Import_Fill(eui, request);
    if( Editor_Import_Start(eui, request, g_import_op.result) )
        import_reply(ctx, g_import_op.result);
    else
    {
        g_import_op.serial = g_import_op.result->serial;
        op = Agent_OpArm(ctx, import_op_step, 0);
        op->deadline_ms = ctx->now_ms + AGENT_IMPORT_TIMEOUT_MS;
        verdict = AGENT_VERB_PENDING;
    }
    ToriMem_Free(ToriMem_Editor(), request);
    return verdict;
}

static enum AgentVerbResult
verb_import_plan(struct AgentCtx* ctx)
{
    return import_verb(ctx, TORIRSMAPED_IMPORT_OP_PLAN);
}

static enum AgentVerbResult
verb_import_apply(struct AgentCtx* ctx)
{
    return import_verb(ctx, TORIRSMAPED_IMPORT_OP_APPLY);
}

/** `import_open`: the panel, its fields filled from the arguments when a
 *  source is named, nothing asked. */
static enum AgentVerbResult
verb_import_open(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct ToriRSMapEdImportRequest* request;
    char why[200];
    int ok;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Editor_Import_Available(eui, why, sizeof(why)) )
    {
        Agent_ReplyError(ctx, "Import chunk refused: %s", why);
        return AGENT_VERB_DONE;
    }
    if( !AgentJson_Get(ctx->request, "source") )
    {
        ok = Editor_Import_Show(eui);
        if( ok )
            Agent_ReplyOk(ctx);
        else
            Agent_ReplyError(ctx, "the Import chunk panel did not open");
        return AGENT_VERB_DONE;
    }
    request = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*request));
    assert(request);
    if( import_request_from_args(ctx, TORIRSMAPED_IMPORT_OP_PLAN, request) )
    {
        if( Editor_Import_Fill(eui, request) )
            Agent_ReplyOk(ctx);
        else
            Agent_ReplyError(ctx, "the Import chunk panel did not open");
    }
    ToriMem_Free(ToriMem_Editor(), request);
    return AGENT_VERB_DONE;
}

#define IMPORT_ARGS "source square x0 z0 x1 z1 levels dx dz features add records choice hash"

const struct AgentVerb g_agent_verbs_import[] = {
    { "import_plan", IMPORT_ARGS, AGENT_VERB_EDITOR, verb_import_plan,
        "Plan importing a chunk of another world into the open one: counts and problems; nothing changes." },
    { "import_apply", IMPORT_ARGS, AGENT_VERB_EDITOR, verb_import_apply,
        "Apply an import as one undo step (hash: the plan's; default the last plan's). Save writes it." },
    { "import_open", IMPORT_ARGS, AGENT_VERB_EDITOR, verb_import_open,
        "Open Edit > Import chunk..., its fields filled from the arguments when a source is named." },
    { NULL, NULL, 0, NULL, NULL },
};

#else /* __EMSCRIPTEN__ */

const struct AgentVerb g_agent_verbs_import[] = {
    { NULL, NULL, 0, NULL, NULL },
};

#endif
