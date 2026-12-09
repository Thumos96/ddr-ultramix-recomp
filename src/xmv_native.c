/*
 * xmv_native.c -- the movie decoder's hot loops, native.
 *
 * The dance and menu backgrounds are XMV movies, decoded by the XDK's own
 * XMV library (section XMV, 0x000D36E0..) on the game's main thread. Lifted,
 * its MMX/SSE loops cost ~19% of the main thread on Challenge Mode's menus
 * at 360 fps, and the frames that decode a picture run past their slot.
 * These are the same loops written natively, to give the same bytes: each
 * is checked against the lifted original with RECOMP_XMV_CHECK=1 (both run,
 * every output byte compared, a count printed).
 *
 * 1. Picture to texture, 32-bit (sub_000D4C8E, with its per-macroblock
 *    sub_000D4A8F): YUV 4:2:0 macroblock planes to the movie surface in
 *    format 0x12 (LIN_A8R8G8B8), the format this game uses.
 */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <emmintrin.h>

extern ptrdiff_t g_xbox_mem_offset;
#define HOST(va) ((uint8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

/* ---- 1. YUV to A8R8G8B8 ----------------------------------------------
 *
 * sub_000D4A8F's arithmetic, per 4 pixels of a row (the constants are the
 * ones sub_000D4C8E loads into mm5..mm7 and xmm4..xmm7):
 *   Y' = (y - 16) * 38139                  pmaddwd, exact in int32
 *   Yf = (float)Y'                          cvtpi2ps, exact (< 2^24)
 *   B = U*k4 + Yf;  R = V*k7 + Yf;  G = (Yf + V*k5) + U*k6   (mulps/addps)
 *   each: cvtps2pi (round to nearest), >> 15 (psrad), clamp 0..255
 *   (packssdw then packuswb); pixel = 0xFF000000 | R<<16 | G<<8 | B
 * with U, V = (float)(byte - 128). Pixels 0,1 of each 4 take chroma sample
 * 0, pixels 2,3 sample 1; rows 2k and 2k+1 share a chroma row. */

static __m128 k_from_bits(uint32_t bits)
{
    float f;
    memcpy(&f, &bits, 4);
    return _mm_set1_ps(f);
}

static __m128i clamp_component(__m128 x)
{
    __m128i i = _mm_srai_epi32(_mm_cvtps_epi32(x), 15);
    i = _mm_packs_epi32(i, i);                      /* to int16, saturating */
    i = _mm_packus_epi16(i, i);                     /* to 0..255 */
    return _mm_unpacklo_epi16(_mm_unpacklo_epi8(i, _mm_setzero_si128()), _mm_setzero_si128());
}

/* 4 pixels: y[0..3], chroma (u0,u1) and (v0,v1) as bytes. */
static void four_pixels(const uint8_t *y, int u0, int u1, int v0, int v1, uint32_t *out)
{
    static __m128 k4, k5, k6, k7;
    static int init;
    __m128 yf, uf, vf, b, r, g;
    __m128i pix;

    if (!init) {
        k4 = k_from_bits(0x47812700u);
        k5 = k_from_bits(0xC6D02000u);
        k6 = k_from_bits(0xC6483000u);
        k7 = k_from_bits(0x474C4A00u);
        init = 1;
    }
    yf = _mm_cvtepi32_ps(_mm_setr_epi32((y[0] - 16) * 38139, (y[1] - 16) * 38139,
                                        (y[2] - 16) * 38139, (y[3] - 16) * 38139));
    uf = _mm_setr_ps((float)(u0 - 128), (float)(u0 - 128), (float)(u1 - 128), (float)(u1 - 128));
    vf = _mm_setr_ps((float)(v0 - 128), (float)(v0 - 128), (float)(v1 - 128), (float)(v1 - 128));
    b = _mm_add_ps(_mm_mul_ps(uf, k4), yf);
    r = _mm_add_ps(_mm_mul_ps(vf, k7), yf);
    g = _mm_add_ps(_mm_add_ps(yf, _mm_mul_ps(vf, k5)), _mm_mul_ps(uf, k6));
    pix = _mm_or_si128(_mm_set1_epi32((int)0xFF000000u),
          _mm_or_si128(clamp_component(b),
          _mm_or_si128(_mm_slli_epi32(clamp_component(g), 8),
                       _mm_slli_epi32(clamp_component(r), 16))));
    _mm_storeu_si128((__m128i *)out, pix);
}

/* One 16x16 macroblock (sub_000D4A8F). */
static void mb_argb(const uint8_t *y, const uint8_t *u, const uint8_t *v,
                    uint32_t ystride, uint32_t uvstride, uint8_t *dst, uint32_t pitch)
{
    int row, half;

    for (row = 0; row < 16; row += 2)
        for (half = 0; half < 2; half++) {
            const uint8_t *yy = y + row * ystride + half * 8;
            const uint8_t *uu = u + (row / 2) * uvstride + half * 4;
            const uint8_t *vv = v + (row / 2) * uvstride + half * 4;
            uint32_t *o0 = (uint32_t *)(dst + row * pitch) + half * 8;
            uint32_t *o1 = (uint32_t *)(dst + (row + 1) * pitch) + half * 8;

            four_pixels(yy, uu[0], uu[1], vv[0], vv[1], o0);
            four_pixels(yy + ystride, uu[0], uu[1], vv[0], vv[1], o1);
            four_pixels(yy + 4, uu[2], uu[3], vv[2], vv[3], o0 + 4);
            four_pixels(yy + ystride + 4, uu[2], uu[3], vv[2], vv[3], o1 + 4);
        }
}

/* sub_000D4C8E(mb_cols, mb_rows, Y, U, V, width, height, bits, pitch): the
 * whole picture, macroblock by macroblock; the last column and row are
 * converted into a 16x16 block and cropped to width and height. */
void ddr_xmv_argb(uint32_t mbx, uint32_t mby, const uint8_t *y, const uint8_t *u,
                  const uint8_t *v, uint32_t width, uint32_t height, uint8_t *dst,
                  uint32_t pitch)
{
    uint32_t ystride = mbx * 16, uvstride = mbx * 8;
    uint32_t crop_r = mbx * 16 - width, crop_b = mby * 16 - height;
    uint32_t r, c;
    uint32_t block[16 * 16];

    for (r = 0; r < mby; r++)
        for (c = 0; c < mbx; c++) {
            const uint8_t *yy = y + r * 16 * ystride + c * 16;
            const uint8_t *uu = u + r * 8 * uvstride + c * 8;
            const uint8_t *vv = v + r * 8 * uvstride + c * 8;
            uint8_t *o = dst + r * 16 * pitch + c * 64;
            int last_c = c + 1 == mbx, last_r = r + 1 == mby;

            if ((last_c && crop_r) || (last_r && crop_b)) {
                uint32_t cols = last_c ? 16 - crop_r : 16;
                uint32_t rows = last_r ? 16 - crop_b : 16, k;

                mb_argb(yy, uu, vv, ystride, uvstride, (uint8_t *)block, 64);
                for (k = 0; k < rows; k++)
                    memcpy(o + k * pitch, block + k * 16, cols * 4);
            } else {
                mb_argb(yy, uu, vv, ystride, uvstride, o, pitch);
            }
        }
}
