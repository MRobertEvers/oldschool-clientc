#ifndef RSCACHE_TOOLS_CACHEPACK_CP_MERGE_H
#define RSCACHE_TOOLS_CACHEPACK_CP_MERGE_H

/*
 * A pack's records, each from the ONE block that states it.
 *
 * A record is stated once, whole, in one file the pack's list names
 * (`pack/<world>/<type>.packsources`, docs/PACK_REVCONFIG.md): the packer reads
 * every listed file, takes each block as the whole record, and refuses a name a
 * second block states, naming both places. There is no layering: no file's
 * block overrides another's, whatever folder either is in. A world that changes
 * a revision's record names its own whole copy of the revision's file
 * (server/scripts/<world>/replaces/<path>) in place of the official one.
 *
 * Inside a block every line is kept, in order: a key stated twice is two lines
 * (a seq's frames, an obj's params, a dbrow's column tuples), never one line
 * overriding another.
 */

#include "cp_text.h"

struct CP_MergedLine
{
    char* key;
    char* value;
    /** The file it came from, borrowed. */
    const char* origin;
    /** Its line in that file (cachepack organize says which lines it wrote). */
    int line_no;
};

struct CP_MergedRecord
{
    char* debugname;
    struct CP_MergedLine* lines;
    int count;
    int capacity;
    /** The file whose block states it, borrowed, and the block's `[name]`
     *  line there: the other place a second statement is refused with. */
    const char* origin;
    int line_no;
    /**
     * 1 when that file is one of the revision's records (cp_walk_revision: its
     * own folder, its export, or a world's whole copy of one of its files): the
     * record is the revision's, which only its cache can say is a client
     * record (client.crcs); 0 for a world's own record or a server-only one.
     *
     * Not derivable from the lines: 3,280 of this cache's enums decode to a
     * `[enum_0]` with **no keys at all**.
     */
    int revision;
};

/** One open-addressing slot: the name's hash, and its index in `records` + 1
 *  (0 meaning empty, so a zeroed table is an empty table). */
struct CP_MergeIndexSlot
{
    unsigned hash;
    int record_plus_one;
};

struct CP_KeySpec;
struct RSCache_Register;

struct CP_MergeSet
{
    /** The type's key table (cachepack.h CP_KeySpec) and field register
     *  (rscache_register.h), or NULL: what cp_merge_client_key asks. */
    const struct CP_KeySpec* keys;
    const struct RSCache_Register* fields;
    struct CP_MergedRecord* records;
    int count;
    int capacity;
    /*
     * debugname -> record, so merging is linear rather than quadratic.
     *
     * find_or_add used to strcmp its way through every record merged so far,
     * once per record in the layer. A config type is not a handful of records —
     * `loc` merges 61,413 — so that one type ran on the order of 1.9e9 string
     * comparisons before a single byte was encoded.
     *
     * Indices, not pointers: `records` is realloc'd as it grows, and a stored
     * pointer would dangle the moment it did.
     */
    struct CP_MergeIndexSlot* index;
    int index_capacity;
};

/**
 * The open world's ORGANIZED types (cp_walk_listed found no export in their
 * list): the revision's records of such a type are whole in its own folder,
 * and the cache says which of them it holds (client.crcs). `type_mask` 0 when
 * no world is open.
 */
void
cp_merge_organized_set(unsigned type_mask);

/** 1 when `type_id` is organized in the open world. */
int
cp_merge_organized(int type_id);

/** 1 when `key` is one the client reads: the type's key table encodes it, or
 *  a register field the client reads (`client = native`, `text = param`). */
int
cp_merge_client_key(
    const struct CP_MergeSet* set,
    const char* key);

/**
 * Add every block of `file` to `set`, each as a whole record. `revision` says
 * whether `file` is one of the revision's (cp_walk_revision); `origin` names it.
 *
 * Returns 0, having said so naming both files and lines, when a block's name
 * is one the set already holds: a record is stated once, in one listed file.
 */
int
cp_merge_add(
    struct CP_MergeSet* set,
    const struct CP_ConfigFile* file,
    int revision,
    const char* origin);

/** The merged record named `debugname`, or NULL. */
const struct CP_MergedRecord*
cp_merge_find(
    const struct CP_MergeSet* set,
    const char* debugname);

void
cp_merge_free(struct CP_MergeSet* set);

#endif
