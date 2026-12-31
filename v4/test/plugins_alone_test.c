/*
 * The plugins by themselves: `make -C v4 test-plugins_alone`. It is linked with plugins/ alone and
 * what that needs of v3: the host, and none of v3's own plugins. The one here is this test's, and
 * nobody answers it.
 */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "plugins/plugins.h"
#include "render/torirs_render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct
{
    int starts;
    int stops;
    int ticks;
} g_seen;

static void
on_start(
    struct ToriRS_Api* api,
    void* state)
{
    g_seen.starts++;
}

static void
on_stop(
    struct ToriRS_Api* api,
    void* state)
{
    g_seen.stops++;
}

static void
on_server_tick(
    struct ToriRS_Api* api,
    void* state,
    struct ToriRS_TickEvent const* event)
{
    g_seen.ticks++;
}

static struct ToriRS_PluginDef const g_plugin = {
    .struct_size = sizeof(struct ToriRS_PluginDef),
    .id = "seen",
    .title = "Seen",
    .version = "1",
    .state_size = 1,
    .callbacks = {
        .struct_size = sizeof(struct ToriRS_PluginCallbacks),
        .on_start = on_start,
        .on_stop = on_stop,
        .on_server_tick = on_server_tick,
    },
};

static intptr_t
return_zero(void)
{
    return 0;
}

/* Every question of the table has an answer, for the host insists on it: 0. */
static struct ToriRS_PluginEngine
make_answers(void)
{
    struct ToriRS_PluginEngine table;
    intptr_t (*answers[sizeof(table) / sizeof(void*)])(void);

    _Static_assert(sizeof(table) == sizeof(answers), "functions, and `user`");
    for( size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++ )
        answers[i] = return_zero;
    memcpy(&table, answers, sizeof(table));
    table.user = &g_seen;
    return table;
}

/* It is told what happens while it is on, and when it is off nothing. */
static void
test_plugin(struct Plugins* p)
{
    int const index = PluginHost_Register(p->host, &g_plugin);

    CHECK(index == 0); /* there was none */
    PluginHost_SetEnabled(p->host, index, true);
    PluginHost_Start(p->host);
    CHECK(g_seen.starts == 1);
    PluginHost_ServerTick(p->host, 1);
    CHECK(g_seen.ticks == 1);
    PluginHost_SetEnabled(p->host, index, false);
    CHECK(g_seen.stops == 1);
    PluginHost_ServerTick(p->host, 2);
    CHECK(g_seen.ticks == 1);
    PluginHost_SetEnabled(p->host, index, true);
    CHECK(g_seen.starts == 2);
    printf("ok   a plugin is started, told and stopped\n");
}

/* That it was switched is a setting: written when nothing more has come for a while. */
static void
test_save(struct Plugins* p)
{
    char path[256];
    uint64_t now = 1;

    CHECK(PluginHost_ConfigDirty(p->host));
    while( !Plugins_TakeSaveDue(p, now) )
        CHECK(++now < 1000);
    CHECK(now > 50);
    CHECK(!Plugins_TakeSaveDue(p, now + 1000));
    CHECK(Plugins_FilePath(p, "seen", "book.txt", path, sizeof(path)));
    CHECK(strncmp(path, "somewhere/", 10) == 0 && strstr(path, "/seen/book.txt"));
    printf("ok   its settings are to be written after %d cycles\n", (int)now);
}

static void
test_notes(struct Plugins* p)
{
    for( int i = 0; i < PLUGIN_MAX_LOC_ANIMS + 5; i++ )
        Plugins_AddLocAnim(p, &(struct ToriRS_LocAnimSnapshot){ .seq_id = i });
    CHECK(p->loc_anim_count == PLUGIN_MAX_LOC_ANIMS);
    CHECK(p->loc_anims[0].seq_id == 5);
    for( int i = 0; i < 100; i++ )
        Plugins_AddGroundMark(p, &(struct PluginGroundMark){ .x = i });
    CHECK(p->ground_mark_count == 100 && p->ground_marks[99].x == 99);
    printf("ok   the last animations of locs, and marks\n");
}

static void
test_mark_triangles(struct Plugins* p)
{
    int first_line = -1;

    p->ground_mark_count = 0;
    CHECK(Plugins_BuildMarkTriangles(p, 0, 0, &first_line) == 0 && !p->mark_triangles);
    /* A mark with an inside, and one with a border alone. */
    Plugins_AddGroundMark(
        p, &(struct PluginGroundMark){ .x = 3222, .z = 3218, .y = -40, .fill_colour = 7 });
    Plugins_AddGroundMark(
        p, &(struct PluginGroundMark){ .x = 3223, .z = 3218, .line_colour = 9, .line_width = 2 });
    CHECK(Plugins_BuildMarkTriangles(p, 3222 * 128, 3218 * 128, &first_line) == 6 + 4 * 6);
    CHECK(first_line == 6);
    CHECK(
        p->mark_triangles[0].x == 3222 * 128 && p->mark_triangles[0].y == -43 &&
        p->mark_triangles[0].argb == 7);
    CHECK(p->mark_triangles[6].x == 3223 * 128 - 3 && p->mark_triangles[6].argb == 9);
    printf("ok   marks as triangles\n");
}

int
main(void)
{
    struct ToriRS_PluginEngine const answers = make_answers();
    intptr_t before;
    struct Plugins* p;

    ToriMem_Init();
    ToriMem_InstallAll();
    before = ToriMem_LiveTotal();
    CHECK(!Plugins_HasSavedSettings("[plugin:a]\nenabled=0\n"));
    CHECK(Plugins_HasSavedSettings("[plugin:a]\nenabled=1\n"));
    p = Plugins_New(&answers, "somewhere/settings.ini");
    test_plugin(p);
    test_save(p);
    test_notes(p);
    test_mark_triangles(p);
    Plugins_Free(p);
    CHECK(g_seen.stops == 2);
    CHECK(ToriMem_LiveTotal() == before);
    printf("plugins_alone: PASS\n");
    return 0;
}
