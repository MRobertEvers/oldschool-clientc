#ifndef TORIRSPACK_GEN_H
#define TORIRSPACK_GEN_H

/*
 * The development store's build (src/devstore/devstore.h): a changed-file
 * list in, a new generation and its delta out.
 *
 *   torirspack gen --repo <root> --content <osrs-content dir> --world <w>
 *                  --session <S> --cache-base <revision cache dir>
 *                  [--sscompile <exe>] [--python <exe>] [--scope scripts]
 *                  [--catch-up] [--from-base] [--changed <path>]...
 *       one build against the session's current generation; prints the
 *       answer block (devstore.h) on stdout, the build's own lines on stderr.
 *   torirspack serve <the same options but the request's> [--floor <n>]
 *       the resident service: request blocks on stdin, answer blocks on
 *       stdout (and nothing else there: the build's lines go to stderr),
 *       until end of input. Checks its own tools first (tools-check): when
 *       they are older than their sources it prints `tools stale: <why>` and
 *       exits 3.
 */

#include "torirspack_submit.h"

int TorirsPack_Gen(int argc, char** argv, TorirsPack_CommandFn command);

int TorirsPack_Serve(int argc, char** argv, TorirsPack_CommandFn command);

/** `torirspack verify <the serve options> [--generation <n>]`: the generation
 *  (default the current one) against the same content built from nothing;
 *  the verdict into gen/<n>/verify (devstore.h). Exit 0 ok, 1 otherwise. */
int TorirsPack_Verify(int argc, char** argv, TorirsPack_CommandFn command);

/** The service's progress: one `line <text>` on its stdout, before the
 *  answer (devstore.h), for the editor server to show while a build runs.
 *  Nothing outside the service. One line; printf's format. */
void TorirsPack_Progress(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

/** The service's kept state (its last build's units, record index,
 *  gathering, memos) into the files beside `state_path` (pack.state) that a
 *  build's state has, as generation `generation`'s: at the service's close.
 *  1, or 0 when nothing is kept or a file did not write. (torirspack_main.c) */
#include <stdint.h>
int TorirsPack_ResidentSnapshot(const char* state_path, uint32_t generation);

/** 1 when the service's request in flight was cancelled: the build asks it
 *  last before it publishes a generation, and publishes nothing then. */
int TorirsPack_GenCancelled(void);

#endif
