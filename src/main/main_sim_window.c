#include "main/main_internal.h"

/*
 * TORIRS_SIM_SAFE_AREA="frame,left,top,right,bottom": the device's
 * safe area (TORIRS_CMD_SAFE_AREA), in window pixels of the window
 * the client has then, pushed once at that frame. Only a phone's
 * browser reports one, so this is the headless way to lay the mobile
 * toplevel out around a notch -- and to dump the boxes it gets.
 */
void
MainSim_SafeArea(struct MainHost* host)
{
    assert(host);
    {
        static int safe_init = 0;
        static long safe_frame = -1;
        static long safe_px[4];
        if( !safe_init )
        {
            char const* spec = getenv("TORIRS_SIM_SAFE_AREA");
            safe_init = 1;
            if( spec && *spec &&
                sscanf(spec, "%ld,%ld,%ld,%ld,%ld", &safe_frame, &safe_px[0],
                       &safe_px[1], &safe_px[2], &safe_px[3]) != 5 )
                safe_frame = -1;
        }
        if( safe_frame >= 0 && host->harness.frame_count >= safe_frame )
        {
            struct ToriRS_CmdSafeArea area = {
                (int32_t)safe_px[0], (int32_t)safe_px[1], (int32_t)safe_px[2],
                (int32_t)safe_px[3], host->app.client_scale.window_w, host->app.client_scale.window_h
            };
            TORIRS_REPORT(
                "sim_safe_area: %ld,%ld,%ld,%ld of %dx%d\n", safe_px[0], safe_px[1],
                safe_px[2], safe_px[3], (int)area.width, (int)area.height);
            CmdBus_PushSafeArea(&host->bus, &area);
            safe_frame = -1;
        }
    }
}

/*
 * TORIRS_SIM_CAMERA_YAW="<0..2047>" with
 * TORIRS_SIM_CAMERA_YAW_FRAME=N: park the follow camera at a known
 * yaw from loop frame N on, so a world overlay can be photographed
 * with its subject IN the viewport instead of beside it.
 *
 * The yaw lives in `orbit`, not in world_camera: the follow step
 * rebuilds world_camera.yaw from orbit.yaw every cycle, so a park
 * written to world_camera survives exactly one render. The
 * pre-loop block below got away with that because it renders and
 * exits; from inside the loop it would simply not turn the camera.
 * yaw_velocity goes to zero with it -- the reference's camera
 * coasts, and a park that leaves a velocity behind drifts away
 * from the angle the drive asked for over the frames that follow.
 *
 * This is the lever the entity-highlighter's live capture needed
 * and did not have. Its three tagged npcs stand 11-12 tiles north
 * and 5-8 tiles east of the only teleport that lane can reach;
 * `wanderrange` keeps them from walking off, which is what the job
 * comment argued, but nothing kept them in FRONT of a camera whose
 * reset yaw looks north -- two of the three projected past the
 * viewport's right edge and the drive had no way to say otherwise.
 */
void
MainSim_CameraYaw(struct MainHost* host)
{
    assert(host);
    {
        static int yaw_done = 0;
        static long yaw_frame = -1;
        static char const* yaw_env = NULL;
        if( yaw_frame < 0 )
        {
            char const* at = getenv("TORIRS_SIM_CAMERA_YAW_FRAME");
            yaw_frame = at ? strtol(at, NULL, 0) : 1;
            if( yaw_frame < 1 )
                yaw_frame = 1;
            yaw_env = getenv("TORIRS_SIM_CAMERA_YAW");
            /* Both knobs or neither: without them there is nothing
             * to do on any frame. */
            if( !yaw_env || !at )
                yaw_done = 1;
        }
        if( !yaw_done && host->harness.frame_count >= yaw_frame )
        {
            yaw_done = 1;
            host->app.world_views.frame->orbit.yaw = ToriDraw_NormalizeAngle(
                (int)strtol(yaw_env, NULL, 0));
            host->app.world_views.frame->orbit.yaw_velocity = 0;
            /*
             * Yaw only, and the pitch is deliberately NOT a second
             * knob beside it. Measured on this lane: the reset pitch
             * of 148 puts the highlighter's trio at y=13 and a park at
             * 190 puts them off the top of the viewport at y=4, so the
             * pitch band's flat end (128) is worth about four pixels
             * of headroom and its steep end throws the subject away
             * entirely. A knob that cannot move the picture in the
             * direction a drive needs is a knob nobody can use.
             *
             * REPORT for the same reason sim_cmd is: a drive that
             * asked for an angle wants the angle in the optimized
             * build's log, not only in a debug one.
             */
            TORIRS_REPORT(
                "sim_camera_yaw: frame %ld parked at %d\n",
                (long)host->harness.frame_count,
                host->app.world_views.frame->orbit.yaw);
        }
    }
}

/* TORIRS_SIM_RESIZE="frame,WxH[;frame,WxH...]": inject a window
 * resize at the given main-loop frame. The only way to exercise
 * the resize path headlessly — SDL_VIDEODRIVER=dummy never
 * delivers a real SDL_WINDOWEVENT_SIZE_CHANGED, and the whole
 * point of the path is what the gameframe's onResize scripts do
 * after it, which is not observable from the window at all. */
void
MainSim_Resize(struct MainHost* host)
{
    assert(host);
    {
        static char const* sim_resize_cursor = NULL;
        static int sim_resize_init = 0;
        static long rz_frame = -1, rz_w, rz_h;
        if( !sim_resize_init )
        {
            sim_resize_init = 1;
            sim_resize_cursor = getenv("TORIRS_SIM_RESIZE");
        }
        if( rz_frame < 0 && sim_resize_cursor && *sim_resize_cursor )
        {
            char* end = NULL;
            rz_frame = strtol(sim_resize_cursor, &end, 0);
            if( end && *end == ',' )
            {
                rz_w = strtol(end + 1, &end, 0);
                rz_h = (end && *end) ? strtol(end + 1, &end, 0) : 0;
                sim_resize_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                sim_resize_cursor = NULL;
                rz_frame = -1;
            }
            if( rz_w <= 0 || rz_h <= 0 )
                rz_frame = -1;
        }
        if( rz_frame >= 0 && host->harness.frame_count >= rz_frame )
        {
            TORIRS_LOG("sim_resize: frame=%ld %ldx%ld\n", rz_frame, rz_w, rz_h);
            CmdBus_PushWindowResize(&host->bus, (int32_t)rz_w, (int32_t)rz_h);
            rz_frame = -1;
        }
    }
}

/* TORIRS_SIM_WINDOW="frame,WxH[;frame,WxH...]": drag the WINDOW's
 * corner, rather than pushing a canvas resize onto the bus.
 *
 * The difference from TORIRS_SIM_RESIZE above is the whole
 * fixed-vs-resizable question: this touches only the OS window, so
 * whether the client relayouts or keeps letterboxing a 765x503 canvas
 * is decided by the follow gate exactly as it is for a real user drag.
 * TORIRS_SIM_RESIZE walks straight past that gate and therefore cannot
 * tell the two modes apart. */
void
MainSim_Window(struct MainHost* host)
{
    assert(host);
    {
        static char const* sim_window_cursor = NULL;
        static int sim_window_init = 0;
        static long wz_frame = -1, wz_w, wz_h;
        if( !sim_window_init )
        {
            sim_window_init = 1;
            sim_window_cursor = getenv("TORIRS_SIM_WINDOW");
        }
        if( wz_frame < 0 && sim_window_cursor && *sim_window_cursor )
        {
            char* end = NULL;
            wz_frame = strtol(sim_window_cursor, &end, 0);
            if( end && *end == ',' )
            {
                wz_w = strtol(end + 1, &end, 0);
                wz_h = (end && *end) ? strtol(end + 1, &end, 0) : 0;
                sim_window_cursor = (end && *end == ';') ? end + 1 : NULL;
            }
            else
            {
                sim_window_cursor = NULL;
                wz_frame = -1;
            }
            if( wz_w <= 0 || wz_h <= 0 )
                wz_frame = -1;
        }
        if( wz_frame >= 0 && host->harness.frame_count >= wz_frame )
        {
            TORIRS_LOG("sim_window: frame=%ld %ldx%ld\n", wz_frame, wz_w, wz_h);
            PlatformWindow_SetWindowSize(host->platform, (int)wz_w, (int)wz_h);
            wz_frame = -1;
        }
    }
}

