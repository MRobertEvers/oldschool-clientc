#ifndef V4_PLAYERDATA_SETTINGS_2004_H
#define V4_PLAYERDATA_SETTINGS_2004_H

/* The settings that a client of 2004 has in varps, which the server keeps: the cache says which
 * varp is which. (The scripts of today's client read their varps themselves.) */
#include <stdbool.h>

struct PlayerData;

struct ClientSettings2004
{
    int music_level; /* 0, the loudest, to 4: none */
    int sound_level;
    bool bank_inserts;
    bool plain_speech;       /* no colours and no effects */
    bool one_mouse_button;   /* a click opens the menu, where there is a choice */
    bool split_private_chat; /* private messages stand over the world, not in the chat box */
};
struct ClientSettings2004 const*
PlayerData_GetSettings2004(struct PlayerData const* data);

enum Setting2004
{
    SETTING_2004_NONE, /* the varp is not one */
    SETTING_2004_VOLUME,
    SETTING_2004_SPLIT_PRIVATE_CHAT,
    SETTING_2004_OTHER
};
/* A varp has another value. Returns what that sets. */
enum Setting2004
PlayerData_ApplySettingVarp2004(
    struct PlayerData* data,
    int varp);
/* A session begins: all are 0. */
void
PlayerData_ResetSettings2004(struct PlayerData* data);
/* Of a hundred. Each level takes 4 decibels away, and the last one is nothing. */
int
PlayerData_GetVolumePercent2004(int level);

#endif
