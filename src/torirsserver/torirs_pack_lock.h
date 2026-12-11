#ifndef TORIRS_PACK_LOCK_H
#define TORIRS_PACK_LOCK_H

/*
 * `<dir>/.pack.lock`: the build lock of a pack directory, shared by the server
 * that reads one and the build that writes one; and the staged replacement of
 * a whole cache directory under it (docs/PACK_REVCONFIG.md, "Replacing a
 * cache").
 *
 * A build holds it EXCLUSIVE while it changes what the directory holds; a
 * reader holds it SHARED for as long as it reads, so it never sees a build
 * half done. It is an advisory whole-file lock (flock on POSIX, LockFileEx on
 * Windows) on one byte of a file inside the directory.
 *
 * Because the file is INSIDE the directory, replacing the directory replaces
 * the lock file too. So every take (shared or exclusive) checks, once it holds
 * the lock, that the file it locked is still the one at `<dir>/.pack.lock`
 * (same device and inode), and starts again when it is not: a reader that
 * waited on a cache a build has since replaced ends up holding the NEW
 * cache's lock, never the old one's. A holder therefore pins exactly the
 * directory the path names while it holds it.
 *
 * Who takes it:
 *   - the server, shared: today's server pack (torirs_server_boot.c,
 *     torirs_server_servpack.c), the script pack (torirs_server_scripts.c),
 *     and in the server-cache mode (TORIRSSERVER_SERVER_CACHE) the server
 *     cache, then the client cache, at boot and at every reload
 *     (torirs_server_boot.c, torirs_server_servcache_reload.c);
 *   - torirspack, exclusive, on every output directory it replaces
 *     (torirspack_main.c), for the swap only.
 * cachepack (cp_incremental.c) and sscompile (ssc_build.c) take the same lock
 * exclusive through their own copies of the same few lines and write in
 * place; they never replace a directory.
 *
 * Lock order: a process that holds two takes the server cache's before the
 * client cache's, readers and builds alike, so a boot and a build never wait
 * on each other in a circle.
 *
 * libc and the platform's file locking only: the server and torirspack both
 * link it, so it must not reach into either.
 */

#include <stddef.h>

/**
 * Hold `<pack_dir>/.pack.lock` shared while a pack is read, so a build (which
 * holds it exclusive while it changes the directory) is never seen half-done.
 * When a build holds it, says so on stderr (naming the directory) and waits.
 * Returns a handle for ToriRSServer_PackUnlock; a pack directory with no lock
 * file (an old pack, a read-only copy) is read unlocked (-1).
 */
long
ToriRSServer_PackLockShared(const char* pack_dir);

/**
 * ToriRSServer_PackLockShared, giving up after `wait_ms` milliseconds: then
 * -1 with `*out_timed_out` set (said on stderr). -1 without it is a directory
 * with no lock file, as above. For a reload, which waits at a tick boundary
 * and must not hang the world behind a build.
 */
long
ToriRSServer_PackLockSharedWithin(
    const char* pack_dir,
    int wait_ms,
    int* out_timed_out);

/**
 * Hold `<dir>/.pack.lock` exclusive, creating the lock file when there is
 * none. When a reader or another build holds it, says so on stderr (prefixed
 * `who`, naming the directory) and waits. Returns a handle for
 * ToriRSServer_PackUnlock, or -1 when the lock file cannot be created or
 * locked (the directory is missing or read-only): the caller must not write
 * then.
 */
long
ToriRSServer_PackLockExclusive(
    const char* dir,
    const char* who);

/** Release a handle from any of them; -1 (no lock was taken) is accepted. */
void
ToriRSServer_PackUnlock(long handle);

/* ------------------------------------------------------------------ */
/* Replacing a pack directory whole                                    */
/* ------------------------------------------------------------------ */

/**
 * One output directory being rebuilt: the build writes `staged`, a sibling of
 * `target` named `.<target name>.pack-tmp.<pid>`, while holding its lock
 * exclusive (so a later build can tell a live staging directory from one an
 * interrupted build left). ToriRSServer_PackStageCommit swaps it into place.
 *
 * On Windows a directory cannot be renamed while any file in it is open (the
 * locks themselves are open files, and a running server keeps the client
 * cache open), so there `staged` is `target` itself, written in place under
 * its exclusive lock, and a target that already holds a cache is refused by
 * the writer as before.
 */
struct ToriRSServerPackStage
{
    char target[1024];
    char staged[1700];
    /** The staged directory's own `.pack.lock`, held exclusive. */
    long lock;
    /** 1 when `staged` is `target` (Windows). */
    int in_place;
};

/**
 * Prepare `stage` for `target`: remove what interrupted builds left beside
 * it (staging directories whose lock no live build holds, each named on
 * stderr), make the staging directory and take its lock. 1, or 0 after saying
 * why (nothing is left behind).
 */
int
ToriRSServer_PackStageBegin(
    struct ToriRSServerPackStage* stage,
    const char* target,
    const char* who);

/**
 * Swap every staged directory into place, all or none visible to a reader
 * that takes the locks:
 *   1. flush every file of every staged directory to disk;
 *   2. take each target's lock exclusive, in the order given (the server
 *      cache before the client cache: the order readers take them), making
 *      the target first when it does not exist;
 *   3. exchange each staged directory with its target -- one atomic
 *      renameat2(RENAME_EXCHANGE) on Linux, renamex_np(RENAME_SWAP) on macOS;
 *      where the filesystem has neither, the target is renamed aside and the
 *      staged directory renamed in, and back again if that second rename
 *      fails;
 *   4. release every lock (the new caches' own, held since Begin, and the old
 *      ones'), then delete the old caches, which now sit at the staging
 *      names. A reader that held an old cache's files open keeps reading
 *      them: POSIX keeps an open file alive past its unlink.
 * Returns 1, or 0 with `why` when a target could not be locked or swapped:
 * the targets already swapped are swapped back while the locks are still
 * held, so every target holds what it held before, and every staged
 * directory is removed.
 *
 * What it cannot cover: a process killed between two renames. With an
 * atomic exchange each target is always a whole cache, but the client and
 * server caches of one build are two exchanges; a kill between them leaves
 * a pair from two builds, which every boot refuses by its stamp check until
 * the next build replaces both. With the two-rename fallback a kill between
 * the two renames of one target leaves no directory at the target at all
 * (the old one is still beside it, at its staging name).
 */
int
ToriRSServer_PackStageCommit(
    struct ToriRSServerPackStage* stages,
    int count,
    const char* who,
    char* why,
    size_t why_cap);

/** A failed build: remove the staged directory and release its lock. The
 *  target is untouched. Accepts a stage that never began. */
void
ToriRSServer_PackStageAbort(struct ToriRSServerPackStage* stage);

/**
 * Remove what interrupted builds of `target` left beside it: every
 * `.<name>.pack-tmp.*` sibling whose lock can be taken at once and whose
 * builder (the pid in the name) is gone. Returns how many were removed.
 */
int
ToriRSServer_PackStageCleanStale(
    const char* target,
    const char* who);

/** `rm -rf path`: 1 when nothing is left. */
int
ToriRSServer_PackRemoveTree(const char* path);

#endif
