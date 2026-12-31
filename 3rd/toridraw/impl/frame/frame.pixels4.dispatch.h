#ifndef TORIDRAW_IMPL_FRAME_PIXELS4_DISPATCH_H
#define TORIDRAW_IMPL_FRAME_PIXELS4_DISPATCH_H

/*
 * Four pixels at a time, for the frame kernels. A lane supplies:
 *
 *   struct FramePixels4                        four 32-bit pixels
 *   frame_pixels4_load / _store                unaligned
 *   frame_pixels4_splat(colour)
 *   frame_pixels4_of(a, b, c, d)
 *   frame_pixels4_mask(bits)                   bit k set: pixel k all ones
 *   frame_pixels4_and(a, b)
 *   frame_pixels4_select(mask, yes, no)
 *   frame_pixels4_shade(texels, shade)         toritexel_shade_blend; shade 0..255
 *   frame_pixels4_not_zero(texels)             a mask
 *   frame_pixels4_bits(mask)                   the inverse of _mask
 *   frame_pixels4_blend(under, weight, add)    alpha_blend's: each channel of
 *                                              under * weight / 256, plus add
 */

#include "graphics/pixel_format.h"

#include <stdint.h>
#include <string.h>

#define FRAME_INLINE static inline __attribute__((always_inline))

static const uint32_t g_frame_mask4[16][4] __attribute__((aligned(16))) = {
#define FRAME_MASK4(n)                                                                             \
    { (n) & 1 ? ~0u : 0u, (n) & 2 ? ~0u : 0u, (n) & 4 ? ~0u : 0u, (n) & 8 ? ~0u : 0u }
    FRAME_MASK4(0),  FRAME_MASK4(1),  FRAME_MASK4(2),  FRAME_MASK4(3),
    FRAME_MASK4(4),  FRAME_MASK4(5),  FRAME_MASK4(6),  FRAME_MASK4(7),
    FRAME_MASK4(8),  FRAME_MASK4(9),  FRAME_MASK4(10), FRAME_MASK4(11),
    FRAME_MASK4(12), FRAME_MASK4(13), FRAME_MASK4(14), FRAME_MASK4(15),
#undef FRAME_MASK4
};

#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(NEON_DISABLED)
#include "impl/frame/frame.pixels4.neon64.u.c"
#elif defined(__ARM_NEON) && !defined(__aarch64__) && !defined(NEON_DISABLED)
#include "impl/frame/frame.pixels4.neon32.u.c"
#elif defined(__SSE2__) && !defined(SSE2_DISABLED)
#include "impl/frame/frame.pixels4.sse2.u.c"
#else
#include "impl/frame/frame.pixels4.scalar.u.c"
#endif

#endif
