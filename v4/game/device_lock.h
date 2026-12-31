#ifndef V4_GAME_DEVICE_LOCK_H
#define V4_GAME_DEVICE_LOCK_H

/*
 * The lock of a slow machine. The page of a browser measures the processor
 * (platform/web/device_check.js), and below a score of 5 the game stays in the fixed window, with a
 * picture of 765 x 503.
 *
 *     the client    says the score, once a session (DEVICE_REPORT); and asks before it changes the
 *                   size of the picture (SETTING_REQUEST)
 *     the server    decides (DEVICE_POLICY, SETTING_VERDICT). Until it has, the client goes by the
 *                   same rule
 *     settings/     refuses what is locked
 */
#include <stdbool.h>

struct GameCore;
struct TorirsControlFrame;

/* At the start, behind what the player chose before it (GameCore_ApplyDeviceCheck). */
void
GameCore_StartDeviceLock(struct GameCore* core);
/* A session has begun. */
void
GameCore_ReportDeviceScore(struct GameCore* core);
/* False: it is about something else. */
bool
GameCore_HandleDeviceLockFrame(
    struct GameCore* core,
    struct TorirsControlFrame const* frame);
/* Settings_SetDisplayOption has refused this one: the server is asked. `option`: enum
 * SettingsDisplayOption. */
void
GameCore_RequestLockedOption(
    struct GameCore* core,
    int option,
    int value);
/* Once a step: a script that was refused is told of in the chat. */
void
GameCore_StepDeviceLock(struct GameCore* core);

#endif
