/* SR_GEOSTAT=1: how much geometry repeats unchanged between game steps (geostat.c) */
#pragma once
#include <stdint.h>

enum { GEO_POS, GEO_NRM, GEO_COL, GEO_TEX, GEO_PARTS };
enum { GEO_ARRAYS = 13 };  /* 0 the vertex stream, 1 positions, 2 normals, 3-4 colours, 5-12 texture coordinates */

extern int g_geostat;
void geostat_init(void);
void geostat_note(uint32_t ea, uint32_t n);                      /* memory flushed by the game or written by a device */
void geostat_begin(void);                                        /* a draw: */
void geostat_ref(int array, const uint8_t* p, uint32_t n);       /*   guest memory it reads */
void geostat_end(uint64_t key, int dl, uint32_t verts, const uint64_t part[GEO_PARTS]);
void geostat_step(int win);                                      /* a game step ended; win: measured scene or -1 */
