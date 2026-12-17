/*
 * The Record panel (module "record"): one loc / npc / obj config record, the
 * one block that states it, every field editable. Opened from the
 * Catalog's "Edit record...", the Preview's Record chip, the Spawns panel and
 * a Problems row (Editor_Record_Open). Moved out of edpanel_catalog.c whole;
 * the Catalog registers it beside itself (Editor_Catalog_Register).
 *
 * Workbench 6.6 (design section 9, "Records and triggers") made it the
 * record editor of the figure:
 *
 *   tabs        Fields (the record's block; the strip's tooltip names its
 *               file), Triggers, Shell, Where used. Fields lists the fields
 *               the block states, then the register's it does not, where Set
 *               puts them.
 *   rows        typed from fields/<type>.ini (Editor_CfgRecordType): the
 *               field, the value the block states, its badge ("stated", or
 *               "register" for a field the block does not state);
 *               "!" marks an issue (an unknown param, a value
 *               out of range), which is also a Problems row whose click comes
 *               back here; "*" a field changed since the record was opened
 *               or last clean.
 *   Find        the search inside the record (field, value, file, kind), and
 *               the "changed only" chip; "dirty, N fields" beside them, with
 *               "needs a client pack on RUN" when a changed field is one the
 *               client reads.
 *   the header  on every tab: Find in world, Show in Explorer / Finder (the
 *               file the tab in front is about), Copy name (the record's
 *               name as a script writes it), Copy to new.
 *   the editor  for the picked row, by its kind: a number has step buttons
 *               and its range in the tooltip; a bool a checkbox; an enum a
 *               dropdown of its words; a name (and a param's name) a picker
 *               whose typing filters the catalog's records of the kind the
 *               field names; a param two columns, name and value; text a
 *               field. Set writes it (one undo step) into the record's
 *               block; the line under it says which file a save writes.
 *               Field and Value are the highlighted row's or they are empty:
 *               a row the Find hides is no longer picked, and a key typed
 *               into Field by hand drops the highlight (R7).
 *   Triggers    the subject's triggers (the Triggers panel's rows), Open in
 *               editor, and Check (the editor server's job).
 *   Shell       a multiloc / multinpc's table and summary, read from the
 *               block; Shell editor... opens the builder on it.
 *   Where used  the catalog's CATALOG_USES, a slice a frame: spawns,
 *               placements per square, triggers, scripts, interfaces, cs2,
 *               palettes and stamps that name it.
 *
 * Every edit is an Editor_Cmd through the authority (edp_apply); a refusal
 * says why in the status bar.
 */

#include "edpanel_common.h"
#include "editor/editor_alloc.h"
#include <assert.h>
#include "edpanels.h"
#include "editor/builder/builder_panels.h"
#include "editor/builder/builder_shell.h"
#include "editor/editor_cfg.h"
#include "editor/editor_npc.h"
#include "editor/editor_host.h"
#include "editor/editor_records.h"
#include "editor/editor_script.h"
#include "editor/editor_worldfile.h"
#include "editor/map_editor_ghost.h"
#include "mem/torirs_mem.h"
#include "platform/platform_clipboard.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_catalog.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct EditorHost*
record_host(struct EditorUi* ui)
{
    if( !ui->editor || !ui->editor->host_open || !(ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG) )
        return NULL;
    return &ui->editor->host;
}

/* ---- the Record panel: one config record, every field -----------------------------
 *
 * A loc / npc / obj record is one block, stated once, whole, by one file the
 * world's lists name (editor_cfg.h, "a record"; edpanel_common.h
 * EdpRecordFile). This panel opens its CFG document "<type>:<name>" (the
 * host finds the file), and lists every field the block states plus every
 * key of the field register (fields/<type>.ini, as the TEXT document
 * "fields:<type>.ini") it does not. Two listed files stating the record is
 * a content error the packer refuses: the record is not opened, and the
 * status bar names both files.
 *
 *   select a row   its field and value fill the typed editor; the hint says
 *                  where it is stated.
 *   Set field      writes the value into the record's block. One undo step
 *                  ("edit record"). A save writes the record's file in place
 *                  when it is in this world's place; a file in another
 *                  world's place gives this world a new file of its own (the
 *                  host's one save rule, editor_worldfile.h), and the line
 *                  under Set field says which.
 *   Remove field   a key's only line becomes `default` (the packer wants
 *                  every key of the type stated, the server's too); one of
 *                  several lines for a key goes (record_remove).
 *
 * Field names: `key`, `key#N` for the N-th statement of a key the block
 * repeats, and `param:<name>` for a param (`param=<name>,<value>`). The
 * record's file comes from the server's catalog (the record's sources).
 */

#define RECORD_LIST_ROWS 14
#define RECORD_PICK_ROWS 5
#define RECORD_PICKS_MAX 20
#define RECORD_TABS_MAX 4
#define RECORD_KNOWN_MAX 32
#define RECORD_USES_MAX 512
#define RECORD_TRIGGERS_MAX 64
#define RECORD_WORDS_MAX 16
/** Rows one tab lists at most (a record states a few dozen). */
#define RECORD_ROWS_SHOWN 1024

struct RecordUse
{
    struct EditorHost_CatalogUse view;
    char path[256];
    char text[192];
};

struct RecordPanel
{
    int panel;
    int row_title;
    int tabs;
    /* the field tabs */
    int input_find;
    int check_changed;
    int label_dirty;
    /** The record's file changed outside the editor while it holds unsaved
     *  edits here: what happened, Reload (the file's text, one undo step)
     *  and Keep mine. Hidden otherwise. */
    int label_outside;
    int button_outside_reload;
    int button_outside_keep;
    /** ui->outside.serial and editor->reload_serial the rows were built
     *  under: either moved, the record is read again from its documents. */
    uint32_t outside_serial;
    uint32_t reload_serial;
    /** The document the banner is about ("" none). */
    char outside_key[EDITOR_DOC_KEY_MAX];
    int list;
    int label_field;
    int input_field;
    int input_param;
    int input_value;
    int button_minus;
    int button_plus;
    int check_value;
    int dropdown_value;
    int list_pick;
    /** Where a save of the record writes (record_target_show). */
    int label_target;
    int button_set;
    int button_remove;
    int row_hint;
    /* The record's own actions, on every tab. */
    int button_find_world;
    int button_reveal;
    int button_copy_name;
    int input_copy_name;
    int button_copy;
    /* Triggers and Shell: one Find over whichever list shows. */
    int input_list_find;
    /* Triggers */
    int list_triggers;
    int button_trigger_open;
    int button_check;
    int button_triggers;
    /* Shell */
    int label_shell;
    int list_shell;
    int button_shell;
    /* Where used */
    int input_uses_find;
    int label_uses;
    int list_uses;
    int button_uses_open;

    int open;
    uint32_t kind;
    char type[16];
    char name[EDITOR_CMD_NAME_MAX];
    /** The one listed file that states the record, from the content root,
     *  as the catalog answers (edp_record_file); "" when none states it yet
     *  (a save puts a new record in the world's place). */
    char file[EDITOR_DOC_KEY_MAX];
    /** The block's header line in `file` (the catalog's), 0 when not known. */
    int file_line;
    /** On a world, `file` is in another world's place: a save gives this
     *  world a new file of its own (edp_record_write_file). */
    int elsewhere;
    /** The catalog was still being read when the record opened (its server
     *  is its own process and answered BUSY): the record's file is not
     *  known yet. The Fields tab says so, Set and Remove are refused, and
     *  the tick asks again every RECORD_CATALOG_RETRY_MS and reopens the
     *  record once it can. */
    int catalog_pending;
    /** The record's or the register's document is still on its way (the
     *  opens are not waited for): the tick reopens the record once they are in. */
    int docs_pending;
    uint32_t catalog_done;
    uint32_t catalog_of;
    int64_t retry_next_ms;
    /** The record's block was in its document at some build since it was
     *  opened: when the block then goes (Undo took back the copy that made
     *  it) the record is gone and the panel leaves it (record_gone). */
    int was_present;
    /** Its document held unsaved edits at the last look, and the editor's
     *  saved_serial then: a save of it lands as dirty -> clean with the
     *  serial moved, and the file it went to is the record's file now
     *  (record_saved). */
    int was_dirty;
    uint32_t saved_seen;
    struct Editor_CfgRecord record;
    /** The record when it was opened or last clean: "changed only". */
    struct Editor_CfgRecord base;
    int have_base;
    struct Editor_CfgRegisterField fields[EDITOR_CFG_REGISTER_MAX];
    int field_count;
    /** Params the catalog knows that the register does not list. */
    char known[RECORD_KNOWN_MAX][EDITOR_CMD_NAME_MAX];
    const char* known_ptrs[RECORD_KNOWN_MAX];
    int known_count;
    /** The fact seq the rows were resolved at. */
    uint32_t built_seq;
    int built;

    /* the tabs */
    char tab_titles[RECORD_TABS_MAX][TORIRS_CHROME_LABEL_MAX];
    const char* tab_ptrs[RECORD_TABS_MAX];
    int tab_roles[RECORD_TABS_MAX];
    int tab_count;
    int shown_tab;

    /* the list the field tabs show */
    int* visible;
    int visible_count;
    uint32_t visible_seq;
    char visible_find[64];
    int visible_changed;
    int visible_tab;
    int visible_valid;
    /** The picked row (an index into record.rows), -1 for none. */
    int picked;
    char picked_name[EDITOR_CMD_NAME_MAX * 2];
    /** What the typed editor was loaded from (the picked row's value and
     *  whether the block stated it then): a row that changed under it -- an
     *  undo, another window's edit -- is loaded again, so the boxes are never
     *  an older state of the highlighted row. */
    char loaded_value[EDITOR_CMD_VALUE_MAX];
    int loaded_stated;
    int changed_count;
    int needs_client;

    /* the typed editor */
    int editor_kind;
    char words[RECORD_WORDS_MAX][32];
    const char* word_ptrs[RECORD_WORDS_MAX + 1];
    int word_count;
    char picks[RECORD_PICKS_MAX][EDITOR_CMD_NAME_MAX];
    char pick_dims[RECORD_PICKS_MAX][64];
    int pick_count;
    char pick_query[EDITOR_CMD_NAME_MAX];
    /** 1 while the answer to pick_query is on its way: asked again. */
    int pick_busy;
    uint32_t pick_kind;
    /** 1: the picker fills the param's name, 0: the value. */
    int pick_for_param;

    /** The tab strip's tooltip: the record's file (its name alone when the
     *  path is past what a tooltip holds). */
    char tab_tip[TORIRS_CHROME_LABEL_MAX];

    /* Triggers */
    struct Editor_ScriptRef triggers[RECORD_TRIGGERS_MAX];
    int trigger_count;
    /** The triggers the Find leaves, as indices into `triggers`: row r of the
     *  list is triggers[trigger_shown[r]]. */
    int trigger_shown[RECORD_TRIGGERS_MAX];
    int trigger_shown_count;
    /* Shell */
    struct Builder_Shell* shell;
    int is_shell;
    /** The slots the Find leaves, as indices into shell->slots. */
    int shell_shown[BUILDER_SHELL_SLOTS_MAX];
    int shell_shown_count;
    /** The Find text the Triggers / Shell rows were last built from. */
    char list_find[TORIRS_CHROME_INPUT_MAX];
    /* Where used */
    struct RecordUse* uses;
    int use_count;
    int uses_dropped;
    uint32_t uses_cursor;
    /** The slice asked and not yet taken (0 none), and one a reset let go
     *  of, released on the next step (the reset has no host). */
    uint32_t uses_ticket;
    uint32_t uses_ticket_dropped;
    int uses_searching;
    int uses_started;
    uint32_t uses_files_done;
    uint32_t uses_files_total;
    int* uses_visible;
    int uses_visible_count;
    char uses_find[64];
    int uses_built;

    uint32_t hint_serial;
};

static struct RecordPanel*
record_self(struct EditorUi* ui)
{
    return Editor_UiPanelSelf(ui, "record");
}

static const char*
record_basename(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/** The catalog kind a kind name names ("obj" -> TORIRSMAPED_CATALOG_OBJ);
 *  TORIRSMAPED_CATALOG_KIND_COUNT for none. */
static uint32_t
record_kind_of(const char* name)
{
    for( uint32_t k = 0; k < TORIRSMAPED_CATALOG_KIND_COUNT; k++ )
        if( strcmp(ToriRSMapEdCatalog_KindName(k), name) == 0 )
            return k;
    return TORIRSMAPED_CATALOG_KIND_COUNT;
}

/* ---- resolving ---------------------------------------------------------------------- */

/** The record's document into `into`, resolved and typed. */
static void
record_build(
    struct EditorUi* ui,
    struct RecordPanel* self,
    struct Editor_CfgRecord* into)
{
    struct Editor_DocHandle handle;
    const char* text = "";
    size_t length = 0;

    Editor_CfgRecordFree(into);
    Editor_CfgRecordInit(into, self->type, self->name);
    if( ui->editor && Editor_DocFind(&ui->editor->doc, EDITOR_DOC_CFG, into->doc_key, &handle) && handle.text
        && handle.text->text )
    {
        text = handle.text->text;
        length = handle.text->length;
    }
    Editor_CfgRecordSet(into, self->file, text, length);
    Editor_CfgRecordResolve(into, self->fields, self->field_count);
    (void)Editor_CfgRecordType(into, self->fields, self->field_count, self->known_ptrs, self->known_count);
}

/** 1 when the record's document holds unsaved edits. */
static int
record_dirty(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    struct Editor_DocHandle handle;

    if( !ui->editor )
        return 0;
    return Editor_DocFind(&ui->editor->doc, EDITOR_DOC_CFG, self->record.doc_key, &handle) && handle.text
           && handle.text->dirty;
}

/** Each row with an issue as a Problems row (source "record"). */
static void
record_report(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    (void)Editor_Problems_Clear(ui, "record");
    for( int r = 0; r < self->record.row_count; r++ )
    {
        const struct Editor_CfgRecordRow* row = &self->record.rows[r];
        char field[EDITOR_CMD_NAME_MAX * 2];
        char text[256];
        const char* file = "";
        int line = 0;

        if( row->issue == EDITOR_CFG_ISSUE_NONE )
            continue;
        Editor_CfgRecordRowName(row, field, sizeof(field));
        if( row->stated && self->file[0] )
        {
            int const at = Editor_CfgRecordStates(&self->record, r, NULL, 0);
            file = self->file;
            line = self->file_line > 0 && at >= 0 ? self->file_line + at : 0;
        }
        if( row->issue == EDITOR_CFG_ISSUE_UNKNOWN_PARAM )
            snprintf(text, sizeof(text), "%s %s: %s (not in fields/%s.ini)", self->name, field,
                Editor_CfgRowIssueText(row->issue), self->type);
        else
            snprintf(text, sizeof(text), "%s %s = %s: %s", self->name, field, row->value,
                Editor_CfgRowIssueText(row->issue));
        Editor_Problems_ReportRecord(ui, "record", self->type, self->name, field, file, line,
            row->issue == EDITOR_CFG_ISSUE_UNKNOWN_PARAM ? EDITOR_PROBLEM_WARNING : EDITOR_PROBLEM_ERROR, text);
    }
}

/** The tab strip: Fields, Triggers, Shell, Where used. */
static void
record_tabs(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    int n = 0;

    if( self->catalog_pending )
        snprintf(self->tab_titles[n], sizeof(self->tab_titles[n]), "Fields (reading catalog %u%%)",
            self->catalog_of ? (unsigned)((uint64_t)self->catalog_done * 100u / self->catalog_of) : 0u);
    else
        snprintf(self->tab_titles[n], sizeof(self->tab_titles[n]), "Fields");
    self->tab_roles[n++] = EDITOR_RECORD_TAB_FIELDS;
    /* The record's file is the strip's tooltip: its path, or its name when
     * the path is past the 63 bytes a tooltip holds. */
    if( !self->file[0] )
        snprintf(self->tab_tip, sizeof(self->tab_tip), "%s", "no listed file states this record yet");
    else if( strlen(self->file) < sizeof(self->tab_tip) )
        snprintf(self->tab_tip, sizeof(self->tab_tip), "%s", self->file);
    else
        snprintf(self->tab_tip, sizeof(self->tab_tip), "%.63s", record_basename(self->file));
    ToriRSChrome_SetTooltip(ui->chrome, self->tabs, self->tab_tip);
    snprintf(self->tab_titles[n], sizeof(self->tab_titles[n]), "Triggers");
    self->tab_roles[n++] = EDITOR_RECORD_TAB_TRIGGERS;
    snprintf(self->tab_titles[n], sizeof(self->tab_titles[n]), "Shell");
    self->tab_roles[n++] = EDITOR_RECORD_TAB_SHELL;
    snprintf(self->tab_titles[n], sizeof(self->tab_titles[n]), "Where used");
    self->tab_roles[n++] = EDITOR_RECORD_TAB_USES;
    assert(n <= RECORD_TABS_MAX);
    for( int i = 0; i < n; i++ )
        self->tab_ptrs[i] = self->tab_titles[i];
    self->tab_count = n;
    ToriRSChrome_TabsSetTitles(ui->chrome, self->tabs, self->tab_ptrs, n);
}

/**
 * Under Set field: the file a save of the record writes. Its file, in place,
 * when it is in this world's place; on a world whose lists name another
 * world's file, this world's new file for it (made from it, and the world's
 * list line names it after the save: the host's one save rule); a record no
 * listed file states goes to the world's place.
 */
static void
record_target_show(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    char target[EDITOR_DOC_KEY_MAX];
    char line[TORIRS_CHROME_INPUT_MAX];
    const char* world = Editor_AllocActiveWorld();

    edp_record_write_file(self->file, self->elsewhere, target, sizeof(target));
    if( self->catalog_pending )
        snprintf(line, sizeof(line), "Saves to: not known until the editor server has read its catalog.");
    else if( !self->file[0] )
        snprintf(line, sizeof(line), "Saves to: a new file in %s's place (no listed file states %s yet).",
            world ? world : "the world", self->name);
    else if( strcmp(target, self->file) != 0 )
        snprintf(line, sizeof(line), "Saves to: %s, %s's own new file made from %s.", target,
            world ? world : "the world", record_basename(self->file));
    else
        snprintf(line, sizeof(line), "Saves to: %s.", target);
    ToriRSChrome_SetText(ui->chrome, self->label_target, line);
}

/** 1 when the record's document is in the mirror, read whole. */
static int
record_doc_loaded(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    struct Editor_DocHandle handle;

    return ui->editor && Editor_DocFind(&ui->editor->doc, EDITOR_DOC_CFG, self->record.doc_key, &handle)
           && handle.text && handle.text->loaded;
}

/**
 * The record's block left its document (Undo took back the Copy to new that
 * made it, whether or not it was saved): the record is gone, so the panel
 * leaves it -- no row, no Set field that would make a file for a record that
 * no longer exists. Returns 1 when it left.
 */
static int
record_gone(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    if( self->record.present )
    {
        self->was_present = 1;
        return 0;
    }
    if( !self->was_present || !record_doc_loaded(ui, self) )
        return 0;
    self->open = 0;
    self->was_present = 0;
    (void)Editor_Problems_Clear(ui, "record");
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
    Editor_UiStatus(ui, "%s %s is gone (its block left %s): the Record panel closed it", self->type, self->name,
        self->file[0] ? record_basename(self->file) : "its document");
    Editor_UiLog(ui, "editor: record %s:%s gone: its block is in no document now (an undo took back what made it)",
        self->type, self->name);
    return 1;
}

/**
 * A save of the record landed (its document went from unsaved to clean as the
 * server said it saved documents): the file it went to is the record's file
 * now. On a world whose lists named another world's file, that is the world's
 * own new file (edp_record_write_file, the host's one save rule), at the same
 * line (the whole file came with it); a record no listed file stated went to
 * the world's place (EDITOR_WORLDFILE_RECORD; on the revision itself, the
 * revision's). "Saves to" says so at once, not after the record is picked
 * again.
 */
static void
record_saved(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    char target[EDITOR_DOC_KEY_MAX];

    if( !self->record.present )
        return;
    if( self->file[0] && self->elsewhere )
    {
        edp_record_write_file(self->file, self->elsewhere, target, sizeof(target));
        snprintf(self->file, sizeof(self->file), "%s", target);
        self->elsewhere = 0;
    }
    else if( !self->file[0] )
    {
        const char* world = Editor_AllocActiveWorld() ? Editor_AllocActiveWorld() : Editor_AllocTreeRev();

        if( !world || !Editor_WorldFile(world, EDITOR_WORLDFILE_RECORD, self->name, self->type, target, sizeof(target)) )
            return;
        snprintf(self->file, sizeof(self->file), "%s", target);
        self->file_line = 1;
    }
    else
        return;
    record_tabs(ui, self);
    Editor_UiLog(ui, "editor: record %s:%s saved: its file is %s now", self->type, self->name, self->file);
}

/** Re-read the record's document and resolve the rows. */
static void
record_resolve(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    record_build(ui, self, &self->record);
    if( record_gone(ui, self) )
        return;
    /* Clean again (a save, an undo back): what is now is the new "before". */
    if( !self->have_base || !record_dirty(ui, self) )
    {
        record_build(ui, self, &self->base);
        self->have_base = 1;
    }
    self->built_seq = ui->editor ? ui->editor->last_cmd_seq : 0;
    self->built = 1;
    self->visible_valid = 0;
    /* Row indices move when a field comes or goes: the pick is its name. */
    if( self->picked >= 0 )
    {
        self->picked = -1;
        for( int r = 0; r < self->record.row_count && self->picked < 0; r++ )
        {
            char name[EDITOR_CMD_NAME_MAX * 2];
            Editor_CfgRecordRowName(&self->record.rows[r], name, sizeof(name));
            if( strcmp(name, self->picked_name) == 0 )
                self->picked = r;
        }
    }

    record_target_show(ui, self);
    {
        /* A label's text holds a whole sentence (and wraps at the panel's
         * width); 64 bytes cut this one at "...; 2 la" (R8's defect). */
        char line[TORIRS_CHROME_INPUT_MAX];
        int stated = 0;
        for( int r = 0; r < self->record.row_count; r++ )
        {
            char name[EDITOR_CMD_NAME_MAX * 2];
            size_t stem;

            if( self->record.rows[r].stated )
            {
                stated++;
                continue;
            }
            /* A slot (`multinpc3`, `model2`) is stated when the block states
             * its list key whole (`multinpc=...`, `patrol=empty`). */
            Editor_CfgRecordRowName(&self->record.rows[r], name, sizeof(name));
            stem = strlen(name);
            while( stem > 0 && name[stem - 1] >= '0' && name[stem - 1] <= '9' )
                stem--;
            if( stem == 0 || stem == strlen(name) )
                continue;
            name[stem] = '\0';
            for( int k = 0; k < self->record.row_count; k++ )
            {
                char other[EDITOR_CMD_NAME_MAX * 2];

                if( !self->record.rows[k].stated )
                    continue;
                Editor_CfgRecordRowName(&self->record.rows[k], other, sizeof(other));
                if( strcmp(other, name) == 0 )
                {
                    stated++;
                    break;
                }
            }
        }
        snprintf(line, sizeof(line), "Record %s:%s in %s: %d fields stated, %d more in fields/%s.ini", self->type,
            self->name, self->file[0] ? record_basename(self->file) : "no listed file yet", stated,
            self->record.row_count - stated, self->type);
        ToriRSChrome_SetText(ui->chrome, self->row_title, line);
    }
    self->changed_count = Editor_CfgRecordRemovedSince(&self->record, &self->base);
    self->needs_client = 0;
    for( int r = 0; r < self->record.row_count; r++ )
        if( Editor_CfgRecordRowChanged(&self->record, r, &self->base) )
        {
            self->changed_count++;
            self->needs_client |= self->record.rows[r].client_side;
        }
    {
        char line[TORIRS_CHROME_LABEL_MAX];
        if( self->changed_count == 0 )
            snprintf(line, sizeof(line), "clean");
        else
            snprintf(line, sizeof(line), "dirty, %d field%s%s", self->changed_count,
                self->changed_count == 1 ? "" : "s", self->needs_client ? "   needs a client pack on RUN" : "");
        ToriRSChrome_SetText(ui->chrome, self->label_dirty, line);
    }
    record_report(ui, self);
}

static void
record_fresh(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    if( ui->editor )
    {
        int const dirty = record_dirty(ui, self);

        if( self->was_dirty && !dirty && self->saved_seen != ui->editor->saved_serial )
        {
            record_saved(ui, self);
            self->built = 0;
        }
        self->was_dirty = dirty;
        self->saved_seen = ui->editor->saved_serial;
    }
    if( !self->built || (ui->editor && self->built_seq != ui->editor->last_cmd_seq) )
        record_resolve(ui, self);
}

/* ---- the tab's rows ------------------------------------------------------------------ */

/** The role of the tab showing (enum Editor_RecordTab). */
static int
record_tab_role(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    int tab = ToriRSChrome_PanelActiveTab(ui->chrome, self->panel);

    if( tab < 0 || tab >= self->tab_count )
        tab = 0;
    if( self->tab_count == 0 )
        return EDITOR_RECORD_TAB_FIELDS;
    return self->tab_roles[tab];
}

static void
record_layout(
    struct EditorUi* ui,
    struct RecordPanel* self);

static void
record_select_row(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int r);

/**
 * No row is picked: the list highlights none and the typed editor is empty.
 *
 * R7 (2026-11-09): a Find that hid the picked row left that row's Field and
 * Value in the boxes while the list went on highlighting whatever now stood
 * at its index, and Set field wrote the OLD field -- an npc was renamed
 * "Talk-to" that way. So the boxes are the highlighted row's or they are
 * empty, and Set field / Remove field are disabled while they are (the
 * tick's record_typed_follow).
 */
static void
record_editor_clear(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    self->picked = -1;
    self->picked_name[0] = '\0';
    self->loaded_value[0] = '\0';
    self->loaded_stated = 0;
    self->editor_kind = EDITOR_CFG_FIELD_TEXT;
    self->pick_count = 0;
    self->pick_query[0] = '\0';
    self->pick_busy = 0;
    ToriRSChrome_VListSetSelected(ui->chrome, self->list, -1);
    ToriRSChrome_VListSetCount(ui->chrome, self->list_pick, 0);
    ToriRSChrome_SetText(ui->chrome, self->input_field, "");
    ToriRSChrome_SetText(ui->chrome, self->input_param, "");
    ToriRSChrome_SetText(ui->chrome, self->input_value, "");
    ToriRSChrome_SetText(ui->chrome, self->label_field, "");
    ToriRSChrome_SetText(ui->chrome, self->row_hint, "Pick a field in the list to edit it, or type a new key in Field.");
    record_layout(ui, self);
}

static void
record_visible_build(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    int const role = record_tab_role(ui, self);
    const char* find = ToriRSChrome_Text(ui->chrome, self->input_find);
    int const changed_only = ToriRSChrome_Checked(ui->chrome, self->check_changed);
    int const tab = ToriRSChrome_PanelActiveTab(ui->chrome, self->panel);

    /* Another tab: its own rows from the top, nothing picked -- the pick
     * and the scroll of the last tab must not survive the switch (D7: the
     * row editor showed `wanderrange 5` while `multinpc2` was highlighted). */
    if( self->visible_valid && self->visible_tab != tab )
    {
        record_editor_clear(ui, self);
        ToriRSChrome_VListSetScroll(ui->chrome, self->list, 0);
    }
    find = find ? find : "";
    /* A Find typed down to ONE field is that field asked for: it is picked,
     * Field and Value ready, so "examine" + a new text + Set field is the
     * whole job (2026-11-11: a found row still wanted a click). Only when the
     * text changed -- an edit, an undo or a tab switch picks nothing. */
    int const find_typed = self->visible_valid && self->visible_tab == tab && find[0]
                           && strcmp(self->visible_find, find) != 0;
    self->visible_count = 0;
    if( role == EDITOR_RECORD_TAB_FIELDS )
    {
        /* The rows the block states first, in the record's order; then the
         * register's fields it does not state (the add rows). */
        for( int pass = 0; pass < 2; pass++ )
            for( int r = 0; r < self->record.row_count && self->visible_count < RECORD_ROWS_SHOWN; r++ )
            {
                int const stated = self->record.rows[r].stated;
                if( pass == 0 ? !stated : stated )
                    continue;
                if( !Editor_CfgRecordRowMatches(&self->record, r, find) )
                    continue;
                if( changed_only && !Editor_CfgRecordRowChanged(&self->record, r, &self->base) )
                    continue;
                self->visible[self->visible_count++] = r;
            }
    }
    self->visible_seq = self->built_seq;
    snprintf(self->visible_find, sizeof(self->visible_find), "%s", find);
    self->visible_changed = changed_only;
    self->visible_tab = ToriRSChrome_PanelActiveTab(ui->chrome, self->panel);
    self->visible_valid = 1;
    ToriRSChrome_VListSetCount(ui->chrome, self->list, self->visible_count);
    {
        int first;
        int shown;
        if( ToriRSChrome_VListWindow(ui->chrome, self->list, &first, &shown) )
            for( int r = first; r < first + shown; r++ )
                ToriRSChrome_VListSetRow(ui->chrome, self->list, r, "");
    }
    /* The picked row keeps its pick when it is still listed. When it is not
     * (the Find, the chip or an edit took it off the list) nothing is
     * picked: the chrome would otherwise go on highlighting whichever row
     * now stands at the old index, under the old row's Field and Value (R7). */
    self->picked = -1;
    if( find_typed && self->visible_count == 1 )
    {
        ToriRSChrome_VListSetSelected(ui->chrome, self->list, 0);
        record_select_row(ui, self, self->visible[0]);
        return;
    }
    if( !self->picked_name[0] )
    {
        ToriRSChrome_VListSetSelected(ui->chrome, self->list, -1);
        return;
    }
    for( int v = 0; v < self->visible_count; v++ )
    {
        char name[EDITOR_CMD_NAME_MAX * 2];
        Editor_CfgRecordRowName(&self->record.rows[self->visible[v]], name, sizeof(name));
        if( strcmp(name, self->picked_name) == 0 )
        {
            self->picked = self->visible[v];
            ToriRSChrome_VListSetSelected(ui->chrome, self->list, v);
        }
    }
    if( self->picked < 0 )
    {
        record_editor_clear(ui, self);
        return;
    }
    /* Still picked, but the row is not what the editor was loaded from (an
     * undo, a Set, another window's edit): load it again. */
    if( strcmp(self->record.rows[self->picked].value, self->loaded_value) != 0
        || self->record.rows[self->picked].stated != self->loaded_stated )
        record_select_row(ui, self, self->picked);
}

static void
record_visible_fresh(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const char* find = ToriRSChrome_Text(ui->chrome, self->input_find);
    if( !self->visible_valid || self->visible_seq != self->built_seq || strcmp(self->visible_find, find ? find : "") != 0
        || self->visible_changed != ToriRSChrome_Checked(ui->chrome, self->check_changed)
        || self->visible_tab != ToriRSChrome_PanelActiveTab(ui->chrome, self->panel) )
        record_visible_build(ui, self);
}

static void
record_row_cells(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int index,
    char* out,
    size_t out_size)
{
    const struct Editor_CfgRecordRow* row = &self->record.rows[index];
    char name[EDITOR_CMD_NAME_MAX * 2];
    char dim[EDITOR_CMD_VALUE_MAX + 96];
    const char* badge;
    int const changed = Editor_CfgRecordRowChanged(&self->record, index, &self->base);

    (void)ui;
    Editor_CfgRecordRowName(row, name, sizeof(name));
    if( row->stated )
    {
        badge = "stated";
        snprintf(dim, sizeof(dim), "%s", row->value);
    }
    else
    {
        badge = "register";
        snprintf(dim, sizeof(dim), "(not stated)%s%s", row->scope[0] ? "  " : "", row->scope);
    }
    if( row->issue )
    {
        size_t const at = strlen(dim);
        snprintf(dim + at, sizeof(dim) - at, "   %s", Editor_CfgRowIssueText(row->issue));
    }
    /* sprite, name, dim, keys, right (the source), mark. */
    snprintf(out, out_size, "%s" TORIRS_CHROME_CELL_SEP_STR "%s" TORIRS_CHROME_CELL_SEP_STR "%s" TORIRS_CHROME_CELL_SEP_STR
                            TORIRS_CHROME_CELL_SEP_STR "%s" TORIRS_CHROME_CELL_SEP_STR "%s",
        TORIRS_CHROME_CELL_NO_SPRITE, name, dim, badge, row->issue ? "!" : changed ? "*" : "");
}

/* ---- the typed editor ---------------------------------------------------------------- */

/** Show only the widgets of the tab's role and the picked row's kind. */
static void
record_layout(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    int const role = record_tab_role(ui, self);
    int const fields = role == EDITOR_RECORD_TAB_FIELDS;
    int const kind = self->editor_kind;
    int const value_kind = self->picked >= 0 ? self->record.rows[self->picked].value_kind : EDITOR_CFG_FIELD_TEXT;
    int const vk = kind == EDITOR_CFG_FIELD_PARAM ? value_kind : kind;
    struct ToriRSChrome* chrome = ui->chrome;

    ToriRSChrome_SetHidden(chrome, self->input_find, !fields);
    ToriRSChrome_SetHidden(chrome, self->check_changed, !fields);
    ToriRSChrome_SetHidden(chrome, self->label_dirty, !fields);
    ToriRSChrome_SetHidden(chrome, self->list, !fields);
    ToriRSChrome_SetHidden(chrome, self->label_field, !fields);
    ToriRSChrome_SetHidden(chrome, self->input_field, !fields);
    ToriRSChrome_SetHidden(chrome, self->input_param, !fields || kind != EDITOR_CFG_FIELD_PARAM);
    ToriRSChrome_SetHidden(chrome, self->input_value,
        !fields || vk == EDITOR_CFG_FIELD_BOOL || vk == EDITOR_CFG_FIELD_ENUM);
    ToriRSChrome_SetHidden(chrome, self->button_minus, !fields || vk != EDITOR_CFG_FIELD_NUMBER);
    ToriRSChrome_SetHidden(chrome, self->button_plus, !fields || vk != EDITOR_CFG_FIELD_NUMBER);
    ToriRSChrome_SetHidden(chrome, self->check_value, !fields || vk != EDITOR_CFG_FIELD_BOOL);
    ToriRSChrome_SetHidden(chrome, self->dropdown_value, !fields || vk != EDITOR_CFG_FIELD_ENUM);
    ToriRSChrome_SetHidden(chrome, self->list_pick,
        !fields || (vk != EDITOR_CFG_FIELD_NAME && kind != EDITOR_CFG_FIELD_PARAM));
    ToriRSChrome_SetHidden(chrome, self->label_target, !fields);
    ToriRSChrome_SetHidden(chrome, self->button_set, !fields);
    ToriRSChrome_SetHidden(chrome, self->button_remove, !fields);
    ToriRSChrome_SetHidden(chrome, self->row_hint, !fields);

    ToriRSChrome_SetHidden(chrome, self->input_list_find,
        role != EDITOR_RECORD_TAB_TRIGGERS && role != EDITOR_RECORD_TAB_SHELL);
    ToriRSChrome_SetHidden(chrome, self->list_triggers, role != EDITOR_RECORD_TAB_TRIGGERS);
    ToriRSChrome_SetHidden(chrome, self->button_trigger_open, role != EDITOR_RECORD_TAB_TRIGGERS);
    ToriRSChrome_SetHidden(chrome, self->button_check, role != EDITOR_RECORD_TAB_TRIGGERS);
    ToriRSChrome_SetHidden(chrome, self->button_triggers, role != EDITOR_RECORD_TAB_TRIGGERS);

    ToriRSChrome_SetHidden(chrome, self->label_shell, role != EDITOR_RECORD_TAB_SHELL);
    ToriRSChrome_SetHidden(chrome, self->list_shell, role != EDITOR_RECORD_TAB_SHELL);
    ToriRSChrome_SetHidden(chrome, self->button_shell, role != EDITOR_RECORD_TAB_SHELL);

    ToriRSChrome_SetHidden(chrome, self->input_uses_find, role != EDITOR_RECORD_TAB_USES);
    ToriRSChrome_SetHidden(chrome, self->label_uses, role != EDITOR_RECORD_TAB_USES);
    ToriRSChrome_SetHidden(chrome, self->list_uses, role != EDITOR_RECORD_TAB_USES);
    ToriRSChrome_SetHidden(chrome, self->button_uses_open, role != EDITOR_RECORD_TAB_USES);
}

/** The NAME picker's rows: the catalog's records of `kind` matching `text`. */
static void
record_pick_query(
    struct EditorUi* ui,
    struct RecordPanel* self,
    uint32_t kind,
    const char* text)
{
    struct EditorHost* host = record_host(ui);
    struct EditorHost_CatalogPage page;

    snprintf(self->pick_query, sizeof(self->pick_query), "%s", text);
    self->pick_kind = kind;
    self->pick_count = 0;
    self->pick_busy = 0;
    if( host && kind < TORIRSMAPED_CATALOG_KIND_COUNT )
    {
        enum EditorHost_Status status;
        memset(&page, 0, sizeof(page));
        status = Editor_HostMapEdCatalogQueryCached(host, kind, text, 0, 0, RECORD_PICKS_MAX, &page);
        self->pick_busy = status == EDITOR_HOST_BUSY;
        if( status == EDITOR_HOST_OK )
            for( int i = 0; i < page.row_count && self->pick_count < RECORD_PICKS_MAX; i++ )
            {
                if( strlen(page.rows[i].name) >= sizeof(self->picks[0]) )
                    continue;
                snprintf(self->picks[self->pick_count], sizeof(self->picks[0]), "%s", page.rows[i].name);
                snprintf(self->pick_dims[self->pick_count], sizeof(self->pick_dims[0]), "%s",
                    page.rows[i].display ? page.rows[i].display : "");
                self->pick_count++;
            }
        Editor_HostCatalogPageFree(&page);
    }
    ToriRSChrome_VListSetCount(ui->chrome, self->list_pick, self->pick_count);
    {
        int first;
        int shown;
        if( ToriRSChrome_VListWindow(ui->chrome, self->list_pick, &first, &shown) )
            for( int r = first; r < first + shown; r++ )
                ToriRSChrome_VListSetRow(ui->chrome, self->list_pick, r, "");
    }
}

/** The range tooltip of a NUMBER row, its step buttons' too. */
static void
record_number_tips(
    struct EditorUi* ui,
    struct RecordPanel* self,
    const struct Editor_CfgRegisterField* field)
{
    char tip[TORIRS_CHROME_LABEL_MAX];
    long long lo;
    long long hi;

    if( field && Editor_CfgRegisterRange(field, &lo, &hi) )
        snprintf(tip, sizeof(tip), "range %lld to %lld (fields/%s.ini)", lo, hi, self->type);
    else
        snprintf(tip, sizeof(tip), "a whole number; fields/%s.ini gives no range", self->type);
    ToriRSChrome_SetTooltip(ui->chrome, self->input_value, tip);
    ToriRSChrome_SetTooltip(ui->chrome, self->button_minus, tip);
    ToriRSChrome_SetTooltip(ui->chrome, self->button_plus, tip);
}

/**
 * The sentence under Set field / Remove field for row `r`: where the field
 * is stated and what changing it costs.
 *
 * R8 (2026-11-09): it was built in a label's 64 bytes and read "...the
 * client reads it: a chang". It is a paragraph now -- it wraps at the
 * panel's width -- and it is composed to fit a label's text whole: a long
 * path gives way to its file name, and that to a sentence with no name in
 * it, before anything is cut.
 */
static void
record_hint_row(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int r,
    const char* name)
{
    const struct Editor_CfgRecordRow* row = &self->record.rows[r];
    const char* client = row->client_side ? " The client reads it: RUN builds a client pack." : "";
    /* The packer wants every key of the type stated: Remove spells "not
     * set" as `default` when it is the key's only line (record_remove). */
    const char* spelled = row->stated ? " Remove field writes default there." : "";
    char hint[TORIRS_CHROME_INPUT_MAX];
    int written = -1;

    for( int pass = 0; pass < 2 && (written < 0 || (size_t)written >= sizeof(hint)); pass++ )
    {
        const char* file = self->file[0] ? self->file : "the record's block";
        if( pass == 1 )
            file = record_basename(file);
        if( row->stated )
            written = snprintf(hint, sizeof(hint), "%s is stated in %s%s%s.%s%s", name, file, row->issue ? "; " : "",
                Editor_CfgRowIssueText(row->issue), client, spelled);
        else
            written = snprintf(hint, sizeof(hint), "%s is not stated; Set field adds it to the record's block.%s", name,
                client);
    }
    if( written < 0 || (size_t)written >= sizeof(hint) )
        snprintf(hint, sizeof(hint), "%s%s%s",
            row->stated ? "Stated in the record's block." : "Not stated; Set field adds it.", client, spelled);
    ToriRSChrome_SetText(ui->chrome, self->row_hint, hint);
}

/** Row `r` (into record.rows) into the typed editor, "where it is stated",
 *  and the hint. */
static void
record_select_row(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int r)
{
    const struct Editor_CfgRecordRow* row;
    const struct Editor_CfgRegisterField* field;
    char name[EDITOR_CMD_NAME_MAX * 2];
    char head[TORIRS_CHROME_INPUT_MAX];

    if( r < 0 || r >= self->record.row_count )
        return;
    row = &self->record.rows[r];
    field = row->reg >= 0 ? &self->fields[row->reg] : NULL;
    self->picked = r;
    Editor_CfgRecordRowName(row, name, sizeof(name));
    snprintf(self->picked_name, sizeof(self->picked_name), "%s", name);
    snprintf(self->loaded_value, sizeof(self->loaded_value), "%s", row->value);
    self->loaded_stated = row->stated;
    self->editor_kind = row->kind;
    ToriRSChrome_SetText(ui->chrome, self->input_field, name);
    ToriRSChrome_SetText(ui->chrome, self->input_value, row->value);
    ToriRSChrome_SetText(ui->chrome, self->input_param, row->sub);
    ToriRSChrome_SetTooltip(ui->chrome, self->input_value, "the value Set writes");
    {
        int const vk = row->kind == EDITOR_CFG_FIELD_PARAM ? row->value_kind : row->kind;
        if( vk == EDITOR_CFG_FIELD_NUMBER )
            record_number_tips(ui, self, field);
        else if( vk == EDITOR_CFG_FIELD_BOOL )
            ToriRSChrome_SetChecked(ui->chrome, self->check_value,
                strcmp(row->value, "yes") == 0 || strcmp(row->value, "true") == 0 || strcmp(row->value, "1") == 0);
        else if( vk == EDITOR_CFG_FIELD_ENUM && field )
        {
            int selected = -1;
            self->word_count = Editor_CfgRegisterWords(field, self->words, RECORD_WORDS_MAX);
            for( int i = 0; i < self->word_count; i++ )
            {
                self->word_ptrs[i] = self->words[i];
                if( strcmp(self->words[i], row->value) == 0 )
                    selected = i;
            }
            ToriRSChrome_DropdownSetOptions(ui->chrome, self->dropdown_value, self->word_ptrs, self->word_count,
                selected);
        }
        if( vk == EDITOR_CFG_FIELD_NAME || row->kind == EDITOR_CFG_FIELD_PARAM )
        {
            /* A param's picker fills its name (the catalog's params); a name
             * field's, its value (the kind the register names). */
            self->pick_for_param = row->kind == EDITOR_CFG_FIELD_PARAM && vk != EDITOR_CFG_FIELD_NAME;
            if( self->pick_for_param )
                record_pick_query(ui, self, TORIRSMAPED_CATALOG_PARAM, row->sub);
            else
                record_pick_query(ui, self, record_kind_of(field ? Editor_CfgRegisterRefType(field) : ""), row->value);
        }
    }
    snprintf(head, sizeof(head), "%s   %s%s%s", name,
        Editor_CfgFieldKindName(row->kind == EDITOR_CFG_FIELD_PARAM ? row->value_kind : row->kind),
        row->kind != EDITOR_CFG_FIELD_PARAM ? ""
        : strcmp(row->key, "server_param") == 0 ? " param, server only (not in the client)"
                                                : " param (client and server)",
        field || strcmp(row->key, "server_param") == 0 ? "" : "   (not in the register)");
    ToriRSChrome_SetText(ui->chrome, self->label_field, head);
    record_hint_row(ui, self, r, name);
    record_layout(ui, self);
}

/** "param:<name>" | "key#N" | "key" -> (key, sub, occurrence). */
static int
record_parse_field(
    const char* text,
    char key[EDITOR_CMD_NAME_MAX],
    char sub[EDITOR_CMD_NAME_MAX],
    int* occurrence)
{
    const char* hash;

    *occurrence = 0;
    sub[0] = '\0';
    while( text && *text == ' ' )
        text++;
    assert(text);
    if( !text[0] || strlen(text) >= EDITOR_CMD_NAME_MAX || strchr(text, '=') || strchr(text, ' ') )
        return 0;
    if( strncmp(text, "param:", 6) == 0 )
    {
        if( !text[6] )
            return 0;
        snprintf(key, EDITOR_CMD_NAME_MAX, "param");
        snprintf(sub, EDITOR_CMD_NAME_MAX, "%s", text + 6);
        return 1;
    }
    /* The server's own param (docs/ORGANIZE.md, "The server's own params"). */
    if( strncmp(text, "server_param:", 13) == 0 )
    {
        if( !text[13] )
            return 0;
        snprintf(key, EDITOR_CMD_NAME_MAX, "server_param");
        snprintf(sub, EDITOR_CMD_NAME_MAX, "%s", text + 13);
        return 1;
    }
    hash = strchr(text, '#');
    if( hash )
    {
        char* end = NULL;
        long n = strtol(hash + 1, &end, 10);
        if( hash == text || !end || *end || n < 0 )
            return 0;
        *occurrence = (int)n;
        snprintf(key, EDITOR_CMD_NAME_MAX, "%.*s", (int)(hash - text), text);
        return 1;
    }
    snprintf(key, EDITOR_CMD_NAME_MAX, "%s", text);
    return 1;
}

/* The kind a param NEW to this record is written as (the owner's rule: every
 * `param=` line is in the world's client cache; docs/ORGANIZE.md, "The
 * server's own params"). Returns 1 with `why` set when it can only be
 * `server_param`, 0 when it is `param`, -1 (said) while the catalog's answer
 * is still on its way. On a labelled revision (Jagex's cache) a record's
 * `param` lines are exactly the params its cache states, so a param it does
 * not state yet is the server's; elsewhere a param no client cache holds (one
 * of ours: no id, or one in the server's band) is. */
static int
record_param_server_only(
    struct EditorUi* ui,
    struct RecordPanel* self,
    const char* name,
    const char** why)
{
    struct EditorHost* host = record_host(ui);
    const struct EditorHost_CatalogPage* page = NULL;
    enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;

    *why = NULL;
    if( !Editor_AllocActiveWorld() && Editor_AllocIsLabelledRevision(Editor_AllocPackRevconfigLabel()) )
    {
        *why = "Jagex's cache does not state it on this record";
        return 1;
    }
    if( !host )
        return 0;
    if( !Editor_HostMapEdAskQuery(host, TORIRSMAPED_CATALOG_PARAM, name, TORIRSMAPED_CATALOG_EXACT, 0, 1, &status,
            &page) )
    {
        Editor_UiStatus(ui, "Set: asking the catalog whether param %s is the server's; press Set again", name);
        return -1;
    }
    if( status == EDITOR_HOST_OK && page && page->row_count > 0
        && (page->rows[0].id < 0 || page->rows[0].id >= 0x01000000) )
    {
        *why = "server only (no client cache holds it)";
        return 1;
    }
    return 0;
}

static int
record_set(
    struct EditorUi* ui,
    struct RecordPanel* self,
    const char* key,
    const char* sub,
    int occurrence,
    const char* value)
{
    struct Editor_Cmd commands[2];
    int count;

    if( !self->open )
    {
        Editor_UiStatus(ui, "%s refused: no record is open in the Record panel", value[0] ? "Set" : "Remove");
        return -1;
    }
    record_fresh(ui, self);
    if( !self->open )
    {
        Editor_UiStatus(ui, "%s refused: %s %s is gone, so there is no record to write it to", value[0] ? "Set" : "Remove",
            self->type, self->name);
        return -1;
    }
    count = Editor_CfgRecordFieldCommands(&self->record, key, sub, occurrence, value, commands, 2);
    if( count < 0 )
    {
        Editor_UiStatus(ui, "%s refused: %s%s%s cannot be written that way (a key or value the config grammar refuses)",
            value[0] ? "Set" : "Remove", key, sub[0] ? ":" : "", sub);
        return -1;
    }
    if( count == 0 )
    {
        Editor_UiLog(ui, "editor: %s%s%s: nothing to change", key, sub[0] ? ":" : "", sub);
        return 0;
    }
    count = edp_apply(ui, commands, count, "edit record");
    if( count > 0 )
    {
        record_resolve(ui, self);
        Editor_UiLog(ui, "editor: %s %s: %s%s%s %s in %s (unsaved; Save writes it, RUN builds it)", self->type,
            self->name, key, sub[0] ? ":" : "", sub, value[0] ? "set" : "removed", commands[count - 1].doc_key);
        /* The bar too: the write went only to the console, so the bar kept
         * the sentence of whatever was done before (2026-11-11). */
        if( value[0] )
            Editor_UiStatus(ui, "Set %s %s: %s%s%s = %s (unsaved; Ctrl+Z undoes it)", self->type, self->name, key,
                sub[0] ? ":" : "", sub, value);
        else
            Editor_UiStatus(ui, "Removed %s%s%s from %s %s (unsaved; Ctrl+Z undoes it)", key, sub[0] ? ":" : "", sub,
                self->type, self->name);
    }
    return count;
}

/** The value the typed editor holds now. */
static void
record_editor_value(
    struct EditorUi* ui,
    struct RecordPanel* self,
    char* out,
    size_t out_size)
{
    int const vk = self->editor_kind == EDITOR_CFG_FIELD_PARAM && self->picked >= 0
                       ? self->record.rows[self->picked].value_kind
                       : self->editor_kind;
    const char* text = ToriRSChrome_Text(ui->chrome, self->input_value);

    if( vk == EDITOR_CFG_FIELD_BOOL )
    {
        /* The spelling the record already uses, else yes / no. */
        const char* old = self->picked >= 0 ? self->record.rows[self->picked].value : "";
        int const on = ToriRSChrome_Checked(ui->chrome, self->check_value);
        int const truthy = strcmp(old, "true") == 0 || strcmp(old, "false") == 0;
        snprintf(out, out_size, "%s", truthy ? (on ? "true" : "false") : (on ? "yes" : "no"));
        return;
    }
    if( vk == EDITOR_CFG_FIELD_ENUM && self->word_count > 0 )
    {
        int const at = ToriRSChrome_DropdownSelected(ui->chrome, self->dropdown_value);
        if( at >= 0 && at < self->word_count )
        {
            snprintf(out, out_size, "%s", self->words[at]);
            return;
        }
    }
    snprintf(out, out_size, "%s", text ? text : "");
}

/**
 * The stem of a numbered member of one of cachepack's INDEXED key families
 * ("model" for model3, "recol" for recol1s), or NULL for a key that states
 * itself -- op2 and stat3 are each their own key, number or not.
 *
 * The families are cachepack's (3rd/rscache/tools/cachepack/config/cp_npc.c,
 * cp_loc.c, cp_obj.c: the CP_KEY_INDEXED rows), restated here as of
 * 2026-11-09 because the editor does not link the packer. A family this
 * list lacks is not silent: its member gets `=default` beside its siblings
 * and the pack refuses the record by name ("a marker is the only line for
 * its key"), which is what says to add the stem here.
 */
static const char*
record_indexed_stem(
    const char* type,
    const char* key)
{
    static const char* const k_npc[] = { "model", "head", "headicon", "recol", "retex", "multinpc", NULL };
    static const char* const k_loc[] = { "shape",       "recol",      "retex",    "multiloc",
                                         "soundrandom", "randomanim", "campaign", NULL };
    static const char* const k_obj[] = { "recol", "retex", NULL };
    const char* const* stems = strcmp(type, "npc") == 0   ? k_npc
                               : strcmp(type, "loc") == 0 ? k_loc
                               : strcmp(type, "obj") == 0 ? k_obj
                                                          : NULL;

    for( ; stems && *stems; stems++ )
    {
        size_t const length = strlen(*stems);
        if( strncmp(key, *stems, length) == 0 && key[length] >= '0' && key[length] <= '9' )
            return *stems;
    }
    return NULL;
}

/** The FIELD lines of `block` that are members of the indexed family `stem`
 *  (the stem and a digit), `key`'s own lines left out. */
static int
record_family_others(
    const struct Editor_CfgBlock* block,
    const char* stem,
    const char* key)
{
    size_t const stem_length = strlen(stem);
    size_t const key_length = strlen(key);
    int others = 0;

    for( int i = 0; i < block->line_count; i++ )
    {
        const struct Editor_CfgLine* line = &block->lines[i];
        const char* text = block->text + line->start;
        if( line->kind != EDITOR_CFG_LINE_FIELD || line->part <= stem_length )
            continue;
        if( strncmp(text, stem, stem_length) != 0 || text[stem_length] < '0' || text[stem_length] > '9' )
            continue;
        if( line->part == key_length && strncmp(text, key, key_length) == 0 )
            continue;
        others++;
    }
    return others;
}

/**
 * Remove field: out of the record's block.
 *
 * The record's file states it whole, and "whole" is cachepack's rule: every
 * block states every key of its type, the client's and the server's alike
 * (`server_keys = stated`, the default) -- "no `respawnrate` line -- every
 * key is stated, `respawnrate=default` when the record does not set it". A
 * block with the line taken out fails the pack, for a server key as for a
 * client key (2026-12-16: giantspider1 without `respawnrate`, and without
 * `op1`, each refused by `cachepack pack --server-only`), so Remove writes
 * what "not set" is spelled as:
 *
 *   the key's only line      its value becomes `default`; for a param the
 *                            whole line does (`param=default`: the marker
 *                            is the key's, not the param's)
 *   one of several lines     the line goes and the others keep the key
 *                            stated: a list key stated more than once
 *                            (`param`, `condop`), or a numbered member of an
 *                            indexed family beside its siblings (`model3`
 *                            beside `model1`). A marker must be the only
 *                            line for its key, so `=default` there would be
 *                            refused too.
 *
 * The status bar says which happened. Returns 1 when the block changed.
 */
static int
record_remove(
    struct EditorUi* ui,
    struct RecordPanel* self,
    const char* key,
    const char* sub,
    int occurrence)
{
    struct Editor_Cmd commands[2];
    char field[EDITOR_CMD_NAME_MAX * 2 + 8];
    char file[EDITOR_DOC_KEY_MAX];
    const char* stem;
    int row;
    int count;

    record_fresh(ui, self);
    if( !self->open )
    {
        Editor_UiStatus(ui, "Remove refused: %s %s is gone, so there is nothing to take out", self->type, self->name);
        return 0;
    }
    snprintf(field, sizeof(field), "%s%s%s", key, sub[0] ? ":" : "", sub);
    /* The file's name is copied: an edit below resolves the record again,
     * and the sentence that follows is said after it. */
    snprintf(file, sizeof(file), "%s", self->file[0] ? record_basename(self->file) : "the record's block");

    if( strcmp(key, "param") == 0 && !sub[0] )
    {
        Editor_UiStatus(ui, "Remove refused: param=default already says this record sets no params");
        return 0;
    }
    /* Only a statement the block makes: Remove never adds a line. */
    row = Editor_CfgRecordFindRow(&self->record, key, sub, occurrence);
    if( !self->record.present || row < 0 || Editor_CfgRecordStates(&self->record, row, NULL, 0) < 0 )
    {
        Editor_UiStatus(ui, "Remove: %s does not state %s, so there is nothing to take out", file, field);
        return 0;
    }
    stem = record_indexed_stem(self->type, key);
    if( Editor_CfgBlockFieldCount(&self->record.block, key) > 1
        || (stem && record_family_others(&self->record.block, stem, key) > 0) )
    {
        /* Other lines keep the key stated: the line itself goes. `stem` is
         * a static string and `key` the caller's, so both outlive the
         * resolve inside record_set. */
        count = record_set(ui, self, key, sub, occurrence, "");
        if( count > 0 )
            Editor_UiStatus(ui, "Removed that %s line from %s: its other %s lines keep the key stated. Unsaved.", field, file,
                stem ? stem : key);
        return count > 0;
    }

    /* The key's only line: `default`, the packer's spelling of "not set". */
    count = Editor_CfgRecordFieldCommands(&self->record, key, sub, occurrence, "default", commands, 2);
    if( count < 0 )
    {
        Editor_UiStatus(ui, "Remove refused: %s cannot be written as default in %s", field, file);
        return 0;
    }
    if( count == 0 )
    {
        Editor_UiStatus(ui, "Remove: %s is already default in %s (a record's block states every key of its type)",
            field, file);
        return 0;
    }
    /* A param's marker is the whole value: `param=default`, never
     * `param=<name>,default`, which would be a param whose value is the
     * word. */
    if( sub[0] )
        snprintf(commands[count - 1].u.cfg_field.after, sizeof(commands[count - 1].u.cfg_field.after), "default");
    count = edp_apply(ui, commands, count, "edit record");
    if( count <= 0 )
    {
        Editor_UiStatus(ui, "Remove refused: the editor server did not take %s=default for %s (see the Console)", key, file);
        return 0;
    }
    record_resolve(ui, self);
    Editor_UiLog(ui, "editor: %s %s: %s set to default in %s (unsaved; Save writes it, RUN builds it)", self->type,
        self->name, field, commands[count - 1].doc_key);
    Editor_UiStatus(ui, "%s is now default in %s: a record's block states every key of its type, so Remove "
                        "writes %s=default. Unsaved.",
        field, file, key);
    return 1;
}

/** Set field (`remove` 0) or Remove field (1), from the editor. */
static int
record_set_from_editor(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int remove)
{
    char key[EDITOR_CMD_NAME_MAX];
    char sub[EDITOR_CMD_NAME_MAX];
    char value[EDITOR_CMD_VALUE_MAX];
    int occurrence;
    const struct Editor_CfgRegisterField* field = NULL;
    int vk = EDITOR_CFG_FIELD_TEXT;
    const char* typed = ToriRSChrome_Text(ui->chrome, self->input_field);
    const char* verb = remove ? "Remove" : "Set";

    /* Nothing picked and nothing typed: the buttons are disabled then, and
     * a caller that reaches here anyway hears why (R7). */
    if( !typed[0] )
    {
        Editor_UiStatus(ui, "%s refused: pick a field in the list first (or type a new key in Field)", verb);
        return 0;
    }
    if( !record_parse_field(typed, key, sub, &occurrence) )
    {
        Editor_UiStatus(ui, "%s refused: Field is `key`, `key#N`, `param:<name>` or `server_param:<name>`", verb);
        return 0;
    }
    if( self->editor_kind == EDITOR_CFG_FIELD_PARAM && (strcmp(key, "param") == 0 || strcmp(key, "server_param") == 0) )
    {
        /* The two-column row: the name column names the param. */
        const char* param = ToriRSChrome_Text(ui->chrome, self->input_param);
        if( !param || !param[0] || strlen(param) >= EDITOR_CMD_NAME_MAX || strchr(param, ',') )
        {
            Editor_UiStatus(ui, "%s refused: a param row needs a param name (no comma)", verb);
            return 0;
        }
        snprintf(sub, sizeof(sub), "%s", param);
    }
    value[0] = '\0';
    if( !remove )
    {
        record_editor_value(ui, self, value, sizeof(value));
        if( !value[0] )
        {
            Editor_UiStatus(ui, "Set refused: type a value (Remove field takes a field out)");
            return 0;
        }
        if( self->picked >= 0 )
        {
            const struct Editor_CfgRecordRow* row = &self->record.rows[self->picked];
            field = row->reg >= 0 ? &self->fields[row->reg] : NULL;
            vk = row->kind == EDITOR_CFG_FIELD_PARAM ? row->value_kind : row->kind;
        }
        if( field )
        {
            int const issue = Editor_CfgValueIssue(field, vk, value);
            if( issue != EDITOR_CFG_ISSUE_NONE )
            {
                long long lo;
                long long hi;
                if( issue == EDITOR_CFG_ISSUE_OUT_OF_RANGE && Editor_CfgRegisterRange(field, &lo, &hi) )
                    Editor_UiStatus(ui, "Set refused: %s = %s is out of range (%lld to %lld, fields/%s.ini)", key, value,
                        lo, hi, self->type);
                else
                    Editor_UiStatus(ui, "Set refused: %s = %s is %s (fields/%s.ini)", sub[0] ? sub : key, value,
                        Editor_CfgRowIssueText(issue), self->type);
                return 0;
            }
        }
    }
    if( remove )
        return record_remove(ui, self, key, sub, occurrence);
    /* A param new to the record (no `param` line states it: the register's
     * unstated rows do not count): its kind follows from the param. */
    const char* server_why = NULL;
    int const param_row = Editor_CfgRecordFindRow(&self->record, "param", sub, 0);
    int const server_row = Editor_CfgRecordFindRow(&self->record, "server_param", sub, 0);
    if( strcmp(key, "param") == 0 && sub[0] && (param_row < 0 || !self->record.rows[param_row].stated) )
    {
        int const server = server_row >= 0 && self->record.rows[server_row].stated
                               ? 1
                               : record_param_server_only(ui, self, sub, &server_why);
        if( server < 0 )
            return 0;
        if( server )
            snprintf(key, sizeof(key), "server_param");
    }
    {
        int const applied = record_set(ui, self, key, sub, occurrence, value);
        if( applied > 0 && server_why )
            Editor_UiStatus(ui, "Set %s %s: param %s is %s: written as server_param (the server's alone)",
                self->type, self->name, sub, server_why);
        /* A key typed by hand is a row now: it becomes the pick, so the
         * list highlights what was just written (when this tab lists it). */
        if( applied > 0 && self->picked < 0 )
        {
            int const row = Editor_CfgRecordFindRow(&self->record, key, sub, occurrence);
            if( row >= 0 )
                Editor_CfgRecordRowName(&self->record.rows[row], self->picked_name, sizeof(self->picked_name));
        }
        return applied >= 0;
    }
}

/** A step button: the value +/- 1, kept in the register's range. */
static void
record_step(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int delta)
{
    const char* text = ToriRSChrome_Text(ui->chrome, self->input_value);
    char* end = NULL;
    long long value = strtoll(text ? text : "", &end, 10);
    long long lo;
    long long hi;
    char out[32];
    const struct Editor_CfgRegisterField* field =
        self->picked >= 0 && self->record.rows[self->picked].reg >= 0 ? &self->fields[self->record.rows[self->picked].reg]
                                                                      : NULL;

    if( !text || !text[0] || !end || *end )
    {
        Editor_UiStatus(ui, "Step refused: the value is not a whole number");
        return;
    }
    value += delta;
    if( field && Editor_CfgRegisterRange(field, &lo, &hi) && (value < lo || value > hi) )
    {
        Editor_UiStatus(ui, "Step refused: %lld is past the range (%lld to %lld)", value, lo, hi);
        return;
    }
    snprintf(out, sizeof(out), "%lld", value);
    ToriRSChrome_SetText(ui->chrome, self->input_value, out);
}

/* ---- the record's actions --------------------------------------------------------------- */

/** Find in world for the open record: the Catalog's (every placement of the
 *  loc in the open squares, selected, the camera on the first), with the
 *  record made the pick first. The pick would arm the Place tool; Find
 *  selects, so the tool is left as it was. */
static void
record_find_in_world(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    enum Editor_Tool const tool = ui->tools.tool;

    if( !self->open )
    {
        Editor_UiStatus(ui, "Find in world refused: open a record first");
        return;
    }
    if( self->kind != TORIRSMAPED_CATALOG_LOC )
    {
        Editor_UiStatus(ui, "Find in world refused: %s:%s is not a loc (spawns are in the Spawns panel)", self->type,
            self->name);
        return;
    }
    if( !Editor_Catalog_PickRecord(ui, self->kind, self->name) )
        return;
    if( ui->tools.tool != tool )
        Editor_UiSetTool(ui, tool);
    (void)Editor_Catalog_FindInWorld(ui);
}

/**
 * Show in Explorer / Finder: the file the tab in front is about. Fields
 * shows the record's file; Triggers the picked trigger's script, else the
 * folder the record's own script goes in (EDITOR_WORLDFILE_EDITED); Where
 * used the picked use's file. Anything else: the record's file. The Triggers
 * panel does the showing: it holds the content root.
 */
static void
record_reveal(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    char path[EDITOR_DOC_KEY_MAX + 320];
    int const role = record_tab_role(ui, self);

    if( !Editor_UiPanelSelf(ui, "triggers") )
    {
        Editor_UiStatus(ui, "%s refused: this window has no Triggers panel, which holds the content folder",
            EDITOR_REVEAL_CAPTION);
        return;
    }
    path[0] = '\0';
    if( role == EDITOR_RECORD_TAB_TRIGGERS )
    {
        int const v = ToriRSChrome_VListSelected(ui->chrome, self->list_triggers);
        char root[EDITOR_HOST_SERVER_ROOT_MAX];
        if( v >= 0 && v < self->trigger_shown_count )
            snprintf(path, sizeof(path), "%s", self->triggers[self->trigger_shown[v]].rel);
        else if( Editor_HostServerRoot(NULL, root, sizeof(root)) && self->name[0]
                 && Editor_WorldFile(root, EDITOR_WORLDFILE_EDITED, self->name, "rs2", path, sizeof(path)) )
        {
            /* The folder the record's own script goes in. */
            char* const slash = strrchr(path, '/');
            assert(slash);
            *slash = '\0';
        }
    }
    else if( role == EDITOR_RECORD_TAB_USES )
    {
        int const v = ToriRSChrome_VListSelected(ui->chrome, self->list_uses);
        if( v >= 0 && v < self->uses_visible_count )
            snprintf(path, sizeof(path), "%s", self->uses[self->uses_visible[v]].path);
    }
    if( !path[0] )
    {
        if( !self->open )
        {
            Editor_UiStatus(ui, "%s refused: open a record first", EDITOR_REVEAL_CAPTION);
            return;
        }
        if( !self->file[0] )
        {
            Editor_UiStatus(ui, "%s refused: no listed file states %s:%s yet (a save makes one)", EDITOR_REVEAL_CAPTION,
                self->type, self->name);
            return;
        }
        /* The record's file, from the content root. */
        snprintf(path, sizeof(path), "%s", self->file);
    }
    (void)Editor_Triggers_Reveal(ui, path);
}

/* ---- Triggers, Shell, Where used ------------------------------------------------------ */

/** 1 when `find` is empty or a part of `text`, ignoring ASCII case. */
static int
record_list_matches(
    const char* text,
    const char* find)
{
    size_t const length = strlen(find);

    if( length == 0 )
        return 1;
    for( const char* at = text; *at; at++ )
    {
        size_t i = 0;
        while( i < length && at[i] && tolower((unsigned char)at[i]) == tolower((unsigned char)find[i]) )
            i++;
        if( i == length )
            return 1;
    }
    return 0;
}

static void
record_trigger_row(
    const struct Editor_ScriptRef* ref,
    char* out,
    size_t out_size)
{
    snprintf(out, out_size, "[%s,%s]  %s:%d%s", ref->kind, ref->subject, record_basename(ref->rel), ref->line,
        ref->unsaved ? " (unsaved)" : "");
}

/** The Triggers list: the triggers the Find leaves. */
static void
record_triggers_show(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const char* find = ToriRSChrome_Text(ui->chrome, self->input_list_find);

    find = find ? find : "";
    self->trigger_shown_count = 0;
    for( int r = 0; r < self->trigger_count; r++ )
    {
        char row[TORIRS_CHROME_INPUT_MAX];
        record_trigger_row(&self->triggers[r], row, sizeof(row));
        if( record_list_matches(row, find) )
            self->trigger_shown[self->trigger_shown_count++] = r;
    }
    ToriRSChrome_VListSetCount(ui->chrome, self->list_triggers, self->trigger_shown_count);
    for( int v = 0; v < self->trigger_shown_count; v++ )
    {
        char row[TORIRS_CHROME_INPUT_MAX];
        record_trigger_row(&self->triggers[self->trigger_shown[v]], row, sizeof(row));
        ToriRSChrome_VListSetRow(ui->chrome, self->list_triggers, v, row);
    }
    snprintf(self->list_find, sizeof(self->list_find), "%s", find);
}

static void
record_triggers_fill(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    self->trigger_count =
        Editor_UiPanelSelf(ui, "triggers") ? Editor_Triggers_ForSubject(ui, self->name, self->triggers, RECORD_TRIGGERS_MAX)
                                           : 0;
    record_triggers_show(ui, self);
}

static void
record_shell_row(
    const struct Builder_Shell* shell,
    int slot,
    char* out,
    size_t out_size)
{
    char value[32];

    Builder_ShellSlotValueLabel(shell, slot, value, sizeof(value));
    snprintf(out, out_size, "%-12s %s", value,
        Builder_ShellSlotHidden(&shell->slots[slot]) ? "(hidden)" : shell->slots[slot].child);
}

/** The Shell list: the slots the Find leaves (a shell can have 520 slots;
 *  the Find matches a slot's value or its child's name). */
static void
record_shell_show(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const char* find = ToriRSChrome_Text(ui->chrome, self->input_list_find);

    find = find ? find : "";
    self->shell_shown_count = 0;
    if( self->is_shell )
        for( int s = 0; s < self->shell->slot_count; s++ )
        {
            char row[TORIRS_CHROME_INPUT_MAX];
            record_shell_row(self->shell, s, row, sizeof(row));
            if( record_list_matches(row, find) )
                self->shell_shown[self->shell_shown_count++] = s;
        }
    ToriRSChrome_VListSetCount(ui->chrome, self->list_shell, self->shell_shown_count);
    for( int v = 0; v < self->shell_shown_count; v++ )
    {
        char row[TORIRS_CHROME_INPUT_MAX];
        record_shell_row(self->shell, self->shell_shown[v], row, sizeof(row));
        ToriRSChrome_VListSetRow(ui->chrome, self->list_shell, v, row);
    }
    snprintf(self->list_find, sizeof(self->list_find), "%s", find);
}

static void
record_shell_fill(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    /* The whole sentence: 64 bytes cut "...Shell editor... makes it one". */
    char line[TORIRS_CHROME_INPUT_MAX];
    self->is_shell = 0;
    if( (self->kind == TORIRSMAPED_CATALOG_LOC || self->kind == TORIRSMAPED_CATALOG_NPC) && self->record.present )
        self->is_shell = Builder_ShellParse(self->shell,
            self->kind == TORIRSMAPED_CATALOG_LOC ? BUILDER_SUBJECT_LOC : BUILDER_SUBJECT_NPC,
            self->record.block.text, self->record.block.length);
    if( !self->is_shell )
    {
        snprintf(line, sizeof(line), "%s:%s is not a shell (no multivar / multiloc); Shell editor... makes it one",
            self->type, self->name);
        ToriRSChrome_SetText(ui->chrome, self->label_shell, line);
        ToriRSChrome_VListSetCount(ui->chrome, self->list_shell, 0);
        return;
    }
    {
        char summary[TORIRS_CHROME_LABEL_MAX];
        Builder_ShellSummary(self->shell, summary, sizeof(summary));
        snprintf(line, sizeof(line), "%s %s, %d slot%s: %s", self->shell->var_kind == BUILDER_SHELL_VAR_VARBIT ? "varbit"
                                                                                                         : "varp",
            self->shell->var, self->shell->slot_count, self->shell->slot_count == 1 ? "" : "s", summary);
        ToriRSChrome_SetText(ui->chrome, self->label_shell, line);
    }
    record_shell_show(ui, self);
}

static void
record_uses_reset(struct RecordPanel* self)
{
    self->use_count = 0;
    self->uses_dropped = 0;
    self->uses_cursor = 0;
    if( self->uses_ticket )
        self->uses_ticket_dropped = self->uses_ticket;
    self->uses_ticket = 0;
    self->uses_searching = 0;
    self->uses_started = 0;
    self->uses_files_done = 0;
    self->uses_files_total = 0;
    self->uses_built = 0;
}

static int
record_use_matches(
    const struct RecordUse* use,
    const char* find)
{
    const char* p = find;

    for( ;; )
    {
        const char* b;
        char term[64];
        size_t n;

        while( *p == ' ' )
            p++;
        if( !*p )
            return 1;
        b = p;
        while( *p && *p != ' ' )
            p++;
        n = (size_t)(p - b) < sizeof(term) - 1 ? (size_t)(p - b) : sizeof(term) - 1;
        memcpy(term, b, n);
        term[n] = '\0';
        if( !strstr(use->path, term) && !strstr(use->text, term)
            && !strstr(ToriRSMapEdCatalog_UseName(use->view.use), term) )
            return 0;
    }
}

static void
record_uses_build(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const char* find = ToriRSChrome_Text(ui->chrome, self->input_uses_find);
    char line[TORIRS_CHROME_LABEL_MAX];

    find = find ? find : "";
    self->uses_visible_count = 0;
    for( int i = 0; i < self->use_count; i++ )
        if( record_use_matches(&self->uses[i], find) )
            self->uses_visible[self->uses_visible_count++] = i;
    snprintf(self->uses_find, sizeof(self->uses_find), "%s", find);
    self->uses_built = 1;
    ToriRSChrome_VListSetCount(ui->chrome, self->list_uses, self->uses_visible_count);
    {
        int first;
        int shown;
        if( ToriRSChrome_VListWindow(ui->chrome, self->list_uses, &first, &shown) )
            for( int r = first; r < first + shown; r++ )
                ToriRSChrome_VListSetRow(ui->chrome, self->list_uses, r, "");
    }
    if( !record_host(ui) || !(ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG_USES) )
        snprintf(line, sizeof(line), "Where used needs the editor server's catalog (CATALOG_USES)");
    else if( self->uses_searching )
        snprintf(line, sizeof(line), "searching: %u of %u files, %d use%s so far", self->uses_files_done,
            self->uses_files_total, self->use_count, self->use_count == 1 ? "" : "s");
    else if( self->uses_visible_count == self->use_count )
        snprintf(line, sizeof(line), "%d use%s of %s:%s (%u files read)%s", self->use_count,
            self->use_count == 1 ? "" : "s", self->type, self->name, self->uses_files_total,
            self->uses_dropped ? "; more than the list holds" : "");
    else
        snprintf(line, sizeof(line), "%d of %d uses", self->uses_visible_count, self->use_count);
    ToriRSChrome_SetText(ui->chrome, self->label_uses, line);
}

/** One slice of CATALOG_USES: the server reads a few milliseconds of files. */
static void
record_uses_step(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    struct EditorHost* host = record_host(ui);
    struct EditorHost_CatalogUses answer;
    enum EditorHost_Status status;

    if( !host || !(ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG_USES) )
    {
        self->uses_searching = 0;
        self->uses_started = 1;
        return;
    }
    if( self->uses_ticket_dropped )
    {
        Editor_HostMapEdRequestRelease(host, self->uses_ticket_dropped);
        self->uses_ticket_dropped = 0;
    }
    /* One slice at a time, never waited for: begun, then taken on a later
     * frame (the tick calls this each frame while searching). */
    if( !self->uses_ticket )
    {
        self->uses_ticket = Editor_HostMapEdCatalogUsesBegin(host, self->kind, self->name, self->uses_cursor);
        if( Editor_HostMapEdEmbedServer(host) != NULL )
            (void)Editor_HostMapEdPump(host); /* in this process: answered now */
    }
    memset(&answer, 0, sizeof(answer));
    if( !Editor_HostMapEdCatalogUsesTake(host, self->uses_ticket, &status, &answer) )
        return;
    self->uses_ticket = 0;
    if( status != EDITOR_HOST_OK && status != EDITOR_HOST_ABSENT )
    {
        Editor_UiStatus(ui, "Where used stopped: the catalog answered %d", (int)status);
        self->uses_searching = 0;
        Editor_HostCatalogUsesFree(&answer);
        return;
    }
    for( int i = 0; i < answer.row_count; i++ )
    {
        struct RecordUse* use;
        if( self->use_count >= RECORD_USES_MAX )
        {
            self->uses_dropped++;
            continue;
        }
        use = &self->uses[self->use_count++];
        snprintf(use->path, sizeof(use->path), "%s", answer.rows[i].path);
        snprintf(use->text, sizeof(use->text), "%s", answer.rows[i].text);
        use->view = answer.rows[i];
        use->view.path = use->path;
        use->view.text = use->text;
    }
    self->uses_cursor = answer.next_cursor;
    self->uses_files_done = answer.files_done;
    self->uses_files_total = answer.files_total;
    self->uses_searching = answer.next_cursor != 0;
    self->uses_built = 0;
    Editor_HostCatalogUsesFree(&answer);
}

static void
record_use_cells(
    const struct RecordUse* use,
    char* out,
    size_t out_size)
{
    char where[300];
    char right[16];

    if( use->view.line > 0 )
        snprintf(where, sizeof(where), "%s:%u", record_basename(use->path), use->view.line);
    else
        snprintf(where, sizeof(where), "%s", record_basename(use->path));
    snprintf(right, sizeof(right), "%u", use->view.count);
    snprintf(out, out_size, "%s" TORIRS_CHROME_CELL_SEP_STR "%s: %s" TORIRS_CHROME_CELL_SEP_STR "%s"
                            TORIRS_CHROME_CELL_SEP_STR TORIRS_CHROME_CELL_SEP_STR "%s",
        TORIRS_CHROME_CELL_NO_SPRITE, ToriRSMapEdCatalog_UseName(use->view.use),
        use->view.use == TORIRSMAPED_USE_MORE ? "more lines" : use->text, where, right);
}

/** A use row's file in the user's editor (a script under scripts/, its path
 *  from the content root). */
static void
record_use_open(
    struct EditorUi* ui,
    struct RecordPanel* self,
    int index)
{
    const struct RecordUse* use = &self->uses[index];

    if( Editor_UiPanelSelf(ui, "triggers") && Editor_ScriptPathValid(use->path) )
    {
        (void)Editor_Triggers_OpenInEditor(ui, use->path, (int)use->view.line);
        return;
    }
    Editor_UiStatus(ui, "Open refused: %s is not a script this window opens (%s:%u)", use->path, use->path,
        use->view.line);
}

/* ---- the frame ------------------------------------------------------------------------ */

/**
 * Keep the typed editor honest about what Set field would write (R7).
 *
 * A key typed into Field by hand is not the highlighted row's -- typing one
 * is how a field the list lacks is added -- so the highlight goes and the
 * typed text stays: the list never marks one field while Field names
 * another. And with no row picked and Field empty there is nothing to
 * write, so Set field and Remove field are disabled until there is.
 */
static void
record_typed_follow(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const char* typed = ToriRSChrome_Text(ui->chrome, self->input_field);
    int idle;

    if( self->picked >= 0 && strcmp(typed, self->picked_name) != 0 )
    {
        self->picked = -1;
        self->picked_name[0] = '\0';
        self->loaded_value[0] = '\0';
        self->loaded_stated = 0;
        self->editor_kind = EDITOR_CFG_FIELD_TEXT;
        ToriRSChrome_VListSetSelected(ui->chrome, self->list, -1);
        ToriRSChrome_SetText(ui->chrome, self->label_field, "a field typed by hand");
        ToriRSChrome_SetText(ui->chrome, self->row_hint,
            "Set field writes the key typed in Field to the record's block: a new key adds a field.");
        record_layout(ui, self);
    }
    idle = self->picked < 0 && !typed[0];
    ToriRSChrome_SetDisabled(ui->chrome, self->button_set, idle);
    ToriRSChrome_SetDisabled(ui->chrome, self->button_remove, idle);
}

static void
record_hints(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    edp_button_chord(ui, self->button_check, EDITOR_HK_FILE_CHECK_SCRIPTS);
    edp_button_chord(ui, self->button_triggers, EDITOR_HK_VIEW_TRIGGERS);
    edp_button_chord(ui, self->button_shell, EDITOR_HK_VIEW_SHELL);
    self->hint_serial = ui->hotkeys.serial;
}

/** How often a record opened while the catalog was being read asks again. */
#define RECORD_CATALOG_RETRY_MS 400
/** How often one whose documents are still on their way looks again. */
#define RECORD_DOCS_RETRY_MS 50

/** The record opened without its file (the catalog was still being read), or
 *  its documents are on their way: ask again, and reopen it once they are in. */
static void
record_retry(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const struct EditorHost_CatalogRecord* record = NULL;
    enum EditorHost_Status status = EDITOR_HOST_OK;
    struct EditorHost* host = record_host(ui);
    char name[EDITOR_CMD_NAME_MAX];

    if( ui->chrome->now_ms < self->retry_next_ms )
        return;
    self->retry_next_ms = ui->chrome->now_ms + (self->catalog_pending ? RECORD_CATALOG_RETRY_MS : RECORD_DOCS_RETRY_MS);
    if( !host )
        return;
    if( self->catalog_pending )
    {
        /* Asked without waiting: 0 while the answer is on its way. */
        if( !Editor_HostMapEdAskRecord(host, self->kind, -1, self->name, &status, &record) )
            return;
        if( status == EDITOR_HOST_BUSY )
        {
            if( record->progress_done != self->catalog_done || record->progress_total != self->catalog_of )
            {
                self->catalog_done = record->progress_done;
                self->catalog_of = record->progress_total;
                record_tabs(ui, self);
            }
            return;
        }
    }
    /* Ready (or the record is gone): open it again. */
    snprintf(name, sizeof(name), "%s", self->name);
    (void)Editor_Record_Open(ui, self->kind, name);
}

/** Files changed outside the editor: the rows again from the document
 *  (the server read a clean file again, and the mirror took it), and the
 *  banner when the record's file changed on disk under unsaved edits here. */
static void
record_outside_follow(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    const struct EditorHost_OutsideDoc* conflict = NULL;
    int hidden;

    if( !ui->editor )
        return;
    if( self->outside_serial != ui->outside.serial || self->reload_serial != ui->editor->reload_serial )
    {
        self->outside_serial = ui->outside.serial;
        self->reload_serial = ui->editor->reload_serial;
        self->built = 0;
    }
    conflict = Editor_UiOutsideConflict(ui, EDITOR_DOC_CFG, self->record.doc_key);
    hidden = conflict == NULL;
    if( conflict && strcmp(conflict->key, self->outside_key) != 0 )
    {
        char line[TORIRS_CHROME_INPUT_MAX];
        snprintf(line, sizeof(line), "%s changed outside the editor, and you have unsaved edits to it here.", conflict->key);
        ToriRSChrome_SetText(ui->chrome, self->label_outside, line);
    }
    snprintf(self->outside_key, sizeof(self->outside_key), "%s", conflict ? conflict->key : "");
    ToriRSChrome_SetHidden(ui->chrome, self->label_outside, hidden);
    ToriRSChrome_SetHidden(ui->chrome, self->button_outside_reload, hidden);
    ToriRSChrome_SetHidden(ui->chrome, self->button_outside_keep, hidden);
}

static void
record_tick(
    struct EditorUi* ui,
    void* opaque)
{
    struct RecordPanel* self = opaque;
    int first;
    int shown;
    int role;

    if( self->hint_serial != ui->hotkeys.serial )
        record_hints(ui, self);
    if( self->open && (self->catalog_pending || self->docs_pending) )
        record_retry(ui, self);
    if( !ui->chrome->panels[self->panel].visible )
        return;
    if( !self->open )
    {
        /* Nothing to show until a record is opened (a layout or a saved
         * layout may have shown the empty window). */
        ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
        return;
    }
    record_outside_follow(ui, self);
    record_fresh(ui, self);
    /* The record went (record_gone): nothing is left to show. */
    if( !self->open )
        return;
    role = record_tab_role(ui, self);
    if( ToriRSChrome_PanelActiveTab(ui->chrome, self->panel) != self->shown_tab )
    {
        self->shown_tab = ToriRSChrome_PanelActiveTab(ui->chrome, self->panel);
        if( role == EDITOR_RECORD_TAB_TRIGGERS )
            record_triggers_fill(ui, self);
        else if( role == EDITOR_RECORD_TAB_SHELL )
            record_shell_fill(ui, self);
        else if( role == EDITOR_RECORD_TAB_USES && !self->uses_started )
        {
            self->uses_started = 1;
            self->uses_searching = 1;
        }
        record_layout(ui, self);
    }
    if( role == EDITOR_RECORD_TAB_TRIGGERS || role == EDITOR_RECORD_TAB_SHELL )
    {
        const char* find = ToriRSChrome_Text(ui->chrome, self->input_list_find);
        if( strcmp(self->list_find, find ? find : "") != 0 )
        {
            if( role == EDITOR_RECORD_TAB_TRIGGERS )
                record_triggers_show(ui, self);
            else
                record_shell_show(ui, self);
        }
    }
    if( role == EDITOR_RECORD_TAB_USES )
    {
        const char* find = ToriRSChrome_Text(ui->chrome, self->input_uses_find);
        /* One slice a frame: no frame waits on the whole tree. */
        if( self->uses_searching )
            record_uses_step(ui, self);
        if( !self->uses_built || strcmp(self->uses_find, find ? find : "") != 0 )
            record_uses_build(ui, self);
        if( ToriRSChrome_VListWindow(ui->chrome, self->list_uses, &first, &shown) )
            for( int r = first; r < first + shown && r < self->uses_visible_count; r++ )
            {
                char text[TORIRS_CHROME_INPUT_MAX];
                record_use_cells(&self->uses[self->uses_visible[r]], text, sizeof(text));
                ToriRSChrome_VListSetRow(ui->chrome, self->list_uses, r, text);
            }
        return;
    }
    if( role != EDITOR_RECORD_TAB_FIELDS )
        return;
    record_visible_fresh(ui, self);
    record_typed_follow(ui, self);
    /* The picker follows what is typed into the box it fills. */
    if( self->picked >= 0
        && (self->editor_kind == EDITOR_CFG_FIELD_NAME || self->editor_kind == EDITOR_CFG_FIELD_PARAM
            || self->record.rows[self->picked].value_kind == EDITOR_CFG_FIELD_NAME) )
    {
        const char* typed = ToriRSChrome_Text(ui->chrome, self->pick_for_param ? self->input_param : self->input_value);
        if( typed && (self->pick_busy || strcmp(typed, self->pick_query) != 0) )
            record_pick_query(ui, self, self->pick_kind, typed);
    }
    if( ToriRSChrome_VListWindow(ui->chrome, self->list, &first, &shown) )
        for( int r = first; r < first + shown && r < self->visible_count; r++ )
        {
            char text[TORIRS_CHROME_INPUT_MAX];
            record_row_cells(ui, self, self->visible[r], text, sizeof(text));
            ToriRSChrome_VListSetRow(ui->chrome, self->list, r, text);
        }
    if( ToriRSChrome_VListWindow(ui->chrome, self->list_pick, &first, &shown) )
        for( int r = first; r < first + shown && r < self->pick_count; r++ )
        {
            char text[TORIRS_CHROME_INPUT_MAX];
            snprintf(text, sizeof(text), "-" TORIRS_CHROME_CELL_SEP_STR "%s" TORIRS_CHROME_CELL_SEP_STR "%s",
                self->picks[r], self->pick_dims[r]);
            ToriRSChrome_VListSetRow(ui->chrome, self->list_pick, r, text);
        }
}

static int
record_activate(
    struct EditorUi* ui,
    void* opaque,
    int widget)
{
    struct RecordPanel* self = opaque;

    if( !self->open )
        return widget == self->list || widget == self->button_set || widget == self->button_remove;
    if( widget == self->list )
    {
        /* The clicked row is loaded whether or not the chrome already had
         * it highlighted (R7): read first, because bringing the rows up to
         * date below may clear a highlight that no longer stands for a
         * pick, and the click must not be lost with it. */
        int const v = ToriRSChrome_VListSelected(ui->chrome, widget);
        record_fresh(ui, self);
        record_visible_fresh(ui, self);
        if( v >= 0 && v < self->visible_count )
        {
            record_select_row(ui, self, self->visible[v]);
            ToriRSChrome_VListSetSelected(ui->chrome, self->list, v);
        }
        return 1;
    }
    if( widget == self->list_pick )
    {
        int const v = ToriRSChrome_VListSelected(ui->chrome, widget);
        if( v >= 0 && v < self->pick_count )
        {
            ToriRSChrome_SetText(ui->chrome, self->pick_for_param ? self->input_param : self->input_value,
                self->picks[v]);
            snprintf(self->pick_query, sizeof(self->pick_query), "%s", self->picks[v]);
        }
        return 1;
    }
    if( widget == self->button_set || widget == self->button_remove )
    {
        /* The record's file is not known yet (or its document is on its
         * way): no write may land before it is. */
        if( self->catalog_pending || self->docs_pending )
            Editor_UiStatus(ui, "%s refused: %s's file is still being found (the catalog is being read)",
                widget == self->button_remove ? "Remove" : "Set", self->name);
        else
            (void)record_set_from_editor(ui, self, widget == self->button_remove);
        return 1;
    }
    if( widget == self->button_minus || widget == self->button_plus )
    {
        record_step(ui, self, widget == self->button_plus ? 1 : -1);
        return 1;
    }
    if( widget == self->button_triggers )
    {
        if( Editor_UiPanelSelf(ui, "triggers") )
            Editor_Triggers_Follow(ui);
        else
            Editor_UiStatus(ui, "Triggers refused: this window has no Triggers panel");
        return 1;
    }
    if( widget == self->button_outside_reload || widget == self->button_outside_keep )
    {
        if( self->outside_key[0] )
            (void)Editor_UiOutsideResolve(ui, EDITOR_DOC_CFG, self->outside_key, widget == self->button_outside_reload);
        return 1;
    }
    if( widget == self->button_check )
    {
        (void)Editor_Triggers_Check(ui);
        return 1;
    }
    if( widget == self->button_find_world )
    {
        record_find_in_world(ui, self);
        return 1;
    }
    if( widget == self->button_reveal )
    {
        record_reveal(ui, self);
        return 1;
    }
    if( widget == self->button_copy_name )
    {
        /* The name as a script writes it: `[opnpc1,<name>]`, `inv_add(inv, <name>, 1)`. */
        if( PlatformClipboard_SetText(self->name) )
            Editor_UiStatus(ui, "Copied the name: %s", self->name);
        else
            Editor_UiStatus(ui, "Copy refused: the system clipboard did not take the name %s", self->name);
        return 1;
    }
    if( widget == self->button_copy )
    {
        const char* new_name = ToriRSChrome_Text(ui->chrome, self->input_copy_name);
        if( !self->open )
            Editor_UiStatus(ui, "Copy refused: open a record first");
        else if( self->kind > TORIRSMAPED_CATALOG_OBJ )
            Editor_UiStatus(ui, "Copy refused: only a loc, npc or obj copies (this is a %s)", self->type);
        else if( !new_name || !new_name[0] )
        {
            /* No name yet: the caret goes to the field beside the button,
             * as the Catalog's does. */
            (void)ToriRSChrome_FocusWidget(ui->chrome, self->input_copy_name, 0);
            Editor_UiStatus(ui, "Type the new record's name, then Copy to new");
        }
        else
        {
            /* The copy turns this panel to itself (Editor_Record_Retarget),
             * which frees the name: keep ours. */
            char source[EDITOR_CMD_NAME_MAX];
            char wanted[EDITOR_CMD_NAME_MAX];
            snprintf(source, sizeof(source), "%s", self->name);
            snprintf(wanted, sizeof(wanted), "%s", new_name);
            (void)Editor_Catalog_CopyRecord(ui, self->kind, source, wanted);
        }
        return 1;
    }
    if( widget == self->list_triggers || widget == self->button_trigger_open )
    {
        int const v = ToriRSChrome_VListSelected(ui->chrome, self->list_triggers);
        int const r = v >= 0 && v < self->trigger_shown_count ? self->trigger_shown[v] : -1;
        if( widget == self->button_trigger_open && r < 0 )
            Editor_UiStatus(ui, "Open refused: pick a trigger first");
        else if( widget == self->button_trigger_open )
            (void)Editor_Triggers_OpenInEditor(ui, self->triggers[r].rel, self->triggers[r].line);
        return 1;
    }
    if( widget == self->button_shell )
    {
        if( !Editor_UiFindPanel(ui, BUILDER_PANEL_SHELL) )
            Editor_UiStatus(ui, "Shell editor refused: this window has no shell editor");
        else if( !Builder_PanelOpenSubject(ui, BUILDER_PANEL_SHELL, self->name) )
            Editor_UiStatus(ui, "Shell editor refused: %s:%s did not open there (see the console)", self->type,
                self->name);
        else
            ToriRSChrome_PanelSetVisible(ui->chrome, Editor_UiFindPanel(ui, BUILDER_PANEL_SHELL)->chrome_panel, 1);
        return 1;
    }
    if( widget == self->list_uses || widget == self->button_uses_open )
    {
        int const v = ToriRSChrome_VListSelected(ui->chrome, self->list_uses);
        if( v < 0 || v >= self->uses_visible_count )
        {
            if( widget == self->button_uses_open )
                Editor_UiStatus(ui, "Open refused: pick a use first");
        }
        else if( widget == self->button_uses_open )
            record_use_open(ui, self, self->uses_visible[v]);
        return 1;
    }
    return widget == self->input_field || widget == self->input_value
           || widget == self->input_param || widget == self->input_find || widget == self->check_changed
           || widget == self->check_value || widget == self->dropdown_value || widget == self->tabs
           || widget == self->input_uses_find || widget == self->list_shell;
}

/** Shown with the editor only once a record is open (Editor_Record_Open). */
static void
record_set_visible(
    struct EditorUi* ui,
    void* opaque,
    int visible)
{
    struct RecordPanel* self = opaque;
    if( visible && !self->open )
        ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
}

static void
record_destroy(
    struct EditorUi* ui,
    void* opaque)
{
    struct RecordPanel* self = opaque;
    (void)ui;
    Editor_CfgRecordFree(&self->record);
    Editor_CfgRecordFree(&self->base);
    ToriMem_Free(ToriMem_Editor(), self->visible);
    ToriMem_Free(ToriMem_Editor(), self->shell);
    ToriMem_Free(ToriMem_Editor(), self->uses);
    ToriMem_Free(ToriMem_Editor(), self->uses_visible);
    ToriMem_Free(ToriMem_Editor(), self);
}

void
Editor_Record_Register(struct EditorUi* ui)
{
    static const char* const k_first_tabs[] = { "Fields", "Triggers", "Shell", "Where used" };
    struct RecordPanel* self;
    struct EditorUiPanel desc;
    struct ToriRSChrome* chrome;

    assert(ui);
    chrome = ui->chrome;
    self = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self));
    assert(self);
    self->visible = ToriMem_Calloc(ToriMem_Editor(), RECORD_ROWS_SHOWN, sizeof(*self->visible));
    assert(self->visible);
    self->shell = ToriMem_Calloc(ToriMem_Editor(), 1, sizeof(*self->shell));
    assert(self->shell);
    self->uses = ToriMem_Calloc(ToriMem_Editor(), RECORD_USES_MAX, sizeof(*self->uses));
    assert(self->uses);
    self->uses_visible = ToriMem_Calloc(ToriMem_Editor(), RECORD_USES_MAX, sizeof(*self->uses_visible));
    assert(self->uses_visible);
    self->picked = -1;
    self->shown_tab = -1;
    self->hint_serial = UINT32_MAX;
    self->panel = ToriRSChrome_PanelAdd(
        chrome, TORIRS_CHROME_PANEL_WINDOW, edp_px(ui, EDP_COL_X + EDP_COL_W + 16), edp_px(ui, 140),
        edp_px(ui, 400), "Record");
    assert(self->panel >= 0);
    ToriRSChrome_PanelBeginTab(chrome, self->panel, -1);
    self->row_title = ToriRSChrome_Label(chrome, self->panel, "open a record: Catalog > Edit record, or Spawns");
    self->button_find_world = ToriRSChrome_Button(chrome, self->panel, "Find in world");
    ToriRSChrome_SetTooltip(chrome, self->button_find_world, "Select this loc's placements in the open squares");
    /* The record's files and its name, for the user's own editor (owner,
     * 2026-11-09: scripts are written there, not here). */
    self->button_reveal = ToriRSChrome_Button(chrome, self->panel, EDITOR_REVEAL_CAPTION);
    ToriRSChrome_SetTooltip(chrome, self->button_reveal, "The file this tab is about, in " EDITOR_REVEAL_APP);
    self->button_copy_name = ToriRSChrome_Button(chrome, self->panel, "Copy name");
    ToriRSChrome_SetTooltip(chrome, self->button_copy_name, "This record's name as a script writes it");
    self->input_copy_name = ToriRSChrome_TextInput(chrome, self->panel, "New name", "");
    self->button_copy = ToriRSChrome_Button(chrome, self->panel, "Copy to new...");
    ToriRSChrome_SetTooltip(chrome, self->button_copy, "This record under New name with a fresh id: one undo step");
    self->tabs = ToriRSChrome_Tabs(chrome, self->panel, k_first_tabs, 4, 0);
    assert(self->tabs >= 0);
    /* The field tabs. */
    self->input_find = ToriRSChrome_TextInput(chrome, self->panel, "Find", "");
    ToriRSChrome_SetTooltip(chrome, self->input_find, "Search inside the record: a field, a value, a file, a kind");
    self->check_changed = ToriRSChrome_Checkbox(chrome, self->panel, "changed only", 0);
    ToriRSChrome_SetTooltip(chrome, self->check_changed, "Only the fields changed since the record opened or was saved");
    self->label_dirty = ToriRSChrome_Label(chrome, self->panel, "");
    self->label_outside = ToriRSChrome_Paragraph(chrome, self->panel, "");
    self->button_outside_reload = ToriRSChrome_Button(chrome, self->panel, "Reload");
    ToriRSChrome_SetTooltip(chrome, self->button_outside_reload, "The file's text, as one edit: Undo brings yours back");
    self->button_outside_keep = ToriRSChrome_Button(chrome, self->panel, "Keep mine");
    ToriRSChrome_SetTooltip(chrome, self->button_outside_keep, "Your unsaved edits stay; Save writes them over the file");
    ToriRSChrome_SetHidden(chrome, self->label_outside, 1);
    ToriRSChrome_SetHidden(chrome, self->button_outside_reload, 1);
    ToriRSChrome_SetHidden(chrome, self->button_outside_keep, 1);
    self->list = ToriRSChrome_VListCells(chrome, self->panel,
        "-" TORIRS_CHROME_CELL_SEP_STR "field" TORIRS_CHROME_CELL_SEP_STR "value" TORIRS_CHROME_CELL_SEP_STR
        TORIRS_CHROME_CELL_SEP_STR "source",
        RECORD_LIST_ROWS, 0);
    assert(self->list >= 0);
    ToriRSChrome_SetTooltip(chrome, self->list, "Pick a field to edit it; ! an issue (in Problems), * changed");
    self->label_field = ToriRSChrome_Label(chrome, self->panel, "");
    self->input_field = ToriRSChrome_TextInput(chrome, self->panel, "Field", "");
    ToriRSChrome_SetTooltip(chrome, self->input_field, "key, key#N, param:<name>, or server_param:<name> (server)");
    self->input_param = ToriRSChrome_TextInput(chrome, self->panel, "Param", "");
    ToriRSChrome_SetTooltip(chrome, self->input_param, "The param's name: typing filters the catalog's params");
    self->input_value = ToriRSChrome_TextInput(chrome, self->panel, "Value", "");
    self->button_minus = ToriRSChrome_Button(chrome, self->panel, "-1");
    self->button_plus = ToriRSChrome_Button(chrome, self->panel, "+1");
    self->check_value = ToriRSChrome_Checkbox(chrome, self->panel, "yes", 0);
    ToriRSChrome_SetTooltip(chrome, self->check_value, "On writes yes (or true where the record spells it so)");
    self->dropdown_value = ToriRSChrome_Dropdown(chrome, self->panel, "Value", NULL, 0, -1);
    ToriRSChrome_SetTooltip(chrome, self->dropdown_value, "The words fields/<type>.ini lists for this field");
    self->list_pick = ToriRSChrome_VListCells(chrome, self->panel, "", RECORD_PICK_ROWS, 0);
    assert(self->list_pick >= 0);
    ToriRSChrome_SetTooltip(chrome, self->list_pick, "The catalog's records of the kind the field names: pick one");
    /* A paragraph: a path and a sentence wrap at the panel's width. */
    self->label_target = ToriRSChrome_Paragraph(chrome, self->panel, "");
    self->button_set = ToriRSChrome_Button(chrome, self->panel, "Set field");
    ToriRSChrome_SetTooltip(chrome, self->button_set, "Write the value into the record's block: one undo step");
    self->button_remove = ToriRSChrome_Button(chrome, self->panel, "Remove field");
    ToriRSChrome_SetTooltip(chrome, self->button_remove, "Out of the block; a key the client reads becomes =default");
    /* A paragraph: the sentence wraps at the panel's width (R8). */
    self->row_hint = ToriRSChrome_Paragraph(chrome, self->panel, "");
    /* Triggers and Shell. */
    self->input_list_find = ToriRSChrome_TextInput(chrome, self->panel, "Find", "");
    ToriRSChrome_SetTooltip(chrome, self->input_list_find, "Filter the rows: a trigger, a file, a slot value or child");
    /* Triggers. */
    self->list_triggers = ToriRSChrome_VList(chrome, self->panel, "", 8, 0);
    self->button_trigger_open = ToriRSChrome_Button(chrome, self->panel, "Open in editor");
    ToriRSChrome_SetTooltip(chrome, self->button_trigger_open, "The picked trigger's file at its line, in your editor");
    self->button_check = ToriRSChrome_Button(chrome, self->panel, "Check");
    ToriRSChrome_SetTooltip(chrome, self->button_check, "sscompile on the editor server (the window never waits)");
    self->button_triggers = ToriRSChrome_Button(chrome, self->panel, "Triggers...");
    ToriRSChrome_SetTooltip(chrome, self->button_triggers, "this record's script triggers; add one");
    /* Shell. */
    self->label_shell = ToriRSChrome_Label(chrome, self->panel, "");
    self->list_shell = ToriRSChrome_VList(chrome, self->panel, "", 8, 0);
    self->button_shell = ToriRSChrome_Button(chrome, self->panel, "Shell editor...");
    ToriRSChrome_SetTooltip(chrome, self->button_shell, "The shell editor on this record: slots and the preview");
    /* Where used. */
    self->input_uses_find = ToriRSChrome_TextInput(chrome, self->panel, "Find use", "");
    ToriRSChrome_SetTooltip(chrome, self->input_uses_find, "Filter the uses: a file, a word of the line, a kind of use");
    self->label_uses = ToriRSChrome_Label(chrome, self->panel, "");
    self->list_uses = ToriRSChrome_VListCells(chrome, self->panel,
        "-" TORIRS_CHROME_CELL_SEP_STR "use" TORIRS_CHROME_CELL_SEP_STR "where" TORIRS_CHROME_CELL_SEP_STR
        TORIRS_CHROME_CELL_SEP_STR "count",
        RECORD_LIST_ROWS, 0);
    assert(self->list_uses >= 0);
    self->button_uses_open = ToriRSChrome_Button(chrome, self->panel, "Open");
    ToriRSChrome_SetTooltip(chrome, self->button_uses_open, "The picked use's script at its line, in your editor");
    ToriRSChrome_PanelSetResizable(chrome, self->panel, 1);
    ToriRSChrome_PanelSetScrollable(chrome, self->panel, 1);
    ToriRSChrome_PanelSetVisible(chrome, self->panel, 0);
    record_layout(ui, self);

    memset(&desc, 0, sizeof(desc));
    desc.name = "record";
    desc.title = "Record";
    desc.self = self;
    desc.chrome_panel = self->panel;
    desc.tick = record_tick;
    desc.activate = record_activate;
    desc.set_visible = record_set_visible;
    desc.destroy = record_destroy;
    Editor_UiAddPanel(ui, &desc);
}

/** The params the block names that the register lacks: the catalog's, if
 *  it knows them (one exact lookup each, at open). */
static void
record_learn_params(
    struct EditorUi* ui,
    struct RecordPanel* self)
{
    struct EditorHost* host = record_host(ui);

    self->known_count = 0;
    if( !host )
        return;
    for( int r = 0; r < self->record.row_count && self->known_count < RECORD_KNOWN_MAX; r++ )
    {
        const struct Editor_CfgRecordRow* row = &self->record.rows[r];
        const struct EditorHost_CatalogPage* page = NULL;
        enum EditorHost_Status status = EDITOR_HOST_IO_ERROR;
        if( row->issue != EDITOR_CFG_ISSUE_UNKNOWN_PARAM )
            continue;
        /* Asked without waiting: one still on its way reopens the record
         * once it is in (the tick), like a document still loading. */
        if( !Editor_HostMapEdAskQuery(host, TORIRSMAPED_CATALOG_PARAM, row->sub, TORIRSMAPED_CATALOG_EXACT, 0, 1,
                &status, &page) )
        {
            self->docs_pending = 1;
            continue;
        }
        if( status == EDITOR_HOST_OK && page->row_count > 0 )
        {
            snprintf(self->known[self->known_count], sizeof(self->known[0]), "%s", row->sub);
            self->known_ptrs[self->known_count] = self->known[self->known_count];
            self->known_count++;
        }
    }
}

int
Editor_Record_Open(
    struct EditorUi* ui,
    uint32_t kind,
    const char* name)
{
    struct RecordPanel* self;
    const char* type;
    char key[EDITOR_DOC_KEY_MAX];
    char register_key[EDITOR_DOC_KEY_MAX];
    struct EditorHost* host;
    struct EditorHost_CatalogRecord id_record;
    enum EditorHost_Status id_status = EDITOR_HOST_UNSUPPORTED;

    assert(ui);
    assert(name);
    self = record_self(ui);
    assert(self);
    if( kind > TORIRSMAPED_CATALOG_OBJ )
    {
        Editor_UiStatus(ui, "Open record refused: the Record panel edits loc, npc and obj records");
        return 0;
    }
    if( !ui->editor )
    {
        Editor_UiStatus(ui, "Open record refused: no editor session");
        return 0;
    }
    type = ToriRSMapEdCatalog_KindName(kind);
    /* A `#<id>` spawn name: the record's own name, from the catalog. Asked
     * before anything is reset: while it is on its way the panel stays as it
     * is and the open runs again when it is in, so nothing is said. */
    host = record_host(ui);
    memset(&id_record, 0, sizeof(id_record));
    if( name[0] == '#' && host )
    {
        id_status = edp_ensure_record(ui, kind, (int32_t)atoi(name + 1), "", &id_record);
        if( id_status == EDITOR_HOST_BUSY )
            return 0;
    }
    snprintf(self->type, sizeof(self->type), "%s", type);
    self->kind = kind;
    self->file[0] = '\0';
    self->file_line = 0;
    self->elsewhere = 0;
    self->catalog_pending = 0;
    self->docs_pending = 0;
    self->open = 0;
    self->was_present = 0;
    self->was_dirty = 0;
    self->saved_seen = ui->editor->saved_serial;
    self->built = 0;
    self->have_base = 0;
    self->known_count = 0;
    self->picked = -1;
    self->picked_name[0] = '\0';
    self->editor_kind = EDITOR_CFG_FIELD_TEXT;
    self->shown_tab = -1;
    record_uses_reset(self);

    if( name[0] == '#' )
    {
        if( id_status != EDITOR_HOST_OK || !id_record.name || strlen(id_record.name) >= sizeof(self->name) )
        {
            Editor_UiStatus(ui, "Open record refused: %s %s has no record name the catalog knows", type, name);
            Editor_HostCatalogRecordFree(&id_record);
            return 0;
        }
        snprintf(self->name, sizeof(self->name), "%s", id_record.name);
        Editor_HostCatalogRecordFree(&id_record);
    }
    else
        snprintf(self->name, sizeof(self->name), "%s", name);

    /* The record's file: the one listed file the catalog says states it. */
    if( host )
    {
        static const struct EditorHost_CatalogRecord none;
        const struct EditorHost_CatalogRecord* asked = NULL;
        enum EditorHost_Status status = EDITOR_HOST_BUSY;
        /* Asked without waiting (Editor_HostMapEdAskRecord): while the answer
         * is on its way, or the server is still reading its catalog (BUSY),
         * the record opens on what can be read now and says its file is
         * coming; the tick asks again and reopens it. An embedded server
         * answers inside the call, as it always did. */
        if( !Editor_HostMapEdAskRecord(host, kind, -1, self->name, &status, &asked) )
            status = EDITOR_HOST_BUSY;
        const struct EditorHost_CatalogRecord* rec = asked ? asked : &none;
        if( status == EDITOR_HOST_BUSY )
        {
            self->catalog_pending = 1;
            self->catalog_done = rec->progress_done;
            self->catalog_of = rec->progress_total;
            self->retry_next_ms = ui->chrome->now_ms + RECORD_CATALOG_RETRY_MS;
            Editor_UiStatus(ui, "Record %s:%s: the editor server is still reading the catalog (%u%%); its file shows "
                                "when it is done",
                type, self->name,
                rec->progress_total ? (unsigned)((uint64_t)rec->progress_done * 100u / rec->progress_total)
                                    : 0u);
        }
        if( status == EDITOR_HOST_OK )
        {
            struct EdpRecordFile file;
            char why[EDITOR_DOC_KEY_MAX * 3];

            edp_record_file(rec, type, &file);
            /* Two listed files stating it: the packer refuses the second
             * statement, so the record is not edited until one goes. */
            if( edp_record_file_conflict(&file, type, self->name, why, sizeof(why)) )
            {
                Editor_UiStatus(ui, "Open record refused: %s", why);
                ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 0);
                return 0;
            }
            snprintf(self->file, sizeof(self->file), "%s", file.path);
            self->file_line = file.line;
            self->elsewhere = file.elsewhere;
        }
    }
    else
        Editor_UiLog(ui, "editor: no catalog: %s %s's file is not known here (the editor server finds it on a save)",
            type, self->name);

    /* The record's document (a record not made yet opens empty). Begun, not
     * waited for: the tick reopens the record once it is in. */
    Editor_AllocRecordKey(type, self->name, key, sizeof(key));
    {
        int const opened = edp_ensure_doc_async(ui, EDITOR_DOC_CFG, key);
        if( opened == 0 )
            self->docs_pending = 1;
        else if( opened < 0 )
            Editor_UiLog(ui, "editor: could not open %s", key);
    }
    /* The field register: what a record of this type may state. */
    snprintf(register_key, sizeof(register_key), "fields:%s.ini", type);
    self->field_count = 0;
    if( edp_ensure_doc_async(ui, EDITOR_DOC_TEXT, register_key) == 0 )
        self->docs_pending = 1;
    if( !self->docs_pending && edp_ensure_doc_async(ui, EDITOR_DOC_TEXT, register_key) == 1 )
    {
        struct Editor_DocHandle handle;
        if( Editor_DocFind(&ui->editor->doc, EDITOR_DOC_TEXT, register_key, &handle) && handle.text && handle.text->text )
            self->field_count = Editor_CfgRegisterParse(type, handle.text->text, handle.text->length, self->fields,
                EDITOR_CFG_REGISTER_MAX);
    }
    self->open = 1;
    record_build(ui, self, &self->record);
    record_learn_params(ui, self);
    record_resolve(ui, self);
    record_tabs(ui, self);
    ToriRSChrome_PanelSetActiveTab(ui->chrome, self->panel, 0);
    ToriRSChrome_SetText(ui->chrome, self->input_find, "");
    ToriRSChrome_SetChecked(ui->chrome, self->check_changed, 0);
    ToriRSChrome_SetText(ui->chrome, self->input_uses_find, "");
    /* Another record: nothing of the last one's row is left in the boxes. */
    record_editor_clear(ui, self);
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 1);
    /* Said once, when it is whole (a record still loading reopens itself). */
    if( !self->docs_pending && !self->catalog_pending )
        Editor_UiLog(ui, "editor: record %s:%s in %s, %d register field(s)", type, self->name,
            self->file[0] ? self->file : "no listed file yet", self->field_count);
    return 1;
}

int
Editor_Record_Retarget(
    struct EditorUi* ui,
    uint32_t kind,
    const char* from,
    const char* to)
{
    struct RecordPanel* self;

    assert(ui);
    assert(from);
    assert(to);
    self = record_self(ui);
    if( !self || !self->open || self->kind != kind || strcmp(self->name, from) != 0 )
        return 0;
    return Editor_Record_Open(ui, kind, to);
}

int
Editor_Record_NpcMovement(
    struct EditorUi* ui,
    const char* type,
    const char* name,
    struct Editor_NpcMovement* out)
{
    struct RecordPanel* self;

    assert(ui);
    assert(type);
    assert(name);
    assert(out);
    self = record_self(ui);
    if( !self || !self->open || strcmp(self->type, type) != 0 || strcmp(self->name, name) != 0 )
        return 0;
    record_fresh(ui, self);
    Editor_NpcMovementInit(out);
    /* The stated rows only: a register row the block does not state is not
     * what the server reads. A param row's value is "<name>,<value>" to the
     * reader. */
    for( int r = 0; r < self->record.row_count; r++ )
    {
        const struct Editor_CfgRecordRow* row = &self->record.rows[r];
        if( !row->stated )
            continue;
        if( row->sub[0] )
        {
            char value[EDITOR_CMD_VALUE_MAX + EDITOR_CMD_NAME_MAX + 1];
            snprintf(value, sizeof(value), "%s,%s", row->sub, row->value);
            (void)Editor_NpcMovementRead(out, row->key, value);
        }
        else
            (void)Editor_NpcMovementRead(out, row->key, row->value);
    }
    return 1;
}

int
Editor_Record_SetField(
    struct EditorUi* ui,
    const char* key,
    const char* sub,
    const char* value)
{
    struct RecordPanel* self;

    assert(ui);
    assert(key);
    assert(sub);
    assert(value);
    self = record_self(ui);
    assert(self);
    return record_set(ui, self, key, sub, 0, value);
}

void
Editor_Record_Place(
    struct EditorUi* ui,
    int x,
    int y,
    int w,
    int h)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    ToriRSChrome_PanelSetFixedWidth(ui->chrome, self->panel, w);
    ToriRSChrome_PanelSetFixedHeight(ui->chrome, self->panel, h);
    ToriRSChrome_PanelMove(ui->chrome, self->panel, x, y);
    ui->chrome->panels[self->panel].user_placed = 1;
    ToriRSChrome_PanelSetVisible(ui->chrome, self->panel, 1);
}

int
Editor_Record_SelectField(
    struct EditorUi* ui,
    const char* key,
    const char* sub)
{
    struct RecordPanel* self;
    int row;

    assert(ui);
    assert(key);
    assert(sub);
    self = record_self(ui);
    assert(self);
    if( !self->open )
        return -1;
    record_fresh(ui, self);
    row = Editor_CfgRecordFindRow(&self->record, key, sub, 0);
    if( row < 0 )
        return -1;
    /* The Fields tab, with no search or chip hiding it. */
    for( int t = 0; t < self->tab_count; t++ )
        if( self->tab_roles[t] == EDITOR_RECORD_TAB_FIELDS )
            ToriRSChrome_PanelSetActiveTab(ui->chrome, self->panel, t);
    ToriRSChrome_SetText(ui->chrome, self->input_find, "");
    ToriRSChrome_SetChecked(ui->chrome, self->check_changed, 0);
    record_visible_build(ui, self);
    self->shown_tab = ToriRSChrome_PanelActiveTab(ui->chrome, self->panel);
    record_layout(ui, self);
    for( int v = 0; v < self->visible_count; v++ )
        if( self->visible[v] == row )
        {
            ToriRSChrome_VListSetSelected(ui->chrome, self->list, v);
            ToriRSChrome_VListSetScroll(ui->chrome, self->list, v > 2 ? v - 2 : 0);
        }
    record_select_row(ui, self, row);
    return row;
}

const struct Editor_CfgRecord*
Editor_Record_Current(struct EditorUi* ui)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    if( !self || !self->open )
        return NULL;
    record_fresh(ui, self);
    /* The record may have gone as it was read again (record_gone). */
    return self->open ? &self->record : NULL;
}

/* ---- workbench 6.6: what the tests and the other panels read ---------------------------- */

int
Editor_Record_TabCount(struct EditorUi* ui)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    return self && self->open ? self->tab_count : 0;
}

const char*
Editor_Record_TabTitle(
    struct EditorUi* ui,
    int tab,
    int* out_role)
{
    struct RecordPanel* self;

    assert(ui);
    assert(out_role);
    self = record_self(ui);
    assert(self);
    assert(tab >= 0);
    assert(tab < self->tab_count);
    *out_role = self->tab_roles[tab];
    return self->tab_titles[tab];
}

int
Editor_Record_ShowTab(
    struct EditorUi* ui,
    int tab)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    assert(tab >= 0);
    assert(tab < self->tab_count);
    ToriRSChrome_PanelSetActiveTab(ui->chrome, self->panel, tab);
    return 1;
}

int
Editor_Record_VisibleRows(
    struct EditorUi* ui,
    int* out,
    int max)
{
    struct RecordPanel* self;
    int n = 0;

    assert(ui);
    assert(out || max == 0);
    self = record_self(ui);
    assert(self);
    if( !self->open )
        return 0;
    record_fresh(ui, self);
    record_visible_fresh(ui, self);
    for( int v = 0; v < self->visible_count && n < max; v++ )
        out[n++] = self->visible[v];
    return n;
}

void
Editor_Record_SetFind(
    struct EditorUi* ui,
    const char* text,
    int changed_only)
{
    struct RecordPanel* self;

    assert(ui);
    assert(text);
    self = record_self(ui);
    assert(self);
    ToriRSChrome_SetText(ui->chrome, self->input_find, text);
    ToriRSChrome_SetChecked(ui->chrome, self->check_changed, changed_only);
}

int
Editor_Record_ChangedCount(struct EditorUi* ui)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    if( !self->open )
        return 0;
    record_fresh(ui, self);
    return self->changed_count;
}

int
Editor_Record_NeedsClientPack(struct EditorUi* ui)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    if( !self->open )
        return 0;
    record_fresh(ui, self);
    return self->needs_client;
}

int
Editor_Record_EditorKind(struct EditorUi* ui)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    return self->open && self->picked >= 0 ? self->editor_kind : -1;
}

int
Editor_Record_PickCount(struct EditorUi* ui)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    return self->pick_count;
}

const char*
Editor_Record_PickRow(
    struct EditorUi* ui,
    int index)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    assert(index >= 0);
    assert(index < self->pick_count);
    return self->picks[index];
}

int
Editor_Record_UsesCount(
    struct EditorUi* ui,
    int* out_searching)
{
    struct RecordPanel* self;

    assert(ui);
    assert(out_searching);
    self = record_self(ui);
    assert(self);
    *out_searching = self->uses_searching;
    return self->use_count;
}

const struct EditorHost_CatalogUse*
Editor_Record_UsesRow(
    struct EditorUi* ui,
    int index)
{
    struct RecordPanel* self;

    assert(ui);
    self = record_self(ui);
    assert(self);
    assert(index >= 0);
    assert(index < self->use_count);
    return &self->uses[index].view;
}
