#ifndef V4_GAME_TITLE_CHANGES_H
#define V4_GAME_TITLE_CHANGES_H

/*
 * The title screen (title/title.h) in the game: when it comes and goes, and what it says of a
 * login. What it asks for is answered in title_requests.c. Included by game/ alone.
 */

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
/* Every 20 ms: its song. */
void
GameCore_StepTitle(struct GameCore* core);
/* The button in its corner. */
void
GameCore_ToggleTitleMusic(struct GameCore* core);
/* Into core->picture, in place of the interface's. */
void
GameCore_ListTitle(struct GameCore* core);
/* The session has ended, or did not begin: what the title says of it. */
void
GameCore_ShowLoginMessage(
    struct GameCore* core,
    int event); /* enum SessionEvent */
/* The player has only just left another world, and the login waits. -1: it goes on. */
void
GameCore_ShowLoginPause(
    struct GameCore* core,
    int seconds);
/* What the player wants of it (TITLE_LOG_IN and the four behind it). */
void
GameCore_HandlePlayerRequest(
    struct GameCore* core,
    struct TitleRequest const* asked);

/* ---- title_requests.c ---- */

/* All that takes no time. */
void
GameCore_AnswerTitle(struct GameCore* core);
/* And the rest. */
void
GameCore_StartTitleTask(struct GameCore* core);

#endif
