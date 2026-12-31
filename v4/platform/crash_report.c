#include "platform/crash_report.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/http_post.h"
#include "telemetry/telemetry.h"
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/ucontext.h>

#include <assert.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>

enum
{
    STDERR_BUFFER_BYTES = 1 << 16,
    MAX_LOG_CHARS = 1500,
    MAX_STACK_FRAMES = 40,
    STACK_BYTES = 1 << 16
};

/* The file. Each is text, and ends with a zero. */
struct CrashRecord
{
    char client[512];
    char state[512];
    char crash[8192]; /* "": it had not come to one */
};

struct CrashReport
{
    char const* directory;
    char path[512];
    int file;
    struct CrashRecord* record;
    void* stack; /* the signals', for one that ran out of its own */
    struct HttpPost* post;
};

/* For the signals. */
static struct CrashRecord* g_record;
static char* g_stderr_buffer; /* stderr's buffer: what was said in this frame */

static int const k_signals[] = { SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP };
#define SIGNALS (sizeof(k_signals) / sizeof(k_signals[0]))
static struct sigaction g_before[SIGNALS];

/* ---- stderr ---- */

void
CrashReport_BufferStderr(void)
{
    void* const said =
        mmap(NULL, STDERR_BUFFER_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);

    if( said == MAP_FAILED )
        return;
    g_stderr_buffer = said;
    setvbuf(stderr, g_stderr_buffer, _IOFBF, STDERR_BUFFER_BYTES);
}

void
CrashReport_FlushStderr(void)
{
    fflush(stderr);
    /* So that what is in it at the end is of the last frame. */
    if( g_stderr_buffer && g_stderr_buffer[0] )
        memset(g_stderr_buffer, 0, STDERR_BUFFER_BYTES);
}

/* ---- the end: nothing here may allocate or print ---- */

struct TextWriter
{
    char* to;
    size_t at;
    size_t size;
};

static void
append_bytes(
    struct TextWriter* w,
    char const* text,
    size_t length)
{
    for( size_t i = 0; i < length && text[i] && w->at + 1 < w->size; i++ )
        w->to[w->at++] = text[i];
}

static void
append_text(
    struct TextWriter* w,
    char const* text)
{
    append_bytes(w, text, strlen(text));
}

static void
append_hex(
    struct TextWriter* w,
    uintptr_t value)
{
    char digits[2 * sizeof(value)];
    size_t count = 0;

    do
        digits[count++] = "0123456789abcdef"[value & 15];
    while( value >>= 4 );
    append_text(w, "0x");
    while( count > 0 )
        append_bytes(w, &digits[--count], 1);
}

static void
append_code_address(
    struct TextWriter* w,
    uintptr_t at)
{
    Dl_info info = { 0 };

    append_text(w, "  ");
    if( dladdr((void*)at, &info) && info.dli_fname )
    {
        char const* const slash = strrchr(info.dli_fname, '/');

        append_text(w, slash ? slash + 1 : info.dli_fname);
        append_text(w, "+");
        at -= (uintptr_t)info.dli_fbase;
    }
    append_hex(w, at);
    if( info.dli_sname )
    {
        append_text(w, " ");
        append_text(w, info.dli_sname);
    }
    append_text(w, "\n");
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
    struct TextWriter* w;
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
    struct TextWriter w = { g_record->crash, 0, sizeof(g_record->crash) };
    struct StackWalk walk = { &w, 0 };
    size_t which = 0;

    while( which < SIGNALS && k_signals[which] != signal_number )
        which++;
    /* A second one, of what follows, does not come here. */
    for( size_t i = 0; i < SIGNALS; i++ )
        sigaction(k_signals[i], &g_before[i], NULL);
    append_text(&w, signal_number == SIGABRT ? "abort" : "signal ");
    if( signal_number != SIGABRT )
    {
        append_hex(&w, (uintptr_t)signal_number);
        append_text(&w, " at ");
        append_hex(&w, (uintptr_t)info->si_addr);
        append_text(&w, ", by");
        append_code_address(&w, get_fault_address(context));
    }
    append_text(&w, "\n");
    if( g_stderr_buffer )
    {
        size_t const length = strnlen(g_stderr_buffer, STDERR_BUFFER_BYTES);

        append_bytes(
            &w,
            g_stderr_buffer + (length > MAX_LOG_CHARS ? length - MAX_LOG_CHARS : 0),
            MAX_LOG_CHARS);
    }
    append_text(&w, "\nwhere:\n");
    (void)_Unwind_Backtrace(append_stack_frame, &walk);
    /* The end, when this returns; and the system's own report. */
    raise(signal_number);
}

static void
install_signal_handlers(struct CrashReport* run)
{
    struct sigaction action = { .sa_sigaction = handle_crash_signal,
                                .sa_flags = SA_SIGINFO | SA_ONSTACK };
    stack_t stack = { .ss_size = STACK_BYTES };

    run->stack = ToriMem_Alloc(ToriMem_Process(), STACK_BYTES);
    assert(run->stack);
    stack.ss_sp = run->stack;
    (void)sigaltstack(&stack, NULL);
    sigemptyset(&action.sa_mask);
    g_record = run->record;
    for( size_t i = 0; i < SIGNALS; i++ )
        sigaction(k_signals[i], &action, &g_before[i]);
}

/* ---- the one before ---- */

/* Without what was said in the chat. */
static void
remove_chat_lines(char* text)
{
    char* to = text;

    for( char* line = text; *line; )
    {
        size_t const length = strcspn(line, "\n") + (strchr(line, '\n') != NULL);

        if( strncmp(line, "message_game:", 13) != 0 )
        {
            memmove(to, line, length);
            to += length;
        }
        line += length;
    }
    *to = '\0';
}

/* What stands between quotes. */
static void
append_json_string(
    struct TextWriter* w,
    char const* text)
{
    for( ; *text; text++ )
        if( *text == '\n' )
            append_text(w, "\\n");
        else if( *text == '"' || *text == '\\' )
        {
            append_text(w, "\\");
            append_bytes(w, text, 1);
        }
        else if( (unsigned char)*text >= ' ' )
            append_bytes(w, text, 1);
}

static void
send_report(
    struct CrashReport* run,
    char const* report_to,
    char const* name,
    struct CrashRecord const* dead,
    long long died)
{
    size_t const size = sizeof(*dead) * 2 + 1024;
    char* const body = ToriMem_Calloc(ToriMem_Process(), 1, size);
    struct TextWriter w = { body, 0, size };
    char numbers[256];

    assert(body);
    snprintf(
        numbers,
        sizeof(numbers),
        "{\"v\":1,\"sid\":\"v4-%d-%lld\",\"reason\":\"previous_unclean\",\"wall\":%lld,",
        (int)getpid(),
        (long long)time(NULL),
        (long long)time(NULL) * 1000);
    append_text(&w, numbers);
    append_text(&w, "\"device\":{\"ua\":\"ToriRS v4\"},\"previous\":{\"sid\":\"v4-");
    append_json_string(&w, name);
    snprintf(
        numbers,
        sizeof(numbers),
        "\",\"visible\":true,\"clean\":false,\"last_wall\":%lld,\"events\":[{\"n\":1,\"t\":0,"
        "\"k\":\"%s\",\"d\":{\"who\":\"",
        died * 1000,
        dead->crash[0] ? "native_death" : "native_killed");
    append_text(&w, numbers);
    append_json_string(&w, dead->client);
    append_text(&w, "\",\"state\":\"");
    append_json_string(&w, dead->state);
    append_text(&w, "\",\"end\":\"");
    append_json_string(&w, dead->crash);
    append_text(&w, "\"}}]}}");
    run->post = HttpPost_New(report_to, "text/plain", NULL, body);
    ToriMem_Free(ToriMem_Process(), body);
}

/* `path` is of a run that is over, and its file is still there. */
static void
handle_crashed_run(
    struct CrashReport* run,
    char const* report_to,
    char const* path,
    char const* name,
    int file)
{
    struct CrashRecord* const dead = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*dead));
    struct stat about = { 0 };
    char kept[768];
    FILE* to;

    assert(dead);
    (void)fstat(file, &about);
    if( read(file, dead, sizeof(*dead)) == (ssize_t)sizeof(*dead) )
    {
        dead->client[sizeof(dead->client) - 1] = '\0';
        dead->state[sizeof(dead->state) - 1] = '\0';
        dead->crash[sizeof(dead->crash) - 1] = '\0';
        remove_chat_lines(dead->crash);
        snprintf(kept, sizeof(kept), "%s/died-%s", run->directory, name + strlen("run-"));
        TORIRS_ERR(
            "torirs4: an earlier run did not end well: %.*s (%s); see %s\n",
            (int)strcspn(dead->crash, "\n"),
            dead->crash[0] ? dead->crash : "it was killed",
            dead->state,
            kept);
        to = fopen(kept, "w");
        if( to )
        {
            fprintf(
                to,
                "%s\n%s\n%s",
                dead->client,
                dead->state,
                dead->crash[0] ? dead->crash : "killed\n");
            fclose(to);
        }
        /* One a start: the others keep their file here. */
        if( report_to && ToriTelemetry_Master() && !run->post )
            send_report(run, report_to, name, dead, (long long)about.st_mtime);
    }
    unlink(path);
    ToriMem_Free(ToriMem_Process(), dead);
}

/* The system lets go of a lock with the process that had it. */
static void
find_crashed_runs(
    struct CrashReport* run,
    char const* report_to)
{
    DIR* const directory = opendir(run->directory);
    struct dirent const* entry;

    while( directory && (entry = readdir(directory)) )
    {
        char path[768];
        int file;

        if( strncmp(entry->d_name, "run-", 4) != 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", run->directory, entry->d_name);
        file = open(path, O_RDWR);
        if( file < 0 )
            continue;
        if( flock(file, LOCK_EX | LOCK_NB) == 0 )
            handle_crashed_run(run, report_to, path, entry->d_name, file);
        close(file);
    }
    if( directory )
        closedir(directory);
}

/* ---- this one ---- */

/* Every directory of it. */
static bool
make_directory(char const* directory)
{
    char path[512];

    snprintf(path, sizeof(path), "%s", directory);
    for( char* at = path + 1; *at; at++ )
        if( *at == '/' )
        {
            *at = '\0';
            (void)mkdir(path, 0755);
            *at = '/';
        }
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

static bool
open_file(struct CrashReport* run)
{
    snprintf(
        run->path,
        sizeof(run->path),
        "%s/run-%lld-%d.txt",
        run->directory,
        (long long)time(NULL),
        (int)getpid());
    run->file = open(run->path, O_RDWR | O_CREAT | O_EXCL, 0644);
    if( run->file < 0 || flock(run->file, LOCK_EX | LOCK_NB) != 0 ||
        ftruncate(run->file, sizeof(*run->record)) != 0 )
        return false;
    run->record =
        mmap(NULL, sizeof(*run->record), PROT_READ | PROT_WRITE, MAP_SHARED, run->file, 0);
    return run->record != MAP_FAILED;
}

struct CrashReport*
CrashReport_Begin(
    char const* directory,
    char const* report_to)
{
    struct CrashReport* run;

    if( !directory )
        return NULL;
    run = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*run));
    assert(run);
    run->directory = directory;
    run->file = -1;
    if( make_directory(directory) )
        find_crashed_runs(run, report_to);
    if( !open_file(run) )
    {
        TORIRS_ERR("torirs4: %s: nothing can be written: a crash leaves no report\n", directory);
        if( run->file >= 0 )
            close(run->file);
        HttpPost_Free(run->post);
        ToriMem_Free(ToriMem_Process(), run);
        return NULL;
    }
    snprintf(
        run->record->client,
        sizeof(run->record->client),
        "torirs4, pid %d, built %s %s, begun %lld",
        (int)getpid(),
        __DATE__,
        __TIME__,
        (long long)time(NULL));
    CrashReport_SetStatus(run, "at its start");
    install_signal_handlers(run);
    return run;
}

void
CrashReport_SetStatus(
    struct CrashReport* run,
    char const* state)
{
    assert(state);
    if( run )
        snprintf(run->record->state, sizeof(run->record->state), "%s", state);
}

void
CrashReport_SendPending(struct CrashReport* run)
{
    if( !run || !run->post || !HttpPost_Step(run->post) )
        return;
    if( HttpPost_GetReply(run->post)[0] )
        TORIRS_REPORT(
            "torirs4: the report of that run was sent: %.*s\n",
            (int)strcspn(HttpPost_GetReply(run->post), "\r\n"),
            HttpPost_GetReply(run->post));
    HttpPost_Free(run->post);
    run->post = NULL;
}

void
CrashReport_End(struct CrashReport* run)
{
    stack_t const none = { .ss_flags = SS_DISABLE, .ss_size = STACK_BYTES };

    if( !run )
        return;
    for( size_t i = 0; i < SIGNALS; i++ )
        sigaction(k_signals[i], &g_before[i], NULL);
    (void)sigaltstack(&none, NULL);
    munmap(run->record, sizeof(*run->record));
    unlink(run->path);
    close(run->file);
    HttpPost_Free(run->post);
    ToriMem_Free(ToriMem_Process(), run->stack);
    ToriMem_Free(ToriMem_Process(), run);
}
