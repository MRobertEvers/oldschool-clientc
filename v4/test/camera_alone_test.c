/*
 * The camera without a game: `make -C v4 test-camera_alone`. The limits and the wheel; behind whom
 * it follows, and turned by a key and by the mouse; higher where the ground rises; the server's
 * jump, its way, its timed movements and the way back; the free camera; the shake; another map.
 */
#include "camera/camera.h"
#include "toridraw.h"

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

enum
{
    GROUND = -240, /* of Lumbridge's yard */
    MIDDLE = 50 * 128 + 64
};

/* As a revision may have them. */
static struct CameraRules const k_rules = {
    .pitch_flattest = 128,
    .pitch_steepest = 383,
    .pitch_distance = 3,
    .distance_scale_percent = 100,
    .rest_zoom = 600,
    .zoom_closest = 300,
    .zoom_furthest = 1200,
    .wheel_step = 60,
    .zooms_with_height = true,
};
static struct CameraFocus const k_focus = { MIDDLE, MIDDLE, GROUND };
static int g_cycle;

static struct WorldCameraLimits
get_limits(struct Camera const* c)
{
    return Camera_CalculateLimits(c, &k_rules, 256, 320, 334);
}

/* So many steps on flat ground, but for a hill of `rise` round the focus. */
static void
run_steps(
    struct Camera* c,
    int count,
    int rise)
{
    struct WorldCameraLimits const limits = get_limits(c);

    for( int i = 0; i < count; i++ )
    {
        g_cycle++;
        Camera_BeginStep(c);
        if( CamScript_HoldsEye(&c->server) )
        {
            struct CameraTarget target = Camera_FindScriptedEyeTarget(c, g_cycle);

            Camera_StepEyeTowardTarget(c, &target, GROUND);
            if( !Camera_StepTimedTurn(c, &limits, g_cycle) )
            {
                target = Camera_StepScriptedLookTarget(c, g_cycle);
                Camera_StepAnglesTowardTarget(c, &limits, &target, GROUND);
            }
        }
        else
        {
            struct ToriDraw_Position const point = CamScript_FreeCamera(&c->server)
                                                       ? Camera_StepFreeCamera(c, &k_focus)
                                                       : Camera_StepTowardFocus(c, &k_focus);

            Camera_StepBehindPoint(c, &limits, &point, rise);
        }
        Camera_EndStep(c);
    }
}

static bool
is_at(
    struct Camera const* c,
    struct ToriDraw_Position const* place)
{
    return c->eye.x == place->x && c->eye.y == place->y && c->eye.z == place->z;
}

static void
test_limits(void)
{
    struct Camera c;
    struct WorldCameraLimits limits;

    Camera_Reset(&c, &k_rules);
    CHECK(c.zoom == 600 && c.player.pitch == 128 && c.steady.near_plane_z == 50);
    limits = get_limits(&c);
    CHECK(limits.pitch_flattest == 128 && limits.pitch_steepest == 383 && limits.rest_zoom == 600);
    /* From 334 pixels of height on it goes from `near` to `far`, over 100 of them. */
    CHECK(limits.viewport_zoom_256 == 256);
    CHECK(Camera_CalculateLimits(&c, &k_rules, 256, 320, 384).viewport_zoom_256 == 288);
    CHECK(Camera_CalculateLimits(&c, &k_rules, 256, 320, 1000).viewport_zoom_256 == 320);
    CamScript_SetUnlock(&c.server, 1);
    limits = get_limits(&c);
    CHECK(limits.pitch_flattest == 0 && limits.pitch_steepest == 520);
    Camera_ZoomByNotches(&c, &k_rules, 2);
    CHECK(c.zoom == 480);
    Camera_ZoomByNotches(&c, &k_rules, 20);
    CHECK(c.zoom == 300);
    Camera_ZoomByNotches(&c, &k_rules, -20);
    CHECK(c.zoom == 1200 && Camera_ClampZoom(&k_rules, 700) == 700);
}

static void
test_player(void)
{
    struct Camera c;
    struct WorldCameraLimits limits;
    int level_y;

    Camera_Reset(&c, &k_rules);
    limits = get_limits(&c);
    run_steps(&c, 1, 0);
    /* 128 * 3 + 600 back, over the head: south of the focus, looking north. */
    CHECK(c.eye.x == MIDDLE && c.eye.z == MIDDLE - 909 && c.eye.y == GROUND - 58 - 376);
    CHECK(c.steady.pitch == 128 && c.steady.yaw == 0);

    /* A focus that goes: a sixteenth of the way in a step. Far away: at once. */
    c.player.anchor_x -= 320.0f;
    CHECK(Camera_StepTowardFocus(&c, &k_focus).x == MIDDLE - 300);
    c.player.anchor_x -= 201.0f;
    CHECK(Camera_StepTowardFocus(&c, &k_focus).x == MIDDLE);

    /* The key turns it faster and faster, and lets it run out. */
    c.keys.right = true;
    run_steps(&c, 1, 0);
    CHECK(c.steady.yaw == 6);
    run_steps(&c, 1, 0);
    CHECK(c.steady.yaw == 15);
    c.keys.right = false;
    run_steps(&c, 20, 0);
    CHECK(c.steady.yaw == 22);
    Camera_TurnByDrag(&c, &limits, 22, 1000);
    run_steps(&c, 1, 0);
    CHECK(c.steady.yaw == 0 && c.steady.pitch == 383);

    /* A hill near by lifts it, and slower down again. */
    Camera_SetPlayerAngles(&c, 128, 2048 + 512);
    run_steps(&c, 1, 0);
    CHECK(c.steady.yaw == 512 && c.steady.pitch == 128 && c.eye.x == MIDDLE + 909);
    level_y = c.eye.y;
    run_steps(&c, 200, 400);
    CHECK(c.steady.pitch > 280 && c.steady.pitch <= 300 && c.eye.y < level_y);
    run_steps(&c, 1000, 0);
    CHECK(c.steady.pitch < 140);

    /* The map's corner has gone 8 tiles east and 16 south. */
    Camera_ShiftToMap(&c, 8, -16);
    CHECK(c.eye.z == MIDDLE + 2048 && (int)c.player.anchor_x == MIDDLE - 1024);
}

static void
test_server(void)
{
    struct Camera c;
    struct WorldCameraLimits limits;
    struct ToriDraw_Position behind;
    int x;

    Camera_Reset(&c, &k_rules);
    limits = get_limits(&c);
    run_steps(&c, 1, 0);
    behind = c.eye;

    /* Flat 20 and a tenth of what is left: the way from tile 50 to 60. */
    c.eye.x = MIDDLE;
    CHECK(!CamScript_MoveTo(&c.server, 60, 40, 700, 20, 99));
    CamScript_LookAt(&c.server, 60, 60, 0, 1, 100);
    run_steps(&c, 1, 0);
    CHECK(c.eye.x == MIDDLE + 20 + 1280 * 99 / 1000);
    run_steps(&c, 200, 0);
    CHECK(c.eye.x == MIDDLE + 1280 && c.eye.y == GROUND - 700 && c.eye.z == 40 * 128 + 64);
    CHECK(c.steady.yaw == 0 && c.steady.pitch == 128);
    /* At once, and west; 45 degrees down. */
    Camera_LookAtPoint(&c, &limits, c.eye.x - 1000, c.eye.y + 1000, c.eye.z);
    CHECK(c.steady.yaw == 512 && c.steady.pitch == 256);
    /* Straight down is steeper than it may look, and up is flatter. */
    Camera_LookAtPoint(&c, &limits, c.eye.x, c.eye.y + 1000, c.eye.z);
    CHECK(c.steady.pitch == 383);
    CamScript_LookAt(&c.server, 60, 60, 3000, 1, 100);
    run_steps(&c, 400, 0);
    CHECK(c.steady.pitch == 128 && c.steady.yaw == 0);
    Camera_LookAtPoint(&c, &limits, c.eye.x - 1000, c.eye.y + 1000, c.eye.z);

    /* In 40 steps, straight: half way at half time. */
    x = c.eye.x;
    CamScript_MoveCycles(
        &c.server, x, c.eye.z, -900, x - 1280, c.eye.z, -1000, true, g_cycle, 40, 0);
    Camera_StartTimedTurn(
        &c,
        &limits,
        &(struct CameraTimedTurn){ .x = c.eye.x,
                                   .y = c.eye.y + 500,
                                   .z = c.eye.z + 500,
                                   .start_cycle = g_cycle,
                                   .duration = 40 });
    run_steps(&c, 20, 0);
    CHECK(c.eye.x == x - 640 && c.eye.y == -950 && c.steady.yaw == 256);
    run_steps(&c, 20, 0);
    CHECK(c.eye.x == x - 1280 && c.eye.y == -1000 && c.steady.yaw == 0 && c.steady.pitch == 255);

    /* CAM_SMOOTHRESET: on its way back it is the server's still. */
    CHECK(CamScript_SmoothReset(&c.server));
    run_steps(&c, 1, 0);
    CHECK(CamScript_IsScripted(&c.server) && !is_at(&c, &behind));
    run_steps(&c, 300, 0);
    CHECK(!CamScript_IsScripted(&c.server) && is_at(&c, &behind));
}

static void
test_free_camera(void)
{
    struct Camera c;

    Camera_Reset(&c, &k_rules);
    run_steps(&c, 1, 0);
    CamScript_SetMode(&c.server, 1);
    CamScript_OculusKeys(&c.server, 1, 0, 0, 0, 0, 0, 0); /* W */
    run_steps(&c, 30, 0);
    CHECK((int)c.player.anchor_x == MIDDLE && (int)c.player.anchor_z > MIDDLE + 128);
    CamScript_OculusKeys(&c.server, 0, 0, 0, 0, 0, 0, 0);
    CamScript_OculusSync(&c.server, 1);
    run_steps(&c, 60, 0);
    CamScript_OculusSync(&c.server, 2);
    run_steps(&c, 1, 0);
    CHECK((int)c.player.anchor_z == MIDDLE);
}

static void
test_shake(void)
{
    struct Camera c;
    struct WorldCameraLimits limits;
    struct WorldPictureCamera picture;
    struct ToriDraw_Position behind;
    bool shakes = false;

    Camera_Reset(&c, &k_rules);
    limits = get_limits(&c);
    run_steps(&c, 1, 0);
    behind = c.eye;
    picture = Camera_MakePictureCamera(&c, &limits);
    CHECK(memcmp(&picture.pos, &behind, sizeof(behind)) == 0);
    CamScript_Shake(&c.server, 0, 0, 40, 50);
    for( int i = 0; i < 20; i++ )
    {
        run_steps(&c, 1, 0);
        picture = Camera_MakePictureCamera(&c, &limits);
        shakes |= picture.pos.x != behind.x;
        CHECK(abs(picture.pos.x - behind.x) <= 40 && picture.pos.z == behind.z);
        CHECK(is_at(&c, &behind));
    }
    CHECK(shakes);
    /* One of the pitch: the eye is raised so far that it cannot dip into the ground. */
    CamScript_Shake(&c.server, 4, 0, 50, 50);
    run_steps(&c, 1, 0);
    CHECK(c.steady.pitch == 178 && c.eye.y < behind.y);
}

int
main(void)
{
    ToriDraw_Init();
    test_limits();
    test_player();
    test_server();
    test_free_camera();
    test_shake();
    printf("camera_alone: ok\n");
    return 0;
}
