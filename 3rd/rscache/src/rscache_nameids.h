#ifndef RSCACHE_NAMEIDS_H
#define RSCACHE_NAMEIDS_H

/*
 * The tree's own name tables, and the ids the build gives the names in them
 * (docs/PACK_REVCONFIG.md, "Name tables: one format, one id rule" and "How
 * unpinned names get ids").
 *
 * A namespace's tables of ours are `pack/<rev>/<ns>.names`, in the folder of
 * the tree's own revision (RSCache_TreeRev: meta.ini's `[cache] rev_name`,
 * pack/osrs243/; there is no pack/ root), and each world's own
 * (`configs/<world>/<ns>.names`, RSCache_NameIdsLoadWorld). A line is `id=name`
 * (pinned: a record a client cache holds, whose id that cache fixes) or
 * `name` (unpinned: server-only, numbered by the build). Comments are lines
 * starting `//`, `#` or `;`, and ` //` after a name ends it.
 *
 * Every reader of these tables (cachepack, the server's text boot, sscompile,
 * the editor, the tools in tools/name_ids.py) takes its ids from
 * RSCache_NameIdsLoad, so they agree by construction:
 *
 *   - the high-water mark is the highest pinned id the namespace has in any
 *     table of the tree: `configs/osrs243/all.<ns>.compack` (the cache's member
 *     index), every pinned line of ours, and every world's pins
 *     (configs/<world>/<ns>.names in a `.revision` folder), so a record the
 *     tree pins never takes an id a world's client ships. Every world counts,
 *     loaded or not, so an id never depends on which world a build is;
 *   - a name pinned in any table has that id in every table: a world may pin
 *     a name the tree lists unpinned (the world's client cache holds it, the
 *     tree's does not), and two pins of one name must agree;
 *   - every other name takes RSCache_ServerOnlyIdBase(high-water) + n, n
 *     counting such names in order of first appearance: table order (the
 *     tree's table, then the world's), then line order;
 *   - a world's own table (RSCache_NameIdsLoadWorld) is read last, so its
 *     unpinned names number after every name of the tree's;
 *   - every line is a row, with its own table's pinned-ness (which is what
 *     routes a record to that table's client) and its name's id; a name's
 *     later lines are `repeat`s.
 */

#include <stddef.h>
#include <stdint.h>

/*
 * Where server-only ids start: RSCACHE_SERVER_ONLY_BAND when it is not 0,
 * else one past the namespace's pinned high-water mark.
 *
 * The band is 0x01000000, the first id no 24-bit client field can hold:
 * adding a client-visible record never moves a server-only id, and "can a
 * client see this id" is one comparison. (It was 0 while cachepack's name
 * tables were dense by id, when one id here cost ~800 MB per table; they
 * store a namespace by population now.)
 */
#define RSCACHE_SERVER_ONLY_BAND 0x01000000u

/** The first server-only id of a namespace whose highest pinned id is
 *  `high_water` (-1: none). */
uint32_t
RSCache_ServerOnlyIdBase(int64_t high_water);

struct RSCache_NameId
{
    char* name;
    uint32_t id;
    /** 1: `id=name` in this row's own table: the client cache that table's
     *  tree packs holds the record. 0: `name` alone (the id may still be a
     *  pin from another table). */
    uint8_t pinned;
    /** 0: the tree's table; 1: the world's own table
     *  (RSCache_NameIdsLoadWorld). */
    int world;
    /** 1-based line in its table, for diagnostics. */
    int line;
    /** 1: the same name and id as an earlier table's row (a world repeating
     *  a tree line): that record, listed again for the table that repeats it. */
    uint8_t repeat;
};

struct RSCache_NameIds
{
    char ns[64];
    int count;
    struct RSCache_NameId* rows;
    /** The highest pinned id of the namespace anywhere in the tree, -1 when
     *  it has none; and the first server-only id it gives. */
    int64_t high_water;
    uint32_t server_base;
};

/** The tree's own revision, meta.ini's `[cache] rev_name` (`osrs243`), into
 *  `rev`: its folder, `<content_root>/pack/<rev>/`, holds the tree's pack
 *  files and name tables. 0 (and `rev` empty) when `<content_root>/meta.ini`
 *  names none: such a tree has no tables of ours. */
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

/** `<content_root>/configs/<rev>` (RSCache_TreeRev) into `out`: the tree's
 *  own config records (`all.<type>`, their member indexes `all.<type>.compack`,
 *  the raw groups `config_<n>.bin`), filed under the revision they are of like
 *  every other revision's (docs/PACK_REVCONFIG.md, "First seen"). 0 when the
 *  tree names no revision. */
int
RSCache_TreeConfigsDir(
    const char* content_root,
    char* out,
    size_t out_size);

/** Load namespace `ns`'s tables of ours under `content_root` and number the
 *  unpinned names. 0 on a malformed table or a name bound two ways, with
 *  `err` (may be NULL) saying which file and line; 1 otherwise (a namespace
 *  with no table loads as zero rows). */
int
RSCache_NameIdsLoad(
    const char* content_root,
    const char* ns,
    struct RSCache_NameIds* out,
    char* err,
    int err_size);

/** RSCache_NameIdsLoad, then one world's own table (`world_table`, a
 *  `.names` in a folder a `.revision` file marks: configs/torirs/<ns>.names)
 *  read last by the same line rule, its rows' `world` 1.
 *  A pinned line is a record the world's client ships; an unpinned one is the
 *  world's own server-only name, numbered after every tree name so the
 *  tree's ids do not depend on the world. Refused (0, `err` naming the file
 *  and line): a missing table, a name or id bound twice in it, and an
 *  unpinned loc, npc or obj (every such record ships in the client). */
int
RSCache_NameIdsLoadWorld(
    const char* content_root,
    const char* ns,
    const char* world_table,
    struct RSCache_NameIds* out,
    char* err,
    int err_size);

/** A file's text as an open document has it: `path` relative to the
 *  content root ("pack/osrs243/loc.names", "configs/osrs243/all.loc.compack"); `text` NULL
 *  or `length` 0 is an empty file. */
struct RSCache_NameIdsText
{
    const char* path;
    const char* text;
    size_t length;
};

/** RSCache_NameIdsLoad (`world_table` NULL) or RSCache_NameIdsLoadWorld,
 *  reading each of `texts` in place of the file at its path: the editor's
 *  open, unsaved name table and member index number exactly as the files
 *  would once saved. Every other file is read from disk. */
int
RSCache_NameIdsLoadOverlay(
    const char* content_root,
    const char* ns,
    const char* world_table,
    const struct RSCache_NameIdsText* texts,
    int text_count,
    struct RSCache_NameIds* out,
    char* err,
    int err_size);

/** NULL-tolerant. */
void
RSCache_NameIdsFree(struct RSCache_NameIds* ids);

/** The first row named `name`, or NULL. */
const struct RSCache_NameId*
RSCache_NameIdsFind(
    const struct RSCache_NameIds* ids,
    const char* name);

#endif
