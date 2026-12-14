#ifndef TORIRSPACK_DEVSTORE_H
#define TORIRSPACK_DEVSTORE_H

/*
 * torirspack's development-store commands (src/devstore/devstore.h):
 *
 *   torirspack gen-import --session <S> --pair <dir> --cache-base <dir>
 *                         [--server-base <dir>]
 *       a packed pair (<dir>/client, <dir>/server) as the session's next
 *       generation over the bases; prints the generation's number.
 *   torirspack materialize --session <S> --generation <n> --out <dir>
 *       the generation's packed pair into <dir>/client and <dir>/server
 *       (which must hold no cache): byte for byte what a from-nothing exact
 *       build of the same content writes.
 *   torirspack materialize-half --half <generation half dir> --out <dir>
 *       one half.
 *   torirspack tools-stamp <stamp> <list file>
 *   torirspack tools-check [<stamp>]
 *       the session tools' freshness without make (torirspack_devstore.c).
 */

#include <stddef.h>

/** 1 when argv[1] is one of the commands above. */
int TorirsPack_DevStoreIsCommand(const char* command);

/** 0 when the tools stamp `stamp` holds (every source as built), 1 stale,
 *  2 no stamp; the reason (or the count) in `why`. */
int TorirsPack_ToolsFresh(const char* stamp, char* why, size_t why_size);

/** Runs it; returns the exit status. */
int TorirsPack_DevStoreCommand(int argc, char** argv);

#endif
