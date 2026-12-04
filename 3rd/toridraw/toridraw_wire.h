#ifndef TORIDRAW_WIRE_H
#define TORIDRAW_WIRE_H

/*
 * A byte stream for a world scene's PARTS: what the world rebuild's worker
 * half (src/taskworker/taskworker_world_rebuild.c) writes and its client
 * reads back into a scene of its own. The writer and the reader are one build,
 * so this is not a file format: no versions, no endianness, plain struct
 * bytes where a struct holds no pointer.
 *
 * Writing is two passes over the same function: COUNT (no buffer, only the
 * size grows) and then WRITE into a block of exactly that size, so a part is
 * one allocation with no copy to frame it.
 *
 * Reading asserts every bound: a part that does not parse is the pair's bug.
 */

#include "toridraw_types.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct ToriDraw_WireOut
{
    /* NULL: the counting pass. */
    uint8_t* base;
    size_t cap;
    size_t at;
    /* ToriDraw_WireOutWindow: `base` holds the stream's bytes [from, from +
     * cap) and every other byte is counted, not written. */
    size_t from;
    int window;
};

struct ToriDraw_WireIn
{
    uint8_t const* base;
    size_t size;
    size_t at;
};

static inline void
ToriDraw_WireOutCount(struct ToriDraw_WireOut* out)
{
    assert(out);
    out->base = NULL;
    out->cap = 0;
    out->at = 0;
    out->from = 0;
    out->window = 0;
}

static inline void
ToriDraw_WireOutInto(
    struct ToriDraw_WireOut* out,
    void* block,
    size_t cap)
{
    assert(out);
    assert(block || cap == 0);
    out->base = (uint8_t*)block;
    out->cap = cap;
    out->at = 0;
    out->from = 0;
    out->window = 0;
}

/* Write one slice of a stream: `block` gets the bytes [from, from + cap) of
 * what the writer puts, and the writer runs the whole stream (a stream too
 * big for one block is written slice by slice, each pass ending at the same
 * `at`). */
static inline void
ToriDraw_WireOutWindow(
    struct ToriDraw_WireOut* out,
    void* block,
    size_t from,
    size_t cap)
{
    assert(out);
    assert(block);
    assert(cap > 0);
    out->base = (uint8_t*)block;
    out->cap = cap;
    out->at = 0;
    out->from = from;
    out->window = 1;
}

static inline void
ToriDraw_WirePut(
    struct ToriDraw_WireOut* out,
    void const* bytes,
    size_t n)
{
    assert(out);
    if( n == 0 )
        return;
    assert(bytes);
    if( out->base && !out->window )
    {
        assert(out->at + n <= out->cap);
        memcpy(out->base + out->at, bytes, n);
    }
    else if( out->base && out->at + n > out->from && out->at < out->from + out->cap )
    {
        size_t const lo = out->at > out->from ? out->at : out->from;
        size_t const hi = out->at + n < out->from + out->cap ? out->at + n : out->from + out->cap;

        memcpy(out->base + (lo - out->from), (uint8_t const*)bytes + (lo - out->at), hi - lo);
    }
    out->at += n;
}

static inline void
ToriDraw_WirePutI32(
    struct ToriDraw_WireOut* out,
    int32_t v)
{
    ToriDraw_WirePut(out, &v, sizeof(v));
}

static inline void
ToriDraw_WirePutI64(
    struct ToriDraw_WireOut* out,
    int64_t v)
{
    ToriDraw_WirePut(out, &v, sizeof(v));
}

/* An optional array: a presence flag, then its bytes. */
static inline void
ToriDraw_WirePutArray(
    struct ToriDraw_WireOut* out,
    void const* bytes,
    size_t n)
{
    ToriDraw_WirePutI32(out, bytes ? 1 : 0);
    if( bytes )
        ToriDraw_WirePut(out, bytes, n);
}

static inline void
ToriDraw_WireIn(
    struct ToriDraw_WireIn* in,
    void const* bytes,
    size_t size)
{
    assert(in);
    assert(bytes || size == 0);
    in->base = (uint8_t const*)bytes;
    in->size = size;
    in->at = 0;
}

static inline void const*
ToriDraw_WireTake(
    struct ToriDraw_WireIn* in,
    size_t n)
{
    void const* p;

    assert(in);
    assert(in->at + n <= in->size);
    p = in->base + in->at;
    in->at += n;
    return p;
}

static inline void
ToriDraw_WireGet(
    struct ToriDraw_WireIn* in,
    void* dst,
    size_t n)
{
    if( n == 0 )
        return;
    assert(dst);
    memcpy(dst, ToriDraw_WireTake(in, n), n);
}

static inline int32_t
ToriDraw_WireGetI32(struct ToriDraw_WireIn* in)
{
    int32_t v;

    ToriDraw_WireGet(in, &v, sizeof(v));
    return v;
}

static inline int64_t
ToriDraw_WireGetI64(struct ToriDraw_WireIn* in)
{
    int64_t v;

    ToriDraw_WireGet(in, &v, sizeof(v));
    return v;
}

/* The optional array ToriDraw_WirePutArray wrote: a TORIDRAW_MALLOC copy of
 * `n` bytes, or NULL when it was absent (or `n` is 0). */
void*
ToriDraw_WireGetArray(
    struct ToriDraw_WireIn* in,
    size_t n);

/* ---- models ------------------------------------------------------------------ */

/*
 * A model's face types: count, flags, then the words (or none). Read back as
 * words of its own -- a part carries no sharing; the store re-shares a clone's
 * words with its template on arrival (ToriDraw_SharedFacesStoreLend).
 */
void
ToriDraw_WireFaceInfosPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_FaceInfos fi);

struct ToriDraw_FaceInfos
ToriDraw_WireFaceInfosGet(struct ToriDraw_WireIn* in);

/*
 * A whole ToriDraw_Model as it stands, every array it holds (the geometry, the
 * bind pose, normals, bones, animaya). The geometry read back is the model's
 * own (kind MODEL), its arrays one allocation each -- except a model that was
 * carved from one block (arrays_block, a terrain tile), which is carved again.
 * HD models never reach a scene part (asserted).
 */
void
ToriDraw_WireModelPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model);

struct ToriDraw_Model*
ToriDraw_WireModelGet(struct ToriDraw_WireIn* in);

/*
 * A lent-faces placement's own half: every array but the
 * TORIDRAW_SHARED_FACE_FIELDS ones, which the reader leaves NULL for the
 * store to lend (ToriDraw_SharedFacesStoreLend).
 */
void
ToriDraw_WireModelPutPrivate(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model);

struct ToriDraw_Model*
ToriDraw_WireModelGetPrivate(struct ToriDraw_WireIn* in);

#endif
