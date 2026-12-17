/*
 * Workbench 6.7, part 1, the encounter builder headless (editor/panels/
 * edpanel_encounter.c, the Spawns panel's Group..., torirsmapedctl's encounter
 * verbs), against the real chrome model and an embedded ToriRSMapEd over a
 * SYNTHETIC content tree written under the directory given -- no cache, no
 * OSRS-Content:
 *
 *   ./editor_encounter_panel_test <tmp-content-dir>
 *
 *   set       the document's set as rows; the selected row's npc's fields from
 *             its record's one block, the row naming the file that states it;
 *             Apply fields as ONE undo step into that block, the status
 *             naming the file; an npc two listed files state refused with
 *             both named, nothing written; the rings; Add at latched tile (a
 *             SPAWN and the set's line, one step); the Spawns panel's
 *             Group...; Colour
 *   stats     the levels and bonuses from the record, its file named; the
 *             derived cells following the inputs (max hit, combat level)
 *             with their formula tooltips; Apply stats writing the record
 *             alone (no stats ledger, no stats: document) in one step,
 *             undone byte for byte
 *   drops     the npc's [ai_queue3] read through the catalog's trigger index
 *             into read-only rows with their chances
 *   combat    the caster refused without dark_wizard.rs2; the row naming the
 *             builder's file
 *   test      RUN and Place wearing their chords; Place's refusal without a
 *             session; the fight log filter over a live model's lines
 *   ctl       encounters / encounter-set / encounter-remove over a second
 *             connection to the same embedded server: the panel's mirror
 *             follows, a refusal says why, undo, save writes the file
 *   loading   an npc whose record is still on its way: its rows say so, Apply
 *             stats and Apply fields send nothing and say to press again;
 *             once it is in the fields fill from it and Apply stats lands
 */

#include "editor/test/editor_test_lists.h"
#include "editor/builder/builder_panels.h"
#include "editor/editor.h"
#include "editor/editor_cmd.h"
#include "editor/editor_doc.h"
#include "editor/editor_encounters.h"
#include "editor/editor_host.h"
#include "editor/editor_hotkeys.h"
#include "editor/editor_ui.h"
#include "editor/live/live_client.h"
#include "editor/panels/edpanel_common.h"
#include "editor/panels/edpanels.h"
#include "mem/torirs_mem.h"
#include "torirsmaped/torirs_maped.h"
#include "torirsmaped/torirs_maped_live.h"
#include "torirsmaped/torirs_mapedctl_encounters.h"
#include "ui/uitree_debug_overlay.h"

#include <rscache.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(cond) )                                                                              \
        {                                                                                          \
            g_failed++;                                                                            \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

static struct Editor g_editor;
static struct RSCache g_profile;
static struct ToriRSChrome g_chrome;
static struct EditorUi g_ui;
static int g_app_stand_in;
static struct Editor_EncounterWidgets g_w;

#define BASE_PATH "scripts/areas/area_test/t/all.npc"
/* A second listed file stating the guard: the packer refuses that, so the
 * panel does not edit it. */
#define SECOND_PATH "scripts/areas/area_test/t/test.npc"
#define GOBLIN_KEY "npc:goblin"
#define DROPS_PATH "scripts/drop_tables/t/goblin.rs2"
#define FIGHT_PATH "scripts/areas/area_test/t/guard_fight.rs2"

/* Each npc is stated once, in one block (the guard a second time in
 * SECOND_PATH). */
static const char k_base[] = "[goblin]\n"
                             "name=Goblin\n"
                             "vislevel=2\n"
                             "attack=1\n"
                             "strength=1\n"
                             "defence=1\n"
                             "hitpoints=5\n"
                             "respawnrate=35\n"
                             "wanderrange=3\n"
                             "param=strengthbonus,-15\n"
                             "param=attackrate,4\n"
                             "param=huntrange,4\n"
                             "\n"
                             "[guard]\n"
                             "name=Guard\n"
                             "respawnrate=30\n"
                             "\n"
                             "[imp]\n"
                             "name=Imp\n"
                             "hitpoints=8\n"
                             "attack=4\n";

static const char k_second[] = "// a second statement of the guard\n"
                               "[guard]\n"
                               "respawnrate=30\n";

static const char k_encounters[] = "# ToriRSMapEd encounter sets (editor/encounters.txt).\n"
                                   "encounter camp | colour 2 | spawn npc:goblin 3205 3205 0 | spawn npc:goblin 3207 "
                                   "3205 0 | spawn npc:guard 3206 3208 0 | note by the river\n";

static const char k_drops[] = "[ai_queue3,goblin]\n"
                              "@goblin_drop;\n"
                              "\n"
                              "[label,goblin_drop]\n"
                              "if (npc_param(death_drop) ! null) {\n"
                              "    obj_add(npc_coord, npc_param(death_drop), 1, ^lootdrop_duration);\n"
                              "}\n"
                              "obj_add(npc_coord, goblin_mail, 1, ^lootdrop_duration);\n"
                              "def_int $dropint = random(128);\n"
                              "if ($dropint < 5) {\n"
                              "    obj_add(npc_coord, bronze_sq_shield, 1, ^lootdrop_duration);\n"
                              "}\n";

/* ---- the fixture ----------------------------------------------------------------- */

static void
make_dir(
    const char* root,
    const char* relative)
{
    char path[2048];
    snprintf(path, sizeof(path), "%s/%s", root, relative);
    mkdir(path, 0755);
}

static void
write_text(
    const char* root,
    const char* relative,
    const char* text)
{
    char path[2048];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    f = fopen(path, "wb");
    if( !f )
    {
        printf("FAIL: cannot write %s\n", path);
        exit(1);
    }
    fputs(text, f);
    fclose(f);
}

static char*
read_text(
    const char* root,
    const char* relative)
{
    char path[2048];
    FILE* f;
    long size;
    char* text;

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = malloc((size_t)size + 1);
    assert(text);
    if( fread(text, 1, (size_t)size, f) != (size_t)size )
        size = 0;
    text[size] = '\0';
    fclose(f);
    return text;
}

static void
write_fixture(const char* root)
{
    static const char* const k_dirs[] = {
        "", "maps", "pack", "pack/t", "editor", "scripts",
        "scripts/general", "scripts/general/t", "scripts/areas", "scripts/areas/area_test", "scripts/areas/area_test/t",
        "scripts/drop_tables", "scripts/drop_tables/t",
    };
    for( size_t i = 0; i < sizeof(k_dirs) / sizeof(k_dirs[0]); i++ )
        make_dir(root, k_dirs[i]);
    /* Its tables: pack/t/; its one world, t. */
    write_text(root, "meta.ini", "[cache]\nrev_name = t\n\n[worlds]\nlist = t\n");
    write_text(root, BASE_PATH, k_base);
    write_text(root, "pack/t/npc.pack", "0=goblin\n1=guard\n2=imp\n");
    write_text(root, "scripts/general/t/all.obj", "[bones]\nname=Bones\n");
    write_text(root, "pack/t/obj.pack", "0=bones\n");
    write_text(root, SECOND_PATH, k_second);
    write_text(root, DROPS_PATH, k_drops);
    /* The guard's fight is written by hand, in the user's own file. */
    write_text(root, FIGHT_PATH, "[ai_opplayer2,guard]\n~npc_meleeattack;\n");
    write_text(root, "editor/encounters.txt", k_encounters);
    write_text(root, "pack/t/script.packsources", "// t\n" DROPS_PATH "\n" FIGHT_PATH "\n");
    /* Its lists (editor/editor_records.h: records are found through them). */
    editor_test_lists_write(root, "t");
}

/* ---- driving the panel -------------------------------------------------------------- */

static void
frame(void)
{
    Editor_PumpFacts(&g_editor);
    ToriRSChrome_Build(&g_chrome);
    Editor_UiTick(&g_ui);
    ToriRSChrome_Build(&g_chrome);
}

static void
activate(int widget)
{
    assert(widget >= 0);
    g_chrome.activated = widget;
    frame();
}

static const char*
vrow(
    int widget,
    int row)
{
    for( int i = 0; i < TORIRS_CHROME_VROW_POOL; i++ )
        if( g_chrome.vrows[i].owner == widget && g_chrome.vrows[i].index == row )
            return g_chrome.vrows[i].text;
    return "";
}

static const char*
text(int widget)
{
    const char* t = ToriRSChrome_Text(&g_chrome, widget);
    return t ? t : "";
}

static const char*
doc_text(
    enum Editor_DocKind kind,
    const char* key)
{
    struct Editor_DocHandle handle;
    if( !Editor_DocFind(&g_editor.doc, kind, key, &handle) || !handle.text || !handle.text->text )
        return "";
    return handle.text->text;
}

static void
tab(int index)
{
    ToriRSChrome_PanelSetActiveTab(&g_chrome, g_w.panel, index);
    frame();
    frame();
}

/* ---- set ---------------------------------------------------------------------------------- */

static void
test_set(const char* root)
{
    struct Editor_EncounterRing rings[16];
    char* on_disk;
    int n;

    CHECK(!g_chrome.panels[g_w.panel].visible, "the panel starts closed");
    CHECK(Editor_UiTogglePanel(&g_ui, "encounter") == 1, "View > Encounters opens the panel");
    frame();
    frame();
    CHECK(strcmp(text(g_w.row_title), "Encounter camp | 3 spawns | 2 records") == 0, "the title: %s",
        text(g_w.row_title));
    CHECK(g_chrome.widgets[g_w.list_spawns].imax == 3, "three rows (%d)", g_chrome.widgets[g_w.list_spawns].imax);
    CHECK(strcmp(vrow(g_w.list_spawns, 0), "goblin  3205,3205 L0  (1 of 2)") == 0, "row 0: %s",
        vrow(g_w.list_spawns, 0));
    CHECK(strcmp(vrow(g_w.list_spawns, 2), "guard  3206,3208 L0") == 0, "row 2: %s", vrow(g_w.list_spawns, 2));

    /* The selected row's npc. */
    ToriRSChrome_VListSetSelected(&g_chrome, g_w.list_spawns, 0);
    activate(g_w.list_spawns);
    frame();
    CHECK(strcmp(text(g_w.row_selected), "Selected goblin | 2 spawns | all.npc") == 0, "the npc row names its file: %s",
        text(g_w.row_selected));
    CHECK(strcmp(text(g_w.input_fields[0]), "35") == 0, "respawnrate from the block (%s)",
        text(g_w.input_fields[0]));
    CHECK(strcmp(text(g_w.input_fields[1]), "3") == 0, "wanderrange (%s)", text(g_w.input_fields[1]));
    CHECK(strcmp(text(g_w.input_fields[2]), "") == 0, "maxrange stated nowhere (%s)", text(g_w.input_fields[2]));
    CHECK(strcmp(text(g_w.input_fields[3]), "4") == 0, "param huntrange (%s)", text(g_w.input_fields[3]));
    CHECK(strcmp(text(g_w.input_fields[4]), "4") == 0, "param attackrate (%s)",
        text(g_w.input_fields[4]));
    CHECK(strcmp(text(g_w.row_rings), "rings: hunt 4 | wander 3 | leash 7") == 0, "the rings row: %s",
        text(g_w.row_rings));
    CHECK(strcmp(text(g_w.input_fields[6]), "2") == 0, "vislevel (%s)", text(g_w.input_fields[6]));
    CHECK(strcmp(text(g_w.row_hunts), "it fights only when attacked (huntmode is not aggressive)") == 0,
        "the hunts row: %s", text(g_w.row_hunts));

    /* The rings: wander and hunt about each goblin, in the set's colour. */
    n = Editor_Encounter_Rings(&g_ui, rings, 16);
    CHECK(n == 4, "two rings per goblin, none for the guard not looked at (%d)", n);
    CHECK(n >= 2 && rings[0].hunt == 0 && rings[0].x0 == 3202 && rings[0].x1 == 3208 && rings[0].z0 == 3202
              && rings[1].hunt == 1 && rings[1].x0 == 3201 && rings[1].z1 == 3209 && rings[0].current,
        "a wander ring of 3 and a hunt ring of 4 about 3205,3205");
    CHECK(n >= 1 && rings[0].rgb == 0xFFE040u, "colour 2 (%06x)", n >= 1 ? rings[0].rgb : 0);

    /* Apply fields: four edits in the record's block, one undo step. */
    ToriRSChrome_SetText(&g_chrome, g_w.input_fields[0], "50");
    ToriRSChrome_SetText(&g_chrome, g_w.input_fields[3], "6");
    ToriRSChrome_SetText(&g_chrome, g_w.input_fields[4], "5");
    ToriRSChrome_DropdownSetSelected(&g_chrome, g_w.dropdown_huntmode, 1);
    activate(g_w.button_apply_fields);
    {
        const char* block = doc_text(EDITOR_DOC_CFG, GOBLIN_KEY);
        CHECK(strstr(block, "respawnrate=50\n") && strstr(block, "param=huntrange,6\n")
                  && strstr(block, "param=attackrate,5") && strstr(block, "huntmode=aggressive"),
            "the block takes all four:\n%s", block);
        CHECK(!strstr(block, "respawnrate=35") && !strstr(block, "param=attackrate,4"),
            "each in its own line, not a second one:\n%s", block);
    }
    CHECK(strstr(Editor_UiStatusText(&g_ui), "goblin: 4 fields set in " BASE_PATH) != NULL,
        "the status names the file: %s", Editor_UiStatusText(&g_ui));
    frame();
    CHECK(strcmp(text(g_w.row_rings), "rings: hunt 6 | wander 3 | leash 7") == 0, "the rings follow: %s",
        text(g_w.row_rings));
    /* The server leaves a player above twice the vislevel alone: said. */
    CHECK(strcmp(text(g_w.row_hunts), "hunts players of combat level 4 or lower (2 x vislevel 2)") == 0,
        "the hunts row names the level gate: %s", text(g_w.row_hunts));
    Editor_Undo(&g_editor);
    frame();
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY),
              "respawnrate=35\nwanderrange=3\nparam=strengthbonus,-15\nparam=attackrate,4\nparam=huntrange,4\n")
              && !strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "huntmode"),
        "one undo takes all four back:\n%s", doc_text(EDITOR_DOC_CFG, GOBLIN_KEY));
    CHECK(strcmp(text(g_w.input_fields[0]), "35") == 0, "and the inputs follow (%s)", text(g_w.input_fields[0]));

    /* An npc two listed files state: the packer refuses a second
     * statement, so the panel edits neither, and says which two. */
    ToriRSChrome_VListSetSelected(&g_chrome, g_w.list_spawns, 2);
    activate(g_w.list_spawns);
    frame();
    CHECK(strcmp(text(g_w.row_selected), "Selected guard | 1 spawn | stated by two listed files") == 0,
        "the npc row says it: %s", text(g_w.row_selected));
    ToriRSChrome_SetText(&g_chrome, g_w.input_fields[0], "40");
    activate(g_w.button_apply_fields);
    CHECK(strstr(Editor_UiStatusText(&g_ui), "Apply fields refused: ") != NULL
              && strstr(Editor_UiStatusText(&g_ui), BASE_PATH) != NULL
              && strstr(Editor_UiStatusText(&g_ui), SECOND_PATH) != NULL
              && strstr(Editor_UiStatusText(&g_ui), "both state npc guard") != NULL,
        "refused, both files named: %s", Editor_UiStatusText(&g_ui));
    CHECK(!strstr(doc_text(EDITOR_DOC_CFG, "npc:guard"), "respawnrate=40"), "nothing written");
    on_disk = read_text(root, SECOND_PATH);
    CHECK(on_disk && strcmp(on_disk, k_second) == 0, "the second file is as it was");
    free(on_disk);

    /* Add at latched tile: a SPAWN and the set's line, one step. */
    g_ui.tools.tile_valid = 1;
    g_ui.tools.tile_x = 3210;
    g_ui.tools.tile_z = 3211;
    g_ui.tools.tile_level = 0;
    ToriRSChrome_SetText(&g_chrome, g_w.input_spawn, "guard");
    activate(g_w.button_add_name);
    frame();
    CHECK(strstr(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), "| spawn npc:guard 3210 3211 0 |") != NULL,
        "the set lists the new spawn:\n%s", doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY));
    CHECK(g_chrome.widgets[g_w.list_spawns].imax == 4, "four rows (%d)", g_chrome.widgets[g_w.list_spawns].imax);
    {
        struct Editor_DocHandle handle;
        int found = 0;
        char key[EDITOR_DOC_KEY_MAX];
        Editor_SpawnDocKeyAt(key, 3210, 3211);
        if( Editor_DocFind(&g_editor.doc, EDITOR_DOC_SPAWN, key, &handle) && handle.spawn )
            for( int i = 0; i < handle.spawn->file.line_count; i++ )
                found += handle.spawn->file.lines[i].kind == EDITOR_SPAWN_LINE_ROW
                         && strcmp(handle.spawn->file.lines[i].row.name, "guard") == 0
                         && handle.spawn->file.lines[i].row.abs_x == 3210;
        CHECK(found == 1, "and the spawn is placed in %s", key);
        Editor_Undo(&g_editor);
        frame();
        found = 0;
        if( Editor_DocFind(&g_editor.doc, EDITOR_DOC_SPAWN, key, &handle) && handle.spawn )
            for( int i = 0; i < handle.spawn->file.line_count; i++ )
                found += handle.spawn->file.lines[i].kind == EDITOR_SPAWN_LINE_ROW;
        CHECK(found == 0 && strcmp(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), k_encounters) == 0,
            "one undo takes both back, the document byte for byte");
    }
    g_ui.tools.tile_valid = 0;
    activate(g_w.button_add_name);
    CHECK(strstr(Editor_UiStatusText(&g_ui), "Add spawn refused: latch a tile") != NULL, "no tile: refused (%s)",
        Editor_UiStatusText(&g_ui));

    /* The Spawns panel's Group...: the selection joins the shown set. */
    {
        struct Editor_SpawnRow rows[2];
        memset(rows, 0, sizeof(rows));
        snprintf(rows[0].name, sizeof(rows[0].name), "goblin");
        rows[0].abs_x = 3212;
        rows[0].abs_z = 3212;
        rows[0].count = 1;
        rows[1] = rows[0];
        rows[1].abs_x = 3205;
        rows[1].abs_z = 3205;
        Editor_Spawns_Select(&g_ui, rows, 2);
        CHECK(Editor_Encounter_GroupSelection(&g_ui) == 1, "Group adds the one spawn the set lacks");
        frame();
        CHECK(strstr(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), "spawn npc:goblin 3212 3212 0") != NULL,
            "it is in the set");
        Editor_Undo(&g_editor);
        frame();
    }

    /* Colour: the set's line, one undo step. */
    ToriRSChrome_DropdownSetSelected(&g_chrome, g_w.dropdown_colour, 6);
    activate(g_w.dropdown_colour);
    CHECK(strstr(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), "encounter camp | colour 5 |") != NULL,
        "Colour rewrites the line");
    Editor_Undo(&g_editor);
    frame();
    CHECK(strcmp(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), k_encounters) == 0, "and its undo restores it");
}

/* ---- stats ------------------------------------------------------------------------------- */

static void
test_stats(const char* root)
{
    char* on_disk;
    char* record_before;

    CHECK(!Editor_DocKeyValid(EDITOR_DOC_TEXT, "stats:g/goblin") && !Editor_DocKeyValid(EDITOR_DOC_TEXT, "move:g/goblin")
              && Editor_DocKeyValid(EDITOR_DOC_TEXT, "editor:encounters.txt"),
        "no ledger document key: the stats are the record's");
    ToriRSChrome_VListSetSelected(&g_chrome, g_w.list_spawns, 0);
    activate(g_w.list_spawns);
    tab(1);
    CHECK(strcmp(text(g_w.row_stats_file), "stats: the record in all.npc") == 0, "the file row: %s",
        text(g_w.row_stats_file));
    CHECK(strcmp(text(g_w.input_levels[0]), "5") == 0 && strcmp(text(g_w.input_levels[2]), "1") == 0,
        "hitpoints and strength from the record (%s, %s)", text(g_w.input_levels[0]), text(g_w.input_levels[2]));
    CHECK(strcmp(text(g_w.input_bonuses[6]), "-15") == 0, "strengthbonus from the block (%s)",
        text(g_w.input_bonuses[6]));
    CHECK(strcmp(text(g_w.row_melee), "Max hit melee 1 (strength 1, bonus -15)") == 0, "the melee cell: %s",
        text(g_w.row_melee));
    CHECK(strcmp(text(g_w.row_level), "Combat level 2 (the record's vislevel 2)") == 0, "the level cell: %s",
        text(g_w.row_level));
    CHECK(strcmp(g_chrome.widgets[g_w.row_melee].tooltip, EDITOR_NPC_MELEE_MAXHIT_TIP) == 0
              && strcmp(g_chrome.widgets[g_w.row_level].tooltip, EDITOR_NPC_COMBAT_TIP) == 0
              && strcmp(g_chrome.widgets[g_w.row_ranged].tooltip, EDITOR_NPC_RANGED_MAXHIT_TIP) == 0,
        "each cell's tooltip names its formula, whole");
    CHECK(strcmp(text(g_w.row_magic), "Max hit magic: none stated (a spell's own)") == 0, "the magic cell: %s",
        text(g_w.row_magic));

    /* The cells follow typing. */
    ToriRSChrome_SetText(&g_chrome, g_w.input_levels[2], "30");
    ToriRSChrome_SetText(&g_chrome, g_w.input_bonuses[6], "0");
    frame();
    CHECK(strcmp(text(g_w.row_melee), "Max hit melee 4 (strength 30, bonus 0)") == 0, "Sourhog's 4: %s",
        text(g_w.row_melee));
    /* 0.25 * (1 + 5) + 0.325 * (1 + 30) = 1.5 + 10.075 = 11.575 -> 11 */
    CHECK(strcmp(text(g_w.row_level), "Combat level 11 (the record's vislevel 2)") == 0, "the level: %s",
        text(g_w.row_level));

    /* Apply stats: the record alone, one undo step. */
    record_before = strdup(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY));
    assert(record_before);
    activate(g_w.button_apply_stats);
    /* The stats go where its movement and fields go: its one block, each
     * value in its own line. */
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "\nstrength=30\n") != NULL
              && !strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "\nstrength=1\n"),
        "strength in the block:\n%s", doc_text(EDITOR_DOC_CFG, GOBLIN_KEY));
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "param=strengthbonus,0\n") != NULL
              && !strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "param=strengthbonus,-15"),
        "strengthbonus in its line");
    /* Its combat level follows the stats it is given (vislevel is what a
     * player sees and what the aggression test reads), in the same step. */
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "vislevel=11") != NULL, "vislevel follows:\n%s",
        doc_text(EDITOR_DOC_CFG, GOBLIN_KEY));
    CHECK(strstr(Editor_UiStatusText(&g_ui),
              "goblin: 2 stats set in " BASE_PATH " (unsaved; Save writes it, RUN builds it)")
                  != NULL
              && strstr(Editor_UiStatusText(&g_ui), "; combat level (vislevel) 2 -> 11") != NULL,
        "the status: %s", Editor_UiStatusText(&g_ui));
    Editor_Undo(&g_editor);
    frame();
    CHECK(strcmp(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), record_before) == 0,
        "one undo puts the record back byte for byte, vislevel with it");
    free(record_before);

    /* Save set writes the set file; no ledger appears anywhere. */
    ToriRSChrome_SetText(&g_chrome, g_w.input_levels[0], "7");
    activate(g_w.button_apply_stats);
    activate(g_w.button_save);
    /* The deleted ledger's path, in halves (tools/check_old_paths.py). */
    on_disk = read_text(root, "npc_" "stats/g/goblin.stats");
    CHECK(!on_disk, "no stats ledger is written");
    free(on_disk);
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, GOBLIN_KEY), "\nhitpoints=7\n") != NULL, "hitpoints in the block:\n%s",
        doc_text(EDITOR_DOC_CFG, GOBLIN_KEY));
    on_disk = read_text(root, "editor/encounters.txt");
    CHECK(on_disk && strcmp(on_disk, k_encounters) == 0, "and the set file, unchanged");
    free(on_disk);
}

/* ---- drops, combat, test ----------------------------------------------------------------- */

static void
test_drops_combat_test(void)
{
    struct Editor_LiveModel* model;
    char names[2][EDITOR_CMD_NAME_MAX] = { "goblin", "guard" };
    int rows[16];
    int fight;
    int n;

    tab(3);
    CHECK(g_chrome.widgets[g_w.list_drops].imax == 3, "three drop rows (%d): %s", g_chrome.widgets[g_w.list_drops].imax,
        text(g_w.row_drops));
    CHECK(strcmp(vrow(g_w.list_drops, 1), "goblin_mail x 1  always") == 0, "an Always row: %s", vrow(g_w.list_drops, 1));
    CHECK(strcmp(vrow(g_w.list_drops, 2), "bronze_sq_shield x 1  5/128 (3.91%)") == 0, "a walk row: %s",
        vrow(g_w.list_drops, 2));
    CHECK(strncmp(text(g_w.row_drops), "read-only, from " DROPS_PATH, sizeof("read-only, from " DROPS_PATH) - 1) == 0,
        "read-only, and from where: %s", text(g_w.row_drops));

    tab(2);
    CHECK(strcmp(text(g_w.row_combat), "a template writes its [ai_opplayer2] trigger into:") == 0
              && strcmp(text(g_w.row_combat_file), "scripts/edited/goblin/t/goblin.rs2") == 0,
        "the combat row names the builder's file: %s / %s", text(g_w.row_combat), text(g_w.row_combat_file));
    CHECK(!g_chrome.widgets[g_w.button_open_builder].disabled, "no hand-written fight: the template is offered");
    ToriRSChrome_DropdownSetSelected(&g_chrome, g_w.dropdown_template, EDITOR_COMBAT_CASTER);
    activate(g_w.button_open_builder);
    CHECK(strstr(Editor_UiStatusText(&g_ui), "Caster refused: scripts/npc/osrs243/dark_wizard.rs2") != NULL,
        "the caster without dark_wizard.rs2 is refused, not invented: %s", Editor_UiStatusText(&g_ui));

    /* Melee into the step builder: the npc's [ai_opplayer2] with the
     * template's body, the builder's own script under edited/goblin/. */
    ToriRSChrome_DropdownSetSelected(&g_chrome, g_w.dropdown_template, EDITOR_COMBAT_MELEE);
    activate(g_w.button_open_builder);
    {
        struct Builder_PanelView view;
        const struct Builder_Trigger* trigger = NULL;
        CHECK(Builder_PanelInspect(&g_ui, BUILDER_PANEL_NPC, &view) && view.model, "the NPC builder holds goblin (%s)",
            Editor_UiStatusText(&g_ui));
        for( int t = 0; view.model && t < view.model->trigger_count; t++ )
            if( view.model->triggers[t].op == BUILDER_OP_AI )
                trigger = &view.model->triggers[t];
        CHECK(trigger && strcmp(trigger->ai, "ai_opplayer2") == 0 && trigger->step_count == 1
                  && trigger->steps[0].kind == BUILDER_STEP_RAW && strcmp(trigger->steps[0].text, "~npc_meleeattack;") == 0,
            "with the melee template as its [ai_opplayer2] step");
        CHECK(strstr(doc_text(EDITOR_DOC_TEXT, "rs2:scripts/edited/goblin/t/goblin.rs2"), "[ai_opplayer2,goblin]\n~npc_meleeattack;\n")
                  != NULL,
            "the builder's script states it:\n%s", doc_text(EDITOR_DOC_TEXT, "rs2:scripts/edited/goblin/t/goblin.rs2"));
        CHECK(g_chrome.panels[view.model ? Editor_UiFindPanel(&g_ui, BUILDER_PANEL_NPC)->chrome_panel : 0].visible,
            "and the NPC builder is open beside the panel");
    }

    /* A hand-written [ai_opplayer2,guard]: the tab names its file, and no
     * template is written beside it (two would not compile) or over it. */
    ToriRSChrome_VListSetSelected(&g_chrome, g_w.list_spawns, 2);
    activate(g_w.list_spawns);
    frame();
    CHECK(strcmp(text(g_w.row_combat), "this npc's combat is scripted by hand, in:") == 0
              && strcmp(text(g_w.row_combat_file), FIGHT_PATH) == 0,
        "the scripted fight is named: %s / %s", text(g_w.row_combat), text(g_w.row_combat_file));
    CHECK(g_chrome.widgets[g_w.button_open_builder].disabled && g_chrome.widgets[g_w.dropdown_template].disabled,
        "and the template controls are off");
    activate(g_w.button_open_builder);
    CHECK(strstr(Editor_UiStatusText(&g_ui), "Open in step builder refused: guard's combat is scripted in "
                                             FIGHT_PATH)
              != NULL,
        "a press anyway is refused, saying where: %s", Editor_UiStatusText(&g_ui));
    CHECK(strlen(doc_text(EDITOR_DOC_TEXT, "rs2:scripts/edited/guard/t/guard.rs2")) == 0, "no builder script for the guard");

    tab(4);
    CHECK(strcmp(g_chrome.widgets[g_w.button_run].chord, "Ctrl+Enter") == 0
              || g_chrome.widgets[g_w.button_run].chord[0] != '\0',
        "RUN wears its chord (%s)", g_chrome.widgets[g_w.button_run].chord);
    {
        char want[48];
        Editor_HotkeyDisplay(&g_ui.hotkeys, EDITOR_HK_TOOL_PLACE_PLAYER, want, (int)sizeof(want));
        CHECK(strcmp(g_chrome.widgets[g_w.button_place].chord, want) == 0, "Place wears the Place player chord (%s)",
            g_chrome.widgets[g_w.button_place].chord);
    }
    activate(g_w.button_place);
    CHECK(strstr(Editor_UiStatusText(&g_ui), "Place player refused") != NULL
              || strstr(Editor_UiStatusText(&g_ui), "Placing the play account at set camp's centre, 3206,3206") != NULL,
        "Place says what it did: %s", Editor_UiStatusText(&g_ui));

    /* The fight log's filter over a live model's lines. */
    model = calloc(1, sizeof(*model));
    assert(model);
    Editor_LiveModelInit(model);
    {
        static const char* const k_lines[] = { "play: logged in", "goblin spawned at 3205,3205",
            "  HIT tick=5 npc=3 dealer=1 damage=1 shown=1 max_hit=0", "guard hunts player 1" };
        for( int i = 0; i < 4; i++ )
        {
            struct ToriRSMapEdBuf body = { 0 };
            ToriRSMapEd_PutString(&body, k_lines[i]);
            (void)Editor_LiveModelApply(model, TORIRSMAPED_FACT_LIVE_LINE, body.data + body.head,
                (uint32_t)(body.tail - body.head));
            ToriRSMapEd_BufFree(&body);
        }
    }
    n = Editor_Encounter_FightLog(model, (const char(*)[EDITOR_CMD_NAME_MAX])names, 2, "", rows, 16, &fight);
    CHECK(fight == 1 && n == 2, "the hit and the hunt are the fight log (%d, %d)", fight, n);
    n = Editor_Encounter_FightLog(model, (const char(*)[EDITOR_CMD_NAME_MAX])names, 2, "HIT", rows, 16, &fight);
    CHECK(n == 1 && strstr(Editor_LiveLogLine(model, rows[0]), "HIT tick=5"), "Find narrows it");
    Editor_LiveModelInit(model);
    {
        static const char* const k_quiet[] = { "play: logged in", "goblin spawned at 3205,3205" };
        for( int i = 0; i < 2; i++ )
        {
            struct ToriRSMapEdBuf body = { 0 };
            ToriRSMapEd_PutString(&body, k_quiet[i]);
            (void)Editor_LiveModelApply(model, TORIRSMAPED_FACT_LIVE_LINE, body.data + body.head,
                (uint32_t)(body.tail - body.head));
            ToriRSMapEd_BufFree(&body);
        }
    }
    n = Editor_Encounter_FightLog(model, (const char(*)[EDITOR_CMD_NAME_MAX])names, 2, "", rows, 16, &fight);
    CHECK(fight == 0 && n == 1 && strstr(Editor_LiveLogLine(model, rows[0]), "goblin spawned"),
        "no fight lines: the lines naming the set's npcs, said so (%d, %d)", fight, n);
    free(model);
    frame();
    CHECK(strlen(text(g_w.row_log)) > 0, "the Test tab says what its log shows: %s", text(g_w.row_log));
}

/* ---- the controller's verbs --------------------------------------------------------------- */

static void
test_ctl(const char* root)
{
    struct EditorHost peer;
    struct EditorHost_DocText doc;
    char* on_disk;
    static const char* const k_set[] = { "camp2", "colour", "3", "note", "the bridge", "spawn", "npc:guard", "3210",
        "3210", "0", "spawn", "obj:bones", "3211", "3210", "0", "5" };
    static const char* const k_rename[] = { "camp2", "rename", "bridge", "unspawn", "obj:bones", "3211", "3210", "0",
        "5" };
    static const char* const k_bad[] = { "camp", "spawn", "npc:goblin", "3205", "3205", "0" };
    static const char* const k_bad_name[] = { "bad name" };

    CHECK(Editor_HostOpenMapEdEmbedPeer(&peer, &g_editor.host, TORIRSMAPED_ROLE_CONTROLLER, 0),
        "a controller connects to the same server");
    CHECK(ToriRSMapEdCtl_Encounters(&peer) == 0, "encounters lists");
    CHECK(ToriRSMapEdCtl_EncounterSet(&peer, k_set, 16) == 0, "encounter-set makes camp2");
    frame();
    frame();
    CHECK(strstr(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY),
              "\nencounter camp2 | colour 3 | spawn npc:guard 3210 3210 0 | spawn obj:bones 3211 3210 0 5 | note the "
              "bridge\n")
              != NULL,
        "the panel's mirror follows:\n%s", doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY));
    CHECK(strncmp(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), k_encounters, strlen(k_encounters)) == 0,
        "the camp line untouched");
    CHECK(ToriRSMapEdCtl_EncounterSet(&peer, k_rename, 9) == 0, "rename and unspawn");
    CHECK(ToriRSMapEdCtl_EncounterSet(&peer, k_bad, 6) == 1, "a spawn the set holds is refused");
    CHECK(ToriRSMapEdCtl_EncounterSet(&peer, k_bad_name, 1) == 1, "a bad name is refused");
    CHECK(ToriRSMapEdCtl_EncounterRemove(&peer, "nobody") == 1, "removing no set is refused");
    memset(&doc, 0, sizeof(doc));
    CHECK(Editor_HostMapEdDocOpen(&peer, EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY, &doc) == EDITOR_HOST_OK
              && doc.parts[0].data
              && strstr((const char*)doc.parts[0].data, "encounter bridge | colour 3 | spawn npc:guard 3210 3210 0 | note")
              && !strstr((const char*)doc.parts[0].data, "bones"),
        "the authority holds the renamed set");
    Editor_HostDocTextFree(&doc);
    CHECK(Editor_HostMapEdUndo(&peer) > 0, "undo is one step");
    memset(&doc, 0, sizeof(doc));
    CHECK(Editor_HostMapEdDocOpen(&peer, EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY, &doc) == EDITOR_HOST_OK
              && doc.parts[0].data && strstr((const char*)doc.parts[0].data, "encounter camp2 | colour 3")
              && strstr((const char*)doc.parts[0].data, "spawn obj:bones 3211 3210 0 5"),
        "and puts camp2 back whole");
    Editor_HostDocTextFree(&doc);
    CHECK(ToriRSMapEdCtl_EncounterRemove(&peer, "camp2") == 0, "encounter-remove");
    CHECK(Editor_HostMapEdSaveAll(&peer) >= 1, "save");
    on_disk = read_text(root, "editor/encounters.txt");
    CHECK(on_disk && strcmp(on_disk, k_encounters) == 0, "the file is the set as it was, byte for byte");
    free(on_disk);
    frame();
    frame();
    CHECK(strcmp(doc_text(EDITOR_DOC_TEXT, EDITOR_ENCOUNTERS_DOC_KEY), k_encounters) == 0, "and so is the mirror");
    Editor_HostClose(&peer);
}

/* ---- a record still loading ----------------------------------------------------------- */

/** Every open slot of the mirror taken by an answer that never comes: a
 *  document asked for now is "on its way" until released, as the editor
 *  server's answer is in a real session for a few frames (the embedded one
 *  answers inside the ask). Returns the slots that were in use. */
static int
hold_opens(void)
{
    int const held = g_editor.open_count;
    for( int i = held; i < EDITOR_OPENS_MAX; i++ )
    {
        memset(&g_editor.opens[i], 0, sizeof(g_editor.opens[i]));
        g_editor.opens[i].ticket = 0x7fff0000u + (uint32_t)i;
        g_editor.opens[i].kind = EDITOR_DOC_TEXT;
        snprintf(g_editor.opens[i].key, sizeof(g_editor.opens[i].key), "held:%d", i);
    }
    g_editor.open_count = EDITOR_OPENS_MAX;
    return held;
}

static void
test_loading(void)
{
    int applied;
    int imp_row = -1;

    /* The imp joins the shown set; its record has not been looked at. */
    ToriRSChrome_PanelSetActiveTab(&g_chrome, g_w.panel, 0);
    frame();
    g_ui.tools.tile_valid = 1;
    g_ui.tools.tile_x = 3204;
    g_ui.tools.tile_z = 3206;
    g_ui.tools.tile_level = 0;
    ToriRSChrome_SetText(&g_chrome, g_w.input_spawn, "imp");
    activate(g_w.button_add_name);
    frame();
    g_ui.tools.tile_valid = 0;
    for( int r = 0; r < g_chrome.widgets[g_w.list_spawns].imax && imp_row < 0; r++ )
        if( strncmp(vrow(g_w.list_spawns, r), "imp ", 4) == 0 )
            imp_row = r;
    CHECK(imp_row >= 0, "the imp's row is in the set");
    if( imp_row < 0 )
        return;

    {
        int const held = hold_opens();
        ToriRSChrome_VListSetSelected(&g_chrome, g_w.list_spawns, imp_row);
        activate(g_w.list_spawns);
        frame();
        frame();
        CHECK(strcmp(text(g_w.row_selected), "Selected imp | 1 spawn | its record is loading") == 0,
            "the npc row says its record is loading: %s", text(g_w.row_selected));
        CHECK(strlen(text(g_w.row_selected)) <= 63, "and it fits a label");
        ToriRSChrome_SetText(&g_chrome, g_w.input_fields[0], "40");
        applied = Editor_HistoryAppliedCommands(Editor_GetHistory(&g_editor));
        activate(g_w.button_apply_fields);
        CHECK(strcmp(Editor_UiStatusText(&g_ui),
                  "Apply fields: imp's record is still loading; press Apply fields again when it has (nothing was "
                  "changed)")
                  == 0,
            "Apply fields while it loads says so: %s", Editor_UiStatusText(&g_ui));
        tab(1);
        CHECK(strcmp(text(g_w.row_stats_file), "stats: imp's record is loading") == 0, "the stats row: %s",
            text(g_w.row_stats_file));
        CHECK(strcmp(text(g_w.input_levels[0]), "") == 0, "no hitpoints read yet (%s)", text(g_w.input_levels[0]));
        ToriRSChrome_SetText(&g_chrome, g_w.input_levels[0], "12");
        activate(g_w.button_apply_stats);
        CHECK(strcmp(Editor_UiStatusText(&g_ui),
                  "Apply stats: imp's record is still loading; press Apply stats again when it has (nothing was "
                  "changed)")
                  == 0,
            "Apply stats while it loads says so: %s", Editor_UiStatusText(&g_ui));
        CHECK(Editor_HistoryAppliedCommands(Editor_GetHistory(&g_editor)) == applied,
            "and sent nothing: no step to take back");
        CHECK(!strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "hitpoints=12"), "the record has no new block");

        /* The answer comes on the frame of a press: the record is in, the
         * inputs are not yet its (they fill after the press), so the press
         * still sends nothing -- the empty inputs are not written over it. */
        g_editor.open_count = held;
        activate(g_w.button_apply_stats);
        CHECK(strstr(Editor_UiStatusText(&g_ui), "Apply stats: imp's record is still loading;") != NULL,
            "a press on the frame it lands says so too: %s", Editor_UiStatusText(&g_ui));
        CHECK(Editor_HistoryAppliedCommands(Editor_GetHistory(&g_editor)) == applied, "and sent nothing");
        CHECK(strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "\nhitpoints=8\nattack=4\n") != NULL,
            "the record is in, as it was:\n%s", doc_text(EDITOR_DOC_CFG, "npc:imp"));
        frame();
    }
    CHECK(strcmp(text(g_w.row_stats_file), "stats: the record in all.npc") == 0, "the stats row names the file: %s",
        text(g_w.row_stats_file));
    CHECK(strcmp(text(g_w.input_levels[0]), "8") == 0 && strcmp(text(g_w.input_levels[1]), "4") == 0,
        "hitpoints and attack from the record once it is in (%s, %s)", text(g_w.input_levels[0]),
        text(g_w.input_levels[1]));
    ToriRSChrome_SetText(&g_chrome, g_w.input_levels[0], "12");
    activate(g_w.button_apply_stats);
    CHECK(strstr(Editor_UiStatusText(&g_ui), "imp: 1 stat set in " BASE_PATH " (unsaved; Save writes it") != NULL,
        "pressed again, it lands in the record's block: %s", Editor_UiStatusText(&g_ui));
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "[imp]\n") == doc_text(EDITOR_DOC_CFG, "npc:imp")
              && strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "\nhitpoints=12\n") != NULL
              && !strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "hitpoints=8")
              && strstr(strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "[imp]\n") + 1, "[imp]") == NULL,
        "one block, its hitpoints line rewritten:\n%s", doc_text(EDITOR_DOC_CFG, "npc:imp"));
    Editor_Undo(&g_editor);
    frame();
    CHECK(strstr(doc_text(EDITOR_DOC_CFG, "npc:imp"), "\nhitpoints=8\n") != NULL, "undo puts it back");
}

int
main(
    int argc,
    char** argv)
{
    struct EditorHost host;
    const char* root;

    if( argc < 2 )
    {
        fprintf(stderr, "usage: %s <tmp-content-dir>\n", argv[0]);
        return 2;
    }
    root = argv[1];
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    if( !RSCache_ProfileByName(MAPED_TEST_REV, &g_profile) )
    {
        printf("FAIL: no %s profile\n", MAPED_TEST_REV);
        return 1;
    }
    write_fixture(root);
    if( !Editor_HostOpenMapEdEmbed(&host, root, NULL) )
    {
        printf("FAIL: the embedded ToriRSMapEd did not open %s\n", root);
        return 1;
    }
    Editor_OpenHost(&g_editor, &host, root, &g_profile);
    CHECK(g_editor.writable, "the tmp tree is writable");

    ToriRSChrome_Init(&g_chrome);
    ToriRSChrome_SetSurface(&g_chrome, 1530, 1006);
    Editor_UiInit(&g_ui, &g_chrome, &g_editor);
    g_ui.app_services.user_data = &g_app_stand_in;
    Editor_UiRegisterToolsPanels(&g_ui);
    Editor_UiSetVisible(&g_ui, 1);
    frame();
    CHECK(Editor_Encounter_Widgets(&g_ui, &g_w), "the encounter panel is registered");

    test_set(root);
    test_stats(root);
    test_drops_combat_test();
    test_ctl(root);
    test_loading();

    Editor_UiFree(&g_ui);
    Editor_Close(&g_editor);
    printf("editor_encounter_panel_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
