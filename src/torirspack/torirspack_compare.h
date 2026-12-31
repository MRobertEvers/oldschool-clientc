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
 *   (a) the client section: the record splits by its `u32 client_length`
 *       trailer alone, that length is today's body length, and the section is
 *       today's client body byte for byte (a record today holds no body for
 *       has no client section, client_length 0, and is counted apart);
 *   (b) the server section: the bytes between the client section and the
 *       trailer decode, to the last byte, to the same fields with the same
 *       values as today's band (or are empty when today has no band);
 *   (c) the `[default]`: file 0x00FFFFFF against today's group 192;
 *   (d) the client-id set: `client_ids` against today's group 193;
 *   (e) the server-only name tables against today's groups 128 + n.
 *
 * `content` is the tree both were built from: its `fields/<type>.ini` are the
 * registers today's bands are decoded with. The new cache's sections are
 * decoded with the registers it carries (its `fields` group), which must say
 * what the tree's do: the gate proves the cache describes itself.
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

/*
 * The scripts gate: a server cache's scripts against the script.dat /
 * script.idx (and script.dbg) of the sscompile output it was packed from,
 * read without the layout: the `scripts` group says the count, the compiler
 * version and which index holds the scripts.
 *
 *   - the same id count (script.idx's entry count against `scripts` file 0)
 *     and the same compiler version (script.dat's header);
 *   - every id: a script in script.idx is a group of the scripts index, one
 *     file, byte for byte the body script.dat holds, and the group's name
 *     hash is the hash of the name the body begins with; an empty slot has no
 *     group;
 *   - script.dbg against `scripts` file 1 (both absent is agreement).
 *
 * Prints the counts and one example per kind of difference. 1 when nothing
 * differs.
 */
int
TorirsPack_CompareScripts(
    const char* script_dir,
    const char* cache_dir,
    FILE* out);

#endif
