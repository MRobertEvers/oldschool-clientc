#ifndef TORIDRAW_IMPL_FRAME_PIXELS4_SCALAR_U_C
#define TORIDRAW_IMPL_FRAME_PIXELS4_SCALAR_U_C

/* The reference, and the lane of a machine without one. See
 * frame.pixels4.dispatch.h. */

struct FramePixels4
{
    uint32_t v[4];
};

FRAME_INLINE struct FramePixels4
frame_pixels4_load(const toripixel_t* from)
{
    struct FramePixels4 p;
    memcpy(p.v, from, sizeof(p.v));
    return p;
}

FRAME_INLINE void
frame_pixels4_store(toripixel_t* to, struct FramePixels4 p)
{
    memcpy(to, p.v, sizeof(p.v));
}

FRAME_INLINE struct FramePixels4
frame_pixels4_of(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return (struct FramePixels4){ { a, b, c, d } };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_splat(int colour)
{
    uint32_t const c = (uint32_t)colour;
    return frame_pixels4_of(c, c, c, c);
}

FRAME_INLINE struct FramePixels4
frame_pixels4_mask(unsigned int bits)
{
    const uint32_t* const m = g_frame_mask4[bits];
    return frame_pixels4_of(m[0], m[1], m[2], m[3]);
}

FRAME_INLINE struct FramePixels4
frame_pixels4_and(struct FramePixels4 a, struct FramePixels4 b)
{
    for( int i = 0; i < 4; i++ )
        a.v[i] &= b.v[i];
    return a;
}

FRAME_INLINE struct FramePixels4
frame_pixels4_select(struct FramePixels4 mask, struct FramePixels4 yes, struct FramePixels4 no)
{
    for( int i = 0; i < 4; i++ )
        no.v[i] = (yes.v[i] & mask.v[i]) | (no.v[i] & ~mask.v[i]);
    return no;
}

FRAME_INLINE struct FramePixels4
frame_pixels4_shade(struct FramePixels4 texels, int shade)
{
    for( int i = 0; i < 4; i++ )
        texels.v[i] = (uint32_t)toritexel_shade_blend((int)texels.v[i], shade);
    return texels;
}

FRAME_INLINE struct FramePixels4
frame_pixels4_not_zero(struct FramePixels4 texels)
{
    for( int i = 0; i < 4; i++ )
        texels.v[i] = texels.v[i] ? ~0u : 0u;
    return texels;
}

FRAME_INLINE unsigned int
frame_pixels4_bits(struct FramePixels4 mask)
{
    return (mask.v[0] & 1) | (mask.v[1] & 2) | (mask.v[2] & 4) | (mask.v[3] & 8);
}

FRAME_INLINE struct FramePixels4
frame_pixels4_blend(struct FramePixels4 under, uint32_t weight, uint32_t add)
{
    for( int i = 0; i < 4; i++ )
        under.v[i] = ((((under.v[i] & 0xFF00FF) * weight) >> 8) & 0xFF00FF) +
                     ((((under.v[i] & 0xFF00) * weight) >> 8) & 0xFF00) + add;
    return under;
}

#endif
