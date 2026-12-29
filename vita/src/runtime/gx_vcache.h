/* Kept vertices (gx_vcache.c): display lists stay converted between frames, in a compact format */
#pragma once
#include <stdint.h>

#include "gx_render.h"

/* how a draw's vertices are laid out in the stream and in the game's arrays (gx_render.c gx_plan_init) */
typedef struct DAttr { int type, fmt, n; float scale; uint32_t base, stride; } DAttr;
typedef struct DecodePlan {
    float pnmtx, tmtx[8];       /* defaults from MATINDEX A/B */
    int pnmtx_direct, tmtx_direct[8];
    DAttr pos, nrm, col[2], tex[8];
    int nrm_direct_size, nrm_idx_extra;  /* NBT: the binormal/tangent bytes to skip */
} DecodePlan;
void gx_plan_init(DecodePlan* pl, int vat);
void gx_decode_sync(void);

/* the compact conversion of one vertex format: one step per attribute, in stream order */
typedef void (*CopyRd)(const uint8_t* q, uint32_t* o);
typedef struct CStep { uint8_t type, adv, off; uint32_t base, stride; CopyRd rd; } CStep;
typedef struct CPlan { uint8_t nmtx, nsteps; uint16_t stride; CStep step[12]; } CPlan;

int gx_vc_on(void);
void gx_vc_new_frame(void);
/* Vertices of a draw: fills the command's compact fields (gx_render.h GXV_*). 0: this draw cannot be compact */
/* a display list from its first draw command on, as one draw (GXV_PRIM_LIST); returns its strips, 0: draw them one by one */
uint32_t gx_vc_list(GxCmd* c, int vat, const uint8_t* src, uint32_t len, uint32_t vsize, int now);
int gx_vc_draw(GxFrame* f, GxCmd* c, int prim, int vat, uint32_t count, const uint8_t* src, uint32_t bytes, int now);
void gx_vc_run(const CPlan* pl, int ent, const uint8_t* src, uint32_t count, uint8_t* out, int list);  /* a queued conversion; list: src has draw commands */
int gx_vc_queue(const CPlan* pl, int ent, uint8_t* out, uint32_t count, const uint8_t* src, uint32_t bytes, int list);  /* gx_render.c */
void gx_vc_expand(const GxFrame* f, const GxCmd* c, uint32_t i, GxVertex* o);  /* vertex i as the full format */
void gx_vc_pack(GxFrame* f, GxCmd* c);  /* a full-format draw made compact, once the frame is complete */
void gx_vc_perf(unsigned frames);
