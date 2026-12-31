/* platform/crash_signals.h on Windows: an exception that nobody handled, and SIGABRT, which abort()
 * and a failed assert raise in the C library.
 *
 * The optimized client keeps no frame pointers, and Windows XP has nothing that walks without them.
 * So "where" is every word on the stack that stands behind a call instruction of this program: the
 * callers, innermost first, and between them now and then an old one that was not overwritten.
 * v4/platform/win32/name_crash.sh gives the names. */
#include "platform/crash_signals.h"
#include "platform/crash_text.h"

#include <assert.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

enum
{
    MAX_STACK_FRAMES = 60
};

static struct CrashText g_text;
static char const* g_log;
static size_t g_log_size;
static LPTOP_LEVEL_EXCEPTION_FILTER g_filter_before;
static void (*g_abort_before)(int);

/* Nothing up to CrashSignals_InstallHandlers may allocate or print, or use much stack: there may be
 * a page of it left. */

struct CodeRange
{
    uintptr_t base; /* of the image */
    uintptr_t from; /* its code */
    uintptr_t to;
};

static struct CodeRange
find_client_code(void)
{
    uintptr_t const base = (uintptr_t)GetModuleHandleA(NULL);
    IMAGE_DOS_HEADER const* const dos = (void const*)base;
    IMAGE_NT_HEADERS const* const image = (void const*)(base + (uintptr_t)dos->e_lfanew);
    uintptr_t const from = base + image->OptionalHeader.BaseOfCode;

    return (struct CodeRange){ base, from, from + image->OptionalHeader.SizeOfCode };
}

/* E8 with a distance, or FF with an address in a register or in memory. */
static bool
is_behind_call(
    struct CodeRange const* code,
    uintptr_t at)
{
    uint8_t const* const next = (uint8_t const*)at;

    if( at < code->from + 7 || at >= code->to )
        return false;
    if( next[-5] == 0xe8 )
        return true;
    for( int length = 2; length <= 7; length++ )
        if( next[-length] == 0xff && (next[-length + 1] & 0x38) == 0x10 )
            return true;
    return false;
}

static void
append_code_address(
    struct CrashText* w,
    uintptr_t at)
{
    MEMORY_BASIC_INFORMATION region;
    char path[MAX_PATH];
    char const* name = NULL;
    uintptr_t base = 0;

    CrashText_AppendText(w, "  ");
    if( VirtualQuery((void const*)at, &region, sizeof(region)) && region.AllocationBase &&
        GetModuleFileNameA(region.AllocationBase, path, sizeof(path)) )
    {
        path[sizeof(path) - 1] = '\0';
        name = strrchr(path, '\\');
        base = (uintptr_t)region.AllocationBase;
        CrashText_AppendText(w, name ? name + 1 : path);
        CrashText_AppendText(w, "+");
    }
    CrashText_AppendHex(w, at - base);
    CrashText_AppendText(w, "\n");
}

static void
append_stack(
    struct CrashText* w,
    uintptr_t from)
{
    struct CodeRange const code = find_client_code();
    uintptr_t const end = (uintptr_t)((NT_TIB const*)NtCurrentTeb())->StackBase;
    int count = 0;

    CrashText_AppendText(w, "\nwhere:\n");
    for( uintptr_t at = from / sizeof(at) * sizeof(at); at < end && count < MAX_STACK_FRAMES;
         at += sizeof(at) )
    {
        uintptr_t const word = *(uintptr_t const*)at;

        if( !is_behind_call(&code, word) )
            continue;
        append_code_address(w, word - 1);
        count++;
    }
}

static uintptr_t
get_stack_pointer(CONTEXT const* context)
{
#if defined(_WIN64)
    return (uintptr_t)context->Rsp;
#else
    return (uintptr_t)context->Esp;
#endif
}

static LONG WINAPI
handle_exception(EXCEPTION_POINTERS* failed)
{
    EXCEPTION_RECORD const* const what = failed->ExceptionRecord;
    struct CrashText w = g_text;

    /* A second one, of what follows, does not come here. */
    SetUnhandledExceptionFilter(g_filter_before);
    CrashText_AppendText(&w, "exception ");
    CrashText_AppendHex(&w, (uintptr_t)what->ExceptionCode);
    if( what->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && what->NumberParameters >= 2 )
    {
        CrashText_AppendText(&w, " at ");
        CrashText_AppendHex(&w, (uintptr_t)what->ExceptionInformation[1]);
    }
    CrashText_AppendText(&w, ", by");
    append_code_address(&w, (uintptr_t)what->ExceptionAddress);
    CrashText_AppendLogEnd(&w, g_log, g_log_size);
    append_stack(&w, get_stack_pointer(failed->ContextRecord));
    /* The end, and the system's own report. */
    return EXCEPTION_CONTINUE_SEARCH;
}

static void
handle_abort(int signal_number)
{
    struct CrashText w = g_text;

    CrashText_AppendText(&w, "abort\n");
    CrashText_AppendLogEnd(&w, g_log, g_log_size);
    append_stack(&w, (uintptr_t)__builtin_frame_address(0));
    /* The end, when this returns. */
    signal(signal_number, g_abort_before);
}

void
CrashSignals_InstallHandlers(
    char* text,
    size_t size,
    char const* log,
    size_t log_size)
{
    assert(text);
    assert(log);
    g_text = (struct CrashText){ text, 0, size };
    g_log = log;
    g_log_size = log_size;
    g_filter_before = SetUnhandledExceptionFilter(handle_exception);
    g_abort_before = signal(SIGABRT, handle_abort);
}

void
CrashSignals_RemoveHandlers(void)
{
    SetUnhandledExceptionFilter(g_filter_before);
    signal(SIGABRT, g_abort_before);
}
