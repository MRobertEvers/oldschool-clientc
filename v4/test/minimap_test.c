/*
 * The round map: `make -C v4 test-minimap`. The whole game, with nobody to serve it, is given maps
 * of real places.
 *     The picture, made by the Task in pieces, is v3's (render/minimap_bake.h, in one go), on every
 *     floor. Until it is whole the old one is shown, in its right place.
 *     A door goes, another comes: the picture is the one that v3 would make anew.
 *     With nothing new nothing is made: no Task, no pixel.
 *     The flag, MINIMAP_TOGGLE, the marks. The camera's and the menu's packets are all taken.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/revpacket.h"
#include "platform/platform_x_io.h"
#include "playerdata/menu_options.h"
#include "render/minimap_bake.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_sprite.h"
#include "ui/uitree_emit.h"
#include "world/game_world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define SIDE 104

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
    char const* name;
    int x;
    int z;
} const k_places[] = {
    { "lumbridge",  3222, 3218 }, /* a castle of four floors */
    { "port_sarim", 3040, 3200 }, /* piers and ships: bridges */
    { "al_kharid",  3293, 3180 },
    { "varrock",    3212, 3424 },
};
enum
{
    PLACES = (int)(sizeof(k_places) / sizeof(k_places[0]))
};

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

static IoServer g_serves = serve;

static struct GameHost g_host = { .now_us = now_us };

/* One piece of each Task a frame. */
static void
frame(struct GameCore* core)
{
    uint64_t const began = now_us(NULL);

    run_step(core, began, began + 1);
    end_frame(core, now_us(NULL) + 1);
}

static void
settle(struct GameCore* core)
{
    do
    {
        uint64_t const began = now_us(NULL);

        run_step(core, began, began + 1);
        end_frame(core, now_us(NULL) + 1000000);
    } while( GameCoreScheduler_CountTasks(core->scheduler) > 0 );
}

static void
want(
    struct GameCore* core,
    int x,
    int z)
{
    struct WorldAsk ask = { .view = WORLDVIEW_ROOT };
    int squares[32];
    int count = 0;

    for( int sx = (x - SIDE / 2) >> 6; sx <= (x + SIDE / 2) >> 6; sx++ )
        for( int sz = (z - SIDE / 2) >> 6; sz <= (z + SIDE / 2) >> 6; sz++ )
        {
            squares[count * 2] = sx;
            squares[count++ * 2 + 1] = sz;
        }
    WorldAsk_Centre(&ask, x >> 3, z >> 3, SIDE, squares, count, NULL);
    GameCore_RequestMap(core, &ask);
}

/* ---- the picture ---- */

static struct ToriDraw_Sprite const*
shown(struct GameCore* core)
{
    return core->minimap.image_sprite
               ? Scene_GetAsset(core->scene, core->minimap.image_sprite)->sprite.frames[0]
               : NULL;
}

/* As v3 makes it. The caller frees it. */
static uint32_t*
of_v3(
    struct GameCore* core,
    int level)
{
    struct World* const w = core->world->root;
    int width;
    int height;
    uint32_t* const pixels = minimap_bake_argb(w->minimap, level, w->tile_flags, &width, &height);

    for( int i = 0; i < w->mapscene_count; i++ )
    {
        struct World_MapSceneIcon const* const icon = &w->mapscenes[i];
        struct ToriDraw_Sprite const* drawing;

        if( icon->mapscene < 0 || icon->mapscene >= core->minimap.loc_sprite_count ||
            !minimap_mapscene_draws_at_level(
                w->tile_flags,
                w->_scene_size,
                w->minimap->levels,
                level,
                icon->level,
                icon->x,
                icon->z) )
            continue;
        drawing = core->minimap.loc_sprites[icon->mapscene];
        minimap_plot_mapscene(
            pixels,
            width,
            height,
            drawing->pixels_argb,
            drawing->width,
            drawing->height,
            drawing->crop_x,
            drawing->crop_y,
            icon->x,
            icon->z,
            w->minimap->height,
            icon->width,
            icon->length);
    }
    return pixels;
}

static bool
is_v3s(
    struct GameCore* core,
    uint32_t const* pixels,
    int level)
{
    uint32_t* const v3 = of_v3(core, level);
    size_t const count = (size_t)core->world->root->minimap->width * 4 *
                         (size_t)core->world->root->minimap->height * 4;
    bool const same = memcmp(pixels, v3, count * sizeof(*v3)) == 0;
    bool seen = false;

    for( size_t i = 0; i < count; i++ )
        seen |= v3[i] != 0xff000000u;
    CHECK(seen || level > 0); /* a black one would prove nothing */
    TORIDRAW_FREE(v3);
    return same;
}

static void
draw_things(
    struct GameCore* core,
    struct MiniMapGround const* ground)
{
    struct World const* const root = core->world->root;

    for( int i = 0; i < root->mapscene_count; i++ )
    {
        struct World_MapSceneIcon const* const it = &root->mapscenes[i];

        MiniMap_DrawLoc(
            &core->minimap,
            ground,
            &(struct MiniMapLoc){ it->mapscene, it->x, it->z, it->level, it->width, it->length },
            true);
    }
}

static void
test_place(
    struct GameCore* core,
    int which)
{
    struct ToriDraw_Sprite const* const before = shown(core);
    struct World const* const root = core->world->root;
    int const was_x = root->_base_tile_x;
    int const was_z = root->_base_tile_z;
    struct MiniMapGround ground;
    uint64_t longest = 0;
    uint64_t whole = 0;
    int pieces = 0;
    int old_frames = 0;

    want(core, k_places[which].x, k_places[which].z);
    while( !core->map_tasks[WORLDVIEW_ROOT] ||
           GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT) )
        frame(core);
    /* It is in; its picture comes. */
    CHECK(core->minimap_task);
    while( core->minimap_task && shown(core) == before )
    {
        CHECK(
            !before ||
            (core->minimap.image_pixels == before->pixels_argb && core->minimap.image_is_outdated));
        CHECK(
            !before || (core->minimap.image_tile_x == was_x - root->_base_tile_x &&
                        core->minimap.image_tile_z == was_z - root->_base_tile_z));
        old_frames++;
        frame(core);
    }
    settle(core);
    CHECK(
        shown(core) && shown(core) != before && !core->minimap.image_is_outdated &&
        core->minimap.image_tile_x == 0);
    CHECK(is_v3s(core, shown(core)->pixels_argb, 0));
    CHECK(old_frames >= 1);

    /* The other floors, and what a piece takes. */
    ground = (struct MiniMapGround){ root->minimap, root->tile_flags, root->_scene_size };
    for( int level = 3; level >= 0; level-- )
    {
        struct MiniMapRequest asked;

        MiniMap_BeginImage(&core->minimap, &ground, level);
        while( !core->minimap.new_is_complete )
        {
            uint64_t const from = now_us(NULL);

            CHECK(MiniMap_NextRequest(&core->minimap, &asked));
            if( asked.kind == MINIMAP_DRAW_COLUMNS )
                MiniMap_DrawColumns(&core->minimap, &ground);
            else
            {
                CHECK(asked.kind == MINIMAP_DRAW_LOCS);
                draw_things(core, &ground);
                MiniMap_FinishImage(&core->minimap);
            }
            pieces++;
            whole += now_us(NULL) - from;
            if( now_us(NULL) - from > longest )
                longest = now_us(NULL) - from;
        }
        CHECK(is_v3s(core, core->minimap.new_pixels, level));
    }
    TORIDRAW_FREE(core->minimap.new_pixels);
    core->minimap.new_pixels = NULL;
    core->minimap.new_is_complete = false;
    printf(
        "ok   %-10s v3's picture on 4 floors, %d things, %d icons; the old one for %d frames; %.0f "
        "us in %d pieces, the longest %.0f us\n",
        k_places[which].name,
        root->mapscene_count,
        core->minimap.icon_count,
        old_frames,
        (double)whole / 4,
        pieces / 4,
        (double)longest);
}

/* Some doors and walls of the map go, others come: v3's rule for each, drawn tile by tile. */
static void
test_doors(struct GameCore* core)
{
    struct World* const root = core->world->root;
    struct World_EntityPool* const locs = &root->entities.scenery;
    uint32_t const* const pixels = shown(core)->pixels_argb;
    int size = (int)((size_t)root->minimap->width * 4 * (size_t)root->minimap->height * 4);
    uint32_t* const first = of_v3(core, 0);
    struct WorldEntity_Scenery walls[60];
    int count = 0;
    int changed = 0;
    int differ = 0;
    uint64_t took = 0;

    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL && count < 60;
         i = World_EntityPoolNext(locs, i) )
    {
        walls[count] = *(struct WorldEntity_Scenery const*)World_EntityPoolGet(locs, i);
        count += walls[count].shape <= 3 && walls[count].grid_position.level == 0;
    }
    for( int i = 0; i < count; i++ )
    {
        struct WorldEntity_Scenery const loc = walls[i];
        struct GameWorldTile const at = { WORLDVIEW_ROOT,
                                          root->_base_tile_x + loc.grid_position.x,
                                          root->_base_tile_z + loc.grid_position.z,
                                          loc.grid_position.level };
        static char const no_text[5][32];
        uint64_t const from = now_us(NULL);

        /* Every other one is gone, the rest turn as a door does. */
        GameCore_PlaceLoc(
            core, at, changed % 2 ? -1 : loc.loc_id, loc.shape, (loc.angle + 1) & 3, 0x1f, no_text);
        took += now_us(NULL) - from;
        CHECK(
            shown(core)->pixels_argb == pixels &&
            core->minimap_task == NULL); /* in the picture that is shown */
        changed++;
        CHECK(is_v3s(core, pixels, 0));
    }
    for( int i = 0; i < size; i++ )
        differ += first[i] != pixels[i];
    CHECK(changed == 60 && differ > 100);
    TORIDRAW_FREE(first);
    settle(core);
    printf(
        "ok   60 walls changed, %d pixels with them; %.0f us each, with all else that a loc's "
        "change is\n",
        differ,
        (double)took / changed);
}

static void
test_idle(struct GameCore* core)
{
    struct ToriDraw_Sprite const* const picture = shown(core);
    uint32_t* const pixels = of_v3(core, 0);
    int const width = picture->width;

    settle(core);
    for( int i = 0; i < 50; i++ )
    {
        frame(core);
        CHECK(
            GameCoreScheduler_CountTasks(core->scheduler) == 0 && !core->minimap_task &&
            !core->minimap.new_pixels);
    }
    CHECK(
        shown(core) == picture &&
        memcmp(picture->pixels_argb, pixels, (size_t)width * (size_t)picture->height * 4) == 0);
    TORIDRAW_FREE(pixels);
    printf("ok   50 frames with nothing new: no Task, and the same picture\n");
}

/* ---- what the server says ---- */

static void
take(
    struct GameCore* core,
    struct RevPacket packet)
{
    CHECK(GameCore_HandleCameraPacket(core, &packet));
}

static void
test_packets(struct GameCore* core)
{
    static enum GameProtoPktName const plain[] = {
        PKT_NAME_CAM_LOOKAT,        PKT_NAME_CAM_MOVETO,
        PKT_NAME_CAM_SHAKE,         PKT_NAME_CAM_UNLOCK,
        PKT_NAME_CAM_TARGET,        PKT_NAME_CAM_MOVETO_CYCLES,
        PKT_NAME_CAM_MOVETO_ARC,    PKT_NAME_CAM_ROTATETO_COORDINATE,
        PKT_NAME_CAM_ROTATEBY,      PKT_NAME_CAM_ROTATETO,
        PKT_NAME_CAM_LOOKAT_CYCLES, PKT_NAME_CAM_SMOOTHRESET,
        PKT_NAME_CAM_MODE,          PKT_NAME_OCULUS_SYNC,
        PKT_NAME_CAM_RESET,         PKT_NAME_RESET_INTERACTION_MODE,
    };
    int const x = core->world->root->_base_tile_x;
    int const z = core->world->root->_base_tile_z;

    for( size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++ )
        take(core, (struct RevPacket){ .packet_type = plain[i] });
    CHECK(!CamScript_IsScripted(&core->camera.server));
    CHECK(!GameCore_HandleCameraPacket(
        core, &(struct RevPacket){ .packet_type = PKT_NAME_VARP_SMALL }));

    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_MOVETO,
            ._cam_moveto = { .local_x = x + 50,
                            .local_z = z + 40,
                            .height = 700,
                            .rate2 = 100,
                            .absolute = 1 }
    });
    CHECK(CamScript_IsScripted(&core->camera.server));
    CHECK(core->camera.eye.x == 50 * 128 + 64 && core->camera.eye.z == 40 * 128 + 64);
    CHECK(
        core->camera.eye.y ==
        World_HeightAt(core->world->root, 50 * 128 + 64, 40 * 128 + 64, 0) - 700);
    take(core, (struct RevPacket){ .packet_type = PKT_NAME_CAM_RESET });

    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_UNSET_MAP_FLAG,
            ._set_map_flag = { .x = x + 60, .z = z + 50, .absolute = 1 }
    });
    CHECK(core->minimap.view.flag_tile_x == 60 && core->minimap.view.flag_tile_z == 50);
    GameCore_MoveMiniMapToMap(core, 8, -16);
    CHECK(core->minimap.view.flag_tile_x == 52 && core->minimap.view.flag_tile_z == 66);
    take(
        core,
        (struct RevPacket){ .packet_type = PKT_NAME_UNSET_MAP_FLAG,
                            ._set_map_flag = { .clear = 1 } });
    CHECK(!MinimapView_HasFlag(&core->minimap.view));

    for( int state = 0; state < 6; state++ )
    {
        take(
            core,
            (struct RevPacket){ .packet_type = PKT_NAME_MINIMAP_TOGGLE,
                                ._minimap_toggle = { state } });
        CHECK(MiniMap_IsMapVisible(&core->minimap) == (state != 2 && state != 5));
        CHECK(MiniMap_IsCompassVisible(&core->minimap) == (state < 3));
    }
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_HINT_ARROW, ._hint_arrow = { .type = 1, .id = 77 }
    });
    CHECK(core->overlays.hint.type == RS_HINT_ARROW_NPC && core->overlays.hint.target == 77);
    take(
        core,
        (struct RevPacket){ .packet_type = PKT_NAME_HINT_ARROW, ._hint_arrow = { .type = 255 } });
    CHECK(core->overlays.hint.type == 0);

    take(core, (struct RevPacket){ .packet_type = PKT_NAME_HIDENPCOPS, ._hide_ops = { 1 } });
    take(core, (struct RevPacket){ .packet_type = PKT_NAME_HIDELOCOPS, ._hide_ops = { 1 } });
    take(core, (struct RevPacket){ .packet_type = PKT_NAME_HIDELOCOPS, ._hide_ops = { 0 } });
    take(core, (struct RevPacket){ .packet_type = PKT_NAME_HIDEOBJOPS, ._hide_ops = { 1 } });
    CHECK(
        PlayerData_AreOptionsHidden(core->player_data, OPTIONS_OF_NPCS) &&
        !PlayerData_AreOptionsHidden(core->player_data, OPTIONS_OF_LOCS) &&
        PlayerData_AreOptionsHidden(core->player_data, OPTIONS_OF_ITEMS));
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_SET_INTERACTION_MODE, ._interaction_mode = { 0, 2, 0 }
    });
    CHECK(PlayerData_GetInteractionModes(core->player_data, WORLDVIEW_ROOT).tile == 2);
    CHECK(PlayerData_GetInteractionModes(core->player_data, WORLDVIEW_ROOT).entity == 0);
    CHECK(PlayerData_GetInteractionModes(core->player_data, 1).tile == 1);
    printf("ok   the camera's packets, the map's, the hint arrow's and the menu's are taken\n");
}

/* ---- the camera: the player's, the server's, and back ---- */

/* So many steps of 20 ms, following somebody who stands in the middle of the map. */
static void
steps(
    struct GameCore* core,
    int count)
{
    struct World* const map = core->world->root;
    struct CameraFocus const focus = { 6464, 6464, World_HeightAt(map, 6464, 6464, 0) };
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);

    for( int i = 0; i < count; i++ )
    {
        map->cycle++;
        GameCamera_Step(&core->camera, &limits, map, 0, &focus);
    }
}

static int
ground_of(
    struct GameCore* core,
    int x,
    int z)
{
    return World_HeightAt(core->world->root, x * 128 + 64, z * 128 + 64, 0);
}

static void
test_camera(struct GameCore* core)
{
    struct Camera* const camera = &core->camera;
    int const x = core->world->root->_base_tile_x;
    int const z = core->world->root->_base_tile_z;
    struct ToriDraw_Position rest;
    struct Camera moved;
    bool shakes = false;

    /* Behind him, whom it looks at: the way from the eye along the yaw meets him. */
    GameCore_ResetCamera(core);
    camera->player.yaw = 512;
    steps(core, 300);
    CHECK(camera->eye.z == 6464 && camera->eye.x > 6464 && camera->steady.yaw == 512);
    CHECK(!CamScript_IsScripted(&camera->server));
    rest = camera->eye;
    steps(core, 1);
    CHECK(memcmp(&camera->eye, &rest, sizeof(rest)) == 0);

    /* At once: there; and looking north, from the south. */
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_MOVETO,
            ._cam_moveto = { .local_x = x + 50,
                            .local_z = z + 40,
                            .height = 600,
                            .rate = 1,
                            .rate2 = 100,
                            .absolute = 1 }
    });
    CHECK(camera->eye.x == 50 * 128 + 64 && camera->eye.z == 40 * 128 + 64);
    CHECK(camera->eye.y == ground_of(core, 50, 40) - 600);
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_LOOKAT,
            ._cam_lookat = {
                            .local_x = x + 50, .local_z = z + 60, .rate = 1, .rate2 = 100, .absolute = 1 }
    });
    CHECK(camera->steady.yaw == 0 && CamScript_IsScripted(&camera->server));

    /* In so many cycles: half way at half time, and there at the end; and turned. */
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_MOVETO_CYCLES,
            ._cam_moveto_cycles = { .x = x + 60,
                                   .z = z + 40,
                                   .height = 700,
                                   .cycles = 50,
                                   .absolute = 1,
                                   .ignore_terrain = 1 }
    });
    steps(core, 25);
    CHECK(camera->eye.x == 55 * 128 + 64);
    steps(core, 26);
    CHECK(camera->eye.x == 60 * 128 + 64 && camera->eye.y == ground_of(core, 60, 40) - 700);
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_ROTATETO_COORDINATE,
            ._cam_rotateto_coordinate = {
                                         .x = x + 50, .z = z + 40, .height = 100, .cycles = 30, .absolute = 1 }
    });
    steps(core, 31);
    CHECK(camera->steady.yaw == 511); /* west, as v3 rounds */
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_ROTATEBY, ._cam_rotate = { .yaw = -100, .cycles = 10 }
    });
    steps(core, 11);
    CHECK(camera->steady.yaw == 411);
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_ROTATETO,
            ._cam_rotate = { .yaw = 2000, .pitch = -1, .cycles = 10 }
    });
    steps(core, 11);
    CHECK(camera->steady.yaw == 2000);

    /* The map moves under it: the same place, counted from another corner. */
    moved = *camera;
    Camera_ShiftToMap(camera, 8, -16);
    CHECK(camera->eye.x == moved.eye.x - 1024 && camera->eye.z == moved.eye.z + 2048);
    *camera = moved;

    /* CAM_SMOOTHRESET walks back to him; CAM_RESET is there at once. */
    take(core, (struct RevPacket){ .packet_type = PKT_NAME_CAM_SMOOTHRESET });
    steps(core, 1);
    CHECK(memcmp(&camera->eye, &rest, sizeof(rest)) != 0);
    for( int i = 0; i < 500 && CamScript_IsScripted(&camera->server); i++ )
        steps(core, 1);
    CHECK(memcmp(&camera->eye, &rest, sizeof(rest)) == 0 && camera->steady.yaw == 512);
    CHECK(!CamScript_IsScripted(&camera->server));
    *camera = moved;
    take(core, (struct RevPacket){ .packet_type = PKT_NAME_CAM_RESET });
    steps(core, 1);
    CHECK(memcmp(&camera->eye, &rest, sizeof(rest)) == 0 && camera->steady.yaw == 512);

    /* A shake moves the picture, and not the camera. */
    take(
        core,
        (struct RevPacket){ .packet_type = PKT_NAME_CAM_SHAKE, ._cam_shake = { .amplitude = 40 } });
    for( int i = 0; i < 15; i++ )
    {
        steps(core, 1);
        shakes = shakes || GameCore_GetPictureCamera(core).pos.x != camera->eye.x;
    }
    CHECK(shakes && memcmp(&camera->eye, &rest, sizeof(rest)) == 0);

    /* Another map: neither the place the server has given the camera is one of it, nor the
     * shake. */
    take(
        core,
        (struct RevPacket){
            .packet_type = PKT_NAME_CAM_MOVETO,
            ._cam_moveto = {
                            .local_x = x + 50, .local_z = z + 40, .height = 600, .absolute = 1 }
    });
    CHECK(CamScript_IsScripted(&camera->server) && CamScript_ShakeOn(&camera->server, 0));
    {
        struct WorldAsk again = { 0 };

        WorldAsk_Again(&again, GameWorld_GetCurrentMap(core->world, WORLDVIEW_ROOT));
        GameCore_RequestMap(core, &again);
    }
    CHECK(!CamScript_IsScripted(&camera->server) && !CamScript_ShakeOn(&camera->server, 0));
    settle(core);
    printf("ok   the camera: behind him, where the server wants it, back again, and a shake\n");
}

/* ---- the marks ---- */

static void
test_marks(void)
{
    static struct MiniMapDot const mark = { .sprite = 5, .width = 4, .height = 5 };
    static struct MiniMapDot const edge = { .sprite = 6, .width = 10, .height = 10 };
    struct MiniMap m = { 0 };
    struct UITreeEmitDesc entry = { .kind = UITREE_EMIT_MINIMAP, .w = 150, .h = 150 };

    MiniMap_Reset(&m);
    MiniMap_BeginDots(&m, 6464, 6464, 0);
    MiniMap_AddDot(&m, 6464 + 10 * 128, 6464, &mark); /* east is right, 4 pixels a tile */
    MiniMap_AddDot(&m, 6464, 6464 + 10 * 128, &mark); /* north is up */
    MiniMap_AddDot(&m, 6464 + 21 * 128, 6464, &mark); /* beyond the rim */
    CHECK(m.dots.count == 2);
    CHECK(m.dots.dots[0].dx > 30 && abs(m.dots.dots[0].dy) < 6);
    CHECK(m.dots.dots[1].dy < -30 && abs(m.dots.dots[1].dx) < 6);
    MiniMap_AddHintArrow(&m, 6464 + 10 * 128, 6464, &mark, &edge, 150);
    CHECK(m.dots.count == 3 && m.dots.dots[2].scene_id == 5);
    MiniMap_AddHintArrow(&m, 6464 + 40 * 128, 6464, &mark, &edge, 150);
    CHECK(m.dots.count == 4 && m.dots.dots[3].scene_id == 6 && m.dots.dots[3].rotate == 512);
    MiniMap_AddHintArrow(&m, 6464 + 400 * 128, 6464, &mark, &edge, 150);
    CHECK(m.dots.count == 4);
    MiniMap_AddPlayerDot(&m);

    /* Nothing is shown before there is a picture, but the entry is there. */
    MiniMap_FillDrawEntry(&m, &entry);
    CHECK(entry.scene_id == 0 && entry.minimap_dot_count == 5 && entry.minimap_dots == m.dots.dots);
    MiniMap_Free(&m);
    printf("ok   marks: right, up, at the rim, and none beyond\n");
}

int
main(void)
{
    struct GameConfig config = { .canvas_width = 765, .canvas_height = 503 };
    struct Revision* revision;
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct GameCore* core;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    test_marks();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("minimap: FAIL, there is no cache.osrs243: no picture was compared\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    revision = load_revision(MANIFEST);
    config.revision = revision;
    core = GameCore_New(&config, &g_host);
    while( core->starting )
    {
        run_frame(core, now_us(NULL), now_us(NULL) + 1000000);
    }
    CHECK(core->minimap.loc_sprite_count > 50);
    for( int slot = 0; slot < STATIC_SPRITE_COUNT; slot++ )
        CHECK(
            (GameCore_GetClientSprite(core, slot) > 0) ==
            (slot != STATIC_SPRITE_MAPFUNCTION && slot != STATIC_SPRITE_HEADICONS &&
             slot != STATIC_SPRITE_HITMARKS)); /* of 2004's caches alone */
    for( int i = 0; i < PLACES; i++ )
        test_place(core, i);
    test_idle(core);
    test_doors(core);
    test_packets(core);
    test_camera(core);
    GameCore_ResetMiniMap(core);
    CHECK(!core->minimap.sprite_to_free && !core->minimap.icon_count);
    CHECK(!shown(core) && !core->minimap.image_pixels && !MinimapView_HasFlag(&core->minimap.view));
    free_game(core);
    Revision_Free(revision);
    PlatformX_IO_Free(g_px);
    printf("minimap: ok\n");
    return 0;
}
