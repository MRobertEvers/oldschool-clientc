#include "trspk_batch16.h"
#include "../trspk_alloc.h"
#include "toridraw_element_id.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define TRSPK_BATCH16_INITIAL_CHUNK_CAPACITY 4u
#define TRSPK_BATCH16_INITIAL_ENTRY_CAPACITY 128u
#define TRSPK_BATCH16_INITIAL_LOOKUP_CAPACITY 256u

struct TRSPK_Batch16
{
    struct TRSPK_Batch16Chunk** chunks;
    uint32_t chunk_count;
    uint32_t chunk_allocated;
    uint32_t chunk_capacity;
    uint32_t current_chunk;

    struct TRSPK_Batch16Entry* entries;
    uint32_t entry_count;
    uint32_t entry_capacity;

    /* Open-addressed table.  Zero is empty; other values are entry_index + 1. */
    uint32_t* lookup;
    uint32_t lookup_capacity;

    enum TRSPK_VertexFormat format;
    bool building;
};

static bool
trspk_batch16_format_supported(enum TRSPK_VertexFormat format)
{
    return format == TRSPK_VERTEX_FORMAT_WEBGL1 || format == TRSPK_VERTEX_FORMAT_OPENGL3_OS1 ||
           format == TRSPK_VERTEX_FORMAT_D3D9 || format == TRSPK_VERTEX_FORMAT_GLES2_OS1 ||
           format == TRSPK_VERTEX_FORMAT_GLES2_V16 ||
           format == TRSPK_VERTEX_FORMAT_ES3_OS235SAILING || format == TRSPK_VERTEX_FORMAT_ES3_OS241TFA ||
           format == TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA;
}

static uint32_t
trspk_batch16_hash_key(
    int element_id,
    int anim_index,
    int pose_id)
{
    uint32_t hash = (uint32_t)ToriDraw_ElementIndexOfRaw(element_id) * 0x9E3779B1u;
    hash ^= (uint32_t)anim_index + 0x85EBCA77u + (hash << 6u) + (hash >> 2u);
    hash ^= (uint32_t)pose_id + 0xC2B2AE3Du + (hash << 6u) + (hash >> 2u);
    hash ^= hash >> 16u;
    hash *= 0x7FEB352Du;
    hash ^= hash >> 15u;
    return hash;
}

static bool
trspk_batch16_entry_matches(
    const struct TRSPK_Batch16Entry* entry,
    int element_id,
    int anim_index,
    int pose_id)
{
    return entry->element_id == element_id && entry->anim_index == anim_index &&
           entry->pose_id == pose_id;
}

static void
trspk_batch16_lookup_insert(
    struct TRSPK_Batch16* batch,
    uint32_t entry_index)
{
    const struct TRSPK_Batch16Entry* entry = &batch->entries[entry_index];
    uint32_t slot = trspk_batch16_hash_key(
                        entry->element_id, entry->anim_index, entry->pose_id) &
                    (batch->lookup_capacity - 1u);

    while( batch->lookup[slot] != 0u )
        slot = (slot + 1u) & (batch->lookup_capacity - 1u);
    batch->lookup[slot] = entry_index + 1u;
}

static void
trspk_batch16_ensure_lookup(
    struct TRSPK_Batch16* batch,
    uint32_t entry_count)
{
    uint32_t needed = TRSPK_BATCH16_INITIAL_LOOKUP_CAPACITY;
    while( needed / 2u < entry_count )
    {
        assert(needed <= UINT32_MAX / 2u);
        needed *= 2u;
    }

    if( needed <= batch->lookup_capacity )
        return;

    uint32_t* lookup = (uint32_t*)TRSPK_CALLOC((size_t)needed, sizeof(uint32_t));
    assert(lookup);

    TRSPK_FREE(batch->lookup);
    batch->lookup = lookup;
    batch->lookup_capacity = needed;
    for( uint32_t i = 0u; i < batch->entry_count; i++ )
        trspk_batch16_lookup_insert(batch, i);
}

static void
trspk_batch16_ensure_entries(
    struct TRSPK_Batch16* batch,
    uint32_t entry_count)
{
    if( entry_count <= batch->entry_capacity )
        return;

    uint32_t capacity = batch->entry_capacity ? batch->entry_capacity
                                              : TRSPK_BATCH16_INITIAL_ENTRY_CAPACITY;
    while( capacity < entry_count )
    {
        assert(capacity <= UINT32_MAX / 2u);
        capacity *= 2u;
    }

    struct TRSPK_Batch16Entry* entries = (struct TRSPK_Batch16Entry*)TRSPK_REALLOC(
        batch->entries, (size_t)capacity * sizeof(struct TRSPK_Batch16Entry));
    assert(entries);
    batch->entries = entries;
    batch->entry_capacity = capacity;
}

static void
trspk_batch16_ensure_chunk_array(
    struct TRSPK_Batch16* batch,
    uint32_t chunk_count)
{
    if( chunk_count <= batch->chunk_capacity )
        return;

    uint32_t capacity = batch->chunk_capacity ? batch->chunk_capacity
                                              : TRSPK_BATCH16_INITIAL_CHUNK_CAPACITY;
    while( capacity < chunk_count )
    {
        assert(capacity <= UINT32_MAX / 2u);
        capacity *= 2u;
    }

    struct TRSPK_Batch16Chunk** chunks = (struct TRSPK_Batch16Chunk**)TRSPK_REALLOC(
        batch->chunks, (size_t)capacity * sizeof(struct TRSPK_Batch16Chunk*));
    assert(chunks);
    batch->chunks = chunks;
    batch->chunk_capacity = capacity;
}

static struct TRSPK_Batch16Chunk*
trspk_batch16_activate_chunk(
    struct TRSPK_Batch16* batch,
    uint32_t chunk_index)
{
    assert(chunk_index <= batch->chunk_count);
    if( chunk_index >= batch->chunk_allocated )
    {
        trspk_batch16_ensure_chunk_array(batch, chunk_index + 1u);

        struct TRSPK_Batch16Chunk* chunk =
            (struct TRSPK_Batch16Chunk*)TRSPK_CALLOC(1u, sizeof(struct TRSPK_Batch16Chunk));
        assert(chunk);
        chunk->vbo = trspk_vbo_create(0u, batch->format);
        assert(chunk->vbo);
        batch->chunks[chunk_index] = chunk;
        batch->chunk_allocated = chunk_index + 1u;
    }

    if( chunk_index == batch->chunk_count )
        batch->chunk_count++;
    batch->current_chunk = chunk_index;
    return batch->chunks[chunk_index];
}

static void
trspk_batch16_reset_live_counts(struct TRSPK_Batch16* batch)
{
    for( uint32_t i = 0u; i < batch->chunk_allocated; i++ )
    {
        struct TRSPK_Batch16Chunk* chunk = batch->chunks[i];
        chunk->vertex_count = 0u;
        chunk->vbo->vertex_count = 0u;
        /* A released chunk's VBO is empty already; the next build grows it
         * again from nothing. */
        chunk->released = false;
        trspk_vbo_clear_dirty(chunk->vbo);
    }
    batch->chunk_count = 0u;
    batch->current_chunk = TRSPK_BATCH16_INVALID_CHUNK;
    batch->entry_count = 0u;
    if( batch->lookup )
        memset(batch->lookup, 0, (size_t)batch->lookup_capacity * sizeof(uint32_t));
}

static void
trspk_batch16_reservation_clear(struct TRSPK_Batch16Reservation* reservation)
{
    if( !reservation )
        return;
    reservation->vbo = NULL;
    reservation->triangles = NULL;
    reservation->chunk_index = TRSPK_BATCH16_INVALID_CHUNK;
    reservation->vertex_base = 0u;
}

struct TRSPK_Batch16*
trspk_batch16_create(enum TRSPK_VertexFormat format)
{
    assert(trspk_batch16_format_supported(format));

    struct TRSPK_Batch16* batch =
        (struct TRSPK_Batch16*)TRSPK_CALLOC(1u, sizeof(struct TRSPK_Batch16));
    assert(batch);
    batch->format = format;
    batch->current_chunk = TRSPK_BATCH16_INVALID_CHUNK;
    return batch;
}

void
trspk_batch16_destroy(struct TRSPK_Batch16* batch)
{
    if( !batch )
        return;

    for( uint32_t i = 0u; i < batch->chunk_allocated; i++ )
    {
        struct TRSPK_Batch16Chunk* chunk = batch->chunks[i];
        if( chunk )
        {
            trspk_vbo_free(chunk->vbo);
            trspk_triangles_free(&chunk->triangles);
            TRSPK_FREE(chunk);
        }
    }
    TRSPK_FREE(batch->chunks);
    TRSPK_FREE(batch->entries);
    TRSPK_FREE(batch->lookup);
    TRSPK_FREE(batch);
}

void
trspk_batch16_begin(struct TRSPK_Batch16* batch)
{
    assert(batch);
    trspk_batch16_reset_live_counts(batch);
    batch->building = true;
}

void
trspk_batch16_reserve_pose(
    struct TRSPK_Batch16* batch,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t vertex_count,
    struct TRSPK_Batch16Reservation* out_reservation)
{
    assert(batch);
    assert(out_reservation);
    assert(batch->building);
    assert(vertex_count > 0u);
    assert(vertex_count <= TRSPK_BATCH16_MAX_VERTICES);
    assert(vertex_count % 3u == 0u);
    trspk_batch16_reservation_clear(out_reservation);

    const struct TRSPK_Batch16Entry* existing =
        trspk_batch16_find_entry(batch, element_id, anim_index, pose_id);
    if( existing )
    {
        /* A different size is not reserved again: the build detaches the
         * element first (trspk_world_record_add). */
        assert(existing->vertex_count == vertex_count);
        struct TRSPK_Batch16Chunk* chunk = batch->chunks[existing->chunk_index];
        if( chunk->released )
        {
            /* Its vertices went to the GPU alone: a re-bake (every record of
             * the build, after a GPU loss or a page buffer made anew) makes
             * the storage again, zeroed and dirty whole, and fills it pose
             * by pose. */
            chunk->released = false;
            trspk_vbo_ensure_capacity(chunk->vbo, chunk->vertex_count);
            trspk_triangles_ensure(&chunk->triangles, chunk->vertex_count / 3u);
        }
        out_reservation->vbo = chunk->vbo;
        out_reservation->triangles = &chunk->triangles;
        out_reservation->chunk_index = existing->chunk_index;
        out_reservation->vertex_base = existing->vertex_base;
        return;
    }

    trspk_batch16_ensure_entries(batch, batch->entry_count + 1u);
    trspk_batch16_ensure_lookup(batch, batch->entry_count + 1u);

    struct TRSPK_Batch16Chunk* chunk = NULL;
    if( batch->chunk_count == 0u )
        chunk = trspk_batch16_activate_chunk(batch, 0u);
    else
        chunk = batch->chunks[batch->current_chunk];

    /* A released chunk takes no new pose: its neighbours are on the GPU
     * alone, and remaking it would send zeros over them. The one being
     * filled is never released before its build is whole. */
    if( chunk->released || chunk->vertex_count > TRSPK_BATCH16_MAX_VERTICES - vertex_count )
        chunk = trspk_batch16_activate_chunk(batch, batch->current_chunk + 1u);

    const uint32_t vertex_base = chunk->vertex_count;
    const uint32_t new_vertex_count = vertex_base + vertex_count;
    if( new_vertex_count > chunk->vbo->capacity )
        trspk_vbo_ensure_capacity(chunk->vbo, new_vertex_count);
    else
    {
        chunk->vbo->vertex_count = new_vertex_count;
        /* The reservation only: a build baked a record at a time uploads
         * what each bake added, and marking the whole chunk here made every
         * one of those uploads the chunk's whole page. */
        trspk_vbo_mark_dirty_range(chunk->vbo, vertex_base, vertex_count);
    }
    trspk_triangles_ensure(&chunk->triangles, new_vertex_count / 3u);
    chunk->vertex_count = new_vertex_count;

    const uint32_t entry_index = batch->entry_count++;
    struct TRSPK_Batch16Entry* entry = &batch->entries[entry_index];
    entry->element_id = element_id;
    entry->anim_index = anim_index;
    entry->pose_id = pose_id;
    entry->chunk_index = batch->current_chunk;
    entry->vertex_base = vertex_base;
    entry->vertex_count = vertex_count;
    trspk_batch16_lookup_insert(batch, entry_index);

    out_reservation->vbo = chunk->vbo;
    out_reservation->triangles = &chunk->triangles;
    out_reservation->chunk_index = batch->current_chunk;
    out_reservation->vertex_base = vertex_base;
}

void
trspk_batch16_end(struct TRSPK_Batch16* batch)
{
    assert(batch);
    batch->building = false;
}

void
trspk_batch16_clear(struct TRSPK_Batch16* batch)
{
    assert(batch);
    trspk_batch16_reset_live_counts(batch);
    /* The chunks stay; their pages go back to the pool, as a Batch32's do
     * (trspk_batch32_clear): the next build takes them again. */
    for( uint32_t i = 0u; i < batch->chunk_allocated; i++ )
    {
        trspk_vbo_release(batch->chunks[i]->vbo);
        trspk_triangles_free(&batch->chunks[i]->triangles);
    }
    batch->building = false;
}

uint32_t
trspk_batch16_release_uploaded(
    struct TRSPK_Batch16* batch,
    bool whole)
{
    uint32_t released = 0u;
    uint32_t end;
    assert(batch);
    end = batch->chunk_count;
    if( !whole && end > 0u )
        end = batch->current_chunk; /* the one being filled stays */
    for( uint32_t i = 0u; i < end; i++ )
    {
        struct TRSPK_Batch16Chunk* chunk = batch->chunks[i];
        if( chunk->released || chunk->vertex_count == 0u || trspk_vbo_is_dirty(chunk->vbo) )
            continue;
        trspk_vbo_release(chunk->vbo);
        trspk_triangles_free(&chunk->triangles);
        chunk->released = true;
        released++;
    }
    return released;
}

bool
trspk_batch16_chunk_resident(
    const struct TRSPK_Batch16* batch,
    uint32_t chunk_index)
{
    assert(batch);
    assert(chunk_index < batch->chunk_count);
    return !batch->chunks[chunk_index]->released;
}

uint32_t
trspk_batch16_chunk_count(const struct TRSPK_Batch16* batch)
{
    assert(batch);
    return batch->chunk_count;
}

struct TRSPK_Batch16Chunk*
trspk_batch16_get_chunk(
    struct TRSPK_Batch16* batch,
    uint32_t chunk_index)
{
    assert(batch);
    if( chunk_index >= batch->chunk_count )
        return NULL;
    return batch->chunks[chunk_index];
}

uint32_t
trspk_batch16_entry_count(const struct TRSPK_Batch16* batch)
{
    assert(batch);
    return batch->entry_count;
}

const struct TRSPK_Batch16Entry*
trspk_batch16_get_entry(
    const struct TRSPK_Batch16* batch,
    uint32_t entry_index)
{
    assert(batch);
    if( entry_index >= batch->entry_count )
        return NULL;
    return &batch->entries[entry_index];
}

const struct TRSPK_Batch16Entry*
trspk_batch16_find_entry(
    const struct TRSPK_Batch16* batch,
    int element_id,
    int anim_index,
    int pose_id)
{
    assert(batch);
    if( !batch->lookup || batch->lookup_capacity == 0u )
        return NULL;

    uint32_t slot = trspk_batch16_hash_key(element_id, anim_index, pose_id) &
                    (batch->lookup_capacity - 1u);
    while( batch->lookup[slot] != 0u )
    {
        const uint32_t entry_index = batch->lookup[slot] - 1u;
        const struct TRSPK_Batch16Entry* entry = &batch->entries[entry_index];
        if( trspk_batch16_entry_matches(entry, element_id, anim_index, pose_id) )
            return entry;
        slot = (slot + 1u) & (batch->lookup_capacity - 1u);
    }
    return NULL;
}
