#ifndef APP_WORLD_STUCK_H
#define APP_WORLD_STUCK_H

/*
 * THE STUCK-WORLD WATCHDOG's decision (app_world_stuck.c), kept free of the
 * App so a test can drive it.
 *
 * A retained renderer's world build on the replace path blanks the game area
 * behind "Loading - please wait." until it is whole and up
 * (ToriDraw_SceneWorldPending). A build that never arrives, or never ends,
 * leaves the player there for good: the 3D view black, the box up, every
 * interface working (sid 0281bc61, 2026-12-02; logs/taskq/painter_nocopy/
 * WEB_MINIMAP_BLACK.md). That is a bug, never a state: fed one call a frame
 * with whether the world is pending, this says when the client must stop
 * (App_WorldStuckFrame reports, then aborts; there is no recovery):
 *
 *   - APP_WORLD_STUCK_AFTER_US of pending in a row, counted only across frames
 *     that ran (a gap between two frames longer than APP_WORLD_STUCK_GAP_US
 *     -- a hidden tab, a debugger -- is not counted);
 *   - never in a frame-locked run (a test, a replay): its frames are not time.
 */
#include <stdint.h>

#define APP_WORLD_STUCK_AFTER_US (10u * 1000u * 1000u)
#define APP_WORLD_STUCK_GAP_US (1000u * 1000u)

struct AppWorldStuck
{
    int pending;
    uint64_t since_us;
    uint64_t last_us;
    /* How long the world had been pending when AppWorldStuck_Frame said stuck. */
    uint64_t pending_for_us;
};

/* 1: the world has been pending APP_WORLD_STUCK_AFTER_US of running frames. */
int
AppWorldStuck_Frame(
    struct AppWorldStuck* stuck,
    uint64_t now_us,
    int world_pending,
    int frame_locked);

#endif
