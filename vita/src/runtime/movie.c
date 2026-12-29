/* The movie player's inner loops (CRI Sofdec, MPEG-1), native: vita/hle.txt. Every byte is what the game's code writes
 * (the colours: at most one step off); SR_MOVIECHECK=1 runs both and compares. A quantizer (GQR) set differently than the player does it: the game's code. */
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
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
    /* by the sign bit: the compiler makes four scalar compares of a float vcge, for the sake of denormals */
    return vaddq_f32(a, vbslq_f32(vdupq_n_u32(0x80000000u), a, vdupq_n_f32(.5f)));
}
/* a * k / 32768, rounded; halves of two; sums that stop at the ends */
static inline S8 mulr(S8 a, int k) { return vqrdmulhq_s16(a, vdupq_n_s16(k)); }
static inline S8 lo8(S8 a, S8 b) { return vcombine_s16(vget_low_s16(a), vget_low_s16(b)); }
static inline S8 hi8(S8 a, S8 b) { return vcombine_s16(vget_high_s16(a), vget_high_s16(b)); }
static inline S8 bias_shl(S8 a, int bias, int n) { return vshlq_s16(vsubq_s16(a, vdupq_n_s16(bias)), vdupq_n_s16(n)); }
static inline S8 twice(S8 a) { return vzipq_s16(a, a).val[0]; }
/* one half of a texture tile: 16 pixels of a, b (in 64ths), clamped and interleaved */
static inline void st_tile(uint8_t* p, S8 a0, S8 a1, S8 b0, S8 b1) {
    uint8x16x2_t v = {{vcombine_u8(vqshrun_n_s16(a0, 6), vqshrun_n_s16(a1, 6)), vcombine_u8(vqshrun_n_s16(b0, 6), vqshrun_n_s16(b1, 6))}};
    vst2q_u8(p, v);
}
#define ALL255 vdupq_n_s16(255 << 6)
#define ZERO vdupq_n_s16(0)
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
static inline S8 mulr(S8 a, int k) {
    S8 b = _mm_set1_epi16(k), h = _mm_mulhi_epi16(a, b), l = _mm_mullo_epi16(a, b);
    return _mm_add_epi16(_mm_or_si128(_mm_slli_epi16(h, 1), _mm_srli_epi16(l, 15)), _mm_and_si128(_mm_srli_epi16(l, 14), _mm_set1_epi16(1)));
}
static inline S8 lo8(S8 a, S8 b) { return _mm_unpacklo_epi64(a, b); }
static inline S8 hi8(S8 a, S8 b) { return _mm_unpackhi_epi64(a, b); }
static inline S8 bias_shl(S8 a, int bias, int n) { return _mm_slli_epi16(_mm_sub_epi16(a, _mm_set1_epi16(bias)), n); }
static inline S8 twice(S8 a) { return _mm_unpacklo_epi16(a, a); }
static inline void st_tile(uint8_t* p, S8 a0, S8 a1, S8 b0, S8 b1) {
    __m128i a = _mm_packus_epi16(_mm_srai_epi16(a0, 6), _mm_srai_epi16(a1, 6)), b = _mm_packus_epi16(_mm_srai_epi16(b0, 6), _mm_srai_epi16(b1, 6));
    _mm_storeu_si128((__m128i*)p, _mm_unpacklo_epi8(a, b));
    _mm_storeu_si128((__m128i*)(p + 16), _mm_unpackhi_epi8(a, b));
}
#define ALL255 _mm_set1_epi16(255 << 6)
#define ZERO _mm_setzero_si128()
#endif

/* --- SR_MOVIECHECK=1: what the native code wrote, against what the game's code writes after it --- */
#define NCHK 9
#include "hle_check.h"
static uint32_t g_calls[NCHK];
static void mb_give_back(void);
#define HLE(k, name, addr, cond)                                                                                   \
    void f_##addr##_orig(Cpu* c);                                                                                  \
    void hle_##name(Cpu* c) {                                                                                      \
        g_ppc_cur_fn = 0x##addr##u;  /* for the profiler */                                                        \
        g_calls[k]++;                                                                                              \
        if (cond) run(c, name, f_##addr##_orig, k, #name);                                                         \
        else {                                                                                                     \
            if (k >= 2 && k <= 4) mb_give_back();  /* the writers */                                               \
            f_##addr##_orig(c);                                                                                    \
        }                                                                                                          \
    }

/* --- a block's coefficients from the bit stream (MPEG-1, table B.14), times the quantizer and the transform's scale ---
 * r3: the reader (+ 0 the current word, moved up by the bits used; + 4 the next word; + 8 bits used; + 0xC where to read on;
 * + 0x10.. the tables of the codes longer than 8 bits; + 0x2C the zigzag order; + 0x34 the scale). r4: the block (+ 0 run,
 * + 4 level, + 8 sign, + 0xC length of the last long code; + 0x10 first and + 0x14 last position; + 0x1C the coefficients;
 * + 0x20 the matrix; + 0x24 the quantizer; + 0x28 where the last DC is; + 0x2C the DC table). */
static inline uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void put32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
/* the codes of up to 8 bits, the sign with them, by the next 8 bits; len 0: longer. skip: run + 1, 0 at the end of the block */
static struct { uint8_t len, skip, level, neg; } g_code[256];
static void code_table(void) {
    static const struct { uint8_t len, bits, run, level; } k[] = {{2, 3, 0, 1}, {3, 3, 1, 1}, {4, 4, 0, 2}, {4, 5, 2, 1}, {5, 5, 0, 3},
        {5, 7, 3, 1}, {5, 6, 4, 1}, {6, 6, 1, 2}, {6, 7, 5, 1}, {6, 5, 6, 1}, {6, 4, 7, 1}, {7, 6, 0, 4}, {7, 4, 2, 2}, {7, 7, 8, 1}, {7, 5, 9, 1}};
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++)
        for (unsigned v = 0; v < 256; v++)
            if (v >> (8 - k[i].len) == k[i].bits) {
                g_code[v].len = k[i].len + 1, g_code[v].skip = k[i].run + 1, g_code[v].level = k[i].level;
                g_code[v].neg = v >> (7 - k[i].len) & 1;
            }
    for (unsigned v = 0x80; v < 0xC0; v++) g_code[v].len = 2;  /* the end of the block */
}
/* v * scale, both big-endian floats in memory. On the Vita the product must not go through an integer register: a long wait */
static inline void put_coef(uint8_t* out, int32_t v, const uint8_t* scale) {
#ifdef __ARM_NEON
    float32x2_t k = vreinterpret_f32_u8(vrev32_u8(vreinterpret_u8_u32(vld1_dup_u32((const uint32_t*)scale))));
    uint8x8_t r = vrev32_u8(vreinterpret_u8_f32(vmul_f32(vcvt_f32_s32(vdup_n_s32(v)), k)));
    vst1_lane_u32((uint32_t*)out, vreinterpret_u32_u8(r), 0);
#else
    put32(out, f32_as_u32((float)v * u32_as_f32(be32(scale))));
#endif
}
typedef struct { uint32_t cur, next, pos; const uint8_t* p; } Bits;
static inline uint32_t peek(const Bits* b) { return b->cur | b->next >> 1 >> (31 - b->pos); }
static inline void skip(Bits* b, uint32_t n) {  /* n < 32 */
    b->pos += n;
    if (b->pos < 32) { b->cur <<= n; return; }
    b->pos -= 32;
    b->cur = b->next << b->pos;
    b->next = be32(b->p);
    b->p += 4;
}
/* a code longer than 8 bits, by the game's tables; its parts stay in the block as there */
static __attribute__((noinline)) uint32_t long_code(const uint8_t* r, uint8_t* blk, uint32_t v) {
    uint32_t top = v >> 24, len, run = 64, sign, tab, at;
    int32_t level;
    if (top >= 4) {
        uint32_t e = ld32(be32(r + 0x10) + (top & 0x7F) * 4);
        run = e & 255, level = (int8_t)(e >> 8), len = e >> 16;
        if (run != 64) sign = v >> 1 >> (31 - len) & 1;
        else {  /* escape: the run in 6 bits, the level in 8 or 16 */
            run = v >> 20 & 63, level = (int8_t)(v >> 12), len = 20;
            if (!(level & 127)) level = (int32_t)((uint32_t)level << 1 | (v >> 4 & 255)), len = 28;
            sign = level < 0;
            if (sign) level = -level;
        }
    } else {
        if (top >= 2) len = 11, tab = 0x14, at = v >> 21 & 0x3FF;
        else if (top) len = 13, tab = 0x18, at = v >> 19 & 0xFFF;
        else if (v >> 23) len = 14, tab = 0x1C, at = v >> 18 & 0x1FFF;
        else if (v >> 22) len = 15, tab = 0x20, at = v >> 17 & 31;
        else if (v >> 21) len = 16, tab = 0x24, at = v >> 16 & 31;
        else len = 17, tab = 0x28, at = v >> 15 & 31;
        uint32_t e = ld16(be32(r + tab) + (at & ~1u));
        run = e & 255, level = (int8_t)(e >> 8), sign = at & 1;
    }
    put32(blk, run), put32(blk + 4, (uint32_t)level), put32(blk + 8, sign), put32(blk + 12, len);
    return len;
}
static inline void coefs(Cpu* c, int intra) {  /* intra: 0, or the bits that look up the length of the first value */
    if (!g_code[128].len) code_table();
    uint8_t *r = ppc_ptr(c->r[3]), *blk = ppc_ptr(c->r[4]), *out = ppc_ptr(be32(blk + 0x1C));
    undo(c->r[3], 16), undo(c->r[4], 0x18);
    const uint8_t *zz = ppc_ptr(be32(r + 0x2C)), *scale = ppc_ptr(be32(r + 0x34)), *matrix = ppc_ptr(be32(blk + 0x20));
    const uint32_t q = be32(blk + 0x24);
    Bits b = {be32(r), be32(r + 4), be32(r + 8), ppc_ptr(be32(r + 12))};
    int32_t i = 0;
    uint32_t v = peek(&b);
    if (intra) {
        uint32_t e = ld8(be32(blk + 0x2C) + (v >> (32 - intra))), size = e >> 4, len = e & 15, dc = 0, last = be32(blk + 0x28);
        undo(last, 4);
        if (size) {
            v <<= len, len += size;
            dc = v >> (32 - size);
            if (!(v >> 31)) dc -= (1u << size) - 1;
            if (intra == 7) dc <<= 3;  /* as 800BBDCC does */
        }
        skip(&b, len);
        dc += ld32(last);
        st32(last, dc);
        wrote(last, 4);
        put32(out, f32_as_u32(u32_as_f32(ld32(0x800EB2D0u)) * (float)(int32_t)dc));
        put32(blk + 0x10, 0);
    } else {
        memset(out, 0, 256);
        uint32_t run = 0, level = 1, neg = v >> 30 & 1, len = 2;  /* first in a block, 1 is short for 11 */
        if (!(v >> 31)) {  /* all others through the long codes' tables, as the game does */
            len = long_code(r, blk, v);
            run = be32(blk), level = be32(blk + 4), neg = be32(blk + 8);
        } else put32(blk, 0), put32(blk + 4, 1), put32(blk + 8, neg), put32(blk + 12, 2);
        skip(&b, len);
        zz += run;
        i = (int8_t)*zz;
        put32(blk + 0x10, (uint32_t)i);
        int32_t f = (((int32_t)((2 * level + 1) * q * matrix[i]) >> 4) - 1) | 1;
        put_coef(out + 4 * i, neg ? -f : f, scale + 4 * i);
    }
    for (;;) {
        v = peek(&b);
        uint32_t level, neg, len = g_code[v >> 24].len;
        if (len) {
            skip(&b, len);
            if (!g_code[v >> 24].skip) break;
            zz += g_code[v >> 24].skip, level = g_code[v >> 24].level, neg = g_code[v >> 24].neg;
        } else {
            skip(&b, long_code(r, blk, v));
            zz += be32(blk) + 1, level = be32(blk + 4), neg = be32(blk + 8);
        }
        i = (int8_t)*zz;
        int32_t f = (((int32_t)((2 * level + !intra) * q * matrix[i]) >> 4) - 1) | 1;
        put_coef(out + 4 * i, neg ? -f : f, scale + 4 * i);
    }
    put32(r, b.cur), put32(r + 4, b.next), put32(r + 8, b.pos), put32(r + 12, be32(r + 12) + (uint32_t)(b.p - (const uint8_t*)ppc_ptr(be32(r + 12))));
    if ((uint32_t)i != be32(blk + 0x10)) i = -i;  /* 0 or more: the first coefficient only */
    put32(blk + 0x14, (uint32_t)i);
    wrote(c->r[3], 16), wrote(c->r[4], 0x18), wrote(be32(blk + 0x1C), 256);
    c->r[3] = (uint32_t)i;
}
static void movie_coefs(Cpu* c) { coefs(c, 0); }
static void movie_coefs_i(Cpu* c) { coefs(c, 10); }
static void movie_coefs_i1(Cpu* c) { coefs(c, 7); }
HLE(5, movie_coefs, 800B7934, !ld32(0x800EB2C0u) && !ld32(0x800EB2C4u))
HLE(6, movie_coefs_i, 800BFFFC, 1)
HLE(7, movie_coefs_i1, 800BBDCC, ld32(c->r[3] + 0x1E8) != 4)

/* --- work the game's core shares: one job at a time, and every core that has time takes its next item. The game's thread
 * never stops in the middle of an item, so whichever guest thread runs can finish a job. --- */
static mtx_t g_lock;
static cnd_t g_go, g_done;
static void (*g_item)(uint32_t);
static int g_short;
static uint32_t g_items, g_job, g_busy;  /* g_job: jobs so far; g_busy: helpers at work (under g_lock) */
static _Atomic uint32_t g_next;
static uint64_t g_waited;  /* ns the game's thread stood still for the helpers */
static uint32_t g_own;     /* items it did itself */
static int helper(void* core) {
    rt_thread_pin((int)(intptr_t)core);
    int high = 0;
    mtx_lock(&g_lock);
    for (uint32_t seen = 0;;) {
        while (seen == g_job) cnd_wait(&g_go, &g_lock);
        seen = g_job;
        g_busy++;
        mtx_unlock(&g_lock);
        /* short items go first: paused in the middle of one (for the renderer, the mixer), the game's core would wait */
        if (g_short != high) high = g_short, high ? rt_thread_raise_priority() : rt_thread_lower_priority();
        for (uint32_t i; (i = atomic_fetch_add(&g_next, 1)) < g_items;) g_item(i);
        mtx_lock(&g_lock);
        if (!--g_busy) cnd_signal(&g_done);
    }
    return 0;
}
static void job_finish(void) {
    if (!g_job) return;
    for (uint32_t i; (i = atomic_fetch_add(&g_next, 1)) < g_items; g_own++) g_item(i);
    uint64_t t = platform_now_ns();
    mtx_lock(&g_lock);
    while (g_busy) cnd_wait(&g_done, &g_lock);
    mtx_unlock(&g_lock);
    g_waited += platform_now_ns() - t;
}
static void job_start(void (*item)(uint32_t), uint32_t n, int is_short) {  /* after job_finish */
    if (!g_job) {
        mtx_init(&g_lock, mtx_plain), cnd_init(&g_go), cnd_init(&g_done);
        for (intptr_t core = 1; core <= 2; core++) {
#ifdef __vita__
            void vita_thread_start_small(int (*fn)(void*), void* arg);
            vita_thread_start_small(helper, (void*)core);
#else
            rt_thread_start(helper, (void*)core);
#endif
        }
    }
    mtx_lock(&g_lock);
    while (g_busy) cnd_wait(&g_done, &g_lock);  /* one that woke up late for the last job */
    g_item = item, g_items = n, g_short = is_short;
    atomic_store(&g_next, 0);
    g_job++;
    cnd_broadcast(&g_go);
    mtx_unlock(&g_lock);
}

/* --- the inverse transform (AAN, floating point) --- */
#ifdef __ARM_NEON
#define MULK(a, i) vmulq_lane_f32(a, (i) < 2 ? vget_low_f32(k) : vget_high_f32(k), (i) & 1)  /* one register for the four */
#else
#define MULK(a, i) MUL(a, k_idct[i])
#endif
static const float k_idct[4] = {1.41421354f, .765366852f, 1.08239222f, 2.61312604f};
static inline void idct8(const F4* x, F4* o) {
#ifdef __ARM_NEON
    F4 k = vld1q_f32(k_idct);
#endif
    F4 s26 = ADD(x[2], x[6]), t = SUB(MULK(SUB(x[2], x[6]), 0), s26);
    F4 d04 = SUB(x[0], x[4]), s04 = ADD(x[0], x[4]);
    F4 e0 = ADD(s04, s26), e1 = ADD(d04, t), e2 = SUB(d04, t), e3 = SUB(s04, s26);
    F4 d53 = SUB(x[5], x[3]), s53 = ADD(x[5], x[3]), d17 = SUB(x[1], x[7]), s17 = ADD(x[1], x[7]);
    F4 q0 = ADD(s17, s53), z = MULK(SUB(d53, d17), 1);
    F4 q1 = SUB(SUB(MULK(d17, 2), z), q0);
    F4 q2 = SUB(MULK(SUB(s17, s53), 0), q1);
    F4 q3 = SUB(SUB(MULK(d53, 3), z), q2);
    o[0] = ADD(e0, q0), o[7] = SUB(e0, q0);
    o[1] = ADD(e1, q1), o[6] = SUB(e1, q1);
    o[2] = ADD(e2, q2), o[5] = SUB(e2, q2);
    o[3] = ADD(e3, q3), o[4] = SUB(e3, q3);
}
/* The loops are unrolled for the registers: passed through arrays on the stack the values cost the Vita half as much again. */
static inline void turn4(const F4* q, F4* o) {
    F4 a = zip_lo(q[0], q[1]), b = zip_hi(q[0], q[1]), d = zip_lo(q[2], q[3]), e = zip_hi(q[2], q[3]);
    o[0] = lo_lo(a, d), o[1] = hi_hi(a, d), o[2] = lo_lo(b, e), o[3] = hi_hi(b, e);
}
static void idct_block(const uint8_t* in, int all, uint8_t* out) {  /* all 0: only the first coefficient is there */
    if (!all) {
        float v = u32_as_f32(be32(in));
        uint16_t h = __builtin_bswap16((uint16_t)(int32_t)(v < 0 ? v - .5f : v + .5f));
        for (int i = 0; i < 64; i++) memcpy(out + 2 * i, &h, 2);
    } else {
        F4 m[2][8], x[8], t[8], o[2][8];  /* m[g][4h + r]: columns 4h.. of the first pass' rows, turned */
#pragma GCC unroll 2
        for (int g = 0; g < 2; g++) {
            const uint8_t* p = in + 128 * g;
#pragma GCC unroll 4
            for (int k = 0; k < 4; k++) {
                F4 a = ld_be32(p + 16 * k), d = ld_be32(p + 64 + 16 * k);
                x[2 * k] = lo_lo(a, d), x[2 * k + 1] = hi_hi(a, d);
            }
            idct8(x, t);
            turn4(t, m[g]), turn4(t + 4, m[g] + 4);
        }
#pragma GCC unroll 2
        for (int h = 0; h < 2; h++) {
            F4 q[8];
#pragma GCC unroll 4
            for (int k = 0; k < 4; k++) q[k] = m[0][4 * h + k], q[4 + k] = m[1][4 * h + k];
            idct8(q, o[h]);
        }
#pragma GCC unroll 8
        for (int k = 0; k < 8; k++) st_be16(out + 16 * k, PACK16(TRUNC(half_away(o[0][k])), TRUNC(half_away(o[1][k]))));
    }
}
/* --- a macroblock's prediction out of an earlier picture: Cb and Cr 8x8, Y 16x16 (four blocks of 8x8, one after the other);
 * as it is, or half a pixel to the right (half 1), down (2) or both (3). The game's thread only notes where it is: that picture
 * is complete and stays, so the core that writes the macroblock reads it. --- */
typedef struct { uint32_t to; const uint8_t* from[3]; uint32_t w[3], below[3]; int half[3]; } Motion;  /* Cb, Cr, Y; below: from a pixel to the one under it */
static Motion g_motion[2];
static inline void px8(uint8_t* o, const uint8_t* a, const uint8_t* b, int half) {
#ifdef __ARM_NEON
    uint8x8_t v = vld1_u8(a);
    if (half == 1) v = vrhadd_u8(v, vld1_u8(a + 1));
    if (half == 2) v = vrhadd_u8(v, vld1_u8(b));
    if (half == 3) v = vrshrn_n_u16(vaddq_u16(vaddl_u8(v, vld1_u8(a + 1)), vaddl_u8(vld1_u8(b), vld1_u8(b + 1))), 2);
    vst1_u8(o, v);
#else
    for (int i = 0; i < 8; i++)
        o[i] = (uint8_t)(half == 0 ? a[i] : half == 1 ? (a[i] + a[i + 1] + 1) >> 1 : half == 2 ? (a[i] + b[i] + 1) >> 1 : (a[i] + a[i + 1] + b[i] + b[i + 1] + 2) >> 2);
#endif
}
static void motion_read(const Motion* m, uint8_t* o) {
    for (int p = 0; p < 3; p++) {
        const uint32_t n = p < 2 ? 8 : 16, w = m->w[p], below = m->below[p];
        const uint8_t* a = m->from[p];
#define ROWS(half) for (uint32_t y = 0; y < n; y++, a += w) for (uint32_t x = 0; x < n; x += 8) \
            px8(o + 64 * p + (y >> 3) * 128 + x * 8 + (y & 7) * 8, a + x, a + x + below, half)
        switch (m->half[p]) { case 0: ROWS(0); break; case 1: ROWS(1); break; case 2: ROWS(2); break; default: ROWS(3); }
#undef ROWS
    }
}
static const Motion* motion_to(uint32_t to) { return g_motion[0].to == to ? &g_motion[0] : g_motion[1].to == to ? &g_motion[1] : NULL; }

/* --- macroblocks waiting for a free core: the transform and the write into the picture. The game's thread only copies what
 * the next macroblock overwrites. All are written when the player's picture function returns (movie_picture). --- */
#define BATCH 32
typedef struct {
    F4 coef[6][16];
    uint8_t pred[384], all[6];
    Motion motion[2];
    int motions;     /* 0: pred has the prediction */
    int8_t from[6];  /* by the writer's order: which transformed block; -1: the prediction alone */
    uint32_t used, add, dst[6], step[6], out[6];  /* out: where the game keeps the transformed blocks */
} Mb;
static Mb g_mb[2][BATCH];
static const Mb* g_batch;
static uint32_t g_side, g_fill;
static int g_open;  /* g_mb[g_side][g_fill] has its coefficients */
static void put_block(uint8_t* d, uint32_t step, const uint8_t* res, const uint8_t* p) {
    for (int y = 0; y < 8; y++, d += step, res += 16) st_u8(d, p ? ADDS16(ld_u8(p + 8 * y), ld_be16(res)) : ld_be16(res));
}
static void mean(uint8_t* o, const uint8_t* p, const uint8_t* q) { for (int i = 0; i < 384; i += 8) st_u8(o + i, ld_mean(p + i, q + i)); }
static void mb_item(uint32_t i) {
    const Mb* m = &g_batch[i];
    F4 res[8];
    uint8_t one[384], two[384];
    if (m->motions) motion_read(&m->motion[0], one);
    if (m->motions == 2) motion_read(&m->motion[1], two), mean(one, one, two);
    for (int b = 0; b < 6; b++) {
        const uint8_t* p = (m->motions ? one : m->pred) + 64 * b;
        int f = m->from[b];
        if (f >= 0) {
            idct_block((const uint8_t*)m->coef[f], m->all[f], (uint8_t*)res);
            put_block(ppc_ptr(m->dst[b]), m->step[b], (const uint8_t*)res, m->add ? p : NULL);
        } else
            for (int y = 0; y < 8; y++) memcpy(ppc_ptr(m->dst[b] + m->step[b] * y), p + 8 * y, 8);
    }
}
static void mb_send(void) {
    if (!g_fill) return;
    job_finish();
    g_batch = g_mb[g_side];
    job_start(mb_item, g_fill, 1);
    g_side ^= 1, g_fill = 0;
}
/* this one is written at once: the transformed blocks and the predictions to where the game looks for them */
static void mb_give_back(void) {
    const Mb* m = &g_mb[g_side][g_fill];
    for (int b = 0; g_open && b < 6; b++)
        if (m->used << b >> 31) idct_block((const uint8_t*)m->coef[b], m->all[b], ppc_ptr(m->out[b]));
    g_open = 0;
    for (int i = 0; i < 2; i++) if (g_motion[i].to) motion_read(&g_motion[i], ppc_ptr(g_motion[i].to));
}
static int mb_write(Cpu* c, uint32_t used, uint32_t res, uint32_t p, uint32_t q) {  /* p, q: predictions or 0. 0: not done */
    const Motion *mp = motion_to(p), *mq = motion_to(q);
    if (!p || !mp || (q && !mq)) mp = NULL;
    if (used >> 26 ? !g_open : !mp) { mb_give_back(); return 0; }
    Mb* m = &g_mb[g_side][g_fill];
    for (int b = 0; b < 6; b++) {
        m->from[b] = -1;
        if (!(used << b >> 31)) continue;
        for (int f = 0; f < 6; f++)
            if (m->used << f >> 31 && m->out[f] == res + 128 * b) m->from[b] = f;
        if (m->from[b] < 0) { mb_give_back(); return 0; }
    }
    g_open = 0;
    m->add = p != 0;
    m->motions = !mp ? 0 : q ? 2 : 1;
    for (int b = 0; b < 6; b++) m->dst[b] = ld32(c->r[4] + 4 + 8 * b), m->step[b] = ld32(c->r[4] + 8 + 8 * b);
    if (mp) {
        m->motion[0] = *mp;
        if (q) m->motion[1] = *mq;
    } else if (q) mean(m->pred, ppc_ptr(p), ppc_ptr(q));
    else if (p) memcpy(m->pred, ppc_ptr(p), 384);
    if (++g_fill == BATCH) mb_send();
    return 1;
}
void f_800AEE00_orig(Cpu* c);
void hle_movie_picture(Cpu* c) {
    f_800AEE00_orig(c);
    mb_send();
    job_finish();
}

/* r3: a byte per block (0: only its first coefficient), r3 + 0x2C the coefficients, + 0x30 the outputs; r4: blocks in use from bit 31 */
static void movie_idct(Cpu* c) {
    uint32_t r3 = c->r[3], used = c->r[4], coef = ld32(r3 + 0x2C), outs = ld32(r3 + 0x30);
    Mb* m = checking() ? NULL : &g_mb[g_side][g_fill];
    if (m) m->used = used, g_open = 1;
    for (uint32_t b = 0; b < 6; b++, used <<= 1, coef += 0x100, outs += 4) {
        if (!(used >> 31)) continue;
        const uint8_t* in = ppc_ptr(coef);
        uint32_t oea = ld32(outs);
        int all = ld8(r3 + b);
        if (m) {
            memcpy(m->coef[b], in, all ? 256 : 4);
            m->all[b] = all != 0, m->out[b] = oea;
            continue;
        }
        idct_block(in, all, ppc_ptr(oea));
        wrote(oea, 128);
    }
}
HLE(1, movie_idct, 800A98D8, c->gqr[7] == 0x00070007u)

/* --- a macroblock's blocks: r3: the player's state, + 0x44 the block being read, + 0x78 a byte per block (movie_idct's r3), + 0x680 the coefficients --- */
static void mb_block(Cpu* c, uint32_t s, uint32_t b, uint32_t reader) {
    st32(s + 0x60, s + 0x680 + 0x100 * b);
    c->r[3] = s, c->r[4] = s + 0x44, c->pc = reader;
    if (reader == 0x800BFFFCu) hle_movie_coefs_i(c);
    else if (reader == 0x800B7934u) hle_movie_coefs(c);
    else if (reader == 0x800BBDCCu) hle_movie_coefs_i1(c);
    else ppc_dispatch(c);
    st8(s + 0x78 + b, (uint8_t)c->r[3]);
}
static void mb_start(uint32_t s, uint32_t matrix, uint32_t coded) { st32(s + 0x68, ld32(s + 0x2E8)), st32(s + 0x64, matrix), st32(s + 0x74, coded); }
static void mb_end(Cpu* c, uint32_t s, uint32_t used, uint32_t lr) {
    c->r[3] = s + 0x78, c->r[4] = used;
    hle_movie_idct(c);
    c->r[3] = 0, c->lr = lr;
}
void hle_movie_mb_i(Cpu* c) {
    uint32_t s = c->r[3], lr = c->lr;
    uint8_t* p = ppc_ptr(s + 0x680);
    for (int i = 0; i < 6 * 256; i += 16) st_be16(p + i, ZERO);
    mb_start(s, s + 0xC80, 0);
    st32(s + 0x70, ld32(s + 0x1328));
    for (uint32_t b = 0; b < 6; b++) {
        st32(s + 0x6C, s + (b < 4 ? 0x34C : b == 4 ? 0x350 : 0x354));  /* the last DC: Y, Cb, Cr */
        if (b == 4) st32(s + 0x70, ld32(s + 0x132C));
        mb_block(c, s, b, ld32(s + 0x1318));
    }
    mb_end(c, s, 0xFFFFFFFFu, lr);
}
void hle_movie_mb(Cpu* c) {
    uint32_t s = c->r[3], lr = c->lr, coded = ld32(s + 0x348) << 2;
    mb_start(s, s + 0xCC0, 1);
    st32(s + 0xA0, coded);
    for (uint32_t b = 0, left = coded; b < 6; b++, left <<= 1) {
        if (left >> 31) mb_block(c, s, b, ld32(s + 0x131C));
        if (b < 5) PPC_LOOP();
    }
    mb_end(c, s, coded, lr);
}

/* --- blocks into the picture: r4 + 4: address and line length of each of the six. The game also clears the cache line it
 * writes to; the blocks beside it are written after that, so it makes no difference to the picture. --- */
static void movie_put(Cpu* c) {
    if (mb_write(c, 0xFC000000u, c->r[3], 0, 0)) return;
    const uint8_t* s = ppc_ptr(c->r[3]);
    for (uint32_t b = 0, l = c->r[4] + 4; b < 6; b++, l += 8) {
        uint32_t d = ld32(l), step = ld32(l + 4);
        for (int y = 0; y < 8; y++, d += step, s += 16) { st_u8(ppc_ptr(d), ld_be16(s)); wrote(d, 8); }
    }
}
HLE(2, movie_put, 800B63AC, c->gqr[3] == 0x00070004u)

static inline void pred(Cpu* c, int two) {
    uint32_t r3 = c->r[3], used = c->r[5], pea = ld32(r3 + 8), qea = two ? ld32(r3 + 12) : 0;
    if (mb_write(c, used, ld32(r3 + 4), pea, qea)) return;
    const uint8_t *res = ppc_ptr(ld32(r3 + 4)), *p = ppc_ptr(pea), *q = two ? ppc_ptr(qea) : p;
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

/* r3: the player's state, + 0x338 the macroblock's row and column, + 0x19C 1: "both" is the mean of a pixel and the one below its right neighbour;
 * r4: where the prediction goes; r5: gets the macroblock's place in the C and Y pictures; r6: the earlier picture; r7 + 24: the vector, in half pixels */
static void movie_motion(Cpu* c) {
    const uint32_t s = c->r[3], to = c->r[4], at = c->r[5], pic = c->r[6], diagonal = ld32(s + 0x19C), row = ld32(s + 0x338), col = ld32(s + 0x33C);
    const int32_t x = (int32_t)ld32(c->r[7] + 24), y = (int32_t)ld32(c->r[7] + 28);
    static int side;
    Motion* m = &g_motion[g_motion[0].to == to ? 0 : g_motion[1].to == to ? 1 : (side ^= 1)];
    uint32_t ea = 0;
    m->to = to;
    for (int p = 0; p < 3; p++) {
        const int32_t vx = p < 2 ? x / 2 : x, vy = p < 2 ? y / 2 : y;
        const uint32_t w = (uint32_t)(int32_t)(int16_t)ld16(pic + (p < 2 ? 12 : 14)), n = p < 2 ? 8 : 16, place = n * col + n * row * w;
        if (p) st32(at + (p - 1) * 4, place);
        ea = ld32(pic + 4 * p) + place + (uint32_t)(vx >> 1) + (uint32_t)(vy >> 1) * w;
        m->from[p] = ppc_ptr(ea), m->w[p] = w, m->below[p] = w + (vx & 1 & diagonal);
        m->half[p] = (vx & 1) | (vy & 1) << 1;
        if (diagonal && m->half[p] == 3) m->half[p] = 2;
    }
    /* what its last copy (Y) leaves in the player's state */
    st32(s + 0xE4, to + 128), st32(s + 0xEC, m->w[2]), st32(s + 0xF0, ea), st32(s + 0xF4, ea + m->below[2]);
    if (!checking()) return;
    motion_read(m, ppc_ptr(to)), m->to = 0;
    wrote(to, 384), wrote(at, 8), wrote(s + 0xE4, 4), wrote(s + 0xEC, 12);
}
static int motion_other(void) { g_motion[0].to = g_motion[1].to = 0; return 0; }
HLE(8, movie_motion, 800B5FCC, ld32(c->r[3] + 0x19C) < 2 || motion_other())

/* --- the picture: Y, Cb, Cr -> RGBA8 tiles of 4x4. The player adds floats from five tables; each is a constant times
 * (value - offset). Here in 64ths, eight pixels at a time: a colour can be one step (of 255) off. --- */
#define K(x) ((int)((x) * 32768 + .5))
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
typedef struct { const uint8_t *y, *cb, *cr; uint32_t w, cstep, dea, dstep, rows; } Picture;
static Picture g_pic;
static void rgba_row(uint32_t r) {
    const Picture* p = &g_pic;
    const uint32_t w = p->w, cstep = p->cstep;
    const uint8_t *y = p->y + 16 * w * r, *cb = p->cb + 2 * cstep * r, *cr = p->cr + 2 * cstep * r;
    uint8_t* o = ppc_ptr(p->dea + p->dstep * r);
    for (uint32_t x = 0; x < w; x += 2, o += 128) {  /* two tiles */
        S8 R[2][2], G[2][2], B[2][2];                 /* [tile][upper or lower half] */
#pragma GCC unroll 2
        for (int h = 0; h < 2; h++) {                 /* two lines share their colour */
            S8 u = twice(bias_shl(ld_u8(cb + 2 * x + cstep * h), 128, 8)), v = twice(bias_shl(ld_u8(cr + 2 * x + cstep * h), 128, 8));
            S8 l[2], c[3] = {mulr(v, K(1.596 / 4)), ADDS16(mulr(v, -K(.813 / 4)), mulr(u, -K(.392 / 4))), mulr(u, K(2.017 / 4))};
#pragma GCC unroll 2
            for (int i = 0; i < 2; i++) l[i] = mulr(bias_shl(ld_u8(y + 4 * x + 4 * w * (2 * h + i)), 16, 7), K(1.164 / 2));
            S8 *to[3] = {&R[0][h], &G[0][h], &B[0][h]};
#pragma GCC unroll 3
            for (int k = 0; k < 3; k++) {
                S8 a = ADDS16(l[0], c[k]), b = ADDS16(l[1], c[k]);
                to[k][0] = lo8(a, b), to[k][2] = hi8(a, b);
            }
        }
#pragma GCC unroll 2
        for (int t = 0; t < 2; t++) {
            st_tile(o + 64 * t, ALL255, ALL255, R[t][0], R[t][1]);
            st_tile(o + 64 * t + 32, G[t][0], G[t][1], B[t][0], B[t][1]);
        }
    }
}
static void movie_rgba(Cpu* c) {
    uint32_t s = c->r[3], d = c->r[4], mine = 0;
    const Picture p = {ppc_ptr(ld32(s)), ppc_ptr(ld32(s + 4)), ppc_ptr(ld32(s + 8)), ld32(s + 12) >> 2, ld32(s + 16) >> 1 << 1,
                       ld32(d), (ld32(d + 12) >> 2) * 64, ld32(d + 8) >> 2};
    job_finish();
    static int hash = -1;  /* SR_MOVIEHASH=1: each picture as decoded, to compare two runs (one with SR_MOVIECHECK=1: the game's own) */
    if (hash < 0) hash = getenv("SR_MOVIEHASH") && atoi(getenv("SR_MOVIEHASH"));
    if (hash) {
        uint32_t h = 2166136261u;
        for (uint32_t i = 0; i < 16 * p.w * p.rows; i++) h = (h ^ p.y[i]) * 16777619u;
        for (uint32_t i = 0; i < 2 * p.cstep * p.rows; i++) h = (((h ^ p.cb[i]) * 16777619u) ^ p.cr[i]) * 16777619u;
        rt_log("[moviehash] %08X", h);
    }
    g_pic = p;
    job_start(rgba_row, p.rows, 0);
    /* an interrupt can bring the thread that decodes, whose next job finishes this one */
    for (uint32_t r, job = g_job; g_job == job && (r = atomic_fetch_add(&g_next, 1)) < p.rows; mine++) {
        rgba_row(r);
        PPC_LOOP();
        g_ppc_cur_fn = 0x800E0C8Cu;  /* the profiler: not the scheduler, if that was an interrupt */
    }
    job_finish();
    for (; mine < p.rows; mine++) PPC_LOOP();  /* as often as without helpers: the same run again on the PC */
    static uint64_t since;
    uint64_t now = platform_now_ns();
    if (now - since >= 10000000000ull) {
        if (since) rt_log("[movie] in %u ms: %u pictures shown, blocks read %u (P, B) + %u + %u (I), macroblocks transformed %u, put %u, predicted %u + %u; the game's core did %u shared items and waited %u ms",
                          (unsigned)((now - since) / 1000000), g_calls[0], g_calls[5], g_calls[6], g_calls[7], g_calls[1], g_calls[2], g_calls[3], g_calls[4], g_own, (unsigned)(g_waited / 1000000));
        since = now, g_waited = 0, g_own = 0;
        memset(g_calls, 0, sizeof g_calls);
    }
    g_off = 1;
    for (uint32_t r = 0; r < p.rows; r++) wrote(p.dea + p.dstep * r, 64 * p.w);
    g_off = 0;
}
HLE(0, movie_rgba, 800E0C8C, !(ld32(c->r[3] + 12) >> 2 & 1) && movie_tables())

/* --- DCInvalidateRange / DCFlushRange / DCStoreRange: the game changed (or gives away) these bytes --- */
void hle_dc_range(Cpu* c) {
    uint32_t ea = c->r[3], n = c->r[4];
    if (!n) return;
    uint32_t end = (ea + n + 31) & ~31u, step = g_geostat ? 32 : 4096;  /* the statistics count lines */
    for (ea &= ~(step - 1); ea < end; ea += step) ppc_dcnote(ea);
}
