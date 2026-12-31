/* platform/crash_signals.h by the signals of a Mac, Linux and Android. */
#include "platform/crash_signals.h"

#include "mem/torirs_mem.h"
#include "platform/crash_text.h"
#include <sys/ucontext.h>

#include <assert.h>
#include <dlfcn.h>
#include <signal.h>
#include <string.h>
#include <unwind.h>

enum
{
    MAX_STACK_FRAMES = 40,
    STACK_BYTES = 1 << 16
};

static struct CrashText g_text;
static char const* g_log;
static size_t g_log_size;
static void* g_stack; /* the signals', for a thread that ran out of its own */

static int const k_signals[] = { SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP };
#define SIGNALS (sizeof(k_signals) / sizeof(k_signals[0]))
static struct sigaction g_before[SIGNALS];

/* Nothing up to CrashSignals_InstallHandlers may allocate or print. */

static void
append_code_address(
    struct CrashText* w,
    uintptr_t at)
{
    Dl_info info = { 0 };

    CrashText_AppendText(w, "  ");
    if( dladdr((void*)at, &info) && info.dli_fname )
    {
        char const* const slash = strrchr(info.dli_fname, '/');

        CrashText_AppendText(w, slash ? slash + 1 : info.dli_fname);
        CrashText_AppendText(w, "+");
        at -= (uintptr_t)info.dli_fbase;
    }
    CrashText_AppendHex(w, at);
    if( info.dli_sname )
    {
        CrashText_AppendText(w, " ");
        CrashText_AppendText(w, info.dli_sname);
    }
    CrashText_AppendText(w, "\n");
}

/* The instruction that failed: the walk may leave out a function that calls none. */
static uintptr_t
get_fault_address(void const* context)
{
    ucontext_t const* const c = context;

#if defined(__APPLE__) && defined(__aarch64__)
    return (uintptr_t)__darwin_arm_thread_state64_get_pc(c->uc_mcontext->__ss);
#elif defined(__APPLE__)
    return (uintptr_t)c->uc_mcontext->__ss.__rip;
#elif defined(__aarch64__)
    return (uintptr_t)c->uc_mcontext.pc;
#elif defined(__arm__)
    return (uintptr_t)c->uc_mcontext.arm_pc;
#else
    (void)c;
    return 0;
#endif
}

struct StackWalk
{
    struct CrashText* w;
    int count;
};

static _Unwind_Reason_Code
append_stack_frame(
    struct _Unwind_Context* context,
    void* user)
{
    struct StackWalk* const walk = user;
    uintptr_t const at = _Unwind_GetIP(context);

    if( at == 0 || walk->count++ == MAX_STACK_FRAMES )
        return _URC_END_OF_STACK;
    /* Where it comes back to: behind an abort() that is the next function already. */
    append_code_address(walk->w, at - 1);
    return _URC_NO_REASON;
}

static void
handle_crash_signal(
    int signal_number,
    siginfo_t* info,
    void* context)
{
    struct CrashText w = g_text;
    struct StackWalk walk = { &w, 0 };
    size_t which = 0;

    while( which < SIGNALS && k_signals[which] != signal_number )
        which++;
    /* A second one, of what follows, does not come here. */
    for( size_t i = 0; i < SIGNALS; i++ )
        sigaction(k_signals[i], &g_before[i], NULL);
    CrashText_AppendText(&w, signal_number == SIGABRT ? "abort" : "signal ");
    if( signal_number != SIGABRT )
    {
        CrashText_AppendHex(&w, (uintptr_t)signal_number);
        CrashText_AppendText(&w, " at ");
        CrashText_AppendHex(&w, (uintptr_t)info->si_addr);
        CrashText_AppendText(&w, ", by");
        append_code_address(&w, get_fault_address(context));
    }
    CrashText_AppendText(&w, "\n");
    CrashText_AppendLogEnd(&w, g_log, g_log_size);
    CrashText_AppendText(&w, "\nwhere:\n");
    (void)_Unwind_Backtrace(append_stack_frame, &walk);
    /* The end, when this returns; and the system's own report. */
    raise(signal_number);
}

void
CrashSignals_InstallHandlers(
    char* text,
    size_t size,
    char const* log,
    size_t log_size)
{
    struct sigaction action = { .sa_sigaction = handle_crash_signal,
                                .sa_flags = SA_SIGINFO | SA_ONSTACK };
    stack_t stack = { .ss_size = STACK_BYTES };

    assert(text);
    assert(log);
    assert(!g_stack);
    g_text = (struct CrashText){ text, 0, size };
    g_log = log;
    g_log_size = log_size;
    g_stack = ToriMem_Alloc(ToriMem_Process(), STACK_BYTES);
    assert(g_stack);
    stack.ss_sp = g_stack;
    (void)sigaltstack(&stack, NULL);
    sigemptyset(&action.sa_mask);
    for( size_t i = 0; i < SIGNALS; i++ )
        sigaction(k_signals[i], &action, &g_before[i]);
}

void
CrashSignals_RemoveHandlers(void)
{
    stack_t const none = { .ss_flags = SS_DISABLE, .ss_size = STACK_BYTES };

    for( size_t i = 0; i < SIGNALS; i++ )
        sigaction(k_signals[i], &g_before[i], NULL);
    (void)sigaltstack(&none, NULL);
    ToriMem_Free(ToriMem_Process(), g_stack);
    g_stack = NULL;
}
