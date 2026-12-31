/*
 * Signing in with an account server, as a player does it: `make -C v4 test-accounts`. The account
 * server is in here, small and made up, on a socket of this machine: the test says what it answers,
 * and reads what it was asked. The game's own is recorded_server.h. All names, passwords and tokens
 * are made up too, and the file of who has signed in is in a folder of its own.
 */
#include "bootmanifest/bootmanifest.h"
#include "game/account_part.h"
#include "game/game_host.h"
#include "game/loading_box.h"
#include "game/rs_login_replies.h"
#include "game/rs_title_accounts.h"
#include "game/task_accounts_io.h"
#include "interface/interface.h"
#include "mem/torirs_mem_libs.h"
#include "platform/account_server.h"
#include "platform/platform_x_io.h"
#include "platform/sockstream.h"
#include "recorded_server.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "title_hands.h"
#include "toridraw.h"
#include <arpa/inet.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>

#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#define ANN "Ann Example"
#define BOB "bob"
#define PASSWORD "secret77"
#define TICKET "a-made-up-ticket"
#define SLOW_MS 10500 /* longer than v3 waits */

static struct PlatformX_IO* g_px;
static char g_dir[128];
static char g_file[192];     /* of who has signed in */
static char g_manifest[192]; /* MANIFEST with auth=oauth */

/* ---- the account server ---- */

static struct
{
    int listens;
    int client;
    char url[64];
    char got[8192];
    int count;
    /* What was asked: "/oauth/token client_id=..." */
    char requests[64][4096];
    int request_count;
    /* What it does. */
    bool says_nothing;      /* it takes the request, and that is all */
    bool hangs_up;          /* it closes instead of answering */
    char const* plays_with; /* what /game/play answers. NULL: a login */
    char const* site;       /* what /account/players answers. NULL: that nobody is signed in */
    int token;              /* that is good now; its number. 0: none */
    int logins;
} g_accounts = { .listens = -1, .client = -1 };

static void
open_account_server(void)
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t size = sizeof(at);

    g_accounts.listens = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(bind(g_accounts.listens, (struct sockaddr*)&at, sizeof(at)) == 0);
    CHECK(listen(g_accounts.listens, 4) == 0);
    getsockname(g_accounts.listens, (struct sockaddr*)&at, &size);
    fcntl(g_accounts.listens, F_SETFL, O_NONBLOCK);
    snprintf(g_accounts.url, sizeof(g_accounts.url), "http://127.0.0.1:%d", ntohs(at.sin_port));
}

static void
close_connection(void)
{
    if( g_accounts.client >= 0 )
        close(g_accounts.client);
    g_accounts.client = -1;
    g_accounts.count = 0;
}

static void
send_response(
    int status,
    char const* json)
{
    char text[2048];
    int const size = snprintf(
        text,
        sizeof(text),
        "HTTP/1.1 %d Whatever\r\nContent-Type: application/json\r\nContent-Length: "
        "%d\r\nConnection: keep-alive\r\n\r\n%s",
        status,
        (int)strlen(json),
        json);

    /* In two pieces, as a network may have it. */
    CHECK(write(g_accounts.client, text, 40) == 40);
    CHECK(write(g_accounts.client, text + 40, (size_t)size - 40) == size - 40);
    close_connection();
}

static void
answer_token_request(char const* form)
{
    char json[512];
    char held[32];

    snprintf(held, sizeof(held), "refresh_token=made-up-%d", g_accounts.token);
    if( strstr(form, "grant_type=password") ? !strstr(form, "password=" PASSWORD)
                                            : !g_accounts.token || !strstr(form, held) )
    {
        send_response(400, "{\"error\":\"invalid_grant\"}");
        return;
    }
    g_accounts.token++;
    snprintf(
        json,
        sizeof(json),
        "{\"access_token\":\"good for %d&\",\"refresh_token\":\"made-up-%d\",\"name\":\"" ANN "\"}",
        g_accounts.token,
        g_accounts.token);
    send_response(200, json);
}

static void
answer_request(
    char const* route,
    char const* form)
{
    char json[128];

    if( strcmp(route, "/oauth/token") == 0 )
        answer_token_request(form);
    else if( strcmp(route, "/account/players") == 0 )
        send_response(g_accounts.site ? 200 : 401, g_accounts.site ? g_accounts.site : "{}");
    else if( g_accounts.plays_with )
        send_response(400, g_accounts.plays_with);
    else
    {
        snprintf(
            json,
            sizeof(json),
            "{\"token\":\"once-%d\",\"name\":\"" ANN "\"}",
            ++g_accounts.logins);
        send_response(200, json);
    }
}

/* Each frame. It never waits. */
static void
run_account_server(void)
{
    char* form;
    char route[64];
    ssize_t n;

    usleep(500);
    if( g_accounts.client < 0 )
    {
        g_accounts.client = accept(g_accounts.listens, NULL, NULL);
        if( g_accounts.client < 0 )
            return;
        fcntl(g_accounts.client, F_SETFL, O_NONBLOCK);
    }
    n = read(
        g_accounts.client,
        g_accounts.got + g_accounts.count,
        sizeof(g_accounts.got) - 1 - (size_t)g_accounts.count);
    if( n == 0 )
        close_connection();
    if( n <= 0 )
        return;
    g_accounts.count += (int)n;
    g_accounts.got[g_accounts.count] = '\0';
    form = strstr(g_accounts.got, "\r\n\r\n");
    if( !form || (int)strlen(form + 4) < atoi(strstr(g_accounts.got, "Content-Length:") + 15) )
        return;
    CHECK(sscanf(g_accounts.got, "POST %63s HTTP/1.0\r\n", route) == 1);
    CHECK(strstr(g_accounts.got, "\r\nCookie: torirs_gate=" TICKET "\r\n"));
    CHECK(g_accounts.request_count < 64);
    snprintf(
        g_accounts.requests[g_accounts.request_count++],
        sizeof(g_accounts.requests[0]),
        "%s %s",
        route,
        form + 4);
    g_accounts.count = 0;
    if( g_accounts.hangs_up )
        close_connection();
    else if( !g_accounts.says_nothing )
        answer_request(route, form + 4);
}

/* From the `since`th on: this, and nothing else. NULL ends the list. */
static void
check_requests(
    int since,
    char const* const* wanted)
{
    int count = 0;

    for( ; wanted[count]; count++ )
        if( since + count >= g_accounts.request_count ||
            strncmp(g_accounts.requests[since + count], wanted[count], strlen(wanted[count])) != 0 )
        {
            printf(
                "FAIL request %d is \"%s\", not \"%s\"\n",
                count,
                since + count < g_accounts.request_count ? g_accounts.requests[since + count] : "",
                wanted[count]);
            exit(1);
        }
    CHECK(g_accounts.request_count == since + count);
}

#define TOKEN "/oauth/token client_id=torirs-client&scope=gamesso.token.create&grant_type="
#define BY_PASSWORD TOKEN "password&username=Ann%20Example&password=" PASSWORD
#define WHO "/account/players client_id=torirs-client"

/* ---- the machine ---- */

static struct AccountServer* g_account_server;

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    for( int i = 0; i < door->active_count; i++ )
        if( !AccountServer_HandleItem(g_account_server, door->active[i]) )
            PlatformX_IO_Process(
                g_px, &(struct ToriRS_IODoor){ .active = &door->active[i], .active_count = 1 });
}

static IoServer g_serves = service_io;

static void
use_scene(
    void* user,
    struct ToriDraw_Scene* scene)
{}

/* What the file has in it. */
static char const*
read_accounts_file(void)
{
    static char text[8192];
    FILE* const file = fopen(g_file, "r");
    size_t count = 0;

    if( file )
    {
        count = fread(text, 1, sizeof(text) - 1, file);
        fclose(file);
    }
    text[count] = '\0';
    return text;
}

static void
write_accounts_file(char const* text)
{
    FILE* const file = fopen(g_file, "w");

    CHECK(file);
    fputs(text, file);
    fclose(file);
}

struct Run
{
    struct GameCore* core;
    struct Server server;
};

static void
start_client(
    struct Run* r,
    char const* manifest,
    char const* user)
{
    static struct SceneRenderer const nobody = { 0 };
    static struct GameHost host = { .now_us = now_us, .renderer = &nobody, .use_scene = use_scene };
    struct GameConfig const config = { .manifest_path = manifest,
                                       .user = user,
                                       .password = PASSWORD,
                                       .canvas_width = 765,
                                       .canvas_height = 503,
                                       .accounts = g_file };

    host.store = g_px;
    r->core = GameCore_New(&config, &host);
    server_start(&r->server, r->core);
}

static void
stop_client(struct Run* r)
{
    free_game(r->core);
    server_stop(&r->server);
}

/* Until it is so, or for `ms`. */
#define WAIT_FOR(is, ms)                                                                           \
    do                                                                                             \
    {                                                                                              \
        uint64_t const began_ = now_us(NULL);                                                      \
        while( !(is) && now_us(NULL) - began_ < (uint64_t)(ms) * 1000u )                           \
            frames(r->core, 1);                                                                    \
        CHECK(is);                                                                                 \
    } while( 0 )

static struct ToriRS_Network*
get_network(struct Run* r)
{
    return GameCore_Network(r->core);
}

/* With what was given last. */
static void
wait_for_login(struct Run* r)
{
    char once[32];

    WAIT_FOR(get_network(r)->state == TORIRS_NET_LOGIN, 3000);
    snprintf(once, sizeof(once), "once-%d", g_accounts.logins);
    CHECK(get_network(r)->login_auth_type == 2);
    CHECK(strcmp(get_network(r)->username, ANN) == 0);
    CHECK(strcmp(get_network(r)->password, once) == 0);
    CHECK(!GameCore_IsSigningIn(r->core));
}

static void
enter_game(struct Run* r)
{
    for( int i = 0; i < 20 && Title_IsOpen(&r->core->title); i++ )
    {
        serve(&r->server);
        server_give(&r->server, 1000);
        frames(r->core, 1);
    }
    CHECK(!Title_IsOpen(&r->core->title));
    CHECK(Session_IsInGame(r->core->session));
    send_tick(&r->server, 0);
    server_give(&r->server, 1 << 20);
    frames(r->core, 5);
}

static void
log_out(struct Run* r)
{
    send_named(&r->server, PKT_NAME_LOGOUT, 0, 0);
    server_give(&r->server, 1000);
    frames(r->core, 2);
    wait_for_title(r->core);
}

/* A press on it where its words are: the button's plate is a picture. */
static void
click_account(
    struct Run* r,
    char const* name)
{
    click(r->core, name);
}

/* ---- */

static void
test_world_without_account_server(struct Run* r)
{
    write_accounts_file("[account]\nname = " ANN "\nrefresh = made-up-1\n");
    start_client(r, MANIFEST, NULL);
    wait_for_title(r->core);
    frames(r->core, 10);
    CHECK(!r->core->accounts);
    CHECK(shows(r->core, "Existing User"));
    CHECK(!shows(r->core, ANN));
    click(r->core, "Existing User");
    type(r->core, BOB);
    press(r->core, TORIRS_OSRSKEY_TAB);
    type(r->core, PASSWORD);
    press(r->core, TORIRS_OSRSKEY_ENTER);
    CHECK(get_network(r)->state == TORIRS_NET_LOGIN);
    CHECK(get_network(r)->login_auth_type == 0);
    CHECK(strcmp(get_network(r)->password, PASSWORD) == 0);
    stop_client(r);
    CHECK(g_accounts.request_count == 0);
    unlink(g_file);
    OK("a world without an account server: the password, no request and no card");
}

static void
send_form(
    struct Run* r,
    char const* name,
    char const* password)
{
    CHECK(Title_HasFocusedField(&r->core->title));
    for( int field = 0; field < 2; field++ )
    {
        for( int i = 0; i < 24; i++ )
            press(r->core, TORIRS_OSRSKEY_BACKSPACE);
        press(r->core, TORIRS_OSRSKEY_TAB);
    }
    type(r->core, name);
    press(r->core, TORIRS_OSRSKEY_TAB);
    type(r->core, password);
    press(r->core, TORIRS_OSRSKEY_ENTER);
}

static void
test_password_sign_in(struct Run* r)
{
    int const since = g_accounts.request_count;

    start_client(r, g_manifest, NULL);
    wait_for_title(r->core);
    WAIT_FOR(g_accounts.request_count == since + 1, 2000);
    frames(r->core, 5);
    check_requests(since, (char const*[]){ WHO, NULL });
    CHECK(shows(r->core, "Existing User"));
    click(r->core, "Existing User");
    send_form(r, ANN, "wrong");
    CHECK(shows(r->core, RS_LoginReplies_String(&r->core->revision->words, "connecting")));
    CHECK(get_network(r)->state == TORIRS_NET_DISCONNECTED);
    WAIT_FOR(shows(r->core, "Invalid username or password."), 2000);
    CHECK(read_accounts_file()[0] == '\0');
    OK("a wrong password: \"Invalid username or password.\"");

    /* The name is still there, and the caret in the password. */
    type(r->core, PASSWORD);
    press(r->core, TORIRS_OSRSKEY_ENTER);
    wait_for_login(r);
    check_requests(
        since + 2,
        (char const*[]){ BY_PASSWORD, "/game/play access_token=good%20for%201%26", NULL });
    CHECK(strstr(read_accounts_file(), "name = " ANN "\nrefresh = made-up-1\n"));
    CHECK(!strstr(read_accounts_file(), PASSWORD));
    enter_game(r);
    OK("the right one: a token for the file, one for once, and with that the login");
}

static void
test_play_now(struct Run* r)
{
    int const since = g_accounts.request_count;

    log_out(r);
    CHECK(shows(r->core, ANN));
    CHECK(!shows(r->core, "Existing User"));
    click_account(r, ANN);
    click_account(r, ANN);
    wait_for_login(r);
    check_requests(
        since,
        (char const*[]){
            TOKEN "refresh_token&refresh_token=made-up-1", "/game/play access_token=", NULL });
    CHECK(strstr(read_accounts_file(), "refresh = made-up-2\n"));
    CHECK(!strstr(read_accounts_file(), "made-up-1"));
    enter_game(r);
    OK("Play Now, pressed twice: one sign-in, and the next token is in the file");
}

/* What the second request comes to does not touch the token that the first one bought. */
static void
check_failed_sign_in(
    struct Run* r,
    char const* words,
    int ms)
{
    char now[32];

    click_account(r, ANN);
    WAIT_FOR(shows(r->core, words), ms);
    CHECK(!GameCore_IsSigningIn(r->core));
    CHECK(get_network(r)->state == TORIRS_NET_DISCONNECTED);
    CHECK(shows(r->core, ANN));
    snprintf(now, sizeof(now), "refresh = made-up-%d\n", g_accounts.token);
    CHECK(strstr(read_accounts_file(), now));
}

static void
test_failed_requests(struct Run* r)
{
    int const token = g_accounts.token;
    uint64_t began;

    log_out(r);
    g_accounts.plays_with = "{\"error\":\"server_error\",\"error_description\":\"Not today.\"}";
    check_failed_sign_in(r, "Not today.", 2000);
    CHECK(g_accounts.token == token + 1);
    g_accounts.plays_with = "{\"error\":\"server_error\"}";
    check_failed_sign_in(r, "The login server refused the request (server_error).", 2000);
    CHECK(g_accounts.token == token + 2);
    g_accounts.plays_with = NULL;
    OK("the second request is refused: its words, and the token of the first is kept");

    g_accounts.hangs_up = true;
    check_failed_sign_in(r, "Unable to reach the login server.", 2000);
    g_accounts.hangs_up = false;
    CHECK(g_accounts.token == token + 2);
    /* And at once again: that it was not answered costs nothing. */
    click_account(r, ANN);
    wait_for_login(r);
    enter_game(r);
    log_out(r);
    OK("a server that hangs up: \"Unable to reach the login server.\", and the next press plays");

    g_accounts.says_nothing = true;
    began = now_us(NULL);
    click_account(r, ANN);
    frames(r->core, 200);
    CHECK(GameCore_IsSigningIn(r->core));
    WAIT_FOR(shows(r->core, "Unable to reach the login server."), SLOW_MS);
    CHECK(now_us(NULL) - began >= 9900000);
    g_accounts.says_nothing = false;
    close_connection();
    CHECK(!GameCore_IsSigningIn(r->core));
    OK("one that says nothing: the same after 10 s, and until then every frame was drawn");

    /* The client is closed meanwhile, with both requests out. */
    stop_client(r);
    g_accounts.says_nothing = true;
    start_client(r, g_manifest, NULL);
    wait_for_title(r->core);
    WAIT_FOR(shows(r->core, ANN), 2000);
    click_account(r, ANN);
    frames(r->core, 50);
    CHECK(GameCore_IsSigningIn(r->core));
    stop_client(r);
    AccountServer_Free(g_account_server);
    g_account_server = AccountServer_New(g_accounts.url, TICKET);
    /* What it had asked is not answered to nobody: that would spend the token. */
    for( int i = 0; i < 4; i++ )
    {
        close_connection();
        g_accounts.client = accept(g_accounts.listens, NULL, NULL);
    }
    close_connection();
    g_accounts.says_nothing = false;
    start_client(r, g_manifest, NULL);
    wait_for_title(r->core);
    WAIT_FOR(shows(r->core, ANN), 2000);
    frames(r->core, 50);
    OK("a client that is closed while it waits for an answer");

    AccountServer_Free(g_account_server);
    g_account_server = AccountServer_New("http://127.0.0.1:1", TICKET);
    check_failed_sign_in(r, "Unable to reach the login server.", 2000);
    AccountServer_Free(g_account_server);
    g_account_server = AccountServer_New(NULL, NULL);
    check_failed_sign_in(r, "Unable to reach the login server.", 2000);
    AccountServer_Free(g_account_server);
    g_account_server = AccountServer_New(g_accounts.url, TICKET);
    OK("one that is not there, and none that is named: the same");
}

/* The client is stopped and started. */
static void
test_revoked_token(struct Run* r)
{
    int since;

    stop_client(r);
    since = g_accounts.request_count;
    start_client(r, g_manifest, NULL);
    wait_for_title(r->core);
    WAIT_FOR(shows(r->core, ANN), 2000);
    click_account(r, ANN);
    wait_for_login(r);
    enter_game(r);
    log_out(r);
    OK("a client that was started anew: Play Now");

    since = g_accounts.request_count;
    g_accounts.token = 0;
    click_account(r, ANN);
    WAIT_FOR(shows(r->core, "Your session has expired."), 2000);
    CHECK(g_accounts.request_count == since + 1);
    CHECK(shows(r->core, "Please log in again."));
    CHECK(shows(r->core, ANN));
    CHECK(Title_HasFocusedField(&r->core->title));
    CHECK(!strstr(read_accounts_file(), "[account]"));
    type(r->core, PASSWORD);
    press(r->core, TORIRS_OSRSKEY_ENTER);
    wait_for_login(r);
    enter_game(r);
    log_out(r);
    OK("a token that is refused: forgotten, and the form asks for the password");
}

/* "Select" of the `at`th card. */
static void
select_card(
    struct Run* r,
    int at)
{
    struct UITreeEmitBuffer const* const list = r->core->picture.interface;

    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_TEXT && list->cmds[i].text &&
            strcmp(list->cmds[i].text, "Select") == 0 && at-- == 0 )
        {
            int const x = list->cmds[i].x + list->cmds[i].w / 2;
            int const y = list->cmds[i].y + list->cmds[i].h / 2;

            button(r->core, TORIRS_CMD_INPUT_MOUSE_DOWN, x, y);
            button(r->core, TORIRS_CMD_INPUT_MOUSE_UP, x, y);
            return;
        }
    CHECK(!"there is such a card");
}

static void
test_switch_and_sign_out(struct Run* r)
{
    stop_client(r);
    write_accounts_file(
        "[account]\nname = " BOB "\nrefresh = of bob\n"
        "[account]\nname = carol\nrefresh = of carol\n"
        "[account]\nname = " ANN "\nrefresh = made-up-7\n"
        "[account]\nname = dave\nrefresh = of dave\n"
        "[account]\nname = eve\nrefresh = of eve\n");
    g_accounts.token = 7;
    start_client(r, g_manifest, NULL);
    wait_for_title(r->core);
    WAIT_FOR(shows(r->core, BOB), 2000);
    CHECK(!shows(r->core, ANN));
    click(r->core, "Switch character");
    CHECK(shows(r->core, BOB) && shows(r->core, "carol") && shows(r->core, ANN));
    CHECK(shows(r->core, "dave") && !shows(r->core, "eve")); /* v3's four */
    click(r->core, "Back");
    CHECK(shows(r->core, BOB) && !shows(r->core, "carol"));
    click(r->core, "Switch character");
    select_card(r, 2);
    CHECK(shows(r->core, ANN) && !shows(r->core, BOB));
    click_account(r, ANN);
    wait_for_login(r);
    CHECK(
        strstr(read_accounts_file(), "made-up-8") <
        strstr(read_accounts_file(), "of bob")); /* who played last is first */
    CHECK(strstr(read_accounts_file(), "of eve"));
    enter_game(r);
    log_out(r);
    CHECK(shows(r->core, ANN));
    OK("four cards and the choice of one; the fifth is kept");

    click(r->core, "Switch character");
    click(r->core, "Log in with another account");
    CHECK(Title_HasFocusedField(&r->core->title));
    click(r->core, "Cancel");
    CHECK(shows(r->core, "Sign out"));
    click(r->core, "Sign out");
    frames(r->core, 2);
    CHECK(shows(r->core, "Existing User"));
    CHECK(!strstr(read_accounts_file(), "[account]"));
    stop_client(r);
    OK("Sign out: nobody is kept");
}

static void
test_linked_accounts(struct Run* r)
{
    int since = g_accounts.request_count;

    write_accounts_file(
        "[account]\nname = " BOB "\nrefresh = of bob\n"
        "[account]\nname = dave\nrefresh = of dave\n");
    g_accounts.site = "{\"user\":\"matt\",\"players\":\"Bob\\ncarol\"}";
    start_client(r, g_manifest, NULL);
    wait_for_title(r->core);
    WAIT_FOR(shows(r->core, "Bob"), 2000);
    CHECK(!strstr(read_accounts_file(), "of bob") && strstr(read_accounts_file(), "of dave"));
    click(r->core, "Switch character");
    CHECK(shows(r->core, "Bob") && shows(r->core, "carol") && shows(r->core, "dave"));
    CHECK(!shows(r->core, BOB)); /* once */
    check_requests(since, (char const*[]){ WHO, NULL });
    OK("the site's players come first, and what was kept here for one of them is forgotten");

    select_card(r, 1);
    since = g_accounts.request_count;
    click_account(r, "carol");
    WAIT_FOR(get_network(r)->state == TORIRS_NET_LOGIN, 3000);
    check_requests(since, (char const*[]){ "/account/play player=carol", NULL });
    enter_game(r);
    log_out(r);
    OK("a linked player's Play Now: one request, and no token");

    click(r->core, "Switch character");
    click(r->core, "Log in with another account");
    since = g_accounts.request_count;
    send_form(r, ANN, PASSWORD);
    CHECK(shows(r->core, "Link " ANN " to matt?"));
    CHECK(g_accounts.request_count == since);
    click(r->core, "Log in");
    wait_for_login(r);
    check_requests(since, (char const*[]){ BY_PASSWORD, "/game/play", NULL });
    CHECK(strstr(read_accounts_file(), "name = " ANN));
    enter_game(r);
    log_out(r);
    click(r->core, "Switch character");
    click(r->core, "Log in with another account");
    since = g_accounts.request_count;
    send_form(r, ANN, PASSWORD);
    click(r->core, "Link account");
    wait_for_login(r);
    check_requests(
        since, (char const*[]){ "/account/link username=Ann%20Example&password=" PASSWORD, NULL });
    WAIT_FOR(!strstr(read_accounts_file(), "name = " ANN), 1000);
    enter_game(r);
    log_out(r);
    click(r->core, "Switch character");
    CHECK(shows(r->core, ANN));
    OK("the form while the site is signed in: not linked, and linked");

    click(r->core, "Log in with another account");
    since = g_accounts.request_count;
    send_form(r, "CAROL", "anything");
    WAIT_FOR(get_network(r)->state == TORIRS_NET_LOGIN, 3000);
    check_requests(since, (char const*[]){ "/account/play player=carol", NULL });
    stop_client(r);
    g_accounts.site = NULL;
    OK("the form with a linked player's name: the site's session plays it");
}

/* The server that has forgotten the session answers this to its key and to a login that is
 * spent. */
static void
refuse_login(struct Run* r)
{
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    uint8_t const session_id[9] = { 0 };
    uint8_t const no = 3;
    struct ToriRS_CmdHeader header;
    int opcode = 0;

    while( ToriRS_Network_PopOut(get_network(r), &header, payload) )
        if( header.type == TORIRS_NET_OUT_CONNECT )
        {
            r->server.connects++;
            link_status(&r->server, TORIRS_NET_STATUS_CONNECTED);
        }
        else if( header.type == TORIRS_NET_OUT_SEND_DATA )
            opcode = payload[0];
    if( opcode == 14 )
        send_bytes(&r->server, session_id, 9);
    else if( opcode != 0 )
    {
        send_bytes(&r->server, &no, 1);
        r->server.logged_in_as = opcode;
    }
    server_give(&r->server, 100);
}

static void
test_lost_link(struct Run* r)
{
    int const since = g_accounts.request_count;
    bool by_key = false;
    int connects;

    start_client(r, g_manifest, ANN);
    wait_for_title(r->core);
    CHECK(get_network(r)->state == TORIRS_NET_DISCONNECTED);
    wait_for_login(r);
    CHECK(
        strncmp(g_accounts.requests[since], BY_PASSWORD, strlen(BY_PASSWORD)) == 0 ||
        strncmp(g_accounts.requests[since + 1], BY_PASSWORD, strlen(BY_PASSWORD)) == 0);
    enter_game(r);
    OK("who is named at the start: by a request, not by a password on the wire");

    connects = r->server.connects;
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    WAIT_FOR(get_network(r)->state == TORIRS_NET_LOGIN, 2000);
    for( int i = 0; i < 20 && !Session_IsInGame(r->core->session); i++ )
    {
        serve(&r->server);
        server_give(&r->server, 1000);
        frames(r->core, 1);
    }
    CHECK(r->server.logged_in_as == 18);
    CHECK(r->server.connects == connects + 1);
    CHECK(Session_IsInGame(r->core->session));
    send_tick(&r->server, 0);
    server_give(&r->server, 1 << 20);
    frames(r->core, 5);
    CHECK(g_accounts.request_count == since + 3);
    OK("a lost link: taken up again by the session's key, without a request");

    connects = r->server.connects;
    r->server.logged_in_as = 0;
    link_status(&r->server, TORIRS_NET_STATUS_DISCONNECTED);
    for( int i = 0; i < 2000 && !Title_IsOpen(&r->core->title); i++ )
    {
        refuse_login(r);
        by_key |= r->server.logged_in_as == 18;
        frames(r->core, 1);
    }
    CHECK(by_key);
    CHECK(r->server.logged_in_as == 16); /* and with the login that is spent */
    CHECK(r->server.connects == connects + 5);
    wait_for_title(r->core);
    CHECK(g_accounts.request_count == since + 3);
    CHECK(shows(r->core, ANN));
    CHECK(shows(r->core, "Connection lost."));
    CHECK(!GameCore_IsLoadingBoxNeeded(r->core)); /* that it is trying again */
    click_account(r, ANN);
    wait_for_login(r);
    enter_game(r);
    stop_client(r);
    OK("a server that has forgotten the session: five attempts, the cards, and Play Now");
}

/* The system kills it at the 100th byte that it writes. */
static void
test_killed_while_saving(void)
{
    static struct RS_Accounts many;
    char const* const before = "[account]\nname = " ANN "\nrefresh = made-up-1\n";
    struct Run r;
    pid_t child;
    int how;

    write_accounts_file(before);
    child = fork();
    CHECK(child >= 0);
    if( child == 0 )
    {
        struct rlimit const least = { 100, 100 };

        start_client(&r, g_manifest, NULL);
        frames(r.core, 5);
        for( int i = 0; i < RS_ACCOUNTS_MAX; i++ )
        {
            char name[16];

            snprintf(name, sizeof(name), "somebody %d", i);
            RS_Accounts_Remember(&many, name, "a token");
        }
        signal(SIGXFSZ, SIG_DFL);
        fflush(NULL);
        setrlimit(RLIMIT_FSIZE, &least);
        GameCoreScheduler_Start(r.core->scheduler, CreateTask_AccountsSave(&many, g_file));
        frames(r.core, 20);
        _exit(0);
    }
    CHECK(waitpid(child, &how, 0) == child);
    CHECK(WIFSIGNALED(how) && WTERMSIG(how) == SIGXFSZ);
    CHECK(strcmp(read_accounts_file(), before) == 0);
    OK("killed in the middle of a write: the file is as it was");
}

/* MANIFEST, but its players sign in with an account server. */
static void
write_manifest(void)
{
    char root[512];
    FILE* const from = fopen(MANIFEST, "r");
    FILE* const to = fopen(g_manifest, "w");
    char line[1024];

    CHECK(from && to && getcwd(root, sizeof(root)));
    while( fgets(line, sizeof(line), from) )
    {
        char* const up = strstr(line, "=../");

        if( up )
            fprintf(to, "%.*s=%s/%s", (int)(up - line), line, root, up + 4);
        else
            fputs(line, to);
        if( strcmp(line, "[net:boot]\n") == 0 )
            fputs("auth=oauth\n", to);
    }
    fclose(from);
    fclose(to);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct Run r;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    signal(SIGPIPE, SIG_IGN);
    CHECK(sockstream_init() == 0);
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !recording_open(0) )
    {
        printf("accounts: FAIL, there is no cache.osrs243 or no recording: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    snprintf(g_dir, sizeof(g_dir), "%s/v4_accounts_XXXXXX", getenv("TMPDIR"));
    CHECK(mkdtemp(g_dir));
    snprintf(g_file, sizeof(g_file), "%s/accounts.ini", g_dir);
    snprintf(g_manifest, sizeof(g_manifest), "%s/manifest.ini", g_dir);
    write_manifest();
    open_account_server();
    g_account_server = AccountServer_New(g_accounts.url, TICKET);
    g_each_frame = run_account_server;

    test_world_without_account_server(&r);
    test_password_sign_in(&r);
    test_play_now(&r);
    test_failed_requests(&r);
    test_revoked_token(&r);
    test_switch_and_sign_out(&r);
    test_linked_accounts(&r);
    test_lost_link(&r);
    test_killed_while_saving();

    AccountServer_Free(g_account_server);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    unlink(g_file);
    unlink(g_manifest);
    strcat(g_file, ".tmp");
    unlink(g_file);
    rmdir(g_dir);
    ToriMem_PagePoolRelease();
    ToriMem_Shutdown(); /* it says what is left */
    printf("accounts: ok\n");
    return 0;
}
