#ifndef RSCACHE_NAMEIDS_H
#define RSCACHE_NAMEIDS_H

/*
 * A world's id tables (docs/PACK_REVCONFIG.md, "One id table per world and
 * type"): ONE file per world and namespace, `pack/<world>/<ns>.pack`, beside
 * the world's `<ns>.packsources`, as LostCity keeps `pack/<ns>.pack` for its
 * one world. A line is `id=name` (the id is fixed: a client cache holds the
 * record, or it was pinned so) or `name` alone (server-only: the build
 * numbers it). Comments are lines starting `//`, `#` or `;`, and ` //` after a
 * name ends it. A world's table restates every name the world packs, the
 * revision's included; no table reads another, and nothing walks a folder.
 *
 * Every reader of a table (cachepack, the server's packer and text boot,
 * sscompile, the editor, tools/name_ids.py) takes its ids from this loader,
 * so they agree by construction:
 *
 *   - a pinned line keeps its id;
 *   - every bare line takes RSCACHE_SERVER_ONLY_BAND + n, n counting the
 *     table's bare lines in line order (so a new one goes at the end);
 *   - an inventory of ours states its id, `28672=our_shop`, in the band the
 *     wire carries (RSCACHE_SERVER_ONLY_INV_BAND, below). It is server-only
 *     all the same: `pinned` is 0 and no client cache holds it. A bare inv
 *     line is refused, naming the next free id;
 *   - a name stated twice, or an id pinned twice, is refused naming both
 *     lines: a table that restates another's must state each name once,
 *     with the partner the other gives it;
 *   - a bare loc, npc or obj line is refused: every such record ships in the
 *     client of the world that packs it.
 */

#include <stddef.h>
#include <stdint.h>

/*
 * Where server-only ids start, for every namespace but inv (below).
 *
 * The band is 0x01000000, the first id no 24-bit client field can hold:
 * adding a client-visible record never moves a server-only id, and "can a
 * client see this id" is one comparison.
 */
#define RSCACHE_SERVER_ONLY_BAND 0x01000000u

/*
 * Inventories of ours are the exception: the client is SENT them (a shop's
 * stock is UPDATE_INV_FULL of the shop's inv), and it holds a container it has
 * no record of. So they are numbered where the wire can carry them. Every
 * packet that names an inventory gives it 2 bytes (UPDATE_INV_FULL, _PARTIAL,
 * _STOPTRANSMIT: RSProt), and the client keeps another player's copy of
 * inventory `id` at `id + 32768` (deob client.java:2789, :2950), so an id is
 * 15 bits. Ours are the top eighth of those: 28,672..32,767. Jagex's highest is
 * 1,036 on osrs243.
 *
 * They are stated, not counted: an id the client was sent must not come to
 * mean another shop because a name above it left the table.
 */
#define RSCACHE_SERVER_ONLY_INV_BAND 0x7000u
#define RSCACHE_SERVER_ONLY_INV_MAX 0x7FFFu

/** The first server-only id of namespace `ns`. */
uint32_t
RSCache_ServerOnlyIdBase(const char* ns);

/** What a table line of namespace `ns` is: `stated` with `id` (`id=name`), or
 *  bare (`id` is not read). 1 when a client cache holds it, 0 when it is
 *  server-only, -1 when no reader may take it, with `why` filled. */
int
RSCache_NameIdLineIsClient(
    const char* ns,
    int stated,
    uint32_t id,
    char* why,
    size_t why_size);

struct RSCache_NameId
{
    char* name;
    uint32_t id;
    /** 1: `id=name`: a client cache holds the record. 0: server-only, a bare
     *  `name` with the band's next id, or an inventory of ours with the id its
     *  line states. */
    uint8_t pinned;
    /** 1-based line in its table, for diagnostics. */
    int line;
};

struct RSCache_NameIds
{
    char ns[64];
    int count;
    struct RSCache_NameId* rows;
    /** The table's highest pinned id, -1 when it has none; and the first
     *  server-only id it gives. */
    int64_t high_water;
    uint32_t server_base;
    /** The next server-only id: one past the highest given, or the base. */
    uint32_t server_next;
    /** Open addressing over the rows' names (`slots` of them, -1 empty), for
     *  RSCache_NameIdsFind. */
    int* slots;
    uint32_t slot_mask;
};

/** The tree's own revision, meta.ini's `[cache] rev_name` (`osrs243`), into
 *  `rev`: the world whose tables a reader with no world of its own uses. 0
 *  (and `rev` empty) when `<content_root>/meta.ini` names none. */
int
RSCache_TreeRev(
    const char* content_root,
    char* rev,
    size_t rev_size);

/** `<content_root>/pack/<rev>` (RSCache_TreeRev) into `out`; 0 when the tree
 *  names no revision. */
int
RSCache_TreePackDir(
    const char* content_root,
    char* out,
    size_t out_size);

/** The worlds of the tree, meta.ini's `[worlds] list` (docs/PACK_REVCONFIG.md,
 *  "One id table per world and type"): nothing walks pack/ for them. Up to
 *  `max` names into `out` (each under RSCACHE_WORLD_NAME_MAX bytes, NUL
 *  included); returns how many, 0 when the tree lists none. A name too long
 *  is an assertion. */
#define RSCACHE_WORLD_NAME_MAX 64
int
RSCache_TreeWorlds(
    const char* content_root,
    char (*out)[RSCACHE_WORLD_NAME_MAX],
    int max);

/** 1 for a type whose every record ships in the client that packs it (loc,
 *  npc, obj): its table pins every line (`id=name`); a bare line is refused. */
int
RSCache_NameIdsMustPin(const char* ns);

/** `<content_root>/pack/<world>/<ns>.pack`, world `world`'s table of `ns`
 *  (`world` NULL: the tree's revision, RSCache_TreeRev), into `out`. 0 when
 *  `world` is NULL and the tree names no revision. */
int
RSCache_NameIdsTablePath(
    const char* content_root,
    const char* world,
    const char* ns,
    char* out,
    size_t out_size);

/** Load the table at `path` (one world's table of namespace `ns`) and number
 *  its bare lines. 0 on a missing or malformed table, a name or id stated
 *  twice, or a bare client-type line, with `err` (may be NULL) naming the file
 *  and line; 1 otherwise. */
int
RSCache_NameIdsLoadTable(
    const char* path,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size);

/** RSCache_NameIdsLoadTable of the tree revision's table of `ns`
 *  (RSCache_NameIdsTablePath with no world). A tree with no revision, or a
 *  revision with no table of `ns`, loads as zero rows. */
int
RSCache_NameIdsLoad(
    const char* content_root,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size);

/** A file's text as an open document has it: `path` relative to the
 *  content root ("pack/torirs/loc.pack"); `text` NULL or `length` 0 is an
 *  empty file. */
struct RSCache_NameIdsText
{
    const char* path;
    const char* text;
    size_t length;
};

/** RSCache_NameIdsLoadTable of `table` (relative to `content_root`; NULL: the
 *  tree revision's table of `ns`), reading the text of `texts` whose path is
 *  the table's in place of the file: the editor's open, unsaved table numbers
 *  exactly as the file would once saved. A missing table with no text loads
 *  as zero rows. */
int
RSCache_NameIdsLoadOverlay(
    const char* content_root,
    const char* ns,
    const char* table,
    const struct RSCache_NameIdsText* texts,
    int text_count,
    struct RSCache_NameIds* out,
    char* err,
    int err_size);

/*
 * What a built pack says of the ids of ours it was compiled with.
 *
 * A bare name's id is its place in the table, so a name taken out moves every
 * one after it, and a script or server pack built before that holds ids that
 * now mean something else: a player's container was saved under a number
 * nothing named (2026-12-27). A pack's manifest therefore carries one row per
 * table it was built from,
 *
 *   ids <ns> <last> <hash> <path>
 *
 * the highest server-only id and the sum of RSCache_NameIdMix over them. A
 * server whose own table gives another sum up to <last> refuses the pack. A
 * name added after <last> moves nothing and changes nothing.
 */
uint64_t
RSCache_NameIdMix(
    const char* name,
    uint32_t id);

/** The row for the table at `path`, `rel` its content-relative path
 *  ("pack/<world>/<ns>.pack"), newline included, into `out`. Its length; 0
 *  when `rel` is no id table or the table has no name of ours. */
int
RSCache_NameIdsManifestRow(
    const char* path,
    const char* rel,
    char* out,
    size_t out_size);

/** NULL-tolerant. */
void
RSCache_NameIdsFree(struct RSCache_NameIds* ids);

/** The world a pack layout folder's world stands on: `[sources] rev` of
 *  pack/<world>/pack_revconfig_<world>.ini, else the world itself (a
 *  revision is its own). 0 when the folder has no pack revconfig. */
int
RSCache_WorldRev(
    const char* content_root,
    const char* world,
    char* out,
    size_t out_size);

/** The file `world`'s pack revconfig (pack/<world>/pack_revconfig_<world>.ini)
 *  states for `name` in its [statements] section, resolved against the
 *  revconfig's folder, into `out`. 0 when the world has no revconfig or
 *  states no such name (no folder is looked in for it). */
int
RSCache_WorldStatement(
    const char* content_root,
    const char* world,
    const char* name,
    char* out,
    size_t out_size);

/** The ids a `.memberpack` file names (`<id>=<name>` lines; comments as an id
 *  table's), as a bit set: `*out_bits` (caller frees) holds `*out_count`
 *  bits, bit `id` set for each id named. 1, or 0 when the file does not
 *  open. */
int
RSCache_MemberIdsLoad(
    const char* path,
    uint8_t** out_bits,
    uint32_t* out_count);

/** The backstop for tables that restate one another: `own` (the table of
 *  `ns` at `own_path`, of `world`) against the same type's table of every
 *  other world meta.ini lists that stands on the same revision
 *  (RSCache_WorldRev). A name both state must have one id in both, and an id
 *  both pin one name: 1 when they agree, else 0 with `err` naming both files
 *  and lines. A world with no table of `ns` states nothing. */
int
RSCache_NameIdsCheckRestated(
    const char* content_root,
    const char* world,
    const char* ns,
    const struct RSCache_NameIds* own,
    const char* own_path,
    char* err,
    int err_size);

/** The row named `name`, or NULL (a hash lookup). */
const struct RSCache_NameId*
RSCache_NameIdsFind(
    const struct RSCache_NameIds* ids,
    const char* name);

#endif
