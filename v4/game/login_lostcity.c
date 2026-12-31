/* The login of 2004 (rs225, rs245_2, rs254, rs289: LostCity's), from the dial to the game stream:
 * login_step says it all in its order. As the clients' own (LostCity_JavaClient, Client.login). */
#include "game/core.h"
#include "game/login.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/login/login_lc.h"
#include "net/login/login_lc_messages.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Task_LoginLostCity
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct SessionAccount account; /* no user: a session that was lost is dialled again */
    bool is_rs225;                 /* nobody says hello */
    enum AnswerForm
    {
        ANSWER_OF_225,
        ANSWER_OF_245, /* one byte, with his rank in it */
        ANSWER_OF_254  /* and since then */
    } form;
    /* The last one. LOGIN_LC_ANSWER_NEEDS_MORE: the link was closed before it was all here. */
    struct LoginLcAnswer answer;
    bool dials_again;
};

/* ---- the steps ---- */

/* `answer` was read of the bytes that are here. False: it is not all here, and more can come. */
static bool
take_answer(
    struct Task_LoginLostCity* self,
    struct LoginLcAnswer answer)
{
    self->answer = answer;
    if( answer.kind == LOGIN_LC_ANSWER_NEEDS_MORE )
        return !Session_IsLoggingIn(self->core->session);
    /* The game stream begins with one that lets the player in (Session_EnterGame). */
    if( answer.kind != LOGIN_LC_ANSWER_OK && answer.kind != LOGIN_LC_ANSWER_RECONNECT_OK )
        Session_DropLoginBytes(self->core->session, answer.used);
    return true;
}

static bool
read_hello_answer(struct Task_LoginLostCity* self)
{
    int count;
    uint8_t const* const bytes = Session_LoginBytes(self->core->session, &count);

    return take_answer(self, login_lc_read_hello_answer(bytes, count));
}

static bool
read_server_seed(struct Task_LoginLostCity* self)
{
    int count;
    uint8_t const* const bytes = Session_LoginBytes(self->core->session, &count);

    return take_answer(self, login_lc_read_server_seed(bytes, count));
}

/* Client.java of 244 and 245.2, login(). */
static struct LoginLcAnswer
read_answer_of_245(
    uint8_t const* bytes,
    int count)
{
    enum
    {
        OK = 2,
        OK_MODERATOR = 18,
        OK_STAFF = 19
    };
    int const code = count > 0 ? bytes[0] : -1;

    if( code != OK && code != OK_MODERATOR && code != OK_STAFF )
        return login_lc_read_answer(bytes, count); /* the others are the same since */
    return (struct LoginLcAnswer){
        .kind = LOGIN_LC_ANSWER_OK,
        .used = 1,
        .code = code,
        .staff_mod_level = code == OK ? 0 : code - OK_MODERATOR + 1,
    };
}

static bool
read_answer(struct Task_LoginLostCity* self)
{
    int count;
    uint8_t const* const bytes = Session_LoginBytes(self->core->session, &count);

    switch( self->form )
    {
    case ANSWER_OF_225:
        return take_answer(self, login_lc225_read_answer(bytes, count));
    case ANSWER_OF_245:
        return take_answer(self, read_answer_of_245(bytes, count));
    case ANSWER_OF_254:
        break;
    }
    return take_answer(self, login_lc_read_answer(bytes, count));
}

/* The server may want the client to come again after a while. False: how long is not here yet, and
 * can come. */
static bool
plan_next_attempt(struct Task_LoginLostCity* self)
{
    struct Session* const session = self->core->session;
    int seconds = LOGIN_LC_TRY_AGAIN_SECONDS;
    int count;
    uint8_t const* const bytes = Session_LoginBytes(session, &count);

    self->dials_again = false;
    if( self->answer.kind != LOGIN_LC_ANSWER_TRY_AGAIN && self->answer.kind != LOGIN_LC_ANSWER_HOP )
        return true;
    if( !GameCore_LoginMayDialAgain(self->core) )
        return true;
    if( self->answer.kind == LOGIN_LC_ANSWER_HOP )
        seconds = login_lc_read_hop_seconds(bytes, count);
    if( seconds < 0 )
        return !Session_IsLoggingIn(session);
    self->dials_again = true;
    GameCore_PauseLogin(self->core, seconds, self->answer.kind == LOGIN_LC_ANSWER_HOP);
    return true;
}

/* LostCity says "client out of date" of three things. */
static void
explain_out_of_date(struct GameProtoRevTable const* rev)
{
    bool has_checksums = false;

    for( int i = 0; i < 9; i++ )
        has_checksums = has_checksums || rev->jag_checksum[i] != 0;
    TORIRS_ERR(
        "login: refused, game updated: this client is version %d and says %s; it is that, or the "
        "server has packed its cache anew since, or the login's RSA key is not the server's\n",
        rev->client_version,
        has_checksums ? "the checksums that it was given" : "NO checksums: nobody read /crc");
}

/* What the title says is by the number: the server's, or that there was no connection. */
static void
report_failure(struct Task_LoginLostCity* self)
{
    if( self->answer.kind == LOGIN_LC_ANSWER_NEEDS_MORE )
    {
        TORIRS_LOG("login: the link was closed\n");
        Session_FailLogin(self->core->session, SESSION_REPLY_NO_CONNECTION);
        return;
    }
    if( self->answer.code == 6 )
        explain_out_of_date(Session_Writer(self->core->session)->rev);
    Session_FailLogin(self->core->session, self->answer.code);
}

static void
finish_login(struct Task_LoginLostCity* self)
{
    struct LoginLcAnswer const* const answer = &self->answer;
    struct SessionAccepted const accepted = {
        .bytes = answer->used,
        .taken_up_again = answer->kind == LOGIN_LC_ANSWER_RECONNECT_OK,
        .player = { .slot = -1, .staff_mod_level = answer->staff_mod_level },
    };

    if( answer->kind == LOGIN_LC_ANSWER_OK || answer->kind == LOGIN_LC_ANSWER_RECONNECT_OK )
        GameCore_AcceptLogin(self->core, &accepted);
    else
        report_failure(self);
}

static enum ToriRS_TaskStep
login_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LoginLostCity* const self = (struct Task_LoginLostCity*)task;

    PT_BEGIN(&self->pt);
    do
    {
        GameCore_DialLogin(self->core, &self->account);
        self->answer.kind = LOGIN_LC_ANSWER_GO_ON;
        if( !self->is_rs225 )
        {
            Session_SendLostCityHello(self->core->session); /* the link keeps it until it is up */
            while( !read_hello_answer(self) )
                AWAIT_LINK_EVENT(self);
        }
        if( self->answer.kind == LOGIN_LC_ANSWER_GO_ON )
            while( !read_server_seed(self) )
                AWAIT_LINK_EVENT(self);
        if( self->answer.kind == LOGIN_LC_ANSWER_SERVER_SEED )
        {
            TASK_YIELD_IF_SPENT(self);
            Session_SendLostCityLoginRequest(self->core->session, self->answer.server_seed);
            while( !read_answer(self) )
                AWAIT_LINK_EVENT(self);
        }
        while( !plan_next_attempt(self) )
            AWAIT_LINK_EVENT(self);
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
    struct Task_LoginLostCity* const self = (struct Task_LoginLostCity*)task;

    self->core->login.task = NULL;
    ToriMem_Free(ToriMem_Net(), self);
}

struct ToriRS_Task*
CreateTask_LoginLostCity(
    struct GameCore* core,
    struct SessionAccount const* account)
{
    static struct ToriRS_TaskVTable const k_login = { .step = login_step, .free = login_free };
    struct Task_LoginLostCity* const self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_login;
    snprintf(self->task.name, sizeof(self->task.name), "Login 2004");
    self->core = core;
    self->account = *account;
    self->is_rs225 = core->revision->protocol->login == &g_login_lc225_vtable;
    self->form = self->is_rs225                            ? ANSWER_OF_225
                 : core->revision->protocol->number <= 245 ? ANSWER_OF_245
                                                           : ANSWER_OF_254;
    PT_INIT(&self->pt);
    return &self->task;
}
