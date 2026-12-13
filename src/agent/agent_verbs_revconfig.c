/*
 * The agent server's revconfig management verbs (docs/AGENT_API.md, "Revconfigs:
 * New, New from, Changes"): new_revconfig, new_revconfig_from,
 * revconfig_new_state and changes. Each drives the same modal or panel a
 * person uses (edpanel_revconfig.c, edpanel_changes.c): the name is typed into
 * the New modal's Name, the editor server checks it, and create=true presses
 * Create -- so a check through the agent covers what the user sees.
 *
 * Every wait is frame by frame (an op): the window never waits on its server.
 */

#include "agent/agent_verbs.h"

#if !defined(__EMSCRIPTEN__)

#include "agent/agent_json.h"
#include "editor/editor_ui.h"
#include "editor/panels/edpanels.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped_revconfig.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/** About ten seconds of frames for the server's verdict on a name. */
#define AGENT_RC_NAME_FRAMES 600
/** About thirty seconds of frames for git status. */
#define AGENT_RC_CHANGES_FRAMES 1800

static const char*
rc_job_state_name(uint32_t state)
{
    return state == TORIRSMAPED_RC_JOB_RUNNING  ? "running"
           : state == TORIRSMAPED_RC_JOB_DONE   ? "done"
           : state == TORIRSMAPED_RC_JOB_FAILED ? "failed"
                                                : "idle";
}

static void
rc_put_state(
    struct AgentJsonWriter* out,
    const struct Editor_RevconfigNewState* state)
{
    AgentJsonW_KBool(out, "shown", state->shown);
    AgentJsonW_KStr(out, "mode", state->from ? "new_from" : "new");
    AgentJsonW_KStr(out, "name", state->name);
    AgentJsonW_KStr(out, "base", state->base);
    AgentJsonW_KBool(out, "name_checked", state->name_checked);
    AgentJsonW_KBool(out, "name_ok", state->name_ok);
    AgentJsonW_KStr(out, "name_reason", state->name_reason);
    AgentJsonW_KBool(out, "can_create", state->can_create);
    AgentJsonW_KBool(out, "creating", state->creating);
    AgentJsonW_KStr(out, "job_state", rc_job_state_name(state->job_state));
    AgentJsonW_KStr(out, "job_kind",
        state->job_op == TORIRSMAPED_RC_JOB_PREVIEW_NEW || state->job_op == TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM
            ? "dry_run"
            : (state->job_op ? "create" : "none"));
    AgentJsonW_KStr(out, "job_summary", state->job_summary);
}

/* op->ints[0]: 1 press Create once the name is checked. */
static int
new_revconfig_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    struct Editor_RevconfigNewState state;
    struct AgentJsonWriter* out;

    if( !eui || !Editor_Revconfig_NewState(eui, &state) || !state.shown )
    {
        Agent_ReplyError(ctx, "the New revconfig modal closed while the verb waited");
        return 1;
    }
    if( !state.name_checked )
    {
        if( ctx->frame < op->until_frame )
            return 0;
        Agent_ReplyError(ctx, "the editor server did not check the name '%s' in time", state.name);
        return 1;
    }
    if( op->ints[0] )
    {
        if( !state.can_create )
        {
            /* A name that is checked and fine still waits for the base. */
            if( state.name_ok && ctx->frame < op->until_frame )
                return 0;
            Agent_ReplyError(ctx, "Create refused: %s", state.name_ok ? "no base revconfig or revision is picked"
                                                                       : state.name_reason);
            return 1;
        }
        (void)Editor_Revconfig_NewCreate(eui);
        (void)Editor_Revconfig_NewState(eui, &state);
    }
    out = Agent_ReplyBegin(ctx);
    rc_put_state(out, &state);
    if( op->ints[0] )
        AgentJsonW_KStr(out, "note", "the editor server is making it; revconfig_new_state follows it, and the "
                                     "window opens it when it is made (this session ends: start the agent again "
                                     "on the new window's port file)");
    Agent_ReplyEnd(ctx);
    return 1;
}

static enum AgentVerbResult
new_revconfig_verb(
    struct AgentCtx* ctx,
    int from)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    const char* name = NULL;
    const char* base = NULL;
    int create = 0;
    struct AgentOp* op;

    if( !eui )
        return AGENT_VERB_DONE;
    if( Agent_ArgString(ctx, "name", &name) < 0 || Agent_ArgString(ctx, from ? "from" : "revision", &base) < 0
        || Agent_ArgBool(ctx, "create", &create) < 0 )
        return AGENT_VERB_DONE;
    if( !Editor_Revconfig_New(eui, from, base) )
    {
        Agent_ReplyError(ctx, "%s", Editor_UiStatusText(eui));
        return AGENT_VERB_DONE;
    }
    if( !from && base && base[0] )
    {
        /* New's base is a revision: the modal offers the tree's own. */
        struct Editor_RevconfigNewState state;
        (void)Editor_Revconfig_NewState(eui, &state);
        if( state.base[0] && strcmp(state.base, base) != 0 )
        {
            Agent_ReplyError(ctx, "revision=%s is not one New can build over here (the modal offers %s)", base,
                state.base);
            return AGENT_VERB_DONE;
        }
    }
    (void)Editor_Revconfig_NewSetName(eui, name ? name : "");
    op = Agent_OpArm(ctx, new_revconfig_step, 0);
    op->ints[0] = create;
    op->until_frame = ctx->frame + AGENT_RC_NAME_FRAMES;
    return AGENT_VERB_PENDING;
}

static enum AgentVerbResult
verb_new_revconfig(struct AgentCtx* ctx)
{
    return new_revconfig_verb(ctx, 0);
}

static enum AgentVerbResult
verb_new_revconfig_from(struct AgentCtx* ctx)
{
    return new_revconfig_verb(ctx, 1);
}

static enum AgentVerbResult
verb_revconfig_new_state(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct Editor_RevconfigNewState state;
    struct AgentJsonWriter* out;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Editor_Revconfig_NewState(eui, &state) )
    {
        Agent_ReplyError(ctx, "this window has no revconfig dialogs");
        return AGENT_VERB_DONE;
    }
    out = Agent_ReplyBegin(ctx);
    rc_put_state(out, &state);
    Agent_ReplyEnd(ctx);
    return AGENT_VERB_DONE;
}

static int
changes_step(
    struct AgentCtx* ctx,
    struct AgentOp* op)
{
    struct EditorUi* eui = Agent_EditorUi(ctx);
    struct ToriRSMapEdRcChanges* changes;
    struct AgentJsonWriter* out;

    if( !eui )
    {
        Agent_ReplyError(ctx, "the editor closed while the changes were read");
        return 1;
    }
    changes = ToriMem_Alloc(ToriMem_Editor(), sizeof(*changes));
    assert(changes);
    (void)Editor_Changes_Snapshot(eui, changes);
    /* Frames until the reading the verb asked for is in (the first frame
     * still shows the last one). */
    if( (changes->state == TORIRSMAPED_RC_CHANGES_COMPUTING || changes->state == TORIRSMAPED_RC_CHANGES_NONE
            || ctx->frame < op->start_frame + 3)
        && ctx->frame < op->until_frame )
    {
        ToriMem_Free(ToriMem_Editor(), changes);
        return 0;
    }
    out = Agent_ReplyBegin(ctx);
    AgentJsonW_KStr(out, "world", changes->world);
    AgentJsonW_KStr(out, "state", changes->state == TORIRSMAPED_RC_CHANGES_READY         ? "ready"
                                  : changes->state == TORIRSMAPED_RC_CHANGES_COMPUTING   ? "computing"
                                  : changes->state == TORIRSMAPED_RC_CHANGES_UNAVAILABLE ? "unavailable"
                                                                                         : "none");
    AgentJsonW_KStr(out, "note", changes->note);
    AgentJsonW_KInt(out, "more", (int)changes->more);
    AgentJsonW_Key(out, "files");
    AgentJsonW_ArrBegin(out);
    for( uint32_t i = 0; i < changes->count; i++ )
    {
        const struct ToriRSMapEdRcChange* row = &changes->rows[i];
        AgentJsonW_ObjBegin(out);
        AgentJsonW_KStr(out, "path", row->path);
        AgentJsonW_KStr(out, "repo", row->repo == TORIRSMAPED_RC_REPO_MAIN ? "main" : "content");
        AgentJsonW_KStr(out, "group", ToriRSMapEdRc_GroupName(row->group));
        AgentJsonW_KStr(out, "git", row->code);
        AgentJsonW_KBool(out, "unsubmitted", (int)row->unsubmitted);
        AgentJsonW_ObjEnd(out);
    }
    AgentJsonW_ArrEnd(out);
    Agent_ReplyEnd(ctx);
    ToriMem_Free(ToriMem_Editor(), changes);
    return 1;
}

static enum AgentVerbResult
verb_changes(struct AgentCtx* ctx)
{
    struct EditorUi* eui = Agent_NeedEditor(ctx);
    struct AgentOp* op;

    if( !eui )
        return AGENT_VERB_DONE;
    if( !Editor_Changes_Show(eui) )
    {
        Agent_ReplyError(ctx, "%s", Editor_UiStatusText(eui));
        return AGENT_VERB_DONE;
    }
    op = Agent_OpArm(ctx, changes_step, 0);
    op->until_frame = ctx->frame + AGENT_RC_CHANGES_FRAMES;
    return AGENT_VERB_PENDING;
}

const struct AgentVerb g_agent_verbs_revconfig[] = {
    { "new_revconfig", "name revision create", AGENT_VERB_EDITOR, verb_new_revconfig,
        "File > New revconfig...: type `name` (the editor server checks it), revision default the tree's; "
        "create=true presses Create (the window opens it when made)." },
    { "new_revconfig_from", "name from create", AGENT_VERB_EDITOR, verb_new_revconfig_from,
        "File > New revconfig from...: as new_revconfig, a copy of `from` (default the open revconfig)." },
    { "revconfig_new_state", "", AGENT_VERB_EDITOR, verb_revconfig_new_state,
        "The New revconfig modal: name, its check, base, can_create, and the job (dry run or create) it follows." },
    { "changes", "", AGENT_VERB_EDITOR, verb_changes,
        "File > Changes...: read git status again; each file the open revconfig changed vs HEAD, its group, its "
        "git code, and whether it is not submitted." },
    { NULL, NULL, 0, NULL, NULL },
};

#else /* __EMSCRIPTEN__ */

const struct AgentVerb g_agent_verbs_revconfig[] = {
    { NULL, NULL, 0, NULL, NULL },
};

#endif
