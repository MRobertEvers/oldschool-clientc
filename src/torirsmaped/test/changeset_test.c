/*
 * The changed set (torirsmaped/torirs_maped_watch_set.h): a new set owes the
 * open's catch-up to its first build and nothing after; paths are kept sorted
 * and once; a dot path is not content; a taken set is empty; a failed build's
 * paths (and its catch-up) are owed again; a committed one's are not; lost
 * events make the next build catch up; a path left unbuilt by a scripts-only
 * build is owed.
 */
#include "../torirs_maped_watch_set.h"

#include <stdlib.h>

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#define mkdir_one(p) _mkdir(p)
#else
#define mkdir_one(p) mkdir(p, 0755)
#endif

static void
put(
    const char* path,
    const char* text)
{
    FILE* file = fopen(path, "wb");
    if( !file )
    {
        printf("FAIL cannot write %s\n", path);
        exit(1);
    }
    fputs(text, file);
    fclose(file);
}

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

int
main(int argc, char** argv)
{
    struct ToriRSMapEdChangeSet* set = ToriRSMapEdChangeSet_New(NULL);
    struct ToriRSMapEdChangeList list;

    CHECK(ToriRSMapEdChangeSet_CatchUpOwed(set), "a new set owes the open's catch-up");
    ToriRSMapEdChangeSet_Take(set, &list);
    CHECK(list.catch_up == 1 && list.count == 0, "the first build catches up and names nothing else");
    ToriRSMapEdChangeSet_Commit(set, &list);
    CHECK(!ToriRSMapEdChangeSet_CatchUpOwed(set), "after it, no catch-up is owed");

    ToriRSMapEdChangeSet_Note(set, "scripts/quests/quest_b/torirs/b.rs2");
    ToriRSMapEdChangeSet_Note(set, "scripts/areas/area_a/torirs/a.loc");
    ToriRSMapEdChangeSet_Note(set, "scripts/quests/quest_b/torirs/b.rs2");
    ToriRSMapEdChangeSet_Note(set, ".git/index");
    ToriRSMapEdChangeSet_Note(set, "scripts/quests/quest_b/torirs/.b.rs2.swp");
    ToriRSMapEdChangeSet_Note(set, "/abs/path");
    CHECK(ToriRSMapEdChangeSet_Count(set) == 2, "a path noted twice is one; dot and absolute paths none (%d)",
        ToriRSMapEdChangeSet_Count(set));
    CHECK(strcmp(ToriRSMapEdChangeSet_Path(set, 0), "scripts/areas/area_a/torirs/a.loc") == 0, "kept sorted");

    ToriRSMapEdChangeSet_Take(set, &list);
    CHECK(list.count == 2 && list.catch_up == 0, "taken: two paths, no catch-up");
    CHECK(ToriRSMapEdChangeSet_Count(set) == 0, "the taken set is empty");
    /* noted while the build runs: the next set's */
    ToriRSMapEdChangeSet_Note(set, "maps/torirs/m50_50.jm2");
    ToriRSMapEdChangeSet_Return(set, &list);
    CHECK(ToriRSMapEdChangeSet_Count(set) == 3, "a failed build's paths are owed with the one noted meanwhile (%d)",
        ToriRSMapEdChangeSet_Count(set));

    ToriRSMapEdChangeSet_Take(set, &list);
    ToriRSMapEdChangeSet_Commit(set, &list);
    CHECK(ToriRSMapEdChangeSet_Count(set) == 0, "a committed list is owed nothing");

    ToriRSMapEdChangeSet_Lost(set);
    ToriRSMapEdChangeSet_Take(set, &list);
    CHECK(list.catch_up == 1, "lost events: the next build catches up");
    ToriRSMapEdChangeSet_Return(set, &list);
    CHECK(ToriRSMapEdChangeSet_CatchUpOwed(set), "and a failed one still owes it");
    ToriRSMapEdChangeSet_Take(set, &list);
    ToriRSMapEdChangeSet_Commit(set, &list);

    ToriRSMapEdChangeSet_Note(set, "scripts/areas/area_a/torirs/a.loc");
    ToriRSMapEdChangeSet_Note(set, "scripts/quests/quest_b/torirs/b.rs2");
    ToriRSMapEdChangeSet_Take(set, &list);
    ToriRSMapEdChangeSet_Owe(set, "scripts/areas/area_a/torirs/a.loc");
    ToriRSMapEdChangeSet_Commit(set, &list);
    CHECK(ToriRSMapEdChangeSet_Count(set) == 1 && strcmp(ToriRSMapEdChangeSet_Path(set, 0), "scripts/areas/area_a/torirs/a.loc") == 0,
        "a file a scripts-only build left unbuilt is owed to the next build");

    ToriRSMapEdChangeSet_Note(set, "scripts/quests/quest_b/torirs/b.rs2.tmp");
    CHECK(ToriRSMapEdChangeSet_Count(set) == 1, "a save's temporary file is not content (%d)", ToriRSMapEdChangeSet_Count(set));
    ToriRSMapEdChangeSet_Free(set);

    /* With a tree: the watcher's late echo of a file the build already took
     * is not noted again; a later write to it is. */
    if( argc >= 2 )
    {
        char path[2048];
        snprintf(path, sizeof(path), "%s/configs", argv[1]);
        mkdir_one(argv[1]);
        mkdir_one(path);
        snprintf(path, sizeof(path), "%s/configs/a.loc", argv[1]);
        put(path, "[a]\n");
        set = ToriRSMapEdChangeSet_New(argv[1]);
        ToriRSMapEdChangeSet_Take(set, &list);
        ToriRSMapEdChangeSet_Commit(set, &list);
        ToriRSMapEdChangeSet_Note(set, "configs/a.loc");
        ToriRSMapEdChangeSet_Take(set, &list);
        CHECK(list.count == 1, "the save is taken");
        ToriRSMapEdChangeSet_Note(set, "configs/a.loc");
        CHECK(ToriRSMapEdChangeSet_Count(set) == 0, "its echo, the file unchanged since, is not noted again");
        ToriRSMapEdChangeSet_Return(set, &list);
        CHECK(ToriRSMapEdChangeSet_Count(set) == 1, "a failed build's paths are owed though their files are unchanged");
        ToriRSMapEdChangeSet_Take(set, &list);
        ToriRSMapEdChangeSet_Owe(set, "configs/a.loc");
        CHECK(ToriRSMapEdChangeSet_Count(set) == 1, "and so is a file a scripts-only build left unbuilt");
        ToriRSMapEdChangeSet_Commit(set, &list);
        ToriRSMapEdChangeSet_Take(set, &list);
        ToriRSMapEdChangeSet_Commit(set, &list);
        put(path, "[a]\nname=A longer\n");
        ToriRSMapEdChangeSet_Note(set, "configs/a.loc");
        CHECK(ToriRSMapEdChangeSet_Count(set) == 1, "a new write to it after the take is noted");
        ToriRSMapEdChangeSet_Free(set);
    }
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
