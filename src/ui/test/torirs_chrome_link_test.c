/*
 * The chrome protocol's C end against an executor that behaves badly: it opens
 * late, refuses, closes in the middle of a press, repeats old messages and
 * restarts. And the handle's place, on the Moto X's real layout.
 */

#include "ui/torirs_chrome_handle.h"
#include "ui/torirs_chrome_link.h"
#include "ui/uitree_debug_overlay.h"

#include <stdio.h>
#include <string.h>

static int g_fail;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                                  \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

#define FAKE_QUEUE 64

struct Fake
{
    struct ToriRSChromeReport queue[FAKE_QUEUE];
    int head;
    int tail;
    struct ToriRSChromeSurfaceWant wants[TORIRS_CHROME_SURFACE_MAX];
    int want_count;
    int lists;
    int pictures;
    uint32_t picture_surface;
    int picture_w;
    int images;
    int edits;
    int asks;
    int closed;
};

static struct Fake g_fake;

static struct ToriRSChromeReport*
fake_say(int message, uint32_t id)
{
    struct ToriRSChromeReport* e = &g_fake.queue[g_fake.tail++ % FAKE_QUEUE];

    memset(e, 0, sizeof(*e));
    e->message = message;
    e->id = id;
    return e;
}

static void
fake_size(int message, uint32_t id, int w, int h)
{
    struct ToriRSChromeReport* e = fake_say(message, id);

    e->w = w;
    e->h = h;
}

static void
fake_input(uint32_t id, int kind)
{
    fake_say(TORIRS_CHROME_REPORT_INPUT, id)->kind = kind;
}

static void
fake_facts(int w, int h)
{
    struct ToriRSChromeReport* e = fake_say(TORIRS_CHROME_REPORT_FACTS, 0);

    e->facts.window_w = w;
    e->facts.window_h = h;
    e->facts.dp_milli = 2000;
    e->facts.roles = 0xFF;
}

static void
fake_surfaces(void* user, struct ToriRSChromeSurfaceWant const* wants, int count)
{
    (void)user;
    memcpy(g_fake.wants, wants, (size_t)count * sizeof(*wants));
    g_fake.want_count = count;
    g_fake.lists++;
}

static void
fake_picture(void* user, struct ToriRSChromePicture const* picture)
{
    (void)user;
    g_fake.pictures++;
    g_fake.picture_surface = picture->surface;
    g_fake.picture_w = picture->w;
}

static void
fake_image(void* user, struct ToriRSChromeImage const* image)
{
    (void)user;
    (void)image;
    g_fake.images++;
}

static void
fake_edit(void* user, struct ToriRSChromeEdit const* edit)
{
    (void)user;
    (void)edit;
    g_fake.edits++;
}

static void
fake_ask(void* user, struct ToriRSChromeAsk const* ask)
{
    (void)user;
    (void)ask;
    g_fake.asks++;
}

static int
fake_take(void* user, struct ToriRSChromeReport* out)
{
    (void)user;
    if( g_fake.head == g_fake.tail )
        return 0;
    *out = g_fake.queue[g_fake.head++ % FAKE_QUEUE];
    return 1;
}

static void
fake_close(void* user)
{
    (void)user;
    g_fake.closed++;
}

static void
fake_open(struct ToriRSChromeLink* link)
{
    struct ToriRSChromeExecutor const executor = {
        .surfaces = fake_surfaces,
        .picture = fake_picture,
        .image = fake_image,
        .edit = fake_edit,
        .ask = fake_ask,
        .take = fake_take,
        .close = fake_close,
    };

    memset(&g_fake, 0, sizeof(g_fake));
    ToriRSChromeLink_Open(link, &executor);
}

static int
drain(struct ToriRSChromeLink* link)
{
    struct ToriRSChromeReport e;
    int n = 0;

    while( ToriRSChromeLink_Next(link, &e) )
        n++;
    return n;
}

static struct ToriRSChromeSurfaceWant
want(uint32_t id, int role)
{
    struct ToriRSChromeSurfaceWant w = { id, role, 0, 0, 100, 200, 1, "" };

    return w;
}

static void
test_picture(void)
{
    struct ToriRSChromePaint paint = { 0 };
    int32_t const* args;
    int n;
    int at = 0;
    int pen;

    ToriRSChromePaint_Begin(&paint);
    ToriRSChromePaint_Fill(&paint, 0, 0, 100, 200, 8, 0xFF17191Bu);
    ToriRSChromePaint_Text(&paint, TORIRS_CHROME_FONT_UI, 8, 10, 30, 0xFFFFFFFFu, "XP!");
    ToriRSChromePaint_Text(&paint, TORIRS_CHROME_FONT_UI, 8, 10, 30, 0xFFFFFFFFu, "");
    ToriRSChromePaint_Image(&paint, 1, 2, 3, 4, 77, 255);
    CHECK(ToriRSChromePicture_Next(paint.words, paint.count, &at, &args, &n) ==
          TORIRS_CHROME_OP_FILL);
    CHECK(n == 6 && args[4] == 8 && (uint32_t)args[5] == 0xFF17191Bu);
    CHECK(ToriRSChromePicture_Next(paint.words, paint.count, &at, &args, &n) ==
          TORIRS_CHROME_OP_TEXT);
    CHECK(n == 8 && args[1] == ToriRSChrome_FontEmPx(TORIRS_CHROME_FONT_UI) * 2 * 64);
    pen = ToriRSChrome_GlyphAdvanceQ(TORIRS_CHROME_FONT_UI, 8, 'X') +
          ToriRSChrome_GlyphAdvanceQ(TORIRS_CHROME_FONT_UI, 8, 'P');
    CHECK((args[7] & 0xFF) == '!' && args[7] >> 8 == pen);
    CHECK(ToriRSChromePicture_Next(paint.words, paint.count, &at, &args, &n) ==
          TORIRS_CHROME_OP_IMAGE);
    CHECK(ToriRSChromePicture_Next(paint.words, paint.count, &at, &args, &n) == 0);
    ToriRSChromePaint_Free(&paint);
}

static void
test_life(void)
{
    struct ToriRSChromeLink link;
    struct ToriRSChromeSurfaceWant wants[2];
    struct ToriRSChromePaint paint = { 0 };
    struct ToriRSChromeReport e;
    uint32_t rail;
    uint32_t page;
    uint32_t sent;

    fake_open(&link);
    rail = ToriRSChromeLink_NewSurface(&link);
    page = ToriRSChromeLink_NewSurface(&link);
    wants[0] = want(rail, TORIRS_CHROME_ROLE_RAIL);
    wants[1] = want(page, TORIRS_CHROME_ROLE_WINDOW);

    /* Nothing opens before the platform has spoken; then the whole list. */
    ToriRSChromeLink_SetSurfaces(&link, wants, 2);
    CHECK(g_fake.lists == 0);
    fake_facts(1280, 720);
    CHECK(drain(&link) == 1);
    CHECK(g_fake.lists == 1 && g_fake.want_count == 2);

    /* A picture before the surface is open is not sent. */
    ToriRSChromePaint_Begin(&paint);
    ToriRSChromePaint_Fill(&paint, 0, 0, 9, 9, 0, 1);
    CHECK(!ToriRSChromeLink_SetPicture(&link, rail, &paint));
    fake_size(TORIRS_CHROME_REPORT_SURFACE_OPENED, rail, 88, 720);
    CHECK(drain(&link) == 1);
    CHECK(ToriRSChromeLink_NeedsPicture(&link, rail));
    CHECK(ToriRSChromeLink_SetPicture(&link, rail, &paint));
    CHECK(g_fake.picture_surface == rail && g_fake.picture_w == 88);

    /* A still frame says nothing. */
    sent = link.sent;
    for( int i = 0; i < 100; i++ )
    {
        ToriRSChromeLink_SetSurfaces(&link, wants, 2);
        CHECK(!ToriRSChromeLink_SetPicture(&link, rail, &paint));
        CHECK(drain(&link) == 0);
    }
    CHECK(link.sent == sent);

    /* The same facts again are not news; a resize asks for a new picture. */
    fake_facts(1280, 720);
    CHECK(drain(&link) == 0);
    fake_size(TORIRS_CHROME_REPORT_SURFACE_RESIZED, rail, 88, 600);
    CHECK(drain(&link) == 1);
    CHECK(ToriRSChromeLink_NeedsPicture(&link, rail));
    CHECK(ToriRSChromeLink_SetPicture(&link, rail, &paint));

    /* Refused: told once, never asked for again, old messages about it lost. */
    fake_say(TORIRS_CHROME_REPORT_SURFACE_REFUSED, page);
    fake_say(TORIRS_CHROME_REPORT_SURFACE_REFUSED, page);
    fake_size(TORIRS_CHROME_REPORT_SURFACE_OPENED, page, 10, 10);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.id == page);
    CHECK(drain(&link) == 0);
    wants[0].x = 5;
    ToriRSChromeLink_SetSurfaces(&link, wants, 2);
    CHECK(g_fake.want_count == 1 && g_fake.wants[0].id == rail);

    /* Restart: the list goes out again and the picture is wanted again. */
    fake_say(TORIRS_CHROME_REPORT_RESTART, 0);
    sent = (uint32_t)g_fake.lists;
    CHECK(drain(&link) == 1);
    CHECK((uint32_t)g_fake.lists == sent + 1);
    CHECK(!ToriRSChromeLink_SetPicture(&link, rail, &paint));
    fake_size(TORIRS_CHROME_REPORT_SURFACE_OPENED, rail, 88, 600);
    CHECK(drain(&link) == 1);
    CHECK(ToriRSChromeLink_SetPicture(&link, rail, &paint));

    ToriRSChromeLink_Close(&link);
    ToriRSChromeLink_Close(&link);
    CHECK(g_fake.closed == 1);
    ToriRSChromePaint_Free(&paint);
}

static void
test_press(void)
{
    struct ToriRSChromeLink link;
    struct ToriRSChromeSurfaceWant wants[1];
    struct ToriRSChromeReport e;
    uint32_t id;

    fake_open(&link);
    id = ToriRSChromeLink_NewSurface(&link);
    wants[0] = want(id, TORIRS_CHROME_ROLE_PAGE);
    fake_facts(100, 100);
    ToriRSChromeLink_SetSurfaces(&link, wants, 1);
    fake_size(TORIRS_CHROME_REPORT_SURFACE_OPENED, id, 50, 50);
    drain(&link);

    /* A release with no press, and input for a surface nobody has. */
    fake_input(id, TORIRS_CHROME_INPUT_UP);
    fake_input(99, TORIRS_CHROME_INPUT_DOWN);
    CHECK(drain(&link) == 0);

    /* A second press without a release ends the first. */
    fake_input(id, TORIRS_CHROME_INPUT_DOWN);
    fake_input(id, TORIRS_CHROME_INPUT_DOWN);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.kind == TORIRS_CHROME_INPUT_DOWN);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.kind == TORIRS_CHROME_INPUT_CANCEL);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.kind == TORIRS_CHROME_INPUT_DOWN);

    /* Closed in the middle of a press: the press ends, then it is gone. */
    fake_say(TORIRS_CHROME_REPORT_SURFACE_CLOSED, id);
    fake_input(id, TORIRS_CHROME_INPUT_UP);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.kind == TORIRS_CHROME_INPUT_CANCEL && e.id == id);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.message == TORIRS_CHROME_REPORT_SURFACE_CLOSED);
    CHECK(!ToriRSChromeLink_Next(&link, &e));
    ToriRSChromeLink_Close(&link);
}

static void
test_asks(void)
{
    struct ToriRSChromeLink link;
    struct ToriRSChromeReport e;
    uint32_t first;
    uint32_t second;

    fake_open(&link);
    fake_facts(100, 100);
    drain(&link);
    first = ToriRSChromeLink_Ask(&link, TORIRS_CHROME_ASK_CLIPBOARD_READ, "");
    second = ToriRSChromeLink_Ask(&link, TORIRS_CHROME_ASK_FILE_SAVE, "shot.png");
    CHECK(first && second && first != second && g_fake.asks == 2);
    fake_say(TORIRS_CHROME_REPORT_ANSWER, second);
    fake_say(TORIRS_CHROME_REPORT_ANSWER, second);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.id == second);
    CHECK(!ToriRSChromeLink_Next(&link, &e));
    /* The one still open ends with the restart. */
    fake_say(TORIRS_CHROME_REPORT_RESTART, 0);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.message == TORIRS_CHROME_REPORT_ANSWER &&
          e.id == first && e.kind == TORIRS_CHROME_ANSWER_CANCELLED);
    CHECK(ToriRSChromeLink_Next(&link, &e) && e.message == TORIRS_CHROME_REPORT_RESTART);
    for( int i = 0; i < TORIRS_CHROME_LINK_ASK_MAX; i++ )
        CHECK(ToriRSChromeLink_Ask(&link, TORIRS_CHROME_ASK_CLIPBOARD_READ, ""));
    CHECK(!ToriRSChromeLink_Ask(&link, TORIRS_CHROME_ASK_CLIPBOARD_READ, ""));
    ToriRSChromeLink_Close(&link);
}

/* The Moto X in dp, read off a capture of it (640 x 360). */
static struct ToriRSChromeHandleBox const k_moto[] = {
    { 8, 2, 372, 82 },    /* chat */
    { 462, 2, 170, 136 }, /* map and orbs */
    { 8, 140, 44, 202 },  /* hotkeys */
    { 569, 142, 63, 200 }, /* tabs */
    { 67, 102, 349, 236 }, /* the bank */
    { 424, 142, 146, 200 }, /* its side panel */
};
#define MOTO_WORLD 4
#define MOTO_BANK 6

static void
test_handle(void)
{
    struct ToriRSChromeHandleRoom room = { 640, 360, 46, 26, 2, k_moto, MOTO_WORLD };
    struct ToriRSChromeHandlePlace chosen = { TORIRS_CHROME_HANDLE_BOTTOM, 470 };
    struct ToriRSChromeHandlePlace place;
    struct ToriRSChromeHandleBox box;
    struct ToriRSChromeHandleBox const all = { 0, 0, 640, 360 };

    CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
    CHECK(place.edge == TORIRS_CHROME_HANDLE_BOTTOM && box.y == 334 && box.x == 277);

    /* The bank covers it: another edge. It closes: home again. */
    room.blocked_count = MOTO_BANK;
    CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
    CHECK(place.edge != TORIRS_CHROME_HANDLE_BOTTOM);
    room.blocked_count = MOTO_WORLD;
    CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
    CHECK(place.edge == TORIRS_CHROME_HANDLE_BOTTOM && box.x == 277);

    /* Dropped on the hotkeys: the gap above them. The right edge has none. */
    chosen = ToriRSChromeHandle_FromPoint(&room, 6, 250);
    CHECK(chosen.edge == TORIRS_CHROME_HANDLE_LEFT);
    CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
    CHECK(place.edge == TORIRS_CHROME_HANDLE_LEFT && box.x == 0 && box.y >= 86 &&
          box.y + box.h <= 138);
    chosen = ToriRSChromeHandle_FromPoint(&room, 636, 240);
    CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
    CHECK(place.edge == TORIRS_CHROME_HANDLE_BOTTOM && box.x + box.w <= 567);

    /* Never over a blocked box, wherever it is asked to stand. */
    for( int count = 0; count <= MOTO_BANK; count++ )
        for( int edge = 0; edge < TORIRS_CHROME_HANDLE_COUNT; edge++ )
            for( int along = -200; along <= 1200; along += 7 )
            {
                chosen.edge = edge;
                chosen.along_milli = along;
                room.blocked_count = count;
                CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
                CHECK(box.x >= 0 && box.y >= 0 && box.x + box.w <= 640 && box.y + box.h <= 360);
                for( int i = 0; i < count; i++ )
                    CHECK(box.x >= k_moto[i].x + k_moto[i].w || k_moto[i].x >= box.x + box.w ||
                          box.y >= k_moto[i].y + k_moto[i].h || k_moto[i].y >= box.y + box.h);
            }

    /* No room at all. */
    room.blocked = &all;
    room.blocked_count = 1;
    CHECK(!ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
}

int
main(void)
{
    test_picture();
    test_life();
    test_press();
    test_asks();
    test_handle();
    if( g_fail )
    {
        printf("chrome_link_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("chrome_link_test: ok\n");
    return 0;
}
