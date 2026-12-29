/* Kept vertices: a display list is converted once and drawn again from the copy until its memory changes
 * (about 90 % of the vertices of a race repeat: docs/notes/vita-research.md).
 *
 *  - Compact format: only the attributes a draw has, as the game stores them (little endian, 4-byte
 *    aligned, colours as RGBA8), 12-24 bytes in the game's formats instead of GxVertex's 160. GxLayout says where each one is and
 *    its scale. Matrix index defaults are per draw (GxCmd), so an animated object keeps its copy.
 *  - Staleness: the game flushes its data cache over geometry it changed (else the real GP would not see
 *    it) and devices report their DMA. Each notice stamps its 4 KB page; a copy is good while no page it was
 *    read from has a newer stamp. The game makes ~27,000 flushes per step, so they are only listed by page
 *    and stamped together before the next FIFO bytes go to the GP thread: no draw can overtake them.
 *  - Memory: one fixed block. A new copy goes to the next place, going round, whose copies were not drawn
 *    in the last frames (the renderer may still read those); with none, it lives in the frame only.
 *
 *  - Lists: the game's display lists are ~16 short triangle strips in one format after the matrix setup. gx_vc_list keeps
 *    all of them as one copy with its triangle indices, so they are found, checked and drawn once (SR_VCLIST=0: one by one).
 *
 * SR_VCACHE=0/1 (default: on for the Vita, off elsewhere: the other backends need the full format, so there it
 * is only for comparisons), SR_VCACHE_MB=<n>, SR_DECODECHECK=1 compares every draw with a fresh conversion. */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

#include "geostat.h"
#include "gx.h"
#include "gx_vcache.h"
#include "memnote.h"
#include "runtime.h"

/* ---- changed memory ---- */
#define PAGES (GUEST_RAM_SIZE >> 12)
static _Atomic uint32_t g_page[PAGES], g_seq = 1;
static atomic_flag g_note_lock = ATOMIC_FLAG_INIT;
uint32_t g_note_last = ~0u;  /* ppc.h: the page of the game's last flush */
static uint32_t g_noted[256], g_nnoted;

static void note_lock(void) {
    while (atomic_flag_test_and_set_explicit(&g_note_lock, memory_order_acquire))
        thrd_sleep(&(struct timespec){0, 20000}, NULL);  /* rare: two threads reporting at once */
}

void mem_note(uint32_t ea, uint32_t n) {
    if (g_geostat) { geostat_note(ea, n); return; }
    uint32_t pa = ea & PPC_PHYS_MASK;
    if (!n || pa >= GUEST_RAM_SIZE || !gx_vc_on()) return;
    uint32_t last = n <= GUEST_RAM_SIZE - pa ? pa + n - 1 : GUEST_RAM_SIZE - 1;
    note_lock();
    uint32_t s = atomic_load_explicit(&g_seq, memory_order_relaxed) + 1;
    for (uint32_t i = pa >> 12; i <= last >> 12; i++) atomic_store_explicit(&g_page[i], s, memory_order_relaxed);
    atomic_store_explicit(&g_seq, s, memory_order_release);  /* after the data and the stamps */
    atomic_flag_clear_explicit(&g_note_lock, memory_order_release);
}

void mem_notes_publish(void) {
    if (!g_nnoted) return;
    note_lock();
    uint32_t s = atomic_load_explicit(&g_seq, memory_order_relaxed) + 1;
    for (uint32_t i = 0; i < g_nnoted; i++) atomic_store_explicit(&g_page[g_noted[i]], s, memory_order_relaxed);
    atomic_store_explicit(&g_seq, s, memory_order_release);
    atomic_flag_clear_explicit(&g_note_lock, memory_order_release);
    g_nnoted = 0;
    g_note_last = ~0u;
}

void mem_note_page(uint32_t ea) {
    if (g_geostat) { geostat_note(ea & ~31u, 32); return; }
    g_note_last = ea >> 12;
    uint32_t pa = ea & PPC_PHYS_MASK;
    if (pa >= GUEST_RAM_SIZE || !gx_vc_on()) return;
    if (g_nnoted == sizeof g_noted / sizeof *g_noted) {
        mem_notes_publish();
        g_note_last = ea >> 12;
    }
    g_noted[g_nnoted++] = pa >> 12;
}

int mem_unchanged(uint32_t pa, uint32_t n, uint32_t* seq) {
    uint32_t was = *seq, now = atomic_load_explicit(&g_seq, memory_order_acquire);
    *seq = now;
    if (was == now) return 1;
    for (uint32_t i = pa >> 12; i <= (pa + n - 1) >> 12; i++)
        if (atomic_load_explicit(&g_page[i], memory_order_relaxed) > was) return 0;
    return 1;
}

/* ---- the compact format ---- */
static inline uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
static inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void c8_1(const uint8_t* q, uint32_t* o) { o[0] = q[0]; }
static void c8_2(const uint8_t* q, uint32_t* o) { o[0] = q[0] | (uint32_t)q[1] << 8; }
static void c8_3(const uint8_t* q, uint32_t* o) { o[0] = q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16; }
static void c16_1(const uint8_t* q, uint32_t* o) { o[0] = be16(q); }
static void c16_2(const uint8_t* q, uint32_t* o) { o[0] = be16(q) | be16(q + 2) << 16; }
static void c16_3(const uint8_t* q, uint32_t* o) { o[0] = be16(q) | be16(q + 2) << 16; o[1] = be16(q + 4); }
static void c32_1(const uint8_t* q, uint32_t* o) { o[0] = be32(q); }
static void c32_2(const uint8_t* q, uint32_t* o) { o[0] = be32(q); o[1] = be32(q + 4); }
static void c32_3(const uint8_t* q, uint32_t* o) { o[0] = be32(q); o[1] = be32(q + 4); o[2] = be32(q + 8); }
static const CopyRd k_copy[3][4] = {{NULL, c8_1, c8_2, c8_3}, {NULL, c16_1, c16_2, c16_3}, {NULL, c32_1, c32_2, c32_3}};
static inline uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }
static void c565(const uint8_t* q, uint32_t* o) {
    uint32_t v = be16(q);
    o[0] = rgba((v >> 11) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31, 255);
}
static void c888(const uint8_t* q, uint32_t* o) { o[0] = rgba(q[0], q[1], q[2], 255); }
static void c4444(const uint8_t* q, uint32_t* o) {
    uint32_t v = be16(q);
    o[0] = rgba((v >> 12) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17);
}
static void c6666(const uint8_t* q, uint32_t* o) {
    uint32_t v = (uint32_t)q[0] << 16 | q[1] << 8 | q[2];
    o[0] = rgba(((v >> 18) & 63) * 255 / 63, ((v >> 12) & 63) * 255 / 63, ((v >> 6) & 63) * 255 / 63, (v & 63) * 255 / 63);
}
static void c8888(const uint8_t* q, uint32_t* o) { o[0] = rgba(q[0], q[1], q[2], q[3]); }
static const CopyRd k_ccopy[8] = {c565, c888, c888, c4444, c6666, c8888, c8888, c8888};

static const uint8_t k_csize[8] = {1, 1, 2, 2, 4, 0, 0, 0}, k_colsize[8] = {2, 3, 4, 2, 3, 4, 0, 0};  /* as gx_render.c */
#define MAX_LAYOUTS 256
GxLayout g_gx_layouts[MAX_LAYOUTS];
static int g_nlayouts;
typedef struct { uint32_t gen; int layout; uint64_t hash; CPlan plan; } Format;  /* a VAT entry with the current arrays */
static Format g_fmt[8];

static uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ h >> 29; }

static CStep* add_step(CPlan* pl, const DAttr* d, int adv, int size, CopyRd rd) {
    CStep* s = &pl->step[pl->nsteps++];
    *s = (CStep){(uint8_t)d->type, (uint8_t)(d->type == 1 ? adv : d->type == 2 ? 1 : 2), (uint8_t)pl->stride, d->base, d->stride, rd};
    pl->stride = (uint16_t)(pl->stride + ((size + 3) & ~3));
    return s;
}

static void add_attr(CPlan* pl, GxAttr* a, const DAttr* d, int n) {
    if (!d->type) return;
    int fmt = d->fmt > 4 ? 4 : d->fmt;  /* 5-7 read as float, as comp() does */
    *a = (GxAttr){(uint8_t)n, (uint8_t)fmt, (uint8_t)pl->stride, d->scale};
    add_step(pl, d, n * k_csize[d->fmt], n * k_csize[fmt], k_copy[fmt / 2][n]);
}

static int layout_id(const GxLayout* l) {
    int k = 0;
    while (k < g_nlayouts && memcmp(&g_gx_layouts[k], l, sizeof *l)) k++;
    if (k == MAX_LAYOUTS) return -1;
    if (k == g_nlayouts) {
        g_gx_layouts[g_nlayouts++] = *l;
        rt_log("[vcache] vertex format %d: %d bytes", k, l->stride);
    }
    return k;
}

static Format* format_for(int vat) {
    Format* fm = &g_fmt[vat];
    if (fm->gen == g_gx.cp_gen + 1) return fm;
    fm->gen = g_gx.cp_gen + 1;
    g_gp_part = GPP_FORMAT;
    DecodePlan dp;
    gx_plan_init(&dp, vat);
    CPlan* pl = &fm->plan;
    GxLayout l;
    memset(pl, 0, sizeof *pl);
    memset(&l, 0, sizeof l);
    for (int i = 0; i < 9; i++)
        if (i ? dp.tmtx_direct[i - 1] : dp.pnmtx_direct) l.mtx[i] = ++pl->nmtx;  /* 1 + its byte */
    pl->stride = (uint16_t)((pl->nmtx + 3) & ~3);
    add_attr(pl, &l.pos, &dp.pos, dp.pos.n);
    add_attr(pl, &l.nrm, &dp.nrm, 3);
    if (dp.nrm.type) {  /* binormal and tangent are skipped */
        CStep* s = &pl->step[pl->nsteps - 1];
        s->adv = (uint8_t)(dp.nrm.type == 1 ? dp.nrm_direct_size : s->adv + dp.nrm_idx_extra);
    }
    for (int c = 0; c < 2; c++)
        if (dp.col[c].type) {
            l.col[c] = (uint8_t)(pl->stride + 1);  /* 1 + its offset */
            add_step(pl, &dp.col[c], k_colsize[dp.col[c].fmt], 4, k_ccopy[dp.col[c].fmt]);
        }
    for (int i = 0; i < 8; i++) add_attr(pl, &l.tex[i], &dp.tex[i], dp.tex[i].n);
    l.stride = (uint8_t)pl->stride;  /* at most 12 + 12 + 12 + 8 + 64 */
    fm->layout = pl->stride ? layout_id(&l) : -1;
    uint64_t h = mix(0x1234567, g_gx.cp[0x50]);
    h = mix(mix(h, g_gx.cp[0x60]), g_gx.cp[0x70 + vat]);
    h = mix(mix(h, g_gx.cp[0x80 + vat]), g_gx.cp[0x90 + vat]);
    for (int i = 0; i < pl->nsteps; i++)
        if (pl->step[i].type > 1) h = mix(h, (uint64_t)pl->step[i].base << 32 | pl->step[i].stride);
    fm->hash = h;
    return fm;
}

/* ---- the copies ---- */
#define ENTS 32768
#define KEEP_FRAMES 3  /* one being drawn, one being built, and one to spare */
typedef struct Ent {
    uint64_t key;                 /* 0: not findable (free, or out of date) */
    uint32_t off, size;           /* its place; the blocks follow each other by address (next, circular) */
    uint32_t seq, last;           /* good for the memory as of seq; last frame that drew it */
    uint32_t nv, ni, strips;      /* vertices; a list: its indices and strips */
    int32_t next, chain;
    _Atomic uint8_t ready;        /* pages below are filled in (the conversion may be on the helper) */
    uint8_t npages;
    uint16_t page[13][2];         /* first and last page of the list and of each array it reads */
} Ent;
static Ent* g_ent;
static int32_t g_bucket[65536], *g_pool, g_npool, g_cur;
static uint8_t* g_arena;
static uint32_t g_arena_size, g_frame_no = KEEP_FRAMES + 1;
static struct { unsigned long long hit, hit_v, miss, miss_v, stale, stale_v, direct, direct_v, evicted, pages, full; } g_st;

int gx_vc_on(void) {
    static int on = -1;
    if (on < 0) {
#if defined(__vita__)
        on = 1;
#else
        on = 0;
#endif
        const char* e = getenv("SR_VCACHE");
        if (e) on = atoi(e) != 0;
        if (g_geostat) on = 0;
    }
    return on;
}

static void arena_init(void) {
    const char* e = getenv("SR_VCACHE_MB");
    int mb = e && atoi(e) > 0 ? atoi(e) : 16;
    g_arena_size = (uint32_t)(mb < 256 ? mb : 256) << 20;
#if defined(__vita__)
    void* vita_vertex_memory(uint32_t size);
    g_arena = vita_vertex_memory(g_arena_size);
#else
    g_arena = malloc(g_arena_size);
#endif
    g_ent = calloc(ENTS, sizeof *g_ent);
    g_pool = malloc(ENTS * sizeof *g_pool);
    if (!g_arena || !g_ent || !g_pool) rt_fatal("out of memory (kept vertices)");
    for (int i = 0; i < 65536; i++) g_bucket[i] = -1;
    for (int i = ENTS - 1; i > 0; i--) g_pool[g_npool++] = i;
    g_ent[0].size = g_arena_size;
    rt_log("[vcache] on: %d MB for kept vertices", mb);
}

static void forget(int i) {
    Ent* e = &g_ent[i];
    if (!e->key) return;
    int32_t* p = &g_bucket[e->key & 0xFFFF];
    while (*p != i) p = &g_ent[*p].chain;
    *p = e->chain;
    e->key = 0;
}

/* room for n bytes: neighbouring blocks nobody drew lately become one. -1: none near the cursor */
static int place(uint32_t n) {
    int start = -1, b = g_cur;
    uint32_t sum = 0;
    for (int tries = 0; tries < 256; tries++, b = g_ent[b].next) {
        if (b == 0) start = -1;  /* back at the first address */
        if (g_ent[b].last + KEEP_FRAMES > g_frame_no) { start = -1; continue; }
        if (start < 0) { start = b; sum = 0; }
        sum += g_ent[b].size;
        if (sum < n) continue;
        Ent* s = &g_ent[start];
        int after = g_ent[b].next;
        for (int i = start, nx;; i = nx) {
            nx = g_ent[i].next;
            if (g_ent[i].key) { g_st.evicted++; forget(i); }
            if (i != start) g_pool[g_npool++] = i;
            if (i == b) break;
        }
        s->next = after;
        s->size = sum;
        if (sum > n && g_npool) {  /* the rest stays free */
            int r = g_pool[--g_npool];
            g_ent[r] = (Ent){.off = s->off + n, .size = sum - n, .next = after};
            s->next = r;
            s->size = n;
        }
        g_cur = s->next;
        return start;
    }
    g_cur = b;
    g_st.full++;
    return -1;
}

static int still_good(Ent* e, uint32_t seq) {
    if (e->seq == seq) return 1;
    if (!atomic_load_explicit(&e->ready, memory_order_acquire)) gx_decode_sync();
    for (int r = 0; r < e->npages; r++)
        for (uint32_t i = e->page[r][0]; i <= e->page[r][1]; i++) {
            g_st.pages++;
            if (atomic_load_explicit(&g_page[i], memory_order_relaxed) > e->seq) return 0;
        }
    e->seq = seq;
    return 1;
}

static void add_pages(Ent* e, uint32_t first, uint32_t last) {
    if (last >= GUEST_RAM_SIZE) last = GUEST_RAM_SIZE - 1;
    if (first > last) first = last;
    e->page[e->npages][0] = (uint16_t)(first >> 12);
    e->page[e->npages++][1] = (uint16_t)(last >> 12);
}

void gx_vc_run(const CPlan* pl, int ent, const uint8_t* p, uint32_t count, uint8_t* out, int list) {
    uint32_t lo[12], hi[12], left = list ? 0 : count;
    for (int k = 0; k < pl->nsteps; k++) { lo[k] = ~0u; hi[k] = 0; }
    for (uint32_t i = 0; i < count; i++, out += pl->stride) {
        while (!left) {  /* the next strip's command, after any NOPs */
            if (*p) { left = be16(p + 1); p += 3; }
            else p++;
        }
        left--;
        if (pl->nmtx) {
            uint32_t m[3] = {0};
            memcpy(m, p, pl->nmtx);
            memcpy(out, m, (pl->nmtx + 3u) & ~3u);
            p += pl->nmtx;
        }
        for (int k = 0; k < pl->nsteps; k++) {
            const CStep* s = &pl->step[k];
            const uint8_t* q = p;
            p += s->adv;
            if (s->type > 1) {
                uint32_t idx = s->type == 2 ? q[0] : be16(q);
                if (idx < lo[k]) lo[k] = idx;
                if (idx > hi[k]) hi[k] = idx;
                q = mem_phys(s->base + idx * s->stride);
            }
            s->rd(q, (uint32_t*)(void*)(out + s->off));
        }
    }
    if (ent < 0) return;
    Ent* e = &g_ent[ent];
    for (int k = 0; k < pl->nsteps; k++)
        if (pl->step[k].type > 1)  /* an element is at most 12 bytes */
            add_pages(e, pl->step[k].base + lo[k] * pl->step[k].stride, pl->step[k].base + hi[k] * pl->step[k].stride + 11);
    atomic_store_explicit(&e->ready, 1, memory_order_release);
}

void gx_vc_new_frame(void) { if (g_arena) g_frame_no++; }

/* the copy kept under this key, if its memory is unchanged; -1: none */
static int find(uint64_t key, uint32_t seq) {
    int i = g_bucket[key & 0xFFFF];
    while (i >= 0 && g_ent[i].key != key) i = g_ent[i].chain;
    if (i < 0) return -1;
    Ent* e = &g_ent[i];
    if (still_good(e, seq)) {
        e->last = g_frame_no;
        g_st.hit++; g_st.hit_v += e->nv;
        return i;
    }
    g_st.stale++; g_st.stale_v += e->nv;
    forget(i);  /* never written over: the renderer may be reading it */
    return -1;
}

/* a place for a new copy of `bytes` of commands at pa; -1: no room */
static int keep(uint64_t key, uint32_t seq, uint32_t size, uint32_t nv, uint32_t pa, uint32_t bytes) {
    int i = place((size + 15) & ~15u);
    if (i < 0) return -1;
    Ent* e = &g_ent[i];
    e->key = key;
    e->chain = g_bucket[key & 0xFFFF];
    g_bucket[key & 0xFFFF] = i;
    e->seq = seq;  /* taken before the memory is read */
    e->last = g_frame_no;
    e->nv = nv;
    e->npages = 0;
    atomic_store_explicit(&e->ready, 0, memory_order_relaxed);
    add_pages(e, pa, pa + bytes - 1);
    g_st.miss++; g_st.miss_v += nv;
    return i;
}

static void fill_cmd(GxCmd* c, int where, uint32_t off, uint32_t count, int layout, int prim) {
    c->copy[GXV_WHERE] = (uint32_t)where;
    c->copy[GXV_OFF] = off;
    c->copy[GXV_COUNT] = count;
    c->copy[GXV_LAYOUT] = (uint32_t)layout;
    c->copy[GXV_PRIM] = (uint32_t)prim;
    c->copy[GXV_MTXA] = g_gx.cp[0x30];
    c->copy[GXV_MTXB] = g_gx.cp[0x40];
}

uint32_t gx_vc_list(GxCmd* c, int vat, const uint8_t* src, uint32_t len, uint32_t vsize, int now) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SR_VCLIST"); on = !(e && atoi(e) == 0); }
    if (!on || (src[0] & 0xF8) != 0x98 || src < mem_phys(0) || src + len > mem_phys(0) + GUEST_RAM_SIZE) return 0;
    if (!g_arena) arena_init();
    const Format* fm = format_for(vat);
    if (fm->layout < 0) return 0;
    g_gp_part = GPP_KEPT;
    uint32_t pa = (uint32_t)(src - mem_phys(0)), seq = atomic_load_explicit(&g_seq, memory_order_acquire);
    uint64_t key = mix(mix(fm->hash, pa), (uint64_t)1 << 32 | len);
    if (!key) key = 1;
    int i = find(key, seq);
    if (i < 0) {
        uint32_t nv = 0, ni = 0, strips = 0;
        for (uint32_t p = 0; p < len;) {
            if (!src[p]) { p++; continue; }  /* NOP */
            if (src[p] != src[0] || len - p < 3) return 0;
            uint32_t n = be16(src + p + 1);
            p += 3 + n * vsize;
            if (p > len) return 0;
            nv += n; strips++;
            if (n > 2) ni += 3 * (n - 2);
        }
        if (!ni || nv > 65535) return 0;
        i = keep(key, seq, nv * fm->plan.stride + ni * 2, nv, pa, len);
        if (i < 0) return 0;
        g_ent[i].ni = ni; g_ent[i].strips = strips;
        g_gp_part = GPP_CONVERT;
        uint8_t* out = g_arena + g_ent[i].off;
        uint16_t* o = (uint16_t*)(void*)(out + nv * fm->plan.stride);
        for (uint32_t p = 0, v = 0; v < nv;) {
            if (!src[p]) { p++; continue; }
            uint32_t n = be16(src + p + 1);
            for (uint32_t k = 2; k < n; k++) {  /* as push_indices (gx_render.c) */
                *o++ = (uint16_t)(v + k - 2 + (k & 1)); *o++ = (uint16_t)(v + k - 1 - (k & 1)); *o++ = (uint16_t)(v + k);
            }
            v += n; p += 3 + n * vsize;
        }
        if (now || !gx_vc_queue(&fm->plan, i, out, nv, src, len, 1)) gx_vc_run(&fm->plan, i, src, nv, out, 1);
    }
    fill_cmd(c, GXV_KEPT, g_ent[i].off, g_ent[i].nv, fm->layout, GXV_PRIM_LIST);
    c->b = g_ent[i].ni;
    return g_ent[i].strips;
}

/* room for `size` more bytes of this frame's compact vertices */
static void frame_room(GxFrame* f, uint32_t size) {
    if (f->ncverts + size > f->cap_cverts) {
        gx_decode_sync();  /* queued conversions write into it */
        uint32_t cap = f->cap_cverts ? f->cap_cverts : 1u << 18;
        while (cap < f->ncverts + size) cap *= 2;
#if defined(__vita__)
        /* the GPU reads it: a new block; the old ones, together smaller than it, stay allocated */
        void* vita_vertex_memory(uint32_t size);
        uint8_t* grown = vita_vertex_memory(cap);
        if (grown && f->ncverts) memcpy(grown, f->cverts, f->ncverts);
        f->cverts = grown;
#else
        f->cverts = realloc(f->cverts, cap);
#endif
        if (!f->cverts) rt_fatal("out of memory (frame)");
        f->cap_cverts = cap;
    }
}

int gx_vc_draw(GxFrame* f, GxCmd* c, int prim, int vat, uint32_t count, const uint8_t* src, uint32_t bytes, int now) {
    if (!g_arena) arena_init();
    const Format* fm = format_for(vat);
    if (fm->layout < 0) return 0;
    g_gp_part = GPP_KEPT;
    uint32_t size = count * fm->plan.stride;
    int ent = -1;
    uint8_t* out;
    if (src >= mem_phys(0) && src < mem_phys(0) + GUEST_RAM_SIZE) {  /* a display list, read in place */
        uint32_t pa = (uint32_t)(src - mem_phys(0)), seq = atomic_load_explicit(&g_seq, memory_order_acquire);
        uint64_t key = mix(mix(fm->hash, pa), count);
        if (!key) key = 1;
        int i = find(key, seq);
        if (i >= 0) {
            fill_cmd(c, GXV_KEPT, g_ent[i].off, count, fm->layout, prim);
            return 1;
        }
        ent = keep(key, seq, size, count, pa, bytes);
    }
    if (ent >= 0) {
        out = g_arena + g_ent[ent].off;
        fill_cmd(c, GXV_KEPT, g_ent[ent].off, count, fm->layout, prim);
    } else {
        g_st.direct++; g_st.direct_v += count;
        frame_room(f, size);
        fill_cmd(c, GXV_FRAME, f->ncverts, count, fm->layout, prim);
        out = f->cverts + f->ncverts;
        f->ncverts += size;
    }
    g_gp_part = GPP_CONVERT;
    if (now || !gx_vc_queue(&fm->plan, ent, out, count, src, bytes, 0)) gx_vc_run(&fm->plan, ent, src, count, out, 0);
    return 1;
}

const uint8_t* gx_vertex_data(const GxFrame* f, const GxCmd* c) {
    return (c->copy[GXV_WHERE] == GXV_KEPT ? g_arena : f->cverts) + c->copy[GXV_OFF];
}

static void get(const uint8_t* v, const GxAttr* a, float* o) {
    for (int k = 0; k < a->n; k++) {
        const uint8_t* q = v + a->off;
        int16_t s;
        switch (a->fmt) {
        case 0: o[k] = (float)q[k] * a->scale; break;
        case 1: o[k] = (float)(int8_t)q[k] * a->scale; break;
        case 2: memcpy(&s, q + 2 * k, 2); o[k] = (float)(uint16_t)s * a->scale; break;
        case 3: memcpy(&s, q + 2 * k, 2); o[k] = (float)s * a->scale; break;
        default: memcpy(&o[k], q + 4 * k, 4); break;
        }
    }
}

void gx_vc_expand(const GxFrame* f, const GxCmd* c, uint32_t i, GxVertex* o) {
    const GxLayout* l = &g_gx_layouts[c->copy[GXV_LAYOUT]];
    const uint8_t* v = gx_vertex_data(f, c) + (size_t)i * l->stride;
    uint32_t a = c->copy[GXV_MTXA], b = c->copy[GXV_MTXB];
    memset(o, 0, sizeof *o);
    get(v, &l->pos, o->pos);
    get(v, &l->nrm, o->nrm);
    o->pos[3] = (float)(l->mtx[0] ? v[l->mtx[0] - 1] : a & 63);
    for (int k = 0; k < 8; k++) {
        get(v, &l->tex[k], o->tex[k]);
        o->tmtx[k] = (float)(l->mtx[1 + k] ? v[l->mtx[1 + k] - 1] : (k < 4 ? a >> (6 + 6 * k) : b >> (6 * (k - 4))) & 63);
    }
    for (int k = 0; k < 2; k++)
        for (int j = 0; j < 4; j++) o->col[k][j] = l->col[k] ? (float)v[l->col[k] - 1 + j] / 255.0f : 1.0f;
}

/* A draw in the full format (the author's additions make or move those: the rows of Mode Select, a menu card, an effect)
 * as a compact one with an index list, at the end of the frame. Two passes: which attributes it needs, then the bytes.
 * shortcut: triangles only, up to 65,535 vertices; the others stay full, which the Vita leaves out (and counts). */
void gx_vc_pack(GxFrame* f, GxCmd* c) {
    if (c->prim != GXP_TRIANGLES || !c->b) return;
    const uint32_t* ix = f->idx + c->a;
    uint32_t lo = ix[0], hi = ix[0];
    for (uint32_t i = 1; i < c->b; i++) { if (ix[i] < lo) lo = ix[i]; if (ix[i] > hi) hi = ix[i]; }
    uint32_t n = hi - lo + 1;
    if (n > 65535) return;
    const GxVertex* v = f->verts + lo;
    int has_nrm = 0, has_tex = 0, varies = 0;
    for (uint32_t i = 0; i < n; i++) {
        has_nrm |= v[i].nrm[0] != 0 || v[i].nrm[1] != 0 || v[i].nrm[2] != 0;
        for (int k = 0; k < 8; k++) has_tex |= (v[i].tex[k][0] != 0 || v[i].tex[k][1] != 0) << k;
        varies |= v[i].pos[3] != v[0].pos[3] || memcmp(v[i].tmtx, v[0].tmtx, sizeof v[0].tmtx);
    }
    GxLayout l;
    memset(&l, 0, sizeof l);
    uint32_t at = 0;
    if (varies) { for (int k = 0; k < 9; k++) l.mtx[k] = (uint8_t)(1 + k); at = 12; }
    l.pos = (GxAttr){3, 4, (uint8_t)at, 1.0f}; at += 12;
    if (has_nrm) { l.nrm = (GxAttr){3, 4, (uint8_t)at, 1.0f}; at += 12; }
    for (int k = 0; k < 2; k++, at += 4) l.col[k] = (uint8_t)(1 + at);
    for (int k = 0; k < 8; k++) if (has_tex >> k & 1) { l.tex[k] = (GxAttr){2, 4, (uint8_t)at, 1.0f}; at += 8; }
    l.stride = (uint8_t)at;
    int id = layout_id(&l);
    if (id < 0) return;
    uint32_t size = (n * at + c->b * 2 + 3) & ~3u;
    frame_room(f, size);
    uint8_t* o = f->cverts + f->ncverts;
    for (uint32_t i = 0; i < n; i++, o += at) {
        if (varies) {
            uint8_t m[12] = {(uint8_t)v[i].pos[3]};
            for (int k = 0; k < 8; k++) m[1 + k] = (uint8_t)v[i].tmtx[k];
            memcpy(o, m, sizeof m);
        }
        memcpy(o + l.pos.off, v[i].pos, 12);
        if (has_nrm) memcpy(o + l.nrm.off, v[i].nrm, 12);
        for (int k = 0; k < 2; k++) {
            uint8_t rgba8[4];
            for (int j = 0; j < 4; j++) {
                float x = v[i].col[k][j];
                rgba8[j] = (uint8_t)(x <= 0 ? 0 : x >= 1 ? 255 : x * 255.0f + 0.5f);
            }
            memcpy(o + l.col[k] - 1, rgba8, 4);
        }
        for (int k = 0; k < 8; k++) if (l.tex[k].n) memcpy(o + l.tex[k].off, v[i].tex[k], 8);
    }
    for (uint32_t i = 0; i < c->b; i++) ((uint16_t*)(void*)o)[i] = (uint16_t)(ix[i] - lo);
    fill_cmd(c, GXV_FRAME, f->ncverts, n, id, GXV_PRIM_LIST);
    c->copy[GXV_MTXA] = (uint32_t)v[0].pos[3];
    c->copy[GXV_MTXB] = 0;
    for (int k = 0; k < 8; k++) c->copy[k < 4 ? GXV_MTXA : GXV_MTXB] |= (uint32_t)v[0].tmtx[k] << (k < 4 ? 6 + 6 * k : 6 * (k - 4));
    f->ncverts += size;
}

void gx_vc_perf(unsigned frames) {
    if (!g_arena) return;
    uint32_t used = 0, live = 0;
    for (int i = 0, first = 1; first || i; i = g_ent[i].next, first = 0) if (g_ent[i].key) { used += g_ent[i].size; live++; }
    rt_log("[perf]   kept vertices: %llu draws reused (%llu vertices), %llu converted (%llu; %llu because they changed), %llu "
           "not kept (%llu), %llu pages looked at; %u lists, %u KB, %llu pushed out, no room %llu, %d formats",
           g_st.hit / frames, g_st.hit_v / frames, g_st.miss / frames, g_st.miss_v / frames, g_st.stale_v / frames,
           g_st.direct / frames, g_st.direct_v / frames, g_st.pages / frames, live, used >> 10, g_st.evicted, g_st.full, g_nlayouts);
    memset(&g_st, 0, sizeof g_st);
}
