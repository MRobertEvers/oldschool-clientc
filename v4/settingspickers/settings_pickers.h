#ifndef V4_SETTINGS_PICKERS_H
#define V4_SETTINGS_PICKERS_H

/*
 * THE CHOICE OF A COLOUR AND OF A NUMBER in "All settings". The cache has the row and its button,
 * and the button's script does nothing but its sound: the window in which one chooses is the
 * client's own. It is v3's (ui/settings_pickers.h), beside its row and over the interface.
 *
 *     SettingsPickers_OpenColour, _OpenNumber   a row's button was pressed
 *     SettingsPickers_HandleInput               each frame, before anybody else is given the mouse
 *                                               and the
 *                                       keys: what is done on a window is not done to the game
 *     SettingsPickers_TakeChoice                a varp has another value now
 *     SettingsPickers_NextMissingSprite        what it is drawn with, that is not here yet
 *     SettingsPickers_GetDrawList                      what is to be drawn
 *
 * It closes by itself when "All settings" is closed. While no window is open it holds nothing.
 */
#include <stdbool.h>
#include <stdint.h>

struct LibToriRS_Input;
struct SettingsPickers;
struct RS_CS2SettingsColourRequest;
struct RS_CS2SettingsNumberRequest;
struct ToriRSChromePrim;
struct UITree;

struct SettingsPickers*
SettingsPickers_New(void);
void
SettingsPickers_Free(struct SettingsPickers* p); /* NULL is fine */

/* Another one of its kind that is open gives way. A row whose varp is not known opens none. */
void
SettingsPickers_OpenColour(
    struct SettingsPickers* p,
    struct UITree const* tree,
    struct RS_CS2SettingsColourRequest const* request);
void
SettingsPickers_OpenNumber(
    struct SettingsPickers* p,
    struct UITree const* tree,
    struct RS_CS2SettingsNumberRequest const* request);
bool
SettingsPickers_IsOpen(struct SettingsPickers const* p);

struct SettingsPickersInput
{
    bool pointer; /* and its buttons and wheel: they are a window's in this frame */
    bool keys;
    bool changed; /* what is to be drawn is another */
};

struct SettingsPickersInput
SettingsPickers_HandleInput(
    struct SettingsPickers* p,
    struct UITree const* tree,
    struct LibToriRS_Input const* input,
    uint64_t now_ms);
/* False: no more. */
bool
SettingsPickers_TakeChoice(
    struct SettingsPickers* p,
    int* varp,
    int* value);

/* Its frames and buttons are drawn with pictures that are v3's: the next one behind `slot` (-1: the
 * first; enum ToriRSChromeSkinSlot) that is needed and was not set. -1: none. Without it nothing is
 * drawn there. */
int
SettingsPickers_NextMissingSprite(
    struct SettingsPickers const* p,
    int slot);
/* `picture`: what the renderer has for it. */
void
SettingsPickers_SetSprite(
    struct SettingsPickers* p,
    int slot,
    int picture);
/* For v3's walk: good until the next call that changes something. How many. */
int
SettingsPickers_GetDrawList(
    struct SettingsPickers const* p,
    struct ToriRSChromePrim const** prims);

#endif
