/* The login of osrs222 and later, from the dial to the game stream: login_step says it all in its
 * order. */
#include "game/core.h"
#include "game/login.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/login/login_osrs_messages.h"
#include "net/pow_sha256.h"
#include "revision/revision.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    /* Of a proof of work's candidates, in one piece: 0.8 ms on a Moto X, 0.1 ms on a Mac. A real
     * server's takes 260,000 of them on average. */
    POW_CANDIDATES_PER_STEP = 512
};

struct Task_LoginOsrs
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct SessionAccount account; /* no user: a session that was lost is dialled again */
    uint64_t session_id;
    /* The last one. LOGIN_OSRS_ANSWER_NEEDS_MORE: the link was closed before it was all here. */
    struct LoginOsrsAnswer answer;
    struct pow_sha256_search search;
    bool solved;
    uint64_t solution;
};

/* ---- the steps ---- */

static void
send_hello(struct Task_LoginOsrs* self)
{
    uint8_t bytes[LOGIN_OSRS_WRITTEN_MAX];

    Session_SendLoginBytes(self->core->session, bytes, login_osrs_write_hello(bytes));
}

/* False: it is not all here, and more can come. */
static bool
read_session_id(struct Task_LoginOsrs* self)
{
    struct Session* const session = self->core->session;
    int count;
    uint8_t const* const bytes = Session_LoginBytes(session, &count);

    self->answer = login_osrs_read_session_id(bytes, count);
    if( self->answer.kind == LOGIN_OSRS_ANSWER_NEEDS_MORE )
        return !Session_IsLoggingIn(session);
    self->session_id = self->answer.session_id;
    Session_DropLoginBytes(session, self->answer.used);
    return true;
}

/* As read_session_id. A search begins here, for its salt is among the bytes. */
static bool
read_answer(struct Task_LoginOsrs* self)
{
    struct Session* const session = self->core->session;
    struct LoginOsrsAnswer* const answer = &self->answer;
    int count;
    uint8_t const* const bytes = Session_LoginBytes(session, &count);

    *answer = login_osrs_read_answer(bytes, count);
    if( answer->kind == LOGIN_OSRS_ANSWER_NEEDS_MORE )
        return !Session_IsLoggingIn(session);
    if( answer->kind != LOGIN_OSRS_ANSWER_PROOF_OF_WORK )
        return true;
    self->search.next = 0;
    if( answer->work.type == 0 )
        pow_sha256_search_begin(
            &self->search,
            answer->work.version,
            answer->work.difficulty,
            answer->work.salt,
            (size_t)answer->work.salt_len);
    self->solved = false;
    Session_DropLoginBytes(session, answer->used);
    return true;
}

static bool
is_search_unfinished(struct Task_LoginOsrs const* self)
{
    return !self->solved && self->answer.work.type == 0 &&
           self->search.next < LOGIN_OSRS_POW_MAX_ATTEMPTS &&
           Session_IsLoggingIn(self->core->session);
}

static void
search_proof_of_work(struct Task_LoginOsrs* self)
{
    self->solved = pow_sha256_search_try(&self->search, POW_CANDIDATES_PER_STEP, &self->solution);
}

static void
send_proof_of_work(struct Task_LoginOsrs* self)
{
    uint8_t bytes[LOGIN_OSRS_WRITTEN_MAX];

    TORIRS_LOG(
        "login: a proof of work of %d bits, found at %llu\n",
        self->answer.work.difficulty,
        (unsigned long long)self->solution);
    Session_SendLoginBytes(
        self->core->session, bytes, login_osrs_write_proof_of_work(self->solution, bytes));
}

/* What the title says is by the number: the server's, or that there was no connection. */
static void
report_failure(struct Task_LoginOsrs* self)
{
    struct LoginOsrsAnswer const* const answer = &self->answer;
    struct Revision const* const revision = self->core->revision;
    bool const closed = !Session_IsLoggingIn(self->core->session);
    int reply = SESSION_REPLY_NO_CONNECTION;

    switch( closed && answer->kind != LOGIN_OSRS_ANSWER_REFUSED ? LOGIN_OSRS_ANSWER_NEEDS_MORE
                                                                : answer->kind )
    {
    case LOGIN_OSRS_ANSWER_REFUSED:
        reply = answer->code;
        if( reply == OSRS_LOGINRES_CLIENT_OUT_OF_DATE )
            TORIRS_ERR(
                "login: refused, game updated: this client is %s/%s; the world's own log says "
                "what it is\n",
                self->core->protocol->name,
                revision->pack[0] ? revision->pack : OSRS_LOGIN_PACK_NONE);
        break;
    case LOGIN_OSRS_ANSWER_NO_SESSION:
        TORIRS_ERR("login: the server takes no login, status %d\n", answer->code);
        break;
    case LOGIN_OSRS_ANSWER_PROOF_OF_WORK:
        TORIRS_ERR(
            "login: a proof of work was not solved: type %d, version %d, %d bits, %llu tries\n",
            answer->work.type,
            answer->work.version,
            answer->work.difficulty,
            (unsigned long long)self->search.next);
        break;
    case LOGIN_OSRS_ANSWER_TOO_LARGE:
        TORIRS_ERR("login: answer %d has %d bytes: too many\n", answer->code, answer->used);
        break;
    default:
        TORIRS_LOG("login: the link was closed\n");
        break;
    }
    Session_FailLogin(self->core->session, reply);
}

static void
finish_login(struct Task_LoginOsrs* self)
{
    struct LoginOsrsAnswer const* const answer = &self->answer;
    struct SessionAccepted const accepted = {
        .bytes = answer->used,
        .resumed = answer->kind == LOGIN_OSRS_ANSWER_RECONNECT_OK,
        .player = { .slot = answer->local_index,
                   .staff_mod_level = answer->staff_mod_level,
                   .member = answer->member != 0 },
        .player_info = answer->player_info,
        .player_info_bytes = answer->player_info_len,
    };

    if( answer->kind == LOGIN_OSRS_ANSWER_OK || answer->kind == LOGIN_OSRS_ANSWER_RECONNECT_OK )
        GameCore_CompleteLogin(self->core, &accepted);
    else
        report_failure(self);
}

static enum ToriRS_TaskStep
login_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_LoginOsrs* const self = (struct Task_LoginOsrs*)task;

    PT_BEGIN(&self->pt);
    GameCore_ConnectLogin(self->core, &self->account);
    send_hello(self); /* the link keeps it until it is up */
    while( !read_session_id(self) )
        AWAIT_LINK_EVENT(self);
    if( self->answer.kind == LOGIN_OSRS_ANSWER_SESSION_ID )
    {
        TASK_YIELD_IF_SPENT(self);
        Session_SendOsrsLoginRequest(self->core->session, self->session_id);
        if( !Session_IsNewLogin(self->core->session) )
            GameCore_KeepSessionKey(self->core);
        while( !read_answer(self) )
            AWAIT_LINK_EVENT(self);
    }
    while( self->answer.kind == LOGIN_OSRS_ANSWER_PROOF_OF_WORK )
    {
        while( is_search_unfinished(self) )
        {
            TASK_YIELD_IF_SPENT(self);
            search_proof_of_work(self);
        }
        if( !self->solved )
            break;
        send_proof_of_work(self);
        while( !read_answer(self) )
            AWAIT_LINK_EVENT(self);
    }
    finish_login(self);
    PT_END(&self->pt);
}

/* ---- */

static void
login_free(struct ToriRS_Task* task)
{
    struct Task_LoginOsrs* const self = (struct Task_LoginOsrs*)task;

    self->core->login.task = NULL;
    ToriMem_Free(ToriMem_Net(), self);
}

struct ToriRS_Task*
CreateTask_LoginOsrs(
    struct GameCore* core,
    struct SessionAccount const* account)
{
    static struct ToriRS_TaskVTable const k_login = { .step = login_step, .free = login_free };
    struct Task_LoginOsrs* const self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_login;
    snprintf(self->task.name, sizeof(self->task.name), "Login");
    self->core = core;
    self->account = *account;
    PT_INIT(&self->pt);
    return &self->task;
}
