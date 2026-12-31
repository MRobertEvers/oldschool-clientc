/* What can only be found out on Windows, in some ten seconds and without the game: the files of
 * v4/platform/win32, and what the client expects of v3's window, clock and background thread there.
 *
 *     machine_test.exe > machine_test.txt 2>&1
 *
 * It opens hidden windows, and one that is minimized at once. Two copies of itself are made to
 * crash. It prints ok or FAIL for each thing, and ends with PASS or the number that failed.
 * `machine_test.exe --direct3d` tries Direct3D alone. */
#include "cmd/cmdbus.h"
#include "engine/boot_bar.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/crash_report.h"
#include "platform/host_address.h"
#include "platform/memory_report.h"
#include "platform/platform_window.h"
#include "platform/platform_worker_thread.h"
#include "platform/plugin_window.h"
#include "platform/renderer.h"
#include "platform/run_file.h"
#include "platform/socket_start.h"
#include "platform/sockstream.h"
#include "telemetry/telemetry.h"
#include "ui/canvas_scale.h"

#include <direct.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define FOLDER "machine_test_files"

static int g_failures;

static void
check(
    bool holds,
    char const* what)
{
    printf("%s %s\n", holds ? "ok  " : "FAIL", what);
    fflush(stdout);
    g_failures += !holds;
}

static void
init_process(void)
{
    CrashReport_BufferStderr();
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(PlatformWindow_TicksUs);
    ToriMem_Init();
    ToriMem_InstallAll();
    Sockets_StartLibrary();
}

/* ---- the clock ---- */

static void
test_clock(void)
{
    enum
    {
        WAITS = 50
    };
    uint64_t const began = PlatformWindow_TicksUs();
    uint64_t due = PlatformWindow_Ticks64();
    uint64_t last = began;
    bool goes_forward = true;
    double mean;

    for( int i = 0; i < WAITS; i++ )
    {
        uint64_t now;

        due += 20;
        PlatformWindow_SleepUntil(due);
        now = PlatformWindow_TicksUs();
        goes_forward = goes_forward && now > last;
        last = now;
    }
    mean = (double)(last - began) / 1000.0 / WAITS;
    printf("     50 waits of 20 ms: %.2f ms each\n", mean);
    check(goes_forward, "the clock goes forward");
    check(mean > 19.5 && mean < 21.5, "a wait of 20 ms is one");
}

/* ---- files ---- */

static void
test_run_file(void)
{
    char const* const path = FOLDER "/run-test.txt";
    struct RunFile* const mine = RunFile_CreateLocked(path, 1000);
    struct RunFile* left;
    FILE* file;

    check(mine != NULL, "a run file is made");
    if( !mine )
        return;
    strcpy(RunFile_GetMemory(mine, 1000), "written as memory");
    check(!RunFile_OpenAbandoned(path), "while its process lives nobody opens it");
    RunFile_CloseAndDelete(mine);
    file = fopen(path, "rb");
    check(!file, "it is gone from the disk");
    if( file )
        fclose(file);

    file = fopen(path, "wb");
    for( int i = 0; file && i < 500; i++ )
        fputc('x', file);
    if( file )
        fclose(file);
    left = RunFile_OpenAbandoned(path);
    check(left && RunFile_GetMemory(left, 500), "one that was left is opened");
    check(left && !RunFile_GetMemory(left, 501), "and has its own size");
    if( left )
        check(
            llabs(RunFile_GetWriteTime(left) - (long long)time(NULL)) < 100,
            "and the time when it was written");
    RunFile_CloseAndDelete(left);
}

/* ---- crashes, in a copy of this program ---- */

__attribute__((noinline)) static void
crash_by_fault(void)
{
    int volatile* volatile nowhere = (int volatile*)8;

    *nowhere = 1;
}

__attribute__((noinline)) static void
crash_by_abort(void)
{
    fprintf(stderr, "fatal: the reason\n");
    abort();
}

static int
run_child(char const* how)
{
    struct CrashReport* report;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    init_process();
    report = CrashReport_Begin(FOLDER, NULL);
    CrashReport_SetStatus(report, "in the test");
    if( strcmp(how, "fault") == 0 )
        crash_by_fault();
    crash_by_abort();
    return 0;
}

/* False: it was not even started. */
static bool
start_child(char const* how)
{
    STARTUPINFOA startup = { .cb = sizeof(startup) };
    PROCESS_INFORMATION child;
    char path[MAX_PATH];
    char command[MAX_PATH + 32];

    if( !GetModuleFileNameA(NULL, path, sizeof(path)) )
        return false;
    snprintf(command, sizeof(command), "\"%s\" --child %s", path, how);
    if( !CreateProcessA(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &child) )
        return false;
    (void)WaitForSingleObject(child.hProcess, 20000);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return true;
}

/* The report that was kept, which goes; "" if there is none. */
static char const*
take_kept_report(void)
{
    static char text[16384];
    DIR* const folder = opendir(FOLDER);
    struct dirent const* entry;

    text[0] = '\0';
    while( folder && (entry = readdir(folder)) )
    {
        char path[512];
        FILE* file;

        if( strncmp(entry->d_name, "died-", 5) != 0 )
            continue;
        snprintf(path, sizeof(path), FOLDER "/%s", entry->d_name);
        file = fopen(path, "rb");
        if( !file )
            continue;
        text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
        fclose(file);
        (void)remove(path);
    }
    if( folder )
        closedir(folder);
    return text;
}

static void
test_crash(
    char const* how,
    char const* reason)
{
    char const* kept;
    struct CrashReport* next;

    check(start_child(how), "a copy of this program was started, to crash");
    next = CrashReport_Begin(FOLDER, NULL);
    kept = take_kept_report();
    printf("---- its report\n%s----\n", kept);
    check(strstr(kept, reason) != NULL, reason);
    check(strstr(kept, "in the test") != NULL, "what it was doing");
    check(strstr(kept, ".exe+0x") != NULL, "where it was");
    CrashReport_End(next);
}

/* ---- sockets ---- */

static void
test_sockets(void)
{
    char host[128] = "localhost";
    struct SockStream* stream;
    int is;

    check(HostAddress_ResolveName(host, sizeof(host)), "localhost has an address");
    printf("     localhost: %s\n", host);
    check(strcmp(host, "127.0.0.1") == 0, "and it is this machine");
    stream = sockstream_new();
    sockstream_connect(stream, host, 1, 3); /* nobody listens there */
    for( int i = 0;
         (is = sockstream_poll_connect(stream)) == SOCKSTREAM_CONNECT_INFLIGHT && i < 5000;
         i++ )
        PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
    check(
        is == SOCKSTREAM_CONNECT_FAILED,
        "a connection that is refused fails, and is not waited for");
    sockstream_close(stream);
    sockstream_free(stream);
}

/* ---- the background thread ---- */

static void
add_one(void* argument)
{
    InterlockedIncrement((LONG*)argument);
}

static void
test_background_thread(void)
{
    enum
    {
        CALLS = 1000
    };
    struct ToriPlatform_WorkerThread* const thread = ToriPlatform_WorkerThread_New();
    LONG count = 0;
    int came = 0;

    ToriPlatform_WorkerThread_SetHeapLimit(thread, (size_t)64 << 20);
    if( !ToriPlatform_WorkerThread_Start(thread) )
        printf("     no background thread: this machine has one processor only\n");
    else
    {
        for( int i = 0; i < CALLS; i++ )
        {
            ToriPlatform_WorkerThread_Signal(thread, add_one, &count);
            Sleep(i % 100 == 0 ? 1 : 0);
            came += ToriPlatform_WorkerThread_Join(thread);
        }
        printf("     it came %d of %d times\n", came, CALLS);
        check(came > 0 && came == count, "the background thread does what it says it has done");
    }
    ToriPlatform_WorkerThread_Free(thread);
}

/* ---- the window ---- */

static int
count_commands(
    struct ToriRS_CmdBus* bus,
    uint32_t type)
{
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];
    struct ToriRS_CmdHeader header;
    int count = 0;

    while( CmdBus_Pop(bus, &header, payload) )
        count += header.type == type;
    return count;
}

static bool
does_message_arrive(
    struct PlatformWindow* window,
    struct ToriRS_CmdBus* bus,
    UINT message,
    WPARAM wide,
    LPARAM both,
    uint32_t as)
{
    HWND const handle = PlatformWindow_NativeWindowHandle(window);

    PlatformWindow_PollCommands(window, bus);
    (void)count_commands(bus, as);
    PostMessageA(handle, message, wide, both);
    PlatformWindow_PollCommands(window, bus);
    return count_commands(bus, as) > 0;
}

static void
test_window(void)
{
    struct ToriRS_CmdBus* const bus = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*bus));
    struct PlatformWindow* const window = PlatformWindow_New();
    HWND handle;
    int width = 0;
    int height = 0;

    CmdBus_Init(bus);
    check(PlatformWindow_Init(window, 400, 300, "machine_test"), "a window opens");
    handle = PlatformWindow_NativeWindowHandle(window);
    check(!IsWindowVisible(handle), "and is hidden, for it was asked to be");
    PlatformWindow_GameAreaPixels(window, &width, &height);
    printf(
        "     its area: %dx%d, density %d %%\n",
        width,
        height,
        PlatformWindow_DisplayDensityPercent(window));
    check(width >= 400 && height >= 300, "it is as large as it was asked to be");
    check(PlatformWindow_Resize(window, 500, 350), "its picture gets another size");
    PlatformWindow_Pixels(window)[500 * 350 - 1] = 0x123456;
    PlatformWindow_Present(window);
    check(
        PlatformWindow_Width(window) == 500 && PlatformWindow_Height(window) == 350,
        "and is drawn");
    PlatformWindow_SetCanvasFollowsWindow(window, bus, true, 400, 300);

    check(
        does_message_arrive(window, bus, WM_KEYDOWN, 'A', 1, TORIRS_CMD_INPUT_KEY_DOWN),
        "a key goes down");
    check(
        does_message_arrive(window, bus, WM_CHAR, 'a', 1, TORIRS_CMD_INPUT_KEY_EVENT),
        "a letter is typed");
    check(
        does_message_arrive(
            window, bus, WM_MOUSEMOVE, 0, MAKELPARAM(10, 20), TORIRS_CMD_INPUT_MOUSE_MOVE),
        "the mouse moves");
    check(
        does_message_arrive(
            window, bus, WM_RBUTTONDOWN, 0, MAKELPARAM(10, 20), TORIRS_CMD_INPUT_MOUSE_DOWN),
        "a button goes down");
    check(
        does_message_arrive(
            window,
            bus,
            WM_MOUSEWHEEL,
            MAKEWPARAM(0, WHEEL_DELTA),
            0,
            TORIRS_CMD_INPUT_MOUSE_WHEEL),
        "the wheel turns");
    check(
        does_message_arrive(window, bus, WM_KILLFOCUS, 0, 0, TORIRS_CMD_INPUT_CLEAR_KEYS),
        "without the focus no key stays down");
    ReleaseCapture();

    PlatformWindow_SetWindowSize(window, 640, 480);
    PlatformWindow_GameAreaPixels(window, &width, &height);
    check(width == 640 && height == 480, "the window is resized");
    ShowWindow(handle, SW_SHOWMINNOACTIVE);
    PlatformWindow_GameAreaPixels(window, &width, &height);
    printf("     minimized: %dx%d\n", width, height);
    check(width == 0 || height == 0, "minimized it has no area, and nothing is drawn");
    ShowWindow(handle, SW_HIDE);
    PostMessageA(handle, WM_CLOSE, 0, 0);
    PlatformWindow_PollCommands(window, bus);
    check(PlatformWindow_QuitRequested(window), "its close button ends the client");
    PlatformWindow_Free(window);
    ToriMem_Free(ToriMem_Process(), bus);
}

/* ---- the plugins' window ---- */

static void
test_plugin_window(void)
{
    struct ToriRS_CmdBus* const bus = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*bus));
    struct PlatformWindow* const window = PlatformWindow_New();
    struct PluginWindow* plugins;
    int width = 0;
    int height = 0;
    int rail;

    CmdBus_Init(bus);
    check(PlatformWindow_Init(window, 400, 300, "machine_test"), "a window for plugins opens");
    PlatformWindow_GameAreaPixels(window, &width, &height);
    plugins = PluginWindow_OpenSurfaces(window);
    PluginWindow_CollectInput(plugins, bus);
    rail = PlatformWindow_ChromeRailWidth(window);
    printf(
        "     the rail: %d pixels, at a density of %d %%\n",
        rail,
        PlatformWindow_DisplayDensityPercent(window));
    check(rail > 0, "the plugins' rail stands beside the game");
    PlatformWindow_ChromeOpen(window, 300, 300, "machine_test");
    check(PlatformWindow_ChromePageWidth(window) > 0, "and a page beside the rail");
    {
        int const before = width;

        PlatformWindow_GameAreaPixels(window, &width, &height);
        check(width == before, "the window grew for them, and the game's area is as it was");
    }
    PlatformWindow_ChromeClose(window);
    PluginWindow_CloseSurfaces(plugins);
    PlatformWindow_Free(window);
    ToriMem_Free(ToriMem_Process(), bus);
}

/* ---- Direct3D 9 ---- */

/* The colour in the middle of the loading bar, once it is drawn; -1: nothing can be read. */
static int
draw_loading_bar(
    void* renderer,
    struct PlatformWindow* window)
{
    struct Picture picture = { .loading_percent = 100 };
    int* const pixels = ToriMem_Calloc(
        ToriMem_Process(), (size_t)APP_CANVAS_MIN_W * APP_CANVAS_MIN_H, sizeof(*pixels));
    int colour = -1;

    PlatformWindow_GameAreaPixels(window, &picture.width, &picture.height);
    picture.scaling.fit = CLIENT_SCALE_FIT_KEEP_ASPECT;
    Renderer_D3D9.keep_next_picture(renderer);
    Renderer_D3D9.draw(renderer, &picture);
    if( Renderer_D3D9.read_pixels(renderer, pixels, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H) )
        colour = pixels[APP_CANVAS_MIN_H / 2 * APP_CANVAS_MIN_W + APP_CANVAS_MIN_W / 2] & 0xffffff;
    ToriMem_Free(ToriMem_Process(), pixels);
    printf("     in the middle of the bar: %06x (-1: nothing was read)\n", (unsigned)colour);
    return colour;
}

static void
test_direct3d(void)
{
    struct PlatformWindow* const window = PlatformWindow_New();
    void* renderer = NULL;

    check(
        PlatformWindow_Init(window, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H, "machine_test"),
        "a window for Direct3D opens");
    if( PlatformWindow_SetPresent(window, Renderer_D3D9.present) )
    {
        ToriMem_RendererBegin();
        ToriMem_PointTRSPK(ToriMem_Renderer());
        renderer = Renderer_D3D9.start(window, APP_CANVAS_MIN_W, APP_CANVAS_MIN_H);
    }
    if( !renderer )
        printf("     Direct3D 9 does not start here: the client would draw in software\n");
    else
    {
        check(
            draw_loading_bar(renderer, window) == BOOT_BAR_COLOR,
            "Direct3D draws the loading bar in its colour");
        PlatformWindow_SetWindowSize(window, 1000, 700);
        check(
            draw_loading_bar(renderer, window) == BOOT_BAR_COLOR,
            "and again after the window was resized");
        check(!Renderer_D3D9.take_needs_resend(renderer), "with no zones there are none to lose");
        Renderer_D3D9.stop(renderer);
    }
    PlatformWindow_Free(window);
}

int
main(
    int argc,
    char** argv)
{
    OSVERSIONINFOA version = { .dwOSVersionInfoSize = sizeof(version) };

    if( argc == 3 && strcmp(argv[1], "--child") == 0 )
        return run_child(argv[2]);
    setenv("TORIRS_WIN32_HIDDEN", "1", 1);
    init_process();
    /* On somebody's desktop: this alone minimizes no window and crashes nothing. */
    if( argc == 2 && strcmp(argv[1], "--direct3d") == 0 )
    {
        test_direct3d();
        MemoryReport_PrintUsage();
        return g_failures != 0;
    }
    (void)_mkdir(FOLDER);
    (void)GetVersionExA(&version);
    printf(
        "machine_test, %d-bit, built %s; Windows %lu.%lu build %lu %s\n",
        (int)sizeof(void*) * 8,
        __DATE__,
        (unsigned long)version.dwMajorVersion,
        (unsigned long)version.dwMinorVersion,
        (unsigned long)version.dwBuildNumber,
        version.szCSDVersion);
    test_clock();
    test_run_file();
    test_crash("fault", "exception 0xc0000005 at 0x8");
    test_crash("abort", "fatal: the reason");
    test_sockets();
    test_background_thread();
    test_window();
    test_direct3d();
    test_plugin_window();
    MemoryReport_PrintUsage();
    fflush(stderr);
    (void)_rmdir(FOLDER);
    if( g_failures )
        printf("machine_test: %d FAILED\n", g_failures);
    else
        printf("machine_test: PASS\n");
    return g_failures != 0;
}
