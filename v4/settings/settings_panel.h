#ifndef V4_SETTINGS_SETTINGS_PANEL_H
#define V4_SETTINGS_SETTINGS_PANEL_H

/*
 * "All settings", the interface with a row for each setting. The cache's scripts do what a row is
 * for, but for a few that they leave to the client. v3's op code writes down what was pressed.
 * GameCore takes it, a step or a frame later.
 */
#include <stdbool.h>

struct RS_CS2SettingsColourRequest;
struct RS_CS2SettingsNumberRequest;
struct Settings;

/* The next row that was used, whatever its kind: its number in the cache, and what was chosen in it
 * (-1: a button, or a switch). False: there is none. */
bool
Settings_TakePressedRow(
    struct Settings* settings,
    int* row,
    int* value);
/* A colour, or a number, is to be chosen in a window of the client's own (settingspickers/). NULL:
 * none is. It is good until the next script runs. */
struct RS_CS2SettingsColourRequest const*
Settings_TakeColourRequest(struct Settings* settings);
struct RS_CS2SettingsNumberRequest const*
Settings_TakeNumberRequest(struct Settings* settings);

#endif
