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
 *
 * Then the staged replacement of whole directories: a build writes a staging
 * sibling and swaps it in, a reader waiting on the old directory's lock ends
 * up holding the new one's, a reader that held old files open keeps reading
 * them, an aborted build leaves the target as it was, and what an interrupted
 * build left is removed by the next.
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


/* A file of `dir` holding `text`. */
static void
put(
    const char* dir,
    const char* name,
    const char* text)
{
    char path[1200];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "w");
    assert(f);
    fputs(text, f);
    fclose(f);
}

static int
holds(
    const char* dir,
    const char* name,
    const char* text)
{
    char path[1200];
    char got[256] = "";
    FILE* f;
    size_t n;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "r");
    if( !f )
        return 0;
    n = fread(got, 1, sizeof(got) - 1, f);
    fclose(f);
    got[n] = '\0';
    return strcmp(got, text) == 0;
}

/* Siblings of `target` named as staging directories. */
static int
staging_count(const char* parent)
{
    char cmd[1400];
    FILE* p;
    int count = 0;

    snprintf(cmd, sizeof(cmd), "ls -a '%s' | grep -c pack-tmp", parent);
    p = popen(cmd, "r");
    assert(p);
    if( fscanf(p, "%d", &count) != 1 )
        count = -1;
    pclose(p);
    return count;
}

/* Build generation `text` of `target`: stage, write, commit. */
static int
replace_with(
    const char* target,
    const char* text)
{
    struct ToriRSServerPackStage stage;
    char why[512];
    int ok;

    memset(&stage, 0, sizeof(stage));
    if( !ToriRSServer_PackStageBegin(&stage, target, "torirspack") )
        return 0;
    put(stage.staged, "data", text);
    ok = ToriRSServer_PackStageCommit(&stage, 1, "torirspack", why, sizeof(why));
    if( !ok )
        printf("        commit refused: %s\n", why);
    return ok;
}

static void
replace_cases(const char* dir)
{
    char target[700];
    char log[700];
    long handle;
    double ms;
    pid_t pid;

    snprintf(target, sizeof(target), "%s/cache", dir);
    snprintf(log, sizeof(log), "%s/replace.log", dir);

    printf("a build into a directory that does not exist yet\n");
    check(replace_with(target, "one"), "is staged and swapped in");
    check(holds(target, "data", "one"), "the target holds it");
    check(staging_count(dir) == 0, "no staging directory is left");

    printf("a build replacing a cache a reader holds open\n");
    {
        char path[800];
        char got[16] = "";
        FILE* open_file;

        snprintf(path, sizeof(path), "%s/data", target);
        open_file = fopen(path, "r");
        assert(open_file);
        check(replace_with(target, "two"), "is swapped in");
        check(holds(target, "data", "two"), "the path holds the new cache");
        check(fread(got, 1, sizeof(got) - 1, open_file) == 3 && strcmp(got, "one") == 0,
              "the reader's open file still reads the old one");
        fclose(open_file);
        check(staging_count(dir) == 0, "the old cache was deleted (no staging name left)");
    }

    printf("a reader that waited out a swap\n");
    {
        /* A build holds the target's lock (as during its swap); this reader
         * waits; the build swaps a new cache in and releases. */
        int ready[2];

        assert(pipe(ready) == 0);
        pid = fork();
        assert(pid >= 0);
        if( pid == 0 )
        {
            /* The swap step as ToriRSServer_PackStageCommit does it: the
             * target's lock held across the renames, released after. */
            char fresh[800];
            char aside[800];
            char lock_path[900];
            long held = ToriRSServer_PackLockExclusive(target, "torirspack");
            char byte = 1;
            FILE* f;

            snprintf(fresh, sizeof(fresh), "%s.fresh", target);
            snprintf(aside, sizeof(aside), "%s.aside", target);
            snprintf(lock_path, sizeof(lock_path), "%s/.pack.lock", fresh);
            if( held < 0 || mkdir(fresh, 0755) != 0 )
                _exit(3);
            f = fopen(lock_path, "w");
            if( !f )
                _exit(3);
            fclose(f);
            put(fresh, "data", "three");
            if( write(ready[1], &byte, 1) != 1 )
                _exit(4);
            usleep(HOLD_MS * 1000);
            if( rename(target, aside) != 0 || rename(fresh, target) != 0 )
                _exit(5);
            ToriRSServer_PackUnlock(held);
            _exit(ToriRSServer_PackRemoveTree(aside) ? 0 : 6);
        }
        {
            char byte;

            close(ready[1]);
            assert(read(ready[0], &byte, 1) == 1);
            close(ready[0]);
        }
        ms = timed_take(target, 0, log, &handle);
        check(handle >= 0 && ms >= WAITED_MS, "the reader waited for the build");
        check(holds(target, "data", "three"), "and reads the new cache");
        {
            struct stat a;
            struct stat b;
            char path[800];

            snprintf(path, sizeof(path), "%s/.pack.lock", target);
            check(fstat((int)handle, &a) == 0 && stat(path, &b) == 0 && a.st_ino == b.st_ino,
                  "holding the NEW cache's lock, not the replaced one's");
        }
        ToriRSServer_PackUnlock(handle);
        holder_wait(pid);
    }

    printf("a failed build\n");
    {
        struct ToriRSServerPackStage stage;

        memset(&stage, 0, sizeof(stage));
        check(ToriRSServer_PackStageBegin(&stage, target, "torirspack"), "began");
        put(stage.staged, "data", "half");
        ToriRSServer_PackStageAbort(&stage);
        check(holds(target, "data", "three"), "the target is as it was");
        check(staging_count(dir) == 0, "the staging directory is gone");
    }

    printf("an interrupted build\n");
    {
        int status = 0;

        pid = fork();
        assert(pid >= 0);
        if( pid == 0 )
        {
            struct ToriRSServerPackStage stage;

            memset(&stage, 0, sizeof(stage));
            if( !ToriRSServer_PackStageBegin(&stage, target, "torirspack") )
                _exit(3);
            put(stage.staged, "data", "killed");
            _exit(0); /* never commits, never aborts: as a kill -9 leaves it */
        }
        waitpid(pid, &status, 0);
        check(staging_count(dir) == 1, "left its staging directory");
        check(holds(target, "data", "three"), "the target is as it was");
        {
            int saved = dup(2);
            FILE* f = fopen(log, "w");
            int ok;

            assert(saved >= 0);
            assert(f);
            fflush(stderr);
            dup2(fileno(f), 2);
            ok = replace_with(target, "four");
            fflush(stderr);
            dup2(saved, 2);
            close(saved);
            fclose(f);
            check(ok, "the next build replaces the cache");
        }
        check(log_says(log, "left by an interrupted build"), "and said it removed the leftover");
        check(staging_count(dir) == 0, "nothing is left beside the target");
        check(holds(target, "data", "four"), "the target holds the next build");
    }
    ToriRSServer_PackRemoveTree(target);
    unlink(log);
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

    replace_cases(dir);

    unlink(log);
    unlink(path);
    rmdir(dir);
    printf("pack_lock_test: %s\n", g_failures ? "FAIL" : "PASS");
    return g_failures ? 1 : 0;
}
