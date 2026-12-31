#ifndef V4_INTERFACE_GAMEFRAME_H
#define V4_INTERFACE_GAMEFRAME_H

/*
 * A part of Interface: THE FRAME ROUND THE GAME of a client of 2004. It is none of the cache's
 * interfaces: the stones, the side icons, the chat box and the map were the client's own. What it
 * is made of and where everything lies the revision says ([component:] and [layout:fixed]).
 *
 * It takes the place of the top. In it are the slots into which the server opens the cache's
 * interfaces. The server of 2004 names none of them: a packet of its own says "at the side". So
 * they have numbers here.
 *
 *     Interface_InitGameframe(ui)                 its nodes are there
 *     Interface_GetGameframeSlotId(FRAME_SLOT_MAIN)    for Interface_Open, _Close, _GroupInSlot
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct UITreeHostRequest;

enum
{
    FRAME_TABS = 14
};

enum GameframeSlot
{
    FRAME_SLOT_TAB,                                   /* and behind it those of all tabs */
    FRAME_SLOT_OVERLAY = FRAME_SLOT_TAB + FRAME_TABS, /* over the world */
    FRAME_SLOT_MAIN,                                  /* over that: a bank, a shop */
    FRAME_SLOT_SIDE,     /* in place of the tabs: what is for sale of one's own */
    FRAME_SLOT_TUTORIAL, /* in the chat box, until something else is there */
    FRAME_SLOT_CHAT,     /* in the chat box: a dialogue */
    FRAME_SLOTS
};

/* The component id of this slot of the gameframe. */
int
Interface_GetGameframeSlotId(int slot);

/* The node under which the top level interface, or the gameframe, is built. */
int32_t
Interface_GetTopLayer(struct Interface const* ui);
/* The gameframe's nodes were built: it is the top level from now on, and gets its slots. Once a
 * session. */
void
Interface_InitGameframe(struct Interface* ui);
bool
Interface_HasGameframe(struct Interface const* ui);

/* ---- the tabs ---- */

/* Shows this tab, even if it is empty. True: it was the flashing one. */
bool
Interface_SelectTab(
    struct Interface* ui,
    int tab);
int
Interface_SelectedTab(struct Interface const* ui);
/* The icon of this tab flashes until the player selects it. -1: none. */
void
Interface_FlashTab(
    struct Interface* ui,
    int tab);
/* One step of 20 ms. True: the flashing icon appeared or disappeared. */
bool
Interface_StepFlashingTab(
    struct Interface* ui,
    uint64_t step);
/* The tab for this key (TORIRS_OSRSKEY_*), if something is in it. -1: none. */
int
Interface_FindTabForKey(
    struct Interface const* ui,
    int key);

/* ---- the chat box ---- */

/* Where the client itself writes the chat. */
struct GameframeChatBox
{
    int x;
    int y;
    int width;
    int height;
    int font;           /* v3's name for it */
    char const* prompt; /* while nobody types; "": the usual one */
};
/* Where the client writes the chat. False: there is no gameframe of its own. */
bool
Interface_FindChatBox(
    struct Interface const* ui,
    struct GameframeChatBox* box);
/* An input prompt covers the chat box, and any dialogue in it, until it is closed. */
void
Interface_SetInputPromptOpen(
    struct Interface* ui,
    bool asking);
/* A dialogue or the tutorial's text is in the chat box, so the chat is not visible. */
bool
Interface_IsChatCovered(struct Interface const* ui);

/* Answers a question of v3's tree walk about the gameframe. False: the question is about
 * something else. */
bool
Interface_AnswerGameframeRequest(
    struct Interface* ui,
    struct UITreeHostRequest const* request,
    int* answer);

#endif
