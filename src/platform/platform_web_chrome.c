/*
 * The browser's executor of the chrome protocol (docs/CHROME_PROTOCOL.md), C
 * side. The surfaces are canvases, made and painted by platform_web_chrome.js.
 * Both run on the page's one thread: an event writes into struct WebChrome
 * between two frames, and `take` reads it without a call out of the module.
 */

#include "platform/platform_web_chrome.h"

#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_bake.h"
#include "ui/torirs_chrome_picture.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

#define WEB_CHROME_QUEUE_MAX 64

/** A report without its text. All int32: platform_web_chrome.js writes it. */
struct WebChromeQueued
{
    int32_t message;
    int32_t kind;
    int32_t id;
    int32_t x;
    int32_t y;
    int32_t window_x;
    int32_t window_y;
    int32_t w;
    int32_t h;
    int32_t button;
    int32_t amount;
    int32_t time_ms;
};

struct WebChrome
{
    int32_t facts_new;
    int32_t queue_count;
    struct ToriRSChromeFacts facts;
    struct WebChromeQueued queue[WEB_CHROME_QUEUE_MAX];
    /* C's own from here. */
    /** A bit per face the page has. */
    uint32_t faces;
    /** The strip beside the game, in dp. */
    int rail;
    int page;
};

/* What platform_web_chrome.js counts in words. */
_Static_assert(offsetof(struct WebChrome, facts) == 2 * 4, "FACTS");
_Static_assert(sizeof(struct ToriRSChromeFacts) == 12 * 4, "FACTS' length");
_Static_assert(offsetof(struct WebChrome, queue) == 14 * 4, "QUEUE");
_Static_assert(sizeof(struct WebChromeQueued) == 12 * 4, "ENTRY");
_Static_assert(sizeof(struct ToriRSChromeSurfaceWant) == 23 * 4, "WANT");
_Static_assert(offsetof(struct ToriRSChromeSurfaceWant, title) == 7 * 4, "WANT's title");

extern void web_chrome_start(struct WebChrome* state);
extern void web_chrome_stop(void);
extern void web_chrome_strip(int rail, int page);
extern void web_chrome_surfaces(struct ToriRSChromeSurfaceWant const* wants, int count);
extern void web_chrome_picture(uint32_t id, int w, int h, int32_t const* words, int count);
extern void web_chrome_image(uint32_t id, int w, int h, uint32_t const* argb);
extern void web_chrome_face(int slot, unsigned char const* ttf, int size);
extern int web_chrome_open_url(char const* url);

/** The one page has one of these; its strip is asked for by itself. */
static struct WebChrome* g_web;

/* ---- the executor -------------------------------------------------------- */

static void
web_surfaces(void* user, struct ToriRSChromeSurfaceWant const* wants, int count)
{
    (void)user;
    web_chrome_surfaces(wants, count);
}

static void
web_picture(void* user, struct ToriRSChromePicture const* picture)
{
    struct WebChrome* const chrome = user;
    int32_t const* args;
    int count;
    int at = 0;
    int op;

    /* A font goes over once, when something is first written in it. */
    while( (op = ToriRSChromePicture_Next(picture->words, picture->count, &at, &args, &count)) !=
           0 )
        if( op == TORIRS_CHROME_OP_TEXT && !(chrome->faces & 1u << args[0]) )
        {
            int size;
            unsigned char const* const ttf = ToriRSChromeGlyphs_UiTtf(args[0], &size);

            chrome->faces |= 1u << args[0];
            web_chrome_face(args[0], ttf, size);
        }
    web_chrome_picture(
        picture->surface, picture->w, picture->h, picture->words, picture->count);
}

static void
web_image(void* user, struct ToriRSChromeImage const* image)
{
    (void)user;
    web_chrome_image(image->id, image->w, image->h, image->argb);
}

static void
web_edit(void* user, struct ToriRSChromeEdit const* edit)
{
    /* The keys, a phone's keyboard's too, come through the game's window. */
    (void)user;
    (void)edit;
}

static void
web_ask(void* user, struct ToriRSChromeAsk const* ask)
{
    struct WebChrome* const chrome = user;
    struct WebChromeQueued* const now = &chrome->queue[chrome->queue_count];

    /* The link has room for eight, and ends the ones an executor drops. */
    if( chrome->queue_count == WEB_CHROME_QUEUE_MAX )
        return;
    memset(now, 0, sizeof(*now));
    now->message = TORIRS_CHROME_REPORT_ANSWER;
    now->id = (int32_t)ask->id;
    now->kind = ask->kind == TORIRS_CHROME_ASK_OPEN_URL && web_chrome_open_url(ask->text)
                    ? TORIRS_CHROME_ANSWER_OK
                    : TORIRS_CHROME_ANSWER_CANNOT;
    chrome->queue_count++;
}

static int
web_take(void* user, struct ToriRSChromeReport* out)
{
    struct WebChrome* const chrome = user;
    struct WebChromeQueued now;

    if( chrome->facts_new )
    {
        chrome->facts_new = 0;
        memset(out, 0, sizeof(*out));
        out->message = TORIRS_CHROME_REPORT_FACTS;
        out->facts = chrome->facts;
        return 1;
    }
    if( chrome->queue_count == 0 )
        return 0;
    now = chrome->queue[0];
    chrome->queue_count--;
    memmove(chrome->queue, chrome->queue + 1, (size_t)chrome->queue_count * sizeof(now));
    memset(out, 0, sizeof(*out));
    out->message = now.message;
    out->id = (uint32_t)now.id;
    out->kind = now.kind;
    out->x = now.x;
    out->y = now.y;
    out->window_x = now.window_x;
    out->window_y = now.window_y;
    out->w = now.w;
    out->h = now.h;
    out->button = now.button;
    out->amount = now.amount;
    out->time_ms = (uint32_t)now.time_ms;
    return 1;
}

static void
web_close(void* user)
{
    web_chrome_stop();
    ToriMem_Free(ToriMem_Ui(), user);
    g_web = NULL;
}

struct ToriRSChromeExecutor
PlatformWebChrome_Executor(struct PlatformWindow* window)
{
    struct ToriRSChromeExecutor executor = {
        .surfaces = web_surfaces,
        .picture = web_picture,
        .image = web_image,
        .edit = web_edit,
        .ask = web_ask,
        .take = web_take,
        .close = web_close,
    };

    (void)window;
    assert(!g_web);
    g_web = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*g_web));
    web_chrome_start(g_web);
    executor.user = g_web;
    return executor;
}

/* ---- the strip beside the game ------------------------------------------- */

bool
PlatformWebChrome_RailOpen(struct PlatformWindow* window, int width, char const* title)
{
    (void)window;
    (void)title;
    assert(g_web);
    if( g_web->rail != width )
    {
        g_web->rail = width;
        web_chrome_strip(g_web->rail, g_web->page);
    }
    return true;
}

bool
PlatformWebChrome_PageOpen(struct PlatformWindow* window, int width, int height, char const* title)
{
    (void)window;
    (void)height;
    (void)title;
    assert(g_web);
    if( g_web->page != width )
    {
        g_web->page = width;
        web_chrome_strip(g_web->rail, g_web->page);
    }
    return true;
}

void
PlatformWebChrome_PageClose(struct PlatformWindow* window)
{
    (void)window;
    assert(g_web);
    if( g_web->page == 0 )
        return;
    g_web->page = 0;
    web_chrome_strip(g_web->rail, 0);
}

int
PlatformWebChrome_RailWidth(struct PlatformWindow const* window)
{
    (void)window;
    assert(g_web);
    return g_web->rail * g_web->facts.dp_milli / 1000;
}

int
PlatformWebChrome_PageWidth(struct PlatformWindow const* window)
{
    (void)window;
    assert(g_web);
    return g_web->page * g_web->facts.dp_milli / 1000;
}
