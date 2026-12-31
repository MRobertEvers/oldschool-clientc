#include "trspk_vbo.h"
#include "trspk_full.h"
#include "../trspk_alloc.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

size_t
trspk_vbo_vertex_size(enum TRSPK_VertexFormat format)
{
    switch( format )
    {
    case TRSPK_VERTEX_FORMAT_WEBGL1:
        return sizeof(struct TRSPK_VertexWebGL1);
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS1:
        return sizeof(struct TRSPK_VertexOpenGl3Os1);
    case TRSPK_VERTEX_FORMAT_D3D9:
        return sizeof(struct TRSPK_VertexD3D9);
    case TRSPK_VERTEX_FORMAT_GLES2_OS1:
        return sizeof(struct TRSPK_VertexGLES2Os1);
    case TRSPK_VERTEX_FORMAT_GLES2_V16:
        return sizeof(struct TRSPK_VertexGLES2V16);
    case TRSPK_VERTEX_FORMAT_ES3_OS235SAILING:
        return sizeof(struct TRSPK_VertexES3Os235Sailing);
    case TRSPK_VERTEX_FORMAT_ES3_OS241TFA:
        return sizeof(struct TRSPK_VertexES3Os241Tfa);
    case TRSPK_VERTEX_FORMAT_ES3_OS241TFA_PROJECTOR:
        return sizeof(struct TRSPK_VertexES3Os241TfaProjector);
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA:
        return sizeof(struct TRSPK_VertexES3Os241Tfa);
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR:
        return sizeof(struct TRSPK_VertexES3Os241TfaProjector);
    case TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET:
        return sizeof(struct TRSPK_VertexOpenGl3Os241TfaWidget);
    default:
        assert(false);
        return 0;
    }
}

uint32_t
trspk_os241_place_projector_run(
    struct TRSPK_VBO* vbo,
    uint32_t projector_faces)
{
    uint32_t const count = projector_faces * 3u * TRSPK_ES3_OS241_PROJECTOR_SLOTS;
    uint32_t slot;
    assert(vbo);
    assert(projector_faces > 0u);
    slot = trspk_vbo_place(vbo, (vbo->vertex_count + 1u) & ~1u, count);
    assert((slot & 1u) == 0u);
    return slot;
}

/* ---- storage ---------------------------------------------------------------- */

static TRSPK_StorageHook s_storage_hook;

void
TRSPK_SetStorageHook(TRSPK_StorageHook hook)
{
    s_storage_hook = hook;
}

static size_t
trspk_vbo_page_bytes(const struct TRSPK_VBO* vbo)
{
    return (size_t)TRSPK_PAGE_VERTICES * vbo->stride;
}

static void
trspk_vbo_table_ensure(
    struct TRSPK_VBO* vbo,
    uint32_t pages)
{
    uint32_t capacity;
    uint8_t** grown;
    if( pages <= vbo->page_table_capacity )
        return;
    capacity = vbo->page_table_capacity ? vbo->page_table_capacity : 16u;
    while( capacity < pages )
        capacity *= 2u;
    grown = (uint8_t**)TRSPK_REALLOC(vbo->pages, (size_t)capacity * sizeof(*grown));
    assert(grown != NULL);
    vbo->pages = grown;
    vbo->page_table_capacity = capacity;
}

/* Small -> paged: the small block's vertices become page 0's first ones. */
static void
trspk_vbo_go_paged(struct TRSPK_VBO* vbo)
{
    uint8_t* page;
    assert(!vbo->pages);
    trspk_vbo_table_ensure(vbo, 1u);
    page = (uint8_t*)TRSPK_PageAlloc(trspk_vbo_page_bytes(vbo));
    if( vbo->small && vbo->vertex_count > 0u )
        memcpy(page, vbo->small, (size_t)vbo->vertex_count * vbo->stride);
    TRSPK_FREE(vbo->small);
    vbo->small = NULL;
    vbo->pages[0] = page;
    vbo->page_count = 1u;
    vbo->capacity = TRSPK_PAGE_VERTICES;
}

/* Storage for `needed` vertices. Never moves a page that exists: growing a
 * paged VBO adds pages; only the small block is ever copied (once, into
 * page 0, or as it doubles below TRSPK_VBO_SMALL_BYTES). */
static void
trspk_vbo_storage_ensure(
    struct TRSPK_VBO* vbo,
    uint32_t needed)
{
    uint32_t pages_needed;
    if( needed <= vbo->capacity )
        return;
    if( !vbo->pages )
    {
        if( (size_t)needed * vbo->stride <= TRSPK_VBO_SMALL_BYTES )
        {
            uint32_t const most = (uint32_t)(TRSPK_VBO_SMALL_BYTES / vbo->stride);
            uint32_t capacity = vbo->capacity ? vbo->capacity * 2u : needed;
            uint8_t* grown;
            if( capacity < needed )
                capacity = needed;
            if( capacity > most )
                capacity = most;
            grown = (uint8_t*)TRSPK_REALLOC(vbo->small, (size_t)capacity * vbo->stride);
            assert(grown != NULL);
            vbo->small = grown;
            vbo->capacity = capacity;
            return;
        }
        trspk_vbo_go_paged(vbo);
    }
    pages_needed = (uint32_t)(((uint64_t)needed + TRSPK_PAGE_MASK) >> TRSPK_PAGE_SHIFT);
    trspk_vbo_table_ensure(vbo, pages_needed);
    {
        uint32_t const before = vbo->page_count;
        while( vbo->page_count < pages_needed )
        {
            vbo->pages[vbo->page_count] = (uint8_t*)TRSPK_PageAlloc(trspk_vbo_page_bytes(vbo));
            assert(vbo->pages[vbo->page_count]);
            vbo->page_count++;
        }
        assert(vbo->page_count <= (UINT32_MAX >> TRSPK_PAGE_SHIFT));
        vbo->capacity = vbo->page_count << TRSPK_PAGE_SHIFT;
        if( s_storage_hook &&
            vbo->page_count / TRSPK_VBO_REPORT_PAGES != before / TRSPK_VBO_REPORT_PAGES )
            s_storage_hook(
                vbo->label ? vbo->label : "vbo",
                vbo->format,
                vbo->page_count,
                (size_t)vbo->page_count * trspk_vbo_page_bytes(vbo));
    }
}

/* Zero [first, end), a run at a time. */
static void
trspk_vbo_zero(
    struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end)
{
    while( first < end )
    {
        uint32_t const run = trspk_vbo_run(vbo, first, end);
        memset(trspk_vbo_at(vbo, first), 0, (size_t)run * vbo->stride);
        first += run;
    }
}

struct TRSPK_VBO*
trspk_vbo_create(
    uint32_t index_count_hint,
    enum TRSPK_VertexFormat format)
{
    struct TRSPK_VBO* vbo = (struct TRSPK_VBO*)TRSPK_MALLOC(sizeof(struct TRSPK_VBO));
    assert(vbo != NULL);
    memset(vbo, 0, sizeof(struct TRSPK_VBO));

    vbo->format = format;
    vbo->stride = (uint32_t)trspk_vbo_vertex_size(format);
    assert(vbo->stride > 0u);

    if( index_count_hint > 0 )
        trspk_vbo_growby(vbo, index_count_hint);

    return vbo;
}

void
trspk_vbo_growby(
    struct TRSPK_VBO* vbo,
    uint32_t amount)
{
    uint32_t old_count;
    uint32_t new_count;
    assert(vbo);
    if( amount == 0 )
        return;

    old_count = vbo->vertex_count;
    assert(old_count <= UINT32_MAX - amount);
    new_count = old_count + amount;

    trspk_vbo_storage_ensure(vbo, new_count);
    trspk_vbo_zero(vbo, old_count, new_count);

    vbo->vertex_count = new_count;
    /* Only what was added. Marking the whole buffer here widened every
     * caller's dirty span to all of it -- an arena load goes through this --
     * so a renderer's "upload what changed" re-sent its whole retained arena
     * on every model it baked. A GPU buffer that has to grow to hold the new
     * count is the uploader's to re-send whole, and every one does. */
    trspk_vbo_mark_dirty_range(vbo, old_count, amount);
}

void
trspk_vbo_mark_dirty_range(
    struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t count)
{
    uint32_t end;
    uint32_t page_end;
    assert(vbo);
    assert(first <= UINT32_MAX - count);
    if( count == 0u )
        return;
    trspk_flags_set(&vbo->flags, TRSPK_VBO_FLAG_DIRTY);
    if( vbo->dirty_whole )
        return;
    end = first + count;
    page_end = ((end - 1u) >> TRSPK_PAGE_SHIFT) + 1u;
    if( page_end > vbo->dirty_capacity )
    {
        uint32_t capacity = vbo->dirty_capacity ? vbo->dirty_capacity : 8u;
        while( capacity < page_end )
            capacity *= 2u;
        vbo->dirty = (struct TRSPK_VBOSpan*)TRSPK_REALLOC(vbo->dirty, (size_t)capacity * sizeof(*vbo->dirty));
        assert(vbo->dirty);
        vbo->dirty_capacity = capacity;
    }
    for( ; vbo->dirty_pages < page_end; vbo->dirty_pages++ )
        vbo->dirty[vbo->dirty_pages] = (struct TRSPK_VBOSpan){ 0u, 0u };
    for( uint32_t page = first >> TRSPK_PAGE_SHIFT; page < page_end; page++ )
    {
        struct TRSPK_VBOSpan* const span = &vbo->dirty[page];
        uint32_t const page_first = page << TRSPK_PAGE_SHIFT;
        uint32_t const from = first > page_first ? first : page_first;
        uint32_t const to = end - page_first < TRSPK_PAGE_VERTICES ? end : page_first + TRSPK_PAGE_VERTICES;
        if( span->first >= span->end )
            *span = (struct TRSPK_VBOSpan){ from, to };
        else
        {
            span->first = from < span->first ? from : span->first;
            span->end = to > span->end ? to : span->end;
        }
    }
}

bool
trspk_vbo_next_dirty(
    const struct TRSPK_VBO* vbo,
    uint32_t from,
    struct TRSPK_VBOSpan* out)
{
    assert(vbo);
    assert(out);
    if( from >= vbo->vertex_count || !trspk_vbo_is_dirty(vbo) )
        return false;
    *out = (struct TRSPK_VBOSpan){ from, vbo->vertex_count };
    if( vbo->dirty_whole )
        return true;
    out->end = from;
    for( uint32_t page = from >> TRSPK_PAGE_SHIFT; page < vbo->dirty_pages; page++ )
    {
        struct TRSPK_VBOSpan const* const span = &vbo->dirty[page];
        uint32_t const first = span->first > from ? span->first : from;
        uint32_t const end = span->end < vbo->vertex_count ? span->end : vbo->vertex_count;
        if( first >= end )
        {
            if( out->end > out->first )
                break;
            continue;
        }
        if( out->end == out->first )
            out->first = first;
        else if( first != out->end )
            break;
        out->end = end;
    }
    return out->end > out->first;
}

uint32_t
trspk_vbo_place(
    struct TRSPK_VBO* vbo,
    uint32_t cursor,
    uint32_t count)
{
    uint32_t first = cursor;
    uint32_t end;
    assert(vbo);
    assert(count > 0u);
    trspk_check_room("vertices of a model", count, TRSPK_POSE_MAX_VERTICES);
    /* Decided on the index alone, small or paged: a small VBO's vertices
     * become page 0's when it pages, so a pose placed before then must
     * already keep to page 0. */
    if( (first >> TRSPK_PAGE_SHIFT) != ((first + count - 1u) >> TRSPK_PAGE_SHIFT) )
        first = (first & ~TRSPK_PAGE_MASK) + TRSPK_PAGE_VERTICES;
    assert(first <= UINT32_MAX - count);
    end = first + count;
    trspk_vbo_storage_ensure(vbo, end);
    if( end > vbo->vertex_count )
    {
        /* The page tail a pose skipped is zeroed too: an upload of the span
         * sends it, and sends defined bytes. */
        trspk_vbo_zero(vbo, vbo->vertex_count, end);
        vbo->vertex_count = end;
    }
    trspk_vbo_mark_dirty_range(vbo, first, count);
    return first;
}

uint32_t
trspk_vbo_append(
    struct TRSPK_VBO* vbo,
    uint32_t count)
{
    assert(vbo);
    return trspk_vbo_place(vbo, vbo->vertex_count, count);
}

void
trspk_vbo_reserve(
    struct TRSPK_VBO* vbo,
    uint32_t capacity)
{
    assert(vbo);
    trspk_vbo_storage_ensure(vbo, capacity);
}

void
trspk_vbo_ensure_capacity(
    struct TRSPK_VBO* vbo,
    uint32_t min_vertex_count)
{
    if( vbo->vertex_count >= min_vertex_count )
        return;

    trspk_vbo_growby(vbo, min_vertex_count - vbo->vertex_count);
}

void
trspk_vbo_move(
    struct TRSPK_VBO* vbo,
    uint32_t dst,
    uint32_t src,
    uint32_t count)
{
    assert(vbo);
    if( count == 0u || dst == src )
        return;
    memmove(
        trspk_vbo_span(vbo, dst, count),
        trspk_vbo_span(vbo, src, count),
        (size_t)count * vbo->stride);
}

uint32_t
trspk_vbo_trim_pages(struct TRSPK_VBO* vbo)
{
    uint32_t keep;
    uint32_t released = 0u;
    assert(vbo);
    if( !vbo->pages )
        return 0u;
    keep = (uint32_t)(((uint64_t)vbo->vertex_count + TRSPK_PAGE_MASK) >> TRSPK_PAGE_SHIFT);
    if( keep == 0u )
        keep = 1u;
    while( vbo->page_count > keep )
    {
        vbo->page_count--;
        TRSPK_PageFree(vbo->pages[vbo->page_count]);
        vbo->pages[vbo->page_count] = NULL;
        released++;
    }
    vbo->capacity = vbo->page_count << TRSPK_PAGE_SHIFT;
    return released;
}

void
trspk_vbo_release(struct TRSPK_VBO* vbo)
{
    assert(vbo);
    if( vbo->pages )
    {
        for( uint32_t i = 0u; i < vbo->page_count; i++ )
            if( vbo->pages[i] )
                TRSPK_PageFree(vbo->pages[i]);
        TRSPK_FREE(vbo->pages);
    }
    TRSPK_FREE(vbo->small);
    TRSPK_FREE(vbo->dirty);
    vbo->dirty = NULL;
    vbo->dirty_capacity = 0u;
    vbo->pages = NULL;
    vbo->page_count = 0u;
    vbo->page_table_capacity = 0u;
    vbo->small = NULL;
    vbo->vertex_count = 0u;
    vbo->capacity = 0u;
    trspk_vbo_clear_dirty(vbo);
}

void
trspk_vbo_free(struct TRSPK_VBO* vbo)
{
    if( vbo == NULL )
        return;
    trspk_vbo_release(vbo);
    TRSPK_FREE(vbo);
}

void
trspk_vbo_reset(struct TRSPK_VBO* vbo)
{
    assert(vbo);

    vbo->vertex_count = 0u;
    trspk_vbo_set_dirty(vbo);
}
