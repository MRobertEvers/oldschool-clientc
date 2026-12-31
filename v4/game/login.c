/* The login, from the dial to the game stream, as one Task: login_step says it all in its order. */
#include "game/core.h"
#include "game/login_part.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/login/login_osrs.h"
#include "net/net.h"
#include "net/pow_sha256.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    /* Of a proof of work's candidates, in one piece: 0.8 ms on a Moto X, 0.1 ms on a Mac. A real
     * server's takes 260,000 of them on average. */
    CANDIDATES = 512
};

struct Task_Login
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct SessionAccount account; /* no user: a session that was lost is dialled again */
    int32_t seed[4];
    uint64_t session_id;
    /* The last one. LOGIN_OSRS_ANSWER_NEEDS_MORE: the link was closed before it was all here. */
    struct LoginOsrsAnswer answer;
    struct pow_sha256_search search;
    bool solved;
    uint64_t solution;
};

/* ---- the steps ---- */

static void
dial(struct Task_Login* self)
{
    struct Session* const session = self->core->session;

    if( self->account.user[0] )
        Session_Dial(session, &self->account);
    else
        Session_DialAgain(session);
    memset(&self->account, 0, sizeof(self->account)); /* the network keeps them, for the redial */
}

static void
send_hello(struct Task_Login* self)
{
    uint8_t bytes[LOGIN_OSRS_WRITTEN_MAX];

    Session_SendLoginBytes(self->core->session, bytes, login_osrs_write_hello(bytes));
}

/* False: it is not all here, and more can come. */
static bool
read_session_id(struct Task_Login* self)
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

/* With the RSA step, 0.7 ms on a Moto X. */
static void
send_request(struct Task_Login* self)
{
    struct ToriRS_Network* const net = Session_Network(self->core->session);
    struct LoginOsrsRequest request = login_osrs_request_from(net);
    uint8_t bytes[LOGIN_OSRS_WRITTEN_MAX];
    int count;

    login_osrs_make_seed(net, self->seed);
    request.seed = self->seed;
    request.session_id = self->session_id;
    if( login_osrs_can_present_seed(net) )
        request.prev_seed = net->prev_seed;
    count = login_osrs_write_request(&request, bytes);
    assert(count > 0 && "the world's RSA key encrypts");
    Session_SendLoginBytes(self->core->session, bytes, count);
}

/* As read_session_id. A search begins here, for its salt is among the bytes. */
static bool
read_answer(struct Task_Login* self)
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
must_try_more(struct Task_Login const* self)
{
    return !self->solved && self->answer.work.type == 0 &&
           self->search.next < LOGIN_OSRS_POW_MAX_ATTEMPTS &&
           Session_IsLoggingIn(self->core->session);
}

static void
try_candidates(struct Task_Login* self)
{
    self->solved = pow_sha256_search_try(&self->search, CANDIDATES, &self->solution);
}

static void
send_proof_of_work(struct Task_Login* self)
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
report_failure(struct Task_Login* self)
{
    struct LoginOsrsAnswer const* const answer = &self->answer;
    struct ToriRS_Network const* const net = Session_Network(self->core->session);
    bool const closed = !Session_IsLoggingIn(self->core->session);
    int reply = TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED;

    switch( closed && answer->kind != LOGIN_OSRS_ANSWER_REFUSED ? LOGIN_OSRS_ANSWER_NEEDS_MORE
                                                                : answer->kind )
    {
    case LOGIN_OSRS_ANSWER_REFUSED:
        reply = answer->code;
        if( reply == OSRS_LOGINRES_CLIENT_OUT_OF_DATE )
            TORIRS_ERR(
                "login: refused, game updated: this client is %s/%s; the world's own log says "
                "what it is\n",
                net->rev->name,
                net->pack_revconfig);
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
finish_login(struct Task_Login* self)
{
    struct Session* const session = self->core->session;
    bool const accepted = self->answer.kind == LOGIN_OSRS_ANSWER_OK ||
                          self->answer.kind == LOGIN_OSRS_ANSWER_RECONNECT_OK;

    if( !accepted )
        report_failure(self);
    else if( Session_IsLoggingIn(session) )
        Session_EnterGame(session, self->seed, &self->answer);
    else /* and closed at once */
        Session_FailLogin(session, TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED);
}

#define AWAIT_LINK_EVENT(self)                                                                     \
    TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, &self->core->login.link_event)

static enum ToriRS_TaskStep
login_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Login* const self = (struct Task_Login*)task;
    struct Session* const session = self->core->session;

    PT_BEGIN(&self->pt);
    dial(self);
    while( Session_IsLoggingIn(session) && !Session_IsLinkUp(session) )
        AWAIT_LINK_EVENT(self);
    send_hello(self);
    while( !read_session_id(self) )
        AWAIT_LINK_EVENT(self);
    if( self->answer.kind == LOGIN_OSRS_ANSWER_SESSION_ID )
    {
        TASK_YIELD_IF_SPENT(self);
        send_request(self);
        while( !read_answer(self) )
            AWAIT_LINK_EVENT(self);
    }
    while( self->answer.kind == LOGIN_OSRS_ANSWER_PROOF_OF_WORK )
    {
        while( must_try_more(self) )
        {
            TASK_YIELD_IF_SPENT(self);
            try_candidates(self);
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

/* ---- begun and given up ---- */

static void
login_free(struct ToriRS_Task* task)
{
    struct Task_Login* const self = (struct Task_Login*)task;

    self->core->login.task = NULL;
    ToriMem_Free(ToriMem_Net(), self);
}

static void
start_login(
    struct GameCore* core,
    struct SessionAccount const* account)
{
    static struct ToriRS_TaskVTable const k_login = { .step = login_step, .free = login_free };
    char const* const revision = Session_Network(core->session)->rev->name;
    struct Task_Login* const self = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*self));

    assert(self);
    assert(!core->login.task);
    assert(!Session_IsInGame(core->session));
    assert(GameProtoRev_ByName(revision)->login == &g_login_osrs_vtable && "no other is spoken");
    self->task.vtable = &k_login;
    snprintf(self->task.name, sizeof(self->task.name), "Login");
    self->core = core;
    self->account = *account;
    PT_INIT(&self->pt);
    core->login.task = &self->task;
    GameCoreScheduler_Start(core->scheduler, &self->task);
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

/* The link of the attempt before is not closed first: the new one takes its place. */
void
GameCore_LogInAgain(struct GameCore* core)
{
    struct SessionAccount const same = { .user = "" };

    if( core->login.task )
        GameCoreScheduler_Cancel(core->scheduler, core->login.task);
    start_login(core, &same);
}

void
GameCore_CancelLogin(struct GameCore* core)
{
    if( !core->login.task )
        return;
    GameCoreScheduler_Cancel(core->scheduler, core->login.task);
    Session_GiveUpLogin(core->session);
}

bool
GameCore_IsLoggingIn(struct GameCore const* core)
{
    return core->login.task != NULL;
}

/* ---- */

void
GameCore_OpenLogin(struct GameCore* core)
{
    struct LoginPart* const part = &core->login;

    ToriRS_TriggerOwner_Init(&part->server, TORIRS_OWNER_EXTERNAL, "the server");
    ToriRS_Trigger_Init(&part->link_event, "bytes, or another state of the link");
    ToriRS_Trigger_Prime(&part->link_event, &part->server);
}

void
GameCore_CloseLogin(struct GameCore* core)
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
    struct LoginPart* const part = &core->login;

    Session_HandleNetCommand(core->session, type, payload, bytes);
    if( !part->task )
        return;
    ToriRS_Trigger_Fire(&part->link_event);
    ToriRS_Trigger_Prime(&part->link_event, &part->server);
}
