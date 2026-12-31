/* The login of Old School's launch build (osrs1, February 2013), from the dial to the game stream:
 * login_step says it all in its order. As the client's own (jagex3/client/Client.java, loginPoll);
 * but that one also tries a second port when nobody answers. */
#include "game/core.h"
#include "game/login.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/login/login_os1_messages.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_LoginOsrs1
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct SessionAccount account; /* no user: a session that was lost is dialled again */
    /* The last one. LOGIN_OS1_ANSWER_NEEDS_MORE: the link was closed before it was all here. */
    struct LoginOs1Answer answer;
    bool dials_again;
    bool has_retried;
};

/* ---- the steps ---- */

static void
send_hello(struct Task_LoginOsrs1* self)
{
    uint8_t bytes[LOGIN_OS1_WRITTEN_MAX];

    Session_SendLoginBytes(self->core->session, bytes, login_os1_write_hello(bytes));
}

/* False: it is not all here, and more can come. */
static bool
read_hello_answer(struct Task_LoginOsrs1* self)
{
    struct Session* const session = self->core->session;
    int count;
    uint8_t const* const bytes = Session_LoginBytes(session, &count);

    self->answer = login_os1_read_hello_answer(bytes, count);
    if( self->answer.kind == LOGIN_OS1_ANSWER_NEEDS_MORE )
        return !Session_IsLoggingIn(session);
    Session_DropLoginBytes(session, self->answer.used);
    return true;
}

/* As read_hello_answer. */
static bool
read_answer(struct Task_LoginOsrs1* self)
{
    struct Session* const session = self->core->session;
    int count;
    uint8_t const* const bytes = Session_LoginBytes(session, &count);

    self->answer = login_os1_read_answer(bytes, count);
    return self->answer.kind != LOGIN_OS1_ANSWER_NEEDS_MORE || !Session_IsLoggingIn(session);
}

/* The server may want the client to come again: after a while, or at once, but that only once. */
static void
plan_next_attempt(struct Task_LoginOsrs1* self)
{
    bool const retries = self->answer.kind == LOGIN_OS1_ANSWER_RETRY && !self->has_retried;
    bool const waits = self->answer.kind == LOGIN_OS1_ANSWER_HOP;

    self->dials_again = (retries || waits) && GameCore_LoginMayDialAgain(self->core);
    if( !self->dials_again )
        return;
    self->has_retried = self->has_retried || retries;
    GameCore_PauseLogin(self->core, self->answer.wait_seconds, waits);
}

/* What the title says is by the number: the server's, or that there was no connection. */
static void
report_failure(struct Task_LoginOsrs1* self)
{
    if( self->answer.kind == LOGIN_OS1_ANSWER_NEEDS_MORE )
    {
        TORIRS_LOG("login: the link was closed\n");
        Session_FailLogin(self->core->session, SESSION_REPLY_NO_CONNECTION);
        return;
    }
    Session_FailLogin(self->core->session, self->answer.code);
}

static void
finish_login(struct Task_LoginOsrs1* self)
{
    struct LoginOs1Answer const* const answer = &self->answer;
    /* It is an answer to one who asks for a lost session alone. */
    bool const taken_up_again =
        answer->kind == LOGIN_OS1_ANSWER_RECONNECT_OK && !Session_IsNewLogin(self->core->session);
    struct SessionAccepted const accepted = {
        .bytes = answer->used,
        .taken_up_again = taken_up_again,
        .player = { .slot = answer->local_index,
                   .staff_mod_level = answer->staff_mod_level,
                   .member = answer->member != 0 },
    };

    if( answer->kind == LOGIN_OS1_ANSWER_OK || taken_up_again )
        GameCore_AcceptLogin(self->core, &accepted);
    else
        report_failure(self);
}

static enum ToriRS_TaskStep
login_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LoginOsrs1* const self = (struct Task_LoginOsrs1*)task;

    PT_BEGIN(&self->pt);
    do
    {
        GameCore_DialLogin(self->core, &self->account);
        send_hello(self); /* the link keeps it until it is up */
        while( !read_hello_answer(self) )
            AWAIT_LINK_EVENT(self);
        if( self->answer.kind == LOGIN_OS1_ANSWER_GO_ON )
        {
            TASK_YIELD_IF_SPENT(self);
            Session_SendOsrs1LoginRequest(self->core->session);
            while( !read_answer(self) )
                AWAIT_LINK_EVENT(self);
        }
        plan_next_attempt(self);
        while( self->dials_again && GameCore_IsLoginPaused(self->core) )
            TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
    } while( self->dials_again );
    finish_login(self);
    PT_END(&self->pt);
}

/* ---- */

static void
login_free(struct ToriRS_Task* task)
{
    struct Task_LoginOsrs1* const self = (struct Task_LoginOsrs1*)task;

    self->core->login.task = NULL;
    ToriMem_Free(ToriMem_Net(), self);
}

struct ToriRS_Task*
CreateTask_LoginOsrs1(
    struct GameCore* core,
    struct SessionAccount const* account)
{
    static struct ToriRS_TaskVTable const k_login = { .step = login_step, .free = login_free };
    struct Task_LoginOsrs1* const self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_login;
    snprintf(self->task.name, sizeof(self->task.name), "Login osrs1");
    self->core = core;
    self->account = *account;
    PT_INIT(&self->pt);
    return &self->task;
}
