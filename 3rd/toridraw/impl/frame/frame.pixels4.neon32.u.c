#ifndef TORIDRAW_IMPL_FRAME_PIXELS4_NEON32_U_C
#define TORIDRAW_IMPL_FRAME_PIXELS4_NEON32_U_C

/* The A32 lane. See frame.pixels4.dispatch.h. */

#include <arm_neon.h>

struct FramePixels4
{
    uint32x4_t v;
};

FRAME_INLINE struct FramePixels4
frame_pixels4_load(const toripixel_t* from)
{
    return (struct FramePixels4){ vld1q_u32((const uint32_t*)from) };
}

FRAME_INLINE void
frame_pixels4_store(toripixel_t* to, struct FramePixels4 p)
{
    vst1q_u32((uint32_t*)to, p.v);
}

FRAME_INLINE struct FramePixels4
frame_pixels4_splat(int colour)
{
    return (struct FramePixels4){ vdupq_n_u32((uint32_t)colour) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_of(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return (struct FramePixels4){ (uint32x4_t){ a, b, c, d } };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_mask(unsigned int bits)
{
    return (struct FramePixels4){ vld1q_u32(g_frame_mask4[bits]) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_and(struct FramePixels4 a, struct FramePixels4 b)
{
    return (struct FramePixels4){ vandq_u32(a.v, b.v) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_select(struct FramePixels4 mask, struct FramePixels4 yes, struct FramePixels4 no)
{
    return (struct FramePixels4){ vbslq_u32(mask.v, yes.v, no.v) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_shade(struct FramePixels4 texels, int shade)
{
    uint8x16_t const t = vreinterpretq_u8_u32(texels.v);
    uint16_t const by = (uint16_t)shade;
    uint16x8_t const low = vmulq_n_u16(vmovl_u8(vget_low_u8(t)), by);
    uint16x8_t const high = vmulq_n_u16(vmovl_u8(vget_high_u8(t)), by);
    return (struct FramePixels4){ vreinterpretq_u32_u8(
        vcombine_u8(vshrn_n_u16(low, 8), vshrn_n_u16(high, 8))) };
}

FRAME_INLINE struct FramePixels4
frame_pixels4_not_zero(struct FramePixels4 texels)
{
    return (struct FramePixels4){ vtstq_u32(texels.v, texels.v) };
}

FRAME_INLINE unsigned int
frame_pixels4_bits(struct FramePixels4 mask)
{
    static const uint32_t weights[4] = { 1, 2, 4, 8 };
    uint32x4_t const v = vandq_u32(mask.v, vld1q_u32(weights));
    uint32x2_t const pair = vadd_u32(vget_low_u32(v), vget_high_u32(v));
    return vget_lane_u32(vpadd_u32(pair, pair), 0);
}

FRAME_INLINE struct FramePixels4
frame_pixels4_blend(struct FramePixels4 under, uint32_t weight, uint32_t add)
{
    uint32x4_t const red_blue = vdupq_n_u32(0xFF00FF), green = vdupq_n_u32(0xFF00);
    uint32x4_t const rb = vshrq_n_u32(vmulq_n_u32(vandq_u32(under.v, red_blue), weight), 8);
    uint32x4_t const g = vshrq_n_u32(vmulq_n_u32(vandq_u32(under.v, green), weight), 8);
    return (struct FramePixels4){ vaddq_u32(
        vaddq_u32(vandq_u32(rb, red_blue), vandq_u32(g, green)), vdupq_n_u32(add)) };
}

#endif
