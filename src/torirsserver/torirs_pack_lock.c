/*
 * `<dir>/.pack.lock` and the staged replacement of a pack directory: see
 * torirs_pack_lock.h. Moved here from torirs_server_packcheck.c so torirspack
 * can take the same lock without linking the server.
 */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "torirs_pack_lock.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#if defined(__APPLE__)
#include <stdio.h> /* renamex_np */
#endif
#endif

#ifdef _WIN32
/* Lock byte 0 of `handle`: first without waiting, then, after saying so,
 * waiting. 1 when held. A directory cannot be renamed on Windows while this
 * handle is open, so the file locked is always the one at the path. */
static int
lock_wait(
    HANDLE handle,
    DWORD mode,
    const char* path,
    const char* who,
    const char* holder)
{
    OVERLAPPED overlapped;

    memset(&overlapped, 0, sizeof(overlapped));
    if( LockFileEx(handle, mode | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped) )
        return 1;
    if( GetLastError() != ERROR_LOCK_VIOLATION && GetLastError() != ERROR_IO_PENDING )
        return 0;
    fprintf(stderr, "%s: %s is held by %s; waiting for it to be released\n", who, path, holder);
    memset(&overlapped, 0, sizeof(overlapped));
    return LockFileEx(handle, mode, 0, 1, 0, &overlapped) ? 1 : 0;
}
#else
static double
now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* flock `fd`: first without waiting, then, after saying so (once per take:
 * `*said`), waiting -- for ever when `wait_ms` < 0, else until then. 1 when
 * held, 0 on an error, -1 when it gave up. */
static int
lock_wait(
    int fd,
    int mode,
    const char* path,
    const char* who,
    const char* holder,
    int wait_ms,
    int* said)
{
    double deadline = wait_ms >= 0 ? now_ms() + wait_ms : 0;

    while( flock(fd, mode | LOCK_NB) != 0 )
    {
        if( errno == EINTR )
            continue;
        if( errno != EWOULDBLOCK && errno != EAGAIN )
            return 0;
        if( !*said )
        {
            fprintf(stderr, "%s: %s is held by %s; waiting for it to be released\n", who, path,
                    holder);
            *said = 1;
        }
        if( wait_ms < 0 )
        {
            while( flock(fd, mode) != 0 )
            {
                if( errno != EINTR )
                    return 0;
            }
            return 1;
        }
        if( now_ms() >= deadline )
            return -1;
        {
            struct timespec pause = { 0, 20 * 1000 * 1000 };

            nanosleep(&pause, NULL);
        }
    }
    return 1;
}

/* The file `fd` locked is still the one at `path`: a build may have replaced
 * the directory while the take waited (torirs_pack_lock.h). */
static int
lock_is_current(
    int fd,
    const char* path)
{
    struct stat held;
    struct stat named;

    if( fstat(fd, &held) != 0 || stat(path, &named) != 0 )
        return 0;
    return held.st_dev == named.st_dev && held.st_ino == named.st_ino;
}

/* One take, shared or exclusive, retried until the file locked is the
 * current one. */
static long
lock_take(
    const char* path,
    int exclusive,
    const char* who,
    const char* holder,
    int wait_ms,
    int* out_timed_out)
{
    double deadline = wait_ms >= 0 ? now_ms() + wait_ms : 0;
    int said = 0;

    for( ;; )
    {
        int fd = exclusive ? open(path, O_RDWR | O_CREAT, 0644) : open(path, O_RDONLY);
        int remaining = -1;
        int held;

        if( fd < 0 )
            return -1;
        if( wait_ms >= 0 )
        {
            double left = deadline - now_ms();

            remaining = left > 0 ? (int)left : 0;
        }
        held = lock_wait(fd, exclusive ? LOCK_EX : LOCK_SH, path, who, holder, remaining, &said);
        if( held < 0 )
        {
            close(fd);
            fprintf(stderr, "%s: gave up waiting for %s after %d ms\n", who, path, wait_ms);
            if( out_timed_out )
                *out_timed_out = 1;
            return -1;
        }
        if( held == 0 )
        {
            close(fd);
            return -1;
        }
        if( lock_is_current(fd, path) )
            return fd;
        /* The directory was replaced while this waited: the lock taken is
         * the old cache's. Take the new one's. */
        close(fd);
    }
}
#endif

static const char k_reader_holder[] = "a build writing that directory";
static const char k_writer_holder[] =
    "a server reading that directory, or another build writing it";

long
ToriRSServer_PackLockShared(const char* pack_dir)
{
    return ToriRSServer_PackLockSharedWithin(pack_dir, -1, NULL);
}

long
ToriRSServer_PackLockSharedWithin(
    const char* pack_dir,
    int wait_ms,
    int* out_timed_out)
{
    char path[1200];

    assert(pack_dir);
    if( out_timed_out )
        *out_timed_out = 0;
    snprintf(path, sizeof(path), "%s/.pack.lock", pack_dir);
#ifdef _WIN32
    (void)wait_ms;
    {
        HANDLE handle = CreateFileA(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

        if( handle == INVALID_HANDLE_VALUE )
            return -1;
        if( !lock_wait(handle, 0, path, "torirsserver", k_reader_holder) )
        {
            CloseHandle(handle);
            return -1;
        }
        return (long)(intptr_t)handle;
    }
#else
    return lock_take(path, 0, "torirsserver", k_reader_holder, wait_ms, out_timed_out);
#endif
}

long
ToriRSServer_PackLockExclusive(
    const char* dir,
    const char* who)
{
    char path[1200];

    assert(dir);
    assert(who);
    snprintf(path, sizeof(path), "%s/.pack.lock", dir);
#ifdef _WIN32
    {
        HANDLE handle = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

        if( handle == INVALID_HANDLE_VALUE )
            return -1;
        if( !lock_wait(handle, LOCKFILE_EXCLUSIVE_LOCK, path, who, k_writer_holder) )
        {
            CloseHandle(handle);
            return -1;
        }
        return (long)(intptr_t)handle;
    }
#else
    return lock_take(path, 1, who, k_writer_holder, -1, NULL);
#endif
}

void
ToriRSServer_PackUnlock(long handle)
{
    if( handle < 0 )
        return;
#ifdef _WIN32
    CloseHandle((HANDLE)(intptr_t)handle);
#else
    close((int)handle);
#endif
}

/* ------------------------------------------------------------------ */
/* Replacing a pack directory whole                                    */
/* ------------------------------------------------------------------ */

/* `target` split into its parent ("." when none) and its last name, trailing
 * slashes dropped. 0 when there is no name (`/`, empty). */
static int
path_split(
    const char* target,
    char* parent,
    size_t parent_cap,
    char* name,
    size_t name_cap)
{
    size_t length = strlen(target);
    size_t slash;

    while( length > 1 && (target[length - 1] == '/' || target[length - 1] == '\\') )
        length--;
    slash = length;
    while( slash > 0 && target[slash - 1] != '/' && target[slash - 1] != '\\' )
        slash--;
    if( slash == length )
        return 0;
    snprintf(name, name_cap, "%.*s", (int)(length - slash), target + slash);
    if( slash == 0 )
        snprintf(parent, parent_cap, "%s", ".");
    else if( slash == 1 )
        snprintf(parent, parent_cap, "%s", "/");
    else
        snprintf(parent, parent_cap, "%.*s", (int)(slash - 1), target);
    return strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

#ifndef _WIN32
static int
remove_tree_at(const char* path)
{
    struct stat st;
    DIR* dir;
    struct dirent* entry;
    int ok = 1;

    if( lstat(path, &st) != 0 )
        return errno == ENOENT;
    if( !S_ISDIR(st.st_mode) )
        return unlink(path) == 0;
    dir = opendir(path);
    if( !dir )
        return 0;
    while( (entry = readdir(dir)) )
    {
        char child[2048];

        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 )
            continue;
        snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        ok &= remove_tree_at(child);
    }
    closedir(dir);
    return rmdir(path) == 0 && ok;
}
#endif

int
ToriRSServer_PackRemoveTree(const char* path)
{
    assert(path);
#ifdef _WIN32
    {
        char command[1300];

        snprintf(command, sizeof(command), "rmdir /s /q \"%s\" 2>nul", path);
        return system(command) == 0;
    }
#else
    return remove_tree_at(path);
#endif
}

int
ToriRSServer_PackStageCleanStale(
    const char* target,
    const char* who)
{
#ifdef _WIN32
    (void)target;
    (void)who;
    return 0;
#else
    char parent[1024];
    char name[512];
    char prefix[600];
    size_t prefix_length;
    DIR* dir;
    struct dirent* entry;
    int removed = 0;

    assert(target);
    assert(who);
    if( !path_split(target, parent, sizeof(parent), name, sizeof(name)) )
        return 0;
    snprintf(prefix, sizeof(prefix), ".%s.pack-tmp.", name);
    prefix_length = strlen(prefix);
    dir = opendir(parent);
    if( !dir )
        return 0;
    while( (entry = readdir(dir)) )
    {
        char path[1700];
        char lock_path[1800];
        long pid;
        char* end;
        int fd;
        int stale;

        if( strncmp(entry->d_name, prefix, prefix_length) != 0 )
            continue;
        pid = strtol(entry->d_name + prefix_length, &end, 10);
        snprintf(path, sizeof(path), "%s/%s", parent, entry->d_name);
        snprintf(lock_path, sizeof(lock_path), "%s/.pack.lock", path);
        /* Live: its builder still runs (the pid in the name), or something
         * holds its lock. A pid that names no process and a lock nobody
         * holds: an interrupted build's. */
        if( *end == '\0' && pid > 0 && (kill((pid_t)pid, 0) == 0 || errno != ESRCH) )
            continue;
        fd = open(lock_path, O_RDONLY);
        stale = fd < 0 || flock(fd, LOCK_EX | LOCK_NB) == 0;
        if( stale && ToriRSServer_PackRemoveTree(path) )
        {
            fprintf(stderr, "%s: removed %s, left by an interrupted build of %s\n", who, path,
                    target);
            removed++;
        }
        if( fd >= 0 )
            close(fd);
    }
    closedir(dir);
    return removed;
#endif
}

int
ToriRSServer_PackStageBegin(
    struct ToriRSServerPackStage* stage,
    const char* target,
    const char* who)
{
    char parent[1024];
    char name[512];

    assert(stage);
    assert(target);
    assert(who);
    memset(stage, 0, sizeof(*stage));
    stage->lock = -1;
    snprintf(stage->target, sizeof(stage->target), "%s", target);
    if( !path_split(target, parent, sizeof(parent), name, sizeof(name)) )
    {
        fprintf(stderr, "%s: %s names no directory\n", who, target);
        return 0;
    }
#ifdef _WIN32
    /* In place (torirs_pack_lock.h): the target itself, under its lock. */
    stage->in_place = 1;
    snprintf(stage->staged, sizeof(stage->staged), "%s", target);
    if( !CreateDirectoryA(target, NULL) && GetLastError() != ERROR_ALREADY_EXISTS )
    {
        fprintf(stderr, "%s: cannot create %s\n", who, target);
        return 0;
    }
    stage->lock = ToriRSServer_PackLockExclusive(target, who);
    if( stage->lock < 0 )
    {
        fprintf(stderr, "%s: cannot lock %s/.pack.lock\n", who, target);
        return 0;
    }
    return 1;
#else
    ToriRSServer_PackStageCleanStale(target, who);
    snprintf(stage->staged, sizeof(stage->staged), "%s/.%s.pack-tmp.%ld", parent, name,
             (long)getpid());
    /* Our own pid's: only a build of ours that died without cleaning up, in
     * a process whose pid was reused for this one. */
    ToriRSServer_PackRemoveTree(stage->staged);
    if( mkdir(stage->staged, 0755) != 0 )
    {
        fprintf(stderr, "%s: cannot create %s beside %s: %s\n", who, stage->staged, target,
                strerror(errno));
        return 0;
    }
    stage->lock = ToriRSServer_PackLockExclusive(stage->staged, who);
    if( stage->lock < 0 )
    {
        fprintf(stderr, "%s: cannot lock %s/.pack.lock\n", who, stage->staged);
        ToriRSServer_PackRemoveTree(stage->staged);
        return 0;
    }
    return 1;
#endif
}

void
ToriRSServer_PackStageAbort(struct ToriRSServerPackStage* stage)
{
    if( !stage )
        return;
    if( !stage->in_place && stage->staged[0] )
        ToriRSServer_PackRemoveTree(stage->staged);
    ToriRSServer_PackUnlock(stage->lock);
    stage->lock = -1;
    stage->staged[0] = '\0';
}

#ifndef _WIN32
/* Every regular file of `dir`, and `dir` itself, to disk. */
static void
sync_dir(const char* dir)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;
    int fd;

    if( !handle )
        return;
    while( (entry = readdir(handle)) )
    {
        char path[2048];
        struct stat st;

        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( stat(path, &st) != 0 || !S_ISREG(st.st_mode) )
            continue;
        fd = open(path, O_RDONLY);
        if( fd >= 0 )
        {
            fsync(fd);
            close(fd);
        }
    }
    closedir(handle);
    fd = open(dir, O_RDONLY);
    if( fd >= 0 )
    {
        fsync(fd);
        close(fd);
    }
}

/* Exchange two existing directories in one step: 1, 0 when the system or the
 * filesystem has no such step (the caller falls back), -1 on another error. */
static int
exchange(
    const char* a,
    const char* b)
{
#if defined(__linux__) && defined(SYS_renameat2)
    if( syscall(SYS_renameat2, AT_FDCWD, a, AT_FDCWD, b, 1u << 1 /* RENAME_EXCHANGE */) == 0 )
        return 1;
    return errno == EINVAL || errno == ENOSYS || errno == ENOTSUP ? 0 : -1;
#elif defined(__APPLE__) && defined(RENAME_SWAP)
    if( renamex_np(a, b, RENAME_SWAP) == 0 )
        return 1;
    return errno == EINVAL || errno == ENOTSUP ? 0 : -1;
#else
    (void)a;
    (void)b;
    errno = ENOSYS;
    return 0;
#endif
}

/* Put `staged` at `target` and the old target at `staged`. 1, or 0 with
 * `why`: nothing moved. */
static int
swap_into_place(
    const char* staged,
    const char* target,
    char* why,
    size_t why_cap)
{
    char aside[1800];
    int done = exchange(staged, target);

    if( done > 0 )
        return 1;
    if( done < 0 )
    {
        snprintf(why, why_cap, "cannot exchange %s with %s: %s", staged, target, strerror(errno));
        return 0;
    }
    /* No atomic exchange here: target aside, staged in, the old one to the
     * staging name. Between the first two renames there is no directory at
     * `target` (torirs_pack_lock.h). */
    snprintf(aside, sizeof(aside), "%s.old", staged);
    if( rename(target, aside) != 0 )
    {
        snprintf(why, why_cap, "cannot move %s aside: %s", target, strerror(errno));
        return 0;
    }
    if( rename(staged, target) != 0 )
    {
        snprintf(why, why_cap, "cannot move %s to %s: %s", staged, target, strerror(errno));
        if( rename(aside, target) != 0 )
            fprintf(stderr, "pack: and %s could not be moved back to %s: %s\n", aside, target,
                    strerror(errno));
        return 0;
    }
    if( rename(aside, staged) != 0 )
        ToriRSServer_PackRemoveTree(aside);
    return 1;
}
#endif

int
ToriRSServer_PackStageCommit(
    struct ToriRSServerPackStage* stages,
    int count,
    const char* who,
    char* why,
    size_t why_cap)
{
    assert(stages);
    assert(who);
    assert(why);
    why[0] = '\0';
#ifdef _WIN32
    /* Written in place under its own lock: nothing to swap. */
    for( int i = 0; i < count; i++ )
    {
        ToriRSServer_PackUnlock(stages[i].lock);
        stages[i].lock = -1;
    }
    return 1;
#else
    {
        long target_locks[8];
        int swapped = 0;
        int ok = 1;

        assert(count >= 0);
        assert(count <= 8);
        for( int i = 0; i < count; i++ )
        {
            target_locks[i] = -1;
            sync_dir(stages[i].staged);
        }
        /* The targets' locks, in the order given. */
        for( int i = 0; ok && i < count; i++ )
        {
            if( mkdir(stages[i].target, 0755) != 0 && errno != EEXIST )
            {
                snprintf(why, why_cap, "cannot create %s: %s", stages[i].target, strerror(errno));
                ok = 0;
                break;
            }
            target_locks[i] = ToriRSServer_PackLockExclusive(stages[i].target, who);
            if( target_locks[i] < 0 )
            {
                snprintf(why, why_cap, "cannot lock %s/.pack.lock", stages[i].target);
                ok = 0;
            }
        }
        for( int i = 0; ok && i < count; i++ )
        {
            if( !swap_into_place(stages[i].staged, stages[i].target, why, why_cap) )
            {
                ok = 0;
                break;
            }
            swapped++;
        }
        if( !ok )
        {
            /* All or none: put back what was swapped while every lock is
             * still held, so no reader saw it. */
            for( int i = swapped - 1; i >= 0; i-- )
            {
                char back[512];

                if( !swap_into_place(stages[i].staged, stages[i].target, back, sizeof(back)) )
                    fprintf(stderr, "%s: %s holds the NEW cache and could not be put back (%s)\n",
                            who, stages[i].target, back);
            }
        }
        /* The new caches' locks (taken on the staging directories at Begin;
         * after a swap they are the targets'), then the old ones'. */
        for( int i = count - 1; i >= 0; i-- )
        {
            ToriRSServer_PackUnlock(stages[i].lock);
            stages[i].lock = -1;
            ToriRSServer_PackUnlock(target_locks[i]);
        }
        /* The staging names now hold the old caches (or, after a failure,
         * the unused new ones). */
        for( int i = 0; i < count; i++ )
        {
            ToriRSServer_PackRemoveTree(stages[i].staged);
            stages[i].staged[0] = '\0';
        }
        return ok;
    }
#endif
}
