#ifndef TORIRSPACK_COMPARE_H
#define TORIRSPACK_COMPARE_H

/*
 * The phase 5 gate (docs/PACK_REVCONFIG.md): a server cache written by
 * torirspack against today's server pack built from the same tree
 * (`cachepack pack --src <tree> --server-only --server-out <dir>`), read
 * through the two formats' own readers: rscache_serverpack.h and
 * rscache_band.h for today's, torirspack_server.h's for the new one.
 *
 * For every config type cachepack encodes, every record either holds:
 *
 *   (a) the client section: the new record starts with today's client body
 *       byte for byte (a record today holds no body for starts with the empty
 *       section, a single 0, and is counted apart);
 *   (b) the server section: what follows decodes, to the last byte, to the
 *       same fields with the same values as today's band (or to nothing when
 *       today has no band);
 *   (c) the `[default]`: file 0x00FFFFFF against today's group 192;
 *   (d) the client-id set: `client_ids` against today's group 193;
 *   (e) the server-only name tables against today's groups 128 + n.
 *
 * `content` is the tree both were built from: its `fields/<type>.ini` are the
 * registers both sections are decoded with.
 */

#include <stdio.h>

/** Prints a table per type and one example per difference to `out`. 1 when
 *  nothing differs. */
int
TorirsPack_CompareServer(
    const char* old_pack_dir,
    const char* new_cache_dir,
    const char* content,
    FILE* out);

#endif
