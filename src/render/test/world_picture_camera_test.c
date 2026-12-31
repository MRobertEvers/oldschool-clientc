/*
 * The camera a picture is drawn with: a view's still camera moved by the
 * CAM_SHAKE roll, and the still camera left where it was.
 *
 * Run: make -C src test-world-picture-camera
 */

#include "render/cam_script.h"
#include "render/world_camera_orbit.h"
#include "render/world_picture_camera.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static struct WorldCameraLimits const g_limits = { .pitch_flattest = 128, .pitch_steepest = 383 };

/* Everything set, so a copy that forgets a field shows. */
static void
still_camera(
    struct ToriDraw_Camera* camera,
    struct ToriDraw_Position* pos)
{
    memset(camera, 0x5a, sizeof(*camera));
    memset(pos, 0x3c, sizeof(*pos));
    camera->yaw = 2040;
    camera->pitch = 200;
    pos->x = 6976;
    pos->y = -808;
    pos->z = 5072;
}

static void
test_no_shake_is_the_still_camera(void)
{
    static struct CamScript cam;
    struct ToriDraw_Camera still;
    struct ToriDraw_Position still_pos;
    struct WorldPictureCamera picture;
    int next;

    srand(7);
    next = rand();
    srand(7);

    memset(&cam, 0, sizeof(cam));
    still_camera(&still, &still_pos);
    CamScript_RollShake(&cam);
    WorldPictureCamera_Make(&picture, &still, &still_pos, &cam, &g_limits);
    TEST_ASSERT(memcmp(&picture.camera, &still, sizeof(still)) == 0, "no shake: the camera, byte for byte");
    TEST_ASSERT(memcmp(&picture.pos, &still_pos, sizeof(still_pos)) == 0, "no shake: the eye, byte for byte");
    TEST_ASSERT(rand() == next, "no shake: no number is drawn from rand()");
}

/* The roll adds a fraction of a unit to the sine, spread or none, and truncates
 * the sum toward zero (class71.java:60). */
static int
by_the_sine(
    int moved,
    double sine)
{
    return moved - sine > -1.0 && moved - sine < 2.0;
}

/* A shake of known amplitude, no random spread, for many frames: every axis of
 * the picture's camera stands where the sine says, the still one never moves. */
static void
test_a_known_shake_moves_the_picture_only(void)
{
    static struct CamScript cam;
    struct ToriDraw_Camera still, still_was;
    struct ToriDraw_Position still_pos, still_pos_was;
    int const amplitude[5] = { 100, 40, 70, 30, 20 };
    int moved[5] = { 0 };

    memset(&cam, 0, sizeof(cam));
    still_camera(&still, &still_pos);
    still_was = still;
    still_pos_was = still_pos;
    for( int axis = 0; axis < 5; axis++ )
        CamScript_Shake(&cam, axis, 0, amplitude[axis], 25);
    for( int frame = 0; frame < 200; frame++ )
    {
        struct WorldPictureCamera picture;
        struct WorldPictureCamera again;
        double by[5];

        CamScript_ShakeAdvance(&cam);
        CamScript_RollShake(&cam);
        WorldPictureCamera_Make(&picture, &still, &still_pos, &cam, &g_limits);
        WorldPictureCamera_Make(&again, &still, &still_pos, &cam, &g_limits);
        TEST_ASSERT(memcmp(&picture, &again, sizeof(picture)) == 0, "one roll is one camera, however often asked");
        for( int axis = 0; axis < 5; axis++ )
        {
            by[axis] = sin((frame + 1) * 0.25) * amplitude[axis];
            moved[axis] += fabs(by[axis]) > 1.0;
        }
        TEST_ASSERT(by_the_sine(picture.pos.x - still_pos.x, by[0]), "x by the sine");
        TEST_ASSERT(by_the_sine(picture.pos.y - still_pos.y, by[1]), "y by the sine");
        TEST_ASSERT(by_the_sine(picture.pos.z - still_pos.z, by[2]), "z by the sine");
        TEST_ASSERT(by_the_sine((picture.camera.yaw - still.yaw + 1024 + 2048) % 2048 - 1024, by[3]), "yaw by the sine, wrapped at a turn");
        TEST_ASSERT(picture.camera.yaw >= 0 && picture.camera.yaw < 2048, "the yaw stays in a turn");
        TEST_ASSERT(by_the_sine(picture.camera.pitch - still.pitch, by[4]), "pitch by the sine");
        TEST_ASSERT(memcmp(&still, &still_was, sizeof(still)) == 0, "the still camera stays");
        TEST_ASSERT(memcmp(&still_pos, &still_pos_was, sizeof(still_pos)) == 0, "the still eye stays");
    }
    for( int axis = 0; axis < 5; axis++ )
        TEST_ASSERT(moved[axis] > 150, "every axis moved");
}

static void
test_the_pitch_stays_in_the_band(void)
{
    static struct CamScript cam;
    struct ToriDraw_Camera still;
    struct ToriDraw_Position still_pos;
    struct WorldPictureCamera picture;

    memset(&cam, 0, sizeof(cam));
    still_camera(&still, &still_pos);
    CamScript_Shake(&cam, 4, 0, 500, 100);
    cam.shake_cycle[4] = 2; /* sin(2) = 0.9 */
    CamScript_RollShake(&cam);
    WorldPictureCamera_Make(&picture, &still, &still_pos, &cam, &g_limits);
    TEST_ASSERT(picture.camera.pitch == g_limits.pitch_steepest, "clamped at the steepest");
    cam.shake_cycle[4] = 4; /* sin(4) = -0.76 */
    CamScript_RollShake(&cam);
    WorldPictureCamera_Make(&picture, &still, &still_pos, &cam, &g_limits);
    TEST_ASSERT(picture.camera.pitch == g_limits.pitch_flattest, "clamped at the flattest");
}

int
main(void)
{
    test_no_shake_is_the_still_camera();
    test_a_known_shake_moves_the_picture_only();
    test_the_pitch_stays_in_the_band();
    if( g_failures )
    {
        printf("world_picture_camera_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("world_picture_camera_test: ok\n");
    return 0;
}
