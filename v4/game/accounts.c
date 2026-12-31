#include "game/account_part.h"
#include "game/core.h"
#include "game/rs_title_accounts.h"
#include "game/task_accounts_io.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "session/session.h"
#include "title/title.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

_Static_assert(
    TITLE_ACCOUNTS_MAX == RS_TITLE_ACCOUNT_CARDS,
    "the title has room for as many as v3 finds");

void
GameCore_OpenAccounts(struct GameCore* core)
{
    assert(!core->accounts);
    if( !core->revision->manifest.auth_oauth || core->config.recorded_protocol )
        return;
    core->accounts = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*core->accounts));
    assert(core->accounts);
    RS_TitleAccounts_Init(core->accounts, true, core->config.accounts);
}

void
GameCore_CloseAccounts(struct GameCore* core)
{
    if( !core->accounts )
        return;
    /* A token that has just come is written. */
    (void)GameCoreScheduler_RunSlice(core->scheduler, 0, true);
}

/* On the strand, so that two saves are written in the order in which they were posted. */
static void
save_accounts(struct GameCore* core)
{
    struct RS_TitleAccounts const* const a = core->accounts;

    if( a->path )
        Strand_Post(core->startup, CreateTask_AccountsSave(&a->device, a->path));
}

/* From the list alone. True: it was in it. */
static bool
forget_account(
    struct GameCore* core,
    char const* name)
{
    int const at = RS_Accounts_Find(&core->accounts->device, name);

    if( at >= 0 )
        RS_Accounts_Forget(&core->accounts->device, at);
    return at >= 0;
}

/* The title lists the accounts as they are now. `chosen`: whom Play Now is for; NULL: no change. */
static void
update_title_accounts(
    struct GameCore* core,
    char const* chosen)
{
    struct RS_TitleAccounts* const a = core->accounts;
    char const* names[TITLE_ACCOUNTS_MAX];
    int at = -1;
    int count;

    RS_TitleAccounts_BuildCards(a);
    count = RS_TitleAccounts_CardCount(a);
    for( int i = 0; i < count; i++ )
    {
        names[i] = RS_TitleAccounts_CardName(a, i);
        at = chosen && strcmp(names[i], chosen) == 0 ? i : at;
    }
    if( core->title.title )
        Title_SetAccounts(core->title.title, names, count, at);
}

static char const*
get_revision_string(
    struct GameCore const* core,
    char const* name)
{
    return RS_LoginReplies_String(&core->revision->words, name);
}

/* ---- a sign-in ---- */

struct Task_Account
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int requests;     /* v3's Task that sends them: 1 until it has ended */
    bool token_saved; /* the new refresh token */
};

static void
free_account_task(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_Task*
create_account_task(
    struct GameCore* core,
    struct ToriRS_TaskVTable const* table,
    char const* name)
{
    struct Task_Account* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = table;
    snprintf(self->task.name, sizeof(self->task.name), "%s", name);
    self->core = core;
    PT_INIT(&self->pt);
    return &self->task;
}

/* The first answer has a new refresh token, and the old one is spent. It is saved before the second
 * answer comes: v3 saves it only after both, and loses the account if the second one fails. False:
 * there is no new one yet. */
static bool
save_refresh_token(struct GameCore* core)
{
    struct RS_AccountSignIn const* const in = &core->accounts->signin;

    if( !in->new_refresh_token[0] || !in->name[0] )
        return false;
    RS_Accounts_Remember(&core->accounts->device, in->name, in->new_refresh_token);
    save_accounts(core);
    update_title_accounts(core, in->name);
    return true;
}

static void
login_with_one_time_token(struct GameCore* core)
{
    struct RS_TitleAccounts* const a = core->accounts;

    if( a->signin.grant == RS_ACCOUNT_SIGNIN_LINK )
    {
        RS_SiteSession_Add(&a->site, a->signin.name);
        if( forget_account(core, a->signin.name) )
            save_accounts(core);
        update_title_accounts(core, NULL);
    }
    Session_LoginWithToken(core->session, a->signin.name, a->signin.otl);
}

/* The title says why, in the server's words. */
static void
handle_refused_sign_in(struct GameCore* core)
{
    struct RS_AccountSignIn const* const in = &core->accounts->signin;
    struct Title* const title = core->title.title;

    TORIRS_LOG("login: account server refused the sign-in: %s\n", in->error);
    if( !in->refresh_refused )
    {
        Title_Say(title, -1, in->error, NULL, NULL);
        return;
    }
    if( forget_account(core, in->username) )
        save_accounts(core);
    update_title_accounts(core, NULL);
    if( RS_SiteSession_Find(&core->accounts->site, in->username) >= 0 )
    {
        /* It was linked to the site's login since: that one plays it. */
        Title_Say(title, -1, in->error, NULL, NULL);
        return;
    }
    Title_SetFields(title, in->username, NULL);
    Title_Say(
        title, RS_TITLE_LOGIN_FORM, "Your session has expired.", "Please log in again.", NULL);
}

static enum ToriRS_TaskStep
run_sign_in(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Account* const self = (struct Task_Account*)task;
    struct GameCore* const core = self->core;
    struct RS_AccountSignIn* const in = &core->accounts->signin;

    PT_BEGIN(&self->pt);
    (void)Task_Spawn(task, CreateTask_AccountSignIn(in), &self->requests);
    while( self->requests > 0 )
    {
        self->token_saved = self->token_saved || save_refresh_token(core);
        TASK_AWAIT_NEXT_FRAME(self, core->scheduler);
    }
    if( !self->token_saved )
        (void)save_refresh_token(core);
    (void)RS_AccountSignIn_TakeAnswer(in);
    if( in->ok )
        login_with_one_time_token(core);
    else
        handle_refused_sign_in(core);
    memset(in, 0, sizeof(*in));
    PT_END(&self->pt);
}

/* `secret`: the password, or the saved refresh token. RS_ACCOUNT_SIGNIN_SITE needs none. */
static void
start_sign_in(
    struct GameCore* core,
    enum RS_AccountSignInGrant grant,
    char const* name,
    char const* secret)
{
    static struct ToriRS_TaskVTable const k_sign_in = { .step = run_sign_in,
                                                        .free = free_account_task };
    struct RS_AccountSignIn* const in = &core->accounts->signin;

    assert(secret || grant == RS_ACCOUNT_SIGNIN_SITE);
    RS_AccountSignIn_Begin(in, grant);
    snprintf(in->username, sizeof(in->username), "%s", name);
    if( grant == RS_ACCOUNT_SIGNIN_REFRESH )
        snprintf(in->refresh_token, sizeof(in->refresh_token), "%s", secret);
    else if( grant != RS_ACCOUNT_SIGNIN_SITE )
        snprintf(in->password, sizeof(in->password), "%s", secret);
    Title_SetFields(core->title.title, NULL, NULL); /* the password is cleared */
    Title_Say(core->title.title, -1, get_revision_string(core, "connecting"), NULL, NULL);
    Strand_Post(core->startup, create_account_task(core, &k_sign_in, "SignIn"));
}

bool
GameCore_IsSigningIn(struct GameCore const* core)
{
    return core->accounts && RS_AccountSignIn_Busy(&core->accounts->signin);
}

/* ---- the title ---- */

/* As v3 (app_title_submit). */
static void
submit_login_form(
    struct GameCore* core,
    char const* name,
    char const* password)
{
    struct RS_SiteSession const* const site = &core->accounts->site;
    int const linked = RS_SiteSession_Find(site, name);
    char question[RS_TITLE_MESSAGE_LEN];

    if( !site->signed_in )
        start_sign_in(core, RS_ACCOUNT_SIGNIN_PASSWORD, name, password);
    else if( linked >= 0 ) /* the server takes no password for it */
        start_sign_in(core, RS_ACCOUNT_SIGNIN_SITE, site->players[linked], NULL);
    else
    {
        snprintf(question, sizeof(question), "Link %s to %s?", name, site->user);
        Title_Say(
            core->title.title,
            RS_TITLE_LINK_PROMPT,
            question,
            "A linked account signs in only from this site login.",
            "Log in signs in with the password, unlinked.");
    }
}

static void
play_account(
    struct GameCore* core,
    int card)
{
    struct RS_TitleAccounts const* const a = core->accounts;
    int at;

    if( card >= RS_TitleAccounts_CardCount(a) )
        return;
    at = RS_TitleAccounts_CardIndex(a, card);
    if( RS_TitleAccounts_CardGrant(a, card) == RS_ACCOUNT_SIGNIN_SITE )
        start_sign_in(core, RS_ACCOUNT_SIGNIN_SITE, a->site.players[at], NULL);
    else
        start_sign_in(
            core,
            RS_ACCOUNT_SIGNIN_REFRESH,
            a->device.list[at].name,
            a->device.list[at].refresh_token);
}

void
GameCore_HandleAccountRequest(
    struct GameCore* core,
    struct TitleRequest const* request)
{
    if( GameCore_IsSigningIn(core) )
        return;
    switch( request->is )
    {
    case TITLE_REQUEST_NONE:
        break;
    case TITLE_REQUEST_LOGIN:
        submit_login_form(core, request->user, request->password);
        break;
    case TITLE_REQUEST_LINK_ACCOUNT:
        start_sign_in(core, RS_ACCOUNT_SIGNIN_LINK, request->user, request->password);
        break;
    case TITLE_REQUEST_LOGIN_UNLINKED:
        start_sign_in(core, RS_ACCOUNT_SIGNIN_PASSWORD, request->user, request->password);
        break;
    case TITLE_REQUEST_PLAY_ACCOUNT:
        play_account(core, request->card);
        break;
    case TITLE_REQUEST_SIGN_OUT:
        /* The accounts of the site's login stay: only its page can sign that one out. */
        if( core->accounts->device.count > 0 )
        {
            RS_Accounts_Init(&core->accounts->device);
            save_accounts(core);
        }
        update_title_accounts(core, NULL);
        Title_Say(core->title.title, -1, NULL, NULL, NULL);
        break;
    }
}

static enum ToriRS_TaskStep
run_load_accounts(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Account* const self = (struct Task_Account*)task;
    struct GameCore* const core = self->core;
    struct RS_TitleAccounts* const a = core->accounts;
    bool forgot = false;

    PT_BEGIN(&self->pt);
    if( RS_TitleAccounts_TakeDeviceLoad(a) )
        TASK_AWAIT_TASK(
            self,
            CreateTask_AccountsLoad(
                &a->device, a->path, RS_AccountsLoad_DoneFlag(&a->device_load)));
    update_title_accounts(core, NULL);
    /* --user, or the manifest's: once. */
    if( core->config.user && core->config.user[0] )
    {
        Title_SetFields(core->title.title, core->config.user, NULL);
        Title_Say(core->title.title, RS_TITLE_LOGIN_FORM, NULL, NULL, NULL);
        submit_login_form(core, core->config.user, core->config.password);
        core->config.user = NULL;
    }
    if( RS_TitleAccounts_TakeSiteLoad(a) )
    {
        TASK_AWAIT_TASK(
            self, CreateTask_SiteSessionLoad(&a->site, RS_AccountsLoad_DoneFlag(&a->site_load)));
        /* When an account is linked, the server revokes its refresh tokens. */
        for( int i = 0; i < a->site.count; i++ )
            forgot |= forget_account(core, a->site.players[i]);
        if( forgot )
            save_accounts(core);
        update_title_accounts(core, NULL);
    }
    PT_END(&self->pt);
}

struct ToriRS_Task*
CreateTask_LoadAccounts(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_load_accounts = { .step = run_load_accounts,
                                                              .free = free_account_task };

    return core->accounts ? create_account_task(core, &k_load_accounts, "LoadAccounts") : NULL;
}
