/*
 * What is drawn over the world: `make -C v4 test-overlays`. The game's own fonts, bars and splats,
 * with nobody to serve it. The numbers are the reference's (v3: app/app_overlay.c,
 * app_overlay_entities.c): what stands over what, by how much, how a bar fills and fades, where a
 * number stands in its splat; what is said comes last. Of recordings v3's list and v4's were
 * compared line by line (the report of this part says how many).
 */
#include "configs/configs.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "revconfig/revconfig_refs.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw.h"
#include "toridraw_font.h"
#include "toridraw_sprite.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define X 400
#define Y 200

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct PlatformX_IO* g_px;

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
serve(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static void
use_scene(
    void* user,
    struct ToriDraw_Scene* scene)
{}
static struct SceneRenderer const k_nobody = { 0 };
static struct GameHost g_host = {
    .service_io = serve, .now_us = now_us, .renderer = &k_nobody, .use_scene = use_scene
};

static void
frame(struct GameCore* core)
{
    GameCore_Step(core, now_us(NULL), now_us(NULL) + 1000000);
    GameCore_EndFrame(core, now_us(NULL) + 1000000);
}

static struct OverlaySprite
sprite(
    struct GameCore* core,
    int graphic)
{
    SceneId const id = GameCore_LoadGraphic(core, graphic);

    for( int i = 0; i < 100 && !Scene_Get(core->scene, id); i++ )
        frame(core);
    CHECK(Scene_Get(core->scene, id));
    return (struct OverlaySprite){ id, 0, Scene_Get(core->scene, id)->sprite.frames[0] };
}

static struct OverlayFont
font(
    struct GameCore* core,
    char const* name)
{
    SceneId const id =
        GameCore_LoadFont(core, RevConfigRefs_FontCacheId(&core->revision->refs, name, false));

    for( int i = 0; i < 100 && !Scene_Get(core->scene, id); i++ )
        frame(core);
    CHECK(Scene_Get(core->scene, id));
    return (struct OverlayFont){ id, Scene_Get(core->scene, id)->font };
}

/* The standard bar: it has sprites, and stays for 300 cycles. */
static struct RS_HealthbarType const*
standard_bar(struct GameCore* core)
{
    struct RS_Healthbars const* const all = Configs_Healthbars(core->configs);

    for( int i = 0; i < all->count; i++ )
        if( all->types[i].front_sprite >= 0 && all->types[i].back_sprite >= 0 &&
            all->types[i].width == 30 && all->types[i].persist_cycles == 300 )
            return &all->types[i];
    CHECK(!"a standard bar");
    return NULL;
}

static struct OverlayActor
actor(void)
{
    return (struct OverlayActor){
        .over = { true, X, Y      },
        .head = { true, X, Y + 5  },
        .middle = { true, X, Y + 40 },
        .player = true
    };
}

static void
test_player(
    struct GameCore* core,
    struct OverlaysLook* look)
{
    struct Overlays* const o = &core->overlays;
    struct RS_HealthbarType const* const type = standard_bar(core);
    struct OverlayActor a = actor();
    struct RS_Hitsplats const* const splats = Configs_Hitsplats(core->configs);
    struct ToriDraw_Sprite const* art;
    int height;
    int lift;

    /* Speech, bar, name, skull, prayer: each over the last. */
    a.bar = (struct OverlayBar){ .type = type,
                                 .front = sprite(core, type->front_sprite),
                                 .back = sprite(core, type->back_sprite),
                                 .elapsed = 10,
                                 .before = -1,
                                 .to = 15 };
    a.said = "a word";
    a.said_colour = 0xffffff00u;
    a.name = "somebody";
    a.icons[0] = (struct OverlaySprite){ .id = 900 };
    a.icons[1] = (struct OverlaySprite){ .id = 901, .frame = 3 };
    a.icon_count = 2;
    a.hits[0].is = a.hits[1].is = true;
    a.hits[0].damage = 7;
    a.hits[1].damage = 12;
    a.hits[0].sprite = a.hits[1].sprite =
        sprite(core, RS_Hitsplats_SpriteFor(splats, RS_HITSPLAT_OSRS239_DAMAGE));
    a.hits[0].text_down = RS_Hitsplats_TextOffsetYFor(splats, RS_HITSPLAT_OSRS239_DAMAGE);
    height = a.bar.back.art->height;
    art = a.hits[0].sprite.art;

    Overlays_Begin(o, look);
    lift = Overlays_AddActor(o, &a);
    Overlays_End(o);
    CHECK(o->count == 2 + 2 * 3 + 2 + 2 + 2);
    /* 10 for the words, the bar and 2. */
    CHECK(
        o->items[0].scene_id == a.bar.back.id && o->items[0].y == Y - (10 + height) &&
        o->items[0].x == X - 15);
    CHECK(o->items[1].scene_id == a.bar.front.id && o->items[1].clip_w == 15); /* half full */
    /* The splat's paint is 2 right of the middle's half; its number stands 15 below its top, and
     * what the type says. */
    CHECK(
        o->items[2].x + art->crop_x + art->trim_x == X - (2 + art->trim_width) / 2 + 2 &&
        o->items[2].y == Y + 40 - 12);
    CHECK(strcmp(o->items[4].text, "7") == 0 && o->items[4].y == Y + 40 + 3 + a.hits[0].text_down);
    CHECK(
        o->items[3].x == o->items[4].x + 1 && o->items[3].y == o->items[4].y + 1 &&
        o->items[3].color == 0xff000000u);
    CHECK(o->items[5].y == o->items[2].y - 20 && strcmp(o->items[7].text, "12") == 0);
    CHECK(strcmp(o->items[9].text, "somebody") == 0 && o->items[9].y == Y - (10 + height + 2 + 4));
    CHECK(
        o->items[10].scene_id == 900 && o->items[10].y == Y - (10 + height + 2 + 22 + 25) &&
        o->items[10].x == X - 12);
    CHECK(
        o->items[11].scene_id == 901 && o->items[11].atlas_index == 3 &&
        o->items[11].y == o->items[10].y - 25);
    CHECK(o->items[12].color == 0xff000000u && o->items[12].y == Y + 6 && o->items[13].y == Y + 5);
    CHECK(o->items[13].color == a.said_colour && strcmp(o->items[13].text, "a word") == 0);
    CHECK(lift == 10 + height + 2 + 22 + 50);

    /* Staff who hide: the bar and the words. */
    a.hidden = true;
    Overlays_Begin(o, look);
    (void)Overlays_AddActor(o, &a);
    Overlays_End(o);
    CHECK(o->count == 4);

    /* With nothing below them icons begin 5 up. */
    a = actor();
    a.icons[0].id = 900;
    a.icon_count = 1;
    Overlays_Begin(o, look);
    lift = Overlays_AddActor(o, &a);
    CHECK(lift == 30 && o->items[0].y == Y - 30);
    /* What is behind the camera is nowhere. */
    a.over.is = a.head.is = a.middle.is = false;
    (void)Overlays_AddActor(o, &a);
    Overlays_End(o);
    CHECK(o->count == 1);
    printf("ok   a player: words, bar, damage, name and icons, where the reference has them\n");
}

static void
test_bar(
    struct GameCore* core,
    struct OverlaysLook* look)
{
    static struct RS_HealthbarType const plain = { -1, -1, 30, 0, 100, 40 };
    struct Overlays* const o = &core->overlays;
    struct OverlayActor a = actor();
    struct RS_HealthbarType fading = plain;
    /* Cycles since it began, and how much of 30 is green; -1: there is no bar. */
    static int const steps[][2] = {
        { -5, -1 },
        { 0,  30 },
        { 10, 20 },
        { 20, 10 },
        { 90, 10 }
    };

    a.bar = (struct OverlayBar){ .type = &plain, .before = -1, .from = 30, .to = 10, .cycles = 20 };
    for( size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++ )
    {
        a.bar.elapsed = steps[i][0];
        Overlays_Begin(o, look);
        (void)Overlays_AddActor(o, &a);
        Overlays_End(o);
        CHECK(o->count == (steps[i][1] < 0 ? 0 : 2));
        CHECK(
            o->count == 0 || (o->items[0].w == steps[i][1] && o->items[1].w == 30 - steps[i][1] &&
                              o->items[0].y == Y - 3));
    }
    /* The blow is in the air: what was there stays. */
    a.bar.elapsed = -5;
    a.bar.before = 24;
    Overlays_Begin(o, look);
    (void)Overlays_AddActor(o, &a);
    CHECK(o->items[0].w == 24);
    /* Who lives has a pixel. */
    a.bar.elapsed = 50;
    a.bar.to = 0;
    (void)Overlays_AddActor(o, &a);
    CHECK(o->items[2].w == 0);
    /* It fades in its last 60 cycles: of 80 left all of it, of 30 half. */
    a.bar.to = 10;
    fading.front_sprite = standard_bar(core)->front_sprite;
    a.bar.type = &fading;
    a.bar.front = sprite(core, standard_bar(core)->front_sprite);
    a.bar.back = sprite(core, standard_bar(core)->back_sprite);
    a.bar.elapsed = 40;
    (void)Overlays_AddActor(o, &a);
    CHECK(o->items[4].trans == 0);
    a.bar.elapsed = 90;
    (void)Overlays_AddActor(o, &a);
    CHECK(o->items[6].trans == 255 - 128);
    Overlays_End(o);
    printf("ok   a bar fills from 30 to 10 in its time, waits for a blow in the air, and fades\n");
}

static void
test_npc_and_arrow(
    struct GameCore* core,
    struct OverlaysLook* look)
{
    struct Overlays* const o = &core->overlays;
    struct OverlayActor a = actor();
    struct ToriDraw_Sprite const* art;

    a.player = false;
    a.icons[1] = sprite(core, core->client_sprites.graphics[STATIC_SPRITE_HEADICONS_PRAYER]);
    a.icon_count = 2;
    art = a.icons[1].art;
    Overlays_Begin(o, look);
    (void)Overlays_AddActor(o, &a);
    Overlays_AddArrow(o, &a.over, &a.icons[1], 28);
    CHECK(o->count == 2);
    CHECK(o->items[0].x == X - art->trim_width / 2);
    CHECK(
        o->items[0].y ==
        Y - look->view_y + (look->view_y - art->trim_height - 2) * 2 - art->trim_height - 4);
    CHECK(o->items[1].x == X - 12 && o->items[1].y == Y - 28);
    /* More than there was room for; what is said stays last. */
    a.said = "x";
    for( int i = 0; i < 500; i++ )
        (void)Overlays_AddActor(o, &a);
    Overlays_End(o);
    CHECK(o->count == 2 + 500 * 3 && o->items[501].kind == UITREE_ENTITY_OVERLAY_SPRITE);
    for( int i = 502; i < o->count; i++ )
        CHECK(o->items[i].kind == UITREE_ENTITY_OVERLAY_TEXT);
    printf("ok   an npc's icons by their places, the arrow, and 1502 pieces\n");
}

int
main(void)
{
    static struct GameConfig const config = { .manifest_path = MANIFEST,
                                              .canvas_width = 765,
                                              .canvas_height = 503 };
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct GameCore* core;
    struct OverlaysLook look = { .view_y = 4 };

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("overlays: FAIL, there is no cache.osrs243: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.store = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    core = GameCore_New(&config, &g_host);
    while( core->starting )
        frame(core);
    look.small = font(core, "p11");
    look.names = font(core, "p12");
    look.bold = font(core, "b12");
    test_player(core, &look);
    test_bar(core, &look);
    test_npc_and_arrow(core, &look);
    GameCore_Free(core);
    PlatformX_IO_Free(g_px);
    printf("overlays: ok\n");
    return 0;
}
