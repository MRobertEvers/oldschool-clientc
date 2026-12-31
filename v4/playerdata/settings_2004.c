#include "playerdata/settings_2004.h"

#include "playerdata/player_data_internal.h"
#include "playerdata/variables.h"

#include <assert.h>
#include <string.h>

/* The cache's number for what a varp is to the client itself. */
enum
{
    CLIENT_CODE_MUSIC_VOLUME = 3,
    CLIENT_CODE_SOUND_VOLUME = 4,
    CLIENT_CODE_ONE_BUTTON = 5,
    CLIENT_CODE_PLAIN_SPEECH = 6,
    CLIENT_CODE_SPLIT_PRIVATE_CHAT = 8,
    CLIENT_CODE_BANK_INSERTS = 9
};

struct ClientSettings2004 const*
PlayerData_GetSettings2004(struct PlayerData const* data)
{
    assert(data);
    return &data->settings_2004;
}

enum Setting2004
PlayerData_ApplySettingVarp2004(
    struct PlayerData* data,
    int varp)
{
    struct ClientSettings2004* const settings = &data->settings_2004;
    int const value = PlayerData_GetVarp(data, varp);

    switch( PlayerData_GetVarpClientCode(data, varp) )
    {
    case CLIENT_CODE_MUSIC_VOLUME:
        settings->music_level = value;
        return SETTING_2004_VOLUME;
    case CLIENT_CODE_SOUND_VOLUME:
        settings->sound_level = value;
        return SETTING_2004_VOLUME;
    case CLIENT_CODE_ONE_BUTTON:
        settings->one_mouse_button = value == 1;
        return SETTING_2004_OTHER;
    case CLIENT_CODE_SPLIT_PRIVATE_CHAT:
        settings->split_private_chat = value != 0;
        return SETTING_2004_SPLIT_PRIVATE_CHAT;
    case CLIENT_CODE_PLAIN_SPEECH:
        settings->plain_speech = value != 0;
        return SETTING_2004_OTHER;
    case CLIENT_CODE_BANK_INSERTS:
        settings->bank_inserts = value == 1;
        return SETTING_2004_OTHER;
    default:
        return SETTING_2004_NONE;
    }
}

void
PlayerData_ResetSettings2004(struct PlayerData* data)
{
    assert(data);
    memset(&data->settings_2004, 0, sizeof(data->settings_2004));
}

int
PlayerData_GetVolumePercent2004(int level)
{
    static int const k_percent[] = { 100, 63, 40, 25, 0 };

    return level >= 0 && level <= 4 ? k_percent[level] : 0;
}
