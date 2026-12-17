#ifndef SRC_TORIRSPACK_TORIRSPACK_CLIENTIDS_H
#define SRC_TORIRSPACK_TORIRSPACK_CLIENTIDS_H

/*
 * No server-only id in a client cache (docs/PACK_REVCONFIG.md, "32-bit ids on the server").
 *
 * A name of ours that no table pins is server-only: the build numbers it from
 * its namespace's first server-only id (RSCache_NameIdsLoad's server_base),
 * and no client cache may mention it. Two places a client cache could:
 *
 *   - a config record AT that id (index 2, the namespace's group);
 *   - an id INSIDE a client record body that names a record of a namespace
 *     with server-only names. Today that is the param map (opcode 249) of
 *     obj, npc, loc, struct and inv records: a param KEY (24 bits, so a param
 *     in the band could not even be written there), and a param VALUE whose
 *     param is typed as a record of such a namespace (an enum, a struct, an
 *     npc...), its type read from the client cache's own param records.
 *
 * `torirspack client-ids <client cache dir> <content root> [revision]` runs
 * it; torirsserver-servcache runs it on the cache it builds.
 */

#include <stdint.h>
#include <stdio.h>

struct RSCache;

/** The param map of one client config record of `config_kind` (obj, npc,
 *  loc, struct, inv): up to `capacity` keys, int values (0 for a string or a
 *  long) and kinds (RSCACHE_PARAM_*); the count, or -1 when the record does
 *  not decode or the kind carries no params. */
int
TorirsPack_BodyParams(
    const struct RSCache* profile,
    int config_kind,
    const uint8_t* data,
    int size,
    int32_t* keys,
    int32_t* values,
    uint8_t* kinds,
    int capacity);

/** Check client cache `client_dir` against `content_root`'s name tables.
 *  Every leak is printed to `out`; the number of leaks is returned (0:
 *  clean), -1 when the cache or a table cannot be read. */
int
TorirsPack_ClientIdsCheck(
    const char* client_dir,
    const char* content_root,
    int revision,
    FILE* out);

#endif
