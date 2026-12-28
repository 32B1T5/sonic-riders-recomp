/* The Vita port's additions to ppc.h, included by it only with -DVITA_PORT: accesses without device test, GX pipe stores inline,
 * paired loads and stores with a known format, notes about changed memory. Used by code from `gcrecomp.py --vita`. */
#pragma once
/* for loads and stores known to see only cached RAM addresses (gcrecomp.py RECOMP_RAMSITES). On the Vita the
 * address needs no mask: anything else lands in unmapped memory and faults. */
#if defined(__vita__) && defined(PPC_VITA_BASE)
#define PPC_PTRK(ea) ((uint8_t*)(uintptr_t)((ea) + ((PPC_VITA_BASE) - 0x80000000u)))
#else
#define PPC_PTRK(ea) ppc_ptr(ea)
#endif
/* The GX write-gather buffer (gx_fifo.c). Stores that look like pipe stores (gcrecomp.py RECOMP_PIPE) test for the pipe's
 * address first and go into the buffer inline; gx_pipe_write takes those that complete a 32-byte burst and the BP
 * registers it watches (tlut_watch). */
extern struct PpcPipe { uint8_t b[32 + 4]; int n; int bp; unsigned stores; } g_wg;  /* bp: the last store was the byte 0x61 */
void gx_pipe_write(uint32_t v, int size);
#define PPC_PIPE 0xCC008000u
static inline PPC_ALWAYS_INLINE int pipe_bp_watched(uint32_t v) { v >>= 24; return v == 0x45 || v == 0x64 || v == 0x65; }
static inline PPC_ALWAYS_INLINE void pipe8(uint8_t v) {
    if (__builtin_expect(g_wg.n > 30, 0)) { gx_pipe_write(v, 1); return; }
    g_wg.b[g_wg.n++] = v; g_wg.bp = v == 0x61; g_wg.stores++;
}
static inline PPC_ALWAYS_INLINE void pipe16(uint16_t v) {
    if (__builtin_expect(g_wg.n > 29, 0)) { gx_pipe_write(v, 2); return; }
    v = __builtin_bswap16(v); memcpy(g_wg.b + g_wg.n, &v, 2); g_wg.n += 2; g_wg.bp = 0; g_wg.stores++;
}
static inline PPC_ALWAYS_INLINE void pipe32(uint32_t v) {
    if (__builtin_expect(g_wg.n > 27 || (g_wg.bp && pipe_bp_watched(v)), 0)) { gx_pipe_write(v, 4); return; }
    v = __builtin_bswap32(v); memcpy(g_wg.b + g_wg.n, &v, 4); g_wg.n += 4; g_wg.bp = 0; g_wg.stores++;
}
static inline PPC_ALWAYS_INLINE void st8p(uint32_t ea, uint8_t v) { if (__builtin_expect(ea == PPC_PIPE, 1)) pipe8(v); else st8(ea, v); }
static inline PPC_ALWAYS_INLINE void st16p(uint32_t ea, uint16_t v) { if (__builtin_expect(ea == PPC_PIPE, 1)) pipe16(v); else st16(ea, v); }
static inline PPC_ALWAYS_INLINE void st32p(uint32_t ea, uint32_t v) { if (__builtin_expect(ea == PPC_PIPE, 1)) pipe32(v); else st32(ea, v); }

static inline PPC_ALWAYS_INLINE uint8_t ld8k(uint32_t ea) { return *PPC_PTRK(ea); }
static inline PPC_ALWAYS_INLINE uint16_t ld16k(uint32_t ea) { uint16_t v; memcpy(&v, PPC_PTRK(ea), 2); return __builtin_bswap16(v); }
static inline PPC_ALWAYS_INLINE uint32_t ld32k(uint32_t ea) { uint32_t v; memcpy(&v, PPC_PTRK(ea), 4); return __builtin_bswap32(v); }
static inline PPC_ALWAYS_INLINE uint64_t ld64k(uint32_t ea) { uint64_t v; memcpy(&v, PPC_PTRK(ea), 8); return __builtin_bswap64(v); }
static inline PPC_ALWAYS_INLINE void st8k(uint32_t ea, uint8_t v) { *PPC_PTRK(ea) = v; }
static inline PPC_ALWAYS_INLINE void st16k(uint32_t ea, uint16_t v) { v = __builtin_bswap16(v); memcpy(PPC_PTRK(ea), &v, 2); }
static inline PPC_ALWAYS_INLINE void st32k(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(PPC_PTRK(ea), &v, 4); }
static inline PPC_ALWAYS_INLINE void st64k(uint32_t ea, uint64_t v) { v = __builtin_bswap64(v); memcpy(PPC_PTRK(ea), &v, 8); }
static inline PPC_ALWAYS_INLINE void stf32p(uint32_t ea, double v) { if (__builtin_expect(ea == PPC_PIPE, 1)) pipe32(f32_as_u32((float)v)); else stf32(ea, v); }
static inline PPC_ALWAYS_INLINE double ldf32k(uint32_t ea) { return (double)u32_as_f32(ld32k(ea)); }
static inline PPC_ALWAYS_INLINE double ldf64k(uint32_t ea) { return u64_as_f64(ld64k(ea)); }
static inline PPC_ALWAYS_INLINE void stf32k(uint32_t ea, double d) { st32k(ea, f32_as_u32((float)d)); }
static inline PPC_ALWAYS_INLINE void stf64k(uint32_t ea, double d) { st64k(ea, f64_as_u64(d)); }

/* a data cache flush or invalidate: the game changed this memory (gx_vcache.c); emitted by gcrecomp.py --vita */
extern uint32_t g_note_last;
void mem_note_page(uint32_t ea);
static inline void ppc_dcnote(uint32_t ea) { if (__builtin_expect(ea >> 12 != g_note_last, 0)) mem_note_page(ea); }

static inline __attribute__((always_inline)) int psq_load_qk(double* p0, double* p1, uint32_t ea, int w, uint32_t g) {
    uint32_t type = (g >> 16) & 7;
    float s = psq_pow2(-((int32_t)(g << 2) >> 26));  /* scale: GQR bits 24-29, signed */
    const uint8_t* p = PPC_PTRK(ea);
    uint16_t h0, h1;
    switch (type) {
    case 4: *p0 = (float)p[0] * s; if (w) *p1 = 1.0; else *p1 = (float)p[1] * s; return 1;
    case 6: *p0 = (float)(int8_t)p[0] * s; if (w) *p1 = 1.0; else *p1 = (float)(int8_t)p[1] * s; return 1;
    case 5:
    case 7:
        memcpy(&h0, p, 2);
        h0 = __builtin_bswap16(h0);
        *p0 = (type == 5 ? (float)h0 : (float)(int16_t)h0) * s;
        if (w) *p1 = 1.0;
        else {
            memcpy(&h1, p + 2, 2);
            h1 = __builtin_bswap16(h1);
            *p1 = (type == 5 ? (float)h1 : (float)(int16_t)h1) * s;
        }
        return 1;
    }
    return 0;
}
static inline __attribute__((always_inline)) int psq_store_qk(double v0, double v1, uint32_t ea, int w, uint32_t g) {
    uint32_t type = g & 7;
    if (__builtin_expect(type < 4, 0)) return 0;
    uint32_t scale = (g >> 8) & 0x3F;
    uint8_t* p = PPC_PTRK(ea);
    uint32_t d0 = psq_quant((float)v0, type, scale);
    if (type == 4 || type == 6) {
        p[0] = (uint8_t)d0;
        if (!w) p[1] = (uint8_t)psq_quant((float)v1, type, scale);
    } else {
        uint16_t h = __builtin_bswap16((uint16_t)d0);
        memcpy(p, &h, 2);
        if (!w) {
            h = __builtin_bswap16((uint16_t)psq_quant((float)v1, type, scale));
            memcpy(p + 2, &h, 2);
        }
    }
    return 1;
}
static inline __attribute__((always_inline)) void psq_load_lk(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i) {
    if (!((PPC_GQR_STATIC_FLOAT >> i) & 1)) { psq_load_l(c, p0, p1, ea, w, i); return; }
    *p0 = u32_as_f32(ld32k(ea));
    *p1 = w ? 1.0 : (double)u32_as_f32(ld32k(ea + 4));
}
static inline __attribute__((always_inline)) void psq_store_lk(Cpu* c, double v0, double v1, uint32_t ea, int w, int i) {
    if (!((PPC_GQR_STATIC_FLOAT >> i) & 1)) { psq_store_l(c, v0, v1, ea, w, i); return; }
    st32k(ea, f32_as_u32((float)v0));
    if (!w) st32k(ea + 4, f32_as_u32((float)v1));
}
static inline __attribute__((always_inline)) void psq_store_lp(Cpu* c, double v0, double v1, uint32_t ea, int w, int i) {
    if (__builtin_expect(ea == PPC_PIPE, 1) && (((PPC_GQR_STATIC_FLOAT >> i) & 1) || (c->gqr[i] & 7) < 4)) {
        pipe32(f32_as_u32((float)v0));
        if (!w) pipe32(f32_as_u32((float)v1));
        return;
    }
    psq_store_l(c, v0, v1, ea, w, i);
}
/* the GQR was set to g (a constant) by the same function: the format is known when compiling */
#define PSQ_LG(load)                                                                                              \
    if (__builtin_expect(c->gqr[i] == g, 1) && load(p0, p1, ea, w, g)) return
#define PSQ_SG(store)                                                                                              \
    if (__builtin_expect(c->gqr[i] == g, 1) && store(v0, v1, ea, w, g)) return
static inline __attribute__((always_inline)) void psq_load_lg(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i, uint32_t g) {
    PSQ_LG(psq_load_q); psq_load_slow_l(c, p0, p1, ea, w, i);
}
static inline __attribute__((always_inline)) void psq_load_lgk(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i, uint32_t g) {
    PSQ_LG(psq_load_qk); psq_load_slow_l(c, p0, p1, ea, w, i);
}
static inline __attribute__((always_inline)) void psq_store_lg(Cpu* c, double v0, double v1, uint32_t ea, int w, int i, uint32_t g) {
    PSQ_SG(psq_store_q); psq_store_slow_l(c, v0, v1, ea, w, i);
}
static inline __attribute__((always_inline)) void psq_store_lgk(Cpu* c, double v0, double v1, uint32_t ea, int w, int i, uint32_t g) {
    PSQ_SG(psq_store_qk); psq_store_slow_l(c, v0, v1, ea, w, i);
}
