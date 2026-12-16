#ifndef CP_UNPACK_H
#define CP_UNPACK_H

#include "cachepack.h"

/*
 * The `_unpack` process (docs/UNPACK.md): LostCity's tools/unpack/config/Unpack.ts.
 *
 *   cachepack unpack <rev> <cache> [<previous cache>] --src <content root>
 *
 * writes the RAW dump of a Jagex cache's config records to
 * `<src>/scripts/_unpack/<rev>/all.<type>` (cp_layout_dump_file): one block per record the
 * cache holds, in id order, each `[name]` followed by exactly the keys the
 * cache states (no `key=default` line, no server key: nothing authored or
 * generated), then a blank line; no header; LF. With a previous cache (the
 * revision this one is introduced over) `all.<type>` holds only the records
 * new in this cache, `all.<type>.merge` the records that changed (`// --------`,
 * the new block, the old block) and `all.<type>.removed` the `id=name` of the
 * records the cache dropped. A file with nothing in it is not written, and a
 * stale one from an earlier run is deleted, so a run always leaves exactly what
 * a first run would. `.unpacked` in the dump's folder records what the dump was made from
 * (tool state, not a record); a run that would compare a cache with itself,
 * mix two dumps in one folder, or dump records a packsources already homes
 * elsewhere is refused before anything is written (cp_unpack.c dump_allowed).
 *
 * Names come from the revision's id table (cp_config_member_index); an id the
 * table lacks takes the cache's gameval name, else `<type>_<id>`, and is added
 * to the table. A revision with no table yet starts from the previous
 * revision's, for the ids the new cache still holds. No name is ever written
 * for an id the cache does not hold. The stored opcode order of every record
 * (cp_order_path) is written beside the table, as the old unpack writes it.
 */

struct CP_UnpackDumpOptions
{
    /** The previous revision's name (its profile, its id table), when
     *  ctx->compare is open; NULL for a full dump. */
    const char* previous_rev;
    /** The previous world's folder (its pack revconfig's, given as
     *  --previous-revconfig): its id tables. With previous_rev. */
    const char* previous_world;
    /** The previous cache's folder (ctx->compare's), with previous_rev. */
    const char* previous_dir;
    /** Replace a dump made from something else (refused otherwise). */
    int redump;
    /** `pack/<rev>/<type>.packsources` files: a record whose `[name]` a file
     *  they list states (other than the dump itself) is left out of the dump. */
    const char* const* organized;
    int organized_count;
};

/** The dump of ctx->cache (and the comparison against ctx->compare when it is
 *  open) for the types `sel` selects. The caller has set the tree's revision
 *  to the unpacked one (cp_tree_rev) and loaded the names. 1 on success. */
int
cp_unpack_dump_run(
    struct CP_Ctx* ctx,
    const struct CP_Selection* sel,
    const struct CP_UnpackDumpOptions* opts);

/** The revision's server-field table, pack/<rev>/<type>.serverfields: one
 *  `key=value` (or `param=<name>,<value>`) line per server field, or NULL when
 *  the revision has none (its dump states each server field `key=default`). */
const struct CP_Lines*
cp_unpack_server_table(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id);

/** `lines` (a record's client keys as the cache states them, every one, in
 *  the decoder's order: what the type's unpack pushes) made the record's dump
 *  block: the server fields from the table added, every field checked stated,
 *  the reading order applied. 0 (said, naming `name`) when a field is left
 *  unstated. cachepack organize writes `_unpack` blocks through this, so they
 *  are the bytes `cachepack unpack` writes. */
int
cp_unpack_dump_block(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const char* name,
    struct CP_Lines* lines);

/*
 * The content layout's paths for a revision's records, from the content root:
 * the one place cachepack composes them (tools/organize_layout.py is the
 * Python twin; both are rscache_treehome.h's, content_layout.py's twin). A
 * home is `scripts/<area or feature folder>/<rev>/<stem>.<type>`
 * (RSCache_TreeHome; its path comes from the resolved table, which the twin
 * writes); a record no home states is in the dump,
 * `scripts/_unpack/<rev>/all.<type>`. An EXISTING file is never found here: it
 * is the file a list names. Each asserts that `out` holds the path.
 */

/** `scripts/_unpack/<rev>/`: the dump's folder (RSCache_TreeUnpackDir). */
void
cp_layout_dump_dir(
    char* out,
    size_t size,
    const char* rev);

/** `scripts/_unpack/<rev>/all.<type>`: the dump of one type. */
void
cp_layout_dump_file(
    char* out,
    size_t size,
    const char* rev,
    const char* type);

/** A home path of the revision taken apart (RSCache_TreeSplit with the
 *  revision as the one world): its area or feature folder (`areas/area_town`
 *  of `scripts/areas/area_town/<rev>/town.inv`) and its file below the
 *  revision's folder (`town.inv`). 1, or 0 for a path that is not a feature's
 *  file of `rev` (the dump included). */
int
cp_layout_home_split(
    const char* home,
    const char* rev,
    char* folder,
    size_t folder_size,
    char* file,
    size_t file_size);

#endif
