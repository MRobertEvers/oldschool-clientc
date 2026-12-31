#ifndef V4_GAME_LOGIN_H
#define V4_GAME_LOGIN_H

/*
 * THE LOGIN: one Task, from the dial to the game stream. The picture and the title go on meanwhile.
 * Session has the link and what comes over it; the messages are v3's
 * (net/login/login_*_messages.h).
 *
 * There are three kinds, and which one it is stands in the revision's table. Each is a Task of its
 * own, for the steps differ: login_osrs.c (osrs222 and later), login_osrs1.c (Old School's launch
 * build of February 2013), login_lostcity.c (2004). What they share is login.c.
 */

#include <stdbool.h>
#include <stdint.h>

struct GameCore;
struct SessionAccepted;
struct SessionAccount;
struct ToriRS_Task;

void
GameCore_InitLogin(struct GameCore* core);
void
GameCore_DestroyLogin(struct GameCore* core); /* after its Task */

/* Nobody is logging in or in the game. What becomes of it Session tells: SESSION_LOGGED_IN or
 * SESSION_LOGIN_FAILED. The strings are copied. */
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
/* SESSION_RECONNECT_NOW. An attempt that is still on its way is given up. */
void
GameCore_RetryLogin(struct GameCore* core);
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

/* ---- the three Tasks, and what they share ---- */

struct ToriRS_Task*
CreateTask_LoginOsrs(
    struct GameCore* core,
    struct SessionAccount const* account);
struct ToriRS_Task*
CreateTask_LoginOsrs1(
    struct GameCore* core,
    struct SessionAccount const* account);
struct ToriRS_Task*
CreateTask_LoginLostCity(
    struct GameCore* core,
    struct SessionAccount const* account);

/* Connects for a login; without a user again with the same account. Clears `account`. */
void
GameCore_ConnectLogin(
    struct GameCore* core,
    struct SessionAccount* account);
/* In a Task: until more bytes are here, or the link is closed. */
#define AWAIT_LINK_EVENT(self)                                                                     \
    TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &(self)->core->login.link_event)
/* The server lets the player in; if the connection was closed meanwhile, the login has failed. */
void
GameCore_CompleteLogin(
    struct GameCore* core,
    struct SessionAccepted const* accepted);

/* The server wants the client to try again after `seconds`. The title counts them down if the
 * player has just left another world. */
void
GameCore_PauseLogin(
    struct GameCore* core,
    int seconds,
    bool left_another_world);
/* Ask once a frame. */
bool
GameCore_IsLoginPaused(struct GameCore* core);
/* Not for a lost session: Session itself reconnects that after a while. */
bool
GameCore_CanLoginRetry(struct GameCore const* core);

#endif
