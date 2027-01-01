/*
 * The Windows executor of the chrome protocol (docs/CHROME_PROTOCOL.md), for
 * XP and everything after it.
 *
 * RAIL and PAGE are child windows of the client's window; WINDOW is a window
 * the client's owns. Each keeps its picture's words and no pixels: WM_PAINT
 * paints them into memory (ui/torirs_chrome_raster.c) and copies that out.
 *
 * The game's window keeps the keyboard. What is typed at a popped-out page is
 * handed to it, so a field there takes the same keys and chords as a docked
 * one.
 */

#include "platform/platform_win32_chrome.h"

#include "mem/torirs_mem.h"
#include "platform/platform_clipboard.h"
#include "ui/torirs_chrome_native_colors.h"
#include "ui/torirs_chrome_picture.h"
#include "ui/torirs_chrome_raster.h"

#include <assert.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>

#ifndef WM_MOUSELEAVE
#  define WM_MOUSELEAVE 0x02A3
#endif
#ifndef WM_PRINTCLIENT
#  define WM_PRINTCLIENT 0x0318
#endif

static char const WIN_CHROME_CLASS[] = "TorirsWin32ChromeSurface";

#define WIN_CHROME_QUEUE_MAX 64
/* A wheel notch, in dp. */
#define WIN_CHROME_NOTCH_DP 48
/* The smallest a popped-out page can be made, in dp. */
#define WIN_CHROME_WINDOW_MIN_W 240
#define WIN_CHROME_WINDOW_MIN_H 160

/** A report without its text, which only a clipboard answer has. */
struct WinChromeQueued
{
    int message;
    int kind;
    uint32_t id;
    int x;
    int y;
    int window_x;
    int window_y;
    int w;
    int h;
    int button;
    int amount;
    uint32_t time_ms;
    int clipboard;
};

struct WinChromeSurface
{
    uint32_t id;
    int role;
    HWND hwnd;
    /** Where C last put it. */
    int x;
    int y;
    int w;
    int h;
    /** From its left side to the window's right one. */
    int from_right;
    int32_t* words;
    int count;
    int capacity;
    int pressed;
    int hovered;
};

struct WinChrome
{
    HWND parent;
    struct ToriRSChromeRaster* raster;
    struct WinChromeSurface surfaces[TORIRS_CHROME_SURFACE_MAX];
    int surface_count;
    struct WinChromeQueued queue[WIN_CHROME_QUEUE_MAX];
    int queue_count;
    /** The part of a pixel a fine wheel has turned. */
    int wheel_rest;
    int seen_w;
    int seen_h;
    int seen_dpi;
};

/* ---- to C ---------------------------------------------------------------- */

static void
win_say(struct WinChrome* chrome, struct WinChromeQueued const* now)
{
    struct WinChromeQueued* const last =
        chrome->queue_count > 0 ? &chrome->queue[chrome->queue_count - 1] : NULL;

    /* A mouse moves more often than a frame is drawn: only where it is now
     * matters. */
    if( last && now->message == TORIRS_CHROME_REPORT_INPUT &&
        now->kind == TORIRS_CHROME_INPUT_MOVE && last->message == now->message &&
        last->kind == now->kind && last->id == now->id )
        *last = *now;
    /* Full means the client has not asked for a long time (it is loading). A
     * press that loses its release is ended by the link. */
    else if( chrome->queue_count < WIN_CHROME_QUEUE_MAX )
        chrome->queue[chrome->queue_count++] = *now;
}

static void
win_say_surface(struct WinChrome* chrome, int message, uint32_t id, int w, int h)
{
    struct WinChromeQueued now;

    memset(&now, 0, sizeof(now));
    now.message = message;
    now.id = id;
    now.w = w;
    now.h = h;
    win_say(chrome, &now);
}

static void
win_say_input(
    struct WinChrome* chrome, struct WinChromeSurface const* s, int kind, POINT at, int button,
    int amount)
{
    struct WinChromeQueued now;

    memset(&now, 0, sizeof(now));
    now.message = TORIRS_CHROME_REPORT_INPUT;
    now.id = s->id;
    now.kind = kind;
    now.x = at.x;
    now.y = at.y;
    MapWindowPoints(s->hwnd, chrome->parent, &at, 1);
    now.window_x = at.x;
    now.window_y = at.y - TORIRS_WIN32_CHROME_TOP(chrome->parent);
    now.button = button;
    now.amount = amount;
    now.time_ms = (uint32_t)GetMessageTime();
    win_say(chrome, &now);
}

/* ---- a surface's window -------------------------------------------------- */

static struct WinChromeSurface*
win_surface_of(struct WinChrome* chrome, HWND hwnd)
{
    for( int i = 0; i < chrome->surface_count; i++ )
        if( chrome->surfaces[i].hwnd == hwnd )
            return &chrome->surfaces[i];
    return NULL;
}

static struct WinChromeSurface*
win_surface(struct WinChrome* chrome, uint32_t id)
{
    for( int i = 0; i < chrome->surface_count; i++ )
        if( chrome->surfaces[i].id == id )
            return &chrome->surfaces[i];
    return NULL;
}

/** Forget one surface, and take its window away. */
static void
win_drop(struct WinChrome* chrome, struct WinChromeSurface* s)
{
    HWND const hwnd = s->hwnd;

    ToriMem_Free(ToriMem_Ui(), s->words);
    chrome->surface_count--;
    *s = chrome->surfaces[chrome->surface_count];
    /* After, so that what the window hears while it goes finds no surface. */
    DestroyWindow(hwnd);
}

static void
win_paint(struct WinChrome* chrome, struct WinChromeSurface const* s, HDC dc)
{
    BITMAPINFO info;
    RECT client;
    uint32_t* argb;
    uint32_t under = 0xFF000000u;
    int32_t const* args;
    int n;
    int at = 0;

    GetClientRect(s->hwnd, &client);
    if( client.right <= 0 || client.bottom <= 0 )
        return;
    argb = ToriMem_Calloc(
        ToriMem_Ui(), (size_t)client.right * (size_t)client.bottom, sizeof(*argb));
    /* A window being dragged larger is ahead of its picture. A picture starts
     * by filling the surface, so the rest is that colour. */
    if( s->count > 0 &&
        ToriRSChromePicture_Next(s->words, s->count, &at, &args, &n) == TORIRS_CHROME_OP_FILL )
        under = (uint32_t)args[5];
    for( long i = 0; i < client.right * client.bottom; i++ )
        argb[i] = under;
    ToriRSChromeRaster_Paint(
        chrome->raster, s->words, s->count, argb, client.right, client.bottom);
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -client.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(
        dc, 0, 0, (DWORD)client.right, (DWORD)client.bottom, 0, 0, 0, (UINT)client.bottom, argb,
        &info, DIB_RGB_COLORS);
    ToriMem_Free(ToriMem_Ui(), argb);
}

static void
win_mouse(struct WinChrome* chrome, struct WinChromeSurface* s, UINT msg, LPARAM lparam)
{
    POINT const at = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
    int const button = msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP;

    switch( msg )
    {
    case WM_MOUSEMOVE:
        if( !s->hovered )
        {
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, s->hwnd, 0 };

            s->hovered = TrackMouseEvent(&track) != 0;
        }
        win_say_input(chrome, s, TORIRS_CHROME_INPUT_MOVE, at, 0, 0);
        return;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        s->pressed |= 1 << button;
        SetCapture(s->hwnd);
        win_say_input(chrome, s, TORIRS_CHROME_INPUT_DOWN, at, button, 0);
        return;
    default:
        if( !(s->pressed & 1 << button) )
            return;
        s->pressed &= ~(1 << button);
        win_say_input(chrome, s, TORIRS_CHROME_INPUT_UP, at, button, 0);
        if( !s->pressed )
            ReleaseCapture();
        return;
    }
}

static void
win_wheel(struct WinChrome* chrome, struct WinChromeSurface* s, WPARAM wparam, LPARAM lparam)
{
    POINT at = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
    int const notch = MulDiv(WIN_CHROME_NOTCH_DP, chrome->seen_dpi, 96);
    int const turned = chrome->wheel_rest - (short)HIWORD(wparam) * notch;

    ScreenToClient(s->hwnd, &at);
    chrome->wheel_rest = turned % WHEEL_DELTA;
    if( turned / WHEEL_DELTA != 0 )
        win_say_input(chrome, s, TORIRS_CHROME_INPUT_SCROLL, at, 0, turned / WHEEL_DELTA);
}

static LRESULT CALLBACK
win_surface_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct WinChrome* const chrome = (struct WinChrome*)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
    struct WinChromeSurface* const s = chrome ? win_surface_of(chrome, hwnd) : NULL;

    if( !s )
        return DefWindowProcA(hwnd, msg, wparam, lparam);
    switch( msg )
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT paint;
        HDC const dc = BeginPaint(hwnd, &paint);

        win_paint(chrome, s, dc);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_PRINTCLIENT:
        win_paint(chrome, s, (HDC)wparam);
        return 0;
    case WM_SETCURSOR:
        /* Not the game's: its window would put its own shape here. */
        if( LOWORD(lparam) != HTCLIENT )
            break;
        SetCursor(LoadCursor(NULL, IDC_ARROW));
        return TRUE;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        win_mouse(chrome, s, msg, lparam);
        return 0;
    case WM_CAPTURECHANGED:
        if( s->pressed )
        {
            POINT const nowhere = { -1, -1 };

            s->pressed = 0;
            win_say_input(chrome, s, TORIRS_CHROME_INPUT_CANCEL, nowhere, 0, 0);
        }
        return 0;
    case WM_MOUSELEAVE:
    {
        POINT const nowhere = { -1, -1 };

        s->hovered = 0;
        if( !s->pressed )
            win_say_input(chrome, s, TORIRS_CHROME_INPUT_LEAVE, nowhere, 0, 0);
        return 0;
    }
    case WM_MOUSEWHEEL:
        win_wheel(chrome, s, wparam, lparam);
        return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_CHAR:
        return SendMessageA(chrome->parent, msg, wparam, lparam);
    case WM_SIZE:
        if( s->role != TORIRS_CHROME_ROLE_WINDOW || wparam == SIZE_MINIMIZED )
            return 0;
        s->w = LOWORD(lparam);
        s->h = HIWORD(lparam);
        win_say_surface(chrome, TORIRS_CHROME_REPORT_SURFACE_RESIZED, s->id, s->w, s->h);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
        if( s->role == TORIRS_CHROME_ROLE_WINDOW )
        {
            MINMAXINFO* const limits = (MINMAXINFO*)lparam;

            limits->ptMinTrackSize.x = MulDiv(WIN_CHROME_WINDOW_MIN_W, chrome->seen_dpi, 96);
            limits->ptMinTrackSize.y = MulDiv(WIN_CHROME_WINDOW_MIN_H, chrome->seen_dpi, 96);
        }
        return 0;
    case WM_CLOSE:
        win_say_surface(chrome, TORIRS_CHROME_REPORT_SURFACE_CLOSED, s->id, 0, 0);
        win_drop(chrome, s);
        return 0;
    default:
        break;
    }
    return DefWindowProcA(hwnd, msg, wparam, lparam);
}

void
PlatformWin32_StyleCaption(void* native_window, uint32_t argb, uint32_t ink)
{
    typedef HRESULT(WINAPI * set_attribute_fn)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE const dwm = LoadLibraryA("dwmapi.dll");
    BOOL const dark = TRUE;
    COLORREF const back = RGB(argb >> 16 & 255, argb >> 8 & 255, argb & 255);
    COLORREF const text = RGB(ink >> 16 & 255, ink >> 8 & 255, ink & 255);

    assert(native_window);
    if( dwm )
    {
        set_attribute_fn const set =
            (set_attribute_fn)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");

        /* DWMWA_USE_IMMERSIVE_DARK_MODE, _BORDER_COLOR, _CAPTION_COLOR and
         * _TEXT_COLOR. A Windows that does not know one says no. */
        if( set )
        {
            set((HWND)native_window, 20, &dark, sizeof(dark));
            set((HWND)native_window, 34, &back, sizeof(back));
            set((HWND)native_window, 35, &back, sizeof(back));
            set((HWND)native_window, 36, &text, sizeof(text));
        }
        FreeLibrary(dwm);
    }
}

static void
win_open(struct WinChrome* chrome, struct ToriRSChromeSurfaceWant const* want)
{
    struct WinChromeSurface* s;
    int const own = want->role == TORIRS_CHROME_ROLE_WINDOW;
    DWORD const style = own ? WS_OVERLAPPEDWINDOW & ~(DWORD)WS_MINIMIZEBOX
                            : WS_CHILD | WS_CLIPSIBLINGS;
    int const top = own ? 0 : TORIRS_WIN32_CHROME_TOP(chrome->parent);
    RECT box = { want->x, want->y + top, want->x + want->w, want->y + want->h + top };
    HWND hwnd;

    assert(chrome->surface_count < TORIRS_CHROME_SURFACE_MAX);
    if( own )
    {
        RECT game;

        /* In the middle of the client's window. */
        AdjustWindowRect(&box, style, FALSE);
        GetWindowRect(chrome->parent, &game);
        OffsetRect(
            &box, (game.left + game.right - box.left - box.right) / 2,
            (game.top + game.bottom - box.top - box.bottom) / 2);
    }
    hwnd = CreateWindowExA(
        0, WIN_CHROME_CLASS, want->title, style, box.left, box.top, box.right - box.left,
        box.bottom - box.top, chrome->parent, NULL, GetModuleHandleA(NULL), NULL);
    if( !hwnd )
    {
        win_say_surface(chrome, TORIRS_CHROME_REPORT_SURFACE_REFUSED, want->id, 0, 0);
        return;
    }
    s = &chrome->surfaces[chrome->surface_count++];
    memset(s, 0, sizeof(*s));
    s->id = want->id;
    s->role = want->role;
    s->hwnd = hwnd;
    s->x = want->x;
    s->y = want->y;
    s->w = want->w;
    s->h = want->h;
    s->from_right = chrome->seen_w - want->x;
    SetWindowLongPtrA(hwnd, GWLP_USERDATA, (LONG_PTR)chrome);
    if( own )
        PlatformWin32_StyleCaption(hwnd, NATIVE_C_RAIL, NATIVE_C_INK);
    win_say_surface(chrome, TORIRS_CHROME_REPORT_SURFACE_OPENED, s->id, s->w, s->h);
    /* The game keeps the keyboard. A client that is hidden stays so: a child
     * is with its parent, and a window of its own is not shown. */
    if( !own || IsWindowVisible(chrome->parent) )
        SetWindowPos(
            hwnd, HWND_TOP, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void
win_move(
    struct WinChrome* chrome, struct WinChromeSurface* s,
    struct ToriRSChromeSurfaceWant const* want)
{
    int const resized = s->w != want->w || s->h != want->h;

    /* A window of its own is the person's to place and size. */
    if( s->role == TORIRS_CHROME_ROLE_WINDOW )
        return;
    /* C placed it in the window it was last told of. */
    s->from_right = chrome->seen_w - want->x;
    if( !resized && s->x == want->x && s->y == want->y )
        return;
    s->x = want->x;
    s->y = want->y;
    s->w = want->w;
    s->h = want->h;
    SetWindowPos(
        s->hwnd, NULL, s->x, s->y + TORIRS_WIN32_CHROME_TOP(chrome->parent), s->w, s->h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    if( resized )
        win_say_surface(chrome, TORIRS_CHROME_REPORT_SURFACE_RESIZED, s->id, s->w, s->h);
}

/* ---- the executor -------------------------------------------------------- */

static void
win_surfaces(void* user, struct ToriRSChromeSurfaceWant const* wants, int count)
{
    struct WinChrome* const chrome = user;

    for( int i = chrome->surface_count - 1; i >= 0; i-- )
    {
        int at = 0;

        while( at < count && wants[at].id != chrome->surfaces[i].id )
            at++;
        if( at == count )
            win_drop(chrome, &chrome->surfaces[i]);
    }
    for( int i = 0; i < count; i++ )
    {
        struct WinChromeSurface* const s = win_surface(chrome, wants[i].id);
        int const role = wants[i].role;

        if( s )
            win_move(chrome, s, &wants[i]);
        else if(
            (role == TORIRS_CHROME_ROLE_RAIL || role == TORIRS_CHROME_ROLE_PAGE ||
             role == TORIRS_CHROME_ROLE_WINDOW) &&
            wants[i].w > 0 && wants[i].h > 0 )
            win_open(chrome, &wants[i]);
        else
            win_say_surface(chrome, TORIRS_CHROME_REPORT_SURFACE_REFUSED, wants[i].id, 0, 0);
    }
}

static void
win_picture(void* user, struct ToriRSChromePicture const* picture)
{
    struct WinChrome* const chrome = user;
    struct WinChromeSurface* const s = win_surface(chrome, picture->surface);

    if( !s )
        return;
    if( picture->count > s->capacity )
    {
        s->capacity = picture->count + picture->count / 4;
        s->words = ToriMem_Realloc(
            ToriMem_Ui(), s->words, (size_t)s->capacity * sizeof(*s->words));
    }
    memcpy(s->words, picture->words, (size_t)picture->count * sizeof(*s->words));
    s->count = picture->count;
    InvalidateRect(s->hwnd, NULL, FALSE);
}

static void
win_image(void* user, struct ToriRSChromeImage const* image)
{
    struct WinChrome* const chrome = user;

    ToriRSChromeRaster_SetImage(chrome->raster, image);
    for( int i = 0; i < chrome->surface_count; i++ )
        InvalidateRect(chrome->surfaces[i].hwnd, NULL, FALSE);
}

static void
win_edit(void* user, struct ToriRSChromeEdit const* edit)
{
    /* The keys come through the game's window. */
    (void)user;
    (void)edit;
}

static void
win_ask(void* user, struct ToriRSChromeAsk const* ask)
{
    struct WinChromeQueued now;

    memset(&now, 0, sizeof(now));
    now.message = TORIRS_CHROME_REPORT_ANSWER;
    now.id = ask->id;
    now.kind = TORIRS_CHROME_ANSWER_CANNOT;
    if( ask->kind == TORIRS_CHROME_ASK_CLIPBOARD_READ )
    {
        now.kind = TORIRS_CHROME_ANSWER_OK;
        now.clipboard = 1;
    }
    /* The web and nothing else: a page must not start a program. */
    else if(
        ask->kind == TORIRS_CHROME_ASK_OPEN_URL && strncmp(ask->text, "https://", 8) == 0 &&
        (INT_PTR)ShellExecuteA(NULL, "open", ask->text, NULL, NULL, SW_SHOWNORMAL) > 32 )
        now.kind = TORIRS_CHROME_ANSWER_OK;
    win_say(user, &now);
}

/** What the platform is, if any of it has changed. */
static int
win_facts(struct WinChrome* chrome, struct ToriRSChromeReport* out)
{
    RECT client;
    int const dpi = PlatformWin32_WindowDpi(chrome->parent);

    if( !GetClientRect(chrome->parent, &client) )
        return 0;
    client.bottom -= TORIRS_WIN32_CHROME_TOP(chrome->parent);
    if( client.right <= 0 || client.bottom <= 0 )
        return 0;
    if( client.right == chrome->seen_w && client.bottom == chrome->seen_h &&
        dpi == chrome->seen_dpi )
        return 0;
    chrome->seen_w = client.right;
    chrome->seen_h = client.bottom;
    chrome->seen_dpi = dpi;
    memset(out, 0, sizeof(*out));
    out->message = TORIRS_CHROME_REPORT_FACTS;
    out->facts.window_w = client.right;
    out->facts.window_h = client.bottom;
    out->facts.dp_milli = MulDiv(1000, dpi, 96);
    out->facts.dark = 1;
    out->facts.roles = 1u << TORIRS_CHROME_ROLE_RAIL | 1u << TORIRS_CHROME_ROLE_PAGE |
                       1u << TORIRS_CHROME_ROLE_WINDOW;
    return 1;
}

static int
win_take(void* user, struct ToriRSChromeReport* out)
{
    struct WinChrome* const chrome = user;
    struct WinChromeQueued now;

    if( win_facts(chrome, out) )
        return 1;
    if( chrome->queue_count == 0 )
        return 0;
    now = chrome->queue[0];
    chrome->queue_count--;
    memmove(chrome->queue, chrome->queue + 1, (size_t)chrome->queue_count * sizeof(now));
    memset(out, 0, sizeof(*out));
    out->message = now.message;
    out->id = now.id;
    out->kind = now.kind;
    out->x = now.x;
    out->y = now.y;
    out->window_x = now.window_x;
    out->window_y = now.window_y;
    out->w = now.w;
    out->h = now.h;
    out->button = now.button;
    out->amount = now.amount;
    out->time_ms = now.time_ms;
    if( now.clipboard )
        (void)PlatformClipboard_GetText(out->text, (int)sizeof(out->text));
    return 1;
}

static void
win_close(void* user)
{
    struct WinChrome* const chrome = user;

    while( chrome->surface_count > 0 )
        win_drop(chrome, &chrome->surfaces[chrome->surface_count - 1]);
    ToriRSChromeRaster_Free(chrome->raster);
    ToriMem_Free(ToriMem_Ui(), chrome);
}

struct ToriRSChromeExecutor
PlatformWin32Chrome_Executor(void* native_window)
{
    static int registered;
    struct ToriRSChromeExecutor executor = {
        .surfaces = win_surfaces,
        .picture = win_picture,
        .image = win_image,
        .edit = win_edit,
        .ask = win_ask,
        .take = win_take,
        .close = win_close,
    };
    struct WinChrome* chrome;

    assert(native_window);
    if( !registered )
    {
        WNDCLASSA description;

        memset(&description, 0, sizeof(description));
        description.lpfnWndProc = win_surface_proc;
        description.hInstance = GetModuleHandleA(NULL);
        description.lpszClassName = WIN_CHROME_CLASS;
        registered = RegisterClassA(&description) != 0;
        assert(registered);
    }
    chrome = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*chrome));
    chrome->parent = (HWND)native_window;
    chrome->raster = ToriRSChromeRaster_New();
    executor.user = chrome;
    return executor;
}

/* ---- for the client's window --------------------------------------------- */

static struct WinChrome*
win_chrome_at(HWND hwnd)
{
    char name[sizeof(WIN_CHROME_CLASS) + 1];

    if( !hwnd || !GetClassNameA(hwnd, name, (int)sizeof(name)) ||
        strcmp(name, WIN_CHROME_CLASS) != 0 )
        return NULL;
    return (struct WinChrome*)GetWindowLongPtrA(hwnd, GWLP_USERDATA);
}

int
PlatformWin32Chrome_TakesWheel(uintptr_t wparam, intptr_t lparam)
{
    POINT const at = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
    HWND const under = WindowFromPoint(at);
    struct WinChrome* const chrome = win_chrome_at(under);
    struct WinChromeSurface* const s = chrome ? win_surface_of(chrome, under) : NULL;

    if( !s )
        return 0;
    win_wheel(chrome, s, (WPARAM)wparam, (LPARAM)lparam);
    return 1;
}

void
PlatformWin32Chrome_Slide(void* native_window, int client_w)
{
    HWND at;

    assert(native_window);
    for( at = GetWindow((HWND)native_window, GW_CHILD); at; at = GetWindow(at, GW_HWNDNEXT) )
    {
        struct WinChrome* const chrome = win_chrome_at(at);
        struct WinChromeSurface* const s = chrome ? win_surface_of(chrome, at) : NULL;

        if( !s || s->x == client_w - s->from_right )
            continue;
        s->x = client_w - s->from_right;
        SetWindowPos(
            at, NULL, s->x, s->y + TORIRS_WIN32_CHROME_TOP(chrome->parent), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}
