/*
 * A stream that owns its block (toridraw_wire.h): apart from the codecs, for a
 * program that writes one and links no model code.
 */
#include "toridraw_alloc.h"
#include "toridraw_wire.h"

#include <assert.h>
#include <string.h>

void
ToriDraw_WireOutGrow(
    struct ToriDraw_WireOut* out,
    size_t cap)
{
    assert(out);
    assert(cap > 0);
    *out = (struct ToriDraw_WireOut){ .base = TORIDRAW_MALLOC(cap), .cap = cap, .grows = 1 };
    assert(out->base);
}

void
ToriDraw_WireOutFree(struct ToriDraw_WireOut* out)
{
    assert(out);
    if( out->grows )
        TORIDRAW_FREE(out->base);
    memset(out, 0, sizeof(*out));
}

void
ToriDraw_WireOutMore(
    struct ToriDraw_WireOut* out,
    size_t n)
{
    assert(out->grows && "a block of the size that was counted");
    while( out->at + n > out->cap )
        out->cap *= 2;
    out->base = TORIDRAW_REALLOC(out->base, out->cap);
    assert(out->base);
}
