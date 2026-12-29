/* The movie player's inner loops (CRI Sofdec, MPEG-1), native: vita/hle.txt. Every byte is what the game's code writes;
 * SR_MOVIECHECK=1 runs both and compares. A quantizer (GQR) set differently than the player does it: the game's code. */
#include <stdlib.h>
#include "runtime.h"
#include "geostat.h"

#ifdef __ARM_NEON
#include <arm_neon.h>
typedef float32x4_t F4;
typedef int32x4_t I4;
typedef int16x8_t S8;
#define ADD(a, b) vaddq_f32(a, b)
#define SUB(a, b) vsubq_f32(a, b)
#define MUL(a, k) vmulq_f32(a, vdupq_n_f32(k))
#define TRUNC(a) vcvtq_s32_f32(a)
#define PACK16(a, b) vcombine_s16(vqmovn_s32(a), vqmovn_s32(b))
#define ADDS16(a, b) vqaddq_s16(a, b)
static inline F4 ld_be32(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
static inline S8 ld_be16(const uint8_t* p) { return vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(p))); }
static inline void st_be16(uint8_t* p, S8 v) { vst1q_u8(p, vrev16q_u8(vreinterpretq_u8_s16(v))); }
static inline S8 ld_u8(const uint8_t* p) { return vreinterpretq_s16_u16(vmovl_u8(vld1_u8(p))); }
static inline S8 ld_mean(const uint8_t* p, const uint8_t* q) { return vreinterpretq_s16_u16(vmovl_u8(vrhadd_u8(vld1_u8(p), vld1_u8(q)))); }
static inline void st_u8(uint8_t* p, S8 v) { vst1_u8(p, vqmovun_s16(v)); }
static inline F4 lo_lo(F4 a, F4 b) { return vcombine_f32(vget_low_f32(a), vget_low_f32(b)); }
static inline F4 hi_hi(F4 a, F4 b) { return vcombine_f32(vget_high_f32(a), vget_high_f32(b)); }
static inline F4 zip_lo(F4 a, F4 b) { return vzipq_f32(a, b).val[0]; }
static inline F4 zip_hi(F4 a, F4 b) { return vzipq_f32(a, b).val[1]; }
static inline F4 half_away(F4 a) {  /* a + (a >= 0 ? .5 : -.5) */
    return vaddq_f32(a, vbslq_f32(vcgeq_f32(a, vdupq_n_f32(0)), vdupq_n_f32(.5f), vdupq_n_f32(-.5f)));
}
/* eight bytes minus a bias, as floats */
static inline void ld_floats(const uint8_t* p, int bias, F4* a, F4* b) {
    int16x8_t v = vsubq_s16(ld_u8(p), vdupq_n_s16(bias));
    *a = vcvtq_f32_s32(vmovl_s16(vget_low_s16(v))), *b = vcvtq_f32_s32(vmovl_s16(vget_high_s16(v)));
}
/* one half of a texture tile: 16 pixels of a, b (as whole numbers), clamped and interleaved */
static inline void st_tile(uint8_t* p, S8 a0, S8 a1, S8 b0, S8 b1) {
    uint8x16x2_t v = {{vcombine_u8(vqmovun_s16(a0), vqmovun_s16(a1)), vcombine_u8(vqmovun_s16(b0), vqmovun_s16(b1))}};
    vst2q_u8(p, v);
}
#define ALL255 vdupq_n_s16(255)
#else
#include <emmintrin.h>
typedef __m128 F4;
typedef __m128i I4;
typedef __m128i S8;
#define ADD(a, b) _mm_add_ps(a, b)
#define SUB(a, b) _mm_sub_ps(a, b)
#define MUL(a, k) _mm_mul_ps(a, _mm_set1_ps(k))
#define TRUNC(a) _mm_cvttps_epi32(a)
#define PACK16(a, b) _mm_packs_epi32(a, b)
#define ADDS16(a, b) _mm_adds_epi16(a, b)
static inline __m128i swap16(__m128i v) { return _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8)); }
static inline F4 ld_be32(const uint8_t* p) {
    __m128i v = swap16(_mm_loadu_si128((const __m128i*)p));
    return _mm_castsi128_ps(_mm_or_si128(_mm_slli_epi32(v, 16), _mm_srli_epi32(v, 16)));
}
static inline S8 ld_be16(const uint8_t* p) { return swap16(_mm_loadu_si128((const __m128i*)p)); }
static inline void st_be16(uint8_t* p, S8 v) { _mm_storeu_si128((__m128i*)p, swap16(v)); }
static inline S8 ld_u8(const uint8_t* p) { return _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)p), _mm_setzero_si128()); }
static inline S8 ld_mean(const uint8_t* p, const uint8_t* q) {
    return _mm_unpacklo_epi8(_mm_avg_epu8(_mm_loadl_epi64((const __m128i*)p), _mm_loadl_epi64((const __m128i*)q)), _mm_setzero_si128());
}
static inline void st_u8(uint8_t* p, S8 v) { _mm_storel_epi64((__m128i*)p, _mm_packus_epi16(v, v)); }
static inline F4 lo_lo(F4 a, F4 b) { return _mm_movelh_ps(a, b); }
static inline F4 hi_hi(F4 a, F4 b) { return _mm_movehl_ps(b, a); }
static inline F4 zip_lo(F4 a, F4 b) { return _mm_unpacklo_ps(a, b); }
static inline F4 zip_hi(F4 a, F4 b) { return _mm_unpackhi_ps(a, b); }
static inline F4 half_away(F4 a) {
    F4 neg = _mm_cmplt_ps(a, _mm_setzero_ps());
    return _mm_add_ps(a, _mm_or_ps(_mm_and_ps(neg, _mm_set1_ps(-.5f)), _mm_andnot_ps(neg, _mm_set1_ps(.5f))));
}
static inline void ld_floats(const uint8_t* p, int bias, F4* a, F4* b) {
    __m128i v = _mm_sub_epi16(ld_u8(p), _mm_set1_epi16((short)bias));
    *a = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16)), *b = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpackhi_epi16(v, v), 16));
}
static inline void st_tile(uint8_t* p, S8 a0, S8 a1, S8 b0, S8 b1) {
    __m128i a = _mm_packus_epi16(a0, a1), b = _mm_packus_epi16(b0, b1);
    _mm_storeu_si128((__m128i*)p, _mm_unpacklo_epi8(a, b));
    _mm_storeu_si128((__m128i*)(p + 16), _mm_unpackhi_epi8(a, b));
}
#define ALL255 _mm_set1_epi16(255)
#endif

/* --- SR_MOVIECHECK=1: what the native code wrote, against what the game's code writes after it --- */
#define NCHK 5
static struct { uint32_t ea, n, at; } g_wr[4096];
static uint8_t g_wrb[1 << 21];
static uint32_t g_nwr, g_wrn;
static int checking(void) {
    static int on = -1;
    if (on < 0) on = getenv("SR_MOVIECHECK") && atoi(getenv("SR_MOVIECHECK"));
    return on;
}
static void wrote(uint32_t ea, uint32_t n) {
    if (!checking()) return;
    if (g_nwr == 4096 || g_wrn + n > sizeof g_wrb) { rt_log("[moviecheck] list full"); return; }
    memcpy(g_wrb + g_wrn, ppc_ptr(ea), n);
    g_wr[g_nwr].ea = ea, g_wr[g_nwr].n = n, g_wr[g_nwr++].at = g_wrn;
    g_wrn += n;
}
static void run(Cpu* c, void (*native)(Cpu*), void (*orig)(Cpu*), int k, const char* name) {
    if (!checking()) { native(c); return; }
    static uint64_t calls[NCHK], bytes[NCHK], bad[NCHK];
    Cpu in = *c;
    g_nwr = g_wrn = 0;
    native(c);
    *c = in;
    orig(c);
    for (uint32_t i = 0; i < g_nwr; i++) {
        const uint8_t *a = g_wrb + g_wr[i].at, *b = ppc_ptr(g_wr[i].ea);
        for (uint32_t j = 0; j < g_wr[i].n; j++)
            if (a[j] != b[j] && bad[k]++ < 5) rt_log("[moviecheck] %s: call %llu, %08X is %02X, the game's code writes %02X", name,
                                                      (unsigned long long)calls[k], g_wr[i].ea + j, a[j], b[j]);
        bytes[k] += g_wr[i].n;
    }
    if (!(++calls[k] & (k ? 0x3FFF : 0xFF))) rt_log("[moviecheck] %s: %llu calls, %llu bytes, %llu differ", name, (unsigned long long)calls[k],
                                                      (unsigned long long)bytes[k], (unsigned long long)bad[k]);
}
#define HLE(k, name, addr, cond)                                                                                   \
    void f_##addr##_orig(Cpu* c);                                                                                  \
    void hle_##name(Cpu* c) {                                                                                      \
        if (cond) run(c, name, f_##addr##_orig, k, #name);                                                         \
        else f_##addr##_orig(c);                                                                                   \
    }

/* --- the inverse transform (AAN, floating point) --- */
static inline void idct8(const F4* x, F4* o) {
    F4 s26 = ADD(x[2], x[6]), t = SUB(MUL(SUB(x[2], x[6]), 1.41421354f), s26);
    F4 d04 = SUB(x[0], x[4]), s04 = ADD(x[0], x[4]);
    F4 e0 = ADD(s04, s26), e1 = ADD(d04, t), e2 = SUB(d04, t), e3 = SUB(s04, s26);
    F4 d53 = SUB(x[5], x[3]), s53 = ADD(x[5], x[3]), d17 = SUB(x[1], x[7]), s17 = ADD(x[1], x[7]);
    F4 q0 = ADD(s17, s53), z = MUL(SUB(d53, d17), .765366852f);
    F4 q1 = SUB(SUB(MUL(d17, 1.08239222f), z), q0);
    F4 q2 = SUB(MUL(SUB(s17, s53), 1.41421354f), q1);
    F4 q3 = SUB(SUB(MUL(d53, 2.61312604f), z), q2);
    o[0] = ADD(e0, q0), o[7] = SUB(e0, q0);
    o[1] = ADD(e1, q1), o[6] = SUB(e1, q1);
    o[2] = ADD(e2, q2), o[5] = SUB(e2, q2);
    o[3] = ADD(e3, q3), o[4] = SUB(e3, q3);
}
/* r3: a byte per block (0: only its first coefficient), r3 + 0x2C the coefficients, + 0x30 the outputs; r4: blocks in use from bit 31 */
static void movie_idct(Cpu* c) {
    uint32_t r3 = c->r[3], used = c->r[4], coef = ld32(r3 + 0x2C), outs = ld32(r3 + 0x30);
    for (uint32_t b = 0; b < 6; b++, used <<= 1, coef += 0x100, outs += 4) {
        if (!(used >> 31)) continue;
        const uint8_t* in = ppc_ptr(coef);
        uint32_t oea = ld32(outs);
        uint8_t* out = ppc_ptr(oea);
        if (!ld8(r3 + b)) {
            float v = u32_as_f32(ld32(coef));
            uint16_t h = __builtin_bswap16((uint16_t)(int32_t)(v < 0 ? v - .5f : v + .5f));
            for (int i = 0; i < 64; i++) memcpy(out + 2 * i, &h, 2);
        } else {
            F4 m[2][8], x[8], o[2][8];  /* m[g][k]: columns 4g..4g+3 of row k after the first pass */
            for (int g = 0; g < 2; g++) {
                const uint8_t* p = in + 128 * g;
                for (int k = 0; k < 4; k++) {
                    F4 a = ld_be32(p + 16 * k), d = ld_be32(p + 64 + 16 * k);
                    x[2 * k] = lo_lo(a, d), x[2 * k + 1] = hi_hi(a, d);
                }
                idct8(x, m[g]);
            }
            for (int h = 0; h < 2; h++) {
                for (int g = 0; g < 2; g++) {  /* transpose 4x4 */
                    const F4* q = m[g] + 4 * h;
                    F4 a = zip_lo(q[0], q[1]), b2 = zip_hi(q[0], q[1]), d = zip_lo(q[2], q[3]), e = zip_hi(q[2], q[3]);
                    x[4 * g] = lo_lo(a, d), x[4 * g + 1] = hi_hi(a, d), x[4 * g + 2] = lo_lo(b2, e), x[4 * g + 3] = hi_hi(b2, e);
                }
                idct8(x, o[h]);
            }
            for (int k = 0; k < 8; k++) st_be16(out + 16 * k, PACK16(TRUNC(half_away(o[0][k])), TRUNC(half_away(o[1][k]))));
        }
        wrote(oea, 128);
    }
}
HLE(1, movie_idct, 800A98D8, c->gqr[7] == 0x00070007u)

/* --- blocks into the picture: r4 + 4: address and line length of each of the six. The game also clears the cache line it
 * writes to; the blocks beside it are written after that, so it makes no difference to the picture. --- */
static void movie_put(Cpu* c) {
    const uint8_t* s = ppc_ptr(c->r[3]);
    for (uint32_t b = 0, l = c->r[4] + 4; b < 6; b++, l += 8) {
        uint32_t d = ld32(l), step = ld32(l + 4);
        for (int y = 0; y < 8; y++, d += step, s += 16) { st_u8(ppc_ptr(d), ld_be16(s)); wrote(d, 8); }
    }
}
HLE(2, movie_put, 800B63AC, c->gqr[3] == 0x00070004u)

static inline void pred(Cpu* c, int two) {
    uint32_t r3 = c->r[3], used = c->r[5];
    const uint8_t *res = ppc_ptr(ld32(r3 + 4)), *p = ppc_ptr(ld32(r3 + 8)), *q = two ? ppc_ptr(ld32(r3 + 12)) : p;
    for (uint32_t b = 0, l = c->r[4] + 4; b < 6; b++, l += 8, used <<= 1, res += 128) {
        uint32_t d = ld32(l), step = ld32(l + 4);
        for (int y = 0; y < 8; y++, d += step, p += 8, q += 8) {
            S8 v = two ? ld_mean(p, q) : ld_u8(p);
            st_u8(ppc_ptr(d), used >> 31 ? ADDS16(v, ld_be16(res + 16 * y)) : v);
            wrote(d, 8);
        }
    }
}
static void movie_pred(Cpu* c) { pred(c, 0); }
static void movie_pred2(Cpu* c) { pred(c, 1); }
HLE(3, movie_pred, 800B5D50, c->gqr[3] == 0x00070004u && c->gqr[4] == 0x00040004u)
HLE(4, movie_pred2, 800B5958, c->gqr[4] == 0x00040004u && c->gqr[5] == 0x3F073F04u)

/* --- the picture: Y, Cb, Cr -> RGBA8 tiles of 4x4. The player adds floats from five tables; each is a constant times
 * (value - offset), which is computed here with the same rounding. --- */
#define TABLES 0x80217A84u  /* 256 each of Cr -> R, Cr -> G, Cb -> B, Cb -> G; Y */
static const struct { float k; int bias; uint32_t at; } k_tab[5] = {
    {1.596f, 128, 0}, {-.813f, 128, 0x400}, {2.017f, 128, 0x800}, {-.392f, 128, 0xC00}, {1.164f, 16, 0x101C}};
static int movie_tables(void) {
    static uint8_t seen[0x141C];
    static int same;
    if (!memcmp(seen, ppc_ptr(TABLES), sizeof seen)) return same;
    memcpy(seen, ppc_ptr(TABLES), sizeof seen);
    same = 1;
    for (int t = 0; t < 5; t++)
        for (int i = 0; i < 256; i++) same &= u32_as_f32(ld32(TABLES + k_tab[t].at + 4 * i)) == k_tab[t].k * (float)(i - k_tab[t].bias);
    if (!same) rt_log("[movie] other colour tables: the game's own conversion is used");
    return same;
}
static void movie_rgba(Cpu* c) {
    uint32_t s = c->r[3], w = ld32(s + 12) >> 2, cstep = ld32(s + 16) >> 1 << 1, d = c->r[4], dea = ld32(d);
    const uint8_t *y = ppc_ptr(ld32(s)), *cb = ppc_ptr(ld32(s + 4)), *cr = ppc_ptr(ld32(s + 8));
    uint32_t rows = ld32(d + 8) >> 2, dstep = (ld32(d + 12) >> 2) * 64;
    for (uint32_t r = 0; r < rows; r++, y += 16 * w, cb += 2 * cstep, cr += 2 * cstep, dea += dstep) {
        uint8_t* o = ppc_ptr(dea);
        for (uint32_t x = 0; x < w; x += 2, o += 128) {  /* two tiles */
            S8 R[2][2], G[2][2], B[2][2];                 /* [tile][upper or lower half] */
            for (int h = 0; h < 2; h++) {                 /* two lines share their colour */
                F4 u, v, none, l[2][2];                   /* l[line][tile] */
                ld_floats(cb + 2 * x + cstep * h, 128, &u, &none), ld_floats(cr + 2 * x + cstep * h, 128, &v, &none);
                for (int i = 0; i < 2; i++) {
                    ld_floats(y + 4 * x + 4 * w * (2 * h + i), 16, &l[i][0], &l[i][1]);
                    l[i][0] = MUL(l[i][0], 1.164f), l[i][1] = MUL(l[i][1], 1.164f);
                }
                F4 vr = MUL(v, 1.596f), g = ADD(MUL(v, -.813f), MUL(u, -.392f)), ub = MUL(u, 2.017f);
                F4 vr2[2] = {zip_lo(vr, vr), zip_hi(vr, vr)}, g2[2] = {zip_lo(g, g), zip_hi(g, g)}, ub2[2] = {zip_lo(ub, ub), zip_hi(ub, ub)};
                for (int t = 0; t < 2; t++) {
                    R[t][h] = PACK16(TRUNC(ADD(l[0][t], vr2[t])), TRUNC(ADD(l[1][t], vr2[t])));
                    G[t][h] = PACK16(TRUNC(ADD(l[0][t], g2[t])), TRUNC(ADD(l[1][t], g2[t])));
                    B[t][h] = PACK16(TRUNC(ADD(l[0][t], ub2[t])), TRUNC(ADD(l[1][t], ub2[t])));
                }
            }
            for (int t = 0; t < 2; t++) {
                st_tile(o + 64 * t, ALL255, ALL255, R[t][0], R[t][1]);
                st_tile(o + 64 * t + 32, G[t][0], G[t][1], B[t][0], B[t][1]);
            }
        }
        wrote(dea, 64 * w);
        PPC_LOOP();
    }
}
HLE(0, movie_rgba, 800E0C8C, !(ld32(c->r[3] + 12) >> 2 & 1) && movie_tables())

/* --- DCInvalidateRange / DCFlushRange / DCStoreRange: the game changed (or gives away) these bytes --- */
void hle_dc_range(Cpu* c) {
    uint32_t ea = c->r[3], n = c->r[4];
    if (!n) return;
    uint32_t end = (ea + n + 31) & ~31u, step = g_geostat ? 32 : 4096;  /* the statistics count lines */
    for (ea &= ~(step - 1); ea < end; ea += step) ppc_dcnote(ea);
}
