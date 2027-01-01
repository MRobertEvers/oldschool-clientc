#ifndef V4_GAME_SETTINGS_CHANGES_H
#define V4_GAME_SETTINGS_CHANGES_H

/*
 * GameCore's work for the module settings/, which owns the settings of this machine: their file,
 * and who is told of a change. Included by game/ alone.
 *
 *     startup      a Task reads the file; the settings are in use before any script runs
 *     a change     whoever makes one calls GameCore_HandleSettingsChanges directly behind it
 *     each step    what has changed is written, a while after the last change, by a Task. A new
 *                  file takes the old one's place when it is whole
 *     the end      what was not written yet
 *
 * A frame-locked run has no file. What a recording set is its player's, and is not written.
 */

struct GameCore;
struct ToriRS_Task;
struct UITreeHostRequest;

/* Tells Sound, Scene and the background thread of what they have to know. */
void
GameCore_HandleSettingsChanges(struct GameCore* core);
/* This varp has another value: four of them are the sliders of the volumes. Not in 2004. */
void
GameCore_ApplyVolumeVarp(
    struct GameCore* core,
    int varp);

/* NULL: there is no file. */
struct ToriRS_Task*
GameCore_CreateSettingsLoadTask(struct GameCore* core);
/* The tiles that the player has marked: their file is beside that of the settings, is read at the
 * startup and is written by the same two (GameCore_StepSettings, GameCore_SavePendingSettings).
 * NULL: there is no file. */
struct ToriRS_Task*
GameCore_CreateMarkedTilesLoadTask(struct GameCore* core);
/* They are marked again. Before a script can mark another. */
void
GameCore_RestoreMarkedTiles(struct GameCore* core);
/* Before GameCore_InitScriptsClientType, which knows better for a phone. */
void
GameCore_ApplySavedSettings(struct GameCore* core);
/* The sliders are where the volumes are; and from now on a change is one. */
void
GameCore_StartSavingSettings(struct GameCore* core);
/* What the player chose before the client started (GameConfig::chosen_max_fps, chosen_renderer).
 * Behind the last one: so it is a change, which is saved. */
void
GameCore_ApplyDeviceCheck(struct GameCore* core);
void
GameCore_StepSettings(struct GameCore* core);
/* What was not written yet. */
void
GameCore_SavePendingSettings(struct GameCore* core);

/* ---- settings_pickers.c: a colour or a number is chosen in a window of the client's own ---- */

/* After the scripts and before the list: a row's button was pressed. */
void
GameCore_OpenSettingsPickers(struct GameCore* core);
/* A frame's hands, before anybody else has them. */
void
GameCore_HandleSettingsPickersInput(struct GameCore* core);
int
GameCore_AnswerTreeSettingsPickers(
    struct GameCore* core,
    struct UITreeHostRequest* request);

#endif
