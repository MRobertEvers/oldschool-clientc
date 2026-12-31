#include "game/device_lock.h"

#include "game/chat_changes.h"
#include "game/control_frames.h"
#include "game/core.h"
#include "game/rs_chat.h"
#include "log/torirs_log.h"
#include "net/torirs_control.h"
#include "settings/settings.h"

#include <assert.h>

static void
add_chat_notice(
    struct GameCore* core,
    char const* text)
{
    GameCore_AddChatLine(core, RS_CHAT_TYPE_GAME, "", NULL, text);
}

void
GameCore_StartDeviceLock(struct GameCore* core)
{
    int const score = core->config.device_score_tenths;

    if( score > 0 && torirs_device_locked(score) )
        Settings_LockPictureSize(
            core->settings, TORIRS_DEVICE_LOCK_WIDTH, TORIRS_DEVICE_LOCK_HEIGHT);
}

void
GameCore_ReportDeviceScore(struct GameCore* core)
{
    uint8_t payload[TORIRS_CONTROL_DEVICE_REPORT_BYTES];

    if( core->config.device_score_tenths == 0 )
        return;
    torirs_control_put_u32(payload, (uint32_t)core->config.device_score_tenths);
    (void)GameCore_SendControlFrame(
        core, TORIRS_CONTROL_DEVICE_REPORT, payload, (int)sizeof(payload));
}

/* ---- what the server says ---- */

static void
apply_policy(
    struct GameCore* core,
    struct TorirsControlFrame const* frame)
{
    int locked;
    int width;
    int height;

    if( !torirs_control_device_policy_decode(frame, &locked, &width, &height) )
        TORIRS_ERR("device: DEVICE_POLICY of %d bytes cannot be read\n", frame->length);
    else if( locked )
        Settings_LockPictureSize(core->settings, width, height);
    else
        Settings_UnlockPictureSize(core->settings);
}

/* Of a refusal the server tells the player itself. */
static void
apply_verdict(
    struct GameCore* core,
    struct TorirsControlFrame const* frame)
{
    int number;
    int value;
    int allowed;

    if( !torirs_control_setting_verdict_decode(frame, &number, &value, &allowed) )
        TORIRS_ERR("device: SETTING_VERDICT of %d bytes cannot be read\n", frame->length);
    else if( allowed )
        Settings_SetLockedOption(core->settings, number, value);
}

bool
GameCore_HandleDeviceLockFrame(
    struct GameCore* core,
    struct TorirsControlFrame const* frame)
{
    assert(frame);
    if( frame->type == TORIRS_CONTROL_DEVICE_POLICY )
        apply_policy(core, frame);
    else if( frame->type == TORIRS_CONTROL_SETTING_VERDICT )
        apply_verdict(core, frame);
    else
        return false;
    return true;
}

/* ---- what the player tries ---- */

void
GameCore_RequestLockedOption(
    struct GameCore* core,
    int option,
    int value)
{
    uint8_t payload[TORIRS_CONTROL_SETTING_REQUEST_BYTES];

    torirs_control_put_u32(
        payload, (uint32_t)Settings_GetDisplayOptionNumber((enum SettingsDisplayOption)option));
    torirs_control_put_u32(payload + 4, (uint32_t)value);
    if( !GameCore_SendControlFrame(
            core, TORIRS_CONTROL_SETTING_REQUEST, payload, (int)sizeof(payload)) )
        add_chat_notice(core, "This device is too slow for a larger screen: it stays at 765x503.");
}

void
GameCore_StepDeviceLock(struct GameCore* core)
{
    if( Settings_AreInUse(core->settings) && Settings_TakeRefusedWindowMode(core->settings) )
        add_chat_notice(
            core, "This device is too slow for resizable mode: it stays in fixed mode.");
}
