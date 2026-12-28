/* Which guest memory changed (gx_vcache.c): the game's cache flushes (ppc.h ppc_dcnote) and device DMA */
#pragma once
#include <stdint.h>
void mem_note(uint32_t ea, uint32_t n);  /* any thread: a device wrote n bytes */
void mem_notes_publish(void);            /* game thread: its flushes so far become visible to the GP thread */
/* GP thread: 1 if nothing in these bytes was reported changed since *seq; *seq becomes now (call it before reading them) */
int mem_unchanged(uint32_t pa, uint32_t n, uint32_t* seq);
