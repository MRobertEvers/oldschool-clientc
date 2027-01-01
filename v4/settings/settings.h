#ifndef V4_SETTINGS_SETTINGS_H
#define V4_SETTINGS_SETTINGS_H

/*
 * Settings owns what the player has set of this client: the volumes, the size and the sharpness of
 * the picture, the window's mode, the frame rate, the renderer. No server knows them; they are kept
 * in a file of this machine (saved_settings.h). (What a server keeps are varps: playerdata/.) What
 * is pressed in the interface "All settings" is in settings_panel.h.
 *
 * Scripts read and write most of them, and v3's op code does so in its own struct. So the values
 * are in there, and nobody but settings/ reads or writes those fields.
 *
 * It informs nobody. Whoever has changed a setting, or has let v3's op code run
 * (Settings_NoteScriptRequest), has GameCore take what has changed (Settings_TakeChange, by
 * GameCore_HandleSettingsChanges), and GameCore knows whom that concerns. Not everything is told:
 * what is asked anew for each picture, such as the draw distance, is not.
 */
#include <stdbool.h>

struct RS_CS2Host;
struct Settings;

struct Settings*
Settings_New(void);
void
Settings_Free(struct Settings* settings); /* NULL is fine */

/* From now on the values are in v3's struct for its op code. NULL: that one is gone. */
void
Settings_ConnectToScripts(
    struct Settings* settings,
    struct RS_CS2Host* host);
/* False: the client is starting, or ending. Then there are no values, and nothing else may be asked
 * or changed. */
bool
Settings_AreInUse(struct Settings const* settings);

/* ---- what has changed ---- */

enum SettingsChange
{
    SETTINGS_VOLUMES,
    SETTINGS_WORKER_THREAD, /* Settings_IsWorkerThreadAllowed: it may be another */
    SETTINGS_BRIGHTNESS,
    SETTINGS_CHANGE_COUNT
};
/* One that nobody has taken yet. False: there is none. */
bool
Settings_TakeChange(
    struct Settings* settings,
    enum SettingsChange* change);
/* A script has made this request (enum CS2VM_HostRequestKind) and v3's op code has done it. */
void
Settings_NoteScriptRequest(
    struct Settings* settings,
    int request);

/* ---- what is heard ---- */

enum SettingsVolume
{
    VOLUME_MASTER,
    VOLUME_MUSIC,
    VOLUME_EFFECTS,
    VOLUME_AREA, /* the sounds of places */
    VOLUME_COUNT
};
/* Of a hundred. */
int
Settings_GetVolume(
    struct Settings const* settings,
    enum SettingsVolume volume);
void
Settings_SetVolume(
    struct Settings* settings,
    enum SettingsVolume volume,
    int percent);

bool
Settings_IsTitleMusicOn(struct Settings const* settings);
/* It is on, and no volume is 0. */
bool
Settings_IsTitleMusicAudible(struct Settings const* settings);
/* The button on the title screen. Who turns it on wants to hear it: a volume that is 0, as all are
 * in a new client, becomes full. */
void
Settings_ToggleTitleMusic(struct Settings* settings);

/* ---- what is seen of the world ---- */

/* Tiles. 0: the player has chosen none that is possible. */
int
Settings_GetDrawDistance(struct Settings const* settings);
bool
Settings_AreRoofsHidden(struct Settings const* settings);
/* Of the world and of every model: 0 the darkest, 100 the brightest. */
int
Settings_GetBrightness(struct Settings const* settings);

/* ---- the picture ---- */

/* Each is one number, and one row of the plugins' page of settings. */
enum SettingsDisplayOption
{
    DISPLAY_INTERFACE_PERCENT,
    DISPLAY_INTERFACE_FILTER, /* RS_CS2_UI_SCALE_MODE_*. Of the interface, where it is enlarged */
    DISPLAY_FIT,              /* in the window: enum ClientScaleFit */
    DISPLAY_MAX_WIDTH,        /* pixels that are drawn; 0: no limit */
    DISPLAY_MAX_HEIGHT,
    DISPLAY_PICTURE_FILTER, /* RS_CS2_OUTPUT_FILTER_*: of the whole picture */
    DISPLAY_HIGH_DPI,       /* RS_CS2_HIGH_DPI_* */
    DISPLAY_OPTION_COUNT
};
int
Settings_GetDisplayOption(
    struct Settings const* settings,
    enum SettingsDisplayOption option);
/* One that is out of its range becomes the nearest that is not. False: it is locked
 * (Settings_LockPictureSize), and stays as it is. */
bool
Settings_SetDisplayOption(
    struct Settings* settings,
    enum SettingsDisplayOption option,
    int value);
void
Settings_GetDisplayOptionRange(
    enum SettingsDisplayOption option,
    int* min,
    int* max);

/* DISPLAY_PICTURE_FILTER as the canvas wants it (enum ClientScaleFilter): the interface's, until
 * the player chooses another one. */
int
Settings_GetPictureFilter(struct Settings const* settings);
/* DISPLAY_HIGH_DPI: whether DISPLAY_INTERFACE_PERCENT is of the window's points, and not of the
 * screen's pixels. `by_default`: what this platform does until the player chooses. */
bool
Settings_IsPercentOfPoints(
    struct Settings const* settings,
    bool by_default);

/* 0: no limit. */
int
Settings_GetMaxFps(struct Settings const* settings);
/* 999: no limit. */
void
Settings_SetMaxFps(
    struct Settings* settings,
    int fps);
/* On a phone the frame rate is limited until the player chooses another, for the battery's sake. */
void
Settings_LimitFpsOnPhone(struct Settings* settings);

enum
{
    RENDERER_CHOICE_MAX = 23
};
/* A renderer's kind + 1. 0: the one that the client was started with, or its default.
 * `is_forced`: the command line names one, and that one holds until the player chooses another in
 * this run. */
int
Settings_GetRendererChoice(
    struct Settings const* settings,
    bool is_forced);
void
Settings_ChooseRenderer(
    struct Settings* settings,
    int choice);

/* ---- the window: enum CS2VM_WindowMode, fixed or resizable ---- */

int
Settings_GetWindowMode(struct Settings const* settings);
/* The one that the client starts with. */
int
Settings_GetDefaultWindowMode(struct Settings const* settings);
bool
Settings_IsWindowFixed(struct Settings const* settings);
/* Both. It is not the player's choice, so it is not kept. */
void
Settings_SetWindowMode(
    struct Settings* settings,
    int mode);
struct WindowModeSources
{
    bool is_mobile;    /* its scripts have no layout for a fixed window */
    int given_mode;    /* by the manifest, or by the recording. 0: by none */
    bool has_one_size; /* the gameframe of 2004 */
};
/* Which one a run begins with: what the player has saved, if none of these says otherwise. The
 * later one wins. */
void
Settings_ChooseStartWindowMode(
    struct Settings* settings,
    struct WindowModeSources const* sources);

/* ---- a machine that is too slow for the game (game/device_lock.h) ---- */

/* From now on the window is fixed, and the picture has at most so many pixels: neither a script nor
 * the player changes that. The settings show it, and it is saved with them. */
void
Settings_LockPictureSize(
    struct Settings* settings,
    int width,
    int height);
/* The player may choose again. Until then all stays as it is. */
void
Settings_UnlockPictureSize(struct Settings* settings);
/* True, once: a script wanted a window that can be resized, and has not got it. */
bool
Settings_TakeRefusedWindowMode(struct Settings* settings);
/* The number of this option in the scripts, in the file and for our own server. */
int
Settings_GetDisplayOptionNumber(enum SettingsDisplayOption option);
/* By that number. The server has allowed it, so it is set though it is locked. */
void
Settings_SetLockedOption(
    struct Settings* settings,
    int number,
    int value);

/* The gameframe that the player has chosen: 0 fixed, 1 classic, 2 modern. The server has to be told
 * of each choice, also of the one that is there already. False: none was made. */
bool
Settings_TakeLayoutChoice(
    struct Settings* settings,
    int* layout);
/* This script is about to run with this first argument. If it is the one that sets the gameframe,
 * that is a choice: it ends without a request if the window's mode is the same. */
void
Settings_NoteLayoutScript(
    struct Settings* settings,
    int script,
    int layout);

/* ---- the client itself ---- */

bool
Settings_IsWorkerThreadAllowed(struct Settings const* settings);
void
Settings_SetWorkerThreadAllowed(
    struct Settings* settings,
    bool is_allowed);
bool
Settings_IsTelemetryOn(struct Settings const* settings);
void
Settings_SetTelemetryOn(
    struct Settings* settings,
    bool is_on);

#endif
