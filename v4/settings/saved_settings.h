#ifndef V4_SETTINGS_SAVED_SETTINGS_H
#define V4_SETTINGS_SAVED_SETTINGS_H

/*
 * The settings between two runs. The rows of the file, and their text, are v3's (game/rs_prefs.h):
 * who changes from one client to the other keeps what was set. v3's two Tasks read and write it, by
 * requests in the queue; when, is said here.
 *
 *     startup      CreateTask_PrefsLoad fills Settings_GetSavedRows; Settings_ApplySavedRows
 *     each step    Settings_IsSaveDue: half a second after the last change, so that a slider that
 *                  is drawn is one write
 *     the end      Settings_TakeUnsavedChange
 */
#include <stdbool.h>
#include <stdint.h>

struct RS_Prefs;
struct Settings;

struct RS_Prefs*
Settings_GetSavedRows(struct Settings* settings);
/* The settings are what was saved. */
void
Settings_ApplySavedRows(struct Settings* settings);
/* The settings are now what the client starts with: from here on a change is the player's. */
void
Settings_StartSaving(struct Settings* settings);
/* Once a step. True: the saved rows have to be written now. */
bool
Settings_IsSaveDue(
    struct Settings* settings,
    uint64_t step);
/* True: the saved rows have to be written now, for no later step will say so. */
bool
Settings_TakeUnsavedChange(struct Settings* settings);

#endif
