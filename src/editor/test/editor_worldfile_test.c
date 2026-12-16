/*
 * Where a world's new file goes (editor/editor_worldfile.h): the one place
 * that knows the tree's layout. Every kind of new file, the owner of a path,
 * a world's own folders, the document key, the dump and export recognizers,
 * and the version note a list carries above a world's version of a file.
 */
#include "editor/editor_worldfile.h"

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
    char out[300];
    char hash[40];

    /* A world's version of a listed file: the same path in its own tree,
     * whoever's file it was. Never a folder of its own for versions. */
    check_path("torirs", EDITOR_WORLDFILE_VERSION, "server/scripts/osrs243/skill_cooking/scripts/cooking.rs2", NULL,
        "server/scripts/torirs/skill_cooking/scripts/cooking.rs2");
    check_path("torirs_extras", EDITOR_WORLDFILE_VERSION, "server/scripts/torirs/skill_cooking/scripts/cooking.rs2",
        NULL, "server/scripts/torirs_extras/skill_cooking/scripts/cooking.rs2");
    check_path("torirs", EDITOR_WORLDFILE_VERSION, "configs/osrs243/thing.loc", NULL, "configs/torirs/thing.loc");
    check_path("torirs", EDITOR_WORLDFILE_VERSION, "pack/osrs243/loc.packsources", NULL, NULL);
    check_path("torirs", EDITOR_WORLDFILE_VERSION, "server/scripts/osrs243", NULL, NULL);
    {
        char version[300];

        CHECK(Editor_WorldFile("torirs", EDITOR_WORLDFILE_VERSION, "server/scripts/osrs243/a/b.rs2", NULL, version,
                  sizeof(version)),
            "a version");
        CHECK(strstr(version, "replaces") == NULL, "no replaces/ in %s", version);
    }

    /* Whose place a file is in: the save's one path rule (the owner's
     * 2026-12-15 ruling), never who else's lists name it. */
    CHECK(Editor_WorldFileInPlace("server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2",
              "torirs"),
        "torirs's quest script is in torirs's place");
    CHECK(!Editor_WorldFileInPlace("server/scripts/torirs/thistle/quest_thistlewick/scripts/quest_thistlewick.rs2",
              "torirs_extras"),
        "and not in torirs_extras's (a prefix of a name is not the name)");
    CHECK(Editor_WorldFileInPlace("configs/torirs/thistle.npc", "torirs")
              && !Editor_WorldFileInPlace("configs/osrs243/thing.loc", "torirs"),
        "configs/<world>/ is the world's place, configs/osrs243/ is not");
    CHECK(Editor_WorldFileInPlace("server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2", "osrs243")
              && !Editor_WorldFileInPlace("server/scripts/osrs243/areas/area_alkharid/scripts/tanner.rs2", "torirs"),
        "osrs243's file is in osrs243's place, not torirs's");
    CHECK(!Editor_WorldFileInPlace("server/scripts/areas/torirs/x.rs2", "torirs")
              && !Editor_WorldFileInPlace("configs/thing.loc", "torirs"),
        "under the script or record root only the owner folder counts");
    CHECK(Editor_WorldFileInPlace("maps/torirs/m50_50.jm2", "torirs")
              && Editor_WorldFileInPlace("models/area_lumbridge/torirs/x.ob2", "torirs")
              && Editor_WorldFileInPlace("weird/place/torirs/x.npc", "torirs")
              && !Editor_WorldFileInPlace("weird/place/x.npc", "torirs")
              && !Editor_WorldFileInPlace("maps/osrs243/m50_50.jm2", "torirs")
              && !Editor_WorldFileInPlace("maps/torirs", "torirs")
              && !Editor_WorldFileInPlace("torirs/x.npc", "torirs"),
        "an asset's <asset>/<world>/ or <asset>/<feature>/<world>/ is the world's place; a file name is not");
    CHECK(!Editor_WorldFileNew("torirs", "x.npc", 0, out, sizeof(out)) && !out[0],
        "a file at the content root has no place for a new file");
    {
        /* A new file is always in the world's place. */
        static const char* const of[] = { "server/scripts/osrs243/a/b.rs2", "configs/osrs243/thing.loc",
            "weird/place/x.npc", "server/scripts/torirs/thistle/thistle.rs2" };
        for( int i = 0; i < 4; i++ )
            for( int attempt = 0; attempt < 3; attempt++ )
                if( Editor_WorldFileNew("torirs_extras", of[i], attempt, out, sizeof(out)) )
                    CHECK(Editor_WorldFileInPlace(out, "torirs_extras"), "%s (attempt %d) is in torirs_extras's place",
                        out, attempt);
    }

    check_path("torirs", EDITOR_WORLDFILE_RECORD, "thistle_elder_e2e", "npc", "configs/torirs/thistle_elder_e2e.npc");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", "server/scripts/torirs/edited/fenwick/scripts/fenwick.rs2");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "npc", "server/scripts/torirs/edited/fenwick/configs/fenwick.npc");
    check_path("torirs", EDITOR_WORLDFILE_EDITED, "fenwick", "interaction",
        "server/scripts/torirs/edited/fenwick/fenwick.interaction");
    check_path("torirs", EDITOR_WORLDFILE_QUEST, "thistlewick", "rs2",
        "server/scripts/torirs/quests/quest_thistlewick/scripts/quest_thistlewick.rs2");
    check_path("torirs", EDITOR_WORLDFILE_QUEST, "thistlewick", "varp",
        "server/scripts/torirs/quests/quest_thistlewick/configs/quest_thistlewick.varp");
    check_path("torirs", EDITOR_WORLDFILE_QUEST, "thistlewick", NULL, "server/scripts/torirs/quests/quest_thistlewick");
    check_path("torirs", EDITOR_WORLDFILE_SHOP, "bob", "inv", "server/scripts/torirs/shop/edited/bob/configs/bob.inv");
    check_path("torirs", EDITOR_WORLDFILE_SPAWN, "m50_50", NULL, "server/scripts/torirs/areas/edited/configs/m50_50.spawn");
    check_path("torirs", EDITOR_WORLDFILE_FEATURE, "thistle", NULL, "server/scripts/torirs/thistle/scripts/thistle.rs2");
    check_path("osrs243", EDITOR_WORLDFILE_HOME, "goblin", "npc", "server/scripts/osrs243/npc/configs/goblin.npc");
    check_path("osrs243", EDITOR_WORLDFILE_HOME, "crate", "loc", "server/scripts/osrs243/general/configs/crate.loc");
    check_path("torirs", EDITOR_WORLDFILE_BESIDE, "server/scripts/osrs243/areas/area_alkharid/configs/tanner.npc", NULL,
        "server/scripts/torirs/areas/area_alkharid/scripts/area_alkharid.rs2");
    check_path("torirs", EDITOR_WORLDFILE_BESIDE, "configs/torirs/thistle.npc", NULL,
        "server/scripts/torirs/thistle/scripts/thistle.rs2");
    check_path("torirs", EDITOR_WORLDFILE_BESIDE, "server/scripts/osrs243/_unpack/all.npc", NULL, NULL);
    check_path("torirs", EDITOR_WORLDFILE_BESIDE, "configs/osrs243/all.npc", NULL, NULL);

    /* The world's new file in place of a shared one: attempt 0 is the file's
     * place in the world's tree, then "_<world>[n]" before the extension; a
     * file under no root this header knows gets the world's folder beside
     * it. Which attempt is free is the caller's (the lists'). */
    CHECK(Editor_WorldFileNew("torirs", "server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2", 0, out,
              sizeof(out))
              && strcmp(out, "server/scripts/torirs/areas/area_lumbridge/scripts/hans.rs2") == 0,
        "new 0: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "server/scripts/torirs/thistle/scripts/thistle.rs2", 0, out, sizeof(out))
              && strcmp(out, "server/scripts/torirs/thistle/scripts/thistle.rs2") == 0,
        "new 0 of a file already in the world's tree is the file itself (the caller passes it over): %s", out);
    CHECK(Editor_WorldFileNew("torirs", "server/scripts/torirs/thistle/scripts/thistle.rs2", 1, out, sizeof(out))
              && strcmp(out, "server/scripts/torirs/thistle/scripts/thistle_torirs.rs2") == 0,
        "new 1: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "server/scripts/torirs/thistle/scripts/thistle.rs2", 2, out, sizeof(out))
              && strcmp(out, "server/scripts/torirs/thistle/scripts/thistle_torirs2.rs2") == 0,
        "new 2: %s", out);
    CHECK(Editor_WorldFileNew("torirs", "configs/osrs243/sheep.npc", 0, out, sizeof(out))
              && strcmp(out, "configs/torirs/sheep.npc") == 0,
        "new of a record file: %s", out);
    CHECK(Editor_WorldFileNew("w1", "weird/place/x.npc", 0, out, sizeof(out))
              && strcmp(out, "weird/place/w1/x.npc") == 0,
        "new of a file at any path: the world's folder beside it: %s", out);
    CHECK(Editor_WorldFileNew("w1", "weird/place/x.npc", 1, out, sizeof(out))
              && strcmp(out, "weird/place/w1/x_w1.npc") == 0,
        "new 1 of a file at any path: %s", out);
    CHECK(!Editor_WorldFileNew("torirs", "server/scripts/osrs243/a.rs2", 0, out, 8) && !out[0], "new: does not fit");
    CHECK(Editor_WorldFileRoot("torirs", 0, out, sizeof(out)) && strcmp(out, "configs/torirs") == 0, "root 0 %s", out);
    CHECK(Editor_WorldFileRoot("torirs", 1, out, sizeof(out)) && strcmp(out, "server/scripts/torirs") == 0, "root 1 %s",
        out);
    CHECK(!Editor_WorldFileRoot("torirs", 2, out, sizeof(out)), "two roots");

    CHECK(Editor_WorldFileDocKey("server/scripts/torirs/a.rs2") && strcmp(Editor_WorldFileDocKey("server/scripts/torirs/a.rs2"), "torirs/a.rs2") == 0,
        "doc key");
    CHECK(!Editor_WorldFileDocKey("configs/torirs/a.npc"), "no doc key outside the scripts");
    CHECK(Editor_WorldFileDumpType("server/scripts/osrs243/_unpack/all.npc")
              && strcmp(Editor_WorldFileDumpType("server/scripts/osrs243/_unpack/all.npc"), "npc") == 0,
        "dump");
    CHECK(!Editor_WorldFileDumpType("server/scripts/osrs243/_unpack/all.npc.merge"), "not a dump");
    CHECK(Editor_WorldFileExportType("configs/osrs243/all.loc")
              && strcmp(Editor_WorldFileExportType("configs/osrs243/all.loc"), "loc") == 0,
        "export");
    CHECK(!Editor_WorldFileExportType("configs/osrs243/sub/all.loc"), "not an export");

    /* The version note, written and read back. */
    CHECK(Editor_WorldFileNote("server/scripts/osrs243/a.rs2", "0123456789abcdef", out, sizeof(out))
              && strcmp(out, "// version of server/scripts/osrs243/a.rs2 hash 0123456789abcdef") == 0,
        "note %s", out);
    {
        char of[200];

        CHECK(Editor_WorldFileNoteParse(out, strlen(out), of, sizeof(of), hash, sizeof(hash))
                  && strcmp(of, "server/scripts/osrs243/a.rs2") == 0 && strcmp(hash, "0123456789abcdef") == 0,
            "parse %s %s", of, hash);
        CHECK(Editor_WorldFileNote("server/scripts/osrs243/a.rs2", NULL, out, sizeof(out))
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

    /* Below a world's folder: the same in every world's tree. */
    CHECK(Editor_WorldFileInTree(EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", out, sizeof(out))
              && strcmp(out, "edited/fenwick/scripts/fenwick.rs2") == 0,
        "in tree %s", out);
    CHECK(Editor_WorldFileInTree(EDITOR_WORLDFILE_EDITED, "fenwick", "interaction", out, sizeof(out))
              && strcmp(out, "edited/fenwick/fenwick.interaction") == 0,
        "in tree %s", out);
    CHECK(Editor_WorldFileInTree(EDITOR_WORLDFILE_QUEST, "thistlewick", NULL, out, sizeof(out))
              && strcmp(out, "quests/quest_thistlewick") == 0,
        "in tree %s", out);
    CHECK(Editor_WorldFileInTree(EDITOR_WORLDFILE_SHOP, "bob", "rs2", out, sizeof(out))
              && strcmp(out, "shop/edited/bob/scripts/bob.rs2") == 0,
        "in tree %s", out);
    CHECK(Editor_WorldFileInTree(EDITOR_WORLDFILE_RECORD, "thistle", "npc", out, sizeof(out))
              && strcmp(out, "thistle.npc") == 0,
        "in tree %s", out);
    CHECK(!Editor_WorldFileInTree(EDITOR_WORLDFILE_EDITED, "fenwick", "rs2", out, 10) && !out[0], "in tree: no fit");

    printf("editor_worldfile_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
