#include "edpanel_npcdoc.h"

#include "edpanel_common.h"
#include "editor/editor.h"
#include "editor/editor_alloc.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "editor/editor_stamps.h"
#include "editor/editor_ui.h"
#include "editor/editor_worldfile.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_catalog.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
npcdoc_build(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc)
{
    struct Editor_DocHandle handle;
    const char* text = "";
    size_t length = 0;

    Editor_CfgRecordFree(&doc->record);
    Editor_CfgRecordInit(&doc->record, "npc", doc->name);
    if( ui->editor && Editor_DocFind(&ui->editor->doc, EDITOR_DOC_CFG, doc->record.doc_key, &handle) && handle.text
        && handle.text->text )
    {
        text = handle.text->text;
        length = handle.text->length;
    }
    Editor_CfgRecordSet(&doc->record, doc->file, text, length);
    Editor_CfgRecordResolve(&doc->record, doc->fields, doc->field_count);
    doc->built = 1;
    doc->built_seq = ui->editor ? ui->editor->last_cmd_seq : 0;
}

int
Editor_NpcDocOpen(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const char* name)
{
    struct EditorHost_CatalogRecord record;
    enum EditorHost_Status status = EDITOR_HOST_UNSUPPORTED;
    char key[EDITOR_DOC_KEY_MAX];

    assert(ui);
    assert(doc);
    assert(name);
    Editor_NpcDocClose(doc);
    if( !ui->editor )
    {
        Editor_UiStatus(ui, "NPC editor: no editor session to open %s's record through", name);
        return 0;
    }
    if( !name[0] || strlen(name) >= sizeof(doc->name) )
        return 0;
    snprintf(doc->name, sizeof(doc->name), "%s", name);

    /* The record's file, as the catalog says. Still on its way: not opened
     * (the action that asked runs again when it is in). */
    memset(&record, 0, sizeof(record));
    if( (ui->editor->capabilities & TORIRSMAPED_CAP_CATALOG) )
        status = edp_ensure_record(ui, TORIRSMAPED_CATALOG_NPC, -1, name, &record);
    if( status == EDITOR_HOST_BUSY )
        return 0;
    if( status == EDITOR_HOST_OK )
    {
        struct EdpRecordFile file;
        char why[EDITOR_DOC_KEY_MAX * 3];

        edp_record_file(&record, "npc", &file);
        if( edp_record_file_conflict(&file, "npc", name, why, sizeof(why)) )
        {
            Editor_HostCatalogRecordFree(&record);
            Editor_UiStatus(ui, "NPC editor: %s", why);
            doc->name[0] = '\0';
            return 0;
        }
        snprintf(doc->file, sizeof(doc->file), "%s", file.path);
        doc->elsewhere = file.elsewhere;
    }
    Editor_HostCatalogRecordFree(&record);
    snprintf(key, sizeof(key), "npc:%s", name);
    /* One still on its way is not a failure: the action that opened the
     * record runs again when it is in (edp_ensure_doc). */
    if( !edp_ensure_doc(ui, EDITOR_DOC_CFG, key) && !edp_doc_on_its_way(ui, key) )
        Editor_UiLog(ui, "editor: could not open %s", key);
    /* The register. */
    doc->fields = ToriMem_Calloc(ToriMem_Editor(), EDITOR_CFG_REGISTER_MAX, sizeof(*doc->fields));
    assert(doc->fields);
    doc->field_count = 0;
    if( edp_ensure_doc(ui, EDITOR_DOC_TEXT, "fields:npc.ini") )
    {
        struct Editor_DocHandle handle;
        if( Editor_DocFind(&ui->editor->doc, EDITOR_DOC_TEXT, "fields:npc.ini", &handle) && handle.text && handle.text->text )
            doc->field_count = Editor_CfgRegisterParse("npc", handle.text->text, handle.text->length, doc->fields,
                EDITOR_CFG_REGISTER_MAX);
    }
    doc->open = 1;
    npcdoc_build(ui, doc);
    return 1;
}

void
Editor_NpcDocClose(struct Editor_NpcDoc* doc)
{
    assert(doc);
    if( doc->open || doc->fields )
    {
        Editor_CfgRecordFree(&doc->record);
        ToriMem_Free(ToriMem_Editor(), doc->fields);
    }
    memset(doc, 0, sizeof(*doc));
}

const struct Editor_CfgRecord*
Editor_NpcDocRecord(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc)
{
    assert(ui);
    assert(doc);
    if( !doc->open )
        return NULL;
    if( !doc->built || (ui->editor && doc->built_seq != ui->editor->last_cmd_seq) )
        npcdoc_build(ui, doc);
    return &doc->record;
}

int
Editor_NpcDocExists(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc)
{
    const struct Editor_CfgRecord* record;

    assert(ui);
    assert(doc);
    record = Editor_NpcDocRecord(ui, doc);
    return record && record->present;
}

int
Editor_NpcDocMovement(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    struct Editor_NpcMovement* out)
{
    const struct Editor_CfgRecord* record;

    assert(out);
    record = Editor_NpcDocRecord(ui, doc);
    if( !record )
        return 0;
    Editor_NpcMovementInit(out);
    for( int r = 0; r < record->row_count; r++ )
    {
        const struct Editor_CfgRecordRow* row = &record->rows[r];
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

/** The file a save writes the record to (Editor_NpcDocWriteTarget). */
static void
npcdoc_target(
    const struct Editor_NpcDoc* doc,
    char* out,
    size_t out_size)
{
    if( out_size == 0 )
        return;
    edp_record_write_file(doc->file, doc->elsewhere, out, out_size);
}

int
Editor_NpcDocWriteTarget(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const char* key,
    char* out,
    size_t out_size)
{
    assert(key);
    assert(out || out_size == 0);
    /* Every key goes in the record's one block: the same file for all. */
    (void)key;
    if( out_size )
        out[0] = '\0';
    if( !Editor_NpcDocRecord(ui, doc) )
        return -1;
    npcdoc_target(doc, out, out_size);
    return 0;
}

int
Editor_NpcDocSetField(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const char* key,
    const char* sub,
    const char* value,
    const char* what)
{
    const struct Editor_CfgRecord* record;
    struct Editor_Cmd commands[2];
    char target[EDITOR_DOC_KEY_MAX];
    int count;

    assert(key);
    assert(sub);
    assert(value);
    assert(what);
    record = Editor_NpcDocRecord(ui, doc);
    if( !record )
        return -1;
    count = Editor_CfgRecordFieldCommands(record, key, sub, 0, value, commands, 2);
    if( count < 0 )
    {
        Editor_UiStatus(ui, "%s refused: %s = %s is not a line a config can hold", what, key, value);
        return -1;
    }
    if( count == 0 )
        return 0;
    count = edp_apply(ui, commands, count, what);
    npcdoc_target(doc, target, sizeof(target));
    if( count > 0 )
        Editor_UiLog(ui, "editor: %s: %s%s%s %s in %s (unsaved; Save writes it)", doc->name, key, sub[0] ? ":" : "", sub,
            value[0] ? "set" : "removed", target[0] ? target : "a new record file of the world's");
    return count;
}

int
Editor_NpcDocSetRoute(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const struct Editor_NpcWaypoint* waypoints,
    int count,
    enum Editor_NpcMode mode,
    int maxrange,
    const char* what)
{
    const struct Editor_CfgRecord* record;
    struct Editor_Cmd* commands;
    int capacity;
    int planned;
    int applied = 0;
    int was_open;
    int applied_before;
    int ok = 1;
    char ledger_key[EDITOR_DOC_KEY_MAX];
    const char* word;

    assert(waypoints || count == 0);
    assert(what);
    record = Editor_NpcDocRecord(ui, doc);
    if( !record || !ui->editor )
        return -1;
    /* Planned against the mirror once the edits still on their way have
     * landed: until then the action runs again when they have (0: nothing
     * applied, nothing refused). */
    if( !edp_ensure_settled(ui) )
    {
        Editor_UiStatus(ui, "%s: waiting for the edits still on their way; it runs when they land", what);
        return 0;
    }
    commands = edp_scratch(&capacity);
    planned = Editor_NpcRoutePlan(record, waypoints, count, mode, maxrange, commands, capacity);
    if( planned < 0 )
    {
        Editor_UiStatus(ui, "%s refused: the route does not fit a config (%d waypoints)", what, count);
        return -1;
    }
    /* The ledger's word for what the server will now do. */
    if( count > 0 )
        word = "patrols";
    else
    {
        struct Editor_NpcMovement after;
        struct Editor_NpcEffective effective;
        (void)Editor_NpcDocMovement(ui, doc, &after);
        after.patrol_count = 0;
        after.defaultmode_stated = 1;
        after.defaultmode = mode;
        Editor_NpcEffectiveMode(&after, &effective);
        word = effective.mode == EDITOR_NPC_MODE_WANDER ? "wanders" : "stationary";
    }
    Editor_NpcMoveDocKey(ledger_key, doc->name);

    applied_before = Editor_HistoryAppliedCommands(Editor_GetHistory(ui->editor));
    was_open = ui->tools.stroke_open;
    if( !was_open )
    {
        Editor_StrokeBegin(ui->editor);
        Editor_HistoryName(ui->editor, what);
    }
    ui->tools.stroke_open = 1;
    if( planned > 0 )
    {
        int const n = edp_apply(ui, commands, planned, what);
        if( n != planned )
            ok = 0;
        applied += n;
    }
    /* The ledger: the document (absent on disk: empty) spliced to its new
     * text, in the same step. */
    if( ok && edp_ensure_doc(ui, EDITOR_DOC_TEXT, ledger_key) )
    {
        struct Editor_DocHandle handle;
        if( Editor_DocFind(&ui->editor->doc, EDITOR_DOC_TEXT, ledger_key, &handle) && handle.text )
        {
            const char* old = handle.text->text ? handle.text->text : "";
            size_t const old_length = handle.text->text ? handle.text->length : 0;
            size_t new_length = 0;
            char* next;
            if( Editor_NpcMoveTextSet(old, old_length, doc->name, word, NULL, NULL, 0, &new_length) )
            {
                next = ToriMem_Alloc(ToriMem_Editor(), new_length + 1);
                assert(next);
                Editor_NpcMoveTextSet(old, old_length, doc->name, word, NULL, next, new_length + 1, &new_length);
                {
                    int const splices = Editor_StampSplices(ledger_key, old, old_length, next, new_length, commands, capacity);
                    if( splices > 0 )
                    {
                        int const n = edp_apply(ui, commands, splices, what);
                        if( n != splices )
                            ok = 0;
                        applied += n;
                    }
                    else if( splices < 0 )
                        ok = 0;
                }
                ToriMem_Free(ToriMem_Editor(), next);
            }
        }
    }
    ui->tools.stroke_open = was_open;
    if( !was_open )
        Editor_StrokeEnd(ui->editor);
    if( !ok )
    {
        if( !was_open )
            Editor_AbandonStroke(ui->editor, applied_before);
        Editor_UiStatus(ui, "%s refused: the authority did not take every edit; nothing was applied", what);
        return -1;
    }
    if( applied > 0 )
    {
        char target[EDITOR_DOC_KEY_MAX];

        npcdoc_target(doc, target, sizeof(target));
        Editor_UiLog(ui, "editor: %s: route of %d waypoint%s in %s, ledger %s (unsaved; Save writes both)", doc->name,
            count, count == 1 ? "" : "s", target[0] ? target : "a new record file of the world's", word);
    }
    return applied;
}
