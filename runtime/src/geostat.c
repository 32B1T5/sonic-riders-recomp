/* SR_GEOSTAT=1: how much geometry repeats unchanged between game steps (measurement only; use with
 * SR_PERFTEST=1, whose two race windows it reports on). Question behind it: would keeping decoded vertices
 * save work, and would the game's own cache flushes tell us when a kept copy is stale?
 *
 * Every draw is decoded as usual. Its key is where its vertex stream is (display lists) or what it holds
 * (immediate draws) plus the vertex format and arrays; its decoded vertices are hashed and compared with
 * the last draw of the same key. Beside that, every dcbf/dcbst/dcbi of the game (recompile with
 * RECOMP_DCNOTE=1) and every device DMA into RAM stamps the memory it covers: a draw whose memory has a
 * stamp newer than its last use would have been decoded again. "Changed without a notice" is a wrong picture.
 * Needs the FIFO parsed on the game thread (gx_init does that), so flushes and draws are in order. */
#include <stdlib.h>
#include <string.h>

#include "geostat.h"
#include "runtime.h"

#define LINES (GUEST_RAM_SIZE >> 5)
#define PAGES (GUEST_RAM_SIZE >> 12)
#define SLOTS (1u << 20)

typedef struct { uint64_t key, part[GEO_PARTS]; uint32_t frame, seq, verts, used; } Entry;
typedef struct { unsigned long long draws, verts; } Sum;
enum { NEW, SAME_STEP, SAME_LAST, SAME_OLDER, CHANGED, NCLASS };
static const char* const k_class[NCLASS] = {"new", "same, again in this step", "same as last step", "same, older", "changed"};

int g_geostat;
static int g_win = -1;
static Entry* g_tab;
static uint32_t *g_line, *g_page, g_seq = 1, g_frame, g_steps, g_full;
static Sum g_sum[2][NCLASS];           /* [display list][class] */
static Sum g_det[2][2][2];             /* [lines, 4 KB pages][changed][notice] */
static Sum g_part[GEO_PARTS];          /* changed draws: which part of the vertex */
static unsigned long long g_notes;
/* the draw being measured */
static uint32_t g_max_line, g_lo[GEO_ARRAYS], g_hi[GEO_ARRAYS];

void geostat_init(void) {
    const char* e = getenv("SR_GEOSTAT");
    g_geostat = e && atoi(e) != 0;
    if (!g_geostat) return;
    g_tab = calloc(SLOTS, sizeof *g_tab);
    g_line = calloc(LINES, sizeof *g_line);
    g_page = calloc(PAGES, sizeof *g_page);
    if (!g_tab || !g_line || !g_page) rt_fatal("out of memory (SR_GEOSTAT)");
    rt_log("[geostat] on");
}

void geostat_note(uint32_t ea, uint32_t n) {
    uint32_t pa = ea & PPC_PHYS_MASK;
    if (!n || pa >= GUEST_RAM_SIZE) return;
    uint32_t last = pa + n - 1 < GUEST_RAM_SIZE ? pa + n - 1 : GUEST_RAM_SIZE - 1;
    uint32_t seq = __atomic_add_fetch(&g_seq, 1, __ATOMIC_SEQ_CST);  /* disc DMA comes from a timer thread */
    g_notes++;
    for (uint32_t i = pa >> 5; i <= last >> 5; i++) g_line[i] = seq;
    for (uint32_t i = pa >> 12; i <= last >> 12; i++) g_page[i] = seq;
}

void geostat_begin(void) {
    g_max_line = 0;
    for (int i = 0; i < GEO_ARRAYS; i++) { g_lo[i] = ~0u; g_hi[i] = 0; }
}

void geostat_ref(int array, const uint8_t* p, uint32_t n) {
    uint32_t pa = (uint32_t)(p - mem_phys(0)), last = pa + n - 1;
    if (!n || last >= GUEST_RAM_SIZE) return;
    for (uint32_t i = pa >> 5; i <= last >> 5; i++) if (g_line[i] > g_max_line) g_max_line = g_line[i];
    if (pa < g_lo[array]) g_lo[array] = pa;
    if (last > g_hi[array]) g_hi[array] = last;
}

static void add(Sum* s, uint32_t verts) { s->draws++; s->verts += verts; }

void geostat_end(uint64_t key, int dl, uint32_t verts, const uint64_t part[GEO_PARTS]) {
    uint32_t max_page = 0;
    for (int a = 0; a < GEO_ARRAYS; a++)
        if (g_lo[a] <= g_hi[a])
            for (uint32_t i = g_lo[a] >> 12; i <= g_hi[a] >> 12; i++) if (g_page[i] > max_page) max_page = g_page[i];
    key |= 1;  /* 0 = free slot */
    uint32_t i = (uint32_t)(key >> 40) & (SLOTS - 1), tries = 0;
    while (g_tab[i].key && g_tab[i].key != key) {
        i = (i + 1) & (SLOTS - 1);
        if (++tries == SLOTS) { g_full++; return; }
    }
    Entry* e = &g_tab[i];
    int cls = NEW;
    if (e->key) {
        int changed = memcmp(e->part, part, sizeof e->part) != 0;
        cls = changed ? CHANGED : e->frame == g_frame ? SAME_STEP : e->frame + 1 == g_frame ? SAME_LAST : SAME_OLDER;
        if (g_win >= 0) {
            add(&g_det[0][changed][g_max_line > e->seq], verts);
            add(&g_det[1][changed][max_page > e->seq], verts);
            for (int k = 0; k < GEO_PARTS; k++) if (e->part[k] != part[k]) add(&g_part[k], verts);
        }
    }
    if (g_win >= 0) { add(&g_sum[dl][cls], verts); e->used = 1; }
    e->key = key;
    memcpy(e->part, part, sizeof e->part);
    e->frame = g_frame;
    e->seq = g_seq;
    e->verts = verts;
}

static void report(void) {
    static const char* const part[GEO_PARTS] = {"position", "normal", "colour", "texture coord."};
    double n = g_steps ? g_steps : 1;
    unsigned long long total = 0, kept = 0, keys = 0;
    for (int d = 0; d < 2; d++) for (int c = 0; c < NCLASS; c++) total += g_sum[d][c].verts;
    double pc = total ? 100.0 / (double)total : 0;
    for (uint32_t i = 0; i < SLOTS; i++) if (g_tab[i].used) { kept += g_tab[i].verts; keys++; g_tab[i].used = 0; }
    rt_log("[geostat] scene %d: %u steps, %.0f vertices/step, %.0f notices/step; %llu different draws, %llu vertices; table full %u",
           g_win, g_steps, (double)total / n, (double)g_notes / n, keys, kept, g_full);
    for (int d = 1; d >= 0; d--)
        for (int c = 0; c < NCLASS; c++)
            rt_log("[geostat]   %s, %s: %.1f draws/step, %.0f vertices/step (%.2f%%)", d ? "display list" : "immediate", k_class[c],
                   (double)g_sum[d][c].draws / n, (double)g_sum[d][c].verts / n, (double)g_sum[d][c].verts * pc);
    for (int g = 0; g < 2; g++)
        for (int c = 0; c < 2; c++)
            for (int k = 0; k < 2; k++)
                rt_log("[geostat]   by %s: %s, %s: %.2f draws/step, %.1f vertices/step (%.3f%%)", g ? "4 KB page" : "32-byte line",
                       c ? "changed" : "same", k ? "notice" : "no notice", (double)g_det[g][c][k].draws / n,
                       (double)g_det[g][c][k].verts / n, (double)g_det[g][c][k].verts * pc);
    for (int k = 0; k < GEO_PARTS; k++)
        rt_log("[geostat]   changed %s: %.0f vertices/step", part[k], (double)g_part[k].verts / n);
}

void geostat_step(int win) {
    if (!g_geostat) return;
    if (win != g_win) {
        if (g_win >= 0) report();
        memset(g_sum, 0, sizeof g_sum);
        memset(g_det, 0, sizeof g_det);
        memset(g_part, 0, sizeof g_part);
        g_notes = 0;
        g_steps = 0;
        g_win = win;
    } else if (win >= 0) {
        g_steps++;
    }
    g_frame++;
}
