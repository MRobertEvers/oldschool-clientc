#ifndef V4_GAME_SETTINGS_CHANGES_H
#define V4_GAME_SETTINGS_CHANGES_H

/*
 * THE SETTINGS OF THIS MACHINE: the volumes, the options, the window's mode, the renderer. No
 * server knows them. The store and the file are v3's (game/rs_prefs.h), so whoever changes over
 * keeps his; what is in it that v4 has not yet is kept too. They live in the scripts' host, for
 * scripts are what sets them.
 *
 *     startup      reads the file, and puts it into the host before any script runs
 *     each step    whoever set something said so to nobody: the host is compared, two short lists.
 *                  Half a second after the last change it is written, by a Task: a slider that is
 *                  drawn is one write. A new file takes the old one's place when it is whole
 *     the end      what was not written yet
 *
 * A frame-locked run has none. What a recording set is its player's, and is not written.
 */

struct GameCore;
struct ToriRS_Task;
struct UITreeHostRequest;

/* NULL: none are kept. */
struct ToriRS_Task*
GameCore_CreateSettingsLoadTask(struct GameCore* core);
/* Into the host: before GameCore_InitScriptsClientType, which knows better for a phone. */
void
GameCore_ApplySettings(struct GameCore* core);
/* The volumes as the scripts read them; and from now on a change is one. */
void
GameCore_StartTrackingSettings(struct GameCore* core);
void
GameCore_StepSettings(struct GameCore* core);
/* What was not written yet. */
void
GameCore_SavePendingSettings(struct GameCore* core);

/* ---- settings_pickers.c: a colour or a number is chosen in a window of the client's own ---- */

/* v3's node for them, in every new tree. */
void
GameCore_AddSettingsPickersNode(struct GameCore* core);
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
