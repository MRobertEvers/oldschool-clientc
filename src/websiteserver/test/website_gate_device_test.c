/*
 * The gate's device-code grant (website_gate.h): what the RuneLite plugin does to
 * get a gate ticket without a password typed into it. Driven through
 * WebsiteGate_Handle with real requests, as the browser and the client send them:
 *
 *   client  POST /device/authorize            -> device_code, user_code
 *   client  POST /device/token (device_code)  -> authorization_pending
 *   browser GET  /device?code=, signed out    -> /login?next=/device?code=...
 *   browser GET  /login?next=...              -> the form carries next
 *   browser GET  /device?code=, signed in     -> the approval page
 *   browser POST /device/approve              -> approved
 *   client  POST /device/token (device_code)  -> a ticket the gate accepts
 *
 * and the ways it must refuse: a spent code, a denied one, an unknown one, a
 * `next` that leads anywhere but a device page.
 *
 * Then the standard OAuth device grant an agent uses (website_gate.h "OAuth
 * device grant"): /oauth/device_authorization with client_id and the deploy
 * scope, the page naming the client and the scope, approval by staff only,
 * the token at /oauth/token for that client_id only, and /api/deploy with it
 * -- reading what is live and starting a (stand-in) deploy command.
 *
 * Run: make -C src test-website-gate-device
 */

#include "accountserver/account_client.h"
#include "accountserver/account_server.h"
#include "hiscoresserver/hiscores_client.h"
#include "hiscoresserver/hiscores_db.h"
#include "hiscoresserver/hiscores_server.h"
#include "mem/torirs_mem.h"
#include "service/http_server.h"
#include "service/service_auth.h"
#include "websiteserver/website_gate.h"
#include "websiteserver/website_users_db.h"
#include "torirsserver/torirs_server_auth.h"
#include "torirsserver/torirs_server_reportfile.h"
#include "torirsserver/torirs_server_oauth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    printf("website-gate-device: %-62s %s\n", what, condition ? "ok" : "FAILED");
    if( !condition )
        g_failures++;
}

static struct WebsiteGate g_gate;
static struct HttpResponse g_res;
static char g_body[65536];
/* One more header line ("Name: value\r\n") for the next request, or "". */
static char g_extra_header[1400];

/* One request; the answer in g_res, its body copied into g_body. */
static int
request(
    const char* method,
    const char* path,
    const char* cookie,
    const char* form)
{
    struct HttpRequest req;
    char headers[2048] = "";
    int handled;

    memset(&req, 0, sizeof(req));
    snprintf(req.method, sizeof(req.method), "%s", method);
    snprintf(req.path, sizeof(req.path), "%s", path);
    if( cookie )
        snprintf(headers, sizeof(headers), "Cookie: %s\r\n", cookie);
    strcat(headers, "Content-Type: application/x-www-form-urlencoded\r\n");
    strcat(headers, "Host: torirs.test\r\n");
    strcat(headers, g_extra_header);
    req.headers = headers;
    req.headers_len = (int)strlen(headers);
    req.body = (const uint8_t*)(form ? form : "");
    req.body_len = form ? (int)strlen(form) : 0;
    if( g_res.owns_body )
        ToriMem_Free(ToriMem_Net(), g_res.body);
    memset(&g_res, 0, sizeof(g_res));
    handled = WebsiteGate_Handle(&g_gate, &req, &g_res);
    g_body[0] = '\0';
    if( g_res.body && g_res.body_len > 0 )
    {
        int n = g_res.body_len < (int)sizeof(g_body) - 1 ? g_res.body_len : (int)sizeof(g_body) - 1;

        memcpy(g_body, g_res.body, (size_t)n);
        g_body[n] = '\0';
    }
    return handled;
}

/* A string field of a flat JSON object, into `out`. */
static int
json_field(
    const char* json,
    const char* key,
    char* out,
    size_t cap)
{
    char pattern[64];
    const char* at;
    size_t n = 0;

    snprintf(pattern, sizeof(pattern), "\"%s\":\"", key);
    at = strstr(json, pattern);
    if( !at )
        return 0;
    at += strlen(pattern);
    while( at[n] && at[n] != '"' && n + 1 < cap )
        n++;
    memcpy(out, at, n);
    out[n] = '\0';
    return 1;
}

static char const k_device_grant[] = "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code";

/* The agent's codes, approved by the login whose cookie is `cookie`, and the
 * token it then polls for (into `token`); the token's status. */
static int
agent_approve(
    const char* cookie,
    const char* client_form,
    char* token,
    size_t cap)
{
    char device_code[80];
    char user_code[16];
    char form[512];

    snprintf(form, sizeof(form), "%s&scope=deploy", client_form);
    request("POST", "/oauth/device_authorization", NULL, form);
    json_field(g_body, "device_code", device_code, sizeof(device_code));
    json_field(g_body, "user_code", user_code, sizeof(user_code));
    snprintf(form, sizeof(form), "code=%s&decision=approve", user_code);
    request("POST", "/device/approve", cookie, form);
    snprintf(form, sizeof(form), "%s&device_code=%s&%s", k_device_grant, device_code, client_form);
    request("POST", "/oauth/token", NULL, form);
    token[0] = '\0';
    json_field(g_body, "access_token", token, cap);
    return g_res.status;
}

/* /admin/reports: what players reported, to staff alone, escaped. */
static void
reports_page(
    const char* staff_cookie,
    const char* plain_cookie)
{
    static struct ToriRSServerReport r;
    long long const now = (long long)time(NULL);
    const char* bug;
    const char* abuse;

    request("GET", "/admin/reports", staff_cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "No reports."), "reports: none yet");

    r.kind = TORIRSSERVER_REPORT_BUG;
    r.time = now - 3600;
    snprintf(r.account, sizeof(r.account), "frank");
    snprintf(r.name, sizeof(r.name), "Frank");
    snprintf(r.description, sizeof(r.description),
             "<script>alert(1)</script> a <lt>b<gt><br>second line");
    snprintf(r.instructions, sizeof(r.instructions), "\" onload=\"x");
    check(ToriRSServer_ReportFileWrite(&r), "reports: a bug report an hour ago");
    r.time = now - (TORIRSSERVER_REPORT_KEEP_DAYS + 1) * 86400LL;
    snprintf(r.description, sizeof(r.description), "longforgotten");
    check(ToriRSServer_ReportFileWrite(&r), "reports: and one past the term");

    memset(&r, 0, sizeof(r));
    r.kind = TORIRSSERVER_REPORT_ABUSE;
    r.time = now - 60;
    snprintf(r.account, sizeof(r.account), "grace");
    snprintf(r.name, sizeof(r.name), "Grace");
    snprintf(r.reported, sizeof(r.reported), "Loud One");
    snprintf(r.reported_account, sizeof(r.reported_account), "loudaccount");
    r.rule = 16;
    r.said_count = 1;
    r.said[0].time = now - 75;
    snprintf(r.said[0].text, sizeof(r.said[0].text), "<b>buy gold</b> & more");
    check(ToriRSServer_ReportFileWrite(&r), "reports: an abuse report a minute ago");

    request("GET", "/admin/reports", staff_cookie, NULL);
    bug = strstr(g_body, "&lt;script&gt;alert(1)&lt;/script&gt; a &lt;b&gt;<br>second line");
    abuse = strstr(g_body, "&lt;b&gt;buy gold&lt;/b&gt; &amp; more");
    check(g_res.status == 200 && bug && abuse && abuse < bug, "reports: both, newest first, escaped");
    check(!strstr(g_body, "<script>alert") && !strstr(g_body, "\" onload=\"x"),
          "reports: nothing a player wrote is markup");
    check(strstr(g_body, "Seriously offensive language") && strstr(g_body, "(loudaccount)") &&
              strstr(g_body, "0:15 before"),
          "reports: the rule, the account, when it was said");
    check(!strstr(g_body, "longforgotten"), "reports: none past the term");
    request("GET", "/admin/reports?kind=abuse&page=-3", staff_cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "buy gold") && !strstr(g_body, "second line"),
          "reports: one kind alone");
    request("GET", "/admin/reports", plain_cookie, NULL);
    check(g_res.status == 403 && !strstr(g_body, "buy gold") && !strstr(g_body, "second line"),
          "reports: not to anyone else");
    request("GET", "/admin/reports", NULL, NULL);
    check(g_res.status != 200 && !strstr(g_body, "buy gold"), "reports: nor signed out");
}

static void
agent_flow(
    const char* dir,
    const char* staff_cookie)
{
    char device_code[80];
    char user_code[16];
    char path[128];
    char form[512];
    char token[TORIRSSERVER_OAUTH_TOKEN_MAX];
    char ticket[TORIRSSERVER_GATE_TICKET_MAX];
    char plain_cookie[TORIRSSERVER_GATE_TICKET_MAX + 32];
    char script[600];
    char version[600];
    char const* message = NULL;
    FILE* f;

    /* Dave is staff: a linked player account of his is an admin. Erin is
     * not. */
    AccountServer_Open();
    AccountClient_SetLocal(AccountServer_Handle);
    /* In this process too, so no real hiscores server hears of Davestaff. */
    HiscoresDb_Open();
    HiscoresClient_SetLocal(HiscoresServer_Handle);
    check(WebsiteGate_CreatePlayer(&g_gate, "dave", "Davestaff", 1, &message) == WEBSITE_GATE_LINK_LINKED,
          "agent: dave holds an admin player account");
    ToriRSServer_GateTicketMint("Erin", (long long)time(NULL) + 3600, ticket);
    snprintf(plain_cookie, sizeof(plain_cookie), TORIRSSERVER_GATE_COOKIE "=%s", ticket);

    request("GET", "/.well-known/oauth-authorization-server", NULL, NULL);
    check(g_res.status == 200 &&
              strstr(g_body, "\"device_authorization_endpoint\":\"https://torirs.test/oauth/device_authorization\""),
          "agent: discovery, signed out, names the device endpoint");

    request("POST", "/oauth/device_authorization", NULL, "client_id=Claude%20on%20mbp&scope=admin");
    check(g_res.status == 400 && strstr(g_body, "invalid_scope"), "agent: an unknown scope is invalid_scope");
    request("POST", "/oauth/device_authorization", NULL, "scope=deploy");
    check(g_res.status == 400 && strstr(g_body, "invalid_request"), "agent: client_id is required");

    request("POST", "/oauth/device_authorization", NULL, "client_id=Claude%20on%20mbp&scope=deploy%20deploy");
    check(g_res.status == 200 && json_field(g_body, "device_code", device_code, sizeof(device_code)) &&
              json_field(g_body, "user_code", user_code, sizeof(user_code)) &&
              strstr(g_body, "\"verification_uri\":\"https://torirs.test/device\"") &&
              strstr(g_body, "\"scope\":\"deploy\""),
          "agent: codes, the absolute page, the scope once");

    snprintf(form, sizeof(form), "%s&device_code=%s&client_id=Claude%%20on%%20mbp", k_device_grant, device_code);
    request("POST", "/oauth/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "authorization_pending"), "agent: pending, without a ticket");
    snprintf(form, sizeof(form), "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code"
                                 "&device_code=%s", device_code);
    request("POST", "/device/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "invalid_grant"), "agent: its code is no gate device code");

    /* Typed by hand: lower case, no dash. */
    snprintf(path, sizeof(path), "/device?code=%c%c%c%c%%20%s", user_code[0] | 0x20, user_code[1] | 0x20,
             user_code[2] | 0x20, user_code[3] | 0x20, user_code + 5);
    request("GET", path, plain_cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "Claude on mbp") && strstr(g_body, "<b>deploy</b>") &&
              strstr(g_body, "Only staff") && !strstr(g_body, "value=\"approve\""),
          "agent: the page to a non-staff login: the client, the scope, no Approve");
    snprintf(form, sizeof(form), "code=%s&decision=approve", user_code);
    request("POST", "/device/approve", plain_cookie, form);
    check(g_res.status == 403, "agent: a non-staff approval is refused");
    request("GET", path, staff_cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "value=\"approve\""), "agent: staff see Approve");
    request("POST", "/device/approve", staff_cookie, form);
    check(g_res.status == 200 && strstr(g_body, "Approved"), "agent: staff approve");

    snprintf(form, sizeof(form), "%s&device_code=%s&client_id=someone%%20else", k_device_grant, device_code);
    request("POST", "/oauth/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "invalid_grant"), "agent: another client_id cannot redeem it");
    snprintf(form, sizeof(form), "%s&device_code=%s&client_id=Claude%%20on%%20mbp", k_device_grant, device_code);
    request("POST", "/oauth/token", NULL, form);
    check(g_res.status == 200 && json_field(g_body, "access_token", token, sizeof(token)) &&
              strstr(g_body, "\"expires_in\":3600") && !strstr(g_body, "refresh_token") &&
              !strstr(g_body, "ticket"),
          "agent: an hour's access token, no refresh token, no ticket");
    request("POST", "/oauth/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "invalid_grant"), "agent: the code is spent");

    /* What is live, and a stand-in deploy command. */
    snprintf(version, sizeof(version), "%s/VERSION.txt", dir);
    f = fopen(version, "w");
    fputs("torirs-test\ncommit=abc1234567\ncontent=def7654321\nlane=torirslive\nbuilt=2026-12-08 10:00\n", f);
    fclose(f);
    setenv("TORIRS_VERSION_FILE", version, 1);
    snprintf(path, sizeof(path), "%s/deploystate", dir);
    setenv("TORIRS_DEPLOY_STATE", path, 1);
    unsetenv("TORIRS_DEPLOY_CMD");

    g_extra_header[0] = '\0';
    request("GET", "/api/deploy", NULL, NULL);
    check(g_res.status == 401 && strstr(g_res.www_authenticate, "Bearer"), "api: no token is 401 with a challenge");
    snprintf(g_extra_header, sizeof(g_extra_header), "Authorization: Bearer %s\r\n", "eyJ.garbage.x");
    request("GET", "/api/deploy", NULL, NULL);
    check(g_res.status == 401 && strstr(g_body, "invalid_token"), "api: a bad token is invalid_token");
    snprintf(g_extra_header, sizeof(g_extra_header),
             "Authorization: Bearer iapat_theproxys\r\n" WEBSITE_GATE_AGENT_HEADER ": Bearer %s\r\n", token);
    request("GET", "/api/deploy", NULL, NULL);
    check(g_res.status == 200 && strstr(g_body, "\"commit\":\"abc1234567\"") &&
              strstr(g_body, "\"content\":\"def7654321\"") && strstr(g_body, "\"configured\":false") &&
              strstr(g_body, "\"deploy\":null"),
          "api: the agent header beside the IaP's: what is live");
    request("POST", "/api/deploy", NULL, "");
    check(g_res.status == 409 && strstr(g_body, "TORIRS_DEPLOY_CMD"), "api: no command, no deploy");

    snprintf(script, sizeof(script), "%s/deploy.sh", dir);
    f = fopen(script, "w");
    fputs("#!/bin/sh\n[ \"$1\" = start ] || exit 2\n"
          "printf 'state=queued\\nby=%s\\nclient=%s\\nmessage=kick=%s\\nstarted_epoch=%s\\n' "
          "\"$TORIRS_DEPLOY_BY\" \"$TORIRS_DEPLOY_CLIENT\" \"$TORIRS_DEPLOY_KICK\" \"$(date +%s)\" "
          "> \"$TORIRS_DEPLOY_STATE/status.tmp\"\n"
          "mv \"$TORIRS_DEPLOY_STATE/status.tmp\" \"$TORIRS_DEPLOY_STATE/status.txt\"\n"
          "echo 'step one' > \"$TORIRS_DEPLOY_STATE/current.log\"\n", f);
    fclose(f);
    chmod(script, 0755);
    setenv("TORIRS_DEPLOY_CMD", script, 1);
    request("POST", "/api/deploy", NULL, "kick_players=1");
    check(g_res.status == 202, "api: a deploy starts");
    for( int i = 0; i < 100; i++ )
    {
        char status_path[700];
        struct stat st;

        snprintf(status_path, sizeof(status_path), "%s/status.txt", path);
        if( stat(status_path, &st) == 0 )
            break;
        usleep(20000);
    }
    usleep(50000);
    request("GET", "/api/deploy", NULL, NULL);
    check(g_res.status == 200 && strstr(g_body, "\"state\":\"queued\"") && strstr(g_body, "\"by\":\"dave\"") &&
              strstr(g_body, "\"client\":\"Claude on mbp\"") && strstr(g_body, "kick=1") &&
              strstr(g_body, "\"busy\":true") && strstr(g_body, "step one"),
          "api: the command ran with who, the client and kick; its status and log read back");
    request("POST", "/api/deploy", NULL, "");
    check(g_res.status == 409 && strstr(g_body, "already running"), "api: one deploy at a time");

    /* A non-staff login can never get a deploy token; a staff page shows the
     * commit. */
    g_extra_header[0] = '\0';
    check(agent_approve(plain_cookie, "client_id=x", token, sizeof(token)) == 400 && !token[0],
          "agent: a non-staff login's approval mints nothing");
    request("GET", "/admin/deploy", staff_cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "abc1234567") && strstr(g_body, "Deploy the latest v3") &&
              strstr(g_body, "Claude on mbp"),
          "site: /admin/deploy shows the live commit, the button, the last deploy");
    request("GET", "/admin/users", staff_cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "Live: commit <code>abc1234567</code>"),
          "site: every staff page says what is live");
    request("GET", "/admin/deploy", plain_cookie, NULL);
    check(g_res.status == 403 && !strstr(g_body, "abc1234567"), "site: not to anyone else");
    reports_page(staff_cookie, plain_cookie);
    AccountServer_Close();
    HiscoresDb_Close();
}

/* The home page offers the beta client where its page is installed, and nowhere else. */
static void
test_beta_link(
    char const* dir,
    char const* cookie)
{
    char from[1024];
    FILE* page;

    if( !getcwd(from, sizeof(from)) || chdir(dir) != 0 )
    {
        check(0, "a folder of the test's own for build-web");
        return;
    }
    request("GET", "/", cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "Play Now") && !strstr(g_body, "/v4/"),
          "home, without the beta client: no link to it");
    (void)mkdir("build-web", 0700);
    (void)mkdir("build-web/v4", 0700);
    page = fopen("build-web/v4/index.html", "w");
    if( page )
        fclose(page);
    request("GET", "/", cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "<a href=\"/v4/\">Try the beta client (v4)</a>"),
          "home, with it: the link");
    if( getenv("SITE_HOME_OUT") )
    {
        page = fopen(getenv("SITE_HOME_OUT"), "w");
        if( page )
        {
            fputs(g_body, page);
            fclose(page);
        }
    }
    (void)unlink("build-web/v4/index.html");
    (void)rmdir("build-web/v4");
    (void)rmdir("build-web");
    check(chdir(from) == 0, "and back");
}

int
main(void)
{
    char dir[] = "/tmp/io_gate_device_test_XXXXXX";
    char device_code[80];
    char user_code[16];
    char path[128];
    char form[256];
    char ticket[TORIRSSERVER_GATE_TICKET_MAX];
    char cookie[TORIRSSERVER_GATE_TICKET_MAX + 32];
    char issued[TORIRSSERVER_GATE_TICKET_MAX];
    char who[64];

    if( !mkdtemp(dir) )
    {
        perror("mkdtemp");
        return 1;
    }
    setenv("TORIRSSERVER_SAVES", dir, 1);
    ServiceAuth_Load();
    WebsiteUsersDb_Open();
    WebsiteGate_Init(&g_gate, "/?args=x");

    /* Mint the browser's ticket the way /login does, for web login Dave (a
     * ticket names the login by its key, "dave"). */
    ToriRSServer_GateTicketMint("Dave", (long long)time(NULL) + 3600, ticket);
    snprintf(cookie, sizeof(cookie), TORIRSSERVER_GATE_COOKIE "=%s", ticket);

    test_beta_link(dir, cookie);

    request("POST", "/device/authorize", NULL, "device=RuneLite%20on%20test");
    check(g_res.status == 200, "authorize answers without a ticket");
    check(json_field(g_body, "device_code", device_code, sizeof(device_code)) &&
              strlen(device_code) == 64,
          "a 64-digit device code");
    check(json_field(g_body, "user_code", user_code, sizeof(user_code)) && strlen(user_code) == 9 &&
              user_code[4] == '-',
          "a BCDF-GHJK user code");
    check(strstr(g_body, "\"verification_path_complete\":\"/device?code=") != NULL,
          "and the page to open, as a path");

    snprintf(form, sizeof(form),
             "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code&device_code=%s",
             device_code);
    request("POST", "/device/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "authorization_pending"),
          "polling before approval: authorization_pending");
    request("POST", "/device/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "slow_down"), "polling too fast: slow_down");

    snprintf(path, sizeof(path), "/device?code=%s", user_code);
    request("GET", path, NULL, NULL);
    check(g_res.status == 303 && strstr(g_res.location, "/login?next=%2Fdevice%3Fcode%3D") &&
              strstr(g_res.location, user_code),
          "the page, signed out: to the sign-in form with next");

    snprintf(path, sizeof(path), "/login?next=%%2Fdevice%%3Fcode%%3D%s", user_code);
    request("GET", path, NULL, NULL);
    check(g_res.status == 200 && strstr(g_body, "name=\"next\"") && strstr(g_body, user_code) &&
              strstr(g_body, "autocomplete=\"current-password\""),
          "the sign-in form carries next (and the password filler's hints)");
    request("GET", path, cookie, NULL);
    check(g_res.status == 303 && strncmp(g_res.location, "/device?code=", 13) == 0,
          "signed in already: straight on to the page");
    request("GET", "/login?next=https%3A%2F%2Fevil.example%2F", NULL, NULL);
    check(g_res.status == 200 && !strstr(g_body, "evil.example"), "a next elsewhere is dropped");
    request("GET", "/login?next=%2Fadmin", cookie, NULL);
    check(g_res.status == 303 && strcmp(g_res.location, "/") == 0,
          "and a next to any other page goes to the landing");

    snprintf(path, sizeof(path), "/device?code=%s", user_code);
    request("GET", path, cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "RuneLite on test") && strstr(g_body, "dave") &&
              strstr(g_body, "Approve"),
          "the page, signed in: who asks, as whom, Approve");

    snprintf(form, sizeof(form), "code=%s&decision=approve", user_code);
    request("POST", "/device/approve", NULL, form);
    check(g_res.status == 401, "approving needs the ticket");
    request("POST", "/device/approve", cookie, form);
    check(g_res.status == 200 && strstr(g_body, "Signed in"), "approved");

    snprintf(form, sizeof(form),
             "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code&device_code=%s",
             device_code);
    request("POST", "/device/token", NULL, form);
    check(g_res.status == 200 && json_field(g_body, "ticket", issued, sizeof(issued)) &&
              strstr(g_body, "\"refresh_token\":\"") && strstr(g_body, "\"name\":\"dave\""),
          "the device's poll: a ticket and a refresh token for dave");
    check(ToriRSServer_GateTicketCheck(issued, strlen(issued), (long long)time(NULL), who, sizeof(who)) &&
              strcmp(who, "dave") == 0,
          "a ticket the gate accepts, for the web login's key");
    request("POST", "/device/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "invalid_grant"), "the code is spent");

    /* Denied. */
    request("POST", "/device/authorize", NULL, "device=x");
    json_field(g_body, "device_code", device_code, sizeof(device_code));
    json_field(g_body, "user_code", user_code, sizeof(user_code));
    snprintf(form, sizeof(form), "code=%s&decision=deny", user_code);
    request("POST", "/device/approve", cookie, form);
    check(g_res.status == 200 && strstr(g_body, "Denied"), "denied");
    snprintf(form, sizeof(form),
             "grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code&device_code=%s",
             device_code);
    request("POST", "/device/token", NULL, form);
    check(g_res.status == 400 && strstr(g_body, "access_denied"), "the device hears access_denied");

    request("GET", "/device?code=BCDF-GHJK", cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "expired"), "an unknown code: no Approve button");
    check(!strstr(g_body, "Approve"), "  (none)");
    request("GET", "/device", cookie, NULL);
    check(g_res.status == 200 && strstr(g_body, "name=\"code\""), "no code: the form to type one");

    agent_flow(dir, cookie);

    if( g_res.owns_body )
        ToriMem_Free(ToriMem_Net(), g_res.body);
    printf("website-gate-device: %s (%d failure%s)\n", g_failures ? "FAILED" : "ok", g_failures,
           g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
