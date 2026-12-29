/* GX materials as small shaders of their own, for the renderers without an ubershader (the Vita): from a draw's
 * state the two keys (all a shader's text depends on), the shader texts (Cg, or GLSL to test them on the PC:
 * SR_GENSHADER=1, platform/host/render_gen.c) and the uniforms. The formulas are those of runtime/shaders/gx.vert
 * and gx.frag. */
#pragma once
#include <stdint.h>

#include "gx_render.h"

/* fragment shader: TEV stages, alpha test, fog */
typedef struct GxFsStage {
    uint32_t cenv, aenv;      /* BP 0xC0 / 0xC1 + 2s, without the swap table numbers */
    uint32_t ind;             /* BP 0x10 + s when the coordinate is moved by an indirect lookup, only the bits read; bit 31 set */
    uint8_t map, coord, ras;  /* 0xFF: not used; ras: colour channel 0 / 1 */
    uint8_t texswz, rasswz;   /* the swap tables' four 2-bit selects */
    uint8_t kc, ka, pad;      /* konst selects, 0 when not used */
} GxFsStage;
typedef struct GxFsKey {
    uint8_t stages, nind, fog, atest;  /* atest: functions and logic (BP 0xF3 >> 16) */
    uint8_t proj;                      /* bit i: coordinate i is divided by its third component */
    uint8_t const_alpha;               /* 1: a constant is stored as alpha; 2: and the blending needs the TEV's, too: two
                                        * passes on the Vita, a second output on the PC */
    uint8_t pad[2];
    uint8_t imap[4], icoord[4];        /* the indirect stages' map and coordinate, 0 beyond nind */
    GxFsStage s[16];
} GxFsKey;

/* vertex shader */
enum { GXT_NONE, GXT_LINEAR, GXT_GENERAL, GXT_COLOR0, GXT_COLOR1, GXT_EMBOSS };
typedef struct GxVsKey {
    uint8_t pos_n, nrm, mtx;       /* what the vertices have; mtx: a position matrix index each */
    uint8_t cols, tmtx;            /* bits: colour c / matrix index of coordinate i present */
    uint8_t tex_n[8];              /* components of the coordinates read */
    uint8_t out_col, out_tex, out_proj, out_fog;  /* bits: what the fragment shader reads */
    uint8_t gen[8], src[8];        /* GXT_*; source as XF 0x1040 bits 7-11 */
    uint8_t gflags[8];             /* GXT_GENERAL: 1 STQ, 2 normalize, 4 post matrix, 8 z of the source counts */
    uint8_t nlights, pad;
    uint16_t cctl[2], actl[2];     /* channel controls, light masks renumbered to the lights in use */
} GxVsKey;

/* uniforms: float4 rows, in the shaders under the names in brackets */
typedef struct GxMatUniforms {
    float m[4][4];       /* [uM] clip space (with a matrix index: the projection only) */
    float mv[3][4];      /* [uV] view space */
    float n[3][4];       /* [uN] normal matrix */
    float mat[2][4], amb[2][4];  /* [uB] material 0, 1, ambient 0, 1 */
    float light[40][4];  /* [uL] five rows per light: colour, cosine and distance attenuation, position, direction */
    float t[24][4];      /* [uT] texture matrices, three rows per coordinate */
    float post[24][4];   /* [uP] GXT_GENERAL's second matrix */
    float s[4];          /* [uS] scale of the position */
    float ts[8][4];      /* [uX] scale of texture coordinate i as stored */
    float rows[64][4];   /* [uR] matrix memory, for matrix indices */
    float nrows[36][4];  /* [uQ] normal matrix memory, likewise */
    float c[4][4], k[4][4];      /* [uC] TEV registers, [uK] konst colours */
    float a[4];          /* [uA] alpha test references 0-255, constant alpha */
    float f[4], fc[4];   /* [uF] fog: distance = (v x + y) / (v z + w), [uG] colour */
    float ind[18][4];    /* [uI] indirect: 0-5 the three matrices' rows (texels), 6-9 scale of the lookups' coordinates, 10-17 per map: size, 1 / size */
} GxMatUniforms;

/* 1; 0: a state these shaders cannot draw */
int gx_material(const GxFrame* f, const GxUniforms* u, const GxXTab* x, const GxCmd* c, const GxLayout* l,
                GxFsKey* fk, GxVsKey* vk, GxMatUniforms* m);
/* the texts; 0: it did not fit */
int gx_material_fs(const GxFsKey* k, int cg, char* out, int size);
int gx_material_vs(const GxVsKey* k, int cg, char* out, int size);
/* bits 0-1: colour channels, 8-15: coordinates, 16-23: with a third component, 24: fog; what a pair must agree on */
uint32_t gx_material_link(const GxFsKey* k);
uint32_t gx_material_maps(const GxFsKey* k);  /* the texture maps read, a bit each */
/* a file of the materials met, so that a renderer can have them ready before they are drawn: append one; read all
 * (calls back for each, returns how many). Derived from the game: never in the repository */
void gx_material_append(const char* path, const GxFsKey* fk, const GxVsKey* vk);
int gx_material_read(const char* path, void (*each)(const GxFsKey* fk, const GxVsKey* vk));
/* the uniform arrays: name, rows, where in GxMatUniforms; a shader has only those it uses */
typedef struct GxMatArray { const char* name; int rows; unsigned off; } GxMatArray;
extern const GxMatArray g_gx_mat_vs[11], g_gx_mat_fs[6];
