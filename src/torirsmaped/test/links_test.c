/*
 * test-editor-links (src/maped/links.mk): torirsmaped/torirs_maped_links.h
 * over the real content tree, read only, then over trees it writes under
 * the scratch folder; and editor_open_cmd.h's external editor command.
 *
 *   ./editor_links_test <content dir> <scratch dir>
 */

#include "editor/editor_open_cmd.h"
#include "torirsmaped/torirs_maped_links.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                                                              \
    do                                                                                                               \
    {                                                                                                                \
        g_checks++;                                                                                                  \
        if( !(cond) )                                                                                                \
        {                                                                                                            \
            g_failed++;                                                                                              \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf(__VA_ARGS__);                                                                                     \
            printf("\n");                                                                                            \
        }                                                                                                            \
        else                                                                                                         \
        {                                                                                                            \
            printf("ok   ");                                                                                         \
            printf(__VA_ARGS__);                                                                                     \
            printf("\n");                                                                                            \
        }                                                                                                            \
    } while( 0 )

#define ROWS 128

static const char* g_content;

static void
load(
    const char* world,
    struct ToriRSMapEdCompileSet* set,
    struct ToriRSMapEdTriggerIndex* index)
{
    char why[256];
    int const ok = ToriRSMapEd_CompileSetLoad(g_content, world, set, why, sizeof(why));
    CHECK(ok, "%s: the compile set loads (%d scripts, %d spawn files, %d arrows)%s%s", world, set->file_count,
        set->spawn_count, set->arrow_count, ok ? "" : ": ", why);
    ToriRSMapEd_TriggerIndexBuild(g_content, set, index);
}

/** The effective row of `trigger` among `rows`, or NULL. */
static const struct ToriRSMapEdLink*
effective(
    const struct ToriRSMapEdLink* rows,
    int n,
    const char* trigger)
{
    for( int i = 0; i < n; i++ )
        if( rows[i].effective && strcmp(rows[i].trigger, trigger) == 0 )
            return &rows[i];
    return NULL;
}

static void
test_tanner(void)
{
    static const struct
    {
        const char* world;
        const char* want;
        enum ToriRSMapEdLinkOrigin origin;
    } cases[] = {
        { "osrs243", "server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2", TORIRSMAPED_LINK_OWN },
        { "torirs", "server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2", TORIRSMAPED_LINK_OFFICIAL },
        { "torirs_extras", "server/scripts/torirs_extras/areas/area_alkharid/scripts/tanner.rs2",
            TORIRSMAPED_LINK_OWN },
    };
    for( size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++ )
    {
        struct ToriRSMapEdCompileSet set;
        struct ToriRSMapEdTriggerIndex index;
        struct ToriRSMapEdLink rows[ROWS];
        const struct ToriRSMapEdLink* hit;
        int n;
        int tanner_rows = 0;

        load(cases[c].world, &set, &index);
        n = ToriRSMapEd_LinksForEntity(&set, &index, "npc", "tanner", NULL, rows, ROWS);
        hit = effective(rows, n, "opnpc1");
        CHECK(hit && strcmp(hit->rel, cases[c].want) == 0 && hit->tier == TORIRSMAPED_LINK_SPECIFIC,
            "%s: [opnpc1,tanner] runs %s:%d (%s)", cases[c].world, hit ? hit->rel : "(none)", hit ? hit->line : 0,
            hit ? hit->note : "");
        CHECK(hit && hit->origin == cases[c].origin, "%s: tanner's handler is %s", cases[c].world,
            hit ? ToriRSMapEd_LinkOriginName(hit->origin) : "(none)");
        for( int i = 0; i < n; i++ )
            tanner_rows += strcmp(rows[i].header, "[opnpc1,tanner]") == 0;
        CHECK(tanner_rows == 1, "%s: only the file the world compiles is listed for [opnpc1,tanner] (%d rows)",
            cases[c].world, tanner_rows);
        ToriRSMapEd_TriggerIndexFree(&index);
        ToriRSMapEd_CompileSetFree(&set);
    }
}

static void
test_compile_sets(void)
{
    struct ToriRSMapEdCompileSet a;
    struct ToriRSMapEdCompileSet t;
    struct ToriRSMapEdCompileSet x;
    struct ToriRSMapEdTriggerIndex ia;
    struct ToriRSMapEdTriggerIndex it;
    struct ToriRSMapEdTriggerIndex ix;
    char why[200];
    struct ToriRSMapEdCompileSet none;

    load("osrs243", &a, &ia);
    load("torirs", &t, &it);
    load("torirs_extras", &x, &ix);
    CHECK(a.labelled && !t.labelled && strcmp(t.rev, "osrs243") == 0, "osrs243 is labelled, torirs is on osrs243");
    CHECK(ToriRSMapEd_CompileSetHas(&a, "server/scripts/osrs243/skill_cooking/scripts/cooking.rs2")
              && !ToriRSMapEd_CompileSetHas(&t, "server/scripts/osrs243/skill_cooking/scripts/cooking.rs2")
              && ToriRSMapEd_CompileSetHas(&t, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2"),
        "torirs's list names its own cooking.rs2, not osrs243's");
    CHECK(!ToriRSMapEd_CompileSetHas(&a, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2"),
        "osrs243 compiles no other world's file");
    CHECK(ToriRSMapEd_CompileSetHas(&x, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2")
              && !ToriRSMapEd_CompileSetHas(&t, "server/scripts/torirs_extras/areas/area_alkharid/scripts/tanner.rs2"),
        "torirs_extras's list names torirs's cooking.rs2; torirs's names none of torirs_extras's files");
    {
        /* The arrow comes from the list's version note, never from a folder. */
        const struct ToriRSMapEdArrow* arrow
            = ToriRSMapEd_CompileSetArrowFor(&t, "server/scripts/osrs243/skill_cooking/scripts/cooking.rs2");
        CHECK(arrow && strcmp(arrow->copy, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2") == 0
                  && strlen(arrow->hash) == 16,
            "torirs's cooking.rs2 is its own file made from osrs243's, from the note in its list");
    }
    /* Whose file it is is its path's (the save's one rule,
     * editor_worldfile.h Editor_WorldFileInPlace), whoever else lists it:
     * torirs's own cooking.rs2 is torirs's, and from torirs_extras, whose
     * list names it too, another world's. */
    CHECK(ToriRSMapEd_LinkOrigin(&t, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2") == TORIRSMAPED_LINK_OWN
              && ToriRSMapEd_LinkOrigin(&x, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2")
                     == TORIRSMAPED_LINK_INHERITED
              && ToriRSMapEd_LinkOrigin(&t, "server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2")
                     == TORIRSMAPED_LINK_OFFICIAL
              && ToriRSMapEd_LinkOrigin(&a, "server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2")
                     == TORIRSMAPED_LINK_OWN,
        "origin by place: torirs's file is torirs's own and torirs_extras's inherited; osrs243's is official on "
        "torirs and its own on osrs243");
    CHECK(t.file_count < a.file_count + 200 && t.file_count > a.file_count && x.file_count > t.file_count,
        "the sets grow by the worlds' own files (osrs243 %d, torirs %d, torirs_extras %d)", a.file_count,
        t.file_count, x.file_count);
    CHECK(ToriRSMapEd_CompileSetHas(&t, "server/scripts/torirs/thistle/thistle.spawn")
              && !ToriRSMapEd_CompileSetHas(&a, "server/scripts/torirs/thistle/thistle.spawn"),
        "torirs spawns from thistle.spawn, osrs243 does not");
    CHECK(!ToriRSMapEd_CompileSetLoad(g_content, "no_such_world", &none, why, sizeof(why)) && why[0],
        "a world with no script.packsources is refused: %s", why);
    ToriRSMapEd_CompileSetFree(&none);
    ToriRSMapEd_TriggerIndexFree(&ia);
    ToriRSMapEd_TriggerIndexFree(&it);
    ToriRSMapEd_TriggerIndexFree(&ix);
    ToriRSMapEd_CompileSetFree(&a);
    ToriRSMapEd_CompileSetFree(&t);
    ToriRSMapEd_CompileSetFree(&x);
}

static void
test_torirs_lookups(void)
{
    struct ToriRSMapEdCompileSet set;
    struct ToriRSMapEdTriggerIndex index;
    struct ToriRSMapEdLink rows[ROWS];
    const struct ToriRSMapEdLink* hit;
    int n;

    load("torirs", &set, &index);

    /* A closed door: no specific handler, only its category's. */
    n = ToriRSMapEd_LinksForEntity(&set, &index, "loc", "poordoor", "door_closed", rows, ROWS);
    hit = effective(rows, n, "oploc1");
    CHECK(hit && hit->tier == TORIRSMAPED_LINK_CATEGORY
              && strcmp(hit->rel, "server/scripts/osrs243/doors/scripts/doors.rs2") == 0
              && strcmp(hit->header, "[oploc1,_door_closed]") == 0,
        "poordoor (category door_closed) opens through %s at %s:%d", hit ? hit->header : "(none)",
        hit ? hit->rel : "", hit ? hit->line : 0);
    n = ToriRSMapEd_LinksForEntity(&set, &index, "loc", "poordoor", NULL, rows, ROWS);
    CHECK(!effective(rows, n, "oploc1"), "without its category the door has no oploc1 handler (exact name finds nothing)");

    /* torirs_extras's list names torirs's quest file too; it is in torirs's
     * place, so torirs's own (edited in place: torirs_extras sees the edit). */
    n = ToriRSMapEd_LinksForEntity(&set, &index, "npc", "thistle_elder", NULL, rows, ROWS);
    hit = effective(rows, n, "opnpc1");
    CHECK(hit && strcmp(hit->rel, "server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2") == 0
              && hit->origin == TORIRSMAPED_LINK_OWN,
        "thistle_elder's [opnpc1] is in %s:%d, torirs's own (%s)", hit ? hit->rel : "(none)", hit ? hit->line : 0,
        hit ? hit->note : "");

    n = ToriRSMapEd_LinksForEntity(&set, &index, "npc", "hans", NULL, rows, ROWS);
    hit = effective(rows, n, "opnpc1");
    CHECK(hit && strcmp(hit->rel, "server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2") == 0,
        "hans: %d handler rows, [opnpc1,hans] at %s:%d", n, hit ? hit->rel : "(none)", hit ? hit->line : 0);
    CHECK(effective(rows, n, "ai_queue5") != NULL, "hans's ai_queue5 is found as an npc trigger");

    /* Records outside a configs/ folder are record files too. */
    n = ToriRSMapEd_LinksConfig(g_content, &set, "npc", "thistle_elder", rows, ROWS);
    CHECK(n >= 1 && rows[0].config_rank == 1 && strcmp(rows[0].rel, "configs/torirs/thistle.npc") == 0
              && rows[0].origin == TORIRSMAPED_LINK_OWN,
        "Open config on thistle_elder: %s:%d first, torirs's own though torirs_extras's list names it (%s)",
        n ? rows[0].rel : "(none)", n ? rows[0].line : 0, n ? rows[0].note : "");
    {
        /* A cast member's name from the world's record file: its block is
         * whole there (tools/organize_worlds.py), the world's own layer. */
        FILE* f;
        char path[1200];
        char line[256];
        char name[96] = "";
        snprintf(path, sizeof(path), "%s/configs/torirs/halloween2026.npc", g_content);
        f = fopen(path, "rb");
        while( f && fgets(line, sizeof(line), f) && !name[0] )
            if( line[0] == '[' && strchr(line, ']') )
                snprintf(name, sizeof(name), "%.*s", (int)(strchr(line, ']') - line - 1), line + 1);
        if( f )
            fclose(f);
        n = name[0] ? ToriRSMapEd_LinksConfig(g_content, &set, "npc", name, rows, ROWS) : 0;
        {
            int found = 0;
            for( int i = 0; i < n; i++ )
                found |= strcmp(rows[i].rel, "configs/torirs/halloween2026.npc") == 0 && rows[i].config_rank == 1;
            CHECK(found, "configs/torirs/halloween2026.npc is the world's own record source for %s (%d rows)", name, n);
        }
    }
    n = ToriRSMapEd_LinksConfig(g_content, &set, "npc", "hans", rows, ROWS);
    {
        int cache = -1;
        int official = -1;
        for( int i = 0; i < n; i++ )
        {
            if( rows[i].config_rank == 4 && cache < 0 )
                cache = i;
            if( rows[i].config_rank == 3 && official < 0 )
                official = i;
        }
        /* Organized (docs/ORGANIZE.md): the revision's record is ONE block, in
         * its home under server/scripts/osrs243/, its rank the revision's. */
        CHECK(cache >= 0 && strncmp(rows[cache].rel, "server/scripts/osrs243/", 23) == 0 && official < 0,
            "hans: the revision's record is one block in its home %s:%d (%d rows)",
            cache >= 0 ? rows[cache].rel : "", cache >= 0 ? rows[cache].line : 0, n);
        for( int i = 1; i < n; i++ )
            CHECK(rows[i].config_rank >= rows[i - 1].config_rank, "hans's config rows are in rank order (%s %d)",
                rows[i].rel, rows[i].config_rank);
    }

    n = ToriRSMapEd_LinksSpawns(g_content, &set, "npc", "thistle_elder", -1, 0, 0, rows, ROWS);
    CHECK(n >= 1 && strcmp(rows[0].rel, "server/scripts/torirs/thistle/thistle.spawn") == 0,
        "thistle_elder's spawn row: %s:%d %s", n ? rows[0].rel : "(none)", n ? rows[0].line : 0,
        n ? rows[0].header : "");
    n = ToriRSMapEd_LinksSpawns(g_content, &set, "npc", "hans", -1, 0, 0, rows, ROWS);
    CHECK(n >= 1, "hans's spawn row: %s:%d %s", n ? rows[0].rel : "(none)", n ? rows[0].line : 0,
        n ? rows[0].header : "");

    /* What is here: a tile with a [zone] trigger (draynor manor's vines). */
    n = ToriRSMapEd_LinksTile(g_content, &set, &index, 48 * 64 + 41, 52 * 64 + 9, 0, rows, ROWS);
    {
        int zone = 0;
        for( int i = 0; i < n; i++ )
            zone |= strcmp(rows[i].header, "[zone,0_48_52_40_8]") == 0;
        CHECK(zone, "What is here at 3113,3337,0 lists [zone,0_48_52_40_8] (%d rows)", n);
    }
    n = ToriRSMapEd_LinksTile(g_content, &set, &index, 3222, 3218, 0, rows, ROWS);
    printf("     What is here at 3222,3218,0: %d rows\n", n);
    for( int i = 0; i < n && i < 8; i++ )
        printf("       %s  %s:%d\n", rows[i].header, rows[i].rel, rows[i].line);
    {
        /* The spawn rows on thistle_elder's tile. */
        int spawn = 0;
        n = ToriRSMapEd_LinksTile(g_content, &set, &index, 4686, 3659, 0, rows, ROWS);
        for( int i = 0; i < n; i++ )
            spawn |= strstr(rows[i].header, "spawn npc thistle_elder") != NULL;
        CHECK(spawn, "What is here at thistle_elder's tile lists its spawn row (%d rows)", n);
    }
    ToriRSMapEd_TriggerIndexFree(&index);
    ToriRSMapEd_CompileSetFree(&set);
}

static void
test_add_rules(void)
{
    struct ToriRSMapEdCompileSet t;
    struct ToriRSMapEdTriggerIndex it;
    struct ToriRSMapEdCompileSet a;
    struct ToriRSMapEdTriggerIndex ia;
    struct ToriRSMapEdAddPlan plan;
    int rule;

    load("torirs", &t, &it);
    load("osrs243", &a, &ia);

    /* torirs_extras's lists name torirs's thistle files too (scripts and
     * records); they are in torirs's place, so torirs writes into them. */
    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "npc", "thistle_elder", NULL, "opnpc3", NULL, NULL, &plan);
    CHECK(rule == 1 && strcmp(plan.rel, "server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2") == 0,
        "rule 1: [opnpc3,thistle_elder] goes beside its triggers: %s (%s)", plan.rel, plan.note);
    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "npc", "thistle_elder", NULL, "opnpc1", NULL, NULL, &plan);
    CHECK(rule == 0 && plan.copy_line > 0, "a second [opnpc1,thistle_elder] is refused: %s", plan.note);

    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "obj", "thistle_pelt", NULL, "opheld1", NULL, NULL, &plan);
    CHECK(rule == 2 && strcmp(plan.rel, "server/scripts/torirs/thistle/scripts/thistle.rs2") == 0,
        "rule 2: torirs's own record thistle_pelt -> %s (%s)", plan.rel, plan.note);

    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "npc", "tanner", NULL, "ai_queue20", "alkharid", NULL, &plan);
    CHECK(rule == 3 && strcmp(plan.rel, "server/scripts/torirs/alkharid/scripts/alkharid.rs2") == 0,
        "rule 3: an official npc with no [ai_queue20,tanner] -> %s", plan.rel);
    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "loc", "poordoor", "door_closed", "oploc1", NULL, NULL, &plan);
    CHECK(rule == 3 && strstr(plan.note, "overrides [oploc1,_door_closed]") != NULL,
        "rule 3, this one only: %s (%s)", plan.rel, plan.note);

    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "npc", "tanner", NULL, "opnpc1", NULL, NULL, &plan);
    CHECK(rule == 4 && strcmp(plan.copy_of, "server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2") == 0,
        "rule 4: [opnpc1,tanner] is official: make torirs's own file of %s:%d", plan.copy_of, plan.copy_line);

    rule = ToriRSMapEd_LinksPlanAdd(g_content, &t, &it, "npc", "", NULL, "opnpc1", NULL, "fishfolk", &plan);
    CHECK(rule == 5 && strcmp(plan.rel, "server/scripts/torirs/quests/quest_fishfolk/scripts/quest_fishfolk.rs2") == 0,
        "rule 5: a quest context -> %s", plan.rel);

    rule = ToriRSMapEd_LinksPlanAdd(g_content, &a, &ia, "npc", "tanner", NULL, "ai_queue20", NULL, NULL, &plan);
    CHECK(rule == 1 && strcmp(plan.rel, "server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2") == 0
              && strstr(plan.note, "every world built on it") != NULL,
        "on a labelled revision the revision's own file: %s (%s)", plan.rel, plan.note);

    ToriRSMapEd_TriggerIndexFree(&it);
    ToriRSMapEd_TriggerIndexFree(&ia);
    ToriRSMapEd_CompileSetFree(&t);
    ToriRSMapEd_CompileSetFree(&a);
}

/* ---- trees written here --------------------------------------------------------- */

static void
write_file(
    const char* root,
    const char* rel,
    const char* text)
{
    char path[1400];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    for( char* p = path + strlen(root) + 1; *p; p++ )
        if( *p == '/' )
        {
            *p = '\0';
            mkdir(path, 0755);
            *p = '/';
        }
    f = fopen(path, "wb");
    assert(f);
    fputs(text, f);
    fclose(f);
}

static void
test_ranking(const char* scratch)
{
    char root[1200];
    struct ToriRSMapEdCompileSet set;
    struct ToriRSMapEdTriggerIndex index;
    struct ToriRSMapEdLink rows[ROWS];
    char why[200];
    int n;
    const struct ToriRSMapEdLink* hit;

    snprintf(root, sizeof(root), "%s/rank", scratch);
    mkdir(root, 0755);
    /* The old form (a folder line) is refused, naming its line. */
    write_file(root, "pack/w/script.packsources", "// test\nserver/scripts/r/\nserver/scripts/w/\n");
    write_file(root, "pack/w/spawn.packsources", "// test\n");
    write_file(root, "pack/w/pack_revconfig_w.ini", "[sources]\nrev = r\nconfigs = configs/r server/scripts/r\n");
    CHECK(!ToriRSMapEd_CompileSetLoad(root, "w", &set, why, sizeof(why))
              && strstr(why, "pack/w/script.packsources:2: \"server/scripts/r/\" names a folder") != NULL,
        "a folder line is refused: %s", why);
    ToriRSMapEd_CompileSetFree(&set);
    write_file(root, "pack/w/script.packsources", "// test\nserver/scripts/r/a.rs2 -> server/scripts/w/a.rs2\n");
    CHECK(!ToriRSMapEd_CompileSetLoad(root, "w", &set, why, sizeof(why)) && strstr(why, "swaps one file") != NULL,
        "an arrow line is refused: %s", why);
    ToriRSMapEd_CompileSetFree(&set);
    write_file(root, "pack/w/script.packsources",
        "// test\nserver/scripts/r/a.rs2\nserver/scripts/r/b.rs2\nserver/scripts/w/d.rs2\n");
    write_file(root, "server/scripts/r/a.rs2",
        "[opnpc1,_]\n[opnpc1,_guard]\n[opnpc2,_guard]\n[opnpc1,bob]\n[opheldu,_]\n[opheldu,_tool]\n[ai_timer,_]\n");
    write_file(root, "server/scripts/r/b.rs2", "[opnpc1,bob]\n");
    write_file(root, "server/scripts/r/other/.revision", "");
    write_file(root, "server/scripts/r/other/c.rs2", "[opnpc3,bob]\n");
    write_file(root, "server/scripts/w/d.rs2", "[opnpc4,bob]\n");
    CHECK(ToriRSMapEd_CompileSetLoad(root, "w", &set, why, sizeof(why)) && set.file_count == 3,
        "the set is the files the list names, and only those (%d files)", set.file_count);
    ToriRSMapEd_TriggerIndexBuild(root, &set, &index);
    n = ToriRSMapEd_LinksForEntity(&set, &index, "npc", "bob", "guard", rows, ROWS);
    hit = effective(rows, n, "opnpc1");
    CHECK(hit && hit->tier == TORIRSMAPED_LINK_SPECIFIC && strcmp(hit->rel, "server/scripts/r/a.rs2") == 0,
        "specific beats category and global; of two declarations the first file's is effective");
    {
        int shadow_specific = 0;
        int shadow_category = 0;
        int shadow_global = 0;
        for( int i = 0; i < n; i++ )
            if( !rows[i].effective && strcmp(rows[i].trigger, "opnpc1") == 0 )
            {
                shadow_specific += rows[i].tier == TORIRSMAPED_LINK_SPECIFIC;
                shadow_category += rows[i].tier == TORIRSMAPED_LINK_CATEGORY;
                shadow_global += rows[i].tier == TORIRSMAPED_LINK_GLOBAL;
            }
        CHECK(shadow_specific == 1 && shadow_category == 1 && shadow_global == 0,
            "shadowed: the second [opnpc1,bob] and [opnpc1,_guard]; the global is left out");
    }
    hit = effective(rows, n, "opnpc2");
    CHECK(hit && hit->tier == TORIRSMAPED_LINK_CATEGORY, "opnpc2 falls to the category");
    hit = effective(rows, n, "ai_timer");
    CHECK(hit && hit->tier == TORIRSMAPED_LINK_GLOBAL, "ai_timer falls to the global handler");
    hit = effective(rows, n, "opnpc4");
    CHECK(hit && hit->origin == TORIRSMAPED_LINK_OWN, "the world's own file is labelled own");
    for( int i = 1; i < n; i++ )
        CHECK(!(rows[i].effective && !rows[i - 1].effective), "effective rows come before shadowed ones (row %d)", i);
    n = ToriRSMapEd_LinksForEntity(&set, &index, "obj", "saw", "tool", rows, ROWS);
    hit = effective(rows, n, "opheldu");
    CHECK(hit && hit->tier == TORIRSMAPED_LINK_CATEGORY, "opheldu: the category rung");
    n = ToriRSMapEd_LinksForEntity(&set, &index, "obj", "saw", NULL, rows, ROWS);
    CHECK(effective(rows, n, "opheldu") == NULL, "opheldu never asks [opheldu,_]");
    ToriRSMapEd_TriggerIndexFree(&index);
    ToriRSMapEd_CompileSetFree(&set);
}

/* The fixture copies are made in C, not through `mkdir -p` / `cp -r` in
 * system(): on Windows system() is cmd.exe, which has neither. */

/** mkdir -p `path`. 1 when it is a directory after. */
static int
make_dirs(const char* path)
{
    char buf[1400];
    struct stat st;

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* at = buf + 1; *at; at++ )
    {
        if( *at != '/' )
            continue;
        *at = '\0';
        if( mkdir(buf, 0755) != 0 && errno != EEXIST )
            return 0;
        *at = '/';
    }
    if( mkdir(buf, 0755) != 0 && errno != EEXIST )
        return 0;
    return stat(buf, &st) == 0 && S_ISDIR(st.st_mode);
}

/** `from` to `to`, byte for byte. */
static int
copy_file(
    const char* from,
    const char* to)
{
    char chunk[16384];
    size_t got;
    int ok = 1;
    FILE* in = fopen(from, "rb");
    FILE* out;

    if( !in )
        return 0;
    out = fopen(to, "wb");
    if( !out )
    {
        fclose(in);
        return 0;
    }
    while( (got = fread(chunk, 1, sizeof(chunk), in)) > 0 )
        ok &= fwrite(chunk, 1, got, out) == got;
    fclose(in);
    ok &= fclose(out) == 0;
    return ok;
}

/** cp -r `from`/. `to`/ */
static int
copy_dir(
    const char* from,
    const char* to)
{
    DIR* dir;
    struct dirent* entry;
    int ok;

    if( !make_dirs(to) || (dir = opendir(from)) == NULL )
        return 0;
    ok = 1;
    while( ok && (entry = readdir(dir)) != NULL )
    {
        char src[1400];
        char dst[1400];
        struct stat st;

        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        snprintf(src, sizeof(src), "%s/%s", from, entry->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", to, entry->d_name);
        if( stat(src, &st) != 0 )
            ok = 0;
        else if( S_ISDIR(st.st_mode) )
            ok = copy_dir(src, dst);
        else
            ok = copy_file(src, dst);
    }
    closedir(dir);
    return ok;
}

/** cp -r of the parts of the real tree Make this world's copy reads. */
static int
copy_tree_part(
    const char* scratch,
    const char* rel)
{
    char from[1400];
    char to[1400];

    snprintf(from, sizeof(from), "%s/%s", g_content, rel);
    snprintf(to, sizeof(to), "%s/%s", scratch, rel);
    return copy_dir(from, to);
}

static void
test_make_copy(const char* scratch)
{
    char root[1200];
    struct ToriRSMapEdCompileSet set;
    struct ToriRSMapEdTriggerIndex index;
    struct ToriRSMapEdCopyPlan plan;
    struct ToriRSMapEdLink rows[ROWS];
    char why[200];
    const struct ToriRSMapEdLink* hit;
    int n;
    const char* official = "server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2";
    char* sources_before = NULL;
    long sources_size = 0;

    snprintf(root, sizeof(root), "%s/copy", scratch);
    mkdir(root, 0755);
    CHECK(copy_tree_part(root, "pack/osrs243") && copy_tree_part(root, "pack/torirs")
              && copy_tree_part(root, "pack/torirs_extras")
              && copy_tree_part(root, "server/scripts/torirs")
              && copy_tree_part(root, "server/scripts/osrs243/areas/area_alkharid")
              && copy_tree_part(root, "server/scripts/osrs243/skill_cooking"),
        "a scratch copy of part of the tree");
    CHECK(ToriRSMapEd_CompileSetLoad(root, "torirs", &set, why, sizeof(why)), "torirs's set over the copy");
    CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, official, &plan) == TORIRSMAPED_COPY_OK
              && strcmp(plan.copy, "server/scripts/torirs/areas/area_alkharid/scripts/tanner.rs2") == 0
              && strlen(plan.hash) == 16,
        "Make torirs's own file of tanner.rs2 -> %s (official hash %s)", plan.copy, plan.hash);
    {
        /* Do what the editor does: the bytes, then the save's list edit
         * (editor_host_local.c): the new file's line, under the note naming
         * the official file, in place of the official file's line. */
        char from[1400];
        char path[1400];
        FILE* f;
        snprintf(path, sizeof(path), "%s/server/scripts/torirs/areas/area_alkharid/scripts", root);
        snprintf(from, sizeof(from), "%s/%s", root, official);
        CHECK(make_dirs(path), "the copy's folder is made");
        snprintf(path, sizeof(path), "%s/%s", root, plan.copy);
        CHECK(copy_file(from, path), "copied byte for byte");
        snprintf(path, sizeof(path), "%s/pack/torirs/script.packsources", root);
        f = fopen(path, "rb");
        assert(f);
        fseek(f, 0, SEEK_END);
        sources_size = ftell(f);
        sources_before = calloc(1, (size_t)sources_size + 1);
        assert(sources_before);
        fseek(f, 0, SEEK_SET);
        CHECK(fread(sources_before, 1, (size_t)sources_size, f) == (size_t)sources_size, "script.packsources read");
        fclose(f);
        {
            char line[600];
            char* at;
            char* edited;
            snprintf(line, sizeof(line), "%s\n", official);
            at = strstr(sources_before, line);
            CHECK(at != NULL, "torirs's list names the official file before the copy");
            edited = calloc(1, (size_t)sources_size + 1400);
            assert(edited);
            if( at )
            {
                memcpy(edited, sources_before, (size_t)(at - sources_before));
                sprintf(edited + (at - sources_before), "// version of %s hash %s\n%s\n%s", official, plan.hash,
                    plan.copy, at + strlen(line));
            }
            f = fopen(path, "wb");
            assert(f);
            fputs(edited, f);
            fclose(f);
            free(edited);
        }
    }
    ToriRSMapEd_CompileSetFree(&set);
    {
        /* Make this world's own file, then Undo, not saved: the session's
         * script.packsources is the one from before (the tree names the new
         * file until a save), and it is planned again, not "already". */
        struct ToriRSMapEdCompileSet undone;
        struct ToriRSMapEdCopyPlan again;
        CHECK(ToriRSMapEd_CompileSetLoadText(root, "torirs", sources_before, &undone, why, sizeof(why)),
            "torirs's set over the session's script.packsources");
        CHECK(ToriRSMapEd_LinksPlanCopy(root, &undone, official, &again) == TORIRSMAPED_COPY_OK
                  && strcmp(again.copy, plan.copy) == 0,
            "after an unsaved Undo, Make this world's own file plans %s again (status %d)", again.copy,
            (int)again.status);
        ToriRSMapEd_CompileSetFree(&undone);
        free(sources_before);
    }
    CHECK(ToriRSMapEd_CompileSetLoad(root, "torirs", &set, why, sizeof(why)), "torirs's set again");
    ToriRSMapEd_TriggerIndexBuild(root, &set, &index);
    n = ToriRSMapEd_LinksForEntity(&set, &index, "npc", "tanner", NULL, rows, ROWS);
    hit = effective(rows, n, "opnpc1");
    CHECK(hit && strcmp(hit->rel, plan.copy) == 0 && hit->origin == TORIRSMAPED_LINK_OWN,
        "[opnpc1,tanner] now runs torirs's own file (%s)", hit ? hit->rel : "(none)");
    {
        const struct ToriRSMapEdArrow* arrow = ToriRSMapEd_CompileSetArrowFor(&set, official);
        CHECK(arrow && strlen(arrow->hash) == 16 && !ToriRSMapEd_LinksOfficialChanged(root, arrow),
            "the arrow keeps its hash and the official file is unchanged");
        write_file(root, official, "// changed upstream\n[opnpc1,tanner]\n");
        CHECK(arrow && ToriRSMapEd_LinksOfficialChanged(root, arrow), "an upstream change to the official file is flagged");
    }
    CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, official, &plan) == TORIRSMAPED_COPY_ALREADY,
        "a second Make this world's own file opens it: %s", plan.why);
    write_file(root, "server/scripts/torirs/areas/area_alkharid/scripts/silk_trader.rs2", "// not in any list\n");
    CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, "server/scripts/osrs243/areas/area_alkharid/scripts/silk_trader.rs2",
              &plan)
                  == TORIRSMAPED_COPY_OK
              && strcmp(plan.copy, "server/scripts/torirs/areas/area_alkharid/scripts/silk_trader_torirs.rs2") == 0,
        "a file already at the new file's first path that the list does not name is passed over: %s", plan.copy);
    {
        /* A file in the world's place is the world's own: edited, never
         * made again -- whoever else's lists name it. */
        CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, "server/scripts/torirs/areas/area_alkharid/scripts/tanner.rs2", &plan)
                  == TORIRSMAPED_COPY_REFUSED,
            "torirs's own tanner.rs2 is edited, not made again: %s", plan.why);
        {
            struct ToriRSMapEdAddPlan add;
            int const rule = ToriRSMapEd_LinksPlanAdd(root, &set, &index, "npc", "tanner", NULL, "opnpc5", NULL, NULL,
                &add);
            CHECK(rule == 1 && strcmp(add.rel, "server/scripts/torirs/areas/area_alkharid/scripts/tanner.rs2") == 0,
                "Add trigger on tanner goes beside its triggers in torirs's own file (rule %d): %s (%s)", rule, add.rel,
                add.note);
        }
        CHECK(ToriRSMapEd_LinksPlanCopy(root, &set,
                  "server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2", &plan)
                      == TORIRSMAPED_COPY_REFUSED
                  && strstr(plan.why, "in torirs's place") != NULL,
            "torirs's quest file that torirs_extras's list names too is edited in place: %s", plan.why);
    }
    CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, "server/scripts/torirs/thistle/thistle.spawn", &plan)
              == TORIRSMAPED_COPY_REFUSED,
        "a .spawn is refused: %s", plan.why);
    CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, "server/scripts/osrs243/areas/area_alkharid/configs/x.npc", &plan)
              == TORIRSMAPED_COPY_REFUSED,
        "a record file is refused: %s", plan.why);
    CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, "server/scripts/osrs243/nowhere/scripts/none.rs2", &plan)
              == TORIRSMAPED_COPY_REFUSED,
        "a file the world does not compile is refused: %s", plan.why);
    ToriRSMapEd_TriggerIndexFree(&index);
    ToriRSMapEd_CompileSetFree(&set);
    {
        /* Add trigger's target named by both worlds' lists: in torirs's place,
         * so torirs writes into it; torirs_extras gets a file of its own in
         * its place (the path decides, never who else lists it). */
        static const char* const lists[2] = { "pack/torirs/script.packsources", "pack/torirs_extras/script.packsources" };
        struct ToriRSMapEdAddPlan add;
        int rule;

        for( int l = 0; l < 2; l++ )
        {
            char path[1400];
            FILE* f;

            snprintf(path, sizeof(path), "%s/%s", root, lists[l]);
            f = fopen(path, "ab");
            assert(f);
            fputs("server/scripts/torirs/sharedfeat/scripts/sharedfeat.rs2\n", f);
            fclose(f);
        }
        write_file(root, "server/scripts/torirs/sharedfeat/scripts/sharedfeat.rs2", "[opnpc1,nobody]\n");
        CHECK(ToriRSMapEd_CompileSetLoad(root, "torirs", &set, why, sizeof(why)), "torirs's set with a shared feature");
        ToriRSMapEd_TriggerIndexBuild(root, &set, &index);
        CHECK(ToriRSMapEd_CompileSetShared(&set, "server/scripts/torirs/sharedfeat/scripts/sharedfeat.rs2") == 2
                  && ToriRSMapEd_CompileSetShared(&set, "server/scripts/torirs/areas/area_alkharid/scripts/tanner.rs2") == 0
                  && ToriRSMapEd_CompileSetShared(&set, official) == 1,
            "shared: from the lists alone (another world's 2, the world's alone 0, the revision's 1)");
        rule = ToriRSMapEd_LinksPlanAdd(root, &set, &index, "npc", "hans", NULL, "ai_queue21", "sharedfeat", NULL, &add);
        CHECK(rule == 3 && strcmp(add.rel, "server/scripts/torirs/sharedfeat/scripts/sharedfeat.rs2") == 0,
            "Add trigger into torirs's feature script that torirs_extras's list names too: in place: %s (%s)", add.rel,
            add.note);
        ToriRSMapEd_TriggerIndexFree(&index);
        ToriRSMapEd_CompileSetFree(&set);
        CHECK(ToriRSMapEd_CompileSetLoad(root, "torirs_extras", &set, why, sizeof(why)), "torirs_extras's set");
        ToriRSMapEd_TriggerIndexBuild(root, &set, &index);
        CHECK(ToriRSMapEd_LinkOrigin(&set, "server/scripts/torirs/sharedfeat/scripts/sharedfeat.rs2")
                  == TORIRSMAPED_LINK_INHERITED,
            "from torirs_extras the shared feature script is another world's");
        CHECK(ToriRSMapEd_LinksPlanCopy(root, &set, "server/scripts/torirs/sharedfeat/scripts/sharedfeat.rs2", &plan)
                      == TORIRSMAPED_COPY_OK
                  && strcmp(plan.copy, "server/scripts/torirs_extras/sharedfeat/scripts/sharedfeat.rs2") == 0,
            "torirs_extras's own file of it goes in its place, same name: %s (%s)", plan.copy, plan.why);
        ToriRSMapEd_TriggerIndexFree(&index);
        ToriRSMapEd_CompileSetFree(&set);
    }
}

/* ---- the external editor's command line ---------------------------------------- */

static void
test_open_command(void)
{
    char out[512];
    const struct Editor_OpenPreset* presets = Editor_OpenPresets();
    static const char* const want[EDITOR_OPEN_PRESET_COUNT] = {
#ifdef _WIN32
        "code --goto \"C:\\a b\\x.rs2\":12:5",
        "zed \"C:\\a b\\x.rs2\":12:5",
        "idea --line 12 --column 5 \"C:\\a b\\x.rs2\"",
        "subl \"C:\\a b\\x.rs2\":12:5",
        "nvim +12 \"C:\\a b\\x.rs2\"",
        "notepad++ -n12 -c5 \"C:\\a b\\x.rs2\"",
#else
        "code --goto '/a b/x'\\''s.rs2':12:5",
        "zed '/a b/x'\\''s.rs2':12:5",
        "idea --line 12 --column 5 '/a b/x'\\''s.rs2'",
        "subl '/a b/x'\\''s.rs2':12:5",
        "nvim +12 '/a b/x'\\''s.rs2'",
        "notepad++ -n12 -c5 '/a b/x'\\''s.rs2'",
#endif
        NULL,
    };
#ifdef _WIN32
    const char* path = "C:\\a b\\x.rs2";
#else
    const char* path = "/a b/x's.rs2";
#endif
    for( int i = 0; i < EDITOR_OPEN_PRESET_COUNT; i++ )
    {
        if( !presets[i].tmpl )
        {
            CHECK(strcmp(presets[i].id, "custom") == 0, "the last preset is Custom, with no template");
            continue;
        }
        Editor_OpenCommandLineAt(presets[i].tmpl, NULL, path, 12, 5, out, sizeof(out));
        CHECK(strcmp(out, want[i]) == 0, "%s: %s", presets[i].label, out);
    }
    Editor_OpenCommandLineAt("x {path}:{line}:{col}", NULL, "p", 0, 0, out, sizeof(out));
#ifdef _WIN32
    CHECK(strcmp(out, "x \"p\":1:1") == 0, "line and column below 1 are 1: %s", out);
    Editor_OpenCommandLineAt("x {folder}", "C:\\dir\\", "p", 1, 1, out, sizeof(out));
    CHECK(strcmp(out, "x \"C:\\dir\\\\\"") == 0, "a trailing backslash is doubled before the closing quote: %s", out);
#else
    CHECK(strcmp(out, "x 'p':1:1") == 0, "line and column below 1 are 1: %s", out);
#endif
    Editor_OpenCommandLineIn("x {line} {col}", NULL, "p", 7, out, sizeof(out));
    CHECK(strcmp(out, "x 7 1") == 0, "the old entry point gives column 1: %s", out);
    CHECK(Editor_OpenPresetIndex("neovim") == 4 && Editor_OpenPresetIndex("emacs") == -1, "presets by id");

    CHECK(Editor_OpenCommandIsWsl("Ubuntu", NULL, NULL), "WSL_DISTRO_NAME says WSL");
    CHECK(Editor_OpenCommandIsWsl(NULL, "/run/WSL/1_interop", NULL), "WSL_INTEROP says WSL");
    CHECK(Editor_OpenCommandIsWsl(NULL, NULL, "5.15.167.4-microsoft-standard-WSL2\n"), "osrelease says WSL");
    CHECK(!Editor_OpenCommandIsWsl("", NULL, "6.8.0-45-generic\n"), "a plain Linux kernel is not WSL");
    CHECK(Editor_OpenCommandIsWindowsProgram("notepad++.exe -n{line} {path}")
              && Editor_OpenCommandIsWindowsProgram("'/mnt/c/Program Files/Notepad++/notepad++.EXE' {path}")
              && Editor_OpenCommandIsWindowsProgram("\"/mnt/c/x y/Code.exe\" --goto {path}"),
        "a .exe is a Windows program (quoted with spaces too)");
    CHECK(!Editor_OpenCommandIsWindowsProgram("code --goto {path}:{line}:{col}")
              && !Editor_OpenCommandIsWindowsProgram("nvim +{line} {path}"),
        "code (the WSL-aware launcher) and nvim take Linux paths");
}

/**
 * The worlds spell out every file they need: no list names a file under a
 * replaces/ folder and no world's tree has one. A world's own file made from
 * another world's is a plain line under a note naming that file.
 */
static void
test_no_replaces(void)
{
    static const char* const roots[] = { "server/scripts", "configs" };
    char path[1200];
    DIR* pack;
    struct dirent* world;
    int lists = 0;
    int named = 0;
    int folders = 0;

    snprintf(path, sizeof(path), "%s/pack", g_content);
    pack = opendir(path);
    CHECK(pack != NULL, "the content tree has pack/");
    while( pack && (world = readdir(pack)) != NULL )
    {
        DIR* sources;
        struct dirent* list;
        if( world->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/pack/%s", g_content, world->d_name);
        sources = opendir(path);
        while( sources && (list = readdir(sources)) != NULL )
        {
            char line[1200];
            FILE* f;
            size_t len = strlen(list->d_name);
            if( len < 12 || strcmp(list->d_name + len - 12, ".packsources") != 0 )
                continue;
            snprintf(path, sizeof(path), "%s/pack/%s/%s", g_content, world->d_name, list->d_name);
            f = fopen(path, "rb");
            assert(f);
            lists++;
            while( fgets(line, sizeof(line), f) )
            {
                /* Comments too: a version note must name the file's path. */
                if( strstr(line, "/replaces/") != NULL || strncmp(line, "replaces/", 9) == 0 )
                {
                    named++;
                    printf("     pack/%s/%s names %s", world->d_name, list->d_name, line);
                }
            }
            fclose(f);
        }
        if( sources )
            closedir(sources);
        for( size_t r = 0; r < sizeof(roots) / sizeof(roots[0]); r++ )
        {
            struct stat st;
            snprintf(path, sizeof(path), "%s/%s/%s/replaces", g_content, roots[r], world->d_name);
            if( stat(path, &st) == 0 )
            {
                folders++;
                printf("     %s/%s/replaces exists\n", roots[r], world->d_name);
            }
        }
    }
    if( pack )
        closedir(pack);
    CHECK(lists > 0 && named == 0, "no list names a replaces/ path (%d lists, %d lines)", lists, named);
    CHECK(folders == 0, "no world has a replaces/ folder (%d)", folders);
}

int
main(
    int argc,
    char** argv)
{
    if( argc < 3 )
    {
        fprintf(stderr, "usage: %s <content dir> <scratch dir>\n", argv[0]);
        return 2;
    }
    g_content = argv[1];
    test_open_command();
    test_ranking(argv[2]);
    test_no_replaces();
    test_compile_sets();
    test_tanner();
    test_torirs_lookups();
    test_add_rules();
    test_make_copy(argv[2]);
    printf("editor_links_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
