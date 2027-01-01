#ifndef V4_GAME_GAME_CONFIG_H
#define V4_GAME_GAME_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

struct Revision;

enum GamePlugins
{
    GAME_PLUGINS_NONE,        /* nothing of them is there */
    GAME_PLUGINS_CLIENT_ONLY, /* those that the client's own settings switch */
    GAME_PLUGINS_ALL
};

/* Made by the platform before the game. What it points to is freed after the game. */
struct GameConfig
{
    struct Revision const* revision;
    char const* user;
    char const* password;
    /* Of `user`'s session, which an earlier run of the client left: it goes on with that one
     * (SessionToKeep.key). NULL: none. */
    char const* session_key;
    /* Of the system's random generator (Session_SetRandom). What is played again has none. */
    uint32_t random_words[8];
    bool has_random_words;
    bool is_recording; /* what is played was recorded: there is no server */
    /* What the recorder's client was, for the server wrote to that one. 0: not said. */
    int recorded_client_type;
    int recorded_on_mobile;   /* 1: yes, -1: no */
    int recorded_window_mode; /* 1: fixed, 2: resizable */
    int canvas_width;
    int canvas_height;
    /* A replay or a test: every frame is the same on every machine, and none has spare time. */
    bool frame_locked;
    /* Of such a run, one that has a clock all the same: a frame has the steps that are due when it
     * began. */
    bool steps_by_clock;
    bool camera_turns_always; /* a key is held that turns it: for a measurement */
    enum GamePlugins plugins; /* which there may be */
    bool has_plugin_manifest; /* a file names plugins to be loaded (TORIRS_PLUGIN_MANIFEST) */
    char const* settings; /* of this machine: the file (settings_changes.h); NULL: none are kept */
    char const* accounts; /* of the players here: the file (accounts.h); NULL: likewise */
    char const* plugin_settings; /* the file; NULL: nothing is kept */
    /* What is in that file at the start. NULL: it is not there. */
    char const* plugin_settings_text;
    /* The player chose these before the client started, and they are kept like a choice in the
     * settings: the most frames a second (RS_CS2_DEVICEOPTION_FPS_CAP; 999: no limit), and the
     * renderer (Settings_GetRendererChoice). 0: nothing was chosen. */
    int chosen_max_fps;
    int chosen_renderer;
    /* How fast this machine is (device_lock.h): 1000 is a quick desktop. 0: nobody has measured
     * it. */
    int device_score_tenths;
    int max_fps;         /* a second, whatever the settings say; 0: as they say */
    bool strict_lookups; /* TORIRS_SCAN_METER_STRICT=1 (scan_meter.c) */
    int camera_distance; /* and how far back it sits; 0: as the game has it */
};

/* What GameConfig is to have in another run of the client, so that it goes on with the session that
 * runs now: GameCore_TakeSessionToKeep. The key goes into no log and is
 * sent nowhere. */
struct SessionToKeep
{
    char user[64]; /* "": there is none, and what was kept is to be forgotten */
    char key[144];
};

#endif
