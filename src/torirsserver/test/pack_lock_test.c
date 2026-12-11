/*
 * The build lock, `<dir>/.pack.lock` (torirs_pack_lock.h), between processes:
 * the server's shared hold and a build's exclusive one exclude each other,
 * each side that has to wait says so and then waits, and two readers do not
 * wait for each other.
 *
 *   make -C src PLATFORM_OBJ_BASE=<objdir> test-pack-lock
 *
 * POSIX (fork, pipes). Each case runs a holder in a child that signals once it
 * holds the lock and releases it HOLD_MS later; the parent's own take is
 * timed and its stderr captured.
 */
#include "torirsserver/torirs_pack_lock.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum
{
    HOLD_MS = 1200,
    /* A take that waited for the holder took at least this long. */
    WAITED_MS = 800,
    /* A take that did not wait took less. */
    PROMPT_MS = 300,
};

static int g_failures;

static void
check(
    int ok,
    const char* what)
{
    printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
    if( !ok )
        g_failures++;
}

static double
now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* A child that takes the lock (`exclusive` or shared), writes one byte to
 * `ready` once it holds it, holds it HOLD_MS and exits. */
static pid_t
holder_start(
    const char* dir,
    int exclusive)
{
    int fds[2];
    pid_t pid;
    char byte;

    if( pipe(fds) != 0 )
        abort();
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        long handle;

        close(fds[0]);
        handle = exclusive ? ToriRSServer_PackLockExclusive(dir, "holder")
                           : ToriRSServer_PackLockShared(dir);
        if( handle < 0 )
            _exit(3);
        if( write(fds[1], "x", 1) != 1 )
            _exit(4);
        usleep(HOLD_MS * 1000);
        ToriRSServer_PackUnlock(handle);
        _exit(0);
    }
    close(fds[1]);
    if( read(fds[0], &byte, 1) != 1 )
    {
        fprintf(stderr, "pack_lock_test: the holder never took the lock\n");
        exit(1);
    }
    close(fds[0]);
    return pid;
}

static void
holder_wait(pid_t pid)
{
    int status = 0;

    waitpid(pid, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the holder took and released the lock");
}

/* Take the lock in this process with stderr into `log`; the time it took, in
 * ms. `*handle` gets the handle. */
static double
timed_take(
    const char* dir,
    int exclusive,
    const char* log,
    long* handle)
{
    int saved = dup(2);
    FILE* f = fopen(log, "w");
    double t0;
    double t1;

    assert(saved >= 0);
    assert(f);
    fflush(stderr);
    dup2(fileno(f), 2);
    t0 = now_ms();
    *handle = exclusive ? ToriRSServer_PackLockExclusive(dir, "torirspack")
                        : ToriRSServer_PackLockShared(dir);
    t1 = now_ms();
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    fclose(f);
    return t1 - t0;
}

static int
log_says(
    const char* log,
    const char* needle)
{
    char text[4096];
    FILE* f = fopen(log, "r");
    size_t n;

    assert(f);
    n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    return strstr(text, needle) != NULL;
}

int
main(int argc, char** argv)
{
    char dir[512];
    char log[600];
    char path[600];
    struct stat info;
    long handle;
    double ms;
    pid_t pid;

    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(dir, sizeof(dir), "%s/pack_lock_test.%d",
             getenv("TMPDIR") && getenv("TMPDIR")[0] ? getenv("TMPDIR") : "/tmp", (int)getpid());
    if( mkdir(dir, 0755) != 0 )
    {
        fprintf(stderr, "pack_lock_test: cannot make %s: %s\n", dir, strerror(errno));
        return 2;
    }
    snprintf(log, sizeof(log), "%s/take.log", dir);
    snprintf(path, sizeof(path), "%s/.pack.lock", dir);

    printf("a directory with no lock file\n");
    ms = timed_take(dir, 0, log, &handle);
    check(handle == -1, "shared answers -1: read unlocked, as an old pack is");
    check(stat(path, &info) != 0, "and creates no lock file");

    printf("a build's exclusive lock\n");
    handle = ToriRSServer_PackLockExclusive(dir, "torirspack");
    check(handle >= 0, "is taken, creating the lock file");
    check(stat(path, &info) == 0, "the lock file is there");
    ToriRSServer_PackUnlock(handle);
    ToriRSServer_PackUnlock(-1);
    check(1, "unlocking -1 is a no-op");

    printf("a server boots while a build writes\n");
    pid = holder_start(dir, 1);
    ms = timed_take(dir, 0, log, &handle);
    check(handle >= 0, "the server's shared lock is taken");
    check(ms >= WAITED_MS, "after waiting for the build");
    check(log_says(log, "is held by a build writing that directory; waiting"),
          "and it said so first");
    printf("        waited %.0f ms\n", ms);
    ToriRSServer_PackUnlock(handle);
    holder_wait(pid);

    printf("a build starts while a server reads\n");
    pid = holder_start(dir, 0);
    ms = timed_take(dir, 1, log, &handle);
    check(handle >= 0, "the build's exclusive lock is taken");
    check(ms >= WAITED_MS, "after waiting for the server");
    check(log_says(log, "torirspack: ") && log_says(log, "is held by a server reading that "
                                                         "directory, or another build writing "
                                                         "it; waiting"),
          "and it said so first");
    printf("        waited %.0f ms\n", ms);
    ToriRSServer_PackUnlock(handle);
    holder_wait(pid);

    printf("two builds\n");
    pid = holder_start(dir, 1);
    ms = timed_take(dir, 1, log, &handle);
    check(handle >= 0 && ms >= WAITED_MS, "the second waits for the first");
    ToriRSServer_PackUnlock(handle);
    holder_wait(pid);

    printf("two servers\n");
    pid = holder_start(dir, 0);
    ms = timed_take(dir, 0, log, &handle);
    check(handle >= 0 && ms < PROMPT_MS, "the second reads at once");
    check(!log_says(log, "waiting"), "and says nothing");
    ToriRSServer_PackUnlock(handle);
    holder_wait(pid);

    printf("a directory that does not exist\n");
    {
        char missing[600];

        snprintf(missing, sizeof(missing), "%s/missing", dir);
        handle = ToriRSServer_PackLockExclusive(missing, "torirspack");
        check(handle == -1, "a build cannot lock it (-1: it must not write)");
    }

    unlink(log);
    unlink(path);
    rmdir(dir);
    printf("pack_lock_test: %s\n", g_failures ? "FAIL" : "PASS");
    return g_failures ? 1 : 0;
}
