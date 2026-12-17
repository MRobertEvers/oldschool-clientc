/*
 * Import chunk (Edit > Import chunk...; design "Importing a chunk from another
 * revconfig", torirsmaped/torirs_maped_import.h): a rectangle of another
 * world's map, the features ticked, into the open world.
 *
 * The editor server does the work. Plan sends REQ_IMPORT OP_PLAN and shows
 * its answer: per feature what would be added, replaced, removed and dropped,
 * and every problem, a record's with its choice (a click on the row moves to
 * the next choice the problem allows and plans again). Import sends OP_APPLY
 * with the plan's hash: the server applies it as ONE undo step through the
 * same edit path as every tool, or refuses when the plan it computes now is
 * not the one shown. Every question goes on a ticket the panel polls each
 * frame (Editor_HostMapEdRequestPoll), never a wait: the window keeps
 * drawing while a big chunk is read.
 *
 * The apply's FACT_CMDs reach this mirror like any edit's: the squares this
 * window shows change and rebuild on their own (editor.c mirror_on_cmd); one
 * it does not show is the server's document until it is opened. While an
 * apply is in flight, the facts it brings are this window's own intent, so
 * the History panel shows the import as one row, as the server's undo is one
 * step.
 *
 * The agent API's import_plan, import_apply and import_open
 * (agent/agent_verbs_import.c) drive the same Start / Take, so what an agent
 * plans shows here too.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor.h"
#include "editor/editor_host.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_import.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Problem rows the panel shows; the rest are counted in a line below. */
#define IMPORT_PROBLEM_ROWS 10
/** Lines a problem's text, and the plan's sentence, wrap onto. */
#define IMPORT_PROBLEM_LINES 3
#define IMPORT_SUMMARY_LINES 5
/** Bytes of one wrapped line: under the chrome's 63, words kept whole. */
#define IMPORT_LINE_BYTES 56
#define IMPORT_WORLDS_MAX 24
/** A whole square may take a while to read and apply. */
#define IMPORT_TIMEOUT_MS 180000

static const char* const k_merge_rows[2] = { "replace what is there", "add, keep what is there" };

static const char* const k_feature_labels[TORIRSMAPED_IMPORT_FEATURE_COUNT] = {
    "Terrain heights", "Floors (underlay, overlay)", "Tile settings", "Locs", "Npc spawns", "Obj spawns",
};

struct ImportPanel
{
    int panel;
    int label_into;
    int drop_source;
    int input_rect;
    int button_from_selection;
    int check_snap;
    int check_levels[4];
    int input_offset;
    int check_features[TORIRSMAPED_IMPORT_FEATURE_COUNT];
    /** The merge rule of locs, npcs, objs, right under each one's checkbox
     *  (index = feature bit index - 3): 0 replace, 1 add. */
    int drop_merge[3];
    int button_plan;
    int label_summary[IMPORT_SUMMARY_LINES];
    int label_counts[TORIRSMAPED_IMPORT_FEATURE_COUNT];
    /** Each problem: its text on up to three lines, and for a record, a
     *  button with its choice (the click moves to the next one). */
    int label_problems[IMPORT_PROBLEM_ROWS][IMPORT_PROBLEM_LINES];
    int button_problems[IMPORT_PROBLEM_ROWS];
    int label_more;
    int button_import;
    int button_cancel;
    int label_status;

    /** The source dropdown's options. */
    char worlds[IMPORT_WORLDS_MAX][TORIRSMAPED_IMPORT_WORLD_MAX];
    const char* world_rows[IMPORT_WORLDS_MAX];
    int world_count;
    int worlds_listed;
    /** OP_WORLDS in flight (0 none); the source to select when it lands (a
     *  Fill before the list), and the tree's revision (selected first). */
    uint32_t worlds_ticket;
    char want_source[TORIRSMAPED_IMPORT_WORLD_MAX];
    char tree_rev[TORIRSMAPED_IMPORT_WORLD_MAX];

    /** The record choices the user made (sent with every request). */
    struct ToriRSMapEdImportRecordChoice choices[TORIRSMAPED_IMPORT_CHOICES_MAX];
    int choice_count;

    /** The question in flight: its ticket (0 none), serial, request. */
    uint32_t ticket;
    uint32_t serial;
    struct ToriRSMapEdImportRequest asked;
    /** An APPLY in flight holds the History's intent (one row). */
    int holds_intent;
    /** The last answer (any origin), what the rows show; `shown` 0 none. */
    struct Editor_ImportResult* done;
    int done_state;
    uint32_t done_serial;
    int shown;
    /** The last PLAN's answer (its hash is what Import confirms). */
    uint32_t plan_hash;
    int plan_ok;
};

static struct ImportPanel*
import_self(struct EditorUi* ui)
{
    return Editor_UiPanelSelf(ui, "import");
}

int
Editor_Import_Available(
    struct EditorUi* ui,
    char* why,
    size_t why_size)
{
    assert(ui);
    if( why && why_size > 0 )
        why[0] = '\0';
    if( !ui->editor || !Editor_HostIsMapEd(&ui->editor->host) )
    {
        if( why )
            snprintf(why, why_size, "this window has no editor server");
        return 0;
    }
    if( !(Editor_HostMapEdCapabilities(&ui->editor->host) & TORIRSMAPED_CAP_IMPORT) )
    {
        if( why )
            snprintf(why, why_size,
                "the editor server is older than this window and cannot import (restart it from this build)");
        return 0;
    }
    return 1;
}

/* ---- the source worlds --------------------------------------------------------- */

/** The worlds the source dropdown offers: the SERVER's list (OP_WORLDS on a
 *  ticket of its own: a window may have no content tree, the web's has
 *  none), the tree's revision selected first. Frozen revisions are sources
 *  too. Asked once, when the panel is first shown. */
static void
import_list_worlds(
    struct EditorUi* ui,
    struct ImportPanel* self)
{
    struct EditorHost_World world;
    struct ToriRSMapEdImportRequest request;
    struct ToriRSMapEdBuf payload;

    if( self->worlds_listed || self->worlds_ticket != 0 || !ui->editor || !Editor_HostIsMapEd(&ui->editor->host)
        || !(Editor_HostMapEdCapabilities(&ui->editor->host) & TORIRSMAPED_CAP_IMPORT) )
        return;
    memset(&world, 0, sizeof(world));
    if( Editor_HostMapEdWorld(&ui->editor->host, &world) )
    {
        char line[TORIRS_CHROME_LABEL_MAX];
        snprintf(line, sizeof(line), "Into: %s%s", world.label[0] ? world.label : "the tree",
            world.kind == 2 ? " (frozen: import refused)" : "");
        ToriRSChrome_SetText(ui->chrome, self->label_into, line);
        snprintf(self->tree_rev, sizeof(self->tree_rev), "%s", world.tree_rev);
    }
    memset(&request, 0, sizeof(request));
    request.op = TORIRSMAPED_IMPORT_OP_WORLDS;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEdImport_RequestEncode(&payload, &request);
    self->worlds_ticket = Editor_HostMapEdRequestBegin(&ui->editor->host, TORIRSMAPED_REQ_IMPORT,
        ToriRSMapEd_BufPeek(&payload), (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
    ToriRSMapEd_BufFree(&payload);
}

/** The worlds' answer, when it is in: the dropdown filled. */
static void
import_worlds_poll(
    struct EditorUi* ui,
    struct ImportPanel* self)
{
    const uint8_t* body = NULL;
    uint32_t length = 0;
    enum EditorHost_RequestState state;
    struct ToriRSMapEdImportAnswer* answer;
    int selected = 0;

    if( self->worlds_ticket == 0 )
        return;
    state = Editor_HostMapEdRequestPoll(&ui->editor->host, self->worlds_ticket, &body, &length);
    if( state == EDITOR_HOST_REQUEST_PENDING )
        return;
    answer = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*answer));
    assert(answer);
    if( ToriRSMapEdImport_AnswerDecode(state == EDITOR_HOST_REQUEST_DONE ? body : NULL, length, answer) )
    {
        self->world_count = 0;
        for( int i = 0; i < answer->world_count && self->world_count < IMPORT_WORLDS_MAX; i++ )
        {
            snprintf(self->worlds[self->world_count], sizeof(self->worlds[0]), "%s", answer->worlds[i]);
            self->world_rows[self->world_count] = self->worlds[self->world_count];
            if( strcmp(answer->worlds[i], self->want_source[0] ? self->want_source : self->tree_rev) == 0 )
                selected = self->world_count;
            self->world_count++;
        }
        if( self->world_count > 0 )
            ToriRSChrome_DropdownSetOptions(ui->chrome, self->drop_source, self->world_rows, self->world_count, selected);
        self->worlds_listed = 1;
    }
    else
        Editor_UiLog(ui, "Import: the server did not list its worlds (%s)", answer->sentence);
    Editor_HostMapEdRequestRelease(&ui->editor->host, self->worlds_ticket);
    self->worlds_ticket = 0;
    ToriMem_Free(ToriMem_Editor(), answer);
}

/* ---- the request from the fields ------------------------------------------------- */

/** "m50_50", or "x0,z0,x1,z1" (absolute tiles, the end exclusive). */
static int
import_parse_rect(
    const char* text,
    int* x0,
    int* z0,
    int* x1,
    int* z1)
{
    int mx;
    int mz;
    char tail;

    while( *text == ' ' )
        text++;
    if( sscanf(text, "m%d_%d%c", &mx, &mz, &tail) == 2 && mx >= 0 && mz >= 0 )
    {
        *x0 = mx * 64;
        *z0 = mz * 64;
        *x1 = *x0 + 64;
        *z1 = *z0 + 64;
        return 1;
    }
    if( sscanf(text, "%d , %d , %d , %d", x0, z0, x1, z1) == 4 && *x1 > *x0 && *z1 > *z0 )
        return 1;
    return 0;
}

/** The request the fields spell; 0 with the status line saying why. */
static int
import_request_from_fields(
    struct EditorUi* ui,
    struct ImportPanel* self,
    uint32_t op,
    struct ToriRSMapEdImportRequest* out)
{
    int sel;

    memset(out, 0, sizeof(*out));
    out->op = op;
    sel = ToriRSChrome_DropdownSelected(ui->chrome, self->drop_source);
    if( sel < 0 || sel >= self->world_count )
    {
        Editor_UiStatus(ui, "Import: pick a source world");
        return 0;
    }
    snprintf(out->source, sizeof(out->source), "%s", self->worlds[sel]);
    if( !import_parse_rect(ToriRSChrome_Text(ui->chrome, self->input_rect), &out->x0, &out->z0, &out->x1, &out->z1) )
    {
        Editor_UiStatus(ui, "Import: the rectangle is m<x>_<z> (a square) or x0,z0,x1,z1 in tiles, end excluded; "
                            "From selection takes the Rectangle tool's");
        return 0;
    }
    if( ToriRSChrome_Checked(ui->chrome, self->check_snap) )
    {
        /* Whole zones: the start down, the end up, to a multiple of 8. */
        out->x0 &= ~7;
        out->z0 &= ~7;
        out->x1 = (out->x1 + 7) & ~7;
        out->z1 = (out->z1 + 7) & ~7;
    }
    for( int l = 0; l < 4; l++ )
        if( ToriRSChrome_Checked(ui->chrome, self->check_levels[l]) )
            out->levels |= 1u << l;
    if( sscanf(ToriRSChrome_Text(ui->chrome, self->input_offset), "%d , %d", &out->dx, &out->dz) != 2 )
    {
        out->dx = 0;
        out->dz = 0;
    }
    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
        if( ToriRSChrome_Checked(ui->chrome, self->check_features[f]) )
            out->features |= 1u << f;
    for( int i = 0; i < 3; i++ )
        if( ToriRSChrome_DropdownSelected(ui->chrome, self->drop_merge[i]) == 1 )
            out->add |= 1u << (i + 3);
    /* Each problem's own default: copy what is missing, keep what differs. */
    out->record_default = TORIRSMAPED_IMPORT_COPY;
    out->choice_count = self->choice_count;
    memcpy(out->choices, self->choices, sizeof(out->choices[0]) * (size_t)self->choice_count);
    out->floor_choice = TORIRSMAPED_IMPORT_SKIP;
    if( op == TORIRSMAPED_IMPORT_OP_APPLY )
        out->plan_hash = self->plan_hash;
    return 1;
}

/* ---- showing an answer ------------------------------------------------------------- */

/**
 * `text` word-wrapped onto `max` lines of at most line_bytes bytes
 * each (the chrome cuts a label at 63, and says so): returns the lines used.
 * Text past the last line ends it with "..."; the whole of it is in the
 * console (import_show logs every answer).
 */
static int
import_wrap(
    const char* text,
    char (*out)[TORIRS_CHROME_LABEL_MAX],
    int max,
    int line_bytes)
{
    int n = 0;
    const char* at = text;

    while( *at == ' ' )
        at++;
    while( *at && n < max )
    {
        size_t const left = strlen(at);
        size_t take = left;
        if( take > (size_t)line_bytes )
        {
            take = (size_t)line_bytes;
            while( take > 0 && at[take] != ' ' )
                take--;
            if( take == 0 )
                take = (size_t)line_bytes;
        }
        if( n == max - 1 && take < left )
        {
            /* The last line: as much as fits, then the ellipsis. */
            size_t cut = (size_t)line_bytes - 3;
            while( cut > 0 && at[cut] != ' ' )
                cut--;
            if( cut == 0 )
                cut = (size_t)line_bytes - 3;
            snprintf(out[n++], TORIRS_CHROME_LABEL_MAX, "%.*s...", (int)cut, at);
            return n;
        }
        snprintf(out[n++], TORIRS_CHROME_LABEL_MAX, "%.*s", (int)take, at);
        at += take;
        while( *at == ' ' )
            at++;
    }
    return n;
}

static void
import_show(
    struct EditorUi* ui,
    struct ImportPanel* self,
    const struct ToriRSMapEdImportAnswer* a)
{
    char line[TORIRS_CHROME_LABEL_MAX];
    char lines[IMPORT_SUMMARY_LINES][TORIRS_CHROME_LABEL_MAX];
    int shown = 0;
    int n;
    int line_bytes;

    /* The whole answer to the console, the panel's lines wrapped from it
     * (its first line, the sentence, is the status line's: logged there). */
    {
        char* text = ToriMem_Alloc(ToriMem_Editor(), 16384);
        int first = 1;
        assert(text);
        ToriRSMapEdImport_AnswerText(a, text, 16384);
        for( char* at = text; *at; first = 0 )
        {
            char* end = strchr(at, '\n');
            if( end )
                *end = '\0';
            if( *at && !first )
                Editor_UiLog(ui, "%s", at);
            at = end ? end + 1 : at + strlen(at);
        }
        ToriMem_Free(ToriMem_Editor(), text);
    }
    /* A line as long as the panel is wide (each label wraps again past it,
     * mid-sentence), within the chrome's 63 bytes. */
    {
        struct ToriRSChromeRect const body = ToriRSChrome_PanelBodyRect(ui->chrome, self->panel);
        int const glyph = ToriRSChrome_Px(ui->chrome, 7);
        line_bytes = body.w > 0 && glyph > 0 ? body.w / glyph - 3 : IMPORT_LINE_BYTES;
        if( line_bytes < 24 )
            line_bytes = 24;
        if( line_bytes > IMPORT_LINE_BYTES )
            line_bytes = IMPORT_LINE_BYTES;
    }
    n = import_wrap(a->sentence, lines, IMPORT_SUMMARY_LINES, line_bytes);
    for( int i = 0; i < IMPORT_SUMMARY_LINES; i++ )
    {
        ToriRSChrome_SetText(ui->chrome, self->label_summary[i], i < n ? lines[i] : "");
        ToriRSChrome_SetHidden(ui->chrome, self->label_summary[i], i >= n);
    }
    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
    {
        const struct ToriRSMapEdImportCount* c = NULL;
        for( int i = 0; i < a->count_count; i++ )
            if( a->counts[i].feature == (1u << f) )
                c = &a->counts[i];
        if( c && (c->feature & TORIRSMAPED_IMPORT_F_MERGEABLE) )
            snprintf(line, sizeof(line), "%s: %u in, %u out, %u dropped", ToriRSMapEdImport_FeatureName(c->feature),
                c->added, c->removed, c->dropped);
        else if( c )
            snprintf(line, sizeof(line), "%s: %u tiles change%s", ToriRSMapEdImport_FeatureName(c->feature),
                c->replaced, c->dropped ? ", some keep the target's" : "");
        else
            line[0] = '\0';
        ToriRSChrome_SetText(ui->chrome, self->label_counts[f], line);
        ToriRSChrome_SetHidden(ui->chrome, self->label_counts[f], c == NULL);
    }
    for( int i = 0; i < a->problem_count && shown < IMPORT_PROBLEM_ROWS; i++ )
    {
        const struct ToriRSMapEdImportProblem* p = &a->problems[i];
        char text[TORIRSMAPED_IMPORT_TEXT_MAX + 160];
        char wrapped[IMPORT_PROBLEM_LINES][TORIRS_CHROME_LABEL_MAX];
        int const choosable = (p->allowed & (p->allowed - 1)) != 0 && p->type[0] && p->name[0];
        int used;

        snprintf(text, sizeof(text), "%s%s%s%s%s: %s", ToriRSMapEdImport_ProblemName(p->kind), p->type[0] ? " " : "",
            p->type, p->name[0] ? " " : "", p->name, p->text);
        used = import_wrap(text, wrapped, IMPORT_PROBLEM_LINES, line_bytes);
        for( int l = 0; l < IMPORT_PROBLEM_LINES; l++ )
        {
            ToriRSChrome_SetText(ui->chrome, self->label_problems[shown][l], l < used ? wrapped[l] : "");
            ToriRSChrome_SetHidden(ui->chrome, self->label_problems[shown][l], l >= used);
        }
        if( choosable )
        {
            uint32_t next = p->choice;
            do
                next = (next + 1) % 3;
            while( !(p->allowed & (1u << next)) );
            snprintf(line, sizeof(line), "Choice: %s (click: %s)", ToriRSMapEdImport_ChoiceName(p->choice),
                ToriRSMapEdImport_ChoiceName(next));
            ToriRSChrome_SetText(ui->chrome, self->button_problems[shown], line);
            ToriRSChrome_SetTooltip(ui->chrome, self->button_problems[shown], "The next choice; the panel plans again");
        }
        ToriRSChrome_SetHidden(ui->chrome, self->button_problems[shown], !choosable);
        shown++;
    }
    for( int i = shown; i < IMPORT_PROBLEM_ROWS; i++ )
    {
        for( int l = 0; l < IMPORT_PROBLEM_LINES; l++ )
            ToriRSChrome_SetHidden(ui->chrome, self->label_problems[i][l], 1);
        ToriRSChrome_SetHidden(ui->chrome, self->button_problems[i], 1);
    }
    if( a->problem_count > shown )
        snprintf(line, sizeof(line), "%d more problem%s: in the console", a->problem_count - shown,
            a->problem_count - shown == 1 ? "" : "s");
    else
        line[0] = '\0';
    ToriRSChrome_SetText(ui->chrome, self->label_more, line);
    ToriRSChrome_SetHidden(ui->chrome, self->label_more, a->problem_count <= shown);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_import, !(self->plan_ok && self->plan_hash != 0));
}

/* ---- Start / Take -------------------------------------------------------------------- */

/** Keep `result` as the finished (1) or dropped (-1) answer of `serial`. */
static void
import_keep(
    struct EditorUi* ui,
    struct ImportPanel* self,
    uint32_t serial,
    int state,
    const struct Editor_ImportResult* result)
{
    *self->done = *result;
    self->done->pending = 0;
    self->done->serial = serial;
    self->done_serial = serial;
    self->done_state = state;
    if( result->answer.op == TORIRSMAPED_IMPORT_OP_PLAN )
    {
        self->plan_ok = result->ok;
        self->plan_hash = result->ok ? result->answer.plan_hash : 0;
    }
    else if( result->ok )
    {
        /* Applied: the plan is spent; Plan again before another Import. */
        self->plan_ok = 0;
        self->plan_hash = 0;
    }
    import_show(ui, self, &result->answer);
    self->shown = 1;
}

/** Give back the History intent an APPLY held, after taking the facts it
 *  brought into this window's own row. */
static void
import_release_intent(
    struct EditorUi* ui,
    struct ImportPanel* self)
{
    if( !self->holds_intent )
        return;
    Editor_PumpFacts(ui->editor);
    ui->editor->history_intent--;
    Editor_HistoryBreak(&ui->editor->history, NULL);
    self->holds_intent = 0;
}

static void
import_drop_pending(
    struct EditorUi* ui,
    struct ImportPanel* self,
    const char* why)
{
    struct Editor_ImportResult* dropped;

    if( self->ticket == 0 )
        return;
    Editor_HostMapEdRequestRelease(&ui->editor->host, self->ticket);
    self->ticket = 0;
    import_release_intent(ui, self);
    dropped = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*dropped));
    assert(dropped);
    dropped->answer.status = EDITOR_HOST_IO_ERROR;
    dropped->answer.op = self->asked.op;
    snprintf(dropped->answer.sentence, sizeof(dropped->answer.sentence), "Import: %s", why);
    import_keep(ui, self, self->serial, -1, dropped);
    ToriMem_Free(ToriMem_Editor(), dropped);
}

int
Editor_Import_Start(
    struct EditorUi* ui,
    const struct ToriRSMapEdImportRequest* request,
    struct Editor_ImportResult* out)
{
    struct ImportPanel* self;
    struct ToriRSMapEdBuf payload;
    struct ToriRSMapEdImportRequest asked;
    char why[200];

    assert(ui);
    assert(request);
    assert(out);
    memset(out, 0, sizeof(*out));
    self = import_self(ui);
    if( !self )
    {
        out->answer.status = EDITOR_HOST_UNSUPPORTED;
        snprintf(out->answer.sentence, sizeof(out->answer.sentence), "Import refused: this window has no editor server");
        return 1;
    }
    import_drop_pending(ui, self, "a newer import request took this one's place");
    self->serial++;
    out->serial = self->serial;
    out->answer.op = request->op;
    if( !Editor_Import_Available(ui, why, sizeof(why)) )
    {
        out->answer.status = EDITOR_HOST_UNSUPPORTED;
        snprintf(out->answer.sentence, sizeof(out->answer.sentence), "Import refused: %s", why);
        import_keep(ui, self, self->serial, 1, out);
        return 1;
    }
    asked = *request;
    if( asked.op == TORIRSMAPED_IMPORT_OP_APPLY && asked.plan_hash == 0 )
        asked.plan_hash = self->plan_hash;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEdImport_RequestEncode(&payload, &asked);
    self->ticket = Editor_HostMapEdRequestBegin(&ui->editor->host, TORIRSMAPED_REQ_IMPORT,
        ToriRSMapEd_BufPeek(&payload), (uint32_t)ToriRSMapEd_BufAvailable(&payload), IMPORT_TIMEOUT_MS);
    ToriRSMapEd_BufFree(&payload);
    self->asked = asked;
    self->done_state = 0;
    if( self->ticket == 0 )
    {
        out->answer.status = EDITOR_HOST_IO_ERROR;
        snprintf(out->answer.sentence, sizeof(out->answer.sentence), "Import: the link to the editor server is down");
        import_keep(ui, self, self->serial, 1, out);
        return 1;
    }
    if( asked.op == TORIRSMAPED_IMPORT_OP_APPLY )
    {
        /* The facts the apply brings are this window's own edit: one row. */
        char label[EDITOR_HISTORY_LABEL_MAX];
        snprintf(label, sizeof(label), "Import chunk from %.40s", asked.source);
        ui->editor->history_intent++;
        Editor_HistoryBreak(&ui->editor->history, label);
        self->holds_intent = 1;
    }
    ToriRSChrome_SetText(ui->chrome, self->label_status,
        asked.op == TORIRSMAPED_IMPORT_OP_APPLY ? "Importing..." : "Planning...");
    out->pending = 1;
    snprintf(out->answer.sentence, sizeof(out->answer.sentence), "Import: asking the editor server...");
    return 0;
}

/** Once a frame: the answer to the question in flight. */
static void
import_poll(
    struct EditorUi* ui,
    struct ImportPanel* self)
{
    const uint8_t* body = NULL;
    uint32_t length = 0;
    enum EditorHost_RequestState state;
    struct Editor_ImportResult* result;

    if( self->ticket == 0 )
        return;
    state = Editor_HostMapEdRequestPoll(&ui->editor->host, self->ticket, &body, &length);
    if( state == EDITOR_HOST_REQUEST_PENDING )
        return;
    result = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*result));
    assert(result);
    if( !ToriRSMapEdImport_AnswerDecode(state == EDITOR_HOST_REQUEST_DONE ? body : NULL, length, &result->answer) )
    {
        if( state == EDITOR_HOST_REQUEST_DONE )
        {
            result->answer.status = EDITOR_HOST_IO_ERROR;
            snprintf(result->answer.sentence, sizeof(result->answer.sentence),
                "Import: the editor server's answer did not decode");
        }
        else if( state == EDITOR_HOST_REQUEST_TIMED_OUT )
            snprintf(result->answer.sentence, sizeof(result->answer.sentence),
                "Import: no answer from the editor server in %d s", IMPORT_TIMEOUT_MS / 1000);
        result->answer.op = self->asked.op;
    }
    Editor_HostMapEdRequestRelease(&ui->editor->host, self->ticket);
    self->ticket = 0;
    import_release_intent(ui, self);
    result->ok = result->answer.status == EDITOR_HOST_OK;
    import_keep(ui, self, self->serial, 1, result);
    ToriRSChrome_SetText(ui->chrome, self->label_status, "");
    /* What it did, in the status line (an apply's sentence says Undo
     * reverts it as one step). */
    Editor_UiStatus(ui, "%s", result->answer.sentence);
    ToriMem_Free(ToriMem_Editor(), result);
}

int
Editor_Import_Take(
    struct EditorUi* ui,
    uint32_t serial,
    struct Editor_ImportResult* out)
{
    struct ImportPanel* self;

    assert(ui);
    assert(out);
    self = import_self(ui);
    assert(self);
    import_poll(ui, self);
    if( self->done_serial != serial || self->done_state == 0 )
    {
        if( serial == self->serial && self->ticket != 0 )
            return 0;
        if( self->done_serial != serial )
        {
            memset(out, 0, sizeof(*out));
            snprintf(out->answer.sentence, sizeof(out->answer.sentence),
                "Import: a newer import request took this one's place");
            return -1;
        }
        return 0;
    }
    *out = *self->done;
    return self->done_state;
}

uint32_t
Editor_Import_LastPlanHash(struct EditorUi* ui)
{
    struct ImportPanel* self;
    assert(ui);
    self = import_self(ui);
    return self ? self->plan_hash : 0;
}

/* ---- the panel ---------------------------------------------------------------------- */

int
Editor_Import_Show(struct EditorUi* ui)
{
    struct ImportPanel* self;
    char why[200];

    assert(ui);
    self = import_self(ui);
    if( !self || !Editor_Import_Available(ui, why, sizeof(why)) )
    {
        Editor_UiStatus(ui, "Import chunk refused: %s", self ? why : "this window has no editor server");
        return 0;
    }
    if( !self->worlds_listed )
        import_list_worlds(ui, self);
    if( !ui->chrome->panels[self->panel].visible )
        (void)Editor_UiTogglePanel(ui, "import");
    ToriRSChrome_PanelRaise(ui->chrome, self->panel);
    return 1;
}

int
Editor_Import_Fill(
    struct EditorUi* ui,
    const struct ToriRSMapEdImportRequest* request)
{
    struct ImportPanel* self;
    char text[96];

    assert(ui);
    assert(request);
    self = import_self(ui);
    if( !self )
        return 0;
    if( !self->worlds_listed )
        import_list_worlds(ui, self);
    /* The list may still be on its way: it selects this when it lands. */
    snprintf(self->want_source, sizeof(self->want_source), "%s", request->source);
    for( int i = 0; i < self->world_count; i++ )
        if( strcmp(self->worlds[i], request->source) == 0 )
            ToriRSChrome_DropdownSetSelected(ui->chrome, self->drop_source, i);
    snprintf(text, sizeof(text), "%d,%d,%d,%d", request->x0, request->z0, request->x1, request->z1);
    ToriRSChrome_SetText(ui->chrome, self->input_rect, text);
    snprintf(text, sizeof(text), "%d,%d", request->dx, request->dz);
    ToriRSChrome_SetText(ui->chrome, self->input_offset, text);
    for( int l = 0; l < 4; l++ )
        ToriRSChrome_SetChecked(ui->chrome, self->check_levels[l], (request->levels >> l) & 1u);
    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
        ToriRSChrome_SetChecked(ui->chrome, self->check_features[f], (request->features >> f) & 1u);
    for( int i = 0; i < 3; i++ )
        ToriRSChrome_DropdownSetSelected(ui->chrome, self->drop_merge[i], (int)((request->add >> (i + 3)) & 1u));
    self->choice_count = request->choice_count;
    memcpy(self->choices, request->choices, sizeof(self->choices[0]) * (size_t)request->choice_count);
    return Editor_Import_Show(ui);
}

int
Editor_Import_Overlay(
    struct EditorUi* ui,
    struct Editor_AreaOverlay* out,
    int max)
{
    struct ImportPanel* self;
    int x0;
    int z0;
    int x1;
    int z1;
    int dx = 0;
    int dz = 0;
    int levels = 0;
    int level = -1;
    int sel;
    int n = 0;

    assert(ui);
    assert(out || max == 0);
    self = import_self(ui);
    if( !self || max < 2 || !ui->chrome->panels[self->panel].visible )
        return 0;
    if( !import_parse_rect(ToriRSChrome_Text(ui->chrome, self->input_rect), &x0, &z0, &x1, &z1) )
        return 0;
    if( ToriRSChrome_Checked(ui->chrome, self->check_snap) )
    {
        x0 &= ~7;
        z0 &= ~7;
        x1 = (x1 + 7) & ~7;
        z1 = (z1 + 7) & ~7;
    }
    (void)sscanf(ToriRSChrome_Text(ui->chrome, self->input_offset), "%d , %d", &dx, &dz);
    for( int l = 0; l < 4; l++ )
        if( ToriRSChrome_Checked(ui->chrome, self->check_levels[l]) )
        {
            levels++;
            level = l;
        }
    /* One level ticked: drawn on it; several: on the edit level. */
    if( levels != 1 )
        level = -1;
    sel = ToriRSChrome_DropdownSelected(ui->chrome, self->drop_source);
    /* Where it lands, bright, named; where it comes from, dim, when that is
     * another place (the open world's map is drawn there, not the source's). */
    memset(&out[n], 0, sizeof(out[0]));
    out[n].x0 = x0 + dx;
    out[n].z0 = z0 + dz;
    out[n].x1 = x1 - 1 + dx;
    out[n].z1 = z1 - 1 + dz;
    out[n].level = level;
    out[n].rgb = 0xFFA020u;
    out[n].selected = 1;
    out[n].first = 1;
    snprintf(out[n].label, sizeof(out[n].label), "Import from %s",
        sel >= 0 && sel < self->world_count ? self->worlds[sel] : "?");
    n++;
    if( dx != 0 || dz != 0 )
    {
        memset(&out[n], 0, sizeof(out[0]));
        out[n].x0 = x0;
        out[n].z0 = z0;
        out[n].x1 = x1 - 1;
        out[n].z1 = z1 - 1;
        out[n].level = level;
        out[n].rgb = 0x6080C0u;
        out[n].first = 1;
        snprintf(out[n].label, sizeof(out[n].label), "Import source (its map is %s's)",
            sel >= 0 && sel < self->world_count ? self->worlds[sel] : "?");
        n++;
    }
    return n;
}

/** The Rectangle tool's latched rectangle (inclusive) into the field. */
static void
import_from_selection(
    struct EditorUi* ui,
    struct ImportPanel* self)
{
    const struct Editor_TileRect* r = &ui->tools.rect;
    char text[96];
    int x0;
    int z0;
    int x1;
    int z1;

    if( !r->valid )
    {
        Editor_UiStatus(ui, "Import: no rectangle latched; drag one with the Rectangle tool, or type it");
        return;
    }
    x0 = r->x0 < r->x1 ? r->x0 : r->x1;
    x1 = (r->x0 < r->x1 ? r->x1 : r->x0) + 1;
    z0 = r->z0 < r->z1 ? r->z0 : r->z1;
    z1 = (r->z0 < r->z1 ? r->z1 : r->z0) + 1;
    snprintf(text, sizeof(text), "%d,%d,%d,%d", x0, z0, x1, z1);
    ToriRSChrome_SetText(ui->chrome, self->input_rect, text);
}

/** A record problem's row was clicked: its next allowed choice, then plan
 *  again (the plan, and its hash, change with it). */
static void
import_cycle_choice(
    struct EditorUi* ui,
    struct ImportPanel* self,
    int row)
{
    const struct ToriRSMapEdImportAnswer* a = &self->done->answer;
    const struct ToriRSMapEdImportProblem* p = NULL;
    int seen = 0;
    uint32_t next;
    struct ToriRSMapEdImportRequest request;
    struct Editor_ImportResult* result;
    int slot = -1;

    for( int i = 0; i < a->problem_count && !p; i++ )
        if( seen++ == row )
            p = &a->problems[i];
    if( !p )
        return;
    if( (p->allowed & (p->allowed - 1)) == 0 || !p->type[0] || !p->name[0] )
    {
        Editor_UiStatus(ui, "Import: %s%s%s%s%s", ToriRSMapEdImport_ProblemName(p->kind), p->name[0] ? " " : "",
            p->name, p->text[0] ? ": " : "", p->text);
        return;
    }
    next = p->choice;
    do
        next = (next + 1) % 3;
    while( !(p->allowed & (1u << next)) );
    for( int i = 0; i < self->choice_count; i++ )
        if( strcmp(self->choices[i].type, p->type) == 0 && strcmp(self->choices[i].name, p->name) == 0 )
            slot = i;
    if( slot < 0 && self->choice_count < TORIRSMAPED_IMPORT_CHOICES_MAX )
        slot = self->choice_count++;
    if( slot < 0 )
    {
        Editor_UiStatus(ui, "Import: at most %d record choices", TORIRSMAPED_IMPORT_CHOICES_MAX);
        return;
    }
    snprintf(self->choices[slot].type, sizeof(self->choices[slot].type), "%s", p->type);
    snprintf(self->choices[slot].name, sizeof(self->choices[slot].name), "%s", p->name);
    self->choices[slot].choice = next;
    if( !import_request_from_fields(ui, self, TORIRSMAPED_IMPORT_OP_PLAN, &request) )
        return;
    result = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*result));
    assert(result);
    (void)Editor_Import_Start(ui, &request, result);
    ToriMem_Free(ToriMem_Editor(), result);
}

static void
import_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct ImportPanel* self = opaque;

    if( !ui->chrome->panels[self->panel].visible && self->ticket == 0 )
        return;
    if( !self->worlds_listed )
        import_list_worlds(ui, self);
    import_worlds_poll(ui, self);
    import_poll(ui, self);
}

static int
import_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct ImportPanel* self = opaque;
    struct ToriRSMapEdImportRequest request;
    struct Editor_ImportResult* result;

    if( widget == self->button_from_selection )
    {
        import_from_selection(ui, self);
        return 1;
    }
    if( widget == self->button_cancel )
    {
        import_drop_pending(ui, self, "cancelled");
        (void)Editor_UiTogglePanel(ui, "import");
        return 1;
    }
    if( widget == self->button_plan || widget == self->button_import )
    {
        uint32_t const op = widget == self->button_plan ? TORIRSMAPED_IMPORT_OP_PLAN : TORIRSMAPED_IMPORT_OP_APPLY;
        if( op == TORIRSMAPED_IMPORT_OP_APPLY && !(self->plan_ok && self->plan_hash) )
        {
            Editor_UiStatus(ui, "Import refused: Plan first, and look at what it would do");
            return 1;
        }
        if( !import_request_from_fields(ui, self, op, &request) )
            return 1;
        result = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*result));
        assert(result);
        if( Editor_Import_Start(ui, &request, result) )
            Editor_UiStatus(ui, "%s", result->answer.sentence);
        ToriMem_Free(ToriMem_Editor(), result);
        return 1;
    }
    for( int i = 0; i < IMPORT_PROBLEM_ROWS; i++ )
        if( widget == self->button_problems[i] )
        {
            import_cycle_choice(ui, self, i);
            return 1;
        }
    for( int i = 0; i < 4; i++ )
        if( widget == self->check_levels[i] )
            return 1;
    for( int i = 0; i < TORIRSMAPED_IMPORT_FEATURE_COUNT; i++ )
        if( widget == self->check_features[i] )
            return 1;
    for( int i = 0; i < 3; i++ )
        if( widget == self->drop_merge[i] )
            return 1;
    if( widget == self->check_snap || widget == self->drop_source || widget == self->input_rect
        || widget == self->input_offset )
        return 1;
    return 0;
}

/** Hidden until Edit > Import chunk... opens it. */
static void
import_set_visible(
    struct EditorUi* ui,
    void* opaque,
    int visible)
{
    struct ImportPanel* self = opaque;
    (void)visible;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
}

static void
import_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    struct ImportPanel* self = opaque;
    if( self->ticket && ui->editor )
        Editor_HostMapEdRequestRelease(&ui->editor->host, self->ticket);
    if( self->worlds_ticket && ui->editor )
        Editor_HostMapEdRequestRelease(&ui->editor->host, self->worlds_ticket);
    ToriMem_Free(ToriMem_Editor(), self->done);
    ToriMem_Free(ToriMem_Editor(), self);
}

void
Editor_Import_Register(struct EditorUi* ui)
{
    struct ImportPanel* self;
    struct EditorUiPanel desc;
    struct ToriRSChrome* chrome;
    static const char* const k_none[] = { "(asking the server)" };

    assert(ui);
    if( !ui->editor )
        return;
    chrome = ui->chrome;
    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->done = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self->done));
    assert(self->done);

    self->panel = ToriRSChrome_PanelAdd(chrome, TORIRS_CHROME_PANEL_WINDOW, edp_px(ui, 320), edp_px(ui, 40),
        edp_px(ui, 330), "Import chunk");
    assert(self->panel >= 0);
    self->label_into = ToriRSChrome_Label(chrome, self->panel, "Into: the open world");
    self->drop_source = ToriRSChrome_Dropdown(chrome, self->panel, "Source world", k_none, 1, 0);
    ToriRSChrome_SetTooltip(chrome, self->drop_source, "The world to copy from; read from its files");
    self->input_rect = ToriRSChrome_TextInput(chrome, self->panel, "Rectangle", "");
    ToriRSChrome_SetTooltip(chrome, self->input_rect, "m50_50, or x0,z0,x1,z1 in tiles, the end excluded");
    self->button_from_selection = ToriRSChrome_Button(chrome, self->panel, "From selection");
    ToriRSChrome_SetTooltip(chrome, self->button_from_selection, "The Rectangle tool's rectangle");
    ToriRSChrome_ButtonSetFill(chrome, self->button_from_selection, 1);
    self->check_snap = ToriRSChrome_Checkbox(chrome, self->panel, "Snap to whole zones (8x8)", 1);
    for( int l = 0; l < 4; l++ )
    {
        char label[16];
        snprintf(label, sizeof(label), "Level %d", l);
        self->check_levels[l] = ToriRSChrome_Checkbox(chrome, self->panel, label, 1);
    }
    self->input_offset = ToriRSChrome_TextInput(chrome, self->panel, "Offset dx,dz", "0,0");
    ToriRSChrome_SetTooltip(chrome, self->input_offset, "Tiles, whole zones: multiples of 8 (0,0 = same place)");
    ToriRSChrome_Separator(chrome, self->panel);
    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
    {
        self->check_features[f] = ToriRSChrome_Checkbox(chrome, self->panel, k_feature_labels[f], 1);
        /* A thing feature's merge rule sits right under it, not in a list
         * of its own: terrain always replaces the tiles. */
        if( (1u << f) & TORIRSMAPED_IMPORT_F_MERGEABLE )
        {
            int const i = f - 3;
            self->drop_merge[i] = ToriRSChrome_Dropdown(chrome, self->panel, "   merge", k_merge_rows, 2, 0);
            ToriRSChrome_SetTooltip(chrome, self->drop_merge[i], "Replace: clear the destination's first");
        }
    }
    self->button_plan = ToriRSChrome_Button(chrome, self->panel, "Plan (changes nothing)");
    ToriRSChrome_ButtonSetFill(chrome, self->button_plan, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_plan, "What the import would add, replace and remove");
    ToriRSChrome_Separator(chrome, self->panel);
    for( int i = 0; i < IMPORT_SUMMARY_LINES; i++ )
    {
        self->label_summary[i] = ToriRSChrome_Label(chrome, self->panel, i == 0 ? "No plan yet" : "");
        ToriRSChrome_SetHidden(chrome, self->label_summary[i], i > 0);
    }
    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
    {
        self->label_counts[f] = ToriRSChrome_Label(chrome, self->panel, "");
        ToriRSChrome_SetHidden(chrome, self->label_counts[f], 1);
    }
    for( int i = 0; i < IMPORT_PROBLEM_ROWS; i++ )
    {
        for( int l = 0; l < IMPORT_PROBLEM_LINES; l++ )
        {
            self->label_problems[i][l] = ToriRSChrome_Label(chrome, self->panel, "");
            ToriRSChrome_SetHidden(chrome, self->label_problems[i][l], 1);
        }
        self->button_problems[i] = ToriRSChrome_Button(chrome, self->panel, "");
        ToriRSChrome_SetHidden(chrome, self->button_problems[i], 1);
    }
    self->label_more = ToriRSChrome_Label(chrome, self->panel, "");
    ToriRSChrome_SetHidden(chrome, self->label_more, 1);
    self->button_import = ToriRSChrome_Button(chrome, self->panel, "Import");
    ToriRSChrome_ButtonSetFill(chrome, self->button_import, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_import, "Apply the plan shown: one undo step");
    ToriRSChrome_SetDisabled(chrome, self->button_import, 1);
    self->button_cancel = ToriRSChrome_Button(chrome, self->panel, "Cancel");
    ToriRSChrome_ButtonSetFill(chrome, self->button_cancel, 1);
    self->label_status = ToriRSChrome_Label(chrome, self->panel, "");
    ToriRSChrome_PanelSetResizable(chrome, self->panel, 1);
    ToriRSChrome_PanelSetScrollable(chrome, self->panel, 1);
    ToriRSChrome_PanelSetVisible(chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "import";
    desc.title = "Import chunk";
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = import_tick;
    desc.activate = import_activate;
    desc.set_visible = import_set_visible;
    desc.destroy = import_destroy;
    Editor_UiAddPanel(ui, &desc);
}
