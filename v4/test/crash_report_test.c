/* What is left of a run that dies (platform/crash_report.c): runs that are made to, one after the
 * other, and what the next one finds, says and sends, to a server of this file's own. */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/crash_report.h"
#include "platform/platform_window.h"
#include "telemetry/telemetry.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/wait.h>

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(is, ...)                                                                             \
    do                                                                                             \
    {                                                                                              \
        bool const holds = (is);                                                                   \
        printf(holds ? "ok   " : "FAIL ");                                                         \
        printf(__VA_ARGS__);                                                                       \
        printf("\n");                                                                              \
        if( !holds )                                                                               \
            exit(1);                                                                               \
    } while( 0 )

static char g_dir[512];

static void
begin_process(void)
{
    static bool begun; /* a child of one that has */

    if( begun )
        return;
    begun = true;
    CrashReport_CaptureStderr();
    ToriTelemetry_Init();
    ToriMem_Init();
    ToriMem_InstallAll();
}

/* ---- ways to die ---- */

__attribute__((noinline)) void
dies_of_an_abort(void)
{
    fprintf(stderr, "message_game: somebody says a word\nfatal: the reason\n");
    fflush(stderr);
    abort();
}

__attribute__((noinline)) void
dies_of_a_fault(void)
{
    *(int volatile*)8 = 1;
}

/* The stack is too small for its own signal. */
__attribute__((noinline)) int
dies_of_depth(int volatile* deeper)
{
    int volatile here[256];

    here[0] = *deeper + 1;
    return (here[0] < 0 ? 0 : dies_of_depth(here)) + here[0];
}

static void
runs_out_of_stack(void)
{
    int volatile zero = 0;

    (void)dies_of_depth(&zero);
}

static void
is_killed(void)
{
    raise(SIGKILL);
}

static void
ends_well(void)
{}

/* A run in a process of its own. Returns the signal that ended it. */
static int
run(void (*what)(void))
{
    int status = 0;
    pid_t child;

    fflush(stdout);
    child = fork();
    if( child == 0 )
    {
        struct CrashReport* last;

        begin_process();
        last = CrashReport_Begin(g_dir, NULL);
        CrashReport_SetStatus(last, "in the game, at a place");
        fprintf(stderr, "a frame before\n");
        CrashReport_FlushStderr();
        what();
        CrashReport_End(last);
        _exit(0);
    }
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

/* ---- what is found ---- */

static int
count_of(char const* begin)
{
    DIR* const directory = opendir(g_dir);
    struct dirent const* entry;
    int count = 0;

    while( directory && (entry = readdir(directory)) )
        count += strncmp(entry->d_name, begin, strlen(begin)) == 0;
    if( directory )
        closedir(directory);
    return count;
}

/* The one that was kept, which goes. */
static char const*
take_kept(void)
{
    static char text[16384];
    DIR* const directory = opendir(g_dir);
    struct dirent const* entry;

    text[0] = '\0';
    while( (entry = readdir(directory)) )
    {
        char path[1024];
        FILE* file;

        if( strncmp(entry->d_name, "died-", 5) != 0 )
            continue;
        snprintf(path, sizeof(path), "%s/%s", g_dir, entry->d_name);
        file = fopen(path, "r");
        CHECK(file, "%s is there", entry->d_name);
        text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
        fclose(file);
        unlink(path);
    }
    closedir(directory);
    return text;
}

static void
check_death(
    void (*what)(void),
    int by,
    char const* reason,
    char const* place,
    char const* name)
{
    char const* kept;
    int const signal_number = run(what);

    CHECK(
        signal_number == by || (by == SIGSEGV && signal_number == SIGBUS),
        "%s: the system sees its signal, %d",
        name,
        signal_number);
    CHECK(count_of("run-") == 1 && count_of("died-") == 0, "its file is there");
    CHECK(
        run(ends_well) == 0 && count_of("run-") == 0,
        "the next run takes it, and leaves none of its own");
    kept = take_kept();
    CHECK(strstr(kept, reason), "why: %s", reason);
    CHECK(strstr(kept, "in the game, at a place"), "what it was doing");
    if( place && !strstr(kept, place) )
        printf("%s\n", kept);
    CHECK(!place || strstr(kept, place), "where: %s", place ? place : "nobody knows");
    CHECK(
        !strstr(kept, "a frame before") && !strstr(kept, "message_game"),
        "nothing of before, and nothing of the chat");
}

/* ---- the server ---- */

static void
test_sent(void)
{
    static char got[32768];
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t size = sizeof(at);
    int const listens = socket(AF_INET, SOCK_STREAM, 0);
    char address[128];
    struct CrashReport* last;
    size_t count = 0;
    int client = -1;
    bool answered = false;

    CHECK(
        bind(listens, (struct sockaddr*)&at, sizeof(at)) == 0 && listen(listens, 1) == 0,
        "a server");
    getsockname(listens, (struct sockaddr*)&at, &size);
    fcntl(listens, F_SETFL, O_NONBLOCK);
    snprintf(address, sizeof(address), "http://127.0.0.1:%d/telemetry", ntohs(at.sin_port));

    CHECK(run(dies_of_an_abort) == SIGABRT, "a run dies");
    last = CrashReport_Begin(g_dir, address);
    for( int i = 0; i < 2000; i++ )
    {
        ssize_t n;

        CrashReport_SendPending(last);
        if( client < 0 && (client = accept(listens, NULL, NULL)) >= 0 )
            fcntl(client, F_SETFL, O_NONBLOCK);
        if( client >= 0 && (n = read(client, got + count, sizeof(got) - 1 - count)) > 0 )
            count += (size_t)n;
        if( !answered && count > 4 && strcmp(got + count - 4, "}}]}") == 0 )
            i = 0;
        if( !answered && strstr(got, "\"}}]}}") )
        {
            static char const k_ok[] = "HTTP/1.1 204 No Content\r\n\r\n";

            answered = write(client, k_ok, sizeof(k_ok) - 1) > 0;
            i = 1900;
        }
        PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
    }
    CHECK(
        strncmp(got, "POST /telemetry HTTP/1.1\r\n", 26) == 0,
        "the next one sends it to the server that it was given");
    CHECK(
        strstr(got, "\"reason\":\"previous_unclean\"") && strstr(got, "\"k\":\"native_death\""),
        "as the browser's page does");
    CHECK(
        strstr(got, "fatal: the reason") && strstr(got, "in the game, at a place"),
        "with the reason and what it did");
    CHECK(!strstr(got, "somebody says a word"), "and nothing of the chat");
    if( getenv("KEEP_REPORT") )
    {
        FILE* const file = fopen(getenv("KEEP_REPORT"), "w");

        fprintf(file, "%s\n", strstr(got, "\r\n\r\n") + 4);
        fclose(file);
    }
    CrashReport_End(last);
    close(client);
    (void)take_kept();

    /* Telemetry is off. */
    CHECK(run(dies_of_an_abort) == SIGABRT, "another one dies");
    ToriTelemetry_SetMaster(0);
    last = CrashReport_Begin(g_dir, address);
    for( int i = 0; i < 100; i++ )
    {
        CrashReport_SendPending(last);
        PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
    }
    CHECK(accept(listens, NULL, NULL) < 0, "without telemetry it is sent to nobody");
    CrashReport_End(last);
    close(listens);
    (void)take_kept();
}

int
main(void)
{
    snprintf(g_dir, sizeof(g_dir), "%s/v4_crash_report_%d/deep", getenv("TMPDIR"), (int)getpid());
    check_death(dies_of_an_abort, SIGABRT, "fatal: the reason", "dies_of_an_abort", "an abort");
    check_death(dies_of_a_fault, SIGSEGV, " at 0x8", "dies_of_a_fault", "a fault");
    check_death(runs_out_of_stack, SIGSEGV, "signal ", "dies_of_depth", "no stack left");
    check_death(is_killed, SIGKILL, "killed", NULL, "a kill");
    begin_process();
    if( ToriTelemetry_Compiled() )
        test_sent();
    else
        printf("     a build without telemetry sends nothing\n");
    CHECK(count_of("") == 2, "nothing is left"); /* . and .. */
    rmdir(g_dir);
    *strrchr(g_dir, '/') = '\0';
    rmdir(g_dir);
    ToriMem_PagePoolRelease();
    ToriMem_Shutdown();
    printf("crash_report: PASS\n");
    return 0;
}
