/* Native replacements against the game's own code (SR_MOVIECHECK=1): run() does both on the same input and compares every byte the
 * native one reports with wrote(). The game's result stays. The including file defines NCHK, how many functions it has. */
#pragma once
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
static struct { uint32_t ea, n, at, off; } g_wr[4096];
static uint32_t g_off;  /* how far a byte may be off: 1 for the colours */
static uint8_t g_wrb[1 << 21];
static uint32_t g_nwr, g_wrn;
static struct { uint32_t ea, n; uint8_t b[64]; } g_undo[6];  /* what the native code reads and changes: put back for the game's */
static int g_nundo;
static int checking(void) {
    static int on = -1;
    if (on < 0) on = getenv("SR_MOVIECHECK") && atoi(getenv("SR_MOVIECHECK"));
    return on;
}
static void wrote(uint32_t ea, uint32_t n) {
    if (!checking()) return;
    if (g_nwr == 4096 || g_wrn + n > sizeof g_wrb) { rt_log("[moviecheck] list full"); return; }
    memcpy(g_wrb + g_wrn, ppc_ptr(ea), n);
    g_wr[g_nwr].ea = ea, g_wr[g_nwr].n = n, g_wr[g_nwr].off = g_off, g_wr[g_nwr++].at = g_wrn;
    g_wrn += n;
}
static void undo(uint32_t ea, uint32_t n) {
    if (!checking()) return;
    g_undo[g_nundo].ea = ea, g_undo[g_nundo].n = n;
    memcpy(g_undo[g_nundo++].b, ppc_ptr(ea), n);
}
static void run(Cpu* c, void (*native)(Cpu*), void (*orig)(Cpu*), int k, const char* name) {
    if (!checking()) { native(c); return; }
    static uint64_t calls[NCHK], bytes[NCHK], bad[NCHK];
    Cpu in = *c;
    g_nwr = g_wrn = 0, g_nundo = 0;
    native(c);
    uint32_t ret = c->r[3];
    *c = in;
    while (g_nundo) g_nundo--, memcpy(ppc_ptr(g_undo[g_nundo].ea), g_undo[g_nundo].b, g_undo[g_nundo].n);
    orig(c);
    if (k > 4 && k < 8 && ret != c->r[3] && bad[k]++ < 5) rt_log("[moviecheck] %s returns %08X, the game's code %08X", name, ret, c->r[3]);
    for (uint32_t i = 0; i < g_nwr; i++) {
        const uint8_t *a = g_wrb + g_wr[i].at, *b = ppc_ptr(g_wr[i].ea);
        for (uint32_t j = 0; j < g_wr[i].n; j++)
            if ((uint32_t)abs(a[j] - b[j]) > g_wr[i].off && bad[k]++ < 5) rt_log("[moviecheck] %s: call %llu, %08X is %02X, the game's code writes %02X", name,
                                                      (unsigned long long)calls[k], g_wr[i].ea + j, a[j], b[j]);
        bytes[k] += g_wr[i].n;
    }
    if (!(++calls[k] & (k ? 0x3FFF : 0xFF))) rt_log("[moviecheck] %s: %llu calls, %llu bytes, %llu differ", name, (unsigned long long)calls[k],
                                                      (unsigned long long)bytes[k], (unsigned long long)bad[k]);
}
