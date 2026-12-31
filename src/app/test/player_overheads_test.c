/*
 * A player's overheads (app_overlay_build_player, app_overlay_build_hint_arrow)
 * against the rev-239 reference, deob Statics.method6709's player branch:
 *
 *   - N3: the appearance's hidden flag (class60.field551) returns from it
 *     after the chat line and the health bars, so a hidden player shows no
 *     skull, no prayer icon, no hint arrow and no hit splats (method10685 is
 *     the method's last call). It applies to the local player as to anyone,
 *     and no viewer is excepted: the staff exception is the chat line's alone.
 *
 *   - N2: with "show names" on (client.field777, CS2 3120..3124, set only by
 *     the deadman spectator scripts 2070/2071), a drawn player's name goes
 *     between the bars and the icons: `var27 += 4`, white p12_full over a
 *     black shadow at the anchor minus var27, `var27 += 18`. Who: the local
 *     player by bit 8; anyone else by bit 4, by bit 1 as an online friend, by
 *     bit 2 as a friends-chat member. A player not put in the scene this pass
 *     (stacked on a claimed tile, or hidden) has no name.
 *
 * The builders run for real: a world, a camera looking north at the player,
 * the sprite packs named by scene id. Each kind of item is told apart by the
 * scene it draws from.
 */
#include "app.h"
#include "app/app_internal.h"
#include "engine/cache_provider.h"
#include "engine/toridraw_sprite_from_torirs.h"
#include "engine/uitree_scene_bridge.h"
#include "game/rs_entity_sync.h"
#include "game/rs_hint_arrow.h"
#include "game/rs_overhead_speech.h"
#include "game/rs_social.h"
#include "mem/torirs_mem.h"
#include "render/overlay_stage.h"
#include "test_harness.h"
#include "toridraw.h"
#include "toridraw_scene.h"
#include "world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_failures;

enum
{
    SCENE_HITMARKS = 91,
    SCENE_PRAYER = 92,
    SCENE_PK = 93,
    SCENE_HINT = 94,
    SCENE_NAME_FONT = 95,
    SCENE_SPEECH_FONT = 96,
    LETTER_WIDTH = 8,
};

struct Fixture
{
    struct App app;
    struct CacheProvider provider;
    struct CacheProviderVTable vtable;
    struct AppOverheadAssets assets;
    struct WorldEntity_Player* local;
};

/* Two 2x2 frames: the hint pack's frame 0 (npc, coord) and 1 (player). */
static void
add_hint_frames(struct Fixture* fx)
{
    struct ToriRS_Sprite rs;
    struct ToriRS_SpriteFrame frames[2];
    struct ToriDraw_Sprite** sprites;
    int count = 0;

    memset(&rs, 0, sizeof(rs));
    memset(frames, 0, sizeof(frames));
    for( int i = 0; i < 2; i++ )
    {
        /* The conversion takes the pixels (they are the asset group's). */
        frames[i].pixels_argb = ToriMem_Alloc(ToriMem_Assets(), 4 * sizeof(*frames[i].pixels_argb));
        assert(frames[i].pixels_argb);
        for( int p = 0; p < 4; p++ )
            frames[i].pixels_argb[p] = 0xffffffffu;
        frames[i].width = 2;
        frames[i].height = 2;
        frames[i].crop_width = 2;
        frames[i].crop_height = 2;
    }
    rs.frames = frames;
    rs.frame_count = 2;
    sprites = ToriDraw_SpritesFromToriRS(&rs, &count);
    TEST_ASSERT(sprites && count == 2, "the hint pack has its two frames");
    ToriDraw_SceneSpriteAdd(fx->app.scene, SCENE_HINT, sprites, count);
    fx->app.bridge.static_sprite_scene[STATIC_SPRITE_HEADICONS_HINT] = SCENE_HINT;
}

static void
fixture_init(struct Fixture* fx)
{
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    struct VarPType varp_type = { 0 };
    int idx;

    memset(fx, 0, sizeof(*fx));
    ToriDraw_InitSinTable();
    ToriDraw_InitCosTable();
    App_WorldViewsInit(&fx->app);
    VarPManager_Init(&fx->app.varps);
    (void)VarPManager_SetVarpTypes(&fx->app.varps, &varp_type, 1);
    fx->app.world = World_TestMakeReady(104);
    fx->app.world->cycle = 1000;
    fx->app.scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    fx->provider.vtable = &fx->vtable;
    CacheProvider_InitEngineCaches(&fx->provider);
    fx->app.provider = &fx->provider;
    UITreeSceneBridge_Init(&fx->app.bridge, fx->app.scene, &fx->provider);
    RS_EntitySync_Init(&fx->app.esync);
    OverlayStage_Reset(&fx->app.overlays);

    /* A camera south of tile (25, 25), level with the ground, looking north:
     * every overhead above that tile projects. */
    fx->app.world_views.emit_valid = 1;
    fx->app.world_views.emit_desc.w = 512;
    fx->app.world_views.emit_desc.h = 334;
    fx->app.world_views.frame->world_camera.pitch = 0;
    fx->app.world_views.frame->world_camera.yaw = 0;
    fx->app.world_views.frame->world_camera_pos.x = 25 * 128 + 64;
    fx->app.world_views.frame->world_camera_pos.y = 0;
    fx->app.world_views.frame->world_camera_pos.z = 25 * 128 + 64 - 1500;

    idx = World_PlayerSpawn(fx->app.world, 1, 0, 25, 25, idle);
    fx->local = World_EntityPoolGet(&fx->app.world->entities.player, idx);
    World_PlayerSetServerPid(fx->app.world, idx, 7);
    fx->app.esync.local_pid = 7;
    fx->app.world->local_pid = 7;
    RS_EntitySync_RegisterPlayer(&fx->app.esync, 7, 1, idx);

    fx->assets.font_id = -1;
    fx->assets.hitmarks_scene = SCENE_HITMARKS;
    fx->assets.headicons_scene = SCENE_PRAYER;
    fx->assets.pk_scene = SCENE_PK;
    fx->assets.name_font = SCENE_NAME_FONT;
    RS_Social_Init(&fx->app.social);
    /* The friends chat the name rule reads is a CS2 revision's table. */
    RS_CS2Host_MakeTables(&fx->app.host);
    World_PlayerSetName(fx->app.world, fx->local, "Me");
    add_hint_frames(fx);
}

static void
fixture_free(struct Fixture* fx)
{
    RS_EntitySync_Free(&fx->app.esync);
    UITreeSceneBridge_Free(&fx->app.bridge);
    ToriDraw_SceneFree(fx->app.scene);
    CacheProvider_FreeEngineCaches(&fx->provider);
    World_Free(fx->app.world);
    VarPManager_Free(&fx->app.varps);
    RS_CS2Host_Free(&fx->app.host);
}

/* A player beside the local one, with everything an overhead can show: a
 * health bar (the fallback rectangle type), a splat, a skull, a prayer icon. */
static struct WorldEntity_Player*
spawn_marked(
    struct Fixture* fx,
    int pid)
{
    struct WorldEntityFacet_IdleAnimations idle = World_TestDefaultIdle();
    int idx = World_PlayerSpawn(fx->app.world, 2, 0, 25, 25, idle);
    struct WorldEntity_Player* player = World_EntityPoolGet(&fx->app.world->entities.player, idx);
    int const cycle = fx->app.world->cycle;

    World_PlayerSetServerPid(fx->app.world, idx, pid);
    player->skull_icon = 0;
    player->headicon = 1 << 2;
    player->combat.healthbar_type = 0;
    player->combat.healthbar_start_cycle = 0;
    player->combat.healthbar_start_fill = 30;
    player->combat.healthbar_end_fill = 15;
    player->combat.healthbar_end_cycle = cycle + 100;
    player->combat.healthbar_held_fill = -1;
    player->combat.damage_types[0] = 0;
    player->combat.damage_values[0] = 3;
    player->combat.damage_start_cycles[0] = 0;
    player->combat.damage_cycles[0] = cycle + 70;
    return player;
}

static int
items_of_scene(
    struct Fixture* fx,
    int scene_id)
{
    int n = 0;
    for( int i = 0; i < fx->app.overlays.world_count; i++ )
        if( fx->app.overlays.world[i].kind == UITREE_ENTITY_OVERLAY_SPRITE &&
            fx->app.overlays.world[i].scene_id == scene_id )
            n++;
    return n;
}

/* The name's two text items, shadow first; NULL when there are none. */
static struct UITreeEntityOverlay const*
name_items(
    struct Fixture* fx,
    int* out_count)
{
    struct UITreeEntityOverlay const* first = NULL;
    int n = 0;

    for( int i = 0; i < fx->app.overlays.world_count; i++ )
        if( fx->app.overlays.world[i].kind == UITREE_ENTITY_OVERLAY_TEXT &&
            fx->app.overlays.world[i].font_id == SCENE_NAME_FONT )
        {
            if( !first )
                first = &fx->app.overlays.world[i];
            n++;
        }
    *out_count = n;
    return first;
}

static struct UITreeEntityOverlay const*
first_of_scene(
    struct Fixture* fx,
    int scene_id)
{
    for( int i = 0; i < fx->app.overlays.world_count; i++ )
        if( fx->app.overlays.world[i].kind == UITREE_ENTITY_OVERLAY_SPRITE &&
            fx->app.overlays.world[i].scene_id == scene_id )
            return &fx->app.overlays.world[i];
    return NULL;
}

static struct UITreeEntityOverlay const*
first_rect(struct Fixture* fx)
{
    for( int i = 0; i < fx->app.overlays.world_count; i++ )
        if( fx->app.overlays.world[i].kind == UITREE_ENTITY_OVERLAY_RECT )
            return &fx->app.overlays.world[i];
    return NULL;
}

static int
rects(struct Fixture* fx)
{
    int n = 0;
    for( int i = 0; i < fx->app.overlays.world_count; i++ )
        if( fx->app.overlays.world[i].kind == UITREE_ENTITY_OVERLAY_RECT )
            n++;
    return n;
}

static void
build(
    struct Fixture* fx,
    struct WorldEntity_Player const* player,
    int* out_lift)
{
    OverlayStage_Reset(&fx->app.overlays);
    *out_lift = app_overlay_build_player(&fx->app, player, &fx->assets);
}

static void
test_a_hidden_player_keeps_only_its_bars(void)
{
    struct Fixture fx;
    struct WorldEntity_Player* player;
    int lift = 0;

    printf("TEST: a hidden player's overheads stop after its health bar\n");
    fixture_init(&fx);
    player = spawn_marked(&fx, 9);

    build(&fx, player, &lift);
    TEST_ASSERT(rects(&fx) == 2, "visible: the bar's two halves");
    TEST_ASSERT(items_of_scene(&fx, SCENE_HITMARKS) == 1, "its splat");
    TEST_ASSERT(items_of_scene(&fx, SCENE_PK) == 1, "its skull");
    TEST_ASSERT(items_of_scene(&fx, SCENE_PRAYER) == 1, "its prayer icon");
    TEST_ASSERT(lift == 5 + 25 + 25, "and the stack above the bar: 5, the skull's 25, the icon's 25");

    player->hidden = 1;
    build(&fx, player, &lift);
    TEST_ASSERT(rects(&fx) == 2, "hidden: the bar is still drawn (before the reference's return)");
    TEST_ASSERT(items_of_scene(&fx, SCENE_HITMARKS) == 0, "no splat");
    TEST_ASSERT(items_of_scene(&fx, SCENE_PK) == 0, "no skull");
    TEST_ASSERT(items_of_scene(&fx, SCENE_PRAYER) == 0, "no prayer icon");
    TEST_ASSERT(lift == 5, "and nothing stacked above the bar");

    /* The local player, no exception. */
    fx.local->skull_icon = 0;
    fx.local->hidden = 1;
    build(&fx, fx.local, &lift);
    TEST_ASSERT(items_of_scene(&fx, SCENE_PK) == 0, "a hidden local player shows no skull either");
    fixture_free(&fx);
}

static void
test_no_hint_arrow_over_a_hidden_player(void)
{
    struct Fixture fx;
    struct WorldEntity_Player* player;

    printf("TEST: no hint arrow over a hidden player\n");
    fixture_init(&fx);
    player = spawn_marked(&fx, 9);
    fx.app.hint_arrow.type = RS_HINT_ARROW_PLAYER;
    fx.app.hint_arrow.target = 9;

    OverlayStage_Reset(&fx.app.overlays);
    app_overlay_build_hint_arrow(&fx.app, 5);
    TEST_ASSERT(items_of_scene(&fx, SCENE_HINT) == 1, "a visible player's arrow is drawn");

    player->hidden = 1;
    OverlayStage_Reset(&fx.app.overlays);
    app_overlay_build_hint_arrow(&fx.app, 5);
    TEST_ASSERT(items_of_scene(&fx, SCENE_HINT) == 0, "a hidden player's is not");
    fixture_free(&fx);
}

static void
test_who_has_a_name(void)
{
    int const self = RS_CS2_DRAW_NAMES_SELF;
    int const others = RS_CS2_DRAW_NAMES_OTHERS;
    int const friends = RS_CS2_DRAW_NAMES_FRIENDS;
    int const clan = RS_CS2_DRAW_NAMES_CLAN;

    printf("TEST: who a player name is drawn over (client.field777)\n");
    TEST_ASSERT(!app_overlay_player_name_shown(0, false, true, true), "mask 0: nobody");
    TEST_ASSERT(!app_overlay_player_name_shown(0, true, false, false), "not the local player either");
    TEST_ASSERT(app_overlay_player_name_shown(self, true, false, false), "bit 8: the local player");
    TEST_ASSERT(!app_overlay_player_name_shown(self, false, true, true), "and only the local player");
    TEST_ASSERT(!app_overlay_player_name_shown(others | friends | clan, true, false, false),
        "the others' bits never name the local player");
    TEST_ASSERT(app_overlay_player_name_shown(others, false, false, false), "bit 4: anyone else");
    TEST_ASSERT(app_overlay_player_name_shown(friends, false, true, false), "bit 1: an online friend");
    TEST_ASSERT(!app_overlay_player_name_shown(friends, false, false, true), "not a stranger");
    TEST_ASSERT(app_overlay_player_name_shown(clan, false, false, true), "bit 2: a friends-chat member");
    TEST_ASSERT(!app_overlay_player_name_shown(clan, false, true, false), "not a friend outside it");
}

static void
test_the_name_lift(void)
{
    int lift = 5;
    int baseline;

    printf("TEST: a name takes 4 below its baseline and 18 above\n");
    baseline = app_overlay_player_name_lift(&lift);
    TEST_ASSERT(baseline == 9 && lift == 27, "over nothing (5): baseline 9, the stack at 27");
    lift = app_overlay_overhead_lift(true, 5 + 2);
    baseline = app_overlay_player_name_lift(&lift);
    TEST_ASSERT(baseline == 21 && lift == 39, "over a chat line and a 5-px bar (17): baseline 21, 39");
}

static void
test_a_named_player_overhead(void)
{
    struct Fixture fx;
    struct WorldEntity_Player* player;
    struct UITreeEntityOverlay const* name;
    struct UITreeEntityOverlay const* bar;
    struct UITreeEntityOverlay const* skull;
    struct UITreeEntityOverlay const* prayer;
    int count = 0;
    int lift = 0;
    int sy;

    printf("TEST: a drawn player's name sits between its bar and its icons\n");
    fixture_init(&fx);
    player = spawn_marked(&fx, 9);
    World_PlayerSetName(fx.app.world, player, "Zezima");
    fx.app.world->scene_cycle = 40;
    player->drawn_scene_cycle = 40;
    fx.local->drawn_scene_cycle = 40;

    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0, "names off (mask 0): no name");
    TEST_ASSERT(lift == 55, "and the icons where they were: 5 + 25 + 25");

    fx.app.host.client.draw_player_names = RS_CS2_DRAW_NAMES_OTHERS;
    build(&fx, player, &lift);
    name = name_items(&fx, &count);
    bar = first_rect(&fx);
    skull = first_of_scene(&fx, SCENE_PK);
    prayer = first_of_scene(&fx, SCENE_PRAYER);
    TEST_ASSERT(count == 2 && name && bar && skull && prayer, "names on: the bar, the name, the skull, the icon");
    if( count == 2 && name && bar && skull && prayer )
    {
        sy = bar->y + 3; /* the bar's top is the anchor less 3 */
        TEST_ASSERT(strcmp(name[0].text, "Zezima") == 0 && strcmp(name[1].text, "Zezima") == 0,
            "the name as sent");
        TEST_ASSERT(name[1].y == sy - 9 && name[1].color == 0xFFFFFFFFu, "white, its baseline at the anchor less 9");
        TEST_ASSERT(name[1].x == bar->x + 15, "centred on the anchor (the 30-px bar's middle)");
        TEST_ASSERT(name[0].x == name[1].x + 1 && name[0].y == name[1].y + 1 && name[0].color == 0xFF000000u,
            "over a black shadow one px down-right");
        TEST_ASSERT(skull->y == sy - 52, "the skull 25 above the name's 18: anchor less 52");
        TEST_ASSERT(prayer->y == sy - 77, "the prayer icon above it: less 77");
    }
    TEST_ASSERT(lift == 77, "the stack leaves 77 for a hint arrow");

    /* Stacked on a tile another player claimed this pass: not put in the
     * scene (no field1463 stamp), so no name, and the icons drop back. */
    player->drawn_scene_cycle = 39;
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0 && lift == 55, "a player not drawn this pass has no name");
    player->drawn_scene_cycle = 40;
    player->hidden = 1;
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0, "nor a hidden one");
    player->hidden = 0;

    /* Friends (bit 1): on the list AND on a world. */
    fx.app.host.client.draw_player_names = RS_CS2_DRAW_NAMES_FRIENDS;
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0, "friends only: a stranger has none");
    RS_Social_AddFriend(&fx.app.social, "zezima", 0);
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0, "nor an offline friend");
    RS_Social_SetFriendWorld(&fx.app.social, RS_Social_FriendIndex(&fx.app.social, "zezima"), 301);
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 2, "an online friend has one");

    /* The friends chat (bit 2). */
    fx.app.host.client.draw_player_names = RS_CS2_DRAW_NAMES_CLAN;
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0, "chat members only: a friend outside the channel has none");
    fx.app.host.tables->friends_chat.in_channel = true;
    snprintf(fx.app.host.tables->friends_chat.members[0].name, sizeof(fx.app.host.tables->friends_chat.members[0].name), "%s",
        "Zezima");
    fx.app.host.tables->friends_chat.member_count = 1;
    build(&fx, player, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 2, "a member has one");

    /* The local player: bit 8 only. */
    fx.app.host.client.draw_player_names = RS_CS2_DRAW_NAMES_OTHERS;
    build(&fx, fx.local, &lift);
    (void)name_items(&fx, &count);
    TEST_ASSERT(count == 0, "the others' bit does not name the local player");
    fx.app.host.client.draw_player_names = RS_CS2_DRAW_NAMES_SELF;
    build(&fx, fx.local, &lift);
    name = name_items(&fx, &count);
    TEST_ASSERT(count == 2 && name && strcmp(name[1].text, "Me") == 0, "bit 8 does");
    fixture_free(&fx);
}

/* The line as it is drawn: each piece's black shadow, then itself. */
static int
speak(
    struct Fixture* fx,
    char const* text,
    int colour,
    int effect,
    int timer)
{
    struct WorldEntity_Player* const me = fx->local;
    struct AppOverhead over;

    OverlayStage_Reset(&fx->app.overlays);
    World_PlayerSetChat(
        fx->app.world, World_EntityPoolHead(&fx->app.world->entities.player), text, colour, effect);
    me->chat.timer = (int16_t)timer;
    over = app_overhead_of_player(me);
    app_overlay_build_chat(&fx->app, &over, &me->chat, SCENE_SPEECH_FONT);
    TEST_ASSERT(fx->app.overlays.world_count % 2 == 0, "each piece has its shadow");
    for( int i = 0; i < fx->app.overlays.world_count; i += 2 )
    {
        struct UITreeEntityOverlay const* under = &fx->app.overlays.world[i];

        TEST_ASSERT(
            under->color == 0xff000000u && under->y == under[1].y + 1 && under->x == under[1].x &&
                strcmp(under->text, under[1].text) == 0,
            "black, a pixel below");
    }
    return fx->app.overlays.world_count / 2;
}

/* What the chat packet's colour and effect make of a line over a head (deob
 * Statics.method6278). Until 2026-12-31 every line was drawn still. */
static void
test_a_line_with_an_effect(void)
{
    struct Fixture fx;
    struct ToriDraw_Font* font = calloc(1, sizeof(*font));
    struct GameProtoRevTable const* const osrs = GameProtoRev_Osrs(243);
    struct ToriRS_Network net = { .rev = osrs };
    struct VarPType types[2] = { { 0 }, { .clientcode = APP_VARP_CLIENTCODE_PLAIN_SPEECH } };
    struct UITreeEntityOverlay const* items;
    static uint8_t const k_pattern[] = { 1, 4 };
    int middle_x;
    int base_y;
    int moved = 0;

    fixture_init(&fx);
    assert(font);
    ToriDraw_FontInitCharcodeset(font);
    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        font->advance[i] = LETTER_WIDTH;
    for( int i = 0; i < 256; i++ )
        font->draw_width[i] = LETTER_WIDTH;
    font->advance[TORIDRAW_FONT_GLYPH_COUNT] = LETTER_WIDTH;
    font->line_height = 12;
    ToriDraw_SceneFontAdd(fx.app.scene, SCENE_SPEECH_FONT, font);
    fx.app.net = &net;
    (void)VarPManager_SetVarpTypes(&fx.app.varps, types, 2);
    fx.app.plain_speech_varp =
        VarPManager_FindClientcode(&fx.app.varps, APP_VARP_CLIENTCODE_PLAIN_SPEECH);
    TEST_ASSERT(fx.app.plain_speech_varp == 1, "the setting's varp is found by its clientcode");
    items = fx.app.overlays.world;

    TEST_ASSERT(speak(&fx, "Good day", 2, 0, 150) == 1, "a green line is one piece");
    TEST_ASSERT(items[1].color == 0xff00ff00u, "and green");
    middle_x = items[1].x;
    base_y = items[1].y;

    for( fx.app.world->cycle = 1000; fx.app.world->cycle < 1040; fx.app.world->cycle++ )
    {
        TEST_ASSERT(
            speak(&fx, "ab<lt> d", 0, RS_SPEECH_EFFECT_WAVE, 150) == 4,
            "a wave has its letters by themselves");
        for( int i = 0; i < 4; i++ )
        {
            int const letter = i < 3 ? i : 4;

            TEST_ASSERT(
                items[2 * i + 1].x ==
                    middle_x - 5 * LETTER_WIDTH / 2 + letter * LETTER_WIDTH + LETTER_WIDTH / 2,
                "each in its place");
            TEST_ASSERT(abs(items[2 * i + 1].y - base_y) <= 5, "five pixels up or down of it");
            moved |= items[2 * i + 1].y != base_y;
        }
        TEST_ASSERT(strcmp(items[5].text, "<lt>") == 0, "a '<' is one letter");
    }
    TEST_ASSERT(moved, "and it waves");

    TEST_ASSERT(
        speak(&fx, "scroll", 0, RS_SPEECH_EFFECT_SCROLL, 150) == 1, "a scroll is one piece");
    TEST_ASSERT(
        items[1].x - 6 * LETTER_WIDTH / 2 == middle_x + 50 && items[1].clip_x == middle_x - 50 &&
            items[1].clip_w == 100,
        "about to come in from the right of a window of 100 pixels");
    (void)speak(&fx, "scroll", 0, RS_SPEECH_EFFECT_SCROLL, 1);
    TEST_ASSERT(items[1].x + 6 * LETTER_WIDTH / 2 <= middle_x - 48, "and going out on the left");

    TEST_ASSERT(
        speak(&fx, "slide", 0, RS_SPEECH_EFFECT_SLIDE, 150) == 1 && items[1].y == base_y - 25 &&
            items[1].clip_y == base_y - 13 && items[1].clip_h == 18,
        "a slide comes from above");
    TEST_ASSERT(
        speak(&fx, "slide", 0, RS_SPEECH_EFFECT_SLIDE, 75) == 1 && items[1].y == base_y, "stands");

    (void)speak(&fx, "four", 14, 0, 150);
    TEST_ASSERT(
        fx.app.overlays.world_count == 2 && items[1].color == 0xffffff00u,
        "a pattern that did not come is yellow");
    World_PlayerSetChatPattern(
        fx.app.world, World_EntityPoolHead(&fx.app.world->entities.player), k_pattern, 2);
    {
        struct AppOverhead over = app_overhead_of_player(fx.local);

        OverlayStage_Reset(&fx.app.overlays);
        app_overlay_build_chat(&fx.app, &over, &fx.local->chat, SCENE_SPEECH_FONT);
        TEST_ASSERT(
            fx.app.overlays.world_count == 8 && items[1].color == items[3].color &&
                items[5].color == items[7].color && items[3].color != items[5].color &&
                items[1].y == base_y,
            "one of two colours: half the letters in each, standing still");
    }

    (void)VarPManager_SetVarpOptimistic(&fx.app.varps, 1, 1);
    TEST_ASSERT(
        speak(&fx, "plain", 1, RS_SPEECH_EFFECT_WAVE, 150) == 1 && items[1].color == 0xffffff00u &&
            items[1].y == base_y,
        "with \"Chat effects\" off a red wave is yellow and still");
    fx.app.net = NULL;
    fixture_free(&fx);
}

int
main(void)
{
    ToriMem_Init();
    g_failures = 0;
    test_a_hidden_player_keeps_only_its_bars();
    test_no_hint_arrow_over_a_hidden_player();
    test_who_has_a_name();
    test_the_name_lift();
    test_a_named_player_overhead();
    test_a_line_with_an_effect();
    if( g_failures )
    {
        fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    printf("player overheads tests passed\n");
    return 0;
}
