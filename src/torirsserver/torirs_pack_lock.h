#ifndef TORIRS_PACK_LOCK_H
#define TORIRS_PACK_LOCK_H

/*
 * `<dir>/.pack.lock`: the build lock of a pack directory, shared by the server
 * that reads one and the build that writes one.
 *
 * A build holds it EXCLUSIVE for as long as it writes the directory; a reader
 * holds it SHARED for as long as it reads, so it never sees a build half done.
 * It is an advisory whole-file lock (flock on POSIX, LockFileEx on Windows) on
 * one byte of a file that stays in the directory, so the lock is taken on the
 * same inode by everyone who opens the directory.
 *
 * Who takes it:
 *   - the server, shared: today's server pack (torirs_server_boot.c,
 *     torirs_server_servpack.c), the script pack (torirs_server_scripts.c) and
 *     the server cache (TORIRSSERVER_SERVER_CACHE, torirs_server_boot.c and
 *     torirs_server_scripts.c);
 *   - torirspack, exclusive, on every output directory it writes
 *     (torirspack_main.c).
 * cachepack (cp_incremental.c) and sscompile (ssc_build.c) take the same lock
 * exclusive through their own copies of the same few lines: cachepack links
 * nothing from src/, and sscompile predates this module.
 *
 * libc and the platform's file locking only: the server and torirspack both
 * link it, so it must not reach into either.
 */

/**
 * Hold `<pack_dir>/.pack.lock` shared while a pack is read, so a build (which
 * holds it exclusive while it writes) is never seen half-done. When a build
 * holds it, says so on stderr (naming the directory) and waits for the build
 * to finish. Returns a handle for ToriRSServer_PackUnlock; a pack directory
 * with no lock file (an old pack, a read-only copy) is read unlocked (-1).
 */
long
ToriRSServer_PackLockShared(const char* pack_dir);

/**
 * Hold `<dir>/.pack.lock` exclusive while a build writes `dir`, creating the
 * lock file when there is none. When a reader or another build holds it, says
 * so on stderr (prefixed `who`, naming the directory) and waits. Returns a
 * handle for ToriRSServer_PackUnlock, or -1 when the lock file cannot be
 * created or locked (the directory is missing or read-only): the build must
 * not write then.
 */
long
ToriRSServer_PackLockExclusive(
    const char* dir,
    const char* who);

/** Release a handle from either; -1 (no lock was taken) is accepted. */
void
ToriRSServer_PackUnlock(long handle);

#endif
