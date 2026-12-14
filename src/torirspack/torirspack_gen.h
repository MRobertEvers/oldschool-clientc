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

/** 1 when the service's request in flight was cancelled: the build asks it
 *  last before it publishes a generation, and publishes nothing then. */
int TorirsPack_GenCancelled(void);

#endif
