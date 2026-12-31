#ifndef TORIDRAW_WIRE_H
#define TORIDRAW_WIRE_H

/*
 * A byte stream for a scene that is made in one address space and drawn in
 * another (src/engine/world_builder/world_wire_parts.h). The writer and the
 * reader are one build, so this is not a file format: no versions, no
 * endianness, plain struct bytes where a struct holds no pointer.
 *
 * Writing is into a block that grows (ToriDraw_WireOutGrow), or two passes over
 * the same function: COUNT, only the size grows, and then into a block of
 * exactly that size.
 *
 * Reading asserts every bound: a stream that does not parse is a bug.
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
    /* `base` is its own, and made larger when it is full. */
    int grows;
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
    out->grows = 0;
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
    out->grows = 0;
}

/* Into a block of its own; ToriDraw_WireOutFree is its end. */
void
ToriDraw_WireOutGrow(
    struct ToriDraw_WireOut* out,
    size_t cap);

/* Accepts one that was only zeroed. */
void
ToriDraw_WireOutFree(struct ToriDraw_WireOut* out);

/* Room for `n` more. */
void
ToriDraw_WireOutMore(
    struct ToriDraw_WireOut* out,
    size_t n);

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
    if( out->base )
    {
        if( out->at + n > out->cap )
            ToriDraw_WireOutMore(out, n);
        memcpy(out->base + out->at, bytes, n);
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
 * words of its own -- a stream carries no sharing.
 */
void
ToriDraw_WireFaceInfosPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_FaceInfos fi);

struct ToriDraw_FaceInfos
ToriDraw_WireFaceInfosGet(struct ToriDraw_WireIn* in);

/* A model's cold block, or that it has none. The rest of the model is there. */
void
ToriDraw_WireColdPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model);

void
ToriDraw_WireColdGet(
    struct ToriDraw_WireIn* in,
    struct ToriDraw_Model* model);

/*
 * A whole ToriDraw_Model as it stands, every array it holds (the geometry, the
 * bind pose, normals, bones, animaya). The geometry read back is the model's
 * own (kind MODEL), its arrays one allocation each -- except a model that was
 * carved from one block (arrays_block, a terrain tile), which is carved again.
 * HD models never go over a wire (asserted).
 */
void
ToriDraw_WireModelPut(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model);

struct ToriDraw_Model*
ToriDraw_WireModelGet(struct ToriDraw_WireIn* in);

/*
 * A lent-faces placement's own half: every array but the
 * TORIDRAW_SHARED_FACE_FIELDS ones, which the reader leaves NULL.
 */
void
ToriDraw_WireModelPutPrivate(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Model const* model);

struct ToriDraw_Model*
ToriDraw_WireModelGetPrivate(struct ToriDraw_WireIn* in);

/* `sum`, and in it all that is drawn of the model, as one reads it: whether its arrays
 * are its own, shared or lent is nothing to it. */
uint64_t
ToriDraw_WireModelContent(
    uint64_t sum,
    struct ToriDraw_Model const* model);

/* The same of any bytes. */
uint64_t
ToriDraw_WireContent(
    uint64_t sum,
    void const* bytes,
    size_t size);

#endif
