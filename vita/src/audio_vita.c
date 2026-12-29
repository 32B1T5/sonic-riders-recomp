/* PS Vita sound output: the BGM port, which takes the game's 32 kHz stereo as it is (the MAIN port wants 48 kHz). The mixer
 * (ax.c, core 1) puts its 5 ms blocks into a queue and never waits; a thread on core 2 hands them to the port, which blocks
 * until it wants more. SR_NOAUDIO=1: no sound. */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/audioout.h>

#include "runtime.h"

#define GRAIN 256u  /* 8 ms: one call of the port */
#define QUEUE 4096u /* 128 ms at most; a block that does not fit is dropped */
#define START 1024u /* 32 ms are collected before playing, also after the queue ran dry */

static int16_t g_queue[QUEUE][2];
static _Atomic uint32_t g_written, g_played;  /* frames, ever */
static _Atomic uint32_t g_dry, g_dropped;
static int g_port = -1;

void vita_thread_start_small(int (*fn)(void*), void* arg);  /* platform_vita.c */

static int audio_thread(void* arg) {
    (void)arg;
    rt_thread_pin(2);
    rt_thread_raise_priority();
    rt_thread_raise_priority();  /* above the video helper (movie.c) */
    static int16_t out[2][GRAIN][2];  /* the port still plays one while the next is filled */
    int playing = 0, rc;
    for (unsigned k = 0;; k ^= 1) {
        uint32_t r = atomic_load_explicit(&g_played, memory_order_relaxed);
        uint32_t n = atomic_load_explicit(&g_written, memory_order_acquire) - r;
        if (playing && n < GRAIN) playing = 0, atomic_fetch_add(&g_dry, 1);
        else if (!playing && n >= START) playing = 1;
        if (playing) {
            for (uint32_t i = 0; i < GRAIN; i++) memcpy(out[k][i], g_queue[(r + i) % QUEUE], 4);
            atomic_store_explicit(&g_played, r + GRAIN, memory_order_release);
        } else memset(out[k], 0, sizeof out[k]);
        if ((rc = sceAudioOutOutput(g_port, out[k])) < 0) {
            rt_log("[audio] sceAudioOutOutput failed (0x%X): no more sound", rc);
            return 0;
        }
    }
}

void platform_audio_push(const int16_t* lr, unsigned frames) {
    static int state;  /* 0 not started, 1 running, -1 no sound */
    if (!state) {
        const char* off = getenv("SR_NOAUDIO");
        state = -1;
        if (off && atoi(off)) return;
        g_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, GRAIN, 32000, SCE_AUDIO_OUT_MODE_STEREO);
        if (g_port < 0) { rt_log("[audio] sceAudioOutOpenPort failed (0x%X): no sound", g_port); return; }
        rt_log("[audio] BGM port at 32000 Hz, %u frames a call", GRAIN);
        vita_thread_start_small(audio_thread, NULL);
        state = 1;
    }
    if (state < 0) return;
    uint32_t w = atomic_load_explicit(&g_written, memory_order_relaxed);
    if (w - atomic_load_explicit(&g_played, memory_order_acquire) + frames > QUEUE) { atomic_fetch_add(&g_dropped, 1); return; }
    for (unsigned i = 0; i < frames; i++) memcpy(g_queue[(w + i) % QUEUE], lr + 2 * i, 4);
    atomic_store_explicit(&g_written, w + frames, memory_order_release);
}

void vita_audio_report(void) {  /* platform_vita.c, every 10 s */
    extern _Atomic uint32_t g_ai_lost[2];  /* dsp.c */
    if (g_port < 0) return;
    rt_log("[audio] %u frames queued; ever: ran dry %u times, %u blocks dropped, not made: %u the clock was late, %u the game was",
           atomic_load(&g_written) - atomic_load(&g_played), atomic_load(&g_dry), atomic_load(&g_dropped), atomic_load(&g_ai_lost[0]), atomic_load(&g_ai_lost[1]));
}
