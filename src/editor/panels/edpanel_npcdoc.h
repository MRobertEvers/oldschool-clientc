#ifndef SRC_EDITOR_PANELS_EDPANEL_NPCDOC_H
#define SRC_EDITOR_PANELS_EDPANEL_NPCDOC_H

/**
 * One npc's record, as the NPC editor edits it (docs/NPC_EDITOR_DESIGN.md
 * 3.5): its one block, "npc:<name>", in the one file the world's lists name
 * (the catalog says which; a save on a world whose lists name another
 * world's file gives the world a file of its own), resolved to one
 * Editor_CfgRecord; a field edit and a route edit as ONE
 * undo step, the route edit carrying the movement ledger's line
 * (npc_movement/<shard>/<name>.move) with it.
 *
 * The Record panel (edpanel_record.c) does the same opening for its own
 * all-fields view; this is the headless half the NPC editor's services bind
 * (builder_session.c), so the editor never depends on that panel being
 * open. Host-bound: it reads the session's documents and applies through
 * the authority. NULL arguments assert.
 */

#include "editor/editor_cfg.h"
#include "editor/editor_npc.h"

#include <stddef.h>
#include <stdint.h>

struct EditorUi;

struct Editor_NpcDoc
{
    char name[EDITOR_CMD_NAME_MAX];
    /** The listed file that states the record ("" for a new record), and
     *  whether it is in another world's place (EdpRecordFile). */
    char file[EDITOR_DOC_KEY_MAX];
    int elsewhere;
    /** fields/npc.ini, parsed. Owned. */
    struct Editor_CfgRegisterField* fields;
    int field_count;
    struct Editor_CfgRecord record;
    int open;
    int built;
    /** The session's fact seq the record was resolved at. */
    uint32_t built_seq;
};

/** Open `name`'s record (its one listed file, from the catalog) and resolve.
 *  1 when it opened; 0 with the reason in the status bar (no session, two
 *  listed files stating it). */
int
Editor_NpcDocOpen(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const char* name);

void
Editor_NpcDocClose(struct Editor_NpcDoc* doc);

/** The record, re-resolved when the session's facts moved. NULL unless
 *  open. */
const struct Editor_CfgRecord*
Editor_NpcDocRecord(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc);

/** The record's movement statements (the winning rows), unsaved edits
 *  included. 0 unless open. */
int
Editor_NpcDocMovement(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    struct Editor_NpcMovement* out);

/** The file an edit of `key` is written to, as its path from the content
 *  root, into `out`: the record's file, or on a world whose lists name
 *  another world's file the world's own new one (Editor_WorldFileNew), or ""
 *  for a new record (the host puts it in the world's place). 0; -1 when the
 *  record is not open. */
int
Editor_NpcDocWriteTarget(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const char* key,
    char* out,
    size_t out_size);

/** Set field `key` (`sub` "" for a plain key, a param's name for `param`)
 *  to `value` ("" removes it) in the record's block, one undo step
 *  named `what`. Returns the commands the authority took, 0 when nothing
 *  changed, -1 refused (the reason in the status bar). */
int
Editor_NpcDocSetField(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const char* key,
    const char* sub,
    const char* value,
    const char* what);

/**
 * Replace the route (Editor_NpcRoutePlan) and pin the ledger
 * (`movement = patrols | wanders | stationary`, `source = authored`), as
 * ONE undo step named `what`. With no waypoints `mode` is the Mode radio's
 * word and the ledger says wanders or stationary. `maxrange` >= 0 states
 * the leash in the same step (-1 leaves it). Returns the commands the
 * authority took, 0 when nothing changed, -1 refused and undone.
 */
int
Editor_NpcDocSetRoute(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc,
    const struct Editor_NpcWaypoint* waypoints,
    int count,
    enum Editor_NpcMode mode,
    int maxrange,
    const char* what);

/** 1 when the open record's document holds its block: the npc exists in
 *  the session's documents, an unsaved Copy to new included (which the
 *  catalog index does not list until Save). */
int
Editor_NpcDocExists(
    struct EditorUi* ui,
    struct Editor_NpcDoc* doc);

#endif
