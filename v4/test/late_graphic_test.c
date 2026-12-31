/*
 * A graphic on an actor whose files come late (Ice Barrage, the first time that it is cast): it
 * waits at its first frame, and then all of it is seen. The game as it is, with a recording's world
 * and the real cache, whose answers this test holds back: `make -C v4 test-late_graphic`.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/world_part.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "scene/scene.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "world/game_world.h"

#include <rscache.h>

#define GRAPHIC 369   /* Ice Barrage, where it strikes */
#define NO_FILES 9999 /* the cache has none of that number */
#define SLOT 3

static struct PlatformX_IO* g_px;
static bool g_holds; /* what is asked for is not answered */
static struct ToriRS_IOItem* g_asked[256];
static int g_asked_count;
static struct GameCore* g_core;
static struct Server g_server;
static uint64_t g_now = 1000000;

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    if( !g_holds )
        PlatformX_IO_Process(g_px, door);
    for( int i = 0; g_holds && i < door->active_count; i++ )
    {
        CHECK(g_asked_count < 256);
        door->active[i]->pending = 1;
        g_asked[g_asked_count++] = door->active[i];
    }
}

static void
answer(void)
{
    struct ToriRS_IODoor door = { .active = g_asked, .active_count = g_asked_count };

    CHECK(g_asked_count > 0);
    for( int i = 0; i < g_asked_count; i++ )
        g_asked[i]->pending = 0;
    PlatformX_IO_Process(g_px, &door);
    g_asked_count = 0;
    g_holds = false;
}

static IoServer g_serves = service_io;

static uint64_t
now_us(void* user)
{
    return g_now;
}

static void
frame(void)
{
    serve(&g_server);
    server_give(&g_server, 1 << 20);
    g_now += 20000;
    run_frame(g_core, g_now, g_now + 20000);
}

static struct WorldEntityFacet_EntitySpotanim const*
worn(void)
{
    struct WorldEntityFacet_EntitySpotanims const* const all =
        &GameWorld_LocalPlayer(g_core->world)->spotanims;

    for( int i = 0; i < all->count; i++ )
        if( all->items[i].slot == SLOT )
            return &all->items[i];
    CHECK(!"he wears it");
    return NULL;
}

static bool
is_drawn(struct WorldEntityFacet_EntitySpotanim const* graphic)
{
    struct WorldLook const* const look = Looks_Find(&g_core->world->looks, graphic->element_id);
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;

    return look && look->thing && Scene_FindThing(g_core->scene, look->thing, &model, &place);
}

static void
put(int graphic)
{
    GameCore_SetActorGraphic(
        g_core,
        false,
        &(struct PktEntitySpotanimSpecific){
            .index = GameWorld_LocalPid(g_core->world), .slot = SLOT, .id = graphic });
}

/* How many cycles it is there from now on. */
static int
cycles_left(void)
{
    int count = 0;

    while( worn()->id >= 0 )
    {
        frame();
        CHECK(++count < 1000);
    }
    return count;
}

static void
test_late(void)
{
    int const sequence = Configs_Spotanim(g_core->configs, GRAPHIC)->seq;
    struct World_SeqInfo const* const info = &Configs_Seq(g_core->configs, sequence)->info;
    int length = 0;
    int left;

    for( int i = 0; i < info->frame_count; i++ )
        length += info->frame_delays[i];
    CHECK(length > 20);

    g_holds = true;
    put(GRAPHIC);
    for( int i = 0; i < length * 3; i++ )
        frame();
    CHECK(worn()->id == GRAPHIC);
    CHECK(worn()->frame == 0);
    CHECK(!is_drawn(worn()));
    OK("its files are on their way for %d cycles: it waits at its first frame", length * 3);

    answer();
    for( int i = 0; i < 10 && !is_drawn(worn()); i++ )
        frame();
    CHECK(is_drawn(worn()));
    CHECK(worn()->frame == 0);
    left = cycles_left();
    CHECK(left >= length - 3);
    OK("they are here: all of it is seen, %d cycles of %d", left, length);

    put(GRAPHIC);
    left = cycles_left();
    CHECK(left >= length);
    CHECK(left <= length + 3);
    OK("the next time it does not wait");
}

static void
test_without_files(void)
{
    put(NO_FILES);
    CHECK(cycles_left() < 100);
    OK("one that the cache has not is gone soon");
}

int
main(void)
{
    static struct GameConfig const config = { .manifest_path = MANIFEST,
                                              .user = "somebody",
                                              .password = "something",
                                              .canvas_width = 765,
                                              .canvas_height = 503 };
    static struct GameHost host = { .now_us = now_us };
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;

    (void)send_named; /* recorded_server.h has more than this test needs */
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !recording_open(0) )
    {
        printf("late_graphic: FAIL, no cache.osrs243 or no recording: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    host.store = g_px;
    g_core = GameCore_New(&config, &host);
    server_start(&g_server, g_core);
    for( int i = 0; i < 2000 && !g_server.logged_in_as; i++ )
        frame();
    CHECK(g_server.logged_in_as);
    for( int tick = 0; tick < 12; tick++ )
    {
        send_tick(&g_server, tick);
        for( int i = 0; i < 30; i++ )
            frame();
    }
    CHECK(g_core->picture.world);
    CHECK(GameWorld_LocalPlayer(g_core->world));
    test_late();
    test_without_files();
    free_game(g_core);
    server_stop(&g_server);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("late_graphic: ok\n");
    return 0;
}
