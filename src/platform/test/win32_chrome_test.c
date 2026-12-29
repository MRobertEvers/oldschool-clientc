/*
 * The Windows executor of the chrome protocol over a real window of the
 * client's (platform_win32_chrome.c): the strip it stands in, what its windows
 * say when they are used, what they paint, and that nothing is left behind.
 * The window is never shown.
 *
 * win32_chrome_test <file.bmp> writes the rail and the page as painted.
 */

#include "bmp.h"
#include "cmd/cmdbus.h"
#include "platform/platform_win32_chrome.h"
#include "platform/platform_window.h"
#include "ui/torirs_chrome_picture.h"
#include "ui/uitree_debug_overlay.h"

#include <windows.h>
#include <psapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WM_MOUSELEAVE
#  define WM_MOUSELEAVE 0x02A3
#endif
#ifndef WM_PRINTCLIENT
#  define WM_PRINTCLIENT 0x0318
#endif

#define GAME_W 640
#define GAME_H 400
#define RAIL_DP 44
#define PAGE_DP 300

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

static struct ToriRSChromeExecutor g_ex;
static HWND g_main;

static void
want(struct ToriRSChromeSurfaceWant* w, uint32_t id, int role, int x, int y, int width, int height)
{
    memset(w, 0, sizeof(*w));
    w->id = id;
    w->role = role;
    w->x = x;
    w->y = y;
    w->w = width;
    w->h = height;
    strcpy(w->title, "Plugins");
}

/** The next report that is not FACTS. @return its message, 0 for none. */
static int
next(struct ToriRSChromeReport* r)
{
    while( g_ex.take(g_ex.user, r) )
        if( r->message != TORIRS_CHROME_REPORT_FACTS )
            return r->message;
    memset(r, 0, sizeof(*r));
    return 0;
}

static void
drain(void)
{
    struct ToriRSChromeReport r;

    while( next(&r) )
        ;
}

static HWND
child_at(int x)
{
    HWND at;

    for( at = GetWindow(g_main, GW_CHILD); at; at = GetWindow(at, GW_HWNDNEXT) )
    {
        RECT box;

        GetWindowRect(at, &box);
        MapWindowPoints(NULL, g_main, (POINT*)&box, 2);
        if( box.left == x )
            return at;
    }
    return NULL;
}

static void
turn(void)
{
    MSG msg;

    while( PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE) )
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

/** What a window paints, into `px`, w by h. */
static void
print(HWND hwnd, uint32_t* px, int w, int h)
{
    BITMAPINFO info;
    void* bits = NULL;
    HDC const dc = CreateCompatibleDC(NULL);
    HBITMAP bitmap;
    HGDIOBJ old;

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    old = SelectObject(dc, bitmap);
    SendMessageA(hwnd, WM_PRINTCLIENT, (WPARAM)dc, 0);
    GdiFlush();
    memcpy(px, bits, (size_t)w * (size_t)h * 4);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

static void
test_strip(struct PlatformWindow* window, int rail, int page)
{
    RECT client;

    CHECK(PlatformWindow_ChromeRailOpen(window, RAIL_DP, "Plugins"));
    GetClientRect(g_main, &client);
    CHECK(PlatformWindow_ChromeRailWidth(window) == rail);
    CHECK(client.bottom >= GAME_H);
    /* Asked again, it does not grow again. */
    CHECK(PlatformWindow_ChromeRailOpen(window, RAIL_DP, "Plugins"));
    {
        int const with_rail = client.right;
        int game_w = 0;
        int game_h = 0;

        GetClientRect(g_main, &client);
        CHECK(client.right == with_rail);
        CHECK(PlatformWindow_Win32GameClientSize(g_main, &game_w, &game_h));
        CHECK(game_w == with_rail - rail);
        CHECK(PlatformWindow_ChromeOpen(window, PAGE_DP, 100, "Plugins"));
        GetClientRect(g_main, &client);
        CHECK(client.right == with_rail + page);
        CHECK(PlatformWindow_ChromePageWidth(window) == page);
        CHECK(PlatformWindow_Win32GameClientSize(g_main, &game_w, &game_h));
        CHECK(game_w == with_rail - rail);
        PlatformWindow_ChromeClose(window);
        GetClientRect(g_main, &client);
        CHECK(client.right == with_rail);
        CHECK(PlatformWindow_ChromeOpen(window, PAGE_DP, 100, "Plugins"));
    }
}

static void
test_surfaces(int rail, int page, char const* file)
{
    static uint32_t icon[8 * 8];
    struct ToriRSChromeImage const image = { 5, 8, 8, icon };
    struct ToriRSChromeSurfaceWant w[2];
    struct ToriRSChromePaint paint = { 0 };
    struct ToriRSChromePicture picture;
    struct ToriRSChromeReport r;
    RECT client;
    HWND page_hwnd;
    HWND rail_hwnd;
    uint32_t* px;

    GetClientRect(g_main, &client);
    want(&w[0], 1, TORIRS_CHROME_ROLE_RAIL, client.right - rail, 0, rail, client.bottom);
    want(&w[1], 2, TORIRS_CHROME_ROLE_PAGE, client.right - rail - page, 0, page, client.bottom);
    g_ex.surfaces(g_ex.user, w, 2);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_OPENED && r.id == 1 && r.w == rail);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_OPENED && r.id == 2 && r.w == page);
    rail_hwnd = child_at(client.right - rail);
    page_hwnd = child_at(client.right - rail - page);
    CHECK(rail_hwnd != NULL && page_hwnd != NULL);
    CHECK(GetFocus() != rail_hwnd && GetFocus() != page_hwnd);

    /* The same list again does nothing. */
    g_ex.surfaces(g_ex.user, w, 2);
    CHECK(next(&r) == 0);

    /* What it was given is what it paints. */
    for( int i = 0; i < 64; i++ )
        icon[i] = 0xFFE0A030u;
    g_ex.image(g_ex.user, &image);
    ToriRSChromePaint_Fill(&paint, 0, 0, page, client.bottom, 0, 0xFF17191Bu);
    ToriRSChromePaint_Text(
        &paint, TORIRS_CHROME_FONT_UI_BOLD, 4, 16, 30, 0xFFEEF1F2u, "Ground items");
    ToriRSChromePaint_Text(
        &paint, TORIRS_CHROME_FONT_UI, 4, 16, 60, 0xFFC9CFD2u, "Show the value of an item");
    ToriRSChromePaint_Fill(&paint, page - 52, 48, 36, 18, 9, 0xFFA8D4F5u);
    ToriRSChromePaint_Fill(&paint, page - 32, 51, 12, 12, 6, 0xFF0F1A22u);
    ToriRSChromePaint_Stroke(&paint, 16, 80, page - 32, 32, 8, 1, 0xFF3A4044u);
    ToriRSChromePaint_Image(&paint, 16, 130, 32, 32, 5, 255);
    memset(&picture, 0, sizeof(picture));
    picture.surface = 2;
    picture.w = page;
    picture.h = client.bottom;
    picture.words = paint.words;
    picture.count = paint.count;
    g_ex.picture(g_ex.user, &picture);
    px = calloc((size_t)page * (size_t)client.bottom, 4);
    print(page_hwnd, px, page, client.bottom);
    CHECK((px[(client.bottom - 1) * page + 3] & 0xFFFFFFu) == 0x17191Bu);
    CHECK((px[140 * page + 30] & 0xFFFFFFu) == 0xE0A030u);
    CHECK((px[57 * page + page - 40] & 0xFFFFFFu) == 0xA8D4F5u);
    if( file )
        bmp_write_file(file, (int*)px, page, client.bottom);
    free(px);
    /* One nobody wants is dropped. */
    picture.surface = 99;
    g_ex.picture(g_ex.user, &picture);
    ToriRSChromePaint_Free(&paint);

    /* A press, a drag off the surface and its release are all the surface's. */
    SendMessageA(page_hwnd, WM_LBUTTONDOWN, 0, MAKELPARAM(20, 50));
    SendMessageA(page_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(25, 55));
    SendMessageA(page_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM((WORD)-30, 60));
    SendMessageA(page_hwnd, WM_LBUTTONUP, 0, MAKELPARAM((WORD)-30, 60));
    CHECK(next(&r) == TORIRS_CHROME_REPORT_INPUT && r.kind == TORIRS_CHROME_INPUT_DOWN);
    CHECK(r.id == 2 && r.x == 20 && r.y == 50 && r.window_x == client.right - rail - page + 20);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_INPUT && r.kind == TORIRS_CHROME_INPUT_MOVE);
    CHECK(r.x == -30 && r.y == 60);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_INPUT && r.kind == TORIRS_CHROME_INPUT_UP);
    CHECK(next(&r) == 0);
    CHECK(GetCapture() == NULL);
    /* A release with no press is not one. */
    SendMessageA(page_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(3, 3));
    CHECK(next(&r) == 0);
    /* A press that something else takes. */
    SendMessageA(rail_hwnd, WM_RBUTTONDOWN, 0, MAKELPARAM(5, 5));
    CHECK(next(&r) == TORIRS_CHROME_REPORT_INPUT && r.button == 1 && r.id == 1);
    ReleaseCapture();
    CHECK(next(&r) == TORIRS_CHROME_REPORT_INPUT && r.kind == TORIRS_CHROME_INPUT_CANCEL);

    /* A notch, and a fine wheel's eighths of one that come to the same. */
    SendMessageA(page_hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)-120), 0);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_INPUT && r.kind == TORIRS_CHROME_INPUT_SCROLL);
    {
        int const notch = r.amount;
        int sum = 0;

        CHECK(notch > 0);
        for( int i = 0; i < 8; i++ )
            SendMessageA(page_hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)-15), 0);
        while( next(&r) )
            sum += r.amount;
        CHECK(sum == notch);
    }

    /* The window grows: the docked surfaces keep to its right side. */
    SetWindowPos(
        g_main, NULL, 0, 0, client.right + 200, client.bottom + 80, SWP_NOMOVE | SWP_NOZORDER);
    GetClientRect(g_main, &client);
    CHECK(child_at(client.right - rail) == rail_hwnd);
    CHECK(child_at(client.right - rail - page) == page_hwnd);
    want(&w[0], 1, TORIRS_CHROME_ROLE_RAIL, client.right - rail, 0, rail, client.bottom);
    want(&w[1], 2, TORIRS_CHROME_ROLE_PAGE, client.right - rail - page, 0, page, client.bottom);
    CHECK(next(&r) == 0);
    g_ex.surfaces(g_ex.user, w, 2);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_RESIZED && r.id == 1 && r.h == client.bottom);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_RESIZED && r.id == 2);
    /* Windows may say so only after C has placed them: they stay. */
    SendMessageA(g_main, WM_SIZE, SIZE_RESTORED, MAKELPARAM(client.right, client.bottom));
    CHECK(child_at(client.right - rail) == rail_hwnd);
    CHECK(child_at(client.right - rail - page) == page_hwnd);

    /* What this platform does not make. */
    want(&w[1], 3, TORIRS_CHROME_ROLE_HANDLE, 0, 0, 20, 40);
    g_ex.surfaces(g_ex.user, w, 2);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_REFUSED && r.id == 3);
    CHECK(!IsWindow(page_hwnd) && IsWindow(rail_hwnd));
}

/** Make the client's bus hold what the window hears. */
static int
keys_reach_the_game(struct PlatformWindow* window, HWND popout)
{
    static struct ToriRS_CmdBus bus;
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    int got = 0;

    CmdBus_Init(&bus);
    PostMessageA(popout, WM_CHAR, 'a', 0);
    PlatformWindow_PollCommands(window, &bus);
    while( CmdBus_Pop(&bus, &header, payload) )
        got += header.type == TORIRS_CMD_INPUT_KEY_EVENT;
    return got;
}

static void
test_popout(struct PlatformWindow* window)
{
    struct ToriRSChromeSurfaceWant w;
    struct ToriRSChromeReport r;
    HWND popout;
    uint32_t id = 10;
    DWORD gdi;
    DWORD user;

    want(&w, id, TORIRS_CHROME_ROLE_WINDOW, 0, 0, 320, 480);
    g_ex.surfaces(g_ex.user, &w, 1);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_OPENED && r.w == 320 && r.h == 480);
    popout = FindWindowA("TorirsWin32ChromeSurface", "Plugins");
    CHECK(popout != NULL && GetWindow(popout, GW_OWNER) == g_main);
    CHECK(!IsWindowVisible(popout));
    CHECK(keys_reach_the_game(window, popout) == 1);
    drain();
    SetWindowPos(popout, NULL, 0, 0, 500, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_RESIZED && r.w > 400 && r.h > 500);
    SendMessageA(popout, WM_CLOSE, 0, 0);
    CHECK(next(&r) == TORIRS_CHROME_REPORT_SURFACE_CLOSED && r.id == id);
    CHECK(!IsWindow(popout));

    /* Two hundred more leave nothing behind. */
    gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for( int i = 0; i < 200; i++ )
    {
        want(&w, ++id, TORIRS_CHROME_ROLE_WINDOW, 0, 0, 320, 480);
        g_ex.surfaces(g_ex.user, &w, 1);
        g_ex.surfaces(g_ex.user, NULL, 0);
        turn();
        drain();
    }
    printf(
        "200 pop-outs: GDI objects %lu -> %lu, USER objects %lu -> %lu\n", gdi,
        GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS), user,
        GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
    CHECK(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= gdi + 4);
    CHECK(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) <= user + 4);
}

static void
measure_still(void)
{
    struct ToriRSChromeReport r;
    LARGE_INTEGER from;
    LARGE_INTEGER to;
    LARGE_INTEGER rate;

    drain();
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&from);
    for( int i = 0; i < 100000; i++ )
        CHECK(!g_ex.take(g_ex.user, &r));
    QueryPerformanceCounter(&to);
    printf(
        "a still frame's question: %.0f ns\n",
        (double)(to.QuadPart - from.QuadPart) * 1e9 / (double)rate.QuadPart / 100000.0);
}

int
main(int argc, char** argv)
{
    struct PlatformWindow* window;
    struct ToriRSChromeReport r;
    int rail;
    int page;

    SetEnvironmentVariableA("TORIRS_WIN32_HIDDEN", "1");
    window = PlatformWindow_New();
    CHECK(PlatformWindow_Init(window, GAME_W, GAME_H, "win32_chrome_test"));
    g_main = (HWND)PlatformWindow_NativeWindowHandle(window);
    g_ex = PlatformWindow_ChromeExecutor(window);
    CHECK(g_ex.take(g_ex.user, &r) && r.message == TORIRS_CHROME_REPORT_FACTS);
    CHECK(!r.facts.touch && r.facts.dp_milli >= 1000 && r.facts.window_w >= GAME_W);
    rail = RAIL_DP * r.facts.dp_milli / 1000;
    page = PAGE_DP * r.facts.dp_milli / 1000;
    printf("%d x %d at %d/1000\n", r.facts.window_w, r.facts.window_h, r.facts.dp_milli);
    test_strip(window, rail, page);
    test_surfaces(rail, page, argc > 1 ? argv[1] : NULL);
    test_popout(window);
    measure_still();
    g_ex.close(g_ex.user);
    CHECK(GetWindow(g_main, GW_CHILD) == NULL);
    PlatformWindow_Free(window);
    if( g_fail )
    {
        printf("win32_chrome_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("win32_chrome_test: ok\n");
    return 0;
}
