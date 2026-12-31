#ifndef V4_PLATFORM_CONFIG_H
#define V4_PLATFORM_CONFIG_H

/* The command line, and what its manifest names: read once, before anything is made. */
#include "cmd/cmdbus.h"
#include "game/game_config.h"

#include <stdbool.h>
#include <stdint.h>

struct Renderer;
struct Revision;
struct RsproxRecording;

struct PlatformConfig
{
    bool plugin_window; /* the plugins' window stands beside the game */
    char
        plugin_settings[512]; /* GameConfig::plugin_settings, from the root: a plugin may show it */
    char* plugin_settings_text; /* GameConfig's */
    struct GameConfig game;
    struct Revision* revision; /* the manifest is in it. GameConfig has it to read */
    /* --replay: the server is this recording. NULL: the manifest's. */
    struct RsproxRecording* recording;
    char const* play_path; /* --play: the session is this one, by platform/input_replay.h. NULL: it
                              is not */
    int play_phase;        /* --play-phase */
    bool play_input_only;  /* --live */
    char const* sent_path; /* --sent: what the client sends in it. NULL: nowhere */
    char const* touch_script_path; /* --fingers (platform/touch.h). NULL: none */
    /* --mobile: this machine as a phone. density_percent 0: it is what it is. */
    struct
    {
        int density_percent;
        struct ToriRS_CmdSafeArea safe_area;
    } mobile;
    bool percent_of_points; /* PlatformFeatures: the manifest's hidpi=0, but not TORIRS_HIDPI=1 */
    struct Renderer const* renderer; /* --renderer. NULL: not named */
    /* Low memory mode (Revision::low_memory): the
     * software renderer draws, whatever was named or chosen, and there is no OpenGL at all. */
    bool low_memory;
    /* TORIRS_COMPAT=1: every face in one colour, without textures, by the software renderer unless
     * another is named, and no plugins: for a machine that is too slow for the game as it is. */
    bool has_flat_colours;
    bool renderer_failed; /* the GPU's, the last time: TORIRS_RENDERER_FAILED, which the page of a
                             browser says. The software renderer starts, until another is chosen */
    bool no_screen;       /* SDL has none: SDL_VIDEODRIVER=dummy */
    bool hidden;          /* nor is there a window to be seen: TORIRS_WINDOW_HIDDEN=1 */
    bool silent; /* a hidden run, or one without a clock; but for a check of the sound itself:
                    TORIRS_HEADLESS_AUDIO=1 */
    char const* runs_dir; /* for platform/crash_report.h: logs/v4, or TORIRS_V4_RUNS. NULL: a hidden
                             run leaves nothing */
    char const* report_to; /* only what the manifest names. NULL: nobody */
    /* platform/account_server.h: TORIRS_AUTH_URL and TORIRS_GATE_COOKIE, as v3. */
    char const* account_server;
    char const* gate_ticket;
    char const* agent_port;      /* --agent-port (platform/agent_port.h). NULL: there is none */
    char const* agent_port_file; /* gets its number */
    uint64_t frames;             /* stop after so many; 0: when the window is closed */
    int seconds;       /* stop after so many, by the clock and from --replay-from on; 0: not */
    bool worker;       /* it may have a background thread (platform/worker.h) */
    int clock_divisor; /* the clock runs so many times faster: as on a machine that is so much
                          slower */
    int replay_from; /* up to this server tick no wait between frames, and few pictures; 0: from the
                        start */
    char bmp_path[512]; /* "": none */
    uint64_t bmp_frame; /* written once so many frames are over */

    /* --digest: a line after every server tick (game/game_core.h, compare/digest.h). */
    bool digest;
    char const* dump_path; /* TORIRS_DIGEST_DUMP. NULL: none */
    int dump_tick;         /* TORIRS_DIGEST_DUMP_TICK */
    int last_tick; /* TORIRS_DIGEST_LAST_TICK: the run ends after it. 0: at the recording's end */
};

/* A device option (RS_CS2_DEVICEOPTION_*) from the player's settings file, for decisions before
 * the game reads it. The default if it is not set. */
int
PlatformConfig_ReadSavedOption(int option);

/* Reads the command line, the environment and the manifest. False: it has printed what is wrong.
 * PlatformConfig_Free in both cases, after the game. */
bool
PlatformConfig_ReadCommandLine(
    struct PlatformConfig* config,
    int argc,
    char** argv);
void
PlatformConfig_Free(struct PlatformConfig* config);

#endif
