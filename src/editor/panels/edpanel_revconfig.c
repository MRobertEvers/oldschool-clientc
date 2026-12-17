/*
 * Revconfig management in the window (design "The revconfig model": "Opening
 * a revconfig", "New and New from"). Two modals:
 *
 * Open revconfig (File > Open revconfig..., action file.open_revconfig): every
 * revconfig of the editor server's tree (REQ_REVCONFIG_STATES), one row each
 * -- its name, then whether it is the revconfig's own or a labelled revision
 * (frozen: its client side opens read-only), its revision, and where it stands
 * (open here, open in another session with that session's pid, not built,
 * built at a time) -- with Find to narrow a long list. Enter or Open on a row
 * swaps the session: unsaved documents go through the save guard first
 * (EDITOR_UI_GUARD_OPEN_REVCONFIG: Save, Don't save or Cancel), then the
 * window's open_revconfig hook ends this session and starts the editor on the
 * new one (editor_server_child.h). New... and New from... open the second
 * modal. The session's debugger (host:port and Copy launch.json snippet) is at
 * the foot.
 *
 * New revconfig / New revconfig from (File > New revconfig..., New revconfig
 * from...): a name, checked as it is typed BY THE EDITOR SERVER
 * (REQ_REVCONFIG_NAME: the window has no copy of the rule), what it is based
 * on (a revision for New; the revconfig to copy for New from, the open one by
 * default), what will be made and where, and the tool's own dry run of it.
 * Create asks the editor server to run tools/revconfig_new.py
 * (REQ_REVCONFIG_JOB) and follows it; when it is made, the editor opens it --
 * the same swap as Open, so its game server builds and boots there.
 *
 * Nothing here waits: every question is a ticket polled from the tick.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor_alloc.h"
#include "editor/editor_host.h"
#include "mem/torirs_mem.h"
#include "platform/platform_clipboard.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_revconfig.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* The Open list's height in rows: room for every revconfig of today's tree
 * and a few more without scrolling, small enough for a 1280x800 window. */
#define REVCONFIG_LIST_ROWS 8
/* How often a running job or a pending question is asked about again. */
#define REVCONFIG_POLL_MS 250
/* How often the open list asks for its rows again: a session's first pair
 * building, another session opening or closing, show without a reopen. */
#define REVCONFIG_STATES_REFRESH_MS 2000
/* A name must stay unchanged this long before its dry run is asked for. */
#define REVCONFIG_PREVIEW_SETTLE_MS 350

#define REVCONFIG_INK_OK 0x9fdf8fu
#define REVCONFIG_INK_BAD 0xff7f5fu
#define REVCONFIG_INK_DIM 0xa8a49au

enum RevconfigNewMode
{
    REVCONFIG_NEW = 0,
    REVCONFIG_NEW_FROM = 1,
};

struct RevconfigPanel
{
    /* ---- Open revconfig ---- */
    int panel;
    int label_current;
    int input_find;
    int list;
    int para_detail;
    int button_open;
    int button_new;
    int button_new_from;
    int label_debug;
    int button_copy;
    int button_cancel;
    int shown;
    /** STATES asked (0 none in flight). */
    uint32_t states_ticket;
    uint64_t states_asked_ms;
    struct ToriRSMapEdRcStates states;
    int states_known;
    /** The rows Find leaves, as indices into states.rows. */
    int shown_rows[TORIRSMAPED_RC_STATES_MAX];
    int shown_count;
    char find_last[TORIRSMAPED_RC_NAME_MAX];
    int picked_row;

    /* ---- New / New from ---- */
    int new_panel;
    int new_mode;
    int new_shown;
    int para_intro;
    int input_name;
    int label_name;
    int drop_base;
    int para_creates[4];
    int para_preview;
    int progress;
    int para_tail;
    int button_create;
    int button_new_cancel;
    /** The base dropdown's rows (values and labels live here). */
    struct ToriRSChromeSelectOptionInput base_options[TORIRSMAPED_RC_STATES_MAX];
    char base_labels[TORIRSMAPED_RC_STATES_MAX][TORIRSMAPED_RC_NAME_MAX + 48];
    char base_details[TORIRSMAPED_RC_STATES_MAX][96];
    int base_count;
    /** The name as last asked about, and its verdict once it came. */
    char name_asked[TORIRSMAPED_RC_NAME_MAX];
    uint32_t name_ticket;
    struct ToriRSMapEdRcName name_verdict;
    int name_verdict_known;
    uint64_t name_changed_ms;
    /** The dry run asked for this name and base ("" none). */
    char preview_for[2 * TORIRSMAPED_RC_NAME_MAX + 4];
    uint32_t job_ticket;
    uint64_t job_asked_ms;
    struct ToriRSMapEdRcJob job;
    /** The creation this window started (its job id, 0 none). */
    uint32_t creating_id;
    char creating_name[TORIRSMAPED_RC_NAME_MAX];
};

static struct RevconfigPanel*
revconfig_self(struct EditorUi* ui)
{
    struct EditorUiPanel* module = Editor_UiFindPanel(ui, "revconfig");
    return module ? module->self : NULL;
}

static uint64_t
revconfig_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static struct EditorHost*
revconfig_host(struct EditorUi* ui)
{
    if( !ui->editor || !ui->editor->host_open || !Editor_HostIsMapEd(&ui->editor->host) )
        return NULL;
    if( !(Editor_HostMapEdCapabilities(&ui->editor->host) & TORIRSMAPED_CAP_REVCONFIG_MANAGE) )
        return NULL;
    return &ui->editor->host;
}

/** A ticket's answer when it is in: 1 DONE with the body, -1 failed or timed
 *  out (released), 0 still pending. A finished ticket is released by the
 *  caller after reading (DONE) or here (failed). */
static int
revconfig_poll(
    struct EditorHost* host,
    uint32_t* ticket,
    const uint8_t** body,
    uint32_t* length)
{
    enum EditorHost_RequestState const state = Editor_HostMapEdRequestPoll(host, *ticket, body, length);

    if( state == EDITOR_HOST_REQUEST_PENDING )
        return 0;
    if( state == EDITOR_HOST_REQUEST_DONE )
        return 1;
    Editor_HostMapEdRequestRelease(host, *ticket);
    *ticket = 0;
    return -1;
}

static void
revconfig_release(
    struct EditorHost* host,
    uint32_t* ticket)
{
    Editor_HostMapEdRequestRelease(host, *ticket);
    *ticket = 0;
}

/* ---- the words a row says ------------------------------------------------- */

static void
revconfig_when(
    int64_t unix_seconds,
    char* out,
    size_t out_size)
{
    time_t const when = (time_t)unix_seconds;
    time_t const now = time(NULL);
    struct tm local;
    struct tm today;

#ifdef _WIN32
    localtime_s(&local, &when);
    localtime_s(&today, &now);
#else
    localtime_r(&when, &local);
    localtime_r(&now, &today);
#endif
    if( local.tm_year == today.tm_year && local.tm_yday == today.tm_yday )
        strftime(out, out_size, "today %H:%M", &local);
    else
        strftime(out, out_size, "%d %b %H:%M", &local);
}

/** Open in this window's session (building its first pair or not). */
static int
revconfig_here(const struct ToriRSMapEdRcState* row)
{
    return row->state == TORIRSMAPED_RC_OPEN_HERE || (row->state == TORIRSMAPED_RC_BUILDING && row->pid == 0);
}

/** Open in another live session, which Open joins. */
static int
revconfig_elsewhere(const struct ToriRSMapEdRcState* row)
{
    return row->state == TORIRSMAPED_RC_OPEN_ELSEWHERE || (row->state == TORIRSMAPED_RC_BUILDING && row->pid > 0);
}

/** "open here", "open in pid 1234", "not built", "built today 14:05",
 *  "open here, building its first pair". */
static void
revconfig_state_text(
    const struct ToriRSMapEdRcState* row,
    char* out,
    size_t out_size)
{
    char when[32];

    if( row->state == TORIRSMAPED_RC_BUILDING && row->pid == 0 )
        snprintf(out, out_size, "open here, building its first pair");
    else if( row->state == TORIRSMAPED_RC_BUILDING )
        snprintf(out, out_size, "building its first pair in another session (pid %d)", (int)row->pid);
    else if( row->state == TORIRSMAPED_RC_OPEN_HERE )
        snprintf(out, out_size, "open here");
    else if( row->state == TORIRSMAPED_RC_OPEN_ELSEWHERE )
        snprintf(out, out_size, "open in another session (pid %d)", (int)row->pid);
    else if( row->state == TORIRSMAPED_RC_BUILT )
    {
        revconfig_when(row->built_unix, when, sizeof(when));
        snprintf(out, out_size, "built %s", when);
    }
    else
        snprintf(out, out_size, "not built");
}

static int
revconfig_frozen(const struct ToriRSMapEdRcState* row)
{
    return row->kind == EDITOR_ALLOC_WORLD_FROZEN;
}

/** A row of the Open list: name, then "own on osrs243 · built today 14:05"
 *  dimmed (a VLIST CELLS row: sprite, name, dim, keys, right, mark). */
static void
revconfig_row_text(
    const struct ToriRSMapEdRcState* row,
    char* out,
    size_t out_size)
{
    char state[64];
    char mark = ' ';

    revconfig_state_text(row, state, sizeof(state));
    if( revconfig_here(row) )
        mark = TORIRS_CHROME_CELL_MARK_ACCENT;
    else if( revconfig_elsewhere(row) || !row->client_revconfig )
        mark = TORIRS_CHROME_CELL_MARK_ALERT;
    snprintf(out, out_size,
        TORIRS_CHROME_CELL_NO_SPRITE TORIRS_CHROME_CELL_SEP_STR "%s" TORIRS_CHROME_CELL_SEP_STR
                                     "%s, %s, %s" TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR
                                     TORIRS_CHROME_CELL_SEP_STR "%c",
        row->name, revconfig_frozen(row) ? "frozen revision" : "own", row->revision[0] ? row->revision : "?", state,
        mark);
}

/* ---- Open revconfig -------------------------------------------------------- */

static void
revconfig_labels(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    char line[TORIRS_CHROME_INPUT_MAX];
    const struct EditorUiRevconfig* revconfig = &ui->revconfig;

    if( revconfig->known && revconfig->name[0] )
        snprintf(line, sizeof(line), "Open now: %.40s on %.24s%s", revconfig->name,
            revconfig->rev[0] ? revconfig->rev : "?",
            revconfig->read_only || !revconfig->writable ? " (read-only)" : "");
    else
        snprintf(line, sizeof(line), "Open now: (the editor server has not said)");
    ToriRSChrome_SetText(ui->chrome, self->label_current, line);
    if( revconfig->debug_port > 0 )
        snprintf(line, sizeof(line), "Debugger: 127.0.0.1:%d (VS Code attaches here)", revconfig->debug_port);
    else
        snprintf(line, sizeof(line), "Debugger: none (this session runs no game server)");
    ToriRSChrome_SetText(ui->chrome, self->label_debug, line);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_copy, revconfig->debug_port <= 0);
}

static int
revconfig_contains(
    const char* text,
    const char* needle)
{
    size_t const n = strlen(needle);
    if( n == 0 )
        return 1;
    for( const char* at = text; *at; at++ )
    {
        size_t i = 0;
        while( i < n && at[i] && (at[i] | 0x20) == (needle[i] | 0x20) )
            i++;
        if( i == n )
            return 1;
    }
    return 0;
}

/** Fill the list from STATES, narrowed by Find (name or revision). */
static void
revconfig_filter(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    const char* find = ToriRSChrome_Text(ui->chrome, self->input_find);
    char const* picked_name = self->picked_row >= 0 && self->picked_row < self->shown_count
                                  ? self->states.rows[self->shown_rows[self->picked_row]].name
                                  : NULL;
    char keep[TORIRSMAPED_RC_NAME_MAX] = "";
    int picked = -1;

    if( picked_name )
        snprintf(keep, sizeof(keep), "%s", picked_name);
    snprintf(self->find_last, sizeof(self->find_last), "%s", find ? find : "");
    self->shown_count = 0;
    for( uint32_t i = 0; i < self->states.count; i++ )
    {
        const struct ToriRSMapEdRcState* row = &self->states.rows[i];
        if( !revconfig_contains(row->name, self->find_last) && !revconfig_contains(row->revision, self->find_last) )
            continue;
        if( keep[0] && strcmp(row->name, keep) == 0 )
            picked = self->shown_count;
        self->shown_rows[self->shown_count++] = (int)i;
    }
    /* With nothing picked, the first row Find leaves is: Enter opens it. */
    if( picked < 0 && self->shown_count > 0 && self->find_last[0] )
        picked = 0;
    self->picked_row = picked;
    /* As tall as the rows Find leaves (three at least, so the box does not
     * jump while typing), up to REVCONFIG_LIST_ROWS; past that it scrolls. */
    ToriRSChrome_VListSetRows(ui->chrome, self->list,
        self->shown_count < 3 ? 3 : (self->shown_count > REVCONFIG_LIST_ROWS ? REVCONFIG_LIST_ROWS : self->shown_count));
    ToriRSChrome_VListSetCount(ui->chrome, self->list, self->shown_count);
    ToriRSChrome_VListSetSelected(ui->chrome, self->list, picked);
}

static const struct ToriRSMapEdRcState*
revconfig_picked(struct RevconfigPanel* self)
{
    if( self->picked_row < 0 || self->picked_row >= self->shown_count )
        return NULL;
    return &self->states.rows[self->shown_rows[self->picked_row]];
}

/** The sentence under the list: what opening the picked row does. */
static void
revconfig_detail(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    char line[TORIRS_CHROME_INPUT_MAX];
    const struct ToriRSMapEdRcState* row = revconfig_picked(self);
    int can_open = 0;

    if( !self->states_known )
        snprintf(line, sizeof(line), "Asking the editor server for its revconfigs...");
    else if( self->states.count == 0 )
        snprintf(line, sizeof(line), "The tree has no pack/<name>/pack_revconfig_<name>.ini: nothing to open.");
    else if( !row )
        snprintf(line, sizeof(line), self->shown_count ? "Pick a revconfig, then Open (or press Enter)."
                                                       : "Nothing matches Find.");
    else if( revconfig_here(row) )
        snprintf(line, sizeof(line), "%s is open in this window%s.", row->name,
            row->state == TORIRSMAPED_RC_BUILDING ? " (building its first pair: its game server starts after)" : "");
    else if( !row->client_revconfig )
        snprintf(line, sizeof(line), "%s has no revconfig/%s/client_revconfig_%s.ini in this repository.", row->name,
            row->name, row->name);
    else if( revconfig_frozen(row) )
    {
        snprintf(line, sizeof(line), "%s opens read-only: Jagex's cache, client side frozen. New from %s makes an "
                                     "editable copy.",
            row->name, row->name);
        can_open = 1;
    }
    else if( revconfig_elsewhere(row) )
    {
        snprintf(line, sizeof(line), "%s is open in another editor session (pid %d): Open joins it, and this "
                                     "window's session ends.",
            row->name, (int)row->pid);
        can_open = 1;
    }
    else
    {
        snprintf(line, sizeof(line), "Opening %s ends this session (its game server stops) and starts one on %s.",
            row->name, row->name);
        can_open = 1;
    }
    ToriRSChrome_SetText(ui->chrome, self->para_detail, line);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_open, !can_open);
}

static void
revconfig_close(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    self->shown = 0;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
}

static void
revconfig_ask_states(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    struct EditorHost* host = revconfig_host(ui);

    if( !host || self->states_ticket )
        return;
    self->states_asked_ms = revconfig_now_ms();
    self->states_ticket = Editor_HostMapEdRequestBegin(host, TORIRSMAPED_REQ_REVCONFIG_STATES, NULL, 0, 0);
}

static void
revconfig_take_states(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    struct EditorHost* host = revconfig_host(ui);
    const uint8_t* body;
    uint32_t length;
    int got;

    if( !host || !self->states_ticket )
        return;
    got = revconfig_poll(host, &self->states_ticket, &body, &length);
    if( got == 0 )
        return;
    if( got > 0 )
    {
        if( ToriRSMapEdRc_GetStates(body, length, &self->states) )
            self->states_known = 1;
        else
            Editor_UiLog(ui, "editor: dropping a malformed FACT_REVCONFIG_STATES");
        revconfig_release(host, &self->states_ticket);
        revconfig_filter(ui, self);
    }
}

/* ---- New / New from -------------------------------------------------------- */

static void revconfig_new_close(struct EditorUi* ui, struct RevconfigPanel* self);

static const char*
revconfig_new_name(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    const char* name = ToriRSChrome_Text(ui->chrome, self->input_name);
    return name ? name : "";
}

static const char*
revconfig_new_base(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    int const at = ToriRSChrome_DropdownSelected(ui->chrome, self->drop_base);
    if( at < 0 || at >= self->base_count || !self->base_options[at].enabled )
        return "";
    return self->base_options[at].value;
}

/** The base dropdown: revisions for New (only the tree's own can be built
 *  over: the generator's rule), every revconfig for New from (the open one
 *  picked). */
static void
revconfig_new_fill_bases(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    const struct ToriRSMapEdRcStates* states = &self->states;
    const char* selected = NULL;

    self->base_count = 0;
    for( uint32_t i = 0; i < states->count && self->base_count < TORIRSMAPED_RC_STATES_MAX; i++ )
    {
        const struct ToriRSMapEdRcState* row = &states->rows[i];
        int const n = self->base_count;
        if( self->new_mode == REVCONFIG_NEW && !revconfig_frozen(row) )
            continue;
        self->base_options[n].value = row->name;
        self->base_options[n].enabled = 1;
        self->base_options[n].detail = NULL;
        if( self->new_mode == REVCONFIG_NEW )
        {
            int const own = strcmp(row->name, states->tree_revision) == 0;
            snprintf(self->base_labels[n], sizeof(self->base_labels[n]), "%s%s", row->name,
                own ? " (this tree's revision)" : " (unavailable: no world generator for it)");
            if( !own )
            {
                snprintf(self->base_details[n], sizeof(self->base_details[n]),
                    "the world generator builds only over %s, the tree's revision",
                    states->tree_revision[0] ? states->tree_revision : "the tree's own");
                self->base_options[n].enabled = 0;
                self->base_options[n].detail = self->base_details[n];
            }
            else
                selected = row->name;
        }
        else
        {
            snprintf(self->base_labels[n], sizeof(self->base_labels[n]), "%s (%s on %s)", row->name,
                revconfig_frozen(row) ? "frozen" : "own", row->revision[0] ? row->revision : "?");
            if( strcmp(row->name, states->open) == 0 || (!selected && !states->open[0]) )
                selected = row->name;
        }
        self->base_options[n].label = self->base_labels[n];
        self->base_count++;
    }
    ToriRSChrome_DropdownSetStructuredOptions(ui->chrome, self->drop_base, self->base_options, self->base_count,
        selected ? selected : "");
}

/** The statement of what is made and where (three short paragraphs, so a
 *  40-character name never runs a line past what a label holds). */
static void
revconfig_new_creates(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    char line[TORIRS_CHROME_INPUT_MAX];
    const char* name = self->name_verdict_known && self->name_verdict.ok ? self->name_verdict.name : "";
    const char* shown = name[0] ? name : "<name>";
    const char* base = revconfig_new_base(ui, self);

    snprintf(line, sizeof(line), "Creates OSRS-Content/osrs-content/pack/%s/: its pack and server revconfig, "
                                 "script.packsources and pack lists.",
        shown);
    ToriRSChrome_SetText(ui->chrome, self->para_creates[0], line);
    snprintf(line, sizeof(line), "In this repository: revconfig/%s/client_revconfig_%s.ini.", shown, shown);
    ToriRSChrome_SetText(ui->chrome, self->para_creates[1], line);
    snprintf(line, sizeof(line), "Its own work goes in its own place of each feature, scripts/<feature>/%s/.",
        shown);
    ToriRSChrome_SetText(ui->chrome, self->para_creates[2], line);
    if( self->new_mode == REVCONFIG_NEW_FROM && base[0] )
        snprintf(line, sizeof(line), "Starts identical to %s: its pack folder (lists, id tables, pack files) is "
                                     "copied, no content file is. Edits here will not change %s.",
            base, base);
    else if( base[0] )
        snprintf(line, sizeof(line), "Builds the same cache as %s until its own records, squares and "
                                     "scripts are added.",
            base);
    else
        line[0] = '\0';
    ToriRSChrome_SetText(ui->chrome, self->para_creates[3], line);
    ToriRSChrome_SetHidden(ui->chrome, self->para_creates[3], line[0] == '\0');
}

static void
revconfig_new_set_name_line(
    struct EditorUi* ui,
    struct RevconfigPanel* self,
    const char* text,
    uint32_t ink)
{
    ToriRSChrome_SetText(ui->chrome, self->label_name, text);
    ToriRSChrome_SetColor(ui->chrome, self->label_name, ink);
}

static int
revconfig_new_creating(const struct RevconfigPanel* self)
{
    return self->creating_id != 0;
}

/** Create is offered when the server said the name is free, a base is
 *  picked and nothing is being made. */
static void
revconfig_new_buttons(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    int const name_ok = self->name_verdict_known && self->name_verdict.ok
                        && strcmp(self->name_verdict.name, revconfig_new_name(ui, self)) == 0;
    int const ready = name_ok && revconfig_new_base(ui, self)[0] && !revconfig_new_creating(self) && ui->revconfig.writable;

    ToriRSChrome_SetDisabled(ui->chrome, self->button_create, !ready);
    ToriRSChrome_SetDisabled(ui->chrome, self->input_name, revconfig_new_creating(self));
    ToriRSChrome_SetDisabled(ui->chrome, self->drop_base, revconfig_new_creating(self));
}

static void
revconfig_new_job_request(
    struct EditorUi* ui,
    struct RevconfigPanel* self,
    uint32_t op)
{
    struct EditorHost* host = revconfig_host(ui);
    struct ToriRSMapEdRcJobRequest request;
    struct ToriRSMapEdBuf payload;

    if( !host || self->job_ticket )
        return;
    memset(&request, 0, sizeof(request));
    request.op = op;
    snprintf(request.name, sizeof(request.name), "%s", revconfig_new_name(ui, self));
    snprintf(request.base, sizeof(request.base), "%s", revconfig_new_base(ui, self));
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEdRc_PutJobRequest(&payload, &request);
    self->job_ticket = Editor_HostMapEdRequestBegin(host, TORIRSMAPED_REQ_REVCONFIG_JOB, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
    ToriRSMapEd_BufFree(&payload);
    self->job_asked_ms = revconfig_now_ms();
}

/** What the last job says, in the modal: the dry run's sentence, or the
 *  creation's progress and end. */
static void
revconfig_new_show_job(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    char line[TORIRS_CHROME_INPUT_MAX];
    const struct ToriRSMapEdRcJob* job = &self->job;
    int const preview = job->op == TORIRSMAPED_RC_JOB_PREVIEW_NEW || job->op == TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM;
    int const mine = revconfig_new_creating(self) && job->id == self->creating_id;

    if( mine )
    {
        ToriRSChrome_SetHidden(ui->chrome, self->progress, 0);
        ToriRSChrome_SetHidden(ui->chrome, self->para_tail, 0);
        snprintf(line, sizeof(line), "%s (%u s)", job->summary, (unsigned)(job->elapsed_ms / 1000u));
        ToriRSChrome_SetText(ui->chrome, self->para_preview, line);
        ToriRSChrome_SetColor(ui->chrome, self->para_preview,
            job->state == TORIRSMAPED_RC_JOB_FAILED ? REVCONFIG_INK_BAD : 0);
        /* The generator says nothing until it ends: the bar shows it is
         * alive, a little further each second, never full before the end. */
        ToriRSChrome_SetProgress(ui->chrome, self->progress,
            job->state == TORIRSMAPED_RC_JOB_RUNNING ? (int)(job->elapsed_ms / 1000u * 3u % 95u) + 4 : 100);
        snprintf(line, sizeof(line), "%.180s", job->tail[0] ? job->tail : "(the tool has said nothing yet)");
        ToriRSChrome_SetText(ui->chrome, self->para_tail, line);
        return;
    }
    ToriRSChrome_SetHidden(ui->chrome, self->progress, 1);
    ToriRSChrome_SetHidden(ui->chrome, self->para_tail, 1);
    if( !preview || strcmp(job->name, revconfig_new_name(ui, self)) != 0 )
        return;
    if( job->state == TORIRSMAPED_RC_JOB_RUNNING )
        snprintf(line, sizeof(line), "Dry run: asking tools/revconfig_new.py what it would make...");
    else if( job->state == TORIRSMAPED_RC_JOB_DONE )
        snprintf(line, sizeof(line), "Dry run: %s.", job->summary);
    else
        snprintf(line, sizeof(line), "Dry run refused: %s", job->summary);
    ToriRSChrome_SetText(ui->chrome, self->para_preview, line);
    ToriRSChrome_SetColor(ui->chrome, self->para_preview, job->state == TORIRSMAPED_RC_JOB_FAILED ? REVCONFIG_INK_BAD : 0);
}

/** A creation that ended: open what was made (the swap), or say why not. */
static void
revconfig_new_finished(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    char name[TORIRSMAPED_RC_NAME_MAX];

    snprintf(name, sizeof(name), "%s", self->creating_name);
    self->creating_id = 0;
    if( self->job.state != TORIRSMAPED_RC_JOB_DONE )
    {
        Editor_UiStatus(ui, "New revconfig %.40s failed: %.120s", name, self->job.summary);
        return;
    }
    Editor_UiLog(ui, "editor: made revconfig %s (%s); opening it", name, self->job.summary);
    Editor_UiStatus(ui, "Made revconfig %.40s: opening it (this session ends)", name);
    revconfig_new_close(ui, self);
    (void)Editor_Revconfig_Swap(ui, name);
}

static void
revconfig_new_tick(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    struct EditorHost* host = revconfig_host(ui);
    const char* name = revconfig_new_name(ui, self);
    uint64_t const now = revconfig_now_ms();
    const uint8_t* body;
    uint32_t length;

    if( !host )
        return;
    /* The name: asked whenever it changed and no question is out. */
    if( self->name_ticket )
    {
        int const got = revconfig_poll(host, &self->name_ticket, &body, &length);
        if( got > 0 )
        {
            struct ToriRSMapEdRcName verdict;
            if( ToriRSMapEdRc_GetName(body, length, &verdict) )
            {
                self->name_verdict = verdict;
                self->name_verdict_known = 1;
            }
            revconfig_release(host, &self->name_ticket);
        }
    }
    if( !self->name_ticket && strcmp(name, self->name_asked) != 0 && !revconfig_new_creating(self) )
    {
        struct ToriRSMapEdBuf payload;
        snprintf(self->name_asked, sizeof(self->name_asked), "%s", name);
        self->name_changed_ms = now;
        memset(&payload, 0, sizeof(payload));
        ToriRSMapEd_PutString(&payload, self->name_asked);
        self->name_ticket = Editor_HostMapEdRequestBegin(host, TORIRSMAPED_REQ_REVCONFIG_NAME,
            ToriRSMapEd_BufPeek(&payload), (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
        ToriRSMapEd_BufFree(&payload);
    }
    if( !revconfig_new_creating(self) )
    {
        if( self->name_verdict_known && strcmp(self->name_verdict.name, name) == 0 )
        {
            char line[TORIRS_CHROME_INPUT_MAX];
            if( self->name_verdict.ok )
            {
                snprintf(line, sizeof(line), "%s is free.", name);
                revconfig_new_set_name_line(ui, self, line, REVCONFIG_INK_OK);
            }
            else if( !name[0] )
                revconfig_new_set_name_line(ui, self, "Lowercase a to z, digits and _, starting with a letter; 2 to 40.",
                    REVCONFIG_INK_DIM);
            else
                revconfig_new_set_name_line(ui, self, self->name_verdict.reason, REVCONFIG_INK_BAD);
        }
        if( !(self->name_verdict_known && self->name_verdict.ok && strcmp(self->name_verdict.name, name) == 0) )
        {
            ToriRSChrome_SetText(ui->chrome, self->para_preview, "");
            self->preview_for[0] = '\0';
        }
    }
    revconfig_new_creates(ui, self);

    /* The dry run, once the name has held still and the server said yes. */
    if( !revconfig_new_creating(self) && self->name_verdict_known && self->name_verdict.ok
        && strcmp(self->name_verdict.name, name) == 0 && now - self->name_changed_ms >= REVCONFIG_PREVIEW_SETTLE_MS
        && revconfig_new_base(ui, self)[0] && !self->job_ticket )
    {
        char key[sizeof(self->preview_for)];
        snprintf(key, sizeof(key), "%s|%s", name, revconfig_new_base(ui, self));
        if( strcmp(key, self->preview_for) != 0 )
        {
            snprintf(self->preview_for, sizeof(self->preview_for), "%s", key);
            revconfig_new_job_request(ui, self,
                self->new_mode == REVCONFIG_NEW ? TORIRSMAPED_RC_JOB_PREVIEW_NEW : TORIRSMAPED_RC_JOB_PREVIEW_NEW_FROM);
        }
    }

    /* The job: its answer, and asked again while it runs. */
    if( self->job_ticket )
    {
        int const got = revconfig_poll(host, &self->job_ticket, &body, &length);
        if( got > 0 )
        {
            struct ToriRSMapEdRcJob job;
            if( ToriRSMapEdRc_GetJob(body, length, &job) )
            {
                self->job = job;
                /* The Create this window sent: its job id is the answer's. */
                if( self->creating_id == UINT32_MAX && (job.op == TORIRSMAPED_RC_JOB_NEW || job.op == TORIRSMAPED_RC_JOB_NEW_FROM)
                    && strcmp(job.name, self->creating_name) == 0 )
                    self->creating_id = job.id ? job.id : UINT32_MAX - 1;
            }
            revconfig_release(host, &self->job_ticket);
            if( revconfig_new_creating(self) && self->job.id == self->creating_id
                && self->job.state != TORIRSMAPED_RC_JOB_RUNNING )
            {
                revconfig_new_show_job(ui, self);
                revconfig_new_finished(ui, self);
                return;
            }
            if( self->creating_id == UINT32_MAX - 1 )
            {
                /* Refused before it started (no job id): the summary says. */
                self->creating_id = 0;
                Editor_UiStatus(ui, "New revconfig refused: %.120s", self->job.summary);
            }
        }
    }
    if( !self->job_ticket && self->job.state == TORIRSMAPED_RC_JOB_RUNNING
        && now - self->job_asked_ms >= REVCONFIG_POLL_MS )
        revconfig_new_job_request(ui, self, TORIRSMAPED_RC_JOB_POLL);
    revconfig_new_show_job(ui, self);
    revconfig_new_buttons(ui, self);
}

static void
revconfig_new_close(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    self->new_shown = 0;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->new_panel, 0);
}

static int
revconfig_new_create(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    const char* name = revconfig_new_name(ui, self);

    if( ToriRSChrome_Disabled(ui->chrome, self->button_create) )
    {
        Editor_UiStatus(ui, "Create refused: %s",
            !ui->revconfig.writable ? "this session is read-only"
            : revconfig_new_creating(self)
                ? "a revconfig is being made"
                : (self->name_verdict_known && !self->name_verdict.ok ? self->name_verdict.reason
                                                                       : "the name is not checked yet"));
        return 0;
    }
    /* A dry run in flight is superseded on the server by this request. */
    if( self->job_ticket )
        revconfig_release(revconfig_host(ui), &self->job_ticket);
    snprintf(self->creating_name, sizeof(self->creating_name), "%s", name);
    self->creating_id = UINT32_MAX;
    revconfig_new_job_request(ui, self,
        self->new_mode == REVCONFIG_NEW ? TORIRSMAPED_RC_JOB_NEW : TORIRSMAPED_RC_JOB_NEW_FROM);
    Editor_UiStatus(ui, "Making revconfig %.40s %s %.40s...", name, self->new_mode == REVCONFIG_NEW ? "on" : "from",
        revconfig_new_base(ui, self));
    return 1;
}

int
Editor_Revconfig_New(
    struct EditorUi* ui,
    int from,
    const char* source)
{
    struct RevconfigPanel* self;

    assert(ui);
    self = revconfig_self(ui);
    if( !self )
    {
        Editor_UiStatus(ui, "New revconfig refused: this window has no revconfig dialogs");
        return 0;
    }
    if( !revconfig_host(ui) )
    {
        Editor_UiStatus(ui, "New revconfig refused: this window's editor server does not make revconfigs");
        return 0;
    }
    if( revconfig_new_creating(self) )
    {
        ToriRSChrome_PanelSetVisible(ui->chrome, self->new_panel, 1);
        self->new_shown = 1;
        return 1;
    }
    revconfig_close(ui, self);
    self->new_mode = from ? REVCONFIG_NEW_FROM : REVCONFIG_NEW;
    ToriRSChrome_PanelSetTitle(ui->chrome, self->new_panel, from ? "New revconfig from" : "New revconfig");
    ToriRSChrome_SetText(ui->chrome, self->para_intro,
        from ? "A copy of another revconfig's pack files under a new name. The editor opens it when it is made."
             : "A revconfig over a revision's cache, with its own empty folders. The editor opens it when it is made.");
    ToriRSChrome_SetLabel(ui->chrome, self->drop_base, from ? "Copy of" : "Based on");
    ToriRSChrome_SetText(ui->chrome, self->input_name, "");
    self->name_asked[0] = '\1';
    self->name_asked[1] = '\0';
    self->name_verdict_known = 0;
    self->preview_for[0] = '\0';
    memset(&self->job, 0, sizeof(self->job));
    ToriRSChrome_SetText(ui->chrome, self->para_preview, "");
    revconfig_new_set_name_line(ui, self, "Lowercase a to z, digits and _, starting with a letter; 2 to 40.",
        REVCONFIG_INK_DIM);
    revconfig_new_fill_bases(ui, self);
    if( from && source && source[0] )
    {
        for( int i = 0; i < self->base_count; i++ )
            if( strcmp(self->base_options[i].value, source) == 0 )
                ToriRSChrome_DropdownSetSelected(ui->chrome, self->drop_base, i);
    }
    revconfig_ask_states(ui, self);
    self->new_shown = 1;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->new_panel, 1);
    ToriRSChrome_FocusWidget(ui->chrome, self->input_name, 0);
    return 1;
}

int
Editor_Revconfig_NewSetName(
    struct EditorUi* ui,
    const char* name)
{
    struct RevconfigPanel* self = revconfig_self(ui);

    assert(name);
    if( !self || !self->new_shown )
        return 0;
    ToriRSChrome_SetText(ui->chrome, self->input_name, name);
    return 1;
}

int
Editor_Revconfig_NewCreate(struct EditorUi* ui)
{
    struct RevconfigPanel* self = revconfig_self(ui);

    if( !self || !self->new_shown )
        return 0;
    return revconfig_new_create(ui, self);
}

int
Editor_Revconfig_NewState(
    struct EditorUi* ui,
    struct Editor_RevconfigNewState* out)
{
    struct RevconfigPanel* self = revconfig_self(ui);

    assert(out);
    memset(out, 0, sizeof(*out));
    if( !self )
        return 0;
    out->shown = self->new_shown;
    out->from = self->new_mode == REVCONFIG_NEW_FROM;
    snprintf(out->name, sizeof(out->name), "%s", revconfig_new_name(ui, self));
    snprintf(out->base, sizeof(out->base), "%s", revconfig_new_base(ui, self));
    out->name_checked = self->name_verdict_known && strcmp(self->name_verdict.name, out->name) == 0;
    out->name_ok = out->name_checked && self->name_verdict.ok;
    snprintf(out->name_reason, sizeof(out->name_reason), "%s", out->name_checked ? self->name_verdict.reason : "");
    out->can_create = !ToriRSChrome_Disabled(ui->chrome, self->button_create);
    out->creating = revconfig_new_creating(self);
    out->job_state = self->job.state;
    out->job_op = self->job.op;
    snprintf(out->job_summary, sizeof(out->job_summary), "%s", self->job.summary);
    return 1;
}

/* ---- the module ------------------------------------------------------------ */

static void
revconfig_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct RevconfigPanel* self = opaque;
    int first;
    int shown;

    if( self->new_shown && !ui->chrome->panels[self->new_panel].visible )
    {
        /* Escape or the close box: Cancel. A creation runs on in the server
         * and the window still opens it when it ends. */
        self->new_shown = 0;
    }
    if( self->new_shown || revconfig_new_creating(self) )
    {
        revconfig_take_states(ui, self);
        revconfig_new_tick(ui, self);
        if( self->states_known && self->base_count == 0 )
            revconfig_new_fill_bases(ui, self);
    }
    if( !self->shown )
        return;
    if( !ui->chrome->panels[self->panel].visible )
    {
        /* Escape or the close box: Cancel. */
        self->shown = 0;
        return;
    }
    revconfig_take_states(ui, self);
    if( !self->states_ticket && revconfig_now_ms() - self->states_asked_ms >= REVCONFIG_STATES_REFRESH_MS )
        revconfig_ask_states(ui, self);
    {
        const char* find = ToriRSChrome_Text(ui->chrome, self->input_find);
        if( strcmp(find ? find : "", self->find_last) != 0 )
            revconfig_filter(ui, self);
    }
    revconfig_labels(ui, self);
    revconfig_detail(ui, self);
    if( !ToriRSChrome_VListWindow(ui->chrome, self->list, &first, &shown) )
        return;
    for( int r = first; r < first + shown && r < self->shown_count; r++ )
    {
        char text[TORIRS_CHROME_INPUT_MAX];
        revconfig_row_text(&self->states.rows[self->shown_rows[r]], text, sizeof(text));
        ToriRSChrome_VListSetRow(ui->chrome, self->list, r, text);
    }
}

static int
revconfig_open_picked(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    const struct ToriRSMapEdRcState* row = revconfig_picked(self);

    if( !row )
    {
        Editor_UiStatus(ui, "Open revconfig refused: pick one in the list first");
        return 0;
    }
    if( ToriRSChrome_Disabled(ui->chrome, self->button_open) )
    {
        Editor_UiStatus(ui, "Open revconfig refused: %s", ToriRSChrome_Text(ui->chrome, self->para_detail));
        return 0;
    }
    if( Editor_Revconfig_Swap(ui, row->name) )
    {
        revconfig_close(ui, self);
        return 1;
    }
    return 0;
}

static int
revconfig_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct RevconfigPanel* self = opaque;

    if( widget == self->list )
    {
        int const row = ToriRSChrome_VListSelected(ui->chrome, self->list);
        if( row < 0 || row >= self->shown_count )
            return 1;
        /* A second activation of the picked row (Enter, a double-click)
         * opens it; the first picks it. */
        if( row == self->picked_row )
            (void)revconfig_open_picked(ui, self);
        else
            self->picked_row = row;
        return 1;
    }
    if( widget == self->input_find )
    {
        /* Enter in Find: open the row it leaves picked. */
        (void)revconfig_open_picked(ui, self);
        return 1;
    }
    if( widget == self->button_open )
    {
        (void)revconfig_open_picked(ui, self);
        return 1;
    }
    if( widget == self->button_new || widget == self->button_new_from )
    {
        const struct ToriRSMapEdRcState* row = revconfig_picked(self);
        (void)Editor_Revconfig_New(ui, widget == self->button_new_from,
            row ? row->name : (ui->revconfig.known ? ui->revconfig.name : NULL));
        return 1;
    }
    if( widget == self->button_copy )
    {
        (void)Editor_Revconfig_CopyLaunchJson(ui);
        return 1;
    }
    if( widget == self->button_cancel )
    {
        revconfig_close(ui, self);
        return 1;
    }
    if( widget == self->input_name )
    {
        /* Enter in Name: Create, when it may. */
        (void)revconfig_new_create(ui, self);
        return 1;
    }
    if( widget == self->button_create )
    {
        (void)revconfig_new_create(ui, self);
        return 1;
    }
    if( widget == self->button_new_cancel )
    {
        revconfig_new_close(ui, self);
        return 1;
    }
    if( widget == self->drop_base )
    {
        self->preview_for[0] = '\0';
        return 1;
    }
    return widget == self->label_current || widget == self->label_debug || widget == self->para_detail
           || widget == self->label_name || widget == self->para_intro || widget == self->para_preview
           || widget == self->para_tail || widget == self->para_creates[0] || widget == self->para_creates[1]
           || widget == self->para_creates[2] || widget == self->para_creates[3] || widget == self->progress;
}

static void
revconfig_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), opaque);
}

static void
revconfig_register_open(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    struct ToriRSChrome* chrome = ui->chrome;

    self->panel = ToriRSChrome_ModalAdd(chrome, "Open revconfig", edp_px(ui, 460));
    assert(self->panel >= 0);
    self->label_current = ToriRSChrome_Label(chrome, self->panel, "");
    self->input_find = ToriRSChrome_TextInput(chrome, self->panel, "Find", "");
    ToriRSChrome_SetTooltip(chrome, self->input_find, "Narrow the list by name or revision; Enter opens the first");
    self->list = ToriRSChrome_VListCells(chrome, self->panel,
        TORIRS_CHROME_CELL_NO_SPRITE TORIRS_CHROME_CELL_SEP_STR "Revconfig" TORIRS_CHROME_CELL_SEP_STR
                                     "kind, revision, state",
        REVCONFIG_LIST_ROWS, 0);
    assert(self->list >= 0);
    self->para_detail = ToriRSChrome_Paragraph(chrome, self->panel, "");
    self->button_open = ToriRSChrome_Button(chrome, self->panel, "Open");
    ToriRSChrome_ButtonSetFill(chrome, self->button_open, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_open, "End this session; open the picked revconfig");
    self->button_new = ToriRSChrome_Button(chrome, self->panel, "New revconfig...");
    ToriRSChrome_ButtonSetFill(chrome, self->button_new, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_new, "A revconfig over a revision's cache");
    self->button_new_from = ToriRSChrome_Button(chrome, self->panel, "New revconfig from the picked one...");
    ToriRSChrome_ButtonSetFill(chrome, self->button_new_from, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_new_from, "A copy of the picked revconfig's pack files");
    ToriRSChrome_Separator(chrome, self->panel);
    self->label_debug = ToriRSChrome_Label(chrome, self->panel, "");
    self->button_copy = ToriRSChrome_Button(chrome, self->panel, "Copy launch.json snippet");
    ToriRSChrome_ButtonSetFill(chrome, self->button_copy, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_copy, "VS Code: attach to this session's game server");
    ToriRSChrome_Separator(chrome, self->panel);
    self->button_cancel = ToriRSChrome_Button(chrome, self->panel, "Cancel");
    ToriRSChrome_ButtonSetFill(chrome, self->button_cancel, 1);
    ToriRSChrome_PanelSetVisible(chrome, self->panel, 0);
}

static void
revconfig_register_new(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    struct ToriRSChrome* chrome = ui->chrome;

    self->new_panel = ToriRSChrome_ModalAdd(chrome, "New revconfig", edp_px(ui, 460));
    assert(self->new_panel >= 0);
    self->para_intro = ToriRSChrome_Paragraph(chrome, self->new_panel, "");
    self->input_name = ToriRSChrome_TextInput(chrome, self->new_panel, "Name", "");
    ToriRSChrome_SetTooltip(chrome, self->input_name, "The revconfig's folder name: pack/<name>/");
    self->label_name = ToriRSChrome_Label(chrome, self->new_panel, "");
    self->drop_base = ToriRSChrome_DropdownStructured(chrome, self->new_panel, "Based on", NULL, 0, "");
    ToriRSChrome_SetTooltip(chrome, self->drop_base, "New: a revision. New from: the revconfig copied");
    ToriRSChrome_Separator(chrome, self->new_panel);
    for( int i = 0; i < 4; i++ )
        self->para_creates[i] = ToriRSChrome_Paragraph(chrome, self->new_panel, "");
    self->para_preview = ToriRSChrome_Paragraph(chrome, self->new_panel, "");
    self->progress = ToriRSChrome_Progress(chrome, self->new_panel, "Making it", "", 0);
    ToriRSChrome_SetHidden(chrome, self->progress, 1);
    self->para_tail = ToriRSChrome_Paragraph(chrome, self->new_panel, "");
    ToriRSChrome_SetHidden(chrome, self->para_tail, 1);
    ToriRSChrome_Separator(chrome, self->new_panel);
    self->button_create = ToriRSChrome_Button(chrome, self->new_panel, "Create and open");
    ToriRSChrome_ButtonSetFill(chrome, self->button_create, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_create, "The editor server makes it, then this window opens it");
    self->button_new_cancel = ToriRSChrome_Button(chrome, self->new_panel, "Cancel");
    ToriRSChrome_ButtonSetFill(chrome, self->button_new_cancel, 1);
    ToriRSChrome_PanelSetVisible(chrome, self->new_panel, 0);
}

void
Editor_Revconfig_Register(struct EditorUi* ui)
{
    struct RevconfigPanel* self;
    struct EditorUiPanel desc;

    assert(ui);

    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->picked_row = -1;
    revconfig_register_open(ui, self);
    revconfig_register_new(ui, self);

    memset(&desc, 0, sizeof(desc));
    desc.name = "revconfig";
    desc.title = NULL;
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = revconfig_tick;
    desc.activate = revconfig_activate;
    desc.destroy = revconfig_destroy;
    Editor_UiAddPanel(ui, &desc);
    Editor_Changes_Register(ui);
}

int
Editor_Revconfig_Open(struct EditorUi* ui)
{
    struct RevconfigPanel* self;

    assert(ui);
    self = revconfig_self(ui);
    if( !self )
    {
        Editor_UiStatus(ui, "Open revconfig refused: this window has no revconfig picker");
        return 0;
    }
    if( !revconfig_host(ui) )
    {
        Editor_UiStatus(ui, "Open revconfig refused: this window's editor server does not list revconfigs");
        return 0;
    }
    revconfig_new_close(ui, self);
    self->picked_row = -1;
    self->states_known = 0;
    self->shown_count = 0;
    ToriRSChrome_SetText(ui->chrome, self->input_find, "");
    self->find_last[0] = '\0';
    ToriRSChrome_VListSetCount(ui->chrome, self->list, 0);
    revconfig_ask_states(ui, self);
    revconfig_labels(ui, self);
    revconfig_detail(ui, self);
    self->shown = 1;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 1);
    ToriRSChrome_FocusWidget(ui->chrome, self->input_find, 0);
    return 1;
}

int
Editor_Revconfig_Swap(
    struct EditorUi* ui,
    const char* name)
{
    struct EditorUiGuard guard;
    char why[160];

    assert(ui);
    assert(name);
    /* Only the shape: whether it EXISTS is the server's list's, and the new
     * session refuses a revconfig the tree does not have. */
    if( !Editor_AllocWorldNameCheck(name, why, sizeof(why)) && !Editor_AllocIsLabelledRevision(name) )
    {
        Editor_UiStatus(ui, "Open revconfig refused: \"%.48s\" is not a revconfig name (%.80s)", name, why);
        return 0;
    }
    if( ui->revconfig.known && strcmp(name, ui->revconfig.name) == 0 )
    {
        Editor_UiStatus(ui, "%.40s is the revconfig this session has open", name);
        return 0;
    }
    if( !ui->hooks.open_revconfig )
    {
        Editor_UiStatus(ui, "Open revconfig refused: this window cannot start another session");
        return 0;
    }
    memset(&guard, 0, sizeof(guard));
    guard.action = EDITOR_UI_GUARD_OPEN_REVCONFIG;
    snprintf(guard.revconfig, sizeof(guard.revconfig), "%s", name);
    return Editor_UiGuarded(ui, &guard) || ui->guard.action == EDITOR_UI_GUARD_OPEN_REVCONFIG;
}

/** `text` into `out` as a JSON string's contents: `"` and `\` escaped. */
static void
revconfig_json_escape(
    const char* text,
    char* out,
    size_t out_size)
{
    size_t at = 0;

    assert(out_size > 0);
    for( const char* c = text; *c && at + 2 < out_size; c++ )
    {
        if( *c == '"' || *c == '\\' )
            out[at++] = '\\';
        out[at++] = *c;
    }
    out[at] = '\0';
}

int
Editor_Revconfig_LaunchJson(
    const struct EditorUi* ui,
    char* out,
    size_t out_size)
{
    const struct EditorUiRevconfig* revconfig;
    char root[EDITOR_UI_REVCONFIG_CONTENT_MAX * 2];
    char token[160];

    assert(ui);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    revconfig = &ui->revconfig;
    if( !revconfig->known || revconfig->debug_port <= 0 )
        return 0;
    revconfig_json_escape(revconfig->content, root, sizeof(root));
    revconfig_json_escape(revconfig->debug_token, token, sizeof(token));
    snprintf(out, out_size,
        "{ \"type\": \"torirs\", \"request\": \"attach\", \"name\": \"ToriRS %s\", \"host\": \"127.0.0.1\", "
        "\"port\": %d, \"token\": \"%s\", \"localRoot\": \"%s\" }",
        revconfig->name, revconfig->debug_port, token, root);
    return 1;
}

int
Editor_Revconfig_CopyLaunchJson(struct EditorUi* ui)
{
    char snippet[EDITOR_UI_REVCONFIG_CONTENT_MAX * 2 + 512];

    assert(ui);
    if( !Editor_Revconfig_LaunchJson(ui, snippet, sizeof(snippet)) )
    {
        Editor_UiStatus(ui, "Copy launch.json snippet refused: this session runs no game server with a debugger");
        return 0;
    }
    if( !PlatformClipboard_SetText(snippet) )
    {
        Editor_UiStatus(ui, "Copy refused: the system clipboard did not take the snippet (it is in the Console)");
        Editor_UiLog(ui, "%s", snippet);
        return 0;
    }
    Editor_UiStatus(ui, "Copied the launch.json snippet for 127.0.0.1:%d", ui->revconfig.debug_port);
    return 1;
}
