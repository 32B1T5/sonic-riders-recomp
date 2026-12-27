/* PS Vita: the frame queue in front of the renderer (gxm_vita.c); no sound or controller yet. Without the
 * renderer (SR_VITA_NULL=1, or it could not start) frames are taken over and recycled at once, as the
 * PC's SR_HEADLESS mode does (render_gl.c), so the game thread's own work can be measured (SR_PERFTEST);
 * the controller is port 0 with nothing pressed, plus SR_INPUT scripts (input_script.c). */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <threads.h>

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

#include "gx_render.h"
#include "overlay.h"
#include "runtime.h"

static mtx_t g_lock;
static cnd_t g_cv;
static GxFrame g_frames[2];
static GxFrame* g_free[2];
static int g_nfree;
static GxFrame* g_pending;
static volatile int g_rphase;  /* stall dumps: 0 waiting for a frame, 1 freeing its textures, 2 handing it back, 3 drawing */

void vita_screen(unsigned abgr);  /* platform_vita.c */
int gxm_start(void);              /* gxm_vita.c: 0 = no picture */
void gxm_frame(const GxFrame* f);
int gxm_map(void* mem, uint32_t size);
static int g_picture = -1;        /* -1: the renderer is starting */

static int render_thread(void* arg) {
    (void)arg;
    rt_thread_pin(1);
    int on = gxm_start();
    mtx_lock(&g_lock);
    g_picture = on;
    cnd_broadcast(&g_cv);
    mtx_unlock(&g_lock);
    for (;;) {
        mtx_lock(&g_lock);
        while (!g_pending) cnd_wait(&g_cv, &g_lock);
        GxFrame* f = g_pending;
        mtx_unlock(&g_lock);
        if (on) { g_rphase = 3; gxm_frame(f); }
        g_rphase = 1;
        for (uint32_t i = 0; i < f->nretired; i++) gx_texture_free(f->retired[i]);
        g_rphase = 2;
        mtx_lock(&g_lock);
        g_pending = NULL;
        g_free[g_nfree++] = f;
        cnd_broadcast(&g_cv);
        mtx_unlock(&g_lock);
        g_rphase = 0;
        if (!on) vita_screen(0xFF400000);  /* dark blue: running */
        if (overlay_take_quit_request()) {  /* the performance test is over: back to LiveArea, log complete */
            fflush(stderr);
            sceKernelExitProcess(0);
        }
    }
    return 0;
}

void render_start(void) {
    mtx_init(&g_lock, mtx_plain);
    cnd_init(&g_cv);
    /* the frames' vertex arrays in uncached memory, as GPU vertex memory would be (writes are combined; no read
     * of each cache line before it is written: ~4-12% more steps/s in the demos, 2026-11-04); 64K vertices per
     * frame (races peak near 46K). SR_VITA_UNCACHED=0: on the heap, as before */
    const char* unc = getenv("SR_VITA_UNCACHED");
    int gx_vc_on(void);
    if (gx_vc_on()) {
        /* draws are compact (gx_vcache.c): only 2D in a wide mode uses these arrays */
    } else if (!unc || atoi(unc) != 0) {
        enum { CAP = 65536 };
        unsigned size = (unsigned)(2 * CAP * sizeof(GxVertex) + 0xFFFFF) & ~0xFFFFFu;
        SceUID uid = sceKernelAllocMemBlock("verts", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, size, NULL);
        void* base = NULL;
        if (uid >= 0 && sceKernelGetMemBlockBase(uid, &base) >= 0) {
            extern uint8_t *g_fixed_verts_lo, *g_fixed_verts_hi;
            g_fixed_verts_lo = base;
            g_fixed_verts_hi = (uint8_t*)base + size;
            for (int i = 0; i < 2; i++) {
                g_frames[i].verts = (GxVertex*)base + i * CAP;
                g_frames[i].cap_verts = CAP;
            }
            rt_log("[vita] frame vertex arrays in uncached memory (%u KB; SR_VITA_UNCACHED=0 for the heap)", size >> 10);
        } else {
            rt_log("[vita] uncached vertex arrays: allocation failed (0x%X), heap instead", uid);
        }
    }
    g_free[0] = &g_frames[0];
    g_free[1] = &g_frames[1];
    g_nfree = 2;
    rt_thread_start(render_thread, NULL);
    mtx_lock(&g_lock);  /* vertex memory is mapped for the GPU from here on */
    while (g_picture < 0) cnd_wait(&g_cv, &g_lock);
    mtx_unlock(&g_lock);
    if (!g_picture) rt_log("[vita] no picture: frames are recycled at once");
}

/* gx_vcache.c: compact vertices, uncached and mapped for the GPU */
void* vita_vertex_memory(uint32_t size) {
    SceUID uid = sceKernelAllocMemBlock("kept", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, size, NULL);
    void* base = NULL;
    int rc = uid < 0 ? uid : sceKernelGetMemBlockBase(uid, &base);
    if (rc >= 0) rc = gxm_map(base, size);
    if (rc < 0) {
        if (g_picture > 0) rt_fatal("vertex memory for the GPU: %u KB failed (0x%X)", size >> 10, rc);
        rt_log("[vita] uncached memory for kept vertices: allocation failed (0x%X), heap instead", uid);
        return malloc(size);
    }
    return base;
}

GxFrame* render_take_free_frame(void) {
    mtx_lock(&g_lock);
    while (!g_nfree) cnd_wait(&g_cv, &g_lock);
    GxFrame* f = g_free[--g_nfree];
    mtx_unlock(&g_lock);
    return f;
}

void render_submit(GxFrame* f) {
    mtx_lock(&g_lock);
    while (g_pending) cnd_wait(&g_cv, &g_lock);
    g_pending = f;
    cnd_broadcast(&g_cv);
    mtx_unlock(&g_lock);
}

int render_poll_quit(void) { return 0; }
void gx_gp_dump(void);
void gx_decode_dump(void);
void render_dump(void) {
    gx_gp_dump();
    gx_decode_dump();
    rt_log("[vita] null renderer: phase %d, free frames %d, frame pending %d", g_rphase, g_nfree, g_pending != NULL);
}  /* stall dumps: where the GP thread is */
double platform_gpu_frame_ms(void) { return -1.0; }

void platform_audio_push(const int16_t* lr, unsigned frames) { (void)lr; (void)frames; }

void input_init(void) {}
void input_pump(void) {}
int input_connected(int chan) { return chan == 0; }
void input_get_pad(int chan, GcPad* out) {
    out->buttons = 0;
    out->stick_x = out->stick_y = out->c_x = out->c_y = 0x80;
    out->trig_l = out->trig_r = 0;
    input_script_apply(chan, out);
}
void input_set_rumble(int chan, int motor) { (void)chan; (void)motor; }
