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
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** Problem rows the panel shows; the rest are counted in a line below. */
#define IMPORT_PROBLEM_ROWS 10
#define IMPORT_WORLDS_MAX 24
/** A whole square may take a while to read and apply. */
#define IMPORT_TIMEOUT_MS 180000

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
    /** ADD for locs, npcs, objs (index = feature bit index - 3). */
    int check_add[3];
    int button_plan;
    int label_summary;
    int label_counts[TORIRSMAPED_IMPORT_FEATURE_COUNT];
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

static int
import_world_name_ok(const char* name)
{
    if( !name[0] || name[0] == '.' )
        return 0;
    for( const char* c = name; *c; c++ )
        if( !((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_') )
            return 0;
    return 1;
}

static void
import_world_add(
    struct ImportPanel* self,
    const char* name)
{
    if( !import_world_name_ok(name) || self->world_count >= IMPORT_WORLDS_MAX )
        return;
    for( int i = 0; i < self->world_count; i++ )
        if( strcmp(self->worlds[i], name) == 0 )
            return;
    snprintf(self->worlds[self->world_count], sizeof(self->worlds[0]), "%s", name);
    self->world_rows[self->world_count] = self->worlds[self->world_count];
    self->world_count++;
}

/** The worlds the source dropdown offers: every pack/<name>/ with its pack
 *  revconfig under the server's content folder, when this window can see
 *  that folder (the server is on this machine), else the open world and its
 *  revision as the server named them. Frozen revisions are sources too. */
static void
import_list_worlds(
    struct EditorUi* ui,
    struct ImportPanel* self)
{
    struct EditorHost_World world;
    int have_world;

    memset(&world, 0, sizeof(world));
    have_world = ui->editor && Editor_HostIsMapEd(&ui->editor->host) && Editor_HostMapEdWorld(&ui->editor->host, &world);
    if( !have_world )
        return;
    self->world_count = 0;
    {
        char dir_path[1100];
        DIR* dir;
        snprintf(dir_path, sizeof(dir_path), "%s/pack", world.content_root);
        dir = opendir(dir_path);
        if( dir )
        {
            struct dirent* entry;
            while( (entry = readdir(dir)) != NULL )
            {
                char ini[1400];
                FILE* f;
                if( !import_world_name_ok(entry->d_name) )
                    continue;
                snprintf(ini, sizeof(ini), "%s/%s/pack_revconfig_%s.ini", dir_path, entry->d_name, entry->d_name);
                f = fopen(ini, "rb");
                if( !f )
                    continue;
                fclose(f);
                import_world_add(self, entry->d_name);
            }
            closedir(dir);
        }
    }
    if( self->world_count == 0 )
    {
        import_world_add(self, world.tree_rev);
        import_world_add(self, world.label);
    }
    /* Sorted, so the list reads the same on every machine. */
    for( int i = 1; i < self->world_count; i++ )
        for( int j = i; j > 0 && strcmp(self->worlds[j - 1], self->worlds[j]) > 0; j-- )
        {
            char t[TORIRSMAPED_IMPORT_WORLD_MAX];
            memcpy(t, self->worlds[j - 1], sizeof(t));
            memcpy(self->worlds[j - 1], self->worlds[j], sizeof(t));
            memcpy(self->worlds[j], t, sizeof(t));
        }
    for( int i = 0; i < self->world_count; i++ )
        self->world_rows[i] = self->worlds[i];
    if( self->world_count > 0 )
    {
        /* The revision first: the commonest source (its squares as Jagex
         * shipped them). */
        int selected = 0;
        for( int i = 0; i < self->world_count; i++ )
            if( strcmp(self->worlds[i], world.tree_rev) == 0 )
                selected = i;
        ToriRSChrome_DropdownSetOptions(ui->chrome, self->drop_source, self->world_rows, self->world_count, selected);
        self->worlds_listed = 1;
    }
    {
        char line[TORIRS_CHROME_LABEL_MAX];
        snprintf(line, sizeof(line), "Into: %s%s", world.label[0] ? world.label : "the tree",
            world.kind == 2 ? " (frozen: import refused)" : "");
        ToriRSChrome_SetText(ui->chrome, self->label_into, line);
    }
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
        if( ToriRSChrome_Checked(ui->chrome, self->check_add[i]) )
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

static void
import_show(
    struct EditorUi* ui,
    struct ImportPanel* self,
    const struct ToriRSMapEdImportAnswer* a)
{
    char line[TORIRS_CHROME_LABEL_MAX];
    int shown = 0;

    /* The whole sentence is the status line's and import_plan's; the label
     * says what it amounts to in the chrome's 63 bytes. */
    if( a->status == EDITOR_HOST_OK && a->op == TORIRSMAPED_IMPORT_OP_APPLY && a->commands > 0 )
        snprintf(line, sizeof(line), "Imported: %u edits, one step (Undo reverts it)", a->commands);
    else if( a->status == EDITOR_HOST_OK && a->op == TORIRSMAPED_IMPORT_OP_PLAN )
        snprintf(line, sizeof(line), "Plan: %u edits to m%d_%d%s; nothing changed yet", a->commands,
            a->square_count > 0 ? a->squares[0][0] : 0, a->square_count > 0 ? a->squares[0][1] : 0,
            a->square_count > 1 ? "+" : "");
    else
        snprintf(line, sizeof(line), "%.63s", a->sentence);
    ToriRSChrome_SetText(ui->chrome, self->label_summary, line);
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
        char tip[TORIRS_CHROME_LABEL_MAX];
        int const choosable = (p->allowed & (p->allowed - 1)) != 0;

        if( p->kind == TORIRSMAPED_IMPORT_P_RECORD_MISSING || p->kind == TORIRSMAPED_IMPORT_P_RECORD_DIFFERS )
            snprintf(line, sizeof(line), "[%s] %s %s: %s", ToriRSMapEdImport_ChoiceName(p->choice), p->type, p->name,
                p->kind == TORIRSMAPED_IMPORT_P_RECORD_MISSING ? "missing" : "differs");
        else
            snprintf(line, sizeof(line), "%s: %s", ToriRSMapEdImport_ProblemName(p->kind), p->text);
        snprintf(tip, sizeof(tip), "%s", choosable ? "Click for the next choice (plans again)" : "Click: the whole line");
        ToriRSChrome_SetText(ui->chrome, self->button_problems[shown], line);
        ToriRSChrome_SetTooltip(ui->chrome, self->button_problems[shown], tip);
        ToriRSChrome_SetHidden(ui->chrome, self->button_problems[shown], 0);
        shown++;
    }
    for( int i = shown; i < IMPORT_PROBLEM_ROWS; i++ )
        ToriRSChrome_SetHidden(ui->chrome, self->button_problems[i], 1);
    if( a->problem_count > shown )
        snprintf(line, sizeof(line), "%d more problem%s: import_plan lists all", a->problem_count - shown,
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
        ToriRSChrome_SetChecked(ui->chrome, self->check_add[i], (request->add >> (i + 3)) & 1u);
    self->choice_count = request->choice_count;
    memcpy(self->choices, request->choices, sizeof(self->choices[0]) * (size_t)request->choice_count);
    return Editor_Import_Show(ui);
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
        if( widget == self->check_add[i] )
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
        self->check_features[f] = ToriRSChrome_Checkbox(chrome, self->panel, k_feature_labels[f], 1);
    self->check_add[0] = ToriRSChrome_Checkbox(chrome, self->panel, "Locs: ADD (keep what is there)", 0);
    self->check_add[1] = ToriRSChrome_Checkbox(chrome, self->panel, "Npcs: ADD (keep what is there)", 0);
    self->check_add[2] = ToriRSChrome_Checkbox(chrome, self->panel, "Objs: ADD (keep what is there)", 0);
    for( int i = 0; i < 3; i++ )
        ToriRSChrome_SetTooltip(chrome, self->check_add[i], "Unticked: REPLACE clears the destination's first");
    self->button_plan = ToriRSChrome_Button(chrome, self->panel, "Plan (changes nothing)");
    ToriRSChrome_ButtonSetFill(chrome, self->button_plan, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_plan, "What the import would add, replace and remove");
    ToriRSChrome_Separator(chrome, self->panel);
    self->label_summary = ToriRSChrome_Label(chrome, self->panel, "No plan yet");
    for( int f = 0; f < TORIRSMAPED_IMPORT_FEATURE_COUNT; f++ )
    {
        self->label_counts[f] = ToriRSChrome_Label(chrome, self->panel, "");
        ToriRSChrome_SetHidden(chrome, self->label_counts[f], 1);
    }
    for( int i = 0; i < IMPORT_PROBLEM_ROWS; i++ )
    {
        self->button_problems[i] = ToriRSChrome_Button(chrome, self->panel, "");
        ToriRSChrome_ButtonSetFill(chrome, self->button_problems[i], 1);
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
