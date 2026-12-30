/*
 * The client's own buttons and views on the plugin chrome: the registry, and
 * the painted rail pressed through an executor that only records.
 */

#include "plugin/torirs_plugin_panel_route.h"
#include "ui/torirs_chrome_exec_native.h"
#include "ui/torirs_chrome_icons.h"
#include "ui/torirs_chrome_items.h"
#include "ui/torirs_chrome_picture.h"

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

/* ---- a desk 1000 x `g_h` at 1000 pixels to the 1000 dp ------------------- */

#define RAIL 44
#define CELL 44

static int g_h = 600;
static struct ToriRSChromeReport g_queue[32];
static int g_head;
static int g_tail;
static struct ToriRSChromeSurfaceWant g_rail;
/** The icon characters of the rail's last picture, by row. */
static char g_glyphs[32];
static int g_plates;

static struct ToriRSChromeReport*
say(int message,
    uint32_t id)
{
    struct ToriRSChromeReport* const e = &g_queue[g_tail++ % 32];

    memset(e, 0, sizeof(*e));
    e->message = message;
    e->id = id;
    return e;
}

static void
fake_surfaces(
    void* user,
    struct ToriRSChromeSurfaceWant const* wants,
    int count)
{
    (void)user;
    for( int i = 0; i < count; i++ )
    {
        struct ToriRSChromeReport* e;

        if( wants[i].role != TORIRS_CHROME_ROLE_RAIL )
            continue;
        if( wants[i].id != g_rail.id || wants[i].h != g_rail.h )
        {
            e =
                say(wants[i].id == g_rail.id ? TORIRS_CHROME_REPORT_SURFACE_RESIZED
                                             : TORIRS_CHROME_REPORT_SURFACE_OPENED,
                    wants[i].id);
            e->w = wants[i].w;
            e->h = wants[i].h;
        }
        g_rail = wants[i];
    }
}

static void
fake_picture(
    void* user,
    struct ToriRSChromePicture const* picture)
{
    int32_t const* args;
    int count;
    int at = 0;
    int op;

    (void)user;
    memset(g_glyphs, '.', sizeof(g_glyphs));
    g_glyphs[g_h / CELL] = '\0';
    g_plates = -1; /* the rail's own ground */
    while( (op = ToriRSChromePicture_Next(picture->words, picture->count, &at, &args, &count)) )
    {
        if( op == TORIRS_CHROME_OP_TEXT )
            g_glyphs[args[3] / CELL] = (char)(args[5] & 255);
        g_plates += op == TORIRS_CHROME_OP_FILL;
    }
}

static void
fake_image(
    void* user,
    struct ToriRSChromeImage const* image)
{
    (void)user;
    (void)image;
}

static void
fake_edit(
    void* user,
    struct ToriRSChromeEdit const* edit)
{
    (void)user;
    (void)edit;
}

static void
fake_ask(
    void* user,
    struct ToriRSChromeAsk const* ask)
{
    (void)user;
    (void)ask;
}

static int
fake_take(
    void* user,
    struct ToriRSChromeReport* out)
{
    (void)user;
    if( g_head == g_tail )
        return 0;
    *out = g_queue[g_head++ % 32];
    return 1;
}

static void
fake_close(void* user)
{
    (void)user;
}

static void
facts(int h)
{
    struct ToriRSChromeReport* const e = say(TORIRS_CHROME_REPORT_FACTS, 0);

    g_h = h;
    e->facts.window_w = 1000;
    e->facts.window_h = h;
    e->facts.dp_milli = 1000;
    e->facts.roles = 1 << TORIRS_CHROME_ROLE_RAIL | 1 << TORIRS_CHROME_ROLE_PAGE;
}

static struct ToriRSChromeExecutor
fake_executor(struct PlatformWindow* window)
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

    (void)window;
    facts(g_h);
    return executor;
}

static bool
strip_rail(
    struct PlatformWindow* w,
    int width,
    char const* title)
{
    (void)w;
    (void)width;
    (void)title;
    return true;
}

static bool
strip_page(
    struct PlatformWindow* w,
    int width,
    int height,
    char const* title)
{
    (void)height;
    return strip_rail(w, width, title);
}

static void
strip_page_close(struct PlatformWindow* w)
{
    (void)w;
}

static int
strip_rail_width(struct PlatformWindow const* w)
{
    (void)w;
    return RAIL;
}

static int
strip_page_width(struct PlatformWindow const* w)
{
    (void)w;
    return 0;
}

static void
press(int row)
{
    for( int up = 0; up < 2; up++ )
    {
        struct ToriRSChromeReport* const e = say(TORIRS_CHROME_REPORT_INPUT, g_rail.id);

        e->kind = up ? TORIRS_CHROME_INPUT_UP : TORIRS_CHROME_INPUT_DOWN;
        e->x = RAIL / 2;
        e->y = row * CELL + CELL / 2;
    }
}

/* ---- a system that puts things there ------------------------------------- */

struct Owner
{
    struct ToriRSChromeItems* items;
    int pressed;
    int last;
    int built;
    int control;
    int shown;
    int hidden;
    int remove_itself;
};

static void
owner_pressed(
    void* user,
    int item)
{
    struct Owner* const o = user;

    o->pressed++;
    o->last = item;
    if( o->remove_itself )
        ToriRSChromeItems_Remove(o->items, item);
}

static void
owner_build(
    void* user,
    struct ToriRSChromeItemPage* page)
{
    struct Owner* const o = user;

    o->built++;
    CHECK(ToriRSChromeItemPage_Control(page, 5, 77) == 77);
}

static void
owner_event(
    void* user,
    struct ToriRSChromeItemEvent const* event)
{
    ((struct Owner*)user)->control = event->control;
}

static void
owner_shown(
    void* user,
    int item,
    int shown)
{
    struct Owner* const o = user;

    (void)item;
    if( shown )
        o->shown++;
    else
        o->hidden++;
}

static void
track(
    void* owner,
    int widget,
    int control)
{
    *(int*)owner = widget * 100 + control;
}

static void
publish(
    struct ToriRSChromeExec const* exec,
    struct ToriRSChromeRailSync* sync,
    struct ToriRSChromeItems const* items,
    int plugins)
{
    struct ToriRSChromeRailSnapshot rail;

    ToriRSChromeRailSnapshot_Init(&rail);
    rail.selection_generation = 1;
    rail.registry_revision = (uint32_t)plugins;
    (void)ToriRSChromeRailSnapshot_AddManage(&rail, TORIRS_CHROME_SHELL_PAGE_MANAGE, "Manage");
    for( int i = 0; i < plugins; i++ )
        (void)ToriRSChromeRailSnapshot_Add(&rail, i, "A plugin", "", 0, "", 0);
    ToriRSChromeItems_Snapshot(items, &rail);
    (void)ToriRSChromeRailSync_Run(sync, exec, &rail);
}

/** Two frames: what the first one's surfaces answered is heard in the next. */
static struct AppPluginRailDrainResult
frame(struct ToriRSChromeExec const* exec)
{
    struct AppPluginRailDrainResult first;
    struct AppPluginRailDrainResult second;

    AppPluginRailRoute_Drain(exec, 1, &first);
    AppPluginRailRoute_Drain(exec, 1, &second);
    return first;
}

int
main(void)
{
    struct Owner o = { 0 };
    struct ToriRSChromeItems* const items = ToriRSChromeItems_New();
    struct ToriRSChromeItemDef const button = {
        .kind = TORIRS_CHROME_ITEM_BUTTON,
        .title = "Button",
        .icon = TORIRS_CHROME_ICON_SAVE,
        .user = &o,
        .pressed = owner_pressed,
    };
    struct ToriRSChromeItemDef const toggle = {
        .kind = TORIRS_CHROME_ITEM_TOGGLE,
        .title = "Toggle",
        .icon = TORIRS_CHROME_ICON_EYE,
        .user = &o,
        .pressed = owner_pressed,
    };
    struct ToriRSChromeItemDef const view = {
        .kind = TORIRS_CHROME_ITEM_VIEW,
        .title = "View",
        .icon = TORIRS_CHROME_ICON_MAP,
        .user = &o,
        .build = owner_build,
        .event = owner_event,
        .shown = owner_shown,
    };
    struct ToriRSChromeNativeWindow const window = {
        .window = (struct PlatformWindow*)&o,
        .executor = fake_executor,
        .rail_open = strip_rail,
        .page_open = strip_page,
        .page_close = strip_page_close,
        .rail_width = strip_rail_width,
        .page_width = strip_page_width,
    };
    struct ToriRSChromeExec const exec = ToriRSChromeExec_Native(&window);
    struct ToriRSChromeRailSync sync;
    struct AppPluginRailDrainResult got;
    struct AppPluginRailRouteInput route = { 0 };
    uint32_t revision;
    int const v = (o.items = items, ToriRSChromeItems_Add(items, &view));
    int const t = ToriRSChromeItems_Add(items, &toggle);

    CHECK(v > 0 && t > 0 && v != t);

    /* What is already so moves nothing. */
    revision = ToriRSChromeItems_Revision(items);
    ToriRSChromeItems_SetOn(items, t, 0);
    CHECK(ToriRSChromeItems_Revision(items) == revision);
    ToriRSChromeItems_SetOn(items, t, 1);
    CHECK(ToriRSChromeItems_Revision(items) != revision);

    /* 600 high: 12 rows and the foot. The items stand at the bottom. */
    ToriRSChromeExec_NativeShow();
    ToriRSChromeRailSync_Init(&sync);
    publish(&exec, &sync, items, 2);
    (void)frame(&exec);
    CHECK(strcmp(g_glyphs, "VXX.......WQ.") == 0);
    CHECK(g_plates == 1);

    press(11);
    got = frame(&exec);
    CHECK(got.press_count == 1 && got.presses[0] == t && !got.have_select);
    /* The rail is called what the pointer is on. */
    CHECK(strcmp(g_rail.title, "Toggle") == 0);
    /* Twice in one frame is twice. */
    press(11);
    press(11);
    got = frame(&exec);
    CHECK(got.press_count == 2);
    press(10);
    got = frame(&exec);
    CHECK(got.have_select && TORIRS_CHROME_SHELL_ITEM_OF(got.select.plugin_index) == v);
    CHECK(got.press_count == 0);
    /* Between the plugins and the items there is nothing. */
    press(6);
    got = frame(&exec);
    CHECK(!got.have_select && got.press_count == 0);

    /* Too short for all: one list, which scrolls. */
    facts(5 * CELL);
    (void)frame(&exec);
    publish(&exec, &sync, items, 6);
    (void)frame(&exec);
    CHECK(strcmp(g_glyphs, "VXXX.") == 0);
    for( int i = 0; i < 9; i++ )
    {
        struct ToriRSChromeReport* const e = say(TORIRS_CHROME_REPORT_INPUT, g_rail.id);

        e->kind = TORIRS_CHROME_INPUT_SCROLL;
        e->amount = 40;
    }
    (void)frame(&exec);
    CHECK(strcmp(g_glyphs, "XXWQ.") == 0);
    press(3);
    CHECK(frame(&exec).press_count == 1);

    /* The view's own cell opens it, and closes it again. */
    route.destination = TORIRS_CHROME_SHELL_PAGE_ITEM(v);
    CHECK(AppPluginRailRoute_Decide(&route) == APP_PLUGIN_RAIL_ROUTE_ITEM);
    route.panel_visible = 1;
    route.shell_selection = route.destination;
    CHECK(AppPluginRailRoute_Decide(&route) == APP_PLUGIN_RAIL_ROUTE_CLOSE);
    {
        struct ToriRSChromeShell shell;

        ToriRSChromeShell_Init(&shell, 320);
        (void)ToriRSChromeShell_Select(&shell, route.destination);
        CHECK(shell.expanded && shell.active_plugin == route.destination);
    }

    /* Its page, its events, and being told that it is up. */
    {
        int tracked = 0;
        struct ToriRSChromeItemPage page = { .track = track, .owner = &tracked };
        struct ToriRSChromeItemEvent const event = { .item = v, .control = 5 };

        ToriRSChromeItems_Build(items, v, &page);
        CHECK(o.built == 1 && tracked == 7705);
        ToriRSChromeItems_Event(items, &event);
        CHECK(o.control == 5);
        ToriRSChromeItems_Show(items, v);
        ToriRSChromeItems_Show(items, v);
        CHECK(o.shown == 1 && o.hidden == 0);
        ToriRSChromeItems_Show(items, 0);
        CHECK(o.shown == 1 && o.hidden == 1);
        revision = ToriRSChromeItems_ViewRevision(items, v);
        ToriRSChromeItems_Changed(items, v);
        CHECK(ToriRSChromeItems_ViewRevision(items, v) != revision);
    }

    /* Off the rail, hidden or gone, nothing reaches it. */
    ToriRSChromeItems_SetHidden(items, v, 1);
    CHECK(!ToriRSChromeItems_IsView(items, v));
    ToriRSChromeItems_SetHidden(items, t, 1);
    ToriRSChromeItems_Press(items, t);
    CHECK(o.pressed == 0);
    ToriRSChromeItems_SetHidden(items, t, 0);
    o.remove_itself = 1;
    ToriRSChromeItems_Press(items, t);
    ToriRSChromeItems_Press(items, t);
    CHECK(o.pressed == 1 && o.last == t);
    CHECK(ToriRSChromeItems_Add(items, &button) > t);

    ToriRSChromeExec_NativeShutdown();
    ToriRSChromeItems_Free(items);
    puts(g_fail ? "chrome items: FAILED" : "chrome items: ok");
    return g_fail != 0;
}
