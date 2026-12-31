#ifndef V4_GAME_GAME_CONFIG_H
#define V4_GAME_GAME_CONFIG_H

#include "revision/revision.h"

#include <stdbool.h>

enum GamePlugins
{
    GAME_PLUGINS_NONE, /* nothing of them is there */
    GAME_PLUGINS_OWN,  /* those that the client's own settings switch */
    GAME_PLUGINS_ALL
};

/* Read from the manifest by the platform before the game is made. Strings outlive it. */
struct GameConfig
{
    char const* manifest_path;
    char const* user;
    char const* password;
    /* A recording's own protocol and cache, if they are not the manifest's. NULL, 0: they are. */
    char const* recorded_protocol;
    int recorded_revision;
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
    bool turns_camera;        /* a key is held that turns it: for a measurement */
    enum GamePlugins plugins; /* which there may be */
    bool plugins_are_on;      /* one of the player's is on: only then are they made at the start */
    char const* settings;     /* of this machine: the file (settings_part.h); NULL: none are kept */
    char const* accounts;     /* of the players here: the file (account_part.h); NULL: likewise */
    char const* plugin_settings; /* the file; NULL: nothing is kept */
    int most_fps;                /* a second, whatever the settings say; 0: as they say */
    bool strict_lookups;         /* TORIRS_SCAN_METER_STRICT=1 (scan_meter.c) */
    int zoom;                    /* and how far back it sits; 0: as the game has it */
};

static inline struct RevisionSource
GameConfig_RevisionSource(struct GameConfig const* config)
{
    return (struct RevisionSource){ .manifest_path = config->manifest_path,
                                    .recorded_protocol = config->recorded_protocol,
                                    .recorded_revision = config->recorded_revision };
}

#endif
