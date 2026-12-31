#ifndef V4_PHONE_H
#define V4_PHONE_H

/*
 * WHAT IS ANOTHER ON A PHONE: which client this is, how many pixels the canvas has on a glass, the
 * on-screen keyboard, and the mark of a tap. Plain data and v3's rules; the numbers are v3's, which
 * has them of the real mobile client. What the scripts are told of it, and what is laid out anew,
 * is GameCore's (game/phone_changes.h).
 *
 * WHO IT IS is decided once, by Phone_ChooseClientType. All that lays out or scripts follows
 * `mobile`; what is made for a finger follows `fingers`, which a recording of a desktop has too
 * when it is watched on a phone.
 *
 * Fingers come as the mouse: v3's touch policy (src/input/torirs_touch.h) turns them into its
 * buttons, moves and notches before they are on the bus. So clicks and drags have no second path.
 */
#include "cmd/cmdbus.h"
#include "platform/text_input_gate.h"
#include "ui/uitree_ink.h"

#include <stdbool.h>

struct Phone
{
    int client_type; /* as the CLIENTTYPE op has it */
    bool mobile;
    bool has_touch;
    struct TextInputGate keyboard;        /* v3's: who wants it, how much of the canvas it covers */
    struct UIInk ink;                     /* where a finger set something going */
    struct ToriRS_CmdDeviceStatus status; /* what the platform told last */
    bool has_status;
    struct ToriRS_CmdSafeArea safe_area; /* likewise. All 0: every edge can be used */
};

/* ---- who it is ---- */

/* From the weakest to the strongest. */
struct ClientTypeSources
{
    bool is_phone; /* the platform; --mobile says it too */
    bool has_touch;
    int revision_type; /* the revision's [features]. Less than 0: it does not say */
    int revision_mobile;
    int manifest_type;   /* 0: it does not say */
    int manifest_mobile; /* 1: yes, -1: no, 0: it does not say */
    int recorded_type;   /* what is played was recorded with that one. 0, as above */
    int recorded_mobile;
};

/* Decides the client type that scripts and the login block see, and whether this is a mobile
 * client. */
void
Phone_ChooseClientType(
    struct Phone* p,
    struct ClientTypeSources const* facts);
/* In the login block. */
int
Phone_FindLoginPlatform(struct Phone const* p);

/* ---- the canvas ---- */

/* As many rows as the toplevel is made for, over the whole height of the glass, however fine that
 * is; and as many columns as that leaves, but never too few for its panel. */
void
Phone_ComputeCanvasSize(
    int glass_width,
    int glass_height,
    int density_percent, /* of its pixels, for one point */
    int rows,
    int* width,
    int* height);

/* ---- the on-screen keyboard ---- */

/* A script opens or closes the on-screen keyboard. */
void
Phone_RequestKeyboard(
    struct Phone* p,
    bool shown);
/* A tap on a text field asks for the keyboard again: the player may have closed it, and the
 * platform does not report that. */
void
Phone_RepeatKeyboardRequest(struct Phone* p);
/* True: the platform is to show or hide the keyboard (`shown`). `is_typing`: one of the client's
 * own text fields has the focus. */
bool
Phone_TakeKeyboardRequest(
    struct Phone* p,
    bool is_typing,
    bool* shown);
/* How many canvas rows the on-screen keyboard covers. False: unchanged. */
bool
Phone_SetKeyboardHeight(
    struct Phone* p,
    int rows);
bool
Phone_IsKeyboardUp(struct Phone const* p);
/* By how much all goes up, so that what is typed into, from row `top` to `bottom`, is seen above
 * the row `edge`. */
int
Phone_ComputeKeyboardLift(
    int top,
    int bottom,
    int edge);

/* ---- the mark of a tap ---- */

/* `words`: what was done, as the menu has it. "": it is a walk. */
void
Phone_StartTapMark(
    struct Phone* p,
    char const* words,
    int x,
    int y);
/* 20 ms. False: there is none. */
bool
Phone_AdvanceTapMark(struct Phone* p);

/* Its picture is a yellow run of frames, then a red one of the same length. False: none now. */
struct PhoneTapSprite
{
    int x;
    int y;
    int frame;
    int trans; /* 255: not seen */
};
bool
Phone_FindTapSpriteFrame(
    struct Phone const* p,
    int frames,
    bool fades,
    struct PhoneTapSprite* out);

/* What it did. NULL: nothing is said now. */
char const*
Phone_FindTapText(struct Phone const* p);
/* Beside it, on the side where there is room. */
struct PhoneTapTextBox
{
    int x; /* of the box */
    int y;
    int width;
    int height;
    int text_x; /* its middle */
    int text_y;
    int trans;
};
struct PhoneTapTextBox
Phone_LayOutTapText(
    struct Phone const* p,
    int text_width,
    int picture_width, /* 0: it has none */
    int canvas_width,
    bool fades);

#endif
