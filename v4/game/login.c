/* The login (login.h): how it begins and is given up, and what its three Tasks share. */
#include "game/login.h"

#include "game/core.h"
#include "log/torirs_log.h"
#include "net/login/login_lc.h"
#include "net/login/login_os1.h"
#include "net/login/login_osrs.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "session/session_key.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    STEPS_PER_SECOND = 1000 / TIMING_STEP_MS
};

/* ---- for the Tasks ---- */

void
GameCore_ConnectLogin(
    struct GameCore* core,
    struct SessionAccount* account)
{
    if( account->user[0] )
        Session_Connect(core->session, account);
    else
        Session_Reconnect(core->session);
    memset(account, 0, sizeof(*account));
}

void
GameCore_CompleteLogin(
    struct GameCore* core,
    struct SessionAccepted const* accepted)
{
    if( Session_IsLoggingIn(core->session) )
        Session_EnterGame(core->session, accepted);
    else /* and closed at once */
        Session_FailLogin(core->session, SESSION_REPLY_NO_CONNECTION);
}

bool
GameCore_CanLoginRetry(struct GameCore const* core)
{
    return !Session_IsReconnecting(core->session);
}

void
GameCore_PauseLogin(
    struct GameCore* core,
    int seconds,
    bool left_another_world)
{
    assert(seconds >= 0);
    TORIRS_LOG("login: the server wants the client to come again in %d s\n", seconds);
    Session_AbortLogin(core->session);
    core->login.paused_until = core->step_count + (uint64_t)seconds * STEPS_PER_SECOND;
    core->login.seconds_shown = left_another_world ? seconds : -1;
}

bool
GameCore_IsLoginPaused(struct GameCore* core)
{
    uint64_t const until = core->login.paused_until;
    bool const paused = core->step_count < until;
    int const seconds = paused ? (int)((until - core->step_count - 1) / STEPS_PER_SECOND) : -1;

    if( core->login.seconds_shown != seconds && core->login.seconds_shown >= 0 )
    {
        core->login.seconds_shown = seconds;
        GameCore_ShowLoginPause(core, seconds);
    }
    return paused;
}

/* ---- begun and given up ---- */

/* By the revision's table: the one place where it is asked. */
static struct ToriRS_Task*
create_login_task(
    struct GameCore* core,
    struct SessionAccount const* account)
{
    struct NetLoginVTable const* const kind = core->protocol->login;

    if( kind == &g_login_osrs_vtable )
        return CreateTask_LoginOsrs(core, account);
    if( kind == &g_login_os1_vtable )
        return CreateTask_LoginOsrs1(core, account);
    assert((!kind || kind == &g_login_lc225_vtable) && "there is no fourth kind");
    return CreateTask_LoginLostCity(core, account);
}

static void
start_login(
    struct GameCore* core,
    struct SessionAccount const* account)
{
    assert(!core->login.task);
    assert(!Session_IsInGame(core->session));
    core->login.task = create_login_task(core, account);
    GameCoreScheduler_StartTask(core->scheduler, core->login.task);
}

static void
log_in(
    struct GameCore* core,
    char const* user,
    char const* secret,
    bool with_token)
{
    struct SessionAccount account = { .with_token = with_token };

    assert(user);
    assert(user[0]);
    assert(secret);
    snprintf(account.user, sizeof(account.user), "%s", user);
    snprintf(account.secret, sizeof(account.secret), "%s", secret);
    start_login(core, &account);
}

void
GameCore_LogIn(
    struct GameCore* core,
    char const* user,
    char const* password)
{
    log_in(core, user, password, false);
}

void
GameCore_LogInWithToken(
    struct GameCore* core,
    char const* user,
    char const* token)
{
    log_in(core, user, token, true);
}

bool
GameCore_ResumeEarlierSession(struct GameCore* core)
{
    struct GameConfig* const config = &core->config;
    char const* const text = config->session_key;
    char const* words;
    struct SessionKey key;

    config->session_key = NULL;
    if( !text )
        return false;
    if( !config->user || !config->user[0] || !SessionKey_ReadText(text, &key) ||
        !Session_CanResumeFromKey(core->session) )
    {
        TORIRS_ERR("login: the key of the session is good for nothing here: a login as ever\n");
        return false;
    }
    Session_ResumeFromKey(core->session, config->user, &key);
    config->user =
        NULL; /* if the server refuses, the form is empty, and nobody logs in by himself */
    words = RS_LoginReplies_String(&core->revision->texts, "reconnecting");
    GameCore_SetLoadingPercent(core, 100);
    GameCore_ShowTextScreen(core, words ? words : "");
    return true;
}

/* The link of the attempt before is not closed first: the new one takes its place. */
void
GameCore_RetryLogin(struct GameCore* core)
{
    struct SessionAccount const same = { .user = "" };

    if( core->login.task )
        GameCoreScheduler_CancelTask(core->scheduler, core->login.task);
    start_login(core, &same);
}

void
GameCore_CancelLogin(struct GameCore* core)
{
    if( !core->login.task )
        return;
    GameCoreScheduler_CancelTask(core->scheduler, core->login.task);
    Session_AbortLogin(core->session);
}

bool
GameCore_IsLoggingIn(struct GameCore const* core)
{
    return core->login.task != NULL;
}

/* ---- */

void
GameCore_InitLogin(struct GameCore* core)
{
    ToriRS_TriggerOwner_Init(&core->login.server, TORIRS_OWNER_EXTERNAL, "the server");
    ToriRS_Trigger_Init(&core->login.link_event, "bytes, or another state of the link");
    ToriRS_Trigger_Prime(&core->login.link_event, &core->login.server);
}

void
GameCore_DestroyLogin(struct GameCore* core)
{
    assert(!core->login.task);
    ToriRS_Trigger_Retire(&core->login.link_event);
}

void
GameCore_HandleNetCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int bytes)
{
    Session_HandleNetCommand(core->session, type, payload, bytes);
    if( !core->login.task )
        return;
    ToriRS_Trigger_Fire(&core->login.link_event);
    ToriRS_Trigger_Prime(&core->login.link_event, &core->login.server);
}
