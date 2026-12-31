#ifndef V4_GAME_PHONE_CHANGES_H
#define V4_GAME_PHONE_CHANGES_H

/*
 * GameCore's work for the module phone/: the facts by which it says who this client is, and who is
 * told what the phone has told. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct UITreeHostRequest;

/* Once Revision has started, and before all that has to know. */
void
GameCore_ChooseClientType(struct GameCore* core);
/* The scripts' host is new: it is told. */
void
GameCore_InitScriptsClientType(struct GameCore* core);
/* On any machine: what the settings show of the renderer (GameCore_SetFeatures). */
void
GameCore_NotifyScriptsRendererChoice(struct GameCore* core);
/* The player's limit of the frame rate, or the revision's. 0: none. */
int
GameCore_GetMaxFps(struct GameCore const* core);

/* ---- what the platform tells (step.c) ---- */

/* False: not of these. */
bool
GameCore_HandlePhoneCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length);

/* core->features has another one. */
void
GameCore_UpdateSafeArea(struct GameCore* core);

/* ---- the on-screen keyboard ---- */

/* Moves the interface up while a phone's keyboard would cover the focused text field. */
void
GameCore_ScrollAboveKeyboard(struct GameCore* core);

/* ---- the mark of a tap ---- */

/* 20 ms: it goes, and so does the row of the menu that a finger took. */
void
GameCore_StepPhone(struct GameCore* core);
int
GameCore_AnswerTreeTapRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request);
/* Over the world, behind all else that is there. */
void
GameCore_DrawTapText(struct GameCore* core);

#endif
