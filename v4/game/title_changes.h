#ifndef V4_GAME_TITLE_CHANGES_H
#define V4_GAME_TITLE_CHANGES_H

/*
 * The title screen (title/title.h) in the game: when it comes and goes, and what it says of a
 * login. What it asks for is answered in title_requests.c. Included by game/ alone.
 */

#include <stdbool.h>

struct GameCore;
struct TitleRequest;

/* It comes as soon as its components are here. If it is there already it stays. */
void
GameCore_ShowTitle(struct GameCore* core);
void
GameCore_CloseTitle(struct GameCore* core); /* before Scene */
/* A frame's keys and clicks: a login may begin. */
void
GameCore_HandleTitleInput(struct GameCore* core);
/* A player typed into the fields that the platform lays over the form (GameCore_TakeLoginForm).
 * False: it is another command. */
bool
GameCore_HandleLoginFieldCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length);
/* Every 20 ms: its song. */
void
GameCore_StepTitle(struct GameCore* core);
/* The button in its corner. */
void
GameCore_ToggleTitleMusic(struct GameCore* core);
/* Into core->picture, in place of the interface's. */
void
GameCore_BuildTitleList(struct GameCore* core);
/* The session has ended, or the login has failed: what the title says about it. */
void
GameCore_ShowLoginMessage(
    struct GameCore* core,
    int event); /* enum SessionEvent */
/* The player has only just left another world, and the login waits. -1: it goes on. */
void
GameCore_ShowLoginPause(
    struct GameCore* core,
    int seconds);
/* The player wants to log in, play an account or sign out (TITLE_LOG_IN and the next four). */
void
GameCore_HandleTitlePlayerRequest(
    struct GameCore* core,
    struct TitleRequest const* asked);

/* ---- title_requests.c ---- */

/* Requests of the title that need no loading. */
void
GameCore_HandleTitleRequests(struct GameCore* core);
/* And the rest. */
void
GameCore_StartTitleTask(struct GameCore* core);

#endif
