/* PS Vita: the console's own controls as GameCube port 1. The PlayStation layout of the PS5 port (ps5/src/input_ps5.c):
 *
 *   Cross = A, Circle = B, Square = X, Triangle = Y, L / R = L / R, Select = Z, Start = START, D-pad = D-pad,
 *   left stick = main stick, right stick = C stick.
 *
 * plus SR_INPUT scripts (input_script.c). No rumble: the console has none. */
#include <math.h>
#include <string.h>

#include <psp2/ctrl.h>

#include "runtime.h"

static const struct { uint32_t vita; uint16_t gc; } k_map[] = {
    {SCE_CTRL_LEFT, 0x1},      {SCE_CTRL_RIGHT, 0x2},     {SCE_CTRL_DOWN, 0x4},     {SCE_CTRL_UP, 0x8},
    {SCE_CTRL_SELECT, 0x10},   {SCE_CTRL_RTRIGGER, 0x20}, {SCE_CTRL_LTRIGGER, 0x40}, {SCE_CTRL_CROSS, 0x100},
    {SCE_CTRL_CIRCLE, 0x200},  {SCE_CTRL_SQUARE, 0x400},  {SCE_CTRL_TRIANGLE, 0x800}, {SCE_CTRL_START, 0x1000}};

/* 0..255 a side, y down -> GameCube 0x80 +- 100, y up: the round dead zone of the PC and PS5 builds */
static void stick(uint8_t x, uint8_t y, uint8_t* ox, uint8_t* oy) {
    float fx = ((float)x - 128.0f) / 127.0f, fy = (128.0f - (float)y) / 127.0f, m = sqrtf(fx * fx + fy * fy);
    if (m <= 0.25f) return;
    float s = fminf((m - 0.25f) / 0.75f, 1.0f) / m;
    *ox = (uint8_t)(0x80 + lroundf(fx * s * 100.0f));
    *oy = (uint8_t)(0x80 + lroundf(fy * s * 100.0f));
}

void input_init(void) {
    input_script_init();
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
}
void input_pump(void) {}
int input_connected(int chan) { return chan == 0; }
void input_get_pad(int chan, GcPad* out) {
    *out = (GcPad){0, 0x80, 0x80, 0x80, 0x80, 0, 0};
    SceCtrlData d;
    memset(&d, 0, sizeof d);
    /* while the system has the controls (the PS button's menus) the game sees them at rest */
    if (chan == 0 && sceCtrlPeekBufferPositive(0, &d, 1) > 0 && !(d.buttons & SCE_CTRL_INTERCEPTED)) {
        for (unsigned i = 0; i < sizeof k_map / sizeof *k_map; i++)
            if (d.buttons & k_map[i].vita) out->buttons |= k_map[i].gc;
        if (d.buttons & SCE_CTRL_LTRIGGER) out->trig_l = 255;
        if (d.buttons & SCE_CTRL_RTRIGGER) out->trig_r = 255;
        stick(d.lx, d.ly, &out->stick_x, &out->stick_y);
        stick(d.rx, d.ry, &out->c_x, &out->c_y);
    }
    input_script_apply(chan, out);
}
void input_set_rumble(int chan, int motor) { (void)chan; (void)motor; }
