/*
 * The agent server's link verbs (docs/AGENT_API.md "Links"): links,
 * open_trigger, add_trigger, open_config, open_spawn, what_is_here,
 * open_quest, make_copy and external_editor. Each is the Triggers panel's
 * Editor_Links_Start (editor/panels/edpanels.h) with the request spelt as
 * arguments, its rows and its command line answered as data. `dry_run`
 * answers what would be opened or written, and starts and writes nothing.
 *
 * The editor server answers the lookups (REQ_LINKS), so each verb is an op
 * that waits, frame by frame, for Editor_Links_Take -- the window never
 * waits on the server for them.
 */

#include "agent/agent_verbs.h"

#if !defined(__EMSCRIPTEN__)

#include "editor/editor.h"
#include "editor/editor_host.h"
#include "torirsmaped/torirs_maped.h"
#include "editor/editor_open_cmd.h"
#include "editor/editor_ui.h"
#include "editor/panels/edpanels.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/** A backstop only. A link question is failed by the link itself, a minute
 *  after the server last answered anything of this window's (a request
 *  behind others is not late while those are being answered:
 *  editor_host_remote.c pending_check_deadlines), and the verb then answers
 *  that. A fixed minute from the ask failed the first make_copy of a slow
 *  session (every request delayed 1.5 s, the links built first, a -j32
 *  build alongside) at 60.02 s while its answer was on its way and landed
 *  (test_verb_waits, 2026-12-14). */
#define AGENT_LINKS_TIMEOUT_MS (10 * 60 * 1000)

/** The link verb waiting for its answer: one at a time (the panel asks one
 *  question at a time too). `links` asks three in turn and keeps each
 *  part's rows. */
static struct
{
    struct Editor_LinksRequest req;
    struct Editor_LinksResult result;
    uint32_t serial;
    /** `links`: the part asked (0 triggers, 1 configs, 2 spawns), the rows
     *  of the parts done. -1 for the other verbs. */
    int part;
    struct ToriRSMapEdLink* part_rows[3];
    int part_count[3];
    char part_world[64];
    /** The request's strings, kept for asking it again (links_op_step). */
    char trigger[64];
    char feature[64];
    char quest[64];
    char file[512];
    /** `links` of an entity: its three parts asked at once (Editor_Links_Ask),
     *  each ticket 0 once taken. */
    uint32_t part_ticket[3];
    struct Editor_LinksRequest part_req[3];
} g_links_op;

/** `entity` ("npc:hans"), `category`, `tile` ([x, z, level]) and the
 *  selection when neither is given. 1, or 0 with the error written. */
static int
links_args(
    struct AgentCtx* ctx,
    struct EditorUi* eui,
    struct Editor_LinksRequest* req)
{
    const char* entity = NULL;
    const char* category = NULL;
    int tile[3] = { 0, 0, 0 };
    int got_entity;
    int got_tile;
    int got_category;
    char why[256];

    req->row = -1;
    got_entity = Agent_ArgString(ctx, "entity", &entity);
    if( got_entity < 0 )
        return 0;
    got_tile = Agent_ArgInts(ctx, "tile", tile, 3);
    if( got_tile < 0 )
        return 0;
    got_category = Agent_ArgString(ctx, "category", &category);
    if( got_category < 0 )
        return 0;
    if( got_entity )
    {
        const char* colon = strchr(entity, ':');
        if( !colon || colon == entity || (size_t)(colon - entity) >= sizeof(req->type) || !colon[1] )
        {
            Agent_ReplyError(ctx, "entity \"%s\" is not <type>:<name> (npc:hans, loc:poordoor, obj:coins, "
                                  "com:bank:deposit)",
                entity);
            return 0;
        }
        snprintf(req->type, sizeof(req->type), "%.*s", (int)(colon - entity), entity);
        snprintf(req->name, sizeof(req->name), "%s", colon + 1);
    }
    if( got_tile )
    {
        req->x = tile[0];
        req->z = tile[1];
        req->level = tile[2];
        req->has_tile = 1;
    }
    if( !got_entity && !got_tile && !Editor_Links_FromSelection(eui, req, why, sizeof(why)) )
    {
        Agent_ReplyError(ctx, "nothing to link from: %s, or name entity=<type>:<name> or tile=x,z,level", why);
        return 0;
    }
    if( got_category )
        snprintf(req->category, sizeof(req->category), "%s", category);
    else if( req->name[0] )
        Editor_Links_Category(eui, req->type, req->name, req->category, sizeof(req->category));
    return 1;
}

static void
links_write_row(
    struct AgentJsonWriter* out,
    const struct ToriRSMapEdLink* row)
{
    AgentJsonW_ObjBegin(out);
    AgentJsonW_KStr(out, "header", row->header);
    AgentJsonW_KStr(out, "path", row->rel);
    AgentJsonW_KInt(out, "line", row->line);
    AgentJsonW_KStr(out, "tier", ToriRSMapEd_LinkTierName(row->tier));
    AgentJsonW_KStr(out, "origin", ToriRSMapEd_LinkOriginName(row->origin));
    AgentJsonW_KBool(out, "effective", row->effective != 0);
    if( row->config_rank )
        AgentJsonW_KInt(out, "config_rank", row->config_rank);
    AgentJsonW_KStr(out, "note", row->note);
    AgentJsonW_ObjEnd(out);
}

static enum AgentVerbResult
links_reply(
    struct AgentCtx* ctx,
    const struct Editor_LinksRequest* req,
    const struct Editor_LinksResult* result,
    int ok)
{
    struct AgentJsonWriter* out;

    if( !ok && result->count == 0 && !result->target[0] )
    {
        Agent_ReplyError(ctx, "%s", result->status);
        return AGENT_VERB_DONE;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KBool(out, "done", ok != 0);
    AgentJsonW_KStr(out, "status", result->status);
    AgentJsonW_KStr(out, "world", result->world);
    if( req->name[0] )
    {
        char entity[TORIRSMAPED_LINKS_NAME_MAX + 16];
        snprintf(entity, sizeof(entity), "%s:%s", req->type, req->name);
        AgentJsonW_KStr(out, "entity", entity);
        AgentJsonW_KStr(out, "category", req->category);
    }
    if( req->has_tile )
    {
        int const tile[3] = { req->x, req->z, req->level };
        AgentJsonW_KInts(out, "tile", tile, 3);
    }
    AgentJsonW_KBool(out, "dry_run", req->dry_run != 0);
    if( result->target[0] )
    {
        AgentJsonW_KStr(out, "target", result->target);
        AgentJsonW_KInt(out, "target_line", result->target_line);
    }
    if( result->command[0] )
        AgentJsonW_KStr(out, "command", result->command);
    /* An agent session starts nothing until it arms an editor: the command
     * above is what it would have run (editor_host.h). */
    if( result->command[0] && !req->dry_run )
        AgentJsonW_KBool(out, "held", Editor_HostLocalLaunchHeld('e'));
    if( req->action == EDITOR_LINKS_ADD_TRIGGER )
    {
        AgentJsonW_KInt(out, "rule", result->rule);
        AgentJsonW_KStr(out, "header", result->plan.header);
        AgentJsonW_KStr(out, "note", result->plan.note);
        if( result->plan.copy_of[0] )
            AgentJsonW_KStr(out, "copy_of", result->plan.copy_of);
    }
    if( req->action == EDITOR_LINKS_MAKE_COPY )
    {
        AgentJsonW_KStr(out, "official", result->copy.official);
        AgentJsonW_KStr(out, "copy", result->copy.copy);
        AgentJsonW_KStr(out, "arrow", result->copy.sources_text);
        AgentJsonW_KStr(out, "restate_in", result->copy.restate_in);
    }
    AgentJsonW_Key(out, "rows");
    AgentJsonW_ArrBegin(out);
    for( int i = 0; i < result->count; i++ )
        links_write_row(out, &result->rows[i]);
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

/** `links`'s reply: each part's rows under its key. */
static void
links_reply_parts(
    struct AgentCtx* ctx,
    const struct Editor_LinksRequest* req)
{
    static const char* const k_keys[] = { "triggers", "configs", "spawns" };
    struct AgentJsonWriter* out = Agent_ReplyBegin(ctx);
    char entity[TORIRSMAPED_LINKS_NAME_MAX + 16];

    AgentJsonW_KStr(out, "world", g_links_op.part_world);
    snprintf(entity, sizeof(entity), "%s:%s", req->type, req->name);
    AgentJsonW_KStr(out, "entity", entity);
    AgentJsonW_KStr(out, "category", req->category);
    for( int p = 0; p < 3; p++ )
    {
        AgentJsonW_Key(out, k_keys[p]);
        AgentJsonW_ArrBegin(out);
        for( int i = 0; i < g_links_op.part_count[p]; i++ )
            links_write_row(out, &g_links_op.part_rows[p][i]);
        AgentJsonW_ArrEnd(out);
    }
    Agent_ReplyEnd(ctx);
}

/** Once a frame while a link verb waits: its answer, when the panel has
 *  finished it (Editor_Links_Take); `links` asks its next part. */
static int
links_op_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    int state;

    if( !eui )
    {
        Agent_ReplyError(ctx, "the editor closed while the link verb waited for its server");
        return 1;
    }
    {
        unsigned const waits_before = Editor_HostMapEdActionWaits();
        unsigned const changes_before = Editor_HostMapEdChangesSent();
        state = Editor_Links_Take(eui, g_links_op.serial, &g_links_op.result);
        /* The action found a document it edits still on its way and changed
         * nothing (Make copy and Add trigger are all or nothing): ask it
         * again, until its documents are in -- the verb answers what it did,
         * never "ok" for an action that did not happen. */
        if( state != 0 && g_links_op.part < 0 && Editor_HostMapEdActionWaits() != waits_before
            && Editor_HostMapEdChangesSent() == changes_before && ctx->now_ms < op->deadline_ms )
        {
            if( Editor_Links_Start(eui, &g_links_op.req, 0, &g_links_op.result) )
            {
                (void)links_reply(ctx, &g_links_op.req, &g_links_op.result, g_links_op.result.ok);
                return 1;
            }
            g_links_op.serial = g_links_op.result.serial;
            return 0;
        }
    }
    if( state == 0 )
    {
        if( ctx->now_ms < op->deadline_ms )
            return 0;
        Agent_ReplyError(ctx, "the editor server did not answer the link question in %d ms", AGENT_LINKS_TIMEOUT_MS);
        return 1;
    }
    if( state < 0 )
    {
        Agent_ReplyError(ctx, "%s", g_links_op.result.status);
        return 1;
    }
    if( g_links_op.part < 0 )
    {
        (void)links_reply(ctx, &g_links_op.req, &g_links_op.result, g_links_op.result.ok);
        return 1;
    }
    if( g_links_op.part == 0 && !g_links_op.result.world[0] )
    {
        Agent_ReplyError(ctx, "%s", g_links_op.result.status);
        return 1;
    }
    {
        int const p = g_links_op.part;
        int const n = g_links_op.result.count;
        if( !g_links_op.part_rows[p] )
        {
            g_links_op.part_rows[p] =
                ToriMem_Calloc(ToriMem_Editor(), TORIRSMAPED_LINKS_ROWS_MAX, sizeof(*g_links_op.part_rows[p]));
            assert(g_links_op.part_rows[p]);
        }
        memcpy(g_links_op.part_rows[p], g_links_op.result.rows, (size_t)n * sizeof(*g_links_op.result.rows));
        g_links_op.part_count[p] = n;
        if( p == 0 )
            snprintf(g_links_op.part_world, sizeof(g_links_op.part_world), "%s", g_links_op.result.world);
    }
    if( g_links_op.part == 2 )
    {
        links_reply_parts(ctx, &g_links_op.req);
        return 1;
    }
    g_links_op.part++;
    g_links_op.req.action = g_links_op.part == 1 ? EDITOR_LINKS_OPEN_CONFIG : EDITOR_LINKS_OPEN_SPAWN;
    if( Editor_Links_Start(eui, &g_links_op.req, 0, &g_links_op.result) )
    {
        /* Refused before it was asked: an empty part. */
        g_links_op.part_count[g_links_op.part] = 0;
        if( g_links_op.part == 2 )
        {
            links_reply_parts(ctx, &g_links_op.req);
            return 1;
        }
        g_links_op.part++;
        g_links_op.req.action = EDITOR_LINKS_OPEN_SPAWN;
        if( Editor_Links_Start(eui, &g_links_op.req, 0, &g_links_op.result) )
        {
            g_links_op.part_count[2] = 0;
            links_reply_parts(ctx, &g_links_op.req);
            return 1;
        }
    }
    g_links_op.serial = g_links_op.result.serial;
    return 0;
}

/** `links` of an entity: its three parts were asked together; each answer
 *  is taken as it comes, and the reply goes when the last is in. */
static int
links_parts_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    int left = 0;

    if( !eui )
    {
        Agent_ReplyError(ctx, "the editor closed while the link verb waited for its server");
        return 1;
    }
    for( int p = 0; p < 3; p++ )
    {
        struct ToriRSMapEdLinksAnswer* answer;
        if( g_links_op.part_ticket[p] == 0 )
            continue;
        answer = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*answer));
        assert(answer);
        if( !Editor_Links_AskTake(eui, g_links_op.part_ticket[p], &g_links_op.part_req[p], answer) )
        {
            left++;
            ToriMem_Free(ToriMem_Editor(), answer);
            continue;
        }
        g_links_op.part_ticket[p] = 0;
        if( !g_links_op.part_rows[p] )
        {
            g_links_op.part_rows[p] =
                ToriMem_Calloc(ToriMem_Editor(), TORIRSMAPED_LINKS_ROWS_MAX, sizeof(*g_links_op.part_rows[p]));
            assert(g_links_op.part_rows[p]);
        }
        g_links_op.part_count[p] = 0;
        if( answer->status == EDITOR_HOST_OK )
        {
            int const n = answer->count < TORIRSMAPED_LINKS_ROWS_MAX ? answer->count : TORIRSMAPED_LINKS_ROWS_MAX;
            memcpy(g_links_op.part_rows[p], answer->rows, (size_t)n * sizeof(*answer->rows));
            g_links_op.part_count[p] = n;
            if( !g_links_op.part_world[0] )
                snprintf(g_links_op.part_world, sizeof(g_links_op.part_world), "%s", answer->world);
        }
        else if( p == 0 )
            snprintf(g_links_op.result.status, sizeof(g_links_op.result.status), "Links refused: %s",
                answer->status == EDITOR_HOST_REFUSED ? answer->why : "the editor server did not answer");
        ToriRSMapEd_LinksAnswerFree(answer);
        ToriMem_Free(ToriMem_Editor(), answer);
    }
    if( left > 0 )
    {
        if( ctx->now_ms < op->deadline_ms )
            return 0;
        for( int p = 0; p < 3; p++ )
            if( g_links_op.part_ticket[p] != 0 )
            {
                Editor_HostMapEdRequestRelease(&eui->editor->host, g_links_op.part_ticket[p]);
                g_links_op.part_ticket[p] = 0;
            }
        Agent_ReplyError(ctx, "the editor server did not answer the link question in %d ms", AGENT_LINKS_TIMEOUT_MS);
        return 1;
    }
    if( !g_links_op.part_world[0] )
    {
        Agent_ReplyError(ctx, "%s", g_links_op.result.status[0] ? g_links_op.result.status : "Links refused");
        return 1;
    }
    links_reply_parts(ctx, &g_links_op.req);
    return 1;
}

/** Wait for the answer to request `serial` (`part` 0 for `links`' first
 *  part, -1 for a single action). The request's strings are not kept: the
 *  panel copied what it sent, and the reply needs only the entity. */
static void
links_op_arm(
    struct AgentCtx* ctx,
    const struct Editor_LinksRequest* req,
    uint32_t serial,
    int part)
{
    struct AgentOp* op = Agent_OpArm(ctx, links_op_step, 0);

    g_links_op.req = *req;
    /* Kept: the action is asked again when its documents were on their way. */
    snprintf(g_links_op.trigger, sizeof(g_links_op.trigger), "%s", req->trigger ? req->trigger : "");
    snprintf(g_links_op.feature, sizeof(g_links_op.feature), "%s", req->feature ? req->feature : "");
    snprintf(g_links_op.quest, sizeof(g_links_op.quest), "%s", req->quest ? req->quest : "");
    snprintf(g_links_op.file, sizeof(g_links_op.file), "%s", req->file ? req->file : "");
    g_links_op.req.trigger = req->trigger ? g_links_op.trigger : NULL;
    g_links_op.req.feature = req->feature ? g_links_op.feature : NULL;
    g_links_op.req.quest = req->quest ? g_links_op.quest : NULL;
    g_links_op.req.file = req->file ? g_links_op.file : NULL;
    g_links_op.serial = serial;
    g_links_op.part = part;
    for( int p = 0; p < 3; p++ )
        g_links_op.part_count[p] = 0;
    g_links_op.part_world[0] = '\0';
    op->deadline_ms = ctx->now_ms + AGENT_LINKS_TIMEOUT_MS;
}

static enum AgentVerbResult
links_verb(
    struct AgentCtx* ctx,
    enum Editor_LinksAction action)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct Editor_LinksRequest req;
    struct Editor_LinksResult* result;
    const char* trigger = NULL;
    const char* feature = NULL;
    const char* quest = NULL;
    const char* file = NULL;
    int dry_run = 0;
    int restate = 0;
    int row = -1;
    int ok;
    enum AgentVerbResult verdict;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Editor_UiPanelSelf(eui, "triggers") )
    {
        Agent_ReplyError(ctx, "this window has no Triggers panel, which the links live in");
        return AGENT_VERB_DONE;
    }
    memset(&req, 0, sizeof(req));
    req.action = action;
    if( Agent_ArgBool(ctx, "dry_run", &dry_run) < 0 || Agent_ArgBool(ctx, "restate", &restate) < 0
        || Agent_ArgString(ctx, "trigger", &trigger) < 0 || Agent_ArgString(ctx, "feature", &feature) < 0
        || Agent_ArgString(ctx, "quest", &quest) < 0 || Agent_ArgString(ctx, "file", &file) < 0
        || Agent_ArgInt(ctx, "row", &row) < 0 )
        return AGENT_VERB_DONE;
    if( action != EDITOR_LINKS_OPEN_QUEST && !(action == EDITOR_LINKS_ADD_TRIGGER && quest)
        && !(action == EDITOR_LINKS_MAKE_COPY && file) && !links_args(ctx, eui, &req) )
        return AGENT_VERB_DONE;
    if( (action == EDITOR_LINKS_ADD_TRIGGER && quest) || (action == EDITOR_LINKS_MAKE_COPY && file) )
    {
        /* An entity is optional here: take one if it was named. */
        const char* entity = NULL;
        if( Agent_ArgString(ctx, "entity", &entity) > 0 && !links_args(ctx, eui, &req) )
            return AGENT_VERB_DONE;
    }
    req.action = action;
    req.dry_run = dry_run;
    req.restate = restate;
    req.trigger = trigger;
    req.feature = feature;
    req.quest = quest;
    req.file = file;
    req.row = row;
    result = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*result));
    assert(result);
    /* An agent names what it links from: its answer is never dropped for
     * a selection that changed meanwhile. */
    if( Editor_Links_Start(eui, &req, 0, result) )
    {
        ok = result->ok;
        verdict = links_reply(ctx, &req, result, ok);
        ToriMem_Free(ToriMem_Editor(), result);
        return verdict;
    }
    links_op_arm(ctx, &req, result->serial, -1);
    ToriMem_Free(ToriMem_Editor(), result);
    return AGENT_VERB_PENDING;
}

/** `links`: the handlers (or a tile's rows), plus the config and spawn rows
 *  of an entity, nothing opened. */
static enum AgentVerbResult
verb_links(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct Editor_LinksRequest req;
    struct Editor_LinksResult* result;
    struct AgentJsonWriter* out;
    static const enum Editor_LinksAction k_parts[] = { EDITOR_LINKS_LIST, EDITOR_LINKS_OPEN_CONFIG,
        EDITOR_LINKS_OPEN_SPAWN };
    static const char* const k_keys[] = { "triggers", "configs", "spawns" };

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Editor_UiPanelSelf(eui, "triggers") )
    {
        Agent_ReplyError(ctx, "this window has no Triggers panel, which the links live in");
        return AGENT_VERB_DONE;
    }
    memset(&req, 0, sizeof(req));
    if( !links_args(ctx, eui, &req) )
        return AGENT_VERB_DONE;
    result = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*result));
    assert(result);
    req.dry_run = 1;
    if( req.name[0] && (Editor_HostMapEdCapabilities(&eui->editor->host) & TORIRSMAPED_CAP_LINKS) )
    {
        /* The three parts at once: the server answers each in about a
         * millisecond, so asked one after another (a frame each) the verb
         * took 119-145 ms; together it is one round trip. */
        struct AgentOp* op = Agent_OpArm(ctx, links_parts_step, 0);
        g_links_op.req = req;
        g_links_op.part = 0;
        g_links_op.part_world[0] = '\0';
        g_links_op.result.status[0] = '\0';
        for( int p = 0; p < 3; p++ )
        {
            g_links_op.part_req[p] = req;
            g_links_op.part_req[p].action = k_parts[p];
            g_links_op.part_count[p] = 0;
            g_links_op.part_ticket[p] = Editor_Links_Ask(eui, &g_links_op.part_req[p]);
        }
        op->deadline_ms = ctx->now_ms + AGENT_LINKS_TIMEOUT_MS;
        ToriMem_Free(ToriMem_Editor(), result);
        return AGENT_VERB_PENDING;
    }
    req.action = req.name[0] ? k_parts[0] : EDITOR_LINKS_WHAT_IS_HERE;
    if( Editor_Links_Start(eui, &req, 0, result) )
    {
        enum AgentVerbResult const verdict = links_reply(ctx, &req, result, result->ok);
        ToriMem_Free(ToriMem_Editor(), result);
        return verdict;
    }
    links_op_arm(ctx, &req, result->serial, req.name[0] ? 0 : -1);
    ToriMem_Free(ToriMem_Editor(), result);
    (void)out;
    (void)k_keys;
    return AGENT_VERB_PENDING;
}

static enum AgentVerbResult
verb_open_trigger(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_OPEN_TRIGGER);
}

static enum AgentVerbResult
verb_add_trigger(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_ADD_TRIGGER);
}

static enum AgentVerbResult
verb_open_config(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_OPEN_CONFIG);
}

static enum AgentVerbResult
verb_open_spawn(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_OPEN_SPAWN);
}

static enum AgentVerbResult
verb_what_is_here(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_WHAT_IS_HERE);
}

static enum AgentVerbResult
verb_open_quest(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_OPEN_QUEST);
}

static enum AgentVerbResult
verb_make_copy(struct AgentCtx* ctx)
{
    return links_verb(ctx, EDITOR_LINKS_MAKE_COPY);
}

/** `external_editor`: what Open in editor runs and where it comes from;
 *  with `preset` / `command`, choose it (saved in editor_prefs.ini); with
 *  `test`, open the content README at line 1 (or with dry_run say how). */
static enum AgentVerbResult
verb_external_editor(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    const char* preset = NULL;
    const char* command = NULL;
    int test = 0;
    int dry_run = 0;
    char tmpl[512];
    char ran[2048] = "";
    char source;
    struct AgentJsonWriter* out;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgString(ctx, "preset", &preset) < 0 || Agent_ArgString(ctx, "command", &command) < 0
        || Agent_ArgBool(ctx, "test", &test) < 0 || Agent_ArgBool(ctx, "dry_run", &dry_run) < 0 )
        return AGENT_VERB_DONE;
    if( (preset || command) && !Editor_Links_SetEditor(eui, preset ? preset : "custom", command) )
    {
        Agent_ReplyError(ctx, "preset \"%s\" is none of vscode, zed, jetbrains, sublime, neovim, notepadpp, custom "
                              "(or the command is too long)",
            preset ? preset : "");
        return AGENT_VERB_DONE;
    }
    /* The one way an agent session arms Open in editor (editor_host.h). */
    if( preset || command )
        Editor_HostLocalArmLaunches();
    if( test )
        (void)Editor_Links_TestEditor(eui, dry_run, ran, sizeof(ran));
    source = Editor_HostLocalOpenTemplateSource(tmpl, sizeof(tmpl));
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "source", source == 'e' ? "environment" : source == 'p' ? "preference" : "default");
    AgentJsonW_KStr(out, "template", tmpl);
    AgentJsonW_KStr(out, "preset", eui->prefs.editor_preset);
    AgentJsonW_KStr(out, "who", Editor_HostLocalEditorWho(0));
    AgentJsonW_KBool(out, "held", Editor_HostLocalLaunchHeld('e'));
    if( test )
        AgentJsonW_KStr(out, "command", ran);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

const struct AgentVerb g_agent_verbs_links[] = {
    { "links", "entity tile category", AGENT_VERB_EDITOR, verb_links,
        "An entity's handlers (ranked as the engine resolves them), config entries and spawn rows in the open world, "
        "or a tile's rows; nothing is opened." },
    { "open_trigger", "entity tile category row dry_run", AGENT_VERB_EDITOR, verb_open_trigger,
        "Open the entity's (or the selection's) handler in the external editor; dry_run answers the command line." },
    { "add_trigger", "entity tile category trigger feature quest dry_run", AGENT_VERB_EDITOR, verb_add_trigger,
        "Add a trigger header where the world's rules put it; dry_run answers the target path and the rule." },
    { "open_config", "entity tile category row dry_run", AGENT_VERB_EDITOR, verb_open_config,
        "Open the entity's config entry ([name] line), the world's own record first." },
    { "open_spawn", "entity tile category row dry_run", AGENT_VERB_EDITOR, verb_open_spawn,
        "Open the .spawn row that places the npc or obj." },
    { "what_is_here", "tile entity category dry_run", AGENT_VERB_EDITOR, verb_what_is_here,
        "A tile's zone and mapzone triggers, coordinate literals and spawn rows (the Triggers panel's Links list)." },
    { "open_quest", "dry_run", AGENT_VERB_EDITOR, verb_open_quest, "Open the active quest's script." },
    { "make_copy", "entity tile category file restate dry_run", AGENT_VERB_EDITOR, verb_make_copy,
        "Make this world's copy of an official .rs2 it compiles (under replaces/, with its arrow line)." },
    { "external_editor", "preset command test dry_run", AGENT_VERB_EDITOR, verb_external_editor,
        "The external editor's template and where it comes from; set a preset or command; test opens the README." },
    { NULL, NULL, 0, NULL, NULL },
};

#else /* __EMSCRIPTEN__ */

const struct AgentVerb g_agent_verbs_links[] = {
    { NULL, NULL, 0, NULL, NULL },
};

#endif
