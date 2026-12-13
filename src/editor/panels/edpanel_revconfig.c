/*
 * Open revconfig (File > Open revconfig..., action file.open_revconfig): a
 * modal listing the revconfigs the editor server's tree holds
 * (REQ_REVCONFIG_LIST, asked when it opens; never waited for), the one this
 * session serves marked, each with its revision and whether it is the
 * revconfig's own ("own") or a labelled revision whose client side opens
 * read-only. Picking another and pressing Open (or activating the picked row
 * again) swaps the session: unsaved documents go through the save guard
 * first (EDITOR_UI_GUARD_OPEN_REVCONFIG: Save, Don't save or Cancel), then
 * the window's open_revconfig hook ends this session and starts the editor
 * on the new one (the App's: editor_server_child.h).
 *
 * The same modal carries the session's debugger: "Debugger 127.0.0.1:<port>"
 * and Copy launch.json snippet (action file.copy_launch_json), the VS Code
 * attach configuration for this session's game server with its token.
 */

#include "edpanel_common.h"
#include "edpanels.h"
#include "editor/editor_alloc.h"
#include "editor/editor_host.h"
#include "mem/torirs_mem.h"
#include "platform/platform_clipboard.h"
#include "torirsmaped/torirs_maped.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define REVCONFIG_LIST_ROWS 6

struct RevconfigPanel
{
    int panel;
    int label_current;
    int label_debug;
    int list;
    int button_open;
    int button_copy;
    int button_cancel;
    int shown;
    /** An answer is owed (Editor_HostMapEdRevconfigsAsk sent). */
    int asked;
    struct EditorHost_RevconfigList rows;
    int picked_row;
};

static struct RevconfigPanel*
revconfig_self(struct EditorUi* ui)
{
    struct EditorUiPanel* module = Editor_UiFindPanel(ui, "revconfig");
    return module ? module->self : NULL;
}

/** 1 when `name` could name a revconfig: lowercase letters, digits and '_',
 *  starting with a letter (tools/revconfig_new.py's rule, its length too). */
static int
revconfig_name_ok(const char* name)
{
    size_t const length = strlen(name);

    if( length < 2 || length > 40 || name[0] < 'a' || name[0] > 'z' )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        char const c = name[i];
        if( !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') )
            return 0;
    }
    return 1;
}

static void
revconfig_row_text(
    const struct EditorUi* ui,
    const struct EditorHost_Revconfig* row,
    char* out,
    size_t out_size)
{
    int const current = ui->revconfig.known && strcmp(row->name, ui->revconfig.name) == 0;

    snprintf(out, out_size, "%s%.40s | %.24s | %s", current ? "* " : "", row->name,
        row->revision[0] ? row->revision : "?",
        row->kind == EDITOR_ALLOC_WORLD_FROZEN ? "labelled revision (read-only client side)" : "own");
}

static void
revconfig_labels(
    struct EditorUi* ui,
    struct RevconfigPanel* self)
{
    char line[TORIRS_CHROME_LABEL_MAX];
    const struct EditorUiRevconfig* revconfig = &ui->revconfig;

    if( revconfig->known && revconfig->name[0] )
        snprintf(line, sizeof(line), "Open: %.40s%s", revconfig->name,
            revconfig->read_only || !revconfig->writable ? " (read-only)" : "");
    else
        snprintf(line, sizeof(line), "Open: (the server has not said)");
    ToriRSChrome_SetText(ui->chrome, self->label_current, line);
    if( revconfig->debug_port > 0 )
        snprintf(line, sizeof(line), "Debugger 127.0.0.1:%d", revconfig->debug_port);
    else
        snprintf(line, sizeof(line), "Debugger: none (this session runs no game server)");
    ToriRSChrome_SetText(ui->chrome, self->label_debug, line);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_copy, revconfig->debug_port <= 0);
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
revconfig_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct RevconfigPanel* self = opaque;
    int first;
    int shown;

    if( !self->shown )
        return;
    if( !ui->chrome->panels[self->panel].visible )
    {
        /* Escape or the close box: Cancel. */
        self->shown = 0;
        return;
    }
    if( self->asked && ui->editor && Editor_HostIsMapEd(&ui->editor->host)
        && Editor_HostMapEdRevconfigsTake(&ui->editor->host, &self->rows) )
    {
        self->asked = 0;
        self->picked_row = -1;
        ToriRSChrome_VListSetCount(ui->chrome, self->list, self->rows.count);
    }
    revconfig_labels(ui, self);
    if( !ToriRSChrome_VListWindow(ui->chrome, self->list, &first, &shown) )
        return;
    for( int r = first; r < first + shown && r < self->rows.count; r++ )
    {
        char text[TORIRS_CHROME_LABEL_MAX];
        revconfig_row_text(ui, &self->rows.rows[r], text, sizeof(text));
        ToriRSChrome_VListSetRow(ui->chrome, self->list, r, text);
    }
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
        if( row < 0 || row >= self->rows.count )
            return 1;
        /* A second activation of the picked row (Enter, a double-click)
         * opens it; the first picks it. */
        if( row == self->picked_row )
        {
            if( Editor_Revconfig_Swap(ui, self->rows.rows[row].name) )
                revconfig_close(ui, self);
        }
        else
            self->picked_row = row;
        return 1;
    }
    if( widget == self->button_open )
    {
        if( self->picked_row < 0 || self->picked_row >= self->rows.count )
            Editor_UiStatus(ui, "Open revconfig refused: pick one in the list first");
        else if( Editor_Revconfig_Swap(ui, self->rows.rows[self->picked_row].name) )
            revconfig_close(ui, self);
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
    return widget == self->label_current || widget == self->label_debug;
}

static void
revconfig_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    (void)ui;
    ToriMem_Free(ToriMem_Editor(), opaque);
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
    self->panel = ToriRSChrome_ModalAdd(ui->chrome, "Open revconfig", edp_px(ui, 320));
    assert(self->panel >= 0);
    self->label_current = ToriRSChrome_Label(ui->chrome, self->panel, "");
    self->list = ToriRSChrome_VList(ui->chrome, self->panel, "Revconfigs", REVCONFIG_LIST_ROWS, 0);
    assert(self->list >= 0);
    self->button_open = ToriRSChrome_Button(ui->chrome, self->panel, "Open");
    ToriRSChrome_SetTooltip(ui->chrome, self->button_open,
        "End this session; open the picked revconfig");
    ToriRSChrome_Separator(ui->chrome, self->panel);
    self->label_debug = ToriRSChrome_Label(ui->chrome, self->panel, "");
    self->button_copy = ToriRSChrome_Button(ui->chrome, self->panel, "Copy launch.json snippet");
    ToriRSChrome_SetTooltip(ui->chrome, self->button_copy, "VS Code: attach to this session's game server");
    self->button_cancel = ToriRSChrome_Button(ui->chrome, self->panel, "Cancel");
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);

    memset(&desc, 0, sizeof(desc));
    desc.name = "revconfig";
    desc.title = NULL;
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = revconfig_tick;
    desc.activate = revconfig_activate;
    desc.destroy = revconfig_destroy;
    Editor_UiAddPanel(ui, &desc);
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
    if( !ui->editor || !ui->editor->host_open || !Editor_HostIsMapEd(&ui->editor->host) )
    {
        Editor_UiStatus(ui, "Open revconfig refused: this window has no editor server to ask");
        return 0;
    }
    memset(&self->rows, 0, sizeof(self->rows));
    self->picked_row = -1;
    ToriRSChrome_VListSetCount(ui->chrome, self->list, 0);
    self->asked = Editor_HostMapEdRevconfigsAsk(&ui->editor->host);
    if( !self->asked )
    {
        Editor_UiStatus(ui, "Open revconfig refused: this editor server does not list revconfigs (an older one)");
        return 0;
    }
    revconfig_labels(ui, self);
    self->shown = 1;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 1);
    return 1;
}

int
Editor_Revconfig_Swap(
    struct EditorUi* ui,
    const char* name)
{
    struct EditorUiGuard guard;

    assert(ui);
    assert(name);
    if( !revconfig_name_ok(name) )
    {
        Editor_UiStatus(ui, "Open revconfig refused: \"%.48s\" is not a revconfig name", name);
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
