/*
 * Changes (File > Changes...; design "What replaces lanes": "A Changes panel
 * shows git status over those paths in both repositories; Discard restores
 * selected files"): what the open revconfig has changed against git HEAD.
 *
 * The editor server reads it (REQ_REVCONFIG_CHANGES runs `git status` over the
 * revconfig's own folders in the content tree and over revconfig/<name>/ in
 * this repository) and the panel lists it grouped by kind -- maps, spawns,
 * configs, scripts, pack, other -- each row with what git says (added,
 * modified, deleted, new) and "not submitted" when it was saved after the
 * newest pair was built. A row opens: a map square in the World view, any
 * other file in the user's editor. Discard puts the picked file back as HEAD
 * has it, after a second press that names the file (it cannot be undone);
 * the server refuses while any document holds unsaved edits.
 *
 * There is no commit or push here: the editor runs no git write.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor_host.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_revconfig.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHANGES_LIST_ROWS 14
#define CHANGES_POLL_MS 300

/** A list row: a group's header (file CHANGES_LINE_HEADER), the generated
 *  files of a world's pack/<world>/ folded into one row
 *  (CHANGES_LINE_GENERATED), or a file (an index into rows). */
struct ChangesLine
{
    int group;
    int file;
};
#define CHANGES_LINE_HEADER (-1)
#define CHANGES_LINE_GENERATED (-2)

struct ChangesPanel
{
    int panel;
    int label_head;
    int button_refresh;
    int list;
    int para_detail;
    int button_open;
    int button_discard;
    int para_note;
    int shown;
    uint32_t ticket;
    uint64_t asked_ms;
    uint32_t discard_ticket;
    struct ToriRSMapEdRcChanges* changes;
    struct ChangesLine lines[TORIRSMAPED_RC_CHANGES_MAX + TORIRSMAPED_RC_GROUP_COUNT];
    int line_count;
    int picked;
    /** Discard was pressed once for this file (the second press does it). */
    char discard_armed[TORIRSMAPED_RC_PATH_MAX];
    /** The generated pack/<world>/ files are listed one by one (their row
     *  was opened); folded into one row otherwise. */
    int generated_open;
};

/** A file a pair build writes (pack/<world>/ in the content tree, all but
 *  the pack revconfig a person edits): dozens change on every Submit, so
 *  they are one row until it is opened. */
static int
changes_generated(const struct ToriRSMapEdRcChange* row)
{
    const char* base = strrchr(row->path, '/');
    return row->repo != TORIRSMAPED_RC_REPO_MAIN && strncmp(row->path, "pack/", 5) == 0 && base
           && strncmp(base + 1, "pack_revconfig_", 15) != 0;
}

static struct ChangesPanel*
changes_self(struct EditorUi* ui)
{
    struct EditorUiPanel* module = Editor_UiFindPanel(ui, "changes");
    return module ? module->self : NULL;
}

static uint64_t
changes_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static struct EditorHost*
changes_host(struct EditorUi* ui)
{
    if( !ui->editor || !ui->editor->host_open || !Editor_HostIsMapEd(&ui->editor->host) )
        return NULL;
    if( !(Editor_HostMapEdCapabilities(&ui->editor->host) & TORIRSMAPED_CAP_REVCONFIG_MANAGE) )
        return NULL;
    return &ui->editor->host;
}

static const char*
changes_code_text(const char* code)
{
    /* The editor server's lists check (Editor_HostListsCheck): what git
     * cannot say. */
    if( code[0] == '!' )
        return code[1] == 'G' ? "listed, gone" : "in no revconfig";
    if( code[0] == '?' )
        return "new";
    if( code[0] == 'D' || code[1] == 'D' )
        return "deleted";
    if( code[0] == 'A' )
        return "added";
    if( code[0] == 'M' || code[1] == 'M' )
        return "modified";
    return code;
}

static int
changes_row_compare(
    const void* a,
    const void* b)
{
    const struct ToriRSMapEdRcChange* x = a;
    const struct ToriRSMapEdRcChange* y = b;
    if( x->group != y->group )
        return x->group < y->group ? -1 : 1;
    if( x->repo != y->repo )
        return x->repo < y->repo ? -1 : 1;
    return strcmp(x->path, y->path);
}

/** The list: each group that has files, a header then its files. */
static void
changes_lay_out(
    struct EditorUi* ui,
    struct ChangesPanel* self)
{
    struct ToriRSMapEdRcChanges* changes = self->changes;
    int at = 0;

    qsort(changes->rows, changes->count, sizeof(changes->rows[0]), changes_row_compare);
    for( uint32_t g = 0; g < TORIRSMAPED_RC_GROUP_COUNT; g++ )
    {
        int header = -1;
        int folded = 0;
        for( uint32_t i = 0; i < changes->count; i++ )
        {
            if( changes->rows[i].group != g )
                continue;
            if( header < 0 )
            {
                header = at;
                self->lines[at].group = (int)g;
                self->lines[at].file = CHANGES_LINE_HEADER;
                at++;
            }
            if( changes_generated(&changes->rows[i]) && !self->generated_open )
            {
                /* One row for all of them, where the first was. */
                if( !folded )
                {
                    self->lines[at].group = (int)g;
                    self->lines[at].file = CHANGES_LINE_GENERATED;
                    at++;
                }
                folded = 1;
                continue;
            }
            self->lines[at].group = (int)g;
            self->lines[at].file = (int)i;
            at++;
        }
    }
    self->line_count = at;
    self->picked = -1;
    self->discard_armed[0] = '\0';
    ToriRSChrome_VListSetCount(ui->chrome, self->list, self->line_count);
    ToriRSChrome_VListSetSelected(ui->chrome, self->list, -1);
}

static void
changes_line_text(
    const struct ChangesPanel* self,
    int line,
    char* out,
    size_t out_size)
{
    const struct ChangesLine* l = &self->lines[line];

    if( l->file == CHANGES_LINE_GENERATED )
    {
        int n = 0;
        int unsubmitted = 0;
        for( uint32_t i = 0; i < self->changes->count; i++ )
            if( changes_generated(&self->changes->rows[i]) )
            {
                n++;
                unsubmitted |= self->changes->rows[i].unsubmitted != 0;
            }
        snprintf(out, out_size,
            TORIRS_CHROME_CELL_NO_SPRITE TORIRS_CHROME_CELL_SEP_STR "   pack/%s/ (generated)" TORIRS_CHROME_CELL_SEP_STR
                                         "%d file%s a pair build wrote%s; open to list them"
                                         TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR
                                         TORIRS_CHROME_CELL_SEP_STR "%c",
            self->changes->world, n, n == 1 ? "" : "s", unsubmitted ? ", not submitted" : "", ' ');
        return;
    }
    if( l->file < 0 )
    {
        int n = 0;
        for( uint32_t i = 0; i < self->changes->count; i++ )
            n += self->changes->rows[i].group == (uint32_t)l->group;
        snprintf(out, out_size,
            TORIRS_CHROME_CELL_NO_SPRITE TORIRS_CHROME_CELL_SEP_STR "%s" TORIRS_CHROME_CELL_SEP_STR "%d file%s"
                                         TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR "*",
            ToriRSMapEdRc_GroupName((uint32_t)l->group), n, n == 1 ? "" : "s");
        return;
    }
    {
        const struct ToriRSMapEdRcChange* row = &self->changes->rows[l->file];
        snprintf(out, out_size,
            TORIRS_CHROME_CELL_NO_SPRITE TORIRS_CHROME_CELL_SEP_STR "   %s" TORIRS_CHROME_CELL_SEP_STR "%s%s%s"
                                         TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR "%c",
            row->path, changes_code_text(row->code), row->repo == TORIRSMAPED_RC_REPO_MAIN ? ", this repository" : "",
            row->unsubmitted ? ", not submitted" : "", ' ');
    }
}

static const struct ToriRSMapEdRcChange*
changes_picked(const struct ChangesPanel* self)
{
    if( self->picked < 0 || self->picked >= self->line_count || self->lines[self->picked].file < 0 )
        return NULL;
    return &self->changes->rows[self->lines[self->picked].file];
}

/** "maps/torirs/m50_50.jm2" -> 50, 50: a square of a maps/ folder. */
static int
changes_square(
    const char* path,
    int* map_x,
    int* map_z)
{
    const char* base = strrchr(path, '/');
    if( strncmp(path, "maps/", 5) != 0 || !base )
        return 0;
    return sscanf(base + 1, "m%d_%d", map_x, map_z) == 2;
}

static void
changes_texts(
    struct EditorUi* ui,
    struct ChangesPanel* self)
{
    char line[TORIRS_CHROME_INPUT_MAX];
    const struct ToriRSMapEdRcChanges* changes = self->changes;
    const struct ToriRSMapEdRcChange* row = changes_picked(self);
    int unsubmitted = 0;

    for( uint32_t i = 0; i < changes->count; i++ )
        unsubmitted += changes->rows[i].unsubmitted != 0;
    if( changes->state == TORIRSMAPED_RC_CHANGES_READY )
    {
        char when[32];
        time_t const t = (time_t)changes->read_unix;
        struct tm local;
#ifdef _WIN32
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        strftime(when, sizeof(when), "%H:%M:%S", &local);
        snprintf(line, sizeof(line), "%s: %u changed vs HEAD, %d not submitted (%s)", changes->world,
            (unsigned)changes->count, unsubmitted, when);
    }
    else if( changes->state == TORIRSMAPED_RC_CHANGES_COMPUTING )
        snprintf(line, sizeof(line), "%s: reading git status...", changes->world[0] ? changes->world : "?");
    else
        snprintf(line, sizeof(line), "Changes: not available");
    ToriRSChrome_SetText(ui->chrome, self->label_head, line);
    if( changes->state == TORIRSMAPED_RC_CHANGES_UNAVAILABLE )
        snprintf(line, sizeof(line), "%s", changes->note);
    else if( changes->more )
        snprintf(line, sizeof(line), "%u more file(s) not listed. %s", (unsigned)changes->more, changes->note);
    else if( changes->state == TORIRSMAPED_RC_CHANGES_READY && changes->count == 0 )
        snprintf(line, sizeof(line), "Nothing in %s's folders differs from git HEAD. %s", changes->world, changes->note);
    else
        snprintf(line, sizeof(line), "%s", changes->note);
    ToriRSChrome_SetText(ui->chrome, self->para_note, line);
    ToriRSChrome_SetHidden(ui->chrome, self->para_note, line[0] == '\0');

    if( !row )
        snprintf(line, sizeof(line), "Pick a file: Open shows it, Discard puts HEAD's copy back.");
    else
    {
        int x;
        int z;
        snprintf(line, sizeof(line), "%s%s: %s%s.", row->repo == TORIRSMAPED_RC_REPO_MAIN ? "" : "OSRS-Content/osrs-content/",
            row->path, changes_code_text(row->code),
            row->unsubmitted ? ", saved after the last Submit" : ", in the running world");
        ToriRSChrome_SetText(ui->chrome, self->button_open,
            changes_square(row->path, &x, &z) ? "Open the square" : "Open in my editor");
    }
    ToriRSChrome_SetText(ui->chrome, self->para_detail, line);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_open, !row || strcmp(changes_code_text(row->code), "deleted") == 0);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_discard, !row || !ui->revconfig.writable);
    if( row && strcmp(self->discard_armed, row->path) == 0 )
        ToriRSChrome_SetText(ui->chrome, self->button_discard, "Press again: put HEAD's copy back (no undo)");
    else
        ToriRSChrome_SetText(ui->chrome, self->button_discard, "Discard this file's changes...");
}

static void
changes_ask(
    struct EditorUi* ui,
    struct ChangesPanel* self,
    int refresh)
{
    struct EditorHost* host = changes_host(ui);
    struct ToriRSMapEdBuf payload;

    if( !host || self->ticket )
        return;
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, (uint32_t)refresh);
    self->ticket = Editor_HostMapEdRequestBegin(host, TORIRSMAPED_REQ_REVCONFIG_CHANGES, ToriRSMapEd_BufPeek(&payload),
        (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
    ToriRSMapEd_BufFree(&payload);
    self->asked_ms = changes_now_ms();
}

static void
changes_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct ChangesPanel* self = opaque;
    struct EditorHost* host = changes_host(ui);
    const uint8_t* body;
    uint32_t length;
    int first;
    int count;

    if( !self->shown )
        return;
    if( !ui->chrome->panels[self->panel].visible )
    {
        self->shown = 0;
        return;
    }
    if( host && self->ticket )
    {
        enum EditorHost_RequestState const state = Editor_HostMapEdRequestPoll(host, self->ticket, &body, &length);
        if( state != EDITOR_HOST_REQUEST_PENDING )
        {
            if( state == EDITOR_HOST_REQUEST_DONE )
            {
                uint32_t const was = self->changes->state;
                if( !ToriRSMapEdRc_GetChanges(body, length, self->changes) )
                    Editor_UiLog(ui, "editor: dropping a malformed FACT_REVCONFIG_CHANGES");
                else if( self->changes->state == TORIRSMAPED_RC_CHANGES_READY || was != self->changes->state )
                    changes_lay_out(ui, self);
            }
            Editor_HostMapEdRequestRelease(host, self->ticket);
            self->ticket = 0;
        }
    }
    if( host && self->discard_ticket )
    {
        enum EditorHost_RequestState const state =
            Editor_HostMapEdRequestPoll(host, self->discard_ticket, &body, &length);
        if( state != EDITOR_HOST_REQUEST_PENDING )
        {
            struct ToriRSMapEdRcDiscard discard;
            if( state == EDITOR_HOST_REQUEST_DONE && ToriRSMapEdRc_GetDiscard(body, length, &discard) )
                Editor_UiStatus(ui, "Discard: %.150s", discard.reason);
            Editor_HostMapEdRequestRelease(host, self->discard_ticket);
            self->discard_ticket = 0;
            changes_ask(ui, self, 1);
        }
    }
    if( self->changes->state == TORIRSMAPED_RC_CHANGES_COMPUTING && !self->ticket
        && changes_now_ms() - self->asked_ms >= CHANGES_POLL_MS )
        changes_ask(ui, self, 0);
    {
        int const picked = ToriRSChrome_VListSelected(ui->chrome, self->list);
        if( picked != self->picked )
        {
            self->picked = picked;
            self->discard_armed[0] = '\0';
        }
    }
    changes_texts(ui, self);
    if( !ToriRSChrome_VListWindow(ui->chrome, self->list, &first, &count) )
        return;
    for( int r = first; r < first + count && r < self->line_count; r++ )
    {
        char text[TORIRS_CHROME_INPUT_MAX];
        changes_line_text(self, r, text, sizeof(text));
        ToriRSChrome_VListSetRow(ui->chrome, self->list, r, text);
    }
}

static void
changes_open(
    struct EditorUi* ui,
    struct ChangesPanel* self)
{
    const struct ToriRSMapEdRcChange* row = changes_picked(self);
    char path[EDITOR_UI_REVCONFIG_CONTENT_MAX + TORIRSMAPED_RC_PATH_MAX + 8];
    char cmdline[1024];
    int x;
    int z;

    if( !row )
        return;
    if( row->repo == TORIRSMAPED_RC_REPO_CONTENT && changes_square(row->path, &x, &z) )
    {
        Editor_UiOpenSquare(ui, x, z, NULL, -1, 1);
        Editor_UiStatus(ui, "Opened square m%d_%d (%s)", x, z, changes_code_text(row->code));
        return;
    }
    if( row->repo == TORIRSMAPED_RC_REPO_MAIN )
    {
        /* The repository's files are beside the content tree's checkout:
         * <repo>/OSRS-Content/osrs-content is the usual tree, but an agent's
         * is elsewhere, so the path is given as the server spells it. */
        snprintf(path, sizeof(path), "%s", row->path);
        Editor_UiStatus(ui, "%.200s is in this repository (revconfig/): open it from there", row->path);
        return;
    }
    snprintf(path, sizeof(path), "%s/%s", ui->revconfig.content, row->path);
    cmdline[0] = '\0';
    if( Editor_HostLocalOpenInEditor(path, 1, cmdline, sizeof(cmdline)) == EDITOR_HOST_OK )
        Editor_UiStatus(ui, "Opened %.200s in your editor", row->path);
    else
        Editor_UiStatus(ui, "Open refused for %.200s (no editor command: it is %.200s)", row->path, path);
    if( cmdline[0] )
        Editor_UiLog(ui, "editor: changes: %s", cmdline);
}

static void
changes_discard(
    struct EditorUi* ui,
    struct ChangesPanel* self)
{
    const struct ToriRSMapEdRcChange* row = changes_picked(self);
    struct EditorHost* host = changes_host(ui);
    struct ToriRSMapEdBuf payload;

    if( !row || !host || self->discard_ticket )
        return;
    if( strcmp(self->discard_armed, row->path) != 0 )
    {
        /* The first press only names what the second will do. */
        snprintf(self->discard_armed, sizeof(self->discard_armed), "%s", row->path);
        Editor_UiStatus(ui, "Discard %.200s? Press again to put git HEAD's copy back", row->path);
        return;
    }
    self->discard_armed[0] = '\0';
    memset(&payload, 0, sizeof(payload));
    ToriRSMapEd_PutU32(&payload, row->repo);
    ToriRSMapEd_PutString(&payload, row->path);
    self->discard_ticket = Editor_HostMapEdRequestBegin(host, TORIRSMAPED_REQ_REVCONFIG_DISCARD,
        ToriRSMapEd_BufPeek(&payload), (uint32_t)ToriRSMapEd_BufAvailable(&payload), 0);
    ToriRSMapEd_BufFree(&payload);
}

static int
changes_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct ChangesPanel* self = opaque;

    if( widget == self->button_refresh )
    {
        changes_ask(ui, self, 1);
        return 1;
    }
    if( widget == self->list )
    {
        int const line = ToriRSChrome_VListSelected(ui->chrome, self->list);
        /* The folded generated files: activating the row lists them. */
        if( line >= 0 && line < self->line_count && self->lines[line].file == CHANGES_LINE_GENERATED )
        {
            self->generated_open = 1;
            changes_lay_out(ui, self);
            return 1;
        }
        /* A second activation of the picked row opens it. */
        if( line == self->picked && changes_picked(self) )
            changes_open(ui, self);
        self->picked = line;
        return 1;
    }
    if( widget == self->button_open )
    {
        changes_open(ui, self);
        return 1;
    }
    if( widget == self->button_discard )
    {
        changes_discard(ui, self);
        return 1;
    }
    return widget == self->label_head || widget == self->para_detail || widget == self->para_note;
}

static void
changes_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    struct ChangesPanel* self = opaque;
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), self->changes);
    ToriMem_Free(ToriMem_Editor(), self);
}

void
Editor_Changes_Register(struct EditorUi* ui)
{
    struct ChangesPanel* self;
    struct EditorUiPanel desc;
    struct ToriRSChrome* chrome;

    assert(ui);
    chrome = ui->chrome;
    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->changes = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self->changes));
    assert(self->changes);
    self->picked = -1;
    self->panel = ToriRSChrome_PanelAdd(chrome, TORIRS_CHROME_PANEL_WINDOW, edp_px(ui, 300), edp_px(ui, 60),
        edp_px(ui, 580), "Changes");
    assert(self->panel >= 0);
    self->label_head = ToriRSChrome_Label(chrome, self->panel, "");
    self->button_refresh = ToriRSChrome_Button(chrome, self->panel, "Refresh");
    ToriRSChrome_ButtonSetFill(chrome, self->button_refresh, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_refresh, "Read git status again");
    self->list = ToriRSChrome_VListCells(chrome, self->panel,
        TORIRS_CHROME_CELL_NO_SPRITE TORIRS_CHROME_CELL_SEP_STR "File" TORIRS_CHROME_CELL_SEP_STR "change",
        CHANGES_LIST_ROWS, 0);
    assert(self->list >= 0);
    self->para_note = ToriRSChrome_Paragraph(chrome, self->panel, "");
    self->para_detail = ToriRSChrome_Paragraph(chrome, self->panel, "");
    self->button_open = ToriRSChrome_Button(chrome, self->panel, "Open in my editor");
    ToriRSChrome_ButtonSetFill(chrome, self->button_open, 1);
    self->button_discard = ToriRSChrome_Button(chrome, self->panel, "Discard this file's changes...");
    ToriRSChrome_ButtonSetFill(chrome, self->button_discard, 1);
    ToriRSChrome_SetTooltip(chrome, self->button_discard, "Put git HEAD's copy back; a new file is removed");
    ToriRSChrome_PanelSetVisible(chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "changes";
    desc.title = NULL;
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = changes_tick;
    desc.activate = changes_activate;
    desc.destroy = changes_destroy;
    Editor_UiAddPanel(ui, &desc);
}

int
Editor_Changes_Show(struct EditorUi* ui)
{
    struct ChangesPanel* self = changes_self(ui);

    assert(ui);
    if( !self )
        return 0;
    if( !changes_host(ui) )
    {
        Editor_UiStatus(ui, "Changes refused: this window's editor server does not read git status");
        return 0;
    }
    self->shown = 1;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 1);
    ToriRSChrome_PanelRaise(ui->chrome, self->panel);
    changes_ask(ui, self, 1);
    return 1;
}

int
Editor_Changes_Snapshot(
    struct EditorUi* ui,
    struct ToriRSMapEdRcChanges* out)
{
    struct ChangesPanel* self = changes_self(ui);

    assert(out);
    if( !self )
        return 0;
    *out = *self->changes;
    return 1;
}
