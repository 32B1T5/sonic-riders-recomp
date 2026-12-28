/* -DGX_DDCHECK (measuring build, PC): does the game change memory the GP read for a picture during the step after its
 * "draw done"? Lines the GP reads are marked; gx_ddc_snapshot copies them at draw done, gx_ddc_compare looks at the end
 * of the next step (gx_fifo.c). */
#pragma once
#include <stdint.h>
#ifdef GX_DDCHECK
extern uint8_t g_ddc_line[];
static inline void ddc_mark(uint32_t addr, uint32_t size, int kind) {
    for (uint32_t l = (addr & 0x03FFFFFFu) >> 5; size && l <= ((addr & 0x03FFFFFFu) + size - 1) >> 5; l++) g_ddc_line[l] |= (uint8_t)kind;
}
void gx_ddc_compare(void);
#define DDC_MARK(addr, size, kind) ddc_mark((addr), (size), (kind))  /* kind: 1 vertices, 2 display lists, 4 textures, 8 matrices, 16 palettes */
#else
#define DDC_MARK(addr, size, kind) ((void)0)
#endif
