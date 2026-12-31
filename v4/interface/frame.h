#ifndef V4_INTERFACE_FRAME_H
#define V4_INTERFACE_FRAME_H

/*
 * A part of Interface: THE FRAME ROUND THE GAME of a client of 2004. It is none of the cache's
 * interfaces: the stones, the side icons, the chat box and the map were the client's own. What it
 * is made of and where everything lies the revision says ([component:] and [layout:fixed]).
 *
 * It takes the place of the top. In it are the slots into which the server opens the cache's
 * interfaces. The server of 2004 names none of them: a packet of its own says "at the side". So
 * they have numbers here.
 *
 *     Interface_OpenFrame(ui)                 its nodes are there
 *     Interface_FrameSlot(FRAME_SLOT_MAIN)    for Interface_Open, _Close, _GroupInSlot
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct UITreeHostRequest;

enum
{
    FRAME_TABS = 14
};

enum FrameSlot
{
    FRAME_SLOT_TAB,                                   /* and behind it those of all tabs */
    FRAME_SLOT_OVERLAY = FRAME_SLOT_TAB + FRAME_TABS, /* over the world */
    FRAME_SLOT_MAIN,                                  /* over that: a bank, a shop */
    FRAME_SLOT_SIDE,     /* in place of the tabs: what is for sale of one's own */
    FRAME_SLOT_TUTORIAL, /* in the chat box, until something else is there */
    FRAME_SLOT_CHAT,     /* in the chat box: a dialogue */
    FRAME_SLOTS
};

/* The component's number. */
int
Interface_FrameSlot(int slot);

/* Under it is the top: whoever makes the frame's nodes puts them there (frame/frame_build.h). */
int32_t
Interface_PlaceOfTop(struct Interface const* ui);
/* They are there: it is the top from now on, and has its slots. Once in a session. */
void
Interface_OpenFrame(struct Interface* ui);
bool
Interface_HasFrame(struct Interface const* ui);

/* ---- the tabs ---- */

/* The one that is seen, whether or not something is in it. True: it was the one that blinks. */
bool
Interface_SelectTab(
    struct Interface* ui,
    int tab);
int
Interface_SelectedTab(struct Interface const* ui);
/* Its icon blinks, until it is selected: the tutorial points at it. -1: none. */
void
Interface_FlashTab(
    struct Interface* ui,
    int tab);
/* A step of 20 ms. True: the blinking icon has come or gone. */
bool
Interface_StepFrame(
    struct Interface* ui,
    uint64_t step);
/* The tab that a key calls for (TORIRS_OSRSKEY_*), if there is something in it. -1: none. */
int
Interface_FindTabForKey(
    struct Interface const* ui,
    int key);

/* ---- the chat box ---- */

/* Where the client itself writes the chat. */
struct FrameChatBox
{
    int x;
    int y;
    int width;
    int height;
    int font;           /* v3's name for it */
    char const* prompt; /* while nobody types; "": the usual one */
};
/* False: there is no such frame. */
bool
Interface_FindChatBox(
    struct Interface const* ui,
    struct FrameChatBox* box);
/* What is asked for is in it, before anything else: a dialogue is seen again behind it. */
void
Interface_SetChatAsking(
    struct Interface* ui,
    bool asking);
/* A dialogue or the tutorial's words are in it: the chat is not seen. */
bool
Interface_IsChatCovered(struct Interface const* ui);

/* What v3's walk asks of the frame. False: not one of these. */
bool
Interface_AnswerFrame(
    struct Interface* ui,
    struct UITreeHostRequest const* request,
    int* answer);

#endif
