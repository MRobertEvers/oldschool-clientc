/*
 * The account site. See website_site.h.
 */
#include "website_site.h"
#include "website_deploy.h"

#include "website_gate.h"
#include "website_links.h"
#include "mem/torirs_mem.h"
#include "accountserver/account_client.h"
#include "hiscoresserver/hiscores_client.h"
#include "website_users_db.h"
#include "torirsserver/torirs_server_auth.h"
#include "torirsserver/torirs_server_reportfile.h"
#include "torirsserver/torirs_server_savefile.h"

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* The skills the site shows, in the hiscores' order -- which is the stat ids'
 * own, 0..23. Stat 24 (Summoning) is a feature-flagged port and not listed. */
#define SITE_SKILLS HISCORES_SKILLS
#define SITE_HITPOINTS 3
#define SITE_NAME_MAX HISCORES_NAME_MAX
#define SITE_TOP_ON_HOME 5
#define SITE_HISCORES_PAGE 50

static char const* const k_skill_names[SITE_SKILLS] = {
    "Attack",   "Defence",    "Strength",    "Hitpoints",  "Ranged",    "Prayer",
    "Magic",    "Cooking",    "Woodcutting", "Fletching",  "Fishing",   "Firemaking",
    "Crafting", "Smithing",   "Mining",      "Herblore",   "Agility",   "Thieving",
    "Slayer",   "Farming",    "Runecraft",   "Hunter",     "Construction", "Sailing",
};

/* Each skill's icon, /site-art/skill_<name>.gif, in the same order. */
static char const* const k_skill_art[SITE_SKILLS] = {
    "attack",   "defence",    "strength",    "hitpoints",  "ranged",    "prayer",
    "magic",    "cooking",    "woodcutting", "fletching",  "fishing",   "firemaking",
    "crafting", "smithing",   "mining",      "herblore",   "agility",   "thieving",
    "slayer",   "farming",    "runecraft",   "hunter",     "construction", "sailing",
};

/* ------------------------------------------------------------------ */
/* The page buffer                                                     */
/* ------------------------------------------------------------------ */

struct SiteBuf
{
    char* data;
    size_t len;
    size_t cap;
};

static void
buf_init(struct SiteBuf* b)
{
    b->cap = 16384;
    b->len = 0;
    b->data = ToriMem_Alloc(ToriMem_Net(), b->cap);
    assert(b->data);
    b->data[0] = '\0';
}

static void
buf_reserve(
    struct SiteBuf* b,
    size_t more)
{
    if( b->len + more + 1 <= b->cap )
        return;
    while( b->len + more + 1 > b->cap )
        b->cap *= 2;
    b->data = ToriMem_Realloc(ToriMem_Net(), b->data, b->cap);
    assert(b->data);
}

static void
buf_puts(
    struct SiteBuf* b,
    char const* text)
{
    size_t len = strlen(text);

    buf_reserve(b, len);
    memcpy(b->data + b->len, text, len + 1);
    b->len += len;
}

static void
buf_printf(
    struct SiteBuf* b,
    char const* format,
    ...) __attribute__((format(printf, 2, 3)));

static void
buf_printf(
    struct SiteBuf* b,
    char const* format,
    ...)
{
    va_list args;
    int need;

    va_start(args, format);
    need = vsnprintf(NULL, 0, format, args);
    va_end(args);
    assert(need >= 0);
    buf_reserve(b, (size_t)need);
    va_start(args, format);
    vsnprintf(b->data + b->len, (size_t)need + 1, format, args);
    va_end(args);
    b->len += (size_t)need;
}

/* `text` for an element body or a quoted attribute. */
static void
buf_esc(
    struct SiteBuf* b,
    char const* text)
{
    for( ; *text; text++ )
    {
        if( *text == '&' )
            buf_puts(b, "&amp;");
        else if( *text == '<' )
            buf_puts(b, "&lt;");
        else if( *text == '>' )
            buf_puts(b, "&gt;");
        else if( *text == '"' )
            buf_puts(b, "&quot;");
        else if( *text == '\'' )
            buf_puts(b, "&#39;");
        else
        {
            char one[2] = { *text, '\0' };

            buf_puts(b, one);
        }
    }
}

/* `text` percent-encoded for a query value. */
static void
buf_url(
    struct SiteBuf* b,
    char const* text)
{
    for( ; *text; text++ )
    {
        unsigned char ch = (unsigned char)*text;

        if( isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~' )
        {
            char one[2] = { (char)ch, '\0' };

            buf_puts(b, one);
        }
        else
            buf_printf(b, "%%%02X", ch);
    }
}

/* 1234567 -> "1,234,567". */
static void
buf_num(
    struct SiteBuf* b,
    long long value)
{
    char digits[32];
    int len;

    if( value < 0 )
    {
        buf_puts(b, "-");
        value = -value;
    }
    len = snprintf(digits, sizeof(digits), "%lld", value);
    for( int i = 0; i < len; i++ )
    {
        char one[2] = { digits[i], '\0' };

        if( i > 0 && (len - i) % 3 == 0 )
            buf_puts(b, ",");
        buf_puts(b, one);
    }
}

/* "26 Oct 2026": a day of the history (unix time / 86400), in UTC as the
 * days are counted. */
static void
buf_day(
    struct SiteBuf* b,
    long long day)
{
    time_t t = (time_t)(day * 86400);
    struct tm utc;
    char text[32];

    gmtime_r(&t, &utc);
    strftime(text, sizeof(text), "%d %b %Y", &utc);
    buf_puts(b, text);
}

/* "26 Oct 18:53": the sessions table's, where the year is noise. */
static void
buf_when(
    struct SiteBuf* b,
    long long when)
{
    time_t t = (time_t)when;
    struct tm local;
    char text[32];

    localtime_r(&t, &local);
    strftime(text, sizeof(text), "%d %b %H:%M", &local);
    buf_puts(b, text);
}

static void
buf_ago(
    struct SiteBuf* b,
    long long when,
    long long now)
{
    long long seconds = now - when;

    if( seconds < 60 )
        buf_puts(b, "just now");
    else if( seconds < 3600 )
        buf_printf(b, "%lld min ago", seconds / 60);
    else if( seconds < 86400 )
        buf_printf(b, "%lld hr ago", seconds / 3600);
    else
        buf_printf(b, "%lld day%s ago", seconds / 86400, seconds / 86400 == 1 ? "" : "s");
}

static void
buf_duration(
    struct SiteBuf* b,
    long long seconds)
{
    if( seconds < 60 )
        buf_printf(b, "%llds", seconds);
    else if( seconds < 3600 )
        buf_printf(b, "%lldm", seconds / 60);
    else
        buf_printf(b, "%lldh %02lldm", seconds / 3600, seconds / 60 % 60);
}

/* ------------------------------------------------------------------ */
/* The frame every page shares                                         */
/* ------------------------------------------------------------------ */

/* The Old School RuneScape website's look, in its own art (/site-art/,
 * src/websiteserver/site/art/, made by tools/site_art/build_site_art.py): the
 * stone wall between vine pillars, black boxes with a brown edge on the stone,
 * the page's body on a parchment scroll, stone-plate buttons, green links on
 * the stone and bold brown ones on the parchment, Kingthings Petrock for the
 * titles. */
static char const k_css[] =
    "@font-face{font-family:Petrock;font-display:swap;src:url(/site-art/petrock.woff) "
    "format('woff'),url(/site-art/petrock.ttf) format('truetype')}"
    ":root{color-scheme:dark;--ink:#000;--brown:#7b4f17;--title:#6d4211;--edge:#382418;"
    "--green:#90c040;--gold:#ffbb22;--plate:#d9c27e;--muted:#4a3412}"
    "*{box-sizing:border-box}"
    "html{background:#000}"
    "body{margin:0;color:#fff;font:14px/1.5 Arial,Helvetica,sans-serif;background:#000}"
    "a{color:var(--green);text-decoration:none}a:hover{text-decoration:underline}"
    ".wrap{max-width:915px;min-height:100vh;margin:0 auto;padding:1px 50px 0;"
    "background:#1a140e url(/site-art/bg.jpg) repeat-y center top}"
    "@media (max-width:760px){.wrap{padding:1px 8px 0}}"
    ".box{background:#000;border:2px solid var(--edge)}"
    ".login{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:4px 14px;"
    "max-width:750px;margin:10px auto;padding:3px 10px;font-size:13px;background:#000;"
    "border:2px solid var(--edge)}"
    ".login b{color:var(--gold)}.login form{margin:0}"
    ".login .acts{display:flex;gap:14px;align-items:center}"
    ".mini{display:inline-flex;align-items:center;gap:6px;font-weight:bold}"
    ".mini:before{content:'';width:19px;height:16px;background:url(/site-art/icon_play.gif) no-repeat center}"
    ".linkbtn{background:none;border:0;padding:0;color:var(--green);font:inherit;cursor:pointer}"
    ".linkbtn:hover{text-decoration:underline}"
    ".banner{display:block;text-align:center;margin:0 0 12px;line-height:0}"
    ".banner img{max-width:100%;height:auto}"
    ".hsbanner{max-width:777px;height:130px;margin:0 auto 12px;"
    "background:url(/site-art/hs_banner.gif) no-repeat center top}"
    ".hsframe{width:180px;margin:0 auto;position:relative;top:34px;padding:2px 0;text-align:center;"
    "font-size:13px;background:#000;border:2px solid var(--edge)}"
    ".hsframe strong{display:block;color:#fff}"
    "nav.tabs{display:flex;flex-wrap:wrap;justify-content:center;gap:6px;margin:0 0 30px}"
    "nav.tabs a{display:inline-flex;align-items:center;gap:6px;padding:6px 15px;font-size:13px;"
    "background:#000;border:2px solid var(--edge)}"
    "nav.tabs a:hover{text-decoration:none;filter:brightness(1.3)}"
    "nav.tabs a.on{background:#646464;color:#fff}"
    "nav.tabs img{height:15px;width:auto}"
    ".asbar{max-width:750px;margin:-18px auto 30px;padding:4px 10px;font-size:13px;background:#2a0a04;"
    "border:2px solid #7a1c12;display:flex;flex-wrap:wrap;gap:4px 14px;align-items:center}"
    ".asbar b{color:var(--gold)}.asbar form{margin:0}"
    /* The parchment: a 745 px scroll between its 765 px rolled ends. */
    "main.content{position:relative;max-width:815px;margin:11px auto 40px;color:var(--ink);"
    "padding:50px clamp(28px,9vw,75px);"
    "background:url(/site-art/scroll_middle.gif) repeat-y center top;"
    "background-size:min(745px,calc(100% - 20px)) auto}"
    "main.content:before,main.content:after{content:'';position:absolute;left:0;width:100%;height:50px;"
    "background:url(/site-art/scroll_top.gif) no-repeat center top;"
    "background-size:min(765px,100%) 50px;top:-11px;pointer-events:none}"
    "main.content:after{background-image:url(/site-art/scroll_bottom.gif);top:auto;bottom:-11px}"
    "main.bare{max-width:815px;margin:0 auto 30px}"
    ".content a{color:var(--brown);font-weight:bold}"
    ".title h1{margin:0 0 18px;text-align:center;font:normal 40px/1.1 Petrock,Georgia,serif;"
    "color:var(--title);text-shadow:1px 1px 1px #000}"
    ".title h1 small{display:block;font:bold 15px Arial,sans-serif;color:var(--ink);text-shadow:none;"
    "margin-top:4px}"
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,270px),1fr));gap:28px}"
    ".stack>*+*{margin-top:28px}"
    ".panel{min-width:0}"
    ".panel h2{margin:0 0 10px;font:normal 26px/1.2 Petrock,Georgia,serif;color:var(--ink);"
    "border-bottom:1px solid #6b7b17;padding-bottom:4px}"
    ".panel h2:not(:first-child){margin-top:28px}"
    ".panel p{margin:0 0 12px}"
    "table{width:100%;border-collapse:collapse;font-size:13px}"
    "th{text-align:left;padding:4px 6px;font-weight:bold;white-space:nowrap;"
    "border-bottom:2px solid rgba(0,0,0,.55)}"
    "td{padding:3px 6px;border-bottom:1px solid rgba(123,79,23,.28)}"
    "tbody tr:nth-child(even) td{background:rgba(255,255,255,.14)}"
    ".num{text-align:right;font-variant-numeric:tabular-nums;white-space:nowrap}"
    ".when{white-space:nowrap}"
    "tr.me td{background:rgba(144,192,64,.4)!important;font-weight:bold}"
    ".scroll{overflow-x:auto}"
    ".si{width:16px;height:16px;object-fit:contain;vertical-align:-3px;margin-right:6px}"
    /* The stone plates: the hiscores' search box, small and large buttons. */
    ".tiles{display:grid;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));gap:10px;"
    "margin:0 0 26px}"
    ".tile{background:url(/site-art/stone_box.gif) no-repeat center/100% 100%;padding:16px 10px;"
    "text-align:center;color:var(--plate)}"
    ".tile b{display:block;font-size:22px;color:#fff;line-height:1.2;text-shadow:1px 1px 0 #000}"
    ".tile span{font-size:12px;font-weight:bold}"
    ".cards{display:grid}"
    ".card{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:6px 16px;"
    "padding:10px 0;border-bottom:1px solid #6b7b17}"
    ".card .name{font-size:17px;font-weight:bold}"
    ".card .meta{font-size:13px;color:var(--muted)}"
    ".note{color:var(--muted);font-size:13px}"
    ".flash{padding:8px 12px;margin:0 0 16px;border:2px solid}"
    ".flash.ok{background:rgba(144,192,64,.35);border-color:#4d6b14}"
    ".flash.bad{background:rgba(194,62,46,.25);border-color:#7a1c12}"
    "label{display:block;margin:0 0 10px;font-size:13px;font-weight:bold}"
    "input,select{display:block;width:100%;max-width:320px;margin-top:3px;padding:6px;"
    "font:14px Arial,sans-serif;border:1px solid var(--brown);background:#fffbef;color:#000}"
    ".btn{display:inline-block;min-width:120px;padding:12px 24px;font:bold 14px Arial,sans-serif;"
    "color:#fff;cursor:pointer;text-shadow:1px 1px 0 #000;border:0;"
    "background:url(/site-art/stone_button.gif) no-repeat center/100% 100%}"
    ".btn:hover,.play:hover{filter:brightness(1.3);text-decoration:none}"
    ".btn.quiet{min-width:0;padding:5px 14px;font-size:13px;background:#000;"
    "border:2px solid var(--edge)}"
    ".row{display:flex;flex-wrap:wrap;gap:12px;align-items:center}"
    ".search{display:flex;gap:8px;margin:0 0 16px}.search input{margin:0}"
    ".hero{text-align:center;margin:0 0 30px}"
    ".hero h1{margin:0;font:normal clamp(40px,8vw,58px)/1.1 Petrock,Georgia,serif;color:var(--title);"
    "text-shadow:1px 1px 1px #000}"
    ".hero p{margin:8px 0 18px;font-size:15px}"
    ".hero p.beta{margin:12px 0 0;font-size:13px}"
    ".content a.play,a.play{display:inline-flex;align-items:center;justify-content:center;width:152px;"
    "height:126px;padding:0 18px;font:bold 19px/1.2 Arial,sans-serif;color:#fff;"
    "text-shadow:1px 1px 0 #000;background:url(/site-art/stone_plate.gif) no-repeat center}"
    ".chart{display:block;width:100%;height:auto;background:#2a1e14;border:2px solid var(--edge);margin:0}"
    ".badge{display:inline-block;font:bold 13px Arial,sans-serif;padding:2px 10px;vertical-align:middle;"
    "background:#000;color:var(--gold);border:2px solid var(--edge);text-shadow:none}"
    ".up{color:#2f6a12;font-weight:bold}"
    ".check{display:flex;gap:8px;align-items:center}"
    ".check input{display:inline;width:auto;margin:0}"
    ".content nav.subnav{display:flex;flex-wrap:wrap;justify-content:center;gap:6px;margin:0 0 22px}"
    ".content nav.subnav a{padding:4px 12px;font-size:13px;color:var(--green);font-weight:normal;"
    "background:#000;border:2px solid var(--edge)}"
    ".content nav.subnav a.on{background:#646464;color:#fff}"
    /* The hiscores: the skills in a box, the table on a small scroll, the
     * search on a stone plate. */
    ".hs{display:grid;grid-template-columns:170px minmax(0,380px) 152px;gap:22px;justify-content:center;"
    "align-items:start}"
    "@media (max-width:820px){.hs{grid-template-columns:minmax(0,1fr)}}"
    ".hs-skills{padding:8px 10px;font-size:13px}"
    ".hs-skills h3,.hs-find b{display:block;margin:0 0 6px;text-align:center;color:var(--plate);"
    "font-size:13px}"
    ".hs-skills a{display:block;padding:1px 4px}"
    ".hs-skills a.on{background:#646464;color:#fff}"
    "@media (max-width:820px){.hs-skills{display:flex;flex-wrap:wrap;gap:2px}.hs-skills h3{width:100%}}"
    ".hs-scroll{position:relative;margin:14px 0;padding:24px 14px;color:#000;min-height:300px;"
    "background:url(/site-art/hs_scroll_middle.gif) repeat-y;background-size:100% auto}"
    ".hs-scroll:before,.hs-scroll:after{content:'';position:absolute;left:0;width:100%;height:36px;"
    "background:url(/site-art/hs_scroll_top.gif) no-repeat center/100% 100%;top:-14px}"
    ".hs-scroll:after{background-image:url(/site-art/hs_scroll_bottom.gif);top:auto;bottom:-14px}"
    ".hs-scroll h2{margin:0 0 6px;text-align:center;font:normal 26px Petrock,Georgia,serif}"
    ".hs-scroll a{color:#000}"
    ".hs-scroll th{border-bottom:1px solid #000}"
    ".hs-scroll td{border:0;padding:1px 4px}"
    ".hs-scroll tbody tr:nth-child(even) td{background:none}"
    ".hs-pages{display:flex;justify-content:space-between;align-items:center;margin-top:10px;"
    "font-size:13px}"
    ".hs-pages a{color:var(--brown);font-weight:bold}"
    ".hs-find{width:152px;height:98px;margin:0 auto;display:flex;flex-direction:column;"
    "align-items:center;justify-content:center;gap:4px;"
    "background:url(/site-art/stone_box.gif) no-repeat center}"
    ".hs-find input{width:112px;margin:0;padding:2px 4px;font-size:13px}"
    ".hs-find .btn.quiet{padding:1px 10px;font-size:12px}"
    "footer{text-align:center;color:#aaa;font-size:12px;padding:0 16px 20px}";

/* Where the account site's Play Now goes: the gate's landing (the game). */
static char const*
site_landing(struct WebsiteGate const* gate)
{
    return gate->landing;
}

/* The page of the beta client, where a world has it beside its own
 * (v4/platform/web/make_folder.py). Looked for at each visit: it is put there
 * and taken away without a restart. */
#define SITE_BETA_ADDRESS "/v4/"
#define SITE_BETA_FILE "build-web/v4/index.html"

static int
site_has_beta_client(void)
{
    struct stat info;

    return stat(SITE_BETA_FILE, &info) == 0 && S_ISREG(info.st_mode);
}

/* Staff: a web login one of whose linked player accounts is `admin = 1`.
 * The gate's login itself makes nobody staff (torirs_server_auth.h); the
 * admin flag lives on the player accounts, so a login is as staff as the
 * accounts it holds. */
static int
site_is_staff(
    struct WebsiteGate const* gate,
    char const* who)
{
    char names[WEBSITE_LINKS_LIST_MAX][WEBSITE_LINKS_NAME_MAX];
    int linked = WebsiteLinks_List(gate->links, who, names, WEBSITE_LINKS_LIST_MAX);

    for( int i = 0; i < linked; i++ )
    {
        if( AccountClient_IsAdmin(names[i]) )
            return 1;
    }
    return 0;
}

int
WebsiteSite_IsStaff(
    struct WebsiteGate const* gate,
    char const* who)
{
    assert(gate);
    assert(who);
    return site_is_staff(gate, who);
}

/* The staff login behind this request when staff have signed in as another
 * login (website_gate.h WebsiteGate_SignInAs), else "". Set per request by
 * WebsiteSite_Handle; the handlers run one at a time, as g_view assumes. */
static char g_staff_behind[SITE_NAME_MAX];

/* Every web login's name, as the account server lists them. */
#define SITE_LOGINS_MAX 1024
static char g_logins[SITE_LOGINS_MAX][SITE_NAME_MAX];
static int g_login_count;

static void
collect_login(
    char const* name,
    void* ctx)
{
    (void)ctx;
    if( g_login_count < SITE_LOGINS_MAX )
        snprintf(g_logins[g_login_count++], SITE_NAME_MAX, "%s", name);
}

/* Fill g_logins; their count, or -1 when the account server did not answer. */
static int
site_logins(void)
{
    g_login_count = 0;
    WebsiteUsersDb_GateLoginEach(collect_login, NULL);
    return g_login_count;
}

/* The g_logins index of the login keyed `key` (as a ticket names it), or -1. */
static int
site_login_find(char const* key)
{
    for( int i = 0; i < g_login_count; i++ )
    {
        char have[SITE_NAME_MAX];

        ToriRSServer_SaveFileName(g_logins[i], have, sizeof(have));
        if( strcmp(have, key) == 0 )
            return i;
    }
    return -1;
}

/* Where a page's body sits: on the parchment scroll (every page but one), or
 * straight on the stone wall with its own boxes (the hiscores' table). */
enum SitePageLayout
{
    SITE_PAGE_SCROLL,
    SITE_PAGE_BARE,
};

static void
page_begin_as(
    struct SiteBuf* b,
    struct WebsiteGate const* gate,
    char const* who,
    char const* title,
    char const* nav,
    enum SitePageLayout layout)
{
    static char const* const k_nav[][3] = {
        { "/", "Home", "icon_home.gif" },
        { "/hiscores", "Hiscores", "icon_hiscores.gif" },
        { "/account", "Account", "icon_account.png" },
    };

    buf_init(b);
    buf_puts(b, "<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
                "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
                "<title>");
    buf_esc(b, title);
    buf_puts(b, " - ToriRS</title>\n<style>");
    buf_puts(b, k_css);
    buf_puts(b, "</style>\n</head>\n<body>\n<div class=\"wrap\">\n<div class=\"login\"><span>"
                "Signed in as <b>");
    buf_esc(b, who);
    buf_puts(b, "</b></span><span class=\"acts\"><a class=\"mini\" href=\"");
    buf_esc(b, site_landing(gate));
    buf_puts(b, "\">Play</a><form method=\"post\" action=\"/logout\">"
                "<button class=\"linkbtn\">Sign out</button></form></span></div>\n");
    /* The rock logo; the hiscores' and a player's page wear the hiscores'
     * banner instead, its name in the black box in the middle. */
    if( strcmp(nav, "/hiscores") == 0 )
        buf_puts(b, "<div class=\"hsbanner\"><div class=\"hsframe\"><strong>ToriRS Hiscores</strong>"
                    "<a href=\"/\">Home</a></div></div>\n");
    else
        buf_puts(b, "<a class=\"banner\" href=\"/\"><img src=\"/site-art/logo.png\" width=\"747\" "
                    "height=\"137\" alt=\"ToriRS\"></a>\n");
    buf_puts(b, "<nav class=\"tabs\">");
    for( size_t i = 0; i < sizeof(k_nav) / sizeof(k_nav[0]); i++ )
        buf_printf(b, "<a href=\"%s\"%s><img src=\"/site-art/%s\" alt=\"\">%s</a>", k_nav[i][0],
                   strcmp(nav, k_nav[i][0]) == 0 ? " class=\"on\"" : "", k_nav[i][2], k_nav[i][1]);
    /* Staff pages share one tab, and a row of their own under it. */
    if( site_is_staff(gate, who) )
        buf_printf(b, "<a href=\"/admin/users\"%s><img src=\"/site-art/icon_admin.png\" alt=\"\">"
                      "Admin</a>",
                   strncmp(nav, "/admin/", 7) == 0 ? " class=\"on\"" : "");
    buf_puts(b, "</nav>\n");
    if( g_staff_behind[0] )
    {
        buf_puts(b, "<div class=\"asbar\"><span>Staff view: <b>");
        buf_esc(b, g_staff_behind);
        buf_puts(b, "</b> is signed in as <b>");
        buf_esc(b, who);
        buf_puts(b, "</b>. Play plays this login's accounts.</span>"
                    "<form method=\"post\" action=\"/account/return\"><button class=\"linkbtn\">"
                    "Return to ");
        buf_esc(b, g_staff_behind);
        buf_puts(b, "</button></form></div>\n");
    }
    buf_puts(b, layout == SITE_PAGE_BARE ? "<main class=\"bare\">\n" : "<main class=\"content\">\n");
    if( strncmp(nav, "/admin/", 7) == 0 )
    {
        static char const* const k_admin[][2] = {
            { "/admin/users", "Users" },
            { "/admin/players", "Players" },
            { "/admin/recordings", "Recordings" },
            { "/admin/reports", "Reports" },
            { "/admin/tests", "Tests" },
            { "/admin/deploy", "Deploy" },
        };
        struct WebsiteDeployVersion version;

        buf_puts(b, "<nav class=\"subnav\">");
        for( size_t i = 0; i < sizeof(k_admin) / sizeof(k_admin[0]); i++ )
            buf_printf(b, "<a href=\"%s\"%s>%s</a>", k_admin[i][0],
                       strcmp(nav, k_admin[i][0]) == 0 ? " class=\"on\"" : "", k_admin[i][1]);
        buf_puts(b, "</nav>\n");
        /* What is live, on every staff page. */
        WebsiteDeploy_Version(&version);
        buf_puts(b, "<p class=\"note\" style=\"text-align:center;margin:-14px 0 18px\">Live: ");
        if( version.found )
        {
            buf_puts(b, "commit <code>");
            buf_esc(b, version.commit[0] ? version.commit : "?");
            buf_puts(b, "</code> &middot; content <code>");
            buf_esc(b, version.content[0] ? version.content : "?");
            buf_puts(b, "</code> &middot; built ");
            buf_esc(b, version.built[0] ? version.built : "?");
        }
        else
            buf_puts(b, "no VERSION.txt (not a package)");
        buf_puts(b, "</p>\n");
    }
}

static void
page_begin(
    struct SiteBuf* b,
    struct WebsiteGate const* gate,
    char const* who,
    char const* title,
    char const* nav)
{
    page_begin_as(b, gate, who, title, nav, SITE_PAGE_SCROLL);
}

static void
page_send(
    struct SiteBuf* b,
    struct HttpResponse* res,
    int status)
{
    buf_puts(b, "</main>\n<footer>ToriRS &middot; a private world</footer>\n</div>\n</body>\n"
                "</html>\n");
    res->status = status;
    snprintf(res->content_type, sizeof(res->content_type), "text/html; charset=utf-8");
    res->body = b->data;
    res->body_len = (int)b->len;
    res->owns_body = 1;
}

static void
redirect(
    struct HttpResponse* res,
    char const* location)
{
    res->status = 303;
    snprintf(res->location, sizeof(res->location), "%s", location);
}

/* ------------------------------------------------------------------ */
/* Players                                                             */
/* ------------------------------------------------------------------ */

struct SitePlayer
{
    /** As the save is keyed: the page's URL. */
    char key[SITE_NAME_MAX];
    char name[SITE_NAME_MAX];
    long long xp[SITE_SKILLS];
    int level[SITE_SKILLS];
    int total_level;
    long long total_xp;
    int combat;
    int quest_points;
    /** When the game last reported the player; 0 never played. */
    long long saved_at;
    /** Staff (`admin = 1` in the account record): never ranked. */
    int admin;
    /** The account server did not answer for this one. */
    int unknown;
};

/* The one page view the account server answers with; single-threaded, and
 * too big for the stack. */
static struct HiscoresPlayerView g_view;

static int
combat_level(int const* level)
{
    double base = 0.25 * (level[1] + level[SITE_HITPOINTS] + floor(level[5] / 2.0));
    double melee = 0.325 * (level[0] + level[2]);
    double range = 0.325 * floor(level[4] * 1.5);
    double magic = 0.325 * floor(level[6] * 1.5);
    double best = melee > range ? melee : range;

    if( magic > best )
        best = magic;
    return (int)floor(base + best);
}

static void
player_finish(struct SitePlayer* p)
{
    p->total_level = 0;
    p->total_xp = 0;
    for( int i = 0; i < SITE_SKILLS; i++ )
    {
        p->level[i] = HiscoresProto_LevelForXp(p->xp[i]);
        p->total_level += p->level[i];
        p->total_xp += p->xp[i];
    }
    p->combat = combat_level(p->level);
}

static void
player_from(
    struct HiscoresPlayer const* row,
    struct SitePlayer* out)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->key, sizeof(out->key), "%s", row->key);
    snprintf(out->name, sizeof(out->name), "%s", row->name);
    for( int i = 0; i < SITE_SKILLS; i++ )
        out->xp[i] = row->xp[i];
    out->quest_points = row->quest_points;
    out->saved_at = row->last_seen;
    out->admin = !row->ranked;
    player_finish(out);
}

/* A card for a player with no stats to show: never played, or the account
 * server did not answer. */
static void
player_blank(
    char const* key,
    char const* name,
    int unknown,
    struct SitePlayer* out)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->key, sizeof(out->key), "%s", key);
    snprintf(out->name, sizeof(out->name), "%s", name);
    out->xp[SITE_HITPOINTS] = 1154;
    out->unknown = unknown;
    player_finish(out);
}

/* The accounts linked to `who`, as players; the caller frees (ToriMem_Net). */
static int
linked_players(
    struct WebsiteGate* gate,
    char const* who,
    struct SitePlayer** out)
{
    char names[WEBSITE_LINKS_LIST_MAX][WEBSITE_LINKS_NAME_MAX];
    int linked = WebsiteLinks_List(gate->links, who, names, WEBSITE_LINKS_LIST_MAX);
    struct SitePlayer* list =
        ToriMem_Alloc(ToriMem_Net(), (size_t)(linked > 0 ? linked : 1) * sizeof(*list));

    assert(list);
    for( int i = 0; i < linked; i++ )
    {
        char key[SITE_NAME_MAX];
        int found;

        ToriRSServer_SaveFileName(names[i], key, sizeof(key));
        found = HiscoresClient_PlayerView(key, 0, &g_view);
        if( found > 0 )
            player_from(&g_view.player, &list[i]);
        else
            player_blank(key, names[i], found < 0, &list[i]);
    }
    *out = list;
    return linked > 0 ? linked : 0;
}

static int
owns(
    struct WebsiteGate* gate,
    char const* who,
    char const* key)
{
    char names[WEBSITE_LINKS_LIST_MAX][WEBSITE_LINKS_NAME_MAX];
    int linked = WebsiteLinks_List(gate->links, who, names, WEBSITE_LINKS_LIST_MAX);

    for( int i = 0; i < linked; i++ )
    {
        char have[SITE_NAME_MAX];

        ToriRSServer_SaveFileName(names[i], have, sizeof(have));
        if( strcmp(have, key) == 0 )
            return 1;
    }
    return 0;
}

static void
player_link_to(
    struct SiteBuf* b,
    char const* key,
    char const* name)
{
    buf_puts(b, "<a href=\"/players/");
    buf_esc(b, key);
    buf_puts(b, "\">");
    buf_esc(b, name);
    buf_puts(b, "</a>");
}

static void
player_link(
    struct SiteBuf* b,
    struct SitePlayer const* p)
{
    player_link_to(b, p->key, p->name);
}

/* The linked accounts as cards, with a link to each page. */
static void
linked_cards(
    struct SiteBuf* b,
    struct SitePlayer const* list,
    int count,
    int with_unlink)
{
    long long now = (long long)time(NULL);

    buf_puts(b, "<div class=\"cards\">");
    for( int i = 0; i < count; i++ )
    {
        struct SitePlayer const* p = &list[i];

        buf_puts(b, "<div class=\"card\"><div><div class=\"name\">");
        player_link(b, p);
        if( p->unknown )
            buf_puts(b, "</div><div class=\"meta\">Stats unavailable right now");
        else
        {
            buf_printf(b, "</div><div class=\"meta\">Combat %d &middot; Total level %d", p->combat,
                       p->total_level);
            if( p->saved_at )
            {
                buf_puts(b, " &middot; played ");
                buf_ago(b, p->saved_at, now);
            }
            else
                buf_puts(b, " &middot; not played yet");
        }
        buf_puts(b, "</div></div><div class=\"row\"><a href=\"/players/");
        buf_esc(b, p->key);
        buf_puts(b, "\">Stats</a>");
        if( with_unlink )
        {
            buf_puts(b, "<a href=\"/account/unlink?player=");
            buf_url(b, p->name);
            buf_puts(b, "\">Unlink</a>");
        }
        buf_puts(b, "</div></div>");
    }
    buf_puts(b, "</div>");
}

/* A rank from the view, after `prefix`; a dash for an unranked (staff) one. */
static void
buf_rank(
    struct SiteBuf* b,
    int rank,
    char const* prefix)
{
    if( rank > 0 )
        buf_printf(b, "%s%d", prefix, rank);
    else
        buf_puts(b, "&ndash;");
}

static void
unavailable_page(
    struct WebsiteGate const* gate,
    char const* who,
    char const* title,
    char const* nav,
    struct HttpResponse* res)
{
    struct SiteBuf b;

    page_begin(&b, gate, who, title, nav);
    buf_puts(&b, "<section class=\"panel\"><h2>Not available right now</h2><p>The account "
                 "service is not answering. Try again in a moment.</p></section>");
    page_send(&b, res, 503);
}

/* ------------------------------------------------------------------ */
/* Pages                                                               */
/* ------------------------------------------------------------------ */

static void
page_home(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpResponse* res)
{
    struct SiteBuf b;
    struct SitePlayer* mine;
    struct HiscoresRow top[SITE_TOP_ON_HOME];
    int ranked;
    int mine_count = linked_players(gate, who, &mine);
    int top_count =
        HiscoresClient_Hiscores(HISCORES_OVERALL, 0, SITE_TOP_ON_HOME, top, &ranked);

    page_begin(&b, gate, who, "Home", "/");
    buf_puts(&b, "<section class=\"hero\"><h1>Welcome to ToriRS</h1>"
                 "<p>An old world, kept by a few. Pick up where you left off.</p>"
                 "<a class=\"play\" href=\"");
    buf_esc(&b, site_landing(gate));
    buf_puts(&b, "\">Play Now</a>");
    if( site_has_beta_client() )
        buf_puts(&b, "<p class=\"beta\"><a href=\"" SITE_BETA_ADDRESS "\">Try the beta client (v4)</a><br>"
                     "The same world and characters, with settings of its own.</p>");
    buf_puts(&b, "</section>\n<div class=\"grid\">\n");

    buf_puts(&b, "<section class=\"panel\"><h2>Your accounts</h2>");
    if( mine_count > 0 )
        linked_cards(&b, mine, mine_count, 0);
    else
        buf_puts(&b, "<p>No player accounts are linked to this login yet.</p>"
                     "<p class=\"note\">Create or link one on the <a href=\"/account\">Account</a> page, or "
                     "choose <i>Link account</i> when you log in to the game. A linked account "
                     "plays from this login's Play Now and keeps its history here.</p>");
    buf_puts(&b, "<p class=\"note\" style=\"margin-top:12px\"><a href=\"/account\">Manage linked "
                 "accounts</a></p></section>\n");

    buf_puts(&b, "<section class=\"panel\"><h2>Top players</h2>");
    if( top_count < 0 )
        buf_puts(&b, "<p>The hiscores are not available right now.</p>");
    else if( top_count == 0 )
        buf_puts(&b, "<p>Nobody has played yet.</p>");
    else
    {
        buf_puts(&b, "<div class=\"scroll\"><table><thead><tr><th class=\"num\">Rank</th>"
                     "<th>Name</th><th class=\"num\">Total</th><th class=\"num\">XP</th></tr>"
                     "</thead><tbody>");
        for( int i = 0; i < top_count; i++ )
        {
            int total_level;
            long long total_xp;

            HiscoresProto_OverallSplit(top[i].score, &total_level, &total_xp);
            buf_printf(&b, "<tr><td class=\"num\">%d</td><td>", i + 1);
            player_link_to(&b, top[i].key, top[i].name);
            buf_printf(&b, "</td><td class=\"num\">%d</td><td class=\"num\">", total_level);
            buf_num(&b, total_xp);
            buf_puts(&b, "</td></tr>");
        }
        buf_puts(&b, "</tbody></table></div>"
                     "<p class=\"note\" style=\"margin-top:12px\"><a href=\"/hiscores\">All "
                     "hiscores</a></p>");
    }
    buf_puts(&b, "</section>\n</div>\n");
    ToriMem_Free(ToriMem_Net(), mine);
    page_send(&b, res, 200);
}

static void
page_hiscores(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    struct SiteBuf b;
    struct HiscoresRow* rows;
    char field[16] = "";
    int skill = -1;
    int page = 0;
    int ranked = 0;
    int pages;
    int count;
    int category;

    if( WebsiteGate_QueryField(req, "skill", field, sizeof(field)) )
    {
        skill = atoi(field);
        if( skill < 0 || skill >= SITE_SKILLS )
            skill = -1;
    }
    if( WebsiteGate_QueryField(req, "page", field, sizeof(field)) )
        page = atoi(field) - 1;
    if( page < 0 )
        page = 0;
    category = skill < 0 ? HISCORES_OVERALL : skill;
    rows = ToriMem_Alloc(ToriMem_Net(), SITE_HISCORES_PAGE * sizeof(*rows));
    assert(rows);
    count = HiscoresClient_Hiscores(category, page * SITE_HISCORES_PAGE, SITE_HISCORES_PAGE, rows,
                                   &ranked);
    if( count < 0 )
    {
        ToriMem_Free(ToriMem_Net(), rows);
        unavailable_page(gate, who, "Hiscores", "/hiscores", res);
        return;
    }
    pages = ranked > 0 ? (ranked + SITE_HISCORES_PAGE - 1) / SITE_HISCORES_PAGE : 1;
    /* Past the end: the last page instead. */
    if( page >= pages )
    {
        page = pages - 1;
        count = HiscoresClient_Hiscores(category, page * SITE_HISCORES_PAGE, SITE_HISCORES_PAGE,
                                       rows, &ranked);
        if( count < 0 )
            count = 0;
    }

    /* The Old School hiscores' page: the skills in a box on the left, the
     * table on a scroll in the middle, the search on a stone plate. */
    page_begin_as(&b, gate, who, "Hiscores", "/hiscores", SITE_PAGE_BARE);
    buf_puts(&b, "<div class=\"hs\">\n<nav class=\"hs-skills box\"><h3>Skills</h3>");
    buf_printf(&b, "<a href=\"/hiscores\"%s><img class=\"si\" src=\"/site-art/icon_hiscores.gif\" "
                   "alt=\"\">Overall</a>",
               skill < 0 ? " class=\"on\"" : "");
    for( int i = 0; i < SITE_SKILLS; i++ )
        buf_printf(&b, "<a href=\"/hiscores?skill=%d\"%s><img class=\"si\" "
                       "src=\"/site-art/skill_%s.gif\" alt=\"\">%s</a>",
                   i, i == skill ? " class=\"on\"" : "", k_skill_art[i], k_skill_names[i]);
    buf_printf(&b, "</nav>\n<section class=\"hs-scroll\"><h2>%s</h2>",
               skill < 0 ? "Overall" : k_skill_names[skill]);
    if( count == 0 )
        buf_puts(&b, "<p>Nobody has played yet.</p>");
    else
    {
        buf_puts(&b, "<div class=\"scroll\"><table><thead><tr><th class=\"num\">Rank</th>"
                     "<th>Name</th><th class=\"num\">Level</th><th class=\"num\">XP</th></tr>"
                     "</thead><tbody>");
        for( int i = 0; i < count; i++ )
        {
            int level;
            long long xp;

            if( skill < 0 )
                HiscoresProto_OverallSplit(rows[i].score, &level, &xp);
            else
            {
                xp = rows[i].score;
                level = HiscoresProto_LevelForXp(xp);
            }
            buf_printf(&b, "<tr%s><td class=\"num\">%d</td><td>",
                       owns(gate, who, rows[i].key) ? " class=\"me\"" : "",
                       page * SITE_HISCORES_PAGE + i + 1);
            player_link_to(&b, rows[i].key, rows[i].name);
            buf_printf(&b, "</td><td class=\"num\">%d</td><td class=\"num\">", level);
            buf_num(&b, xp);
            buf_puts(&b, "</td></tr>");
        }
        buf_puts(&b, "</tbody></table></div>");
        if( pages > 1 )
        {
            buf_puts(&b, "<div class=\"hs-pages\"><span>");
            if( page > 0 )
                buf_printf(&b, "<a href=\"/hiscores?skill=%d&amp;page=%d\">Previous</a>", skill,
                           page);
            buf_printf(&b, "</span><span>Page %d of %d</span><span>", page + 1, pages);
            if( page + 1 < pages )
                buf_printf(&b, "<a href=\"/hiscores?skill=%d&amp;page=%d\">Next</a>", skill,
                           page + 2);
            buf_puts(&b, "</span></div>");
        }
    }
    buf_puts(&b, "</section>\n<form class=\"hs-find\" method=\"get\" action=\"/players\">"
                 "<b>Search by name</b><input name=\"name\" maxlength=\"12\" "
                 "aria-label=\"Player name\"><button class=\"btn quiet\">Search</button></form>\n"
                 "</div>\n");
    ToriMem_Free(ToriMem_Net(), rows);
    page_send(&b, res, 200);
}

/* Total experience over time, one point per day it changed: inline SVG. */
static void
history_chart(
    struct SiteBuf* b,
    struct HiscoresPlayerView const* v)
{
    enum
    {
        W = 960,
        H = 240,
        PAD_L = 70,
        PAD_R = 16,
        PAD_T = 16,
        PAD_B = 34,
    };
    int points = v->chart_count;
    long long t0;
    long long t1;
    long long lo;
    long long hi;

    if( points < 2 )
    {
        buf_puts(b, "<p class=\"note\">The experience chart appears once two days have "
                    "experience recorded.</p>");
        return;
    }
    t0 = v->chart_day[0];
    t1 = v->chart_day[points - 1];
    lo = hi = v->chart_xp[0];
    for( int i = 1; i < points; i++ )
    {
        if( v->chart_xp[i] < lo )
            lo = v->chart_xp[i];
        if( v->chart_xp[i] > hi )
            hi = v->chart_xp[i];
    }
    if( hi == lo )
        hi = lo + 1;

    buf_printf(b, "<svg class=\"chart\" viewBox=\"0 0 %d %d\" role=\"img\" "
                  "aria-label=\"Total experience over time\">",
               W, H);
    /* Gridlines and the value axis: low, middle, high. */
    for( int g = 0; g <= 2; g++ )
    {
        double y = PAD_T + (H - PAD_T - PAD_B) * (1.0 - g / 2.0);
        long long value = lo + (hi - lo) * g / 2;

        buf_printf(b, "<line x1=\"%d\" x2=\"%d\" y1=\"%.1f\" y2=\"%.1f\" stroke=\"#4a3826\"/>",
                   PAD_L, W - PAD_R, y, y);
        buf_printf(b, "<text x=\"%d\" y=\"%.1f\" fill=\"#cdbf9e\" font-size=\"12\" "
                      "text-anchor=\"end\" font-family=\"Georgia,serif\">",
                   PAD_L - 6, y + 4);
        buf_num(b, value);
        buf_puts(b, "</text>");
    }
    /* The area, then the line over it. */
    {
        struct SiteBuf line;
        double last_x = PAD_L;

        buf_init(&line);
        for( int i = 0; i < points; i++ )
        {
            double x = PAD_L + (double)(W - PAD_L - PAD_R) * (double)(v->chart_day[i] - t0) /
                                   (double)(t1 - t0);
            double y = PAD_T + (double)(H - PAD_T - PAD_B) *
                                   (1.0 - (double)(v->chart_xp[i] - lo) / (double)(hi - lo));

            buf_printf(&line, "%s%.1f,%.1f", i == 0 ? "" : " ", x, y);
            last_x = x;
        }
        buf_printf(b, "<polygon fill=\"rgba(240,192,96,.18)\" points=\"%d,%d %s %.1f,%d\"/>", PAD_L,
                   H - PAD_B, line.data, last_x, H - PAD_B);
        buf_printf(b, "<polyline fill=\"none\" stroke=\"#f0c060\" stroke-width=\"2.5\" "
                      "stroke-linejoin=\"round\" points=\"%s\"/>",
                   line.data);
        ToriMem_Free(ToriMem_Net(), line.data);
    }
    /* The time axis: the first and the last day. */
    buf_printf(b, "<text x=\"%d\" y=\"%d\" fill=\"#cdbf9e\" font-size=\"12\" "
                  "font-family=\"Georgia,serif\">",
               PAD_L, H - 10);
    buf_day(b, t0);
    buf_printf(b, "</text><text x=\"%d\" y=\"%d\" fill=\"#cdbf9e\" font-size=\"12\" "
                  "text-anchor=\"end\" font-family=\"Georgia,serif\">",
               W - PAD_R, H - 10);
    buf_day(b, t1);
    buf_puts(b, "</text></svg>");
}

/* Gains over the last day, week and month, per skill that gained: the
 * experience now against the view's base for each window. */
static void
history_gains(
    struct SiteBuf* b,
    struct HiscoresPlayerView const* v,
    struct SitePlayer const* p)
{
    static char const* const k_window_names[HISCORES_GAIN_WINDOWS] = { "Day", "Week", "Month" };

    if( !v->has_history )
        return;
    buf_puts(b, "<h2>Experience gained</h2><div class=\"scroll\"><table><thead><tr>"
                "<th>Skill</th>");
    for( int w = 0; w < HISCORES_GAIN_WINDOWS; w++ )
        buf_printf(b, "<th class=\"num\">%s%s</th>", k_window_names[w],
                   v->gain_partial[w] ? "*" : "");
    buf_puts(b, "</tr></thead><tbody>");
    for( int s = -1; s < SITE_SKILLS; s++ )
    {
        int at = s < 0 ? SITE_SKILLS : s;
        long long current = s < 0 ? p->total_xp : p->xp[s];
        long long gain[HISCORES_GAIN_WINDOWS];
        int gained = 0;

        for( int w = 0; w < HISCORES_GAIN_WINDOWS; w++ )
        {
            gain[w] = current - v->gain_base[w][at];
            if( gain[w] > 0 )
                gained = 1;
        }
        if( !gained && s >= 0 )
            continue;
        buf_printf(b, "<tr><td>%s</td>", s < 0 ? "<b>Overall</b>" : k_skill_names[s]);
        for( int w = 0; w < HISCORES_GAIN_WINDOWS; w++ )
        {
            buf_printf(b, "<td class=\"num%s\">", gain[w] > 0 ? " up" : "");
            if( gain[w] > 0 )
                buf_puts(b, "+");
            buf_num(b, gain[w]);
            buf_puts(b, "</td>");
        }
        buf_puts(b, "</tr>");
    }
    buf_puts(b, "</tbody></table></div>");
    if( v->gain_partial[0] || v->gain_partial[1] || v->gain_partial[2] )
        buf_puts(b, "<p class=\"note\">* since the first recorded day.</p>");
}

/* The newest sessions: when, how long, what was gained, mostly where. */
static void
history_sessions(
    struct SiteBuf* b,
    struct HiscoresPlayerView const* v)
{
    buf_puts(b, "<h2>Recent sessions</h2>");
    if( v->session_count == 0 )
    {
        buf_puts(b, "<p class=\"note\">No sessions recorded yet: history starts with this "
                    "account's next log out.</p>");
        return;
    }
    buf_printf(b, "<p class=\"note\">%d session%s recorded, ", v->session_total,
               v->session_total == 1 ? "" : "s");
    buf_duration(b, v->played);
    buf_puts(b, " played.</p><div class=\"scroll\"><table><thead><tr><th>Logged in</th>"
                "<th class=\"num\">Length</th><th class=\"num\">XP gained</th>"
                "<th>Most trained</th></tr></thead><tbody>");
    for( int i = 0; i < v->session_count; i++ )
    {
        struct HiscoresSession const* s = &v->sessions[i];

        buf_puts(b, "<tr><td class=\"when\">");
        buf_when(b, s->start ? s->start : s->end);
        buf_puts(b, "</td><td class=\"num\">");
        if( s->start && s->end >= s->start )
            buf_duration(b, s->end - s->start);
        else
            buf_puts(b, "&ndash;");
        buf_puts(b, "</td><td class=\"num\">");
        if( s->xp_gained > 0 )
            buf_puts(b, "+");
        buf_num(b, s->xp_gained);
        buf_puts(b, "</td><td>");
        if( s->top_stat >= 0 && s->top_stat < SITE_SKILLS )
        {
            buf_printf(b, "%s (+", k_skill_names[s->top_stat]);
            buf_num(b, s->top_gain);
            buf_puts(b, ")");
        }
        else
            buf_puts(b, "&ndash;");
        buf_puts(b, "</td></tr>");
    }
    buf_puts(b, "</tbody></table></div>");
}

/* The adventure log: the newest lines, newest first. */
static void
adventure_log(
    struct SiteBuf* b,
    struct HiscoresPlayerView const* v)
{
    long long now = (long long)time(NULL);

    buf_puts(b, "<section class=\"panel\" style=\"margin:0 0 24px\"><h2>Adventure log</h2>");
    if( v->event_count == 0 )
    {
        buf_puts(b, "<p class=\"note\">Nothing yet: completed quests appear here.</p>"
                    "</section>\n");
        return;
    }
    buf_puts(b, "<div class=\"scroll\"><table><tbody>");
    for( int i = 0; i < v->event_count; i++ )
    {
        struct HiscoresEvent const* e = &v->events[i];

        buf_puts(b, "<tr><td class=\"when\">");
        buf_ago(b, e->time, now);
        buf_puts(b, "</td><td>");
        if( e->kind == TORIRSSERVER_ADVENTURE_QUEST )
        {
            buf_puts(b, "Completed the quest <b>");
            buf_esc(b, e->label);
            buf_puts(b, "</b>");
            if( e->amount > 0 )
                buf_printf(b, " <span class=\"note\">(+%d quest point%s)</span>", e->amount,
                           e->amount == 1 ? "" : "s");
        }
        else
            buf_esc(b, e->label);
        buf_puts(b, "</td></tr>");
    }
    buf_puts(b, "</tbody></table></div></section>\n");
}

static void
page_player(
    struct WebsiteGate* gate,
    char const* who,
    char const* key,
    struct HttpResponse* res)
{
    struct SiteBuf b;
    struct SitePlayer p;
    int mine = owns(gate, who, key);
    int found = HiscoresClient_PlayerView(key, mine, &g_view);
    long long now = (long long)time(NULL);

    if( found < 0 )
    {
        unavailable_page(gate, who, "Player", "/hiscores", res);
        return;
    }
    if( found == 0 )
    {
        page_begin(&b, gate, who, "Player not found", "/hiscores");
        buf_puts(&b, "<section class=\"panel\"><h2>No such player</h2><p>Nobody by that name has "
                     "played here.</p><p><a href=\"/hiscores\">Back to the hiscores</a></p>"
                     "</section>");
        page_send(&b, res, 404);
        return;
    }
    player_from(&g_view.player, &p);
    page_begin(&b, gate, who, p.name, "/hiscores");
    buf_puts(&b, "<div class=\"title\"><h1>");
    buf_esc(&b, p.name);
    if( mine )
        buf_puts(&b, " <span class=\"badge\">linked to you</span>");
    buf_puts(&b, "</h1></div>\n<div class=\"tiles\">");
    buf_printf(&b, "<div class=\"tile\"><b>%d</b><span>Combat level</span></div>", p.combat);
    buf_printf(&b, "<div class=\"tile\"><b>%d</b><span>Total level</span></div>", p.total_level);
    buf_puts(&b, "<div class=\"tile\"><b>");
    buf_num(&b, p.total_xp);
    buf_puts(&b, "</b><span>Total XP</span></div>");
    buf_printf(&b, "<div class=\"tile\"><b>%d</b><span>Quest points</span></div>", p.quest_points);
    buf_puts(&b, "<div class=\"tile\"><b>");
    buf_rank(&b, g_view.rank_overall, "#");
    buf_puts(&b, "</b><span>Overall rank</span></div>");
    buf_puts(&b, "<div class=\"tile\"><b>");
    buf_ago(&b, p.saved_at, now);
    buf_puts(&b, "</b><span>Last played</span></div></div>\n");

    /* An owner's history: the chart across the page, the tables beside the
     * skills. */
    if( mine )
    {
        buf_puts(&b, "<section class=\"panel\" style=\"margin:0 0 24px\"><h2>Total experience"
                     "</h2>");
        history_chart(&b, &g_view);
        buf_puts(&b, "</section>\n");
    }
    /* Everyone's adventure log is public, except staff's: theirs is only on
     * their own page. */
    if( !p.admin || mine )
        adventure_log(&b, &g_view);
    buf_puts(&b, "<div class=\"grid\">\n");

    buf_puts(&b, "<section class=\"panel\"><h2>Skills</h2><div class=\"scroll\"><table><thead>"
                 "<tr><th>Skill</th><th class=\"num\">Rank</th><th class=\"num\">Level</th>"
                 "<th class=\"num\">XP</th></tr></thead><tbody>");
    buf_puts(&b, "<tr><td><a href=\"/hiscores\"><img class=\"si\" src=\"/site-art/icon_hiscores.gif\" "
                 "alt=\"\"><b>Overall</b></a></td><td class=\"num\">");
    buf_rank(&b, g_view.rank_overall, "");
    buf_printf(&b, "</td><td class=\"num\">%d</td><td class=\"num\">", p.total_level);
    buf_num(&b, p.total_xp);
    buf_puts(&b, "</td></tr>");
    for( int s = 0; s < SITE_SKILLS; s++ )
    {
        buf_printf(&b, "<tr><td><a href=\"/hiscores?skill=%d\"><img class=\"si\" "
                       "src=\"/site-art/skill_%s.gif\" alt=\"\">%s</a></td><td class=\"num\">",
                   s, k_skill_art[s], k_skill_names[s]);
        buf_rank(&b, g_view.rank[s], "");
        buf_printf(&b, "</td><td class=\"num\">%d</td><td class=\"num\">", p.level[s]);
        buf_num(&b, p.xp[s]);
        buf_puts(&b, "</td></tr>");
    }
    buf_puts(&b, "</tbody></table></div></section>\n");

    buf_puts(&b, "<section class=\"panel\">");
    if( mine )
    {
        history_gains(&b, &g_view, &p);
        history_sessions(&b, &g_view);
    }
    else
        buf_puts(&b, "<h2>History</h2><p>Session history is private to the login this account "
                     "is linked to.</p><p class=\"note\">Your own linked accounts show their "
                     "sessions, play time and experience gained here.</p>");
    buf_puts(&b, "</section>\n</div>\n");
    page_send(&b, res, 200);
}

/* The name, and for staff the admin box: the create form's fields on
 * /account and /admin/users. */
static void
create_form_fields(
    struct SiteBuf* b,
    char const* name,
    int staff,
    int admin)
{
    buf_puts(b, "<label>Player name<input name=\"username\" maxlength=\"12\" required "
                "autocomplete=\"off\" value=\"");
    buf_esc(b, name ? name : "");
    buf_puts(b, "\"></label><p class=\"note\">1 to 12 letters, digits, spaces, - or _, with "
                "at least one letter.</p>");
    if( staff )
        buf_printf(b, "<label class=\"check\"><input type=\"checkbox\" name=\"admin\" "
                      "value=\"1\"%s> Admin (staff): the jmod crown and ::commands, off the "
                      "hiscores</label>",
                   admin ? " checked" : "");
}

static void
page_account(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res,
    int status,
    char const* error,
    char const* typed_name,
    char const* create_name,
    int create_admin)
{
    struct SiteBuf b;
    struct SitePlayer* mine;
    int mine_count = linked_players(gate, who, &mine);
    int staff = site_is_staff(gate, who);
    char done[16] = "";
    char player[SITE_NAME_MAX] = "";

    page_begin(&b, gate, who, "Account", "/account");
    buf_puts(&b, "<div class=\"title\"><h1>Account<small>");
    buf_esc(&b, who);
    buf_puts(&b, "</small></h1></div>\n");
    if( error )
    {
        buf_puts(&b, "<p class=\"flash bad\">");
        buf_esc(&b, error);
        buf_puts(&b, "</p>");
    }
    else if( WebsiteGate_QueryField(req, "done", done, sizeof(done)) &&
             WebsiteGate_QueryField(req, "player", player, sizeof(player)) )
    {
        buf_puts(&b, "<p class=\"flash ok\">");
        buf_esc(&b, player);
        if( strcmp(done, "created") == 0 )
            buf_puts(&b, " is made and linked to this login. Press Play and choose it on the "
                         "Play Now screen.");
        else if( strcmp(done, "linked") == 0 )
            buf_puts(&b, " is linked to this login. It now plays from this login's Play Now.");
        else
            buf_puts(&b, " is unlinked. Its own password signs it in again.");
        buf_puts(&b, "</p>");
    }
    buf_puts(&b, "<div class=\"grid\">\n<section class=\"panel\"><h2>Linked player accounts</h2>");
    if( mine_count > 0 )
        linked_cards(&b, mine, mine_count, 1);
    else
        buf_puts(&b, "<p>None yet.</p>");
    buf_puts(&b, "<p class=\"note\" style=\"margin-top:12px\">A linked account belongs to this "
                 "login alone: it signs in only from here, never with its own password, and "
                 "its session history is kept on its page.</p></section>\n");

    buf_puts(&b, "<div class=\"stack\"><section class=\"panel\"><h2>Create a player account</h2>"
                 "<form method=\"post\" action=\"/account/create\">");
    create_form_fields(&b, create_name, staff, create_admin);
    buf_puts(&b, "<button class=\"btn\">Create account</button></form>"
                 "<p class=\"note\" style=\"margin-top:12px\">The new account is linked to this "
                 "login: press Play and choose it on the Play Now screen. No password needed.</p>"
                 "</section>\n");

    buf_puts(&b, "<section class=\"panel\"><h2>Link a player account</h2>"
                 "<form method=\"post\" action=\"/account/link-player\">"
                 "<label>Player name<input name=\"username\" maxlength=\"12\" required "
                 "autocomplete=\"username\" value=\"");
    buf_esc(&b, typed_name ? typed_name : "");
    buf_puts(&b, "\"></label><label>Its password<input name=\"password\" type=\"password\" "
                 "maxlength=\"20\" required autocomplete=\"current-password\"></label>"
                 "<button class=\"btn\">Link account</button></form>"
                 "<p class=\"note\" style=\"margin-top:12px\">The password proves the account "
                 "is yours. After linking, that password stops working: the account plays "
                 "through this login. Use this for an account made in the game; a new one is "
                 "made above.</p>"
                 "</section>\n");
    /* The game page's device check (src/web/torirs_devicecheck.js) keeps its
     * "Don't ask again" in this browser's localStorage, which this page shares
     * with the game (one origin), so the way back is a button here, not a
     * form: the server never knows the setting. The key is the check's
     * STORE_KEY; the tab key is cleared too, so the next game tab asks. */
    buf_puts(&b, "<section class=\"panel\"><h2>Device check</h2>"
                 "<p id=\"devcheck-state\">Checking this browser&hellip;</p>"
                 "<button class=\"btn\" id=\"devcheck-reset\" type=\"button\" disabled>"
                 "Ask again next time</button>"
                 "<p class=\"note\" style=\"margin-top:12px\">Before the game loads it looks at "
                 "this device and suggests a renderer and a frame rate limit. This setting "
                 "belongs to this browser only.</p></section>\n");
    /* Low memory mode (owner, 2026-12-14): the player's toggle, never inferred
     * from "this is a phone". The game page decides from localStorage
     * `torirs.lowmem` (src/web/torirs_host.js lowMemoryDecide, which describes
     * the record); this writes only its `user` part, so a session that died
     * of memory stays recorded beside it. Untouched, the game decides: off,
     * unless a session in this browser ran out of memory. */
    buf_puts(
        &b,
        "<section class=\"panel\"><h2>Low memory mode</h2>"
        "<label class=\"check\"><input type=\"checkbox\" id=\"lowmem-on\" disabled> "
        "Low memory mode</label>"
        "<p id=\"lowmem-state\">Checking this browser&hellip;</p>"
        "<button class=\"btn quiet\" id=\"lowmem-auto\" type=\"button\" disabled>"
        "Let the game decide</button>"
        "<p class=\"note\" style=\"margin-top:12px\">Uses less memory. The game is drawn "
        "in software and with less detail, whatever renderer you chose, and may pause for a moment "
        "when the "
        "scene changes. Your renderer is back when you turn this off. Takes effect the "
        "next time the game loads. This setting belongs to this browser "
        "only.</p></section></div>\n</div>\n"
        "<script>(function(){\n"
        "var K='torirs.lowmem',box=document.getElementById('lowmem-on'),"
        "st=document.getElementById('lowmem-state'),auto=document.getElementById('lowmem-auto');\n"
        "function rec(){var t=null,r=null;try{t=localStorage.getItem(K);}catch(e){}"
        "if(!t)return{v:2};try{r=JSON.parse(t);}catch(e){r=null;}"
        "if(r&&typeof r==='object'&&r.v===2)return r;"
        "if(r&&typeof r==='object'&&r.v===1)return{v:2,death:r};"
        "return{v:2,death:{why:'an older page kept a mark',memory:null,legacy:true}};}\n"
        "function save(r){try{if(r.user||r.death)localStorage.setItem(K,JSON.stringify(r));"
        "else localStorage.removeItem(K);}catch(e){}}\n"
        "function show(){var r=rec(),u=r.user==='on'||r.user==='off'?r.user:null,"
        "d=r.death&&typeof r.death==='object'?r.death:null;box.disabled=false;"
        "box.checked=u?u==='on':!!d;auto.disabled=!u;"
        "if(u)st.textContent=(u==='on'?'On':'Off')+': you chose it'+(r.user_where?' on the '"
        "+r.user_where:'')+(r.user_at?', '+new Date(r.user_at).toLocaleDateString():'')+'.';"
        "else if(d)st.textContent='On for now: a session in this browser ran out of memory ('"
        "+d.why+'). It turns itself off after a few sessions that go well; untick it to "
        "keep it off.';"
        "else st.textContent='Off: the game decides, and turns it on only if a session in "
        "this browser runs out of memory.';}\n"
        "function done(){show();st.textContent+=' Takes effect the next time the game loads.';}\n"
        "box.addEventListener('change',function(){var r=rec();r.v=2;r.user=box.checked?'on':'off';"
        "r.user_at=Date.now();r.user_where='account page';delete r.suggested;save(r);done();});\n"
        "auto.addEventListener('click',function(){var r=rec();delete r.user;delete r.user_at;"
        "delete r.user_where;delete r.suggested;save(r);done();});\n"
        "show();})();</script>\n"
        "<script>(function(){\n"
        "var KEY='torirs.device_check',state=document.getElementById('devcheck-state'),"
        "btn=document.getElementById('devcheck-reset');\n"
        "function rec(){try{return JSON.parse(localStorage.getItem(KEY)||'null');}"
        "catch(e){return null;}}\n"
        "function show(){var r=rec(),c=false;try{c=localStorage.getItem("
        "'torirs.compat')==='1';}catch(e){}if(c){state.textContent='This browser plays "
        "in compatibility mode (flat colours, only the game on the page).';btn."
        "disabled=false;}else if(r&&r.dont_ask){state.textContent='Off in this "
        "browser: you chose \\u201cDon\\u2019t ask again\\u201d'+(r.at?' on '+new "
        "Date(r.at).toLocaleDateString():'')+'.';btn.disabled=false;}else{state."
        "textContent='On: the game asks each time you open it in a new tab.';btn."
        "disabled=true;}}\n"
        "btn.addEventListener('click',function(){try{localStorage.removeItem(KEY);"
        "localStorage.removeItem('torirs.compat');"
        "sessionStorage.removeItem('torirs.device_check_tab');}catch(e){}show();"
        "state.textContent+=' The next game tab will ask.';});\n"
        "show();})();</script>\n");
    ToriMem_Free(ToriMem_Net(), mine);
    page_send(&b, res, status);
}

static void
page_unlink_confirm(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    struct SiteBuf b;
    char player[SITE_NAME_MAX] = "";

    if( !WebsiteGate_QueryField(req, "player", player, sizeof(player)) || !player[0] )
    {
        redirect(res, "/account");
        return;
    }
    page_begin(&b, gate, who, "Unlink", "/account");
    buf_puts(&b, "<section class=\"panel\" style=\"max-width:560px\"><h2>Unlink ");
    buf_esc(&b, player);
    buf_puts(&b, "?</h2><p>It leaves this login: its card goes from the Play Now screen, its "
                 "history is no longer shown to you, and it signs in with its own password "
                 "again.</p><p class=\"note\">An account made on this site has no password "
                 "anyone knows: after unlinking, an operator has to set one before it can "
                 "play.</p><form method=\"post\" action=\"/account/unlink\" class=\"row\">"
                 "<input type=\"hidden\" name=\"player\" value=\"");
    buf_esc(&b, player);
    buf_puts(&b, "\"><button class=\"btn\">Unlink</button><a href=\"/account\">Cancel</a></form>"
                 "</section>");
    page_send(&b, res, 200);
}

/* `/account?done=<what>&player=<name>` */
static void
redirect_done(
    struct HttpResponse* res,
    char const* what,
    char const* player)
{
    struct SiteBuf b;

    buf_init(&b);
    buf_printf(&b, "/account?done=%s&player=", what);
    buf_url(&b, player);
    redirect(res, b.data);
    ToriMem_Free(ToriMem_Net(), b.data);
}


/* ------------------------------------------------------------------ */
/* Staff: session recordings                                           */
/* ------------------------------------------------------------------ */
/*
 * torirsserver writes every session of an account whose record says
 * `record = 1` to <saves>/recordings/<account>/<yyyymmdd-hhmmss>.bin, an
 * RSProx recording (torirsserver/torirs_server_recording.h). These pages list
 * them, switch recording on and off per account, serve the files, and play
 * one in the game page's replay mode (`/?replay=<url>`, web/torirs_host.js)
 * under manifests/manifest_replay.ini, the package's replay manifest. Staff
 * only: a recording holds everything the player saw and typed, private chat
 * included.
 */

#define SITE_RECORDINGS_MAX 4000

struct SiteRecording
{
    char account[SITE_NAME_MAX];
    /** "yyyymmdd-hhmmss.bin" */
    char file[32];
    /** Unix seconds: the name's start, and the file's last write. */
    long long start;
    long long last;
    long long size;
};

/* [a-z0-9_]+: what ToriRSServer_SaveFileName makes, so nothing else can name
 * a directory under recordings/. */
static int
recording_account_ok(char const* name)
{
    if( !name[0] || strlen(name) >= SITE_NAME_MAX )
        return 0;
    for( char const* c = name; *c; c++ )
    {
        if( !(islower((unsigned char)*c) || isdigit((unsigned char)*c) || *c == '_') )
            return 0;
    }
    return 1;
}

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian). */
static long long
days_from_civil(
    long long y,
    unsigned m,
    unsigned d)
{
    long long era;
    unsigned yoe, doy, doe;

    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

/* "yyyymmdd-hhmmss.bin" -> its UTC start in unix seconds, or -1. */
static long long
recording_file_start(char const* name)
{
    int y, mo, d, h, mi, se;
    char tail[8];

    if( strlen(name) != 19 )
        return -1;
    for( int i = 0; i < 15; i++ )
    {
        if( i == 8 ? name[i] != '-' : !isdigit((unsigned char)name[i]) )
            return -1;
    }
    if( strcmp(name + 15, ".bin") != 0 )
        return -1;
    if( sscanf(name, "%4d%2d%2d-%2d%2d%2d%4s", &y, &mo, &d, &h, &mi, &se, tail) != 7 )
        return -1;
    return days_from_civil(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + se;
}

static void
recordings_dir(
    char* out,
    size_t cap)
{
    snprintf(out, cap, "%s/recordings", ToriRSServer_SaveDir());
}

static int
recording_cmp(
    void const* a,
    void const* b)
{
    struct SiteRecording const* x = a;
    struct SiteRecording const* y = b;

    if( x->start != y->start )
        return x->start < y->start ? 1 : -1;
    return strcmp(x->account, y->account);
}

/* Every recording, newest first, or only `account`'s when it is not "". The
 * caller frees *out (ToriMem_Net). */
static int
recordings_list(
    char const* account,
    struct SiteRecording** out)
{
    char root[1024];
    DIR* top;
    struct dirent* entry;
    struct SiteRecording* list =
        ToriMem_Alloc(ToriMem_Net(), SITE_RECORDINGS_MAX * sizeof(*list));
    int count = 0;

    assert(list);
    *out = list;
    recordings_dir(root, sizeof(root));
    top = opendir(root);
    if( !top )
        return 0;
    while( (entry = readdir(top)) != NULL && count < SITE_RECORDINGS_MAX )
    {
        char dir[1280];
        DIR* files;
        struct dirent* file;

        if( !recording_account_ok(entry->d_name) )
            continue;
        if( account[0] && strcmp(account, entry->d_name) != 0 )
            continue;
        snprintf(dir, sizeof(dir), "%s/%s", root, entry->d_name);
        files = opendir(dir);
        if( !files )
            continue;
        while( (file = readdir(files)) != NULL && count < SITE_RECORDINGS_MAX )
        {
            char path[1600];
            struct stat st;
            long long start = recording_file_start(file->d_name);
            struct SiteRecording* r;

            if( start < 0 )
                continue;
            snprintf(path, sizeof(path), "%s/%s", dir, file->d_name);
            if( stat(path, &st) != 0 )
                continue;
            r = &list[count++];
            snprintf(r->account, sizeof(r->account), "%s", entry->d_name);
            snprintf(r->file, sizeof(r->file), "%s", file->d_name);
            r->start = start;
            r->last = (long long)st.st_mtime;
            r->size = (long long)st.st_size;
        }
        closedir(files);
    }
    closedir(top);
    qsort(list, (size_t)count, sizeof(*list), recording_cmp);
    return count;
}

static void
buf_bytes(
    struct SiteBuf* b,
    long long n)
{
    if( n < 1024 * 1024 )
        buf_printf(b, "%lld KB", (n + 1023) / 1024);
    else
        buf_printf(b, "%.1f MB", (double)n / (1024.0 * 1024.0));
}

static void
page_staff_only(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpResponse* res)
{
    struct SiteBuf b;

    page_begin(&b, gate, who, "Staff only", "");
    buf_puts(&b, "<section class=\"panel\" style=\"max-width:560px\"><h2>Staff only</h2>"
                 "<p>This page is for staff: a web login with a linked player account that is "
                 "an admin.</p></section>");
    page_send(&b, res, 403);
}

/* Staff: what is live, the last deploy and its log, and the button. */
static void
page_deploy(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpResponse* res,
    int status,
    char const* flash,
    int flash_ok)
{
    struct SiteBuf b;
    struct WebsiteDeployVersion v;
    struct WebsiteDeployStatus s;
    char* tail = ToriMem_Alloc(ToriMem_Net(), 6000);

    assert(tail);
    WebsiteDeploy_Version(&v);
    WebsiteDeploy_Status(&s);
    WebsiteDeploy_LogTail(tail, 6000);
    page_begin(&b, gate, who, "Deploy", "/admin/deploy");
    buf_puts(&b, "<div class=\"title\"><h1>Deploy<small>the latest v3 code and content, built "
                 "and restarted</small></h1></div>\n");
    if( flash )
    {
        buf_printf(&b, "<p class=\"flash %s\">", flash_ok ? "ok" : "bad");
        buf_esc(&b, flash);
        buf_puts(&b, "</p>");
    }
    buf_puts(&b, "<div class=\"grid\">\n<section class=\"panel\"><h2>Live</h2>");
    if( v.found )
    {
        buf_puts(&b, "<table><tbody><tr><th>Package</th><td>");
        buf_esc(&b, v.package);
        buf_puts(&b, "</td></tr><tr><th>Commit</th><td><code>");
        buf_esc(&b, v.commit);
        buf_puts(&b, "</code></td></tr><tr><th>Content</th><td><code>");
        buf_esc(&b, v.content);
        buf_puts(&b, "</code></td></tr><tr><th>Lane</th><td>");
        buf_esc(&b, v.lane);
        buf_puts(&b, "</td></tr><tr><th>Built</th><td>");
        buf_esc(&b, v.built);
        buf_puts(&b, "</td></tr></tbody></table>");
    }
    else
        buf_puts(&b, "<p>No VERSION.txt beside the servers: this is not a package from "
                     "tools/deploy/build_package.py.</p>");

    buf_puts(&b, "<h2>Deploy now</h2>");
    if( WebsiteDeploy_Configured() )
        buf_puts(&b, "<form method=\"post\" action=\"/admin/deploy\">"
                     "<label style=\"font-weight:normal\"><input type=\"checkbox\" name=\"kick_players\" "
                     "value=\"1\" style=\"display:inline;width:auto;margin-right:6px\">Restart even "
                     "with players online (they are kicked; their saves are kept)</label>"
                     "<button class=\"btn\">Deploy the latest v3</button></form>"
                     "<p class=\"note\" style=\"margin-top:12px\">Fetches origin/v3 and the "
                     "content it names, builds the package, backs up the saves, and restarts the "
                     "world: about six minutes, and this site goes down for the restart. An agent "
                     "does the same through /api/deploy with a token a staff login approves at "
                     "<a href=\"/device\">/device</a>.</p>");
    else
        buf_puts(&b, "<p>Deploys are not set up on this server: its torirsd.ini has no "
                     "TORIRS_DEPLOY_CMD (build_package.py --deploy-cmd).</p>");
    buf_puts(&b, "</section>\n<section class=\"panel\"><h2>Last deploy</h2>");
    if( s.found )
    {
        buf_puts(&b, "<table><tbody><tr><th>State</th><td><b>");
        buf_esc(&b, s.state);
        buf_puts(&b, "</b>");
        if( s.step[0] )
        {
            buf_puts(&b, " &middot; ");
            buf_esc(&b, s.step);
        }
        buf_puts(&b, "</td></tr><tr><th>Asked by</th><td>");
        buf_esc(&b, s.by);
        if( s.client[0] )
        {
            buf_puts(&b, " <span class=\"note\">via ");
            buf_esc(&b, s.client);
            buf_puts(&b, "</span>");
        }
        buf_puts(&b, "</td></tr><tr><th>From</th><td><code>");
        buf_esc(&b, s.from);
        buf_puts(&b, "</code></td></tr><tr><th>To</th><td><code>");
        buf_esc(&b, s.target);
        buf_puts(&b, "</code></td></tr><tr><th>Started</th><td>");
        buf_esc(&b, s.started);
        buf_puts(&b, "</td></tr><tr><th>Finished</th><td>");
        buf_esc(&b, s.finished);
        buf_puts(&b, "</td></tr></tbody></table>");
        if( s.message[0] )
        {
            buf_puts(&b, "<p>");
            buf_esc(&b, s.message);
            buf_puts(&b, "</p>");
        }
    }
    else
        buf_puts(&b, "<p class=\"note\">None yet.</p>");
    if( tail[0] )
    {
        buf_puts(&b, "<h2>Log</h2><pre style=\"max-height:420px;overflow:auto;white-space:pre-wrap;"
                     "font-size:12px;background:#fffbef;border:1px solid #c9b48a;padding:8px\">");
        buf_esc(&b, tail);
        buf_puts(&b, "</pre>");
    }
    buf_puts(&b, "<p class=\"note\"><a href=\"/admin/deploy\">Reload</a> to follow it.</p>"
                 "</section>\n</div>\n");
    ToriMem_Free(ToriMem_Net(), tail);
    page_send(&b, res, status);
}

/* One player account's row in the "who is recorded" table. */
struct SiteRecordedAccount
{
    char key[SITE_NAME_MAX];
    int record;
};

#define SITE_RECORDED_ACCOUNTS_MAX 1024

struct SiteRecordedAccounts
{
    struct SiteRecordedAccount* rows;
    int count;
};

/* AccountClient_Each's `each`: one row per player account. */
static void
recorded_account_add(
    struct AccountPlayerInfo const* account,
    void* ctx)
{
    struct SiteRecordedAccounts* list = ctx;
    struct SiteRecordedAccount* a;

    if( list->count >= SITE_RECORDED_ACCOUNTS_MAX )
        return;
    a = &list->rows[list->count++];
    snprintf(a->key, sizeof(a->key), "%s", account->key);
    a->record = account->record;
}

static int
recorded_account_cmp(
    void const* a,
    void const* b)
{
    struct SiteRecordedAccount const* x = a;
    struct SiteRecordedAccount const* y = b;

    if( x->record != y->record )
        return y->record - x->record;
    return strcmp(x->key, y->key);
}

static void
page_recordings(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    struct SiteBuf b;
    struct SiteRecording* list;
    char account[SITE_NAME_MAX] = "";
    char done[16] = "";
    char player[SITE_NAME_MAX] = "";
    struct SiteRecordedAccounts recorded;
    struct SiteRecordedAccount* accounts =
        ToriMem_Alloc(ToriMem_Net(), SITE_RECORDED_ACCOUNTS_MAX * sizeof(*accounts));
    int account_count = 0;
    long long total = 0;
    long long now = (long long)time(NULL);
    int count;

    assert(accounts);
    WebsiteGate_QueryField(req, "account", account, sizeof(account));
    if( account[0] && !recording_account_ok(account) )
        account[0] = '\0';
    WebsiteGate_QueryField(req, "done", done, sizeof(done));
    WebsiteGate_QueryField(req, "player", player, sizeof(player));
    count = recordings_list(account, &list);

    /* The account server's list; a silent one lists none. */
    recorded.rows = accounts;
    recorded.count = 0;
    AccountClient_Each("", recorded_account_add, &recorded);
    account_count = recorded.count;
    qsort(accounts, (size_t)account_count, sizeof(*accounts), recorded_account_cmp);

    page_begin(&b, gate, who, "Recordings", "/admin/recordings");
    buf_puts(&b, "<div class=\"title\"><h1>Recordings<small>every packet of a recorded "
                 "account's sessions, both ways</small></h1></div>\n");
    if( done[0] && player[0] )
    {
        buf_puts(&b, "<p class=\"flash ok\">Recording ");
        buf_esc(&b, strcmp(done, "on") == 0 ? "on" : "off");
        buf_puts(&b, " for <b>");
        buf_esc(&b, player);
        buf_puts(&b, "</b>, from its next login.</p>");
    }
    buf_puts(&b, "<div class=\"stack\">");

    /* The sessions. */
    buf_puts(&b, "<section class=\"panel\"><h2>Sessions");
    if( account[0] )
    {
        buf_puts(&b, " of ");
        buf_esc(&b, account);
        buf_puts(&b, " <a class=\"note\" href=\"/admin/recordings\">(all)</a>");
    }
    buf_puts(&b, "</h2>");
    if( count == 0 )
        buf_puts(&b, "<p>No recordings yet. Switch an account on below; its next login is "
                     "recorded.</p>");
    else
    {
        buf_puts(&b, "<div class=\"scroll\"><table><thead><tr><th>Account</th><th>Started</th>"
                     "<th class=\"num\">Length</th><th class=\"num\">Size</th><th></th>"
                     "</tr></thead><tbody>");
        for( int i = 0; i < count; i++ )
        {
            struct SiteRecording const* r = &list[i];
            long long length = r->last - r->start;

            total += r->size;
            buf_puts(&b, "<tr><td><a href=\"/admin/recordings?account=");
            buf_url(&b, r->account);
            buf_puts(&b, "\">");
            buf_esc(&b, r->account);
            buf_puts(&b, "</a></td><td class=\"when\">");
            buf_when(&b, r->start);
            buf_puts(&b, "</td><td class=\"num\">");
            buf_duration(&b, length > 0 ? length : 0);
            /* Written in the last minute: probably still being recorded. */
            if( now - r->last < 60 )
                buf_puts(&b, " <span class=\"badge\">live</span>");
            buf_puts(&b, "</td><td class=\"num\">");
            buf_bytes(&b, r->size);
            buf_puts(&b, "</td><td class=\"row\" style=\"flex-wrap:nowrap\">"
                         "<a href=\"/admin/replay?f=");
            buf_url(&b, r->account);
            buf_puts(&b, "/");
            buf_url(&b, r->file);
            buf_puts(&b, "\">Watch</a><a href=\"/admin/recordings/file/");
            buf_esc(&b, r->account);
            buf_puts(&b, "/");
            buf_esc(&b, r->file);
            buf_puts(&b, "\" download>.bin</a></td></tr>");
        }
        buf_puts(&b, "</tbody></table></div><p class=\"note\" style=\"margin-top:12px\">");
        buf_printf(&b, "%d recording%s, ", count, count == 1 ? "" : "s");
        buf_bytes(&b, total);
        buf_puts(&b, " on disk. A .bin is an RSProx recording: the rsprox tools read it "
                     "too.</p>");
    }
    buf_puts(&b, "</section>");

    /* Who is recorded. */
    buf_puts(&b, "<section class=\"panel\"><h2>Recorded accounts</h2>"
                 "<p class=\"note\">Read at each login: switching takes effect the next time "
                 "the player logs in. The same switch is <code>./torirsctl record &lt;name&gt; "
                 "on|off</code>.</p><div class=\"scroll\"><table><thead><tr><th>Player "
                 "account</th><th>Recording</th><th></th></tr></thead><tbody>");
    for( int i = 0; i < account_count; i++ )
    {
        struct SiteRecordedAccount const* a = &accounts[i];

        buf_puts(&b, "<tr><td>");
        buf_esc(&b, a->key);
        buf_puts(&b, "</td><td>");
        buf_puts(&b, a->record ? "<b>on</b>" : "off");
        buf_puts(&b, "</td><td><form method=\"post\" action=\"/admin/recordings/record\" "
                     "style=\"margin:0\"><input type=\"hidden\" name=\"player\" value=\"");
        buf_esc(&b, a->key);
        buf_printf(&b, "\"><input type=\"hidden\" name=\"state\" value=\"%s\">"
                       "<button class=\"btn%s\">Turn %s</button></form></td></tr>",
                   a->record ? "off" : "on", a->record ? " quiet" : "",
                   a->record ? "off" : "on");
    }
    buf_puts(&b, "</tbody></table></div></section></div>");
    ToriMem_Free(ToriMem_Net(), accounts);
    ToriMem_Free(ToriMem_Net(), list);
    page_send(&b, res, 200);
}

/* `/admin/recordings/file/<account>/<file>`: the bytes. */
static void
serve_recording(
    char const* rest,
    struct HttpResponse* res)
{
    char account[SITE_NAME_MAX];
    char file[32];
    char root[1024];
    char path[1600];
    size_t slash = strcspn(rest, "/");
    FILE* f;
    long size;
    uint8_t* data;

    res->status = 404;
    if( slash == 0 || slash >= sizeof(account) || rest[slash] != '/' )
        return;
    snprintf(account, sizeof(account), "%.*s", (int)slash, rest);
    snprintf(file, sizeof(file), "%.*s", (int)strcspn(rest + slash + 1, "?#"), rest + slash + 1);
    if( !recording_account_ok(account) || recording_file_start(file) < 0 )
        return;
    recordings_dir(root, sizeof(root));
    snprintf(path, sizeof(path), "%s/%s/%s", root, account, file);
    f = fopen(path, "rb");
    if( !f )
        return;
    if( fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0 )
    {
        fclose(f);
        return;
    }
    data = ToriMem_Alloc(ToriMem_Net(), (size_t)(size > 0 ? size : 1));
    assert(data);
    /* A recording still being written grows while this reads: the length
     * read is what is sent, and it ends on a record boundary because the
     * server writes whole records. */
    size = (long)fread(data, 1, (size_t)size, f);
    fclose(f);
    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type), "application/octet-stream");
    res->body = data;
    res->body_len = (int)size;
    res->owns_body = 1;
}

/* ------------------------------------------------------------------ */
/* Reports                                                             */
/* ------------------------------------------------------------------ */

/* What players sent with the chatbox's Report button, as the world kept it
 * (torirsserver/torirs_server_reportfile.h). Read only: the world deletes them
 * when they are old enough. */

#define SITE_REPORTS_PAGE 50

/* The rules of the client's report form, by the number it gives them
 * (clientscript 5084, reportabuse_rule_init). Four numbers stand for two rules
 * each there, and the packet carries only the number. */
static char const* const k_report_rules[] = {
    [4] = "Exploiting a bug",
    [5] = "Staff impersonation",
    [6] = "Buying/selling accounts and services",
    [7] = "Macroing or use of bots",
    [8] = "PvP cheating, or boxing in the Deadman Tournament",
    [9] = "Real-world trading, or encouraging rule breaking",
    [11] = "Advertising websites",
    [12] = "Muling in the Deadman Tournament",
    [13] = "Asking for or providing contact information",
    [15] = "Scamming",
    [16] = "Seriously offensive language",
    [17] = "Solicitation",
    [18] = "Disruptive behaviour",
    [19] = "Offensive display name",
    [20] = "Real-life threats",
    [21] = "Breaking real-world laws",
    [22] = "Player-run games of chance, or deathmatching",
};

/* A report's text, escaped. The client's form writes a new line as <br> and
 * its own angle brackets as <lt> and <gt> (bugreport_parse). */
static void
buf_report_text(
    struct SiteBuf* b,
    char const* text)
{
    while( *text )
    {
        char one[2] = { *text, '\0' };

        if( strncmp(text, "<br>", 4) == 0 )
        {
            buf_puts(b, "<br>");
            text += 4;
            continue;
        }
        if( strncmp(text, "<lt>", 4) == 0 || strncmp(text, "<gt>", 4) == 0 )
        {
            buf_puts(b, text[1] == 'l' ? "&lt;" : "&gt;");
            text += 4;
            continue;
        }
        buf_esc(b, one);
        text++;
    }
}

/* An account's name, as a link to its editor. */
static void
buf_report_account(
    struct SiteBuf* b,
    char const* account,
    char const* shown)
{
    buf_puts(b, "<a href=\"/admin/players/");
    buf_url(b, account);
    buf_puts(b, "\">");
    buf_esc(b, shown);
    buf_puts(b, "</a>");
    if( strcasecmp(account, shown) != 0 )
    {
        buf_puts(b, " <span class=\"note\">(");
        buf_esc(b, account);
        buf_puts(b, ")</span>");
    }
}

static void
buf_report_row(
    struct SiteBuf* b,
    struct ToriRSServerReport const* r)
{
    buf_puts(b, "<tr><td class=\"when\">");
    buf_when(b, r->time);
    buf_puts(b, "</td><td>");
    buf_report_account(b, r->account, r->name[0] ? r->name : r->account);
    if( r->staff )
        buf_puts(b, " <span class=\"badge\">staff</span>");
    buf_printf(b, "<br><span class=\"note\">at %d, %d, level %d; revision %d</span></td><td>", r->x,
               r->z, r->level, r->revision);
    if( r->kind == TORIRSSERVER_REPORT_BUG )
    {
        buf_puts(b, "<b>Bug:</b> ");
        buf_report_text(b, r->description);
        if( r->instructions[0] )
        {
            buf_puts(b, "<br><b>How to repeat it:</b> ");
            buf_report_text(b, r->instructions);
        }
    }
    else
    {
        char const* rule = NULL;

        if( r->rule >= 0 && r->rule < (int)(sizeof(k_report_rules) / sizeof(k_report_rules[0])) )
            rule = k_report_rules[r->rule];
        buf_puts(b, "<b>Abuse by</b> ");
        if( r->reported_account[0] )
            buf_report_account(b, r->reported_account, r->reported);
        else
        {
            buf_esc(b, r->reported);
            buf_puts(b, " <span class=\"note\">(not in the game at the time)</span>");
        }
        buf_puts(b, "<br><b>Rule:</b> ");
        if( rule )
            buf_esc(b, rule);
        else
            buf_printf(b, "number %d", r->rule);
        if( r->mute )
            buf_puts(b, "<br>Asked for a mute; the game has none.");
        if( r->said_count == 0 )
            buf_puts(b, "<br><span class=\"note\">Said nothing aloud in the ten minutes before."
                        "</span>");
        for( int i = 0; i < r->said_count; i++ )
        {
            long long const before = r->time - r->said[i].time;

            buf_printf(b, "<br><span class=\"note\">%lld:%02lld before</span> ", before / 60,
                       before % 60);
            buf_esc(b, r->said[i].text);
        }
    }
    buf_puts(b, "</td></tr>");
}

/* `/admin/reports[?kind=bug|abuse][&page=P]` */
static void
page_reports(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    static char const* const k_kinds[][2] = { { "", "All" }, { "bug", "Bugs" }, { "abuse", "Abuse" } };
    struct SiteBuf b;
    struct ToriRSServerReportFile* files;
    struct ToriRSServerReport* report = ToriMem_Alloc(ToriMem_Net(), sizeof(*report));
    char kind[8] = "";
    char page_text[12] = "";
    long long const oldest = (long long)time(NULL) - TORIRSSERVER_REPORT_KEEP_DAYS * 86400LL;
    int count;
    int kept = 0;
    int page;
    int pages;

    assert(report);
    WebsiteGate_QueryField(req, "kind", kind, sizeof(kind));
    if( strcmp(kind, "bug") != 0 && strcmp(kind, "abuse") != 0 )
        kind[0] = '\0';
    WebsiteGate_QueryField(req, "page", page_text, sizeof(page_text));
    count = ToriRSServer_ReportFiles("", &files);
    for( int i = 0; i < count; i++ )
    {
        /* A world that is down deletes nothing: the page still keeps the term. */
        if( files[i].time < oldest )
            continue;
        if( kind[0] && files[i].kind != (strcmp(kind, "bug") == 0 ? TORIRSSERVER_REPORT_BUG
                                                                   : TORIRSSERVER_REPORT_ABUSE) )
            continue;
        files[kept++] = files[i];
    }
    pages = kept > 0 ? (kept + SITE_REPORTS_PAGE - 1) / SITE_REPORTS_PAGE : 1;
    page = atoi(page_text);
    if( page < 1 )
        page = 1;
    if( page > pages )
        page = pages;

    page_begin(&b, gate, who, "Reports", "/admin/reports");
    buf_puts(&b, "<div class=\"title\"><h1>Reports<small>what players sent with the chatbox's "
                 "Report button, newest first</small></h1></div>\n<section class=\"panel\">"
                 "<p class=\"row\">");
    for( size_t i = 0; i < sizeof(k_kinds) / sizeof(k_kinds[0]); i++ )
    {
        if( strcmp(kind, k_kinds[i][0]) == 0 )
            buf_printf(&b, "<b>%s</b> ", k_kinds[i][1]);
        else
            buf_printf(&b, "<a href=\"/admin/reports?kind=%s\">%s</a> ", k_kinds[i][0],
                       k_kinds[i][1]);
    }
    buf_puts(&b, "</p>");
    if( kept == 0 )
        buf_puts(&b, "<p>No reports.</p>");
    else
    {
        buf_puts(&b, "<div class=\"scroll\"><table><thead><tr><th>When</th><th>From</th>"
                     "<th>Report</th></tr></thead><tbody>");
        for( int i = (page - 1) * SITE_REPORTS_PAGE; i < kept && i < page * SITE_REPORTS_PAGE; i++ )
        {
            /* Gone since it was listed: the world's own sweep. */
            if( !ToriRSServer_ReportFileRead(files[i].account, files[i].file, report) )
                continue;
            buf_report_row(&b, report);
        }
        buf_puts(&b, "</tbody></table></div>");
        if( pages > 1 )
        {
            buf_puts(&b, "<p class=\"row\">");
            if( page > 1 )
                buf_printf(&b, "<a href=\"/admin/reports?kind=%s&amp;page=%d\">Newer</a> ", kind,
                           page - 1);
            buf_printf(&b, "<span class=\"note\">page %d of %d</span>", page, pages);
            if( page < pages )
                buf_printf(&b, " <a href=\"/admin/reports?kind=%s&amp;page=%d\">Older</a>", kind,
                           page + 1);
            buf_puts(&b, "</p>");
        }
    }
    buf_printf(&b, "<p class=\"note\">%d report%s. Each is deleted %d days after it was sent.</p>"
                   "</section>",
               kept, kept == 1 ? "" : "s", TORIRSSERVER_REPORT_KEEP_DAYS);
    ToriMem_Free(ToriMem_Net(), files);
    ToriMem_Free(ToriMem_Net(), report);
    page_send(&b, res, 200);
}

/* The replay page's speeds: the select's values, `u` unlocked. `speed=` on
 * the page's URL picks one (the Tests page links with its own choice). */
static char const* const k_replay_speeds[][2] = {
    { "1", "1x" }, { "1.5", "1.5x" }, { "2", "2x" }, { "4", "4x" }, { "u", "Unlocked" },
};

static char const*
replay_speed_pick(char const* asked)
{
    for( size_t i = 0; i < sizeof(k_replay_speeds) / sizeof(k_replay_speeds[0]); i++ )
    {
        if( strcmp(asked, k_replay_speeds[i][0]) == 0 )
            return k_replay_speeds[i][0];
    }
    return "1";
}

/* `/admin/replay?f=<account>/<file>[&speed=1|1.5|2|4|u]`: the game page in
 * replay mode, framed, with a scrubber over its ToriRS_Replay controls
 * (web/torirs_host.js) and the speed: a multiple of the recording's pace, or
 * unlocked (as fast as the browser runs it). */
static void
page_replay(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    struct SiteBuf b;
    char f[96] = "";
    char asked[8] = "";
    char account[SITE_NAME_MAX];
    char const* file;
    char const* speed;
    size_t slash;

    WebsiteGate_QueryField(req, "f", f, sizeof(f));
    WebsiteGate_QueryField(req, "speed", asked, sizeof(asked));
    speed = replay_speed_pick(asked);
    slash = strcspn(f, "/");
    if( slash == 0 || slash >= sizeof(account) || f[slash] != '/' )
    {
        redirect(res, "/admin/recordings");
        return;
    }
    snprintf(account, sizeof(account), "%.*s", (int)slash, f);
    file = f + slash + 1;
    if( !recording_account_ok(account) || recording_file_start(file) < 0 )
    {
        redirect(res, "/admin/recordings");
        return;
    }

    page_begin(&b, gate, who, "Replay", "/admin/recordings");
    buf_puts(&b, "<style>main{max-width:1400px}"
                 ".replay{display:block;width:100%;aspect-ratio:4/3;max-height:80vh;"
                 "border:2px solid var(--edge);border-radius:4px;background:#000}"
                 ".scrub{display:flex;flex-wrap:wrap;gap:8px 12px;align-items:center;margin:12px 0}"
                 ".scrub input[type=range]{flex:1;min-width:200px;max-width:none;margin:0}"
                 ".scrub .tick{font-variant-numeric:tabular-nums;min-width:150px}"
                 ".scrub input[type=number]{width:110px;margin:0;display:inline-block}</style>");
    buf_puts(&b, "<div class=\"title\"><h1>Replay<small>");
    buf_esc(&b, account);
    buf_puts(&b, " &middot; ");
    buf_when(&b, recording_file_start(file));
    buf_puts(&b, " &middot; <a href=\"/admin/recordings?account=");
    buf_url(&b, account);
    buf_puts(&b, "\">back</a></small></h1></div>");
    buf_puts(&b, "<iframe class=\"replay\" id=\"replay\" allow=\"autoplay; fullscreen\" "
                 "title=\"Replay\"></iframe>"
                 "<div class=\"scrub\">"
                 "<button class=\"btn\" id=\"play\" disabled>Pause</button>"
                 "<label style=\"margin:0\">Speed <select id=\"speed\" "
                 "style=\"display:inline;width:auto;margin:0\">");
    for( size_t i = 0; i < sizeof(k_replay_speeds) / sizeof(k_replay_speeds[0]); i++ )
        buf_printf(&b, "<option value=\"%s\"%s>%s</option>", k_replay_speeds[i][0],
                   strcmp(speed, k_replay_speeds[i][0]) == 0 ? " selected" : "",
                   k_replay_speeds[i][1]);
    buf_puts(&b, "</select></label>"
                 "<input type=\"range\" id=\"pos\" min=\"0\" max=\"0\" value=\"0\" disabled>"
                 "<span class=\"tick\" id=\"tick\">loading&hellip;</span>"
                 "<form id=\"go\" style=\"margin:0\" class=\"row\"><input type=\"number\" "
                 "id=\"to\" min=\"0\" placeholder=\"tick\"><button class=\"btn quiet\">Go"
                 "</button></form></div>"
                 "<p class=\"note\">A tick is 0.6 s; 2x plays two ticks in that time, and "
                 "Unlocked as many as your browser can draw. Seeking replays the session "
                 "from the "
                 "nearest checkpoint, so a far jump forward takes a moment the first time. "
                 "The player's own clicks are not shown, only what the server sent "
                 "back.</p>");
    buf_puts(&b, "<script>(function(){\n"
                 "var file='/admin/recordings/file/");
    buf_esc(&b, account);
    buf_puts(&b, "/");
    buf_esc(&b, file);
    buf_puts(&b, "';\n"
        "var gl=false;try{gl=!!document.createElement('canvas').getContext('webgl2');}catch(e){}\n"
        "var sp=document.getElementById('speed');\n"
        "var q=new URLSearchParams({replay:file,args:'--manifest,manifests/manifest_replay.ini'"
        "+(gl?',--webgl2-zbuffer':''),ws:'ws'});\n"
        "if(sp.value==='u')q.set('unlocked','1');else if(sp.value!=='1')q.set('speed',sp.value);\n"
        "var frame=document.getElementById('replay');frame.src='/?'+q;\n"
        "var play=document.getElementById('play'),"
        "pos=document.getElementById('pos'),tick=document.getElementById('tick'),"
        "go=document.getElementById('go'),to=document.getElementById('to');\n"
        "var dragging=false;\n"
        "function ctl(){try{return frame.contentWindow&&frame.contentWindow.ToriRS_Replay;}"
        "catch(e){return null;}}\n"
        "function secs(t){var s=Math.round(t*0.6),m=Math.floor(s/60),h=Math.floor(m/60);"
        "return (h?h+':'+String(m%60).padStart(2,'0'):m)+':'+String(s%60).padStart(2,'0');}\n"
        "function seek(t){var c=ctl();if(c)c.seek(Math.max(0,t|0));}\n"
        "play.onclick=function(){var c=ctl();if(!c)return;var st=c.status();if(!st)return;"
        "if(st.held)c.run();else c.hold();};\n"
        "function applySpeed(){var c=ctl();if(!c)return false;var u=sp.value==='u';"
        "if(!u&&!c.setSpeed(+sp.value))return false;return c.setUnlocked(u);}\n"
        "sp.onchange=function(){applySpeed();"
        "try{var a=new URL(location.href);a.searchParams.set('speed',sp.value);"
        "history.replaceState(null,'',a);}catch(e){}};\n"
        "pos.oninput=function(){dragging=true;tick.textContent='tick '+pos.value+' ('+secs(+pos.value)+')';};\n"
        "pos.onchange=function(){dragging=false;seek(+pos.value);};\n"
        "go.onsubmit=function(e){e.preventDefault();if(to.value!=='')seek(+to.value);};\n"
        "setInterval(function(){var c=ctl();var st=null;try{st=c&&c.status();}catch(e){}\n"
        "if(!st){return;}\n"
        "play.disabled=false;pos.disabled=false;pos.max=st.ticks;\n"
        "if(!dragging)pos.value=st.tick;\n"
        "play.textContent=st.held?'Play':'Pause';\n"
        "if(!dragging)tick.textContent='tick '+st.tick+' / '+st.ticks+' ('+secs(st.tick)+' / '"
        "+secs(st.ticks)+')'+(st.seeking?' seeking\\u2026':'');\n"
        "if(st.sessions>0&&st.ticks===0)tick.textContent='this recording has nothing past "
        "the login';},250);\n"
        "})();</script>");
    page_send(&b, res, 200);
}

/* ------------------------------------------------------------------ */
/* Staff: users                                                        */
/* ------------------------------------------------------------------ */
/*
 * Every web login with the player accounts linked to it; a player account
 * made for any of them (admin or not); and Sign in as, which turns this
 * browser into that login until Return (website_gate.h WebsiteGate_SignInAs) -- its
 * account page, and its Play Now in the game, which plays its accounts.
 */

static void
page_users(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res,
    int status,
    char const* error,
    char const* typed_owner,
    char const* typed_name,
    int typed_admin)
{
    struct SiteBuf b;
    char done[16] = "";
    char player[SITE_NAME_MAX] = "";
    char owner[SITE_NAME_MAX] = "";
    char selected[SITE_NAME_MAX];
    int logins = site_logins();

    if( logins < 0 )
    {
        unavailable_page(gate, who, "Users", "/admin/users", res);
        return;
    }
    ToriRSServer_SaveFileName(typed_owner && typed_owner[0] ? typed_owner : who, selected,
                              sizeof(selected));
    page_begin(&b, gate, who, "Users", "/admin/users");
    buf_puts(&b, "<div class=\"title\"><h1>Users<small>web logins and the player accounts "
                 "under them</small></h1></div>\n");
    if( error )
    {
        buf_puts(&b, "<p class=\"flash bad\">");
        buf_esc(&b, error);
        buf_puts(&b, "</p>");
    }
    else if( WebsiteGate_QueryField(req, "done", done, sizeof(done)) &&
             WebsiteGate_QueryField(req, "player", player, sizeof(player)) &&
             WebsiteGate_QueryField(req, "owner", owner, sizeof(owner)) && strcmp(done, "created") == 0 )
    {
        buf_puts(&b, "<p class=\"flash ok\"><b>");
        buf_esc(&b, player);
        buf_puts(&b, "</b> is made and linked to <b>");
        buf_esc(&b, owner);
        buf_puts(&b, "</b>.</p>");
    }

    buf_puts(&b, "<div class=\"grid\">\n<section class=\"panel\"><h2>Web logins</h2>"
                 "<div class=\"scroll\"><table><thead><tr><th>Login</th><th>Player accounts</th>"
                 "<th></th></tr></thead><tbody>");
    for( int i = 0; i < logins; i++ )
    {
        char key[SITE_NAME_MAX];
        char names[WEBSITE_LINKS_LIST_MAX][WEBSITE_LINKS_NAME_MAX];
        int linked;

        ToriRSServer_SaveFileName(g_logins[i], key, sizeof(key));
        if( !key[0] )
            continue;
        linked = WebsiteLinks_List(gate->links, key, names, WEBSITE_LINKS_LIST_MAX);
        buf_puts(&b, "<tr><td><b>");
        buf_esc(&b, g_logins[i]);
        buf_puts(&b, "</b></td><td>");
        if( linked == 0 )
            buf_puts(&b, "<span class=\"note\">none</span>");
        for( int n = 0; n < linked; n++ )
        {
            char player_key[SITE_NAME_MAX];

            ToriRSServer_SaveFileName(names[n], player_key, sizeof(player_key));
            if( n > 0 )
                buf_puts(&b, ", ");
            player_link_to(&b, player_key, names[n]);
            if( AccountClient_IsAdmin(names[n]) )
                buf_puts(&b, "&nbsp;<span class=\"note\">(admin)</span>");
        }
        buf_puts(&b, "</td><td>");
        if( strcmp(key, who) == 0 )
            buf_puts(&b, "<span class=\"note\">you</span>");
        else
        {
            buf_puts(&b, "<form method=\"post\" action=\"/admin/users/sign-in-as\" "
                         "style=\"margin:0\"><input type=\"hidden\" name=\"login\" value=\"");
            buf_esc(&b, key);
            buf_puts(&b, "\"><button class=\"btn quiet\" style=\"white-space:nowrap\">Sign in as"
                         "</button></form>");
        }
        buf_puts(&b, "</td></tr>");
    }
    buf_puts(&b, "</tbody></table></div><p class=\"note\" style=\"margin-top:12px\">Sign in as "
                 "makes this browser that login until you press Return in the bar at the top: "
                 "its account page, and its Play Now in the game, which plays its linked "
                 "accounts. The game's own staff powers come from the player account played, "
                 "not from you.</p><p class=\"note\">To link an existing player account to a "
                 "login, or move one, use <a href=\"/admin/players\">Players</a>.</p>"
                 "</section>\n");

    buf_puts(&b, "<section class=\"panel\"><h2>Create a player account</h2>"
                 "<form method=\"post\" action=\"/admin/users/create\">"
                 "<label>For the login<select name=\"owner\">");
    for( int i = 0; i < logins; i++ )
    {
        char key[SITE_NAME_MAX];

        ToriRSServer_SaveFileName(g_logins[i], key, sizeof(key));
        if( !key[0] )
            continue;
        buf_puts(&b, "<option value=\"");
        buf_esc(&b, key);
        buf_printf(&b, "\"%s>", strcmp(key, selected) == 0 ? " selected" : "");
        buf_esc(&b, g_logins[i]);
        if( strcmp(key, who) == 0 )
            buf_puts(&b, " (you)");
        buf_puts(&b, "</option>");
    }
    buf_puts(&b, "</select></label>");
    create_form_fields(&b, typed_name, 1, typed_admin);
    buf_puts(&b, "<button class=\"btn\">Create account</button></form>"
                 "<p class=\"note\" style=\"margin-top:12px\">The account is linked to the login "
                 "chosen: it plays from that login's Play Now and shows on its account page. No "
                 "password needed.</p></section>\n</div>\n");
    page_send(&b, res, status);
}

/* ------------------------------------------------------------------ */
/* Staff: player accounts                                              */
/* ------------------------------------------------------------------ */
/*
 * Every player account (an .ini in <saves>/accounts/) with the web login it is
 * linked to, and per row a login to link it to -- no player password: staff
 * decide, and an account linked elsewhere moves (WebsiteGate_AssignPlayer) -- or
 * Unlink.
 */

#define SITE_PLAYER_ACCOUNTS_MAX 4096

struct SitePlayerAccount
{
    char key[SITE_NAME_MAX];
    char owner[SITE_NAME_MAX];
    /** ToriRSServer_AuthManagedBy's: 1 linked, 0 not, -1 unreadable. */
    int linked;
    int admin;
};

struct SitePlayerAccountList
{
    struct SitePlayerAccount* rows;
    int count;
};

/* AccountClient_Each's `each`. */
static void
player_account_add(
    struct AccountPlayerInfo const* account,
    void* ctx)
{
    struct SitePlayerAccountList* list = ctx;
    struct SitePlayerAccount* a;

    if( list->count >= SITE_PLAYER_ACCOUNTS_MAX || !recording_account_ok(account->key) )
        return;
    a = &list->rows[list->count++];
    snprintf(a->key, sizeof(a->key), "%s", account->key);
    a->linked = account->linked;
    snprintf(a->owner, sizeof(a->owner), "%s", account->linked == 1 ? account->owner : "");
    a->admin = account->admin;
}

static int
player_account_cmp(
    void const* a,
    void const* b)
{
    return strcmp(((struct SitePlayerAccount const*)a)->key,
                  ((struct SitePlayerAccount const*)b)->key);
}

/* The accounts whose key holds `filter` ("" every one), sorted; the caller
 * frees *out (ToriMem_Net). */
static int
player_accounts_list(
    char const* filter,
    struct SitePlayerAccount** out)
{
    struct SitePlayerAccount* list =
        ToriMem_Alloc(ToriMem_Net(), SITE_PLAYER_ACCOUNTS_MAX * sizeof(*list));
    struct SitePlayerAccountList collect;

    assert(filter);
    assert(list);
    *out = list;
    collect.rows = list;
    collect.count = 0;
    /* The account server filters by key; a silent one lists none. */
    AccountClient_Each(filter, player_account_add, &collect);
    qsort(list, (size_t)collect.count, sizeof(*list), player_account_cmp);
    return collect.count;
}

/* `/admin/players?done=..&player=..&login=..[&q=..]` */
static void
redirect_players(
    struct HttpResponse* res,
    char const* done,
    char const* player,
    char const* login,
    char const* filter)
{
    struct SiteBuf to;

    buf_init(&to);
    buf_printf(&to, "/admin/players?done=%s&player=", done);
    buf_url(&to, player);
    buf_puts(&to, "&login=");
    buf_url(&to, login);
    if( filter[0] )
    {
        buf_puts(&to, "&q=");
        buf_url(&to, filter);
    }
    redirect(res, to.data);
    ToriMem_Free(ToriMem_Net(), to.data);
}

static void
page_players(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res,
    int status,
    char const* error)
{
    struct SiteBuf b;
    struct SitePlayerAccount* list;
    char q[SITE_NAME_MAX] = "";
    char filter[SITE_NAME_MAX] = "";
    char done[16] = "";
    char player[SITE_NAME_MAX] = "";
    char login[SITE_NAME_MAX] = "";
    int logins = site_logins();
    int count;

    if( logins < 0 )
    {
        unavailable_page(gate, who, "Player accounts", "/admin/players", res);
        return;
    }
    /* The filter from the query, or from a POST's hidden field on an error. */
    if( !WebsiteGate_QueryField(req, "q", q, sizeof(q)) )
        WebsiteGate_FormField(req, "q", q, sizeof(q));
    ToriRSServer_SaveFileName(q, filter, sizeof(filter));
    count = player_accounts_list(filter, &list);

    page_begin(&b, gate, who, "Player accounts", "/admin/players");
    buf_puts(&b, "<div class=\"title\"><h1>Player accounts<small>which login each one plays "
                 "from</small></h1></div>\n");
    if( error )
    {
        buf_puts(&b, "<p class=\"flash bad\">");
        buf_esc(&b, error);
        buf_puts(&b, "</p>");
    }
    else if( WebsiteGate_QueryField(req, "done", done, sizeof(done)) &&
             WebsiteGate_QueryField(req, "player", player, sizeof(player)) )
    {
        WebsiteGate_QueryField(req, "login", login, sizeof(login));
        buf_puts(&b, "<p class=\"flash ok\"><b>");
        buf_esc(&b, player);
        if( strcmp(done, "linked") == 0 )
        {
            buf_puts(&b, "</b> is linked to <b>");
            buf_esc(&b, login);
            buf_puts(&b, "</b>: it plays from that login's Play Now.</p>");
        }
        else
        {
            buf_puts(&b, "</b> is unlinked from <b>");
            buf_esc(&b, login);
            buf_puts(&b, "</b>.</p>");
        }
    }

    buf_puts(&b, "<section class=\"panel\"><form class=\"search\" method=\"get\" "
                 "action=\"/admin/players\"><input name=\"q\" placeholder=\"Find a player "
                 "account\" maxlength=\"12\" aria-label=\"Player account\" value=\"");
    buf_esc(&b, q);
    buf_puts(&b, "\"><button class=\"btn quiet\">Find</button>");
    if( q[0] )
        buf_puts(&b, "<a href=\"/admin/players\" style=\"align-self:center\">All</a>");
    buf_puts(&b, "</form>");
    if( count == 0 )
        buf_puts(&b, q[0] ? "<p>No player account matches.</p>" : "<p>No player accounts yet.</p>");
    else
    {
        buf_puts(&b, "<div class=\"scroll\"><table><thead><tr><th>Player account</th>"
                     "<th>Linked to</th><th>Link to a login</th><th></th></tr></thead><tbody>");
        for( int i = 0; i < count; i++ )
        {
            struct SitePlayerAccount const* a = &list[i];
            char shown[SITE_NAME_MAX];

            /* The spelling it plays under where it was ever linked, else the key. */
            if( !WebsiteLinks_Display(gate->links, a->key, shown, sizeof(shown)) )
                snprintf(shown, sizeof(shown), "%s", a->key);
            buf_puts(&b, "<tr><td><a href=\"/admin/players/");
            buf_esc(&b, a->key);
            buf_puts(&b, "\" title=\"Edit stats, items and variables\">");
            buf_esc(&b, shown);
            buf_puts(&b, "</a>");
            if( a->admin )
                buf_puts(&b, "&nbsp;<span class=\"note\">(admin)</span>");
            buf_puts(&b, "</td><td>");
            if( a->linked == 1 )
            {
                buf_puts(&b, "<b>");
                buf_esc(&b, a->owner);
                buf_puts(&b, "</b>");
            }
            else if( a->linked < 0 )
                buf_puts(&b, "<span class=\"note\">record unreadable</span>");
            else
                buf_puts(&b, "<span class=\"note\">&ndash;</span>");
            buf_puts(&b, "</td><td><form method=\"post\" action=\"/admin/players/link\" "
                         "class=\"row\" style=\"margin:0;flex-wrap:nowrap;gap:8px\">"
                         "<input type=\"hidden\" name=\"player\" value=\"");
            buf_esc(&b, a->key);
            buf_puts(&b, "\"><input type=\"hidden\" name=\"q\" value=\"");
            buf_esc(&b, q);
            buf_puts(&b, "\"><select name=\"login\" aria-label=\"Login\" "
                         "style=\"margin:0;min-width:120px\">");
            if( a->linked != 1 )
                buf_puts(&b, "<option value=\"\" selected disabled>choose&hellip;</option>");
            for( int l = 0; l < logins; l++ )
            {
                char key[SITE_NAME_MAX];

                ToriRSServer_SaveFileName(g_logins[l], key, sizeof(key));
                if( !key[0] )
                    continue;
                buf_puts(&b, "<option value=\"");
                buf_esc(&b, key);
                buf_printf(&b, "\"%s>", a->linked == 1 && strcmp(key, a->owner) == 0
                                            ? " selected"
                                            : "");
                buf_esc(&b, g_logins[l]);
                buf_puts(&b, "</option>");
            }
            buf_printf(&b, "</select><button class=\"btn quiet\">%s</button></form></td><td>",
                       a->linked == 1 ? "Move" : "Link");
            if( a->linked == 1 )
            {
                buf_puts(&b, "<form method=\"post\" action=\"/admin/players/unlink\" "
                             "style=\"margin:0\"><input type=\"hidden\" name=\"player\" "
                             "value=\"");
                buf_esc(&b, a->key);
                buf_puts(&b, "\"><input type=\"hidden\" name=\"q\" value=\"");
                buf_esc(&b, q);
                buf_puts(&b, "\"><button class=\"linkbtn\" style=\"color:#7a2a12\">Unlink"
                             "</button></form>");
            }
            buf_puts(&b, "</td></tr>");
        }
        buf_puts(&b, "</tbody></table></div>");
    }
    buf_puts(&b, "<p class=\"note\" style=\"margin-top:12px\">Linking needs no player password: "
                 "the account then plays only from that login's Play Now, and an account linked "
                 "to another login moves. Unlinking gives the account its own password back; "
                 "one made on this site has none anyone knows, so set one with "
                 "<code>./torirsctl password &lt;name&gt;</code> first.</p></section>\n");
    ToriMem_Free(ToriMem_Net(), list);
    page_send(&b, res, status);
}

/* POST /admin/players/link: {player, login, q}. */
static void
handle_players_link(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char player[SITE_NAME_MAX] = "";
    char login[SITE_NAME_MAX] = "";
    char key[SITE_NAME_MAX];
    char q[SITE_NAME_MAX] = "";
    char const* error = NULL;

    WebsiteGate_FormField(req, "player", player, sizeof(player));
    WebsiteGate_FormField(req, "login", login, sizeof(login));
    WebsiteGate_FormField(req, "q", q, sizeof(q));
    ToriRSServer_SaveFileName(login, key, sizeof(key));
    if( site_logins() < 0 )
    {
        unavailable_page(gate, who, "Player accounts", "/admin/players", res);
        return;
    }
    if( !key[0] || site_login_find(key) < 0 )
        error = "Choose a login to link it to.";
    else if( WebsiteGate_AssignPlayer(gate, key, player, &error) == WEBSITE_GATE_LINK_LINKED )
    {
        fprintf(stderr, "website_server: '%s' linked player account '%s' to '%s'\n", who, player,
                key);
        redirect_players(res, "linked", player, key, q);
        return;
    }
    page_players(gate, who, req, res, 400, error);
}

/* POST /admin/players/unlink: {player, q}. */
static void
handle_players_unlink(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    char player[SITE_NAME_MAX] = "";
    char owner[SITE_NAME_MAX] = "";
    char q[SITE_NAME_MAX] = "";

    WebsiteGate_FormField(req, "player", player, sizeof(player));
    WebsiteGate_FormField(req, "q", q, sizeof(q));
    if( !player[0] || AccountClient_ManagedBy(player, owner, sizeof(owner)) != 1 ||
        !WebsiteGate_UnlinkPlayer(gate, owner, player) )
    {
        page_players(gate, who, req, res, 400, "That account is not linked to a login.");
        return;
    }
    fprintf(stderr, "website_server: '%s' unlinked player account '%s' from '%s'\n", who, player,
            owner);
    redirect_players(res, "unlinked", player, owner, q);
}

/* POST /account/create and /admin/users/create: the form's fields to
 * WebsiteGate_CreatePlayer, for `who` itself or, from staff, for the login named
 * in `owner`. */
static void
handle_create(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res,
    int staff_form)
{
    char owner[SITE_NAME_MAX] = "";
    char owner_key[SITE_NAME_MAX] = "";
    char username[SITE_NAME_MAX] = "";
    char admin_field[8] = "";
    char const* error = NULL;
    int staff = site_is_staff(gate, who);
    int admin;
    int status = 400;

    WebsiteGate_FormField(req, "username", username, sizeof(username));
    WebsiteGate_FormField(req, "admin", admin_field, sizeof(admin_field));
    admin = strcmp(admin_field, "1") == 0;
    if( staff_form )
    {
        WebsiteGate_FormField(req, "owner", owner, sizeof(owner));
        ToriRSServer_SaveFileName(owner, owner_key, sizeof(owner_key));
        if( site_logins() < 0 )
        {
            error = "The account service is not answering. Try again in a moment.";
            status = 503;
        }
        else if( !owner_key[0] || site_login_find(owner_key) < 0 )
            error = "There is no web login by that name.";
    }
    else
        snprintf(owner_key, sizeof(owner_key), "%s", who);
    if( !error && admin && !staff )
    {
        error = "Only staff can make an admin account.";
        status = 403;
    }
    if( !error )
    {
        enum WebsiteGateLinkResult result =
            WebsiteGate_CreatePlayer(gate, owner_key, username, admin, &error);

        if( result == WEBSITE_GATE_LINK_LINKED )
        {
            struct SiteBuf to;

            if( staff_form )
                fprintf(stderr, "website_server: '%s' made player account '%s' for '%s'\n", who,
                        username, owner_key);
            buf_init(&to);
            if( staff_form )
            {
                buf_puts(&to, "/admin/users?done=created&player=");
                buf_url(&to, username);
                buf_puts(&to, "&owner=");
                buf_url(&to, owner_key);
            }
            else
            {
                buf_puts(&to, "/account?done=created&player=");
                buf_url(&to, username);
            }
            redirect(res, to.data);
            ToriMem_Free(ToriMem_Net(), to.data);
            return;
        }
        status = result == WEBSITE_GATE_LINK_FAILED ? 500 : 400;
    }
    if( staff_form )
        page_users(gate, who, req, res, status, error, owner_key, username, admin);
    else
        page_account(gate, who, req, res, status, error, NULL, username, admin);
}

/* The player editor: /admin/players/<key> (its own file, this unit's). */
#include "website_site_editor.c"
#include "website_site_tests.c"

/* ------------------------------------------------------------------ */
/* Routes                                                              */
/* ------------------------------------------------------------------ */

int
WebsiteSite_Handle(
    struct WebsiteGate* gate,
    char const* who,
    struct HttpRequest const* req,
    struct HttpResponse* res)
{
    int is_get;
    int is_post;

    assert(gate);
    assert(who);
    assert(req);
    assert(res);
    is_get = strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0;
    is_post = strcmp(req->method, "POST") == 0;
    if( !WebsiteGate_StaffBehind(req, g_staff_behind, sizeof(g_staff_behind)) ||
        strcmp(g_staff_behind, who) == 0 )
        g_staff_behind[0] = '\0';

    /* The bare "/" only: "/?args=..." is the game's page. */
    if( is_get && strcmp(req->path, "/") == 0 )
    {
        page_home(gate, who, res);
        return 1;
    }
    if( is_get && WebsiteGate_PathIs(req->path, "/hiscores") )
    {
        page_hiscores(gate, who, req, res);
        return 1;
    }
    if( is_get && WebsiteGate_PathIs(req->path, "/players") )
    {
        char name[SITE_NAME_MAX] = "";
        char key[SITE_NAME_MAX];

        WebsiteGate_QueryField(req, "name", name, sizeof(name));
        ToriRSServer_SaveFileName(name, key, sizeof(key));
        if( key[0] )
        {
            char location[SITE_NAME_MAX + 16];

            snprintf(location, sizeof(location), "/players/%s", key);
            redirect(res, location);
        }
        else
            redirect(res, "/hiscores");
        return 1;
    }
    if( is_get && strncmp(req->path, "/players/", 9) == 0 )
    {
        char key[SITE_NAME_MAX];

        snprintf(key, sizeof(key), "%.*s", (int)strcspn(req->path + 9, "?#"), req->path + 9);
        page_player(gate, who, key, res);
        return 1;
    }
    if( is_get && WebsiteGate_PathIs(req->path, "/account") )
    {
        page_account(gate, who, req, res, 200, NULL, NULL, NULL, 0);
        return 1;
    }
    if( WebsiteGate_PathIs(req->path, "/account/create") )
    {
        if( !is_post )
            redirect(res, "/account");
        else
            handle_create(gate, who, req, res, 0);
        return 1;
    }
    /* Staff back from Sign in as: the staff cookie is their own ticket, so
     * this only ever restores the login that set it. */
    if( WebsiteGate_PathIs(req->path, "/account/return") )
    {
        if( is_post && g_staff_behind[0] )
            WebsiteGate_SignInBack(res, g_staff_behind, who);
        else
            redirect(res, "/");
        return 1;
    }
    if( WebsiteGate_PathIs(req->path, "/account/link-player") )
    {
        char username[SITE_NAME_MAX] = "";
        char password[128] = "";
        char const* message = NULL;

        if( !is_post )
        {
            redirect(res, "/account");
            return 1;
        }
        WebsiteGate_FormField(req, "username", username, sizeof(username));
        WebsiteGate_FormField(req, "password", password, sizeof(password));
        if( WebsiteGate_LinkPlayer(gate, who, username, password, sizeof(password), &message) ==
            WEBSITE_GATE_LINK_LINKED )
            redirect_done(res, "linked", username);
        else
            page_account(gate, who, req, res, 400, message, username, NULL, 0);
        return 1;
    }
    if( WebsiteGate_PathIs(req->path, "/account/unlink") )
    {
        char player[SITE_NAME_MAX] = "";

        if( is_get )
        {
            page_unlink_confirm(gate, who, req, res);
            return 1;
        }
        if( !is_post )
            return 0;
        WebsiteGate_FormField(req, "player", player, sizeof(player));
        if( WebsiteGate_UnlinkPlayer(gate, who, player) )
            redirect_done(res, "unlinked", player);
        else
            page_account(gate, who, req, res, 400, "That account is not linked to this login.",
                         NULL, NULL, 0);
        return 1;
    }
    if( strncmp(req->path, "/admin/", 7) == 0 )
    {
        if( !site_is_staff(gate, who) )
        {
            page_staff_only(gate, who, res);
            return 1;
        }
        if( is_get && WebsiteGate_PathIs(req->path, "/admin/users") )
        {
            page_users(gate, who, req, res, 200, NULL, NULL, NULL, 0);
            return 1;
        }
        if( is_post && WebsiteGate_PathIs(req->path, "/admin/users/create") )
        {
            handle_create(gate, who, req, res, 1);
            return 1;
        }
        if( is_get && WebsiteGate_PathIs(req->path, "/admin/players") )
        {
            page_players(gate, who, req, res, 200, NULL);
            return 1;
        }
        if( is_get && WebsiteGate_PathIs(req->path, "/admin/deploy") )
        {
            page_deploy(gate, who, res, 200, NULL, 0);
            return 1;
        }
        if( is_post && WebsiteGate_PathIs(req->path, "/admin/deploy") )
        {
            char kick[8] = "";
            char const* refused;

            WebsiteGate_FormField(req, "kick_players", kick, sizeof(kick));
            /* Sign in as does not lend staff powers: the deploy is the
             * staff login's own, and it must be the one signed in. */
            if( g_staff_behind[0] )
            {
                page_deploy(gate, who, res, 403, "Return to your own login to deploy.", 0);
                return 1;
            }
            refused = WebsiteDeploy_Start(who, "site", strcmp(kick, "1") == 0);
            if( refused )
                page_deploy(gate, who, res, 409, refused, 0);
            else
                page_deploy(gate, who, res, 202,
                            "Deploy started. This site goes down while the world restarts; reload "
                            "this page to follow it.",
                            1);
            return 1;
        }
        if( pe_route(gate, who, req, res, is_get, is_post) )
            return 1;
        if( tests_route(gate, who, req, res, is_get, is_post) )
            return 1;
        if( is_post && WebsiteGate_PathIs(req->path, "/admin/players/link") )
        {
            handle_players_link(gate, who, req, res);
            return 1;
        }
        if( is_post && WebsiteGate_PathIs(req->path, "/admin/players/unlink") )
        {
            handle_players_unlink(gate, who, req, res);
            return 1;
        }
        if( is_post && WebsiteGate_PathIs(req->path, "/admin/users/sign-in-as") )
        {
            char login[SITE_NAME_MAX] = "";
            char key[SITE_NAME_MAX];

            WebsiteGate_FormField(req, "login", login, sizeof(login));
            ToriRSServer_SaveFileName(login, key, sizeof(key));
            if( !key[0] || strcmp(key, who) == 0 || site_logins() < 0 || site_login_find(key) < 0 )
            {
                redirect(res, "/admin/users");
                return 1;
            }
            WebsiteGate_SignInAs(res, who, key);
            return 1;
        }
        if( is_get && WebsiteGate_PathIs(req->path, "/admin/reports") )
        {
            page_reports(gate, who, req, res);
            return 1;
        }
        if( is_get && WebsiteGate_PathIs(req->path, "/admin/recordings") )
        {
            page_recordings(gate, who, req, res);
            return 1;
        }
        if( is_get && strncmp(req->path, "/admin/recordings/file/", 23) == 0 )
        {
            serve_recording(req->path + 23, res);
            return 1;
        }
        if( is_get && WebsiteGate_PathIs(req->path, "/admin/replay") )
        {
            page_replay(gate, who, req, res);
            return 1;
        }
        if( is_post && WebsiteGate_PathIs(req->path, "/admin/recordings/record") )
        {
            char player[SITE_NAME_MAX] = "";
            char state[8] = "";
            int on;
            struct SiteBuf to;

            WebsiteGate_FormField(req, "player", player, sizeof(player));
            WebsiteGate_FormField(req, "state", state, sizeof(state));
            on = strcmp(state, "on") == 0;
            if( !player[0] || !AccountClient_SetRecorded(player, on) )
            {
                redirect(res, "/admin/recordings");
                return 1;
            }
            fprintf(stderr, "website_server: '%s' turned recording %s for '%s'\n", who,
                    on ? "on" : "off", player);
            buf_init(&to);
            buf_printf(&to, "/admin/recordings?done=%s&player=", on ? "on" : "off");
            buf_url(&to, player);
            redirect(res, to.data);
            ToriMem_Free(ToriMem_Net(), to.data);
            return 1;
        }
        return 0;
    }
    return 0;
}
