#ifndef V4_GAME_LOGIN_PART_H
#define V4_GAME_LOGIN_PART_H

/*
 * GameCore's part for THE LOGIN: one Task, from the dial to the game stream (login.c). The picture
 * and the title go on meanwhile. Session has the link and what comes over it; the messages are v3's
 * (net/login/login_osrs_messages.h). Included by game/ alone.
 */

#include "task/task_trigger.h"

#include <stdbool.h>

struct GameCore;
struct ToriRS_Task;

struct LoginPart
{
    struct ToriRS_Task* task; /* NULL: nobody is logging in */
    /* It waits for this: bytes have come, or the link is up or closed. */
    struct ToriRS_Trigger link_event;
    struct ToriRS_TriggerOwner server;
};

void
GameCore_OpenLogin(struct GameCore* core);
void
GameCore_CloseLogin(struct GameCore* core); /* after its Task */

/* Nobody is logging in or in the game. What becomes of it Session tells: SESSION_LOGGED_IN or
 * SESSION_LOST_REFUSED. The strings are copied. */
void
GameCore_LogIn(
    struct GameCore* core,
    char const* user,
    char const* password);
/* `token`: a one-time login token. */
void
GameCore_LogInWithToken(
    struct GameCore* core,
    char const* user,
    char const* token);
/* SESSION_DIAL_AGAIN. An attempt that is still on its way is given up. */
void
GameCore_LogInAgain(struct GameCore* core);
/* The player does not want to any more, or the session has ended while its link was lost. */
void
GameCore_CancelLogin(struct GameCore* core);
bool
GameCore_IsLoggingIn(struct GameCore const* core);

/* A TORIRS_CMD_NET_* record of the bus: Session's, and the Task may have waited for it. */
void
GameCore_HandleNetCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int bytes);

#endif
