/*
 * Where a world's new file goes (editor/editor_worldfile.h): the editor's one
 * place that knows the tree's layout (rscache_treehome.h's). Every kind of new
 * file, the owner of a path, a world's new file for another world's, the
 * document key, the dump recognizer, and the version note a list carries above
 * a world's version of a file.
 */
#include "editor/editor_worldfile.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failed;

#define CHECK(cond, ...)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        g_checks++;                                                                                                    \
        if( !(cond) )                                                                                                  \
        {                                                                                                              \
            g_failed++;                                                                                                \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                               \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while( 0 )

static void
check_path(
    const char* world,
    enum Editor_WorldFileKind kind,
    const char* of,
    const char* ext,
    const char* want)
{
    char out[300];
    int const done = Editor_WorldFile(world, kind, of, ext, out, sizeof(out));

    if( want )
        CHECK(done && strcmp(out, want) == 0, "%s kind %d of %s: \"%s\", want \"%s\"", world, (int)kind, of, out, want);
    else
        CHECK(!done && !out[0], "%s kind %d of %s: \"%s\", want no place", world, (int)kind, of, out);
}

int
main(void)
{
    static const char* const k_names[] = { "osrs1", "osrs243", "torirs", "torirs_extras", "w1" };
    struct Editor_WorldFileWorlds worlds;
    char out[300];
    char hash[40];

    Editor_WorldFileWorldsSet(&worlds, k_names, 5);
    CHECK(worlds.count == 5 && strcmp(worlds.names[3], "torirs_extras") == 0, "the world list");
    /* The list holds no pointer into itself: a copy (a struct that holds it,
     * moved or saved and loaded) answers alone once the original is gone.
     * Until 2026-12-16 it held one, and Make this world's own file in a
     * running editor found no path at all. */
    {
        struct Editor_WorldFileWorlds* original = malloc(sizeof(*original));
        struct Editor_WorldFileWorlds copy;

        assert(original);
        Editor_WorldFileWorldsSet(original, k_names, 5);
        memcpy(&copy, original, sizeof(copy));
        memset(original, 0, sizeof(*original));
        free(original);
        CHECK(Editor_WorldFileNew("torirs", "scripts/areas/area_lumbridge/osrs243/hans.rs2", &copy, 0, out, sizeof(out))
                  && strcmp(out, "scripts/areas/area_lumbridge/torirs/hans.rs2") == 0,
            "a copied world list still places the world's new file (%s)", out);
    }

    /* Whose place a file is in: the save's one path rule (the owner's
     * 2026-12-15 ruling), never who else's lists name it. Under scripts/ the
     * first folder below the feature's first named for a world. */
    CHECK(Editor_WorldFileInPlace("scripts/quests/quest_thistlewick/torirs/quest_thistlewick.rs2", "torirs", &worlds),
        "torirs's quest script is in torirs's place");
    CHECK(!Editor_WorldFileInPlace("scripts/quests/quest_thistlewick/torirs/quest_thistlewick.rs2", "torirs_extras",
              &worlds),
        "and not in torirs_extras's (a prefix of a name is not the name)");
    CHECK(Editor_WorldFileInPlace("scripts/areas/area_alkharid/osrs243/tanner.rs2", "osrs243", &worlds),
        "osrs243's file is in osrs243's place");
    CHECK(!Editor_WorldFileInPlace("scripts/areas/area_alkharid/osrs243/tanner.rs2", "torirs", &worlds),
        "osrs243's file is not in torirs's place");
    CHECK(Editor_WorldFileInPlace("scripts/skill_prayer/torirs_extras/curses/curses.varp", "torirs_extras", &worlds),
        "a subfolder below the world's folder is the world's");
    CHECK(Editor_WorldFileInPlace("scripts/a/osrs243/torirs/x.rs2", "osrs243", &worlds),
        "the FIRST world folder is the owner");
    CHECK(!Editor_WorldFileInPlace("scripts/a/osrs243/torirs/x.rs2", "torirs", &worlds),
        "a folder named for a world below the owner's is a subfolder");
    CHECK(!Editor_WorldFileInPlace("scripts/torirs/x.rs2", "torirs", &worlds),
        "a feature has at least one folder: scripts/<world>/ is no world's place");
    CHECK(Editor_WorldFileInPlace("clientscripts/torirs/x.cs2", "torirs", &worlds),
        "an asset's first folder named for a world is that world's place (clientscripts/<world>/)");
    CHECK(!Editor_WorldFileInPlace("scripts/_unpack/torirs/all.npc", "torirs", &worlds),
        "a revision's raw dump is no world's place");
    CHECK(!Editor_WorldFileInPlace("scripts/areas/torirs", "torirs", &worlds), "a folder is not a file");
    CHECK(!Editor_WorldFileInPlace("scripts/areas/area_x/nobody/x.rs2", "nobody", &worlds),
        "a folder the tree's worlds do not name is no world's");
    CHECK(Editor_WorldFileInPlace("maps/torirs/m50_50.jm2", "torirs", &worlds), "<asset>/<world>/ is the world's place");
    CHECK(Editor_WorldFileInPlace("models/area_lumbridge/torirs/x.ob2", "torirs", &worlds),
        "<asset>/<feature>/<world>/ is the world's place");
    CHECK(Editor_WorldFileInPlace("clientscripts/torirs/x.cs2", "torirs", &worlds), "clientscripts/<world>/");
    CHECK(!Editor_WorldFileInPlace("maps/osrs243/m50_50.jm2", "torirs", &worlds), "another world's asset");
    CHECK(!Editor_WorldFileInPlace("maps/torirs", "torirs", &worlds), "an asset folder is not a file");
    CHECK(!Editor_WorldFileInPlace("torirs/x.npc", "torirs", &worlds), "a top folder is an asset's, never a world's");
    CHECK(Editor_WorldFileOwner("scripts/bosses/boss_tormented_demons/torirs_extras/rs2012_tormented_demons.npc",
              &worlds, out, sizeof(out))
              && strcmp(out, "torirs_extras") == 0,
        "owner %s", out);
    CHECK(!Editor_WorldFileOwner("x.npc", &worlds, out, sizeof(out)) && !out[0], "a file at the root has no owner");

    /* The world's new file for a file in another world's place: the same
     * feature, this world, the same name; then "_<world>[n]" before the
     * extension. Which attempt is free is the caller's (the lists'). */
    CHECK(Editor_WorldFileNew("torirs", "scripts/areas/area_lumbridge/osrs243/lumbridge.npc", &worlds, 0, out,
              sizeof(out))
              && strcmp(out, "scripts/areas/area_lumbridge/torirs/lumbridge.npc") == 0,
        "new 0: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "scripts/skill_prayer/torirs_extras/curses/curses.varp", &worlds, 0, out,
              sizeof(out))
              && strcmp(out, "scripts/skill_prayer/torirs/curses/curses.varp") == 0,
        "new 0 keeps the subfolder: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "scripts/areas/area_thistlewick/torirs/thistle.rs2", &worlds, 0, out,
              sizeof(out))
              && strcmp(out, "scripts/areas/area_thistlewick/torirs/thistle.rs2") == 0,
        "new 0 of a file already in the world's place is the file itself (the caller passes it over): %s", out);
    CHECK(Editor_WorldFileNew("torirs", "scripts/areas/area_thistlewick/torirs/thistle.rs2", &worlds, 1, out,
              sizeof(out))
              && strcmp(out, "scripts/areas/area_thistlewick/torirs/thistle_torirs.rs2") == 0,
        "new 1: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "scripts/areas/area_thistlewick/torirs/thistle.rs2", &worlds, 2, out,
              sizeof(out))
              && strcmp(out, "scripts/areas/area_thistlewick/torirs/thistle_torirs2.rs2") == 0,
        "new 2: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "interfaces/osrs243/123.if", &worlds, 0, out, sizeof(out))
              && strcmp(out, "interfaces/torirs/123.if") == 0,
        "new of an asset's file: this world's folder for the owner's: %s", out);
    CHECK(Editor_WorldFileNew("w1", "weird/place/x.npc", &worlds, 0, out, sizeof(out))
              && strcmp(out, "weird/place/w1/x.npc") == 0,
        "new of a file in no world's place: the world's folder beside it: %s", out);
    CHECK(Editor_WorldFileNew("w1", "weird/place/x.npc", &worlds, 1, out, sizeof(out))
              && strcmp(out, "weird/place/w1/x_w1.npc") == 0,
        "new 1 of a file in no world's place: %s", out);
    CHECK(!Editor_WorldFileNew("torirs", "x.npc", &worlds, 0, out, sizeof(out)) && !out[0],
        "a file at the content root has no place for a new file");
    CHECK(!Editor_WorldFileNew("torirs", "scripts/a/b.rs2", &worlds, 0, out, sizeof(out)) && !out[0],
        "a script with no world folder has no place for a new file");
    CHECK(!Editor_WorldFileNew("torirs", "scripts/areas/area_x/osrs243/a.rs2", &worlds, 0, out, 8) && !out[0],
        "new: does not fit");
    {
        /* A new file is always in the world's place. */
        static const char* const of[] = { "scripts/areas/area_x/osrs243/b.rs2", "scripts/general/osrs243/thing.loc",
            "weird/place/x.npc", "scripts/areas/area_thistlewick/torirs/thistle.rs2", "maps/osrs243/m50_50.jm2" };
        for( int i = 0; i < 5; i++ )
            for( int attempt = 0; attempt < 3; attempt++ )
                if( Editor_WorldFileNew("torirs_extras", of[i], &worlds, attempt, out, sizeof(out)) )
                    CHECK(Editor_WorldFileInPlace(out, "torirs_extras", &worlds),
                        "%s (attempt %d) is in torirs_extras's place", out, attempt);
    }

    /* Every kind of new file: rscache_treehome.h's home(feature, world, name). */
    check_path("torirs", EDITOR_WORLDFILE_RECORD, "thistle_elder_e2e", "npc",
        "scripts/npc/torirs/thistle_elder_e2e.npc");
    check_path("torirs", EDITOR_WORLDFILE_RECORD, "thistle_gate", "loc", "scripts/general/torirs/thistle_gate.loc");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", "scripts/edited/fenwick/torirs/fenwick.rs2");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "npc", "scripts/edited/fenwick/torirs/fenwick.npc");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "interaction",
        "scripts/edited/fenwick/torirs/fenwick.interaction");
    check_path("torirs", EDITOR_WORLDFILE_QUEST, "thistlewick", "rs2",
        "scripts/quests/quest_thistlewick/torirs/quest_thistlewick.rs2");
    check_path("torirs", EDITOR_WORLDFILE_QUEST, "thistlewick", "varp",
        "scripts/quests/quest_thistlewick/torirs/quest_thistlewick.varp");
    check_path("torirs", EDITOR_WORLDFILE_QUEST, "thistlewick", NULL, "scripts/quests/quest_thistlewick/torirs");
    check_path("torirs", EDITOR_WORLDFILE_SHOP, "bob", "inv", "scripts/shop/edited/bob/torirs/bob.inv");
    check_path("torirs", EDITOR_WORLDFILE_SPAWN, "m50_50", NULL, "scripts/areas/edited/torirs/m50_50.spawn");
    check_path("osrs243", EDITOR_WORLDFILE_GENERATED, "m50_50", NULL, "scripts/areas/world/osrs243/m50_50.spawn");
    check_path("torirs", EDITOR_WORLDFILE_FEATURE, "areas/area_thistlewick", NULL,
        "scripts/areas/area_thistlewick/torirs/area_thistlewick.rs2");
    /* A new record on the revision itself: the same rule, the revision's place. */
    check_path("osrs243", EDITOR_WORLDFILE_RECORD, "goblin_2", "npc", "scripts/npc/osrs243/goblin_2.npc");
    check_path("osrs243", EDITOR_WORLDFILE_RECORD, "crate_7", "loc", "scripts/general/osrs243/crate_7.loc");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", "scripts/edited/fenwick/torirs/fenwick.rs2");
    check_path("osrs/243", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", NULL);
    {
        char longname[400];

        memset(longname, 'a', sizeof(longname) - 1);
        longname[sizeof(longname) - 1] = '\0';
        check_path("torirs", EDITOR_WORLDFILE_EDITED, longname, "rs2", NULL);
    }

    /* The script beside a record file, in the world's place. */
    CHECK(Editor_WorldFileBeside("torirs", "scripts/areas/area_alkharid/osrs243/tanner.npc", &worlds, out, sizeof(out))
              && strcmp(out, "scripts/areas/area_alkharid/torirs/area_alkharid.rs2") == 0,
        "beside %s", out);
    CHECK(Editor_WorldFileBeside("torirs", "scripts/skill_prayer/torirs_extras/curses/curses.varp", &worlds, out,
              sizeof(out))
              && strcmp(out, "scripts/skill_prayer/torirs/skill_prayer.rs2") == 0,
        "beside %s", out);
    CHECK(!Editor_WorldFileBeside("torirs", "scripts/_unpack/osrs243/all.npc", &worlds, out, sizeof(out)) && !out[0],
        "the dump has no feature");

    /* A match of the editor's own file in whichever world saved it. */
    CHECK(Editor_WorldFileIsOf("scripts/edited/fenwick/osrs243/fenwick.rs2", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2",
              out, sizeof(out))
              && strcmp(out, "osrs243") == 0,
        "is of %s", out);
    CHECK(Editor_WorldFileIsOf("scripts/quests/quest_cook/torirs/quest_cook.varp", EDITOR_WORLDFILE_QUEST, "cook",
              "varp", NULL, 0),
        "is of: a quest's varp");
    CHECK(!Editor_WorldFileIsOf("scripts/edited/fenwick/fenwick.rs2", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", NULL,
              0),
        "is of: no world folder");
    CHECK(!Editor_WorldFileIsOf("scripts/edited/fenwick/a/b/fenwick.rs2", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2",
              NULL, 0),
        "is of: one world folder");
    CHECK(!Editor_WorldFileIsOf("scripts/edited/fenwickx/osrs243/fenwick.rs2", EDITOR_WORLDFILE_EDITED, "fenwick",
              "rs2", NULL, 0),
        "is of: the feature whole");

    CHECK(Editor_WorldFileDocKey("scripts/areas/area_x/torirs/a.rs2")
              && strcmp(Editor_WorldFileDocKey("scripts/areas/area_x/torirs/a.rs2"), "scripts/areas/area_x/torirs/a.rs2")
                     == 0,
        "the doc key is the path from the content root");
    CHECK(!Editor_WorldFileDocKey("clientscripts/torirs/a.cs2"), "no doc key outside the scripts");
    CHECK(!Editor_WorldFileDocKey("scripts/_unpack/osrs243/all.npc"), "no doc key for the dump");
    CHECK(Editor_WorldFileDumpType("scripts/_unpack/osrs243/all.npc")
              && strcmp(Editor_WorldFileDumpType("scripts/_unpack/osrs243/all.npc"), "npc") == 0,
        "dump");
    CHECK(!Editor_WorldFileDumpType("scripts/_unpack/osrs243/all.npc.merge"), "not a dump");
    CHECK(!Editor_WorldFileDumpType("scripts/general/osrs243/all.npc"), "not a dump: a feature's file");

    /* The version note, written and read back. */
    CHECK(Editor_WorldFileNote("scripts/areas/area_x/osrs243/a.rs2", "0123456789abcdef", out, sizeof(out))
              && strcmp(out, "// version of scripts/areas/area_x/osrs243/a.rs2 hash 0123456789abcdef") == 0,
        "note %s", out);
    {
        char of[200];

        CHECK(Editor_WorldFileNoteParse(out, strlen(out), of, sizeof(of), hash, sizeof(hash))
                  && strcmp(of, "scripts/areas/area_x/osrs243/a.rs2") == 0 && strcmp(hash, "0123456789abcdef") == 0,
            "parse %s %s", of, hash);
        CHECK(Editor_WorldFileNote("scripts/areas/area_x/osrs243/a.rs2", NULL, out, sizeof(out))
                  && Editor_WorldFileNoteParse(out, strlen(out), of, sizeof(of), hash, sizeof(hash)) && !hash[0],
            "no hash");
        CHECK(Editor_WorldFileNoteParse("// version of x.rs2 hash ab  \r", 30, of, sizeof(of), hash, sizeof(hash))
                  && strcmp(of, "x.rs2") == 0 && strcmp(hash, "ab") == 0,
            "trailing blanks: %s %s", of, hash);
        CHECK(!Editor_WorldFileNoteParse("// official-hash 0123 of x.rs2", 30, of, sizeof(of), hash, sizeof(hash)),
            "another comment is no note");
        CHECK(!Editor_WorldFileNoteParse("// version of x.rs2 and y", 25, of, sizeof(of), hash, sizeof(hash)),
            "a note is a path and a hash");
    }

    printf("editor_worldfile_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
