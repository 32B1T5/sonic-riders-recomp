/* Which guest memory changed (gx_vcache.c): the game's cache flushes (ppc.h ppc_dcnote) and device DMA */
#pragma once
#include <stdint.h>
void mem_note(uint32_t ea, uint32_t n);  /* any thread: a device wrote n bytes */
void mem_notes_publish(void);            /* game thread: its flushes so far become visible to the GP thread */
