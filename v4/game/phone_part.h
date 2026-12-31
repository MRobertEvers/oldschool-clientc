#ifndef V4_GAME_PHONE_PART_H
#define V4_GAME_PHONE_PART_H

/*
 * GameCore's part for all that is another on a phone (phone.c). Included by game/ alone.
 *
 * WHO IT IS is decided once, by GameCore_ChooseClientType: a recording says what its recorder's
 * client was, else the manifest says it, else the revision's [features], else the platform
 * (PlatformFeatures.is_phone, which --mobile sets too), else it is a desktop's. All that lays out
 * or scripts follows `mobile`; what is made for a finger follows `fingers`, which a recording of a
 * desktop has too when it is watched on a phone.
 *
 * Fingers come as the mouse: v3's touch policy (src/input/torirs_touch.h) turns them into its
 * buttons, moves and notches before they are on the bus. So clicks and drags have no second path.
 */
#include "cmd/cmdbus.h"
#include "platform/text_input_gate.h"
#include "ui/uitree_ink.h"

#include <stdbool.h>

struct GameCore;
struct UITreeHostRequest;

struct PhonePart
{
    int client_type; /* as the CLIENTTYPE op has it */
    bool mobile;
    bool fingers;
    struct TextInputGate keyboard;        /* v3's: who wants it, how much of the canvas it covers */
    struct UIInk ink;                     /* where a finger set something going */
    struct ToriRS_CmdDeviceStatus status; /* what the platform told last */
    bool has_status;
};

/* Once Revision has started, and before all that has to know. */
void
GameCore_ChooseClientType(struct GameCore* core);
/* The scripts' host is new: it is told. */
void
GameCore_TellScriptsClientType(struct GameCore* core);
/* On any machine: what the settings show of the renderer (GameCore_SetFeatures). */
void
GameCore_TellScriptsRendererChoice(struct GameCore* core);
/* A phone's canvas for a window of that size. */
void
GameCore_ChoosePhoneCanvasSize(
    struct GameCore const* core,
    int* width,
    int* height);
/* Pictures a second, at most: the player's choice, and until he has one the revision's. 0: as many
 * as there are. */
int
GameCore_MaxFps(struct GameCore const* core);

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

/* A script's. */
void
GameCore_RequestKeyboard(
    struct GameCore* core,
    bool shown);
/* The player may have put it away himself, which the game is not told: so a tap on a field asks
 * once more. */
void
GameCore_RepeatKeyboardRequest(struct GameCore* core);
/* The interface goes up by as much as what is typed into needs to be seen above it. */
void
GameCore_KeepFieldInSight(struct GameCore* core);

/* ---- the mark of a tap ---- */

/* `words`: what was done, as the menu has it. "": it is a walk. */
void
GameCore_ShowTapFeedback(
    struct GameCore* core,
    char const* words,
    int x,
    int y);
/* 20 ms. */
void
GameCore_StepPhone(struct GameCore* core);
int
GameCore_AnswerTreeTap(
    struct GameCore* core,
    struct UITreeHostRequest* request);
/* Over the world, behind all else that is there. */
void
GameCore_DrawTapText(struct GameCore* core);

#endif
