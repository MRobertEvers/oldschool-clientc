#ifndef TORIDRAW_IMPL_FRAME_PIXELS4_SSE2_U_C
#define TORIDRAW_IMPL_FRAME_PIXELS4_SSE2_U_C

/* The SSE2 lane, and AVX's: nothing wider than four pixels pays here. See
 * frame.pixels4.dispatch.h. */

#include <emmintrin.h>

struct FramePixels4
{
    __m128i v;
};

FRAME_INLINE struct FramePixels4
frame_pixels4_load(const toripixel_t* from)
{
    return (struct FramePixels4){ _mm_loadu_si128((const __m128i*)from) };
}

FRAME_INLINE void
frame_pixels4_store(toripixel_t* to, struct FramePixels4 p)
{
    _mm_storeu_si128((__m128i*)to, p.v);
}

FRAME_INLINE struct FramePixels4
frame_pixels4_splat(int colour)
{
    return (struct FramePixels4){ _mm_set1_epi32(colour) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_of(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return (struct FramePixels4){ _mm_setr_epi32((int)a, (int)b, (int)c, (int)d) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_mask(unsigned int bits)
{
    return (struct FramePixels4){ _mm_load_si128((const __m128i*)g_frame_mask4[bits]) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_and(struct FramePixels4 a, struct FramePixels4 b)
{
    return (struct FramePixels4){ _mm_and_si128(a.v, b.v) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_select(struct FramePixels4 mask, struct FramePixels4 yes, struct FramePixels4 no)
{
    return (struct FramePixels4){ _mm_or_si128(
        _mm_and_si128(mask.v, yes.v), _mm_andnot_si128(mask.v, no.v)) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_shade(struct FramePixels4 texels, int shade)
{
    __m128i const zero = _mm_setzero_si128();
    __m128i const by = _mm_set1_epi16((short)shade);
    __m128i const low = _mm_mullo_epi16(_mm_unpacklo_epi8(texels.v, zero), by);
    __m128i const high = _mm_mullo_epi16(_mm_unpackhi_epi8(texels.v, zero), by);
    return (struct FramePixels4){ _mm_packus_epi16(
        _mm_srli_epi16(low, 8), _mm_srli_epi16(high, 8)) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_not_zero(struct FramePixels4 texels)
{
    __m128i const is_zero = _mm_cmpeq_epi32(texels.v, _mm_setzero_si128());
    return (struct FramePixels4){ _mm_xor_si128(is_zero, _mm_set1_epi32(-1)) };
}

FRAME_INLINE unsigned int
frame_pixels4_bits(struct FramePixels4 mask)
{
    return (unsigned int)_mm_movemask_ps(_mm_castsi128_ps(mask.v));
}

FRAME_INLINE struct FramePixels4
frame_pixels4_blend(struct FramePixels4 under, uint32_t weight, uint32_t add)
{
    /* A channel times a weight fits sixteen bits, so 16-bit lanes give what the
     * 32-bit arithmetic does. */
    __m128i const by = _mm_set1_epi16((short)weight);
    __m128i const rb = _mm_srli_epi16(
        _mm_mullo_epi16(_mm_and_si128(under.v, _mm_set1_epi32(0xFF00FF)), by), 8);
    __m128i const green = _mm_and_si128(_mm_srli_epi32(under.v, 8), _mm_set1_epi32(0xFF));
    __m128i const g = _mm_and_si128(_mm_mullo_epi16(green, by), _mm_set1_epi32(0xFF00));
    return (struct FramePixels4){ _mm_add_epi32(
        _mm_add_epi32(rb, g), _mm_set1_epi32((int)add)) };
}

#endif
