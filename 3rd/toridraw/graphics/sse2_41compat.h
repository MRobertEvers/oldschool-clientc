#ifndef SSE2_41COMPAT_H
#define SSE2_41COMPAT_H

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

#if defined(__SSE4_1__)
#include <smmintrin.h>

static inline __m128i
mullo_epi32_sse4_1(__m128i a, __m128i b)
{
    return _mm_mullo_epi32(a, b);
}

#else // __SSE2__
#include <emmintrin.h>

static inline __m128i
mullo_epi32_sse2(__m128i a, __m128i b)
{
    __m128i tmp1 = _mm_mul_epu32(a, b);                                       // a0*b0, a2*b2
    __m128i tmp2 = _mm_mul_epu32(_mm_srli_si128(a, 4), _mm_srli_si128(b, 4)); // a1*b1, a3*b3

    return _mm_unpacklo_epi32(
        _mm_shuffle_epi32(tmp1, _MM_SHUFFLE(0, 0, 2, 0)),
        _mm_shuffle_epi32(tmp2, _MM_SHUFFLE(0, 0, 2, 0)));
}
// static inline __m128i
// mullo_epi32_sse2(__m128i a, __m128i b)
// {
//     __m128i tmp1 = _mm_mul_epu32(a, b);                                       // a0*b0, a2*b2
//     __m128i tmp2 = _mm_mul_epu32(_mm_srli_si128(a, 4), _mm_srli_si128(b, 4)); // a1*b1, a3*b3

//     return _mm_unpacklo_epi32(
//         _mm_shuffle_epi32(tmp1, _MM_SHUFFLE(0, 0, 2, 0)),
//         _mm_shuffle_epi32(tmp2, _MM_SHUFFLE(0, 0, 2, 0)));
// }

#endif

/**
 * _mm_cvttps_epi32, except that Emscripten's is a loop over the four values with
 * three range tests in each. WebAssembly has the conversion as one instruction.
 *
 * They differ only on a value no int can hold: this one gives the nearest int,
 * x86 gives INT_MIN. A caller must not depend on which.
 */
static inline __m128i
projection_cvttps_epi32(__m128 v)
{
#if defined(__wasm_simd128__)
    return (__m128i)wasm_i32x4_trunc_sat_f32x4((v128_t)v);
#else
    return _mm_cvttps_epi32(v);
#endif
}

static inline __m128i
projection_cvtepi16_epi32_lo64(__m128i v)
{
    __m128i sign = _mm_cmpgt_epi16(_mm_setzero_si128(), v);
    return _mm_unpacklo_epi16(v, sign);
}

static inline __m128i
mullo_epi32_sse(__m128i a, __m128i b)
{
#if defined(__SSE4_1__)
    return mullo_epi32_sse4_1(a, b);
#else
    return mullo_epi32_sse2(a, b);
#endif
}

#endif
