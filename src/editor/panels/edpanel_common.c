#include "edpanel_common.h"

#include "edpanel_ops.h"
#include "editor/editor_alloc.h"
#include "editor/editor_cfg.h"
#include "editor/editor_host.h"
#include "editor/editor_records.h"
#include "editor/editor_worldfile.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_catalog.h"
#include "log/torirs_log.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct Editor_Cmd* g_scratch;

struct Editor_Cmd*
edp_scratch(int* out_capacity)
{
    assert(out_capacity);
    /* One allocation for the session: the largest single action is a
     * rectangle of EDITOR_RECT_TILES_MAX tiles, and a brush is smaller. */
    if( !g_scratch )
    {
        g_scratch = ToriMem_Calloc(ToriMem_Editor(), EDITOR_RECT_TILES_MAX, sizeof(*g_scratch));
        assert(g_scratch);
    }
    *out_capacity = EDITOR_RECT_TILES_MAX;
    return g_scratch;
}

void
edp_scratch_free(void)
{
    ToriMem_Free(ToriMem_Editor(), g_scratch);
    g_scratch = NULL;
}

int
edp_apply(
    struct EditorUi* ui,
    const struct Editor_Cmd* commands,
    int count,
    const char* what)
{
    int applied = 0;

    assert(ui);
    assert(commands || count == 0);
    assert(what);

    if( count <= 0 )
        return 0;
    if( !ui->editor )
    {
        Editor_UiLog(ui, "editor: %s needs an editor session", what);
        return 0;
    }
    /* A read-only window (a read-only session, or another editor holds the
     * revconfig) looks, and does not edit: an edit here could never be
     * saved, and "Placed npc ... Ctrl+Z undoes it" read as done while the
     * window's Save wrote nothing (2026-11-12). */
    if( !ui->editor->writable )
    {
        Editor_UiStatus(ui, "%s refused: this window is read-only (%s)", what,
            ui->editor->read_only_reason[0] ? ui->editor->read_only_reason : "the editor server cannot save");
        return 0;
    }
    if( !ui->tools.stroke_open )
    {
        Editor_StrokeBegin(ui->editor);
        Editor_HistoryName(ui->editor, what);
    }
    for( int i = 0; i < count; i++ )
        applied += Editor_Apply(ui->editor, &commands[i]) ? 1 : 0;
    if( !ui->tools.stroke_open )
        Editor_StrokeEnd(ui->editor);
    if( applied < count )
        Editor_UiLog(ui, "editor: %s: the authority refused %d of %d edits", what, count - applied, count);
    /* A spawn PLACED (the Place click in the world, the Spawns panel's
     * Place, the builders: all submit as "place spawn") is shown in the
     * world (S1, 2026-11-09). By the action's name, so an edit form's move,
     * which is also a delete and an add, is not taken for a placement. */
    if( applied > 0 && strcmp(what, "place spawn") == 0 )
        edp_spawns_note_added(ui, commands, count);
    return applied;
}

void
edp_note_frozen_unsaved(struct EditorUi* ui)
{
    char label[64];
    int unsaved = 0;

    assert(ui);
    if( !ui->editor || !ui->revconfig.known )
        return;
    for( int i = 0; i < ui->editor->doc.square_count; i++ )
    {
        struct Editor_DocHandle handle = { EDITOR_DOC_SQUARE, &ui->editor->doc.squares[i], NULL, NULL };
        if( handle.square->loaded && Editor_DocHandleDirty(&handle) )
            unsaved++;
    }
    for( int i = 0; i < ui->editor->doc.text_count; i++ )
    {
        const struct Editor_TextDoc* text = ui->editor->doc.texts[i];
        if( text->loaded && text->dirty
            && (text->kind == EDITOR_DOC_IFACE
                || (text->kind == EDITOR_DOC_CFG && (!strchr(text->key, '@') || strstr(text->key, "@world:")))) )
            unsaved++;
    }
    /* The world as the editor server said it (Editor_AllocAdoptWorld), or as
     * an embedded server found it: no tree is read here. */
    if( unsaved == 0 || Editor_AllocActiveWorldKind() != EDITOR_ALLOC_WORLD_FROZEN )
        return;
    snprintf(label, sizeof(label), "%s", Editor_AllocPackRevconfigLabel());
    /* Whole inside EDITOR_UI_CONSOLE_LINE_MAX. */
    Editor_UiLog(ui,
        "editor: %d not saved: %.20s matches its cache (squares, interfaces, client fields); edit them in the "
        "torirs world, manifest_torirs_mapeditor.ini",
        unsaved, label[0] ? label : "this revision");
}

void
edp_save_all(
    struct EditorUi* ui,
    void (*done)(struct EditorUi* ui, int saved))
{
    assert(ui);
    if( !ui->editor )
    {
        Editor_UiLog(ui, "editor: read-only session, nothing saved");
        return;
    }
    if( ui->save.running )
    {
        Editor_UiLog(ui, "editor: a save is already running");
        return;
    }
    ui->save.tables_stale = edp_tables_dirty(ui);
    ui->save.done = done;
    if( !Editor_SaveAllBegin(ui->editor) )
    {
        Editor_UiLog(ui, "editor: nothing saved: the editor server does not answer");
        return;
    }
    ui->save.running = 1;
    edp_save_all_tick(ui);
    if( ui->save.running )
        Editor_UiStatus(ui, "Saving...");
}

void
edp_save_all_tick(struct EditorUi* ui)
{
    int saved = -1;

    assert(ui);
    if( !ui->save.running || !ui->editor || !Editor_SaveAllTake(ui->editor, &saved) )
        return;
    ui->save.running = 0;
    if( saved < 0 )
        Editor_UiLog(ui, "editor: read-only session, nothing saved");
    else
    {
        Editor_UiLog(ui, "editor: saved %d document(s) as text", saved);
        edp_note_frozen_unsaved(ui);
        if( ui->save.tables_stale && saved > 0 )
            edp_note_tables_stale(ui);
    }
    if( ui->save.done )
        ui->save.done(ui, saved);
}

/** How long an edit may wait for its answer before the status line says so:
 *  a few frames, so a server in its own process answering on the next frame
 *  is never announced. */
#define EDP_EDITS_WAIT_SAY_MS 250

static void
edp_edit_report(
    void* ctx,
    enum Editor_IntentKind kind,
    enum EditorHost_Status status,
    int count)
{
    struct EditorUi* ui = ctx;

    if( kind == EDITOR_INTENT_SAVE )
    {
        if( status != EDITOR_HOST_OK )
            Editor_UiStatus(ui, "A save failed on the editor server (status %d): the document stays unsaved",
                (int)status);
        return;
    }
    if( kind == EDITOR_INTENT_CMD )
    {
        if( status == EDITOR_HOST_OK )
            return;
        if( status == EDITOR_HOST_IO_ERROR )
            Editor_UiStatus(ui, "The editor server did not answer an edit: it may be gone (see the Output console)");
        else
            Editor_UiStatus(ui, "The editor server refused %d edit%s (status %d)", count > 0 ? count : 1,
                count == 1 ? "" : "s", (int)status);
        return;
    }
    if( status != EDITOR_HOST_OK )
        Editor_UiStatus(ui, "%s: the editor server did not answer", kind == EDITOR_INTENT_UNDO ? "Undo" : "Redo");
    else if( count <= 0 )
        Editor_UiStatus(ui, "%s", kind == EDITOR_INTENT_UNDO ? "Nothing to undo" : "Nothing to redo");
    else if( kind == EDITOR_INTENT_UNDO )
        Editor_UiStatus(ui, "Undo: reverted %d edit%s", count, count == 1 ? "" : "s");
    else
        Editor_UiStatus(ui, "Redo: reapplied %d edit%s", count, count == 1 ? "" : "s");
}

void
edp_edits_tick(struct EditorUi* ui)
{
    int waited = 0;
    int pending;

    assert(ui);
    if( !ui->editor )
        return;
    if( ui->editor->edit_report != edp_edit_report || ui->editor->edit_report_ctx != ui )
        Editor_SetEditReport(ui->editor, edp_edit_report, ui);
    if( ui->edits_wait.opening[0] )
    {
        /* An action found its document still on its way (edp_ensure_doc):
         * said after the action's own message, which it supersedes. */
        Editor_UiStatus(ui, "Opening %.64s...%s", ui->edits_wait.opening,
            ui->edits_wait.deferred_key[0] ? " (the action runs when it is in)" : "");
        ui->edits_wait.opening[0] = '\0';
    }
    if( ui->edits_wait.deferred_ask )
    {
        enum EditorHost_Status status = EDITOR_HOST_BUSY;
        int answered;
        if( ui->edits_wait.deferred_ask == 3 )
        {
            /* edp_ensure_settled: this window's edits answered. */
            answered = 1;
            status = Editor_EditsPending(ui->editor, NULL) == 0 ? EDITOR_HOST_OK : EDITOR_HOST_BUSY;
        }
        else if( ui->edits_wait.deferred_ask == 1 )
        {
            const struct EditorHost_CatalogRecord* record = NULL;
            answered = Editor_HostMapEdAskRecord(&ui->editor->host, ui->edits_wait.deferred_ask_kind,
                ui->edits_wait.deferred_ask_id, ui->edits_wait.deferred_ask_text, &status, &record);
        }
        else
        {
            const struct EditorHost_CatalogPage* page = NULL;
            answered = Editor_HostMapEdAskQuery(&ui->editor->host, ui->edits_wait.deferred_ask_kind,
                ui->edits_wait.deferred_ask_text, ui->edits_wait.deferred_ask_flags, ui->edits_wait.deferred_ask_page,
                ui->edits_wait.deferred_ask_page_size, &status, &page);
            /* A page the server is still filling is BUSY for the action too. */
            if( answered && status == EDITOR_HOST_OK && page && (page->page_flags & TORIRSMAPED_CATALOG_PAGE_PARTIAL) )
                status = EDITOR_HOST_BUSY;
        }
        if( answered && status != EDITOR_HOST_BUSY )
        {
            int const widget = ui->edits_wait.deferred_widget_plus1 - 1;
            int const action = ui->edits_wait.deferred_action_plus1 - 1;
            ui->edits_wait.deferred_ask = 0;
            ui->edits_wait.deferred_widget_plus1 = 0;
            ui->edits_wait.deferred_action_plus1 = 0;
            if( widget >= 0 )
                ui->chrome->activated = widget; /* dispatched on the next frame, as a click is */
            else if( action >= 0 && ui->edits_wait.deferred_runner )
                (void)ui->edits_wait.deferred_runner(ui, action);
        }
    }
    if( ui->edits_wait.deferred_key[0] )
    {
        int const opened =
            Editor_OpenDocAsync(ui->editor, (enum Editor_DocKind)ui->edits_wait.deferred_kind, ui->edits_wait.deferred_key);
        if( opened != 0 )
        {
            int const widget = ui->edits_wait.deferred_widget_plus1 - 1;
            int const action = ui->edits_wait.deferred_action_plus1 - 1;
            ui->edits_wait.deferred_key[0] = '\0';
            ui->edits_wait.deferred_widget_plus1 = 0;
            ui->edits_wait.deferred_action_plus1 = 0;
            if( opened < 0 )
                Editor_UiStatus(ui, "The editor server cannot open the document that action needs; it did not run");
            else if( widget >= 0 )
                ui->chrome->activated = widget; /* dispatched on the next frame, as a click is */
            else if( action >= 0 && ui->edits_wait.deferred_runner )
                (void)ui->edits_wait.deferred_runner(ui, action);
        }
    }
    {
        /* Documents on their way (a square of the scene, a record's layer):
         * "Loading m50_50... 3 of 16", once per change of the count. */
        int done = 0;
        int total = 0;
        const char* first = Editor_OpensProgress(ui->editor, &done, &total);
        if( first && (done != ui->edits_wait.loading_done || total != ui->edits_wait.loading_total) )
            Editor_UiStatus(ui, "Loading %.48s... %d of %d", first, done + 1, total);
        else if( !first && ui->edits_wait.loading_total > 0 )
            Editor_UiStatus(ui, "Loaded %d document%s from the editor server", ui->edits_wait.loading_total,
                ui->edits_wait.loading_total == 1 ? "" : "s");
        ui->edits_wait.loading_done = first ? done : 0;
        ui->edits_wait.loading_total = first ? total : 0;
    }
    pending = Editor_EditsPending(ui->editor, &waited);
    if( pending > 0 && waited >= EDP_EDITS_WAIT_SAY_MS && !ui->edits_wait.said )
    {
        ui->edits_wait.said = 1;
        ui->edits_wait.count = pending;
        Editor_UiStatus(ui, "Waiting for the editor server: %d edit%s not applied yet; keep working, they apply in "
                            "order",
            pending, pending == 1 ? "" : "s");
    }
    else if( pending == 0 && ui->edits_wait.said )
    {
        ui->edits_wait.said = 0;
        Editor_UiStatus(ui, "The editor server caught up: every edit is applied");
    }
}

int
edp_tables_dirty(struct EditorUi* ui)
{
    assert(ui);
    if( !ui->editor || !Editor_AllocPackRevconfig()[0] )
        return 0;
    for( int i = 0; i < ui->editor->doc.text_count; i++ )
    {
        const struct Editor_TextDoc* text = ui->editor->doc.texts[i];
        size_t const length = strlen(text->key);
        int const names = length > 6 && strcmp(text->key + length - 6, ".names") == 0
                          && (strncmp(text->key, "pack:", 5) == 0 || strncmp(text->key, "configs:", 8) == 0);

        if( !text->loaded || !text->dirty )
            continue;
        /* A name table, or on a world a record (its world copy pins it). */
        if( (text->kind == EDITOR_DOC_TEXT && names)
            || (text->kind == EDITOR_DOC_CFG && Editor_AllocActiveWorld()
                && (!strchr(text->key, '@') || strstr(text->key, "@world:"))) )
            return 1;
    }
    return 0;
}

void
edp_note_tables_stale(struct EditorUi* ui)
{
    char const* label = Editor_AllocPackRevconfigLabel();

    assert(ui);
    Editor_UiStatus(ui, "Saved. pack/%.20s's generated tables are stale until RUN or Publish regenerates them "
                        "(make -C src pack-revconfig-%.20s)",
        label, label);
    Editor_UiLog(ui, "editor: name tables changed: pack/%.20s is regenerated by the next RUN or Publish", label);
}

int
edp_ensure_doc(
    struct EditorUi* ui,
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor_DocHandle handle;

    assert(ui);
    assert(key);

    if( !ui->editor )
        return 0;
    if( Editor_DocFind(&ui->editor->doc, kind, key, &handle) && Editor_DocHandleLoaded(&handle) )
        return 1;
    /* Never waits: a document still on its way answers 0 like one that
     * cannot be opened, and the caller's refusal is followed, on the next
     * frame, by the line that says which it was (edp_edits_tick): the action
     * works when asked again once the document is in. */
    {
        int const opened = Editor_OpenDocAsync(ui->editor, kind, key);
        if( opened == 0 && !Editor_HostMapEdAgentVerbIsRunning()
            && (ui->edits_wait.activating_widget_plus1 || ui->edits_wait.running_action_plus1) )
        {
            /* The action that asked is remembered (one: a newer one replaces
             * it) and RUNS again when the document arrives (edp_edits_tick);
             * meanwhile the status line says what it is waiting for. */
            ui->edits_wait.deferred_widget_plus1 = ui->edits_wait.activating_widget_plus1;
            ui->edits_wait.deferred_action_plus1 =
                ui->edits_wait.activating_widget_plus1 ? 0 : ui->edits_wait.running_action_plus1;
            ui->edits_wait.deferred_runner = ui->edits_wait.action_runner;
            ui->edits_wait.deferred_kind = (int)kind;
            snprintf(ui->edits_wait.deferred_key, sizeof(ui->edits_wait.deferred_key), "%s", key);
            ui->edits_wait.deferred_ask = 0;
        }
        if( opened == 0 )
        {
            snprintf(ui->edits_wait.opening, sizeof(ui->edits_wait.opening), "%s", key);
            Editor_HostMapEdNoteActionWaited();
        }
        return opened > 0;
    }
}

/** An action is running now: a widget's activation, a hotkey action's run,
 *  or an agent verb (which the agent server asks again). */
static int
ask_in_action(const struct EditorUi* ui)
{
    return ui->edits_wait.activating_widget_plus1 || ui->edits_wait.running_action_plus1
           || Editor_HostMapEdAgentVerbIsRunning();
}

/** A lookup answered BUSY at a site of kind `site`: remember the action that
 *  asked (deferred_ask, filled by the caller after this) so it runs again
 *  when the answer is in. 1 when the caller is to fill deferred_ask. */
static int
ask_busy(
    struct EditorUi* ui,
    enum EdpAskKind site,
    const char* what)
{
    int const acting = ask_in_action(ui);

    if( site == EDP_ASK_DISPLAY || (site == EDP_ASK_EITHER && !acting) )
        return 0;
    if( !acting )
    {
        /* An ACTION site reached outside any action: nothing can run it
         * again, so what it was for would be lost. A caller bug. */
        static int said;
        if( !said )
        {
            said = 1;
            TORIRS_ERR("editor: an action's catalog lookup (%s) found its answer on its way with no action to run "
                       "again: the click is lost\n",
                what);
        }
        assert(!"EDP_ASK_ACTION outside an action: nothing runs it again");
        return 0;
    }
    snprintf(ui->edits_wait.opening, sizeof(ui->edits_wait.opening), "%s", what[0] ? what : "a catalog answer");
    Editor_HostMapEdNoteActionWaited();
    /* An agent verb is asked again by the agent server itself. */
    if( Editor_HostMapEdAgentVerbIsRunning() )
        return 0;
    ui->edits_wait.deferred_widget_plus1 = ui->edits_wait.activating_widget_plus1;
    ui->edits_wait.deferred_action_plus1 =
        ui->edits_wait.activating_widget_plus1 ? 0 : ui->edits_wait.running_action_plus1;
    ui->edits_wait.deferred_runner = ui->edits_wait.action_runner;
    ui->edits_wait.deferred_key[0] = '\0';
    return 1;
}

int
edp_ensure_settled(struct EditorUi* ui)
{
    assert(ui);
    if( !ui->editor || Editor_EditsPending(ui->editor, NULL) == 0 )
        return 1;
    if( ask_busy(ui, EDP_ASK_EITHER, "the edits still on their way") )
        ui->edits_wait.deferred_ask = 3;
    return 0;
}

enum EditorHost_Status
edp_ask_record(
    struct EditorUi* ui,
    enum EdpAskKind site,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record)
{
    enum EditorHost_Status status;

    assert(ui);
    assert(name);
    assert(out_record);
    memset(out_record, 0, sizeof(*out_record));
    if( !ui->editor )
        return EDITOR_HOST_UNSUPPORTED;
    status = Editor_HostMapEdCatalogRecordCached(&ui->editor->host, kind, id, name, out_record);
    if( status == EDITOR_HOST_BUSY && ask_busy(ui, site, name) )
    {
        ui->edits_wait.deferred_ask = 1;
        ui->edits_wait.deferred_ask_kind = kind;
        ui->edits_wait.deferred_ask_id = name[0] ? -1 : id;
        snprintf(ui->edits_wait.deferred_ask_text, sizeof(ui->edits_wait.deferred_ask_text), "%s", name);
    }
    return status;
}

enum EditorHost_Status
edp_ask_query(
    struct EditorUi* ui,
    enum EdpAskKind site,
    uint32_t kind,
    const char* filter,
    uint32_t flags,
    uint32_t page,
    uint32_t page_size,
    struct EditorHost_CatalogPage* out_page)
{
    enum EditorHost_Status status;

    assert(ui);
    assert(filter);
    assert(out_page);
    memset(out_page, 0, sizeof(*out_page));
    if( !ui->editor )
        return EDITOR_HOST_UNSUPPORTED;
    status = Editor_HostMapEdCatalogQueryCached(&ui->editor->host, kind, filter, flags, page, page_size, out_page);
    /* A page the server is still filling (its catalog being read) is what
     * a row shows meanwhile, but never what an action acts on. */
    if( status == EDITOR_HOST_OK && (out_page->page_flags & TORIRSMAPED_CATALOG_PAGE_PARTIAL)
        && (site == EDP_ASK_ACTION || (site == EDP_ASK_EITHER && ask_in_action(ui))) )
    {
        Editor_HostCatalogPageFree(out_page);
        status = EDITOR_HOST_BUSY;
    }
    if( status == EDITOR_HOST_BUSY && ask_busy(ui, site, filter) )
    {
        ui->edits_wait.deferred_ask = 2;
        ui->edits_wait.deferred_ask_kind = kind;
        ui->edits_wait.deferred_ask_flags = flags;
        ui->edits_wait.deferred_ask_page = page;
        ui->edits_wait.deferred_ask_page_size = page_size;
        snprintf(ui->edits_wait.deferred_ask_text, sizeof(ui->edits_wait.deferred_ask_text), "%s", filter);
    }
    return status;
}

enum EditorHost_Status
edp_ensure_record(
    struct EditorUi* ui,
    uint32_t kind,
    int32_t id,
    const char* name,
    struct EditorHost_CatalogRecord* out_record)
{
    return edp_ask_record(ui, EDP_ASK_EITHER, kind, id, name, out_record);
}

int
edp_doc_on_its_way(
    struct EditorUi* ui,
    const char* key)
{
    assert(ui);
    assert(key);
    return ui->edits_wait.opening[0] && strcmp(ui->edits_wait.opening, key) == 0;
}

int
edp_ensure_doc_async(
    struct EditorUi* ui,
    enum Editor_DocKind kind,
    const char* key)
{
    assert(ui);
    assert(key);
    if( !ui->editor )
        return -1;
    return Editor_OpenDocAsync(ui->editor, kind, key);
}

void
edp_spawns_note_added(
    struct EditorUi* ui,
    const struct Editor_Cmd* commands,
    int count)
{
    assert(ui);
    assert(commands || count == 0);
    /* Counted here and read by the Spawns panel's tick, so this file names
     * no panel (it links into harnesses that hold none). */
    for( int i = 0; i < count; i++ )
        if( commands[i].kind == EDITOR_CMD_SPAWN && commands[i].has_after && !commands[i].has_before )
        {
            if( commands[i].u.spawn.is_obj )
                ui->spawns_added_obj++;
            else
                ui->spawns_added_npc++;
        }
}

/* ---- the tile grid ---------------------------------------------------------- */

void
edp_tile_grid_set(
    struct EditorUi* ui,
    enum Editor_TileGridMode mode)
{
    assert(ui);
    assert(mode >= EDITOR_TILE_GRID_AUTO);
    assert(mode < EDITOR_TILE_GRID_MODE_COUNT);
    if( ui->tile_grid == (int)mode )
        return;
    ui->tile_grid = (int)mode;
    if( mode == EDITOR_TILE_GRID_ON )
        Editor_UiStatus(ui, "Tile grid on: tiles round the pointer, each open square's border, the arrow points north");
    else if( mode == EDITOR_TILE_GRID_OFF )
        Editor_UiStatus(ui, "Tile grid off");
    else
        Editor_UiStatus(ui, "Tile grid automatic: shown on a square until it holds its first loc");
    if( ui->app_services.request_redraw )
        ui->app_services.request_redraw(ui->app_services.user_data);
}

enum Editor_TileGridMode
edp_tile_grid_cycle(struct EditorUi* ui)
{
    enum Editor_TileGridMode next;

    assert(ui);
    next = (enum Editor_TileGridMode)((ui->tile_grid + 1) % EDITOR_TILE_GRID_MODE_COUNT);
    edp_tile_grid_set(ui, next);
    return next;
}

int
edp_tile_grid_shows(
    const struct EditorUi* ui,
    int loc_count)
{
    assert(ui);
    if( ui->tile_grid == EDITOR_TILE_GRID_ON )
        return 1;
    if( ui->tile_grid == EDITOR_TILE_GRID_OFF )
        return 0;
    return loc_count == 0;
}

/* ---- the active level ------------------------------------------------------ */

int
edp_level_follow_vis(
    int old_edit,
    int old_vis,
    int new_edit)
{
    assert(old_edit >= EDP_LEVEL_AUTO);
    assert(old_edit < EDITOR_SQUARE_LEVELS);
    assert(new_edit >= EDP_LEVEL_AUTO);
    assert(new_edit < EDITOR_SQUARE_LEVELS);
    if( new_edit == EDP_LEVEL_AUTO )
        return -1;
    if( old_edit != EDP_LEVEL_AUTO && old_vis < 0 )
        return -1;
    return new_edit;
}

void
edp_level_set(
    struct EditorUi* ui,
    int level)
{
    int32_t value = level;

    assert(ui);
    assert(level >= EDP_LEVEL_AUTO);
    assert(level < EDITOR_SQUARE_LEVELS);
    ui->tools.vis_level = edp_level_follow_vis(ui->tools.edit_level, ui->tools.vis_level, level);
    ui->tools.edit_level = level;
    (void)Editor_UiPublish(ui, TORIRSMAPED_STATE_EDIT_LEVEL, &value, 1);
}

int
edp_level_step(
    struct EditorUi* ui,
    int delta,
    int auto_level)
{
    int level;

    assert(ui);
    level = ui->tools.edit_level >= 0 ? ui->tools.edit_level : auto_level;
    level += delta;
    if( level < 0 )
        level = 0;
    if( level > EDITOR_SQUARE_LEVELS - 1 )
        level = EDITOR_SQUARE_LEVELS - 1;
    edp_level_set(ui, level);
    return level;
}

int
edp_level_show_above(
    struct EditorUi* ui,
    int on)
{
    assert(ui);
    if( ui->tools.edit_level < 0 )
        return 0;
    ui->tools.vis_level = on ? -1 : ui->tools.edit_level;
    return 1;
}

int
edp_level_showing_above(const struct EditorUi* ui)
{
    assert(ui);
    return ui->tools.edit_level >= 0 && ui->tools.vis_level < 0;
}

int
edp_level_click(
    const struct EditorUi* ui,
    int hover_level)
{
    int level;

    assert(ui);
    level = ui->tools.edit_level >= 0 ? ui->tools.edit_level : hover_level;
    if( level < 0 )
        level = 0;
    if( level > EDITOR_SQUARE_LEVELS - 1 )
        level = EDITOR_SQUARE_LEVELS - 1;
    return level;
}

/* ---- the brush steppers and the hints --------------------------------------- */

int
edp_brush_step(
    struct EditorUi* ui,
    enum Edp_BrushField field,
    int delta)
{
    struct Editor_Brush* brush;
    int* value;
    int lo;
    int hi;
    int notch;

    assert(ui);
    brush = &ui->tools.brush;
    /* The Terrain panel's slider ranges (edpanel_terrain.c). */
    if( field == EDP_BRUSH_RADIUS )
    {
        value = &brush->radius;
        lo = 0;
        hi = EDITOR_BRUSH_RADIUS_MAX;
        notch = 1;
    }
    else if( field == EDP_BRUSH_STEP )
    {
        value = &brush->step;
        lo = 1;
        hi = 16;
        notch = 1;
    }
    else
    {
        assert(field == EDP_BRUSH_STRENGTH);
        value = &brush->strength;
        lo = 0;
        hi = 100;
        notch = 5;
    }
    *value += delta * notch;
    if( *value < lo )
        *value = lo;
    if( *value > hi )
        *value = hi;
    return *value;
}

void
edp_hotkey_row(
    const struct EditorUi* ui,
    enum Editor_HotkeyAction action,
    const char* text,
    char* out,
    int out_size)
{
    char chords[48];

    assert(ui);
    assert(text);
    assert(out);
    Editor_HotkeyDisplay(&ui->hotkeys, action, chords, (int)sizeof(chords));
    if( chords[0] )
        snprintf(out, (size_t)out_size, "%s\t%s", text, chords);
    else
        snprintf(out, (size_t)out_size, "%s", text);
}

void
edp_hotkey_tip(
    const struct EditorUi* ui,
    enum Editor_HotkeyAction action,
    const char* text,
    char* out,
    int out_size)
{
    char chords[48];

    assert(ui);
    assert(text);
    assert(out);
    Editor_HotkeyDisplay(&ui->hotkeys, action, chords, (int)sizeof(chords));
    if( chords[0] )
        snprintf(out, (size_t)out_size, "%s  [%s]", text, chords);
    else
        snprintf(out, (size_t)out_size, "%s", text);
}

/** `action`'s first chord (the keycap) and every chord (the tooltip's); the
 *  tooltip's is "" when it says no more than the keycap, so the chrome falls
 *  back to the worn chord. */
static void
edp_chord_pair(
    const struct EditorUi* ui,
    enum Editor_HotkeyAction action,
    char* key,
    int key_size,
    char* all,
    int all_size)
{
    int const one = (int)action;

    Editor_HotkeysJoin(&ui->hotkeys, &one, 1, key, key_size);
    Editor_HotkeyDisplay(&ui->hotkeys, action, all, all_size);
    if( strcmp(all, key) == 0 )
        all[0] = '\0';
}

void
edp_button_chord(
    struct EditorUi* ui,
    int widget,
    enum Editor_HotkeyAction action)
{
    char key[EDITOR_HK_HINT_CHORD_MAX];
    char all[EDITOR_HK_HINT_CHORD_MAX];

    assert(ui);
    edp_chord_pair(ui, action, key, (int)sizeof(key), all, (int)sizeof(all));
    ToriRSChrome_ButtonSetChord(ui->chrome, widget, key);
    ToriRSChrome_SetTooltipChord(ui->chrome, widget, all);
    /* A button that wears a keycap takes its row. In the label column's
     * width the cap left three letters of the caption: "Ch... [Ctrl+Shift+B]"
     * for Check, "Re..." for Redo, "Ma..." for Mark area, "Auto-la..." -- on
     * every one of the editor's keycapped buttons that had not been widened
     * by hand (2026-11-09). An unbound action keeps the button's own width. */
    if( key[0] )
        ToriRSChrome_ButtonSetFill(ui->chrome, widget, 1);
}

void
edp_iconbutton_chord(
    struct EditorUi* ui,
    int widget,
    enum Editor_HotkeyAction action)
{
    char key[EDITOR_HK_HINT_CHORD_MAX];
    char all[EDITOR_HK_HINT_CHORD_MAX];

    assert(ui);
    edp_chord_pair(ui, action, key, (int)sizeof(key), all, (int)sizeof(all));
    ToriRSChrome_IconButtonSetChord(ui->chrome, widget, key);
    ToriRSChrome_SetTooltipChord(ui->chrome, widget, all);
}

void
edp_tooltip_chord(
    struct EditorUi* ui,
    int widget,
    enum Editor_HotkeyAction action)
{
    char all[EDITOR_HK_HINT_CHORD_MAX];

    assert(ui);
    Editor_HotkeyDisplay(&ui->hotkeys, action, all, (int)sizeof(all));
    ToriRSChrome_SetTooltipChord(ui->chrome, widget, all);
}

/* ---- one field of a record --------------------------------------------------- */

static const struct Editor_TextDoc*
edp_record_doc(
    struct EditorUi* ui,
    const char* key)
{
    struct Editor_DocHandle handle;

    if( !ui->editor || !Editor_DocFind(&ui->editor->doc, EDITOR_DOC_CFG, key, &handle) || !handle.text )
        return NULL;
    return handle.text;
}

/** The CFG key of record `type`:`name`: the world's own record's
 *  "<type>:<name>@world:<world>/<name>.<type>" when this mirror holds that
 *  document (a record made here: Copy to new), else "<type>:<name>" (a
 *  cache record, whose world copy the host resolves). */
static void
edp_record_key(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    char* out,
    size_t out_size)
{
    struct Editor_DocHandle handle;
    const char* world = Editor_AllocActiveWorld();

    if( world && world[0] && ui->editor )
    {
        Editor_AllocRecordKey(type, name, world, out, out_size);
        if( Editor_DocFind(&ui->editor->doc, EDITOR_DOC_CFG, out, &handle) && handle.text )
            return;
    }
    snprintf(out, out_size, "%s:%s", type, name);
}

int
edp_record_field_get(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    const char* key,
    char* out,
    size_t out_size)
{
    char doc_key[EDITOR_DOC_KEY_MAX];
    const struct Editor_TextDoc* doc;
    struct Editor_CfgBlock block;
    int line;
    int have = 0;

    assert(ui);
    assert(type);
    assert(name);
    assert(key);
    assert(out);
    edp_record_key(ui, type, name, doc_key, sizeof(doc_key));
    if( !edp_ensure_doc(ui, EDITOR_DOC_CFG, doc_key) || !(doc = edp_record_doc(ui, doc_key)) )
        return 0;
    Editor_CfgBlockInit(&block);
    Editor_CfgBlockSet(&block, doc->text, doc->length);
    line = Editor_CfgBlockFieldFind(&block, key, 0);
    if( line >= 0 )
    {
        size_t length = 0;
        const char* value = Editor_CfgBlockValue(&block, line, &length);
        if( length < out_size )
        {
            memcpy(out, value, length);
            out[length] = '\0';
            have = 1;
        }
    }
    Editor_CfgBlockFree(&block);
    return have;
}

int
edp_record_field_set(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    const char* key,
    const char* value,
    char* message,
    size_t message_size)
{
    char doc_key[EDITOR_DOC_KEY_MAX];
    char before[EDITOR_CMD_VALUE_MAX];
    char what[96];
    struct Editor_Cmd command;
    int have;

    assert(ui);
    assert(type);
    assert(name);
    assert(key);
    assert(value);
    assert(message);
    if( !ui->editor )
    {
        snprintf(message, message_size, "refused: this window has no editor session");
        return -1;
    }
    edp_record_key(ui, type, name, doc_key, sizeof(doc_key));
    if( !edp_ensure_doc(ui, EDITOR_DOC_CFG, doc_key) || !edp_record_doc(ui, doc_key) )
    {
        snprintf(message, message_size, "refused: %s could not be opened", doc_key);
        return -1;
    }
    have = edp_record_field_get(ui, type, name, key, before, sizeof(before));
    if( have && strcmp(before, value) == 0 )
    {
        snprintf(message, message_size, "%s %s reads %s=%s already", type, name, key, value);
        return 0;
    }
    Editor_CmdInit(&command, EDITOR_DOC_CFG, doc_key, EDITOR_CMD_CFG_FIELD);
    command.has_before = have ? 1 : 0;
    command.has_after = 1;
    snprintf(command.u.cfg_field.key, sizeof(command.u.cfg_field.key), "%s", key);
    snprintf(command.u.cfg_field.before, sizeof(command.u.cfg_field.before), "%s", have ? before : "");
    snprintf(command.u.cfg_field.after, sizeof(command.u.cfg_field.after), "%s", value);
    snprintf(what, sizeof(what), "%s %s", key, name);
    if( edp_apply(ui, &command, 1, what) <= 0 )
    {
        snprintf(message, message_size, "refused by the editor server (the Output console has its line)");
        return -1;
    }
    snprintf(message, message_size, "%s %s: %s=%s (unsaved; one undo step)", type, name, key, value);
    return 1;
}

/** "<id>=<name>" lines of text document `key`: the name of config id `id`. */
static int
edp_names_lookup(
    struct EditorUi* ui,
    const char* key,
    int id,
    char* out,
    size_t out_size)
{
    struct Editor_DocHandle handle;
    const char* text;
    size_t length;
    size_t at = 0;

    if( !edp_ensure_doc(ui, EDITOR_DOC_TEXT, key) || !Editor_DocFind(&ui->editor->doc, EDITOR_DOC_TEXT, key, &handle)
        || !handle.text || !handle.text->text )
        return 0;
    text = handle.text->text;
    length = handle.text->length;
    while( at < length )
    {
        size_t end = at;
        size_t scan = at;
        int n = 0;
        while( end < length && text[end] != '\n' )
            end++;
        while( scan < end && text[scan] >= '0' && text[scan] <= '9' && n < 1000000 )
            n = n * 10 + (text[scan++] - '0');
        if( scan > at && scan < end && text[scan] == '=' && n == id )
        {
            size_t name_end = end;
            while( name_end > scan + 1 && (text[name_end - 1] == '\r' || text[name_end - 1] == ' ') )
                name_end--;
            if( name_end > scan + 1 && name_end - scan - 1 < out_size )
            {
                memcpy(out, text + scan + 1, name_end - scan - 1);
                out[name_end - scan - 1] = '\0';
                return 1;
            }
        }
        at = end + 1;
    }
    return 0;
}

void
edp_floor_record_name(
    struct EditorUi* ui,
    const char* type,
    int jm2_id,
    char* out,
    size_t out_size)
{
    char key[EDITOR_DOC_KEY_MAX];

    assert(ui);
    assert(type);
    assert(out);
    assert(jm2_id > 0);
    snprintf(key, sizeof(key), "pack:%s.names", type);
    if( ui->editor && edp_names_lookup(ui, key, jm2_id - 1, out, out_size) )
        return;
    snprintf(key, sizeof(key), "compack:%s", type);
    if( ui->editor && edp_names_lookup(ui, key, jm2_id - 1, out, out_size) )
        return;
    snprintf(out, out_size, "%s_%d", type, jm2_id - 1);
}

void
edp_record_layers(
    const struct EditorHost_CatalogRecord* record,
    const char* type,
    int max_overlays,
    struct EdpRecordLayers* out)
{
    const char* world = Editor_AllocActiveWorld();
    size_t const world_length = world ? strlen(world) : 0;
    size_t const type_length = strlen(type);
    int base_export = 0;
    int authored = 0;

    assert(record);
    assert(type);
    assert(out);
    assert(max_overlays <= EDITOR_CFG_RECORD_LAYERS_MAX);
    memset(out, 0, sizeof(*out));
    for( int i = 0; i < record->source_count; i++ )
    {
        const char* path = record->sources[i].path;
        size_t const length = strlen(path);
        /* The world's own file (editor_worldfile.h: its tree), and of those
         * its record files outside the script tree. */
        int const in_world = world && Editor_WorldFileIsOf(path, world);
        int const in_world_configs = in_world && !Editor_WorldFileDocKey(path);

        if( length <= type_length + 1 || path[length - type_length - 1] != '.' || strcmp(path + length - type_length, type) != 0 )
            continue;
        if( in_world_configs && strlen(path + 9 + world_length) < sizeof(out->world_file) )
            snprintf(out->world_file, sizeof(out->world_file), "%s", path + 9 + world_length);
        if( record->sources[i].provenance == TORIRSMAPED_PROV_CACHE )
        {
            /* The world's own: a file of its tree (its record file, or its
             * version of another's file). */
            int const own = in_world;
            if( (!out->base[0] || own) && length < sizeof(out->base) )
                snprintf(out->base, sizeof(out->base), "%s", path);
            if( !own )
                base_export = Editor_RecordsIsExport(path);
            else if( in_world_configs )
                base_export = 1;
            continue;
        }
        if( strncmp(path, "server/scripts/", 15) != 0 || strlen(path + 15) >= sizeof(out->overlays[0])
            || out->overlay_count >= max_overlays - 1 )
            continue;
        out->overlay_lines[out->overlay_count] = (int)record->sources[i].line;
        snprintf(out->overlays[out->overlay_count++], sizeof(out->overlays[0]), "%s", path + 15);
        authored += Editor_CfgLayerRank(path + 15) == 2;
    }
    out->base_whole = out->base[0] && !base_export;
    out->own = !authored && !out->base_whole;
}
