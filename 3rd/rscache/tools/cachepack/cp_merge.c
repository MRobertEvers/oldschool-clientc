#include "cp_merge.h"

#include "cachepack.h"
#include "rscache_register.h"

#include <assert.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FNV-1a. Cheap, and debugnames are short identifiers rather than adversarial
 * input, so the distribution is all that matters. Never returns 0 as a slot
 * marker — the slot's record_plus_one is what says "empty". */
static unsigned
merge_hash(const char* s)
{
    unsigned h = 2166136261u;

    while( *s )
    {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static int merge_index_insert(struct CP_MergeSet* set, unsigned hash, int record);

static int
merge_index_grow(struct CP_MergeSet* set)
{
    int capacity = set->index_capacity ? set->index_capacity * 2 : 512;
    struct CP_MergeIndexSlot* old = set->index;
    int old_capacity = set->index_capacity;

    set->index = (struct CP_MergeIndexSlot*)calloc((size_t)capacity, sizeof(*set->index));
    if( !set->index )
    {
        set->index = old;
        return 0;
    }
    set->index_capacity = capacity;

    for( int i = 0; i < old_capacity; i++ )
    {
        if( old[i].record_plus_one )
            merge_index_insert(set, old[i].hash, old[i].record_plus_one - 1);
    }
    free(old);
    return 1;
}

static int
merge_index_insert(struct CP_MergeSet* set, unsigned hash, int record)
{
    unsigned mask;
    unsigned slot;

    if( set->index_capacity == 0 || (set->count + 1) * 10 >= set->index_capacity * 7 )
    {
        if( !merge_index_grow(set) )
            return 0;
    }

    mask = (unsigned)set->index_capacity - 1u;
    slot = hash & mask;
    while( set->index[slot].record_plus_one )
        slot = (slot + 1u) & mask;
    set->index[slot].hash = hash;
    set->index[slot].record_plus_one = record + 1;
    return 1;
}

static int
merge_index_find(const struct CP_MergeSet* set, unsigned hash, const char* debugname)
{
    unsigned mask;
    unsigned slot;

    if( !set->index || set->index_capacity == 0 )
        return -1;

    mask = (unsigned)set->index_capacity - 1u;
    slot = hash & mask;
    for( ;; )
    {
        int rec = set->index[slot].record_plus_one;

        if( !rec )
            return -1;
        /* Compare the hash first: a miss costs no strcmp at all, which is the
         * whole point of the table. */
        if( set->index[slot].hash == hash &&
            strcmp(set->records[rec - 1].debugname, debugname) == 0 )
            return rec - 1;
        slot = (slot + 1u) & mask;
    }
}

/* A new record named `debugname`: the caller has seen the set holds none. */
static struct CP_MergedRecord*
record_add(struct CP_MergeSet* set, const char* debugname, unsigned hash)
{
    struct CP_MergedRecord* rec;

    if( set->count == set->capacity )
    {
        int next = set->capacity ? set->capacity * 2 : 256;
        struct CP_MergedRecord* grown =
            (struct CP_MergedRecord*)realloc(set->records, (size_t)next * sizeof(*grown));

        assert(grown);
        set->records = grown;
        set->capacity = next;
    }
    rec = &set->records[set->count++];
    memset(rec, 0, sizeof(*rec));
    rec->debugname = strdup(debugname);
    assert(rec->debugname);
    /* After the append, so the stored index is the record's final position. */
    if( !merge_index_insert(set, hash, set->count - 1) )
        assert(0 && "the merge index does not grow");
    return rec;
}

static void
push_line(struct CP_MergedRecord* rec, const char* key, const char* value, const char* origin,
          int line_no)
{
    struct CP_MergedLine* slot;

    if( rec->count == rec->capacity )
    {
        int next = rec->capacity ? rec->capacity * 2 : 16;
        struct CP_MergedLine* grown =
            (struct CP_MergedLine*)realloc(rec->lines, (size_t)next * sizeof(*grown));

        assert(grown);
        rec->lines = grown;
        rec->capacity = next;
    }
    slot = &rec->lines[rec->count++];
    slot->key = strdup(key);
    slot->value = strdup(value);
    assert(slot->key);
    assert(slot->value);
    slot->origin = origin;
    slot->line_no = line_no;
}

/* The organized types of the open world (cp_merge_organized_set): one bit per
 * config type. */
static unsigned g_organized_mask;

void
cp_merge_organized_set(unsigned type_mask)
{
    g_organized_mask = type_mask;
}

int
cp_merge_organized(int type_id)
{
    assert(type_id >= 0);
    assert(type_id < CP_TYPE_COUNT);
    return (g_organized_mask >> type_id) & 1u;
}

/* A client key is one the type's key table encodes, or a register field the
 * client reads (`client = native`, a `text = param` entry). */
int
cp_merge_client_key(
    const struct CP_MergeSet* set,
    const char* key)
{
    const struct RSCache_RegisterField* field =
        set->fields ? RSCache_RegisterFindLine(set->fields, key) : NULL;

    const struct CP_KeySpec* spec;

    /* `server_section = own`: this revision's client never reads it from the
     * record (loc and npc `desc` in 243), whatever the codec can decode. */
    if( field && field->server_section == RSCACHE_REGISTER_SERVER_SECTION_OWN )
        return 0;
    if( field && (field->client == RSCACHE_REGISTER_CLIENT_NATIVE ||
                  field->text == RSCACHE_REGISTER_TEXT_PARAM) )
        return 1;
    spec = set->keys ? cp_key_spec_in(set->keys, key) : NULL;
    return spec && !(spec->flags & CP_KEY_TEXT_ONLY);
}

int
cp_merge_add(
    struct CP_MergeSet* set,
    const struct CP_ConfigFile* file,
    int revision,
    const char* origin)
{
    assert(set);
    assert(file);
    assert(origin);
    for( int b = 0; b < file->count; b++ )
    {
        const struct CP_Config* block = &file->configs[b];
        unsigned hash = merge_hash(block->debugname);
        int at = merge_index_find(set, hash, block->debugname);
        struct CP_MergedRecord* rec;

        /* A record is stated once, whole, in one file a list names
         * (docs/PACK_REVCONFIG.md, "A pack's sources"): a second block is
         * never an overlay of the first, whatever folder either is in. A world
         * that changes a revision's record names its own whole copy of the
         * revision's file in place of the official one. */
        if( at >= 0 )
        {
            const struct CP_MergedRecord* first = &set->records[at];

            fprintf(stderr,
                    "cachepack: %s:%d: [%s] is stated twice: %s:%d states it too. A record is "
                    "stated once, whole, in one file of the pack's list (a world changing a "
                    "revision's record names its copy of the revision's file in place of it)\n",
                    origin, block->line_no, block->debugname, first->origin, first->line_no);
            return 0;
        }
        rec = record_add(set, block->debugname, hash);
        rec->origin = origin;
        rec->line_no = block->line_no;
        rec->revision = revision;
        for( int l = 0; l < block->count; l++ )
            push_line(rec, block->lines[l].key, block->lines[l].value, origin,
                      block->lines[l].line_no);
    }
    return 1;
}

const struct CP_MergedRecord*
cp_merge_find(const struct CP_MergeSet* set, const char* debugname)
{
    /* Same table find_or_add maintains — this used to be the identical scan. */
    int at = merge_index_find(set, merge_hash(debugname), debugname);

    if( at >= 0 )
        return &set->records[at];
    return NULL;
}

void
cp_merge_free(struct CP_MergeSet* set)
{
    for( int i = 0; i < set->count; i++ )
    {
        for( int l = 0; l < set->records[i].count; l++ )
        {
            free(set->records[i].lines[l].key);
            free(set->records[i].lines[l].value);
        }
        free(set->records[i].lines);
        free(set->records[i].debugname);
    }
    free(set->records);
    free(set->index);
    memset(set, 0, sizeof(*set));
}
