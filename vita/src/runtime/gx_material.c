/* See gx_material.h. */
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "gx_material.h"

#define A(name, field, rows) {name, rows, offsetof(GxMatUniforms, field)}
const GxMatArray g_gx_mat_vs[11] = {A("uM", m, 4), A("uV", mv, 3), A("uN", n, 3), A("uB", mat, 4), A("uL", light, 40), A("uT", t, 24),
                                    A("uP", post, 24), A("uS", s, 1), A("uX", ts, 8), A("uR", rows, 64), A("uQ", nrows, 36)};
const GxMatArray g_gx_mat_fs[6] = {A("uC", c, 4), A("uK", k, 4), A("uA", a, 1), A("uF", f, 1), A("uG", fc, 1),
                                   A("uI", ind, 18)};
#undef A

static inline uint32_t bits(uint32_t v, int s, int n) { return v >> s & ((1u << n) - 1); }
static inline float f32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static inline float s11(uint32_t v) { return (float)((int32_t)(v << 21) >> 21) / 255.0f; }
static void rgba8(uint32_t c, float* o) { for (int k = 0; k < 4; k++) o[k] = (float)(c >> (24 - 8 * k) & 255) / 255.0f; }

/* ---- keys and uniforms ---- */
static const GxFrame* g_f;
static const GxXTab* g_x;
static inline uint32_t xmu(uint32_t a) { return g_f->xchunks[(size_t)g_x->xtab[a >> 6] * GX_XFM_CHUNK + (a & 63)]; }
static void xrows(uint32_t a, float (*o)[4], int rows) {
    for (int i = 0; i < rows; i++)
        for (int k = 0; k < 4; k++, a++) o[i][k] = a < GX_XFM_CHUNKS * GX_XFM_CHUNK ? f32(xmu(a)) : 0.0f;
}

static int color_uses(uint32_t cenv, int lo, int hi) {
    for (int s = 0; s < 16; s += 4) { int v = (int)(cenv >> s & 15); if (v >= lo && v <= hi) return 1; }
    return 0;
}
static int alpha_uses(uint32_t aenv, int v) {
    for (int s = 4; s < 16; s += 3) if ((int)(aenv >> s & 7) == v) return 1;
    return 0;
}

static void fs_key(const GxUniforms* u, GxFsKey* k) {
    const uint32_t* bp = u->bp;
    memset(k, 0, sizeof *k);
    k->stages = (uint8_t)(bits(bp[0], 10, 4) + 1);
    k->nind = (uint8_t)bits(bp[0], 16, 3);
    if (k->nind > 4) k->nind = 4;
    for (int i = 0; i < k->nind; i++) { k->imap[i] = (uint8_t)bits(bp[0x27], 6 * i, 3); k->icoord[i] = (uint8_t)bits(bp[0x27], 6 * i + 3, 3); }
    k->fog = (uint8_t)bits(bp[0xF1], 21, 3);
    k->atest = (uint8_t)(bp[0xF3] >> 16);
    uint32_t cm = bp[0x41];
    int srca = (cm & 1) && !(cm >> 11 & 1) && ((cm >> 8 & 6) == 4 || (cm >> 5 & 6) == 4);
    k->const_alpha = !(bp[0x42] >> 8 & 1) || !(cm >> 4 & 1) ? 0 : srca ? 2 : 1;  /* most draws do not write alpha at all */
    for (int s = 0; s < k->stages; s++) {
        GxFsStage* t = &k->s[s];
        uint32_t order = bp[0x28 + s / 2] >> (s & 1) * 12, ksel = bp[0xF6 + s / 2];
        uint32_t c = bp[0xC0 + 2 * s] & 0xFFFFFF, a = bp[0xC1 + 2 * s] & 0xFFFFFF;
        t->cenv = c;
        t->aenv = a & ~15u;
        t->map = t->coord = t->ras = 0xFF;
        uint32_t ic = bp[0x10 + s], mid = bits(ic, 9, 4);
        if (k->nind && bits(order, 6, 1) && (mid || bits(ic, 13, 6) || bits(ic, 20, 1)))  /* the dynamic matrices (mid > 3): no offset, as gx.frag */
            t->ind = 1u << 31 | (ic & (0x3Fu << 13 | 1u << 20)) | (mid >= 1 && mid <= 3 ? ic & 0x67F : 0);
        if ((color_uses(c, 8, 9) || alpha_uses(a, 4) || t->ind) && bits(order, 6, 1)) {
            t->map = (uint8_t)bits(order, 0, 3);
            t->coord = (uint8_t)bits(order, 3, 3);
            uint32_t tb = bits(a, 2, 2);
            t->texswz = (uint8_t)((bp[0xF6 + tb * 2] & 15) | (bp[0xF7 + tb * 2] & 15) << 4);
        }
        if (color_uses(c, 10, 11) || alpha_uses(a, 5)) {
            uint32_t ch = bits(order, 7, 3), tb = bits(a, 0, 2);
            if (ch < 2 && ch < bits(u->xfr[0x09], 0, 2)) {
                t->ras = (uint8_t)ch;
                t->rasswz = (uint8_t)((bp[0xF6 + tb * 2] & 15) | (bp[0xF7 + tb * 2] & 15) << 4);
            }
        }
        if (color_uses(c, 14, 14)) t->kc = (uint8_t)bits(ksel, s & 1 ? 14 : 4, 5);
        if (alpha_uses(a, 6)) t->ka = (uint8_t)bits(ksel, s & 1 ? 19 : 9, 5);
    }
}

uint32_t gx_material_link(const GxFsKey* k) {
    uint32_t l = k->fog ? 1u << 24 : 0;
    for (int s = 0; s < k->stages; s++) {
        if (k->s[s].ras != 0xFF) l |= 1u << k->s[s].ras;
        if (k->s[s].coord != 0xFF) l |= 1u << (8 + k->s[s].coord);
    }
    for (int i = 0; i < k->nind; i++) l |= 1u << (8 + k->icoord[i]);
    return l | (uint32_t)(k->proj & (l >> 8 & 255)) << 16;
}

uint32_t gx_material_maps(const GxFsKey* k) {
    uint32_t maps = 0;
    for (int s = 0; s < k->stages; s++) if (k->s[s].map != 0xFF) maps |= 1u << k->s[s].map;
    for (int i = 0; i < k->nind; i++) maps |= 1u << k->imap[i];
    return maps;
}

static void mul34(const float (*a)[4], const float (*b)[4], float (*o)[4]) {  /* a after b, both 3 x 4 with a last row 0 0 0 1 */
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + (j == 3 ? a[i][3] : 0.0f);
}

/* the indirect matrices in texels per unit of the lookup, the lookups' coordinate scales, the maps' sizes */
static void indirect(const uint32_t* bp, GxMatUniforms* m) {
    for (int i = 0; i < 3; i++) {
        const uint32_t* r = bp + 0x06 + 3 * i;
        float sc = ldexpf(1.0f, (int)(bits(r[0], 22, 2) | bits(r[1], 22, 2) << 2 | bits(r[2], 22, 2) << 4) - 17 - 10);
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 2; k++) m->ind[2 * i + k][j] = (float)((int32_t)(r[j] << (21 - 11 * k)) >> 21) * sc;
        m->ind[2 * i][3] = m->ind[2 * i + 1][3] = 0;
    }
    for (int i = 0; i < 4; i++) {
        uint32_t ss = bp[0x25 + i / 2] >> (i & 1) * 8;
        m->ind[6 + i][0] = 1.0f / (float)(1u << (ss & 15)); m->ind[6 + i][1] = 1.0f / (float)(1u << (ss >> 4 & 15));
        m->ind[6 + i][2] = m->ind[6 + i][3] = 0;
    }
    for (int i = 0; i < 8; i++) {
        uint32_t sz = bp[(i < 4 ? 0x88 : 0xA8) + (i & 3)];
        m->ind[10 + i][0] = (float)(bits(sz, 0, 10) + 1); m->ind[10 + i][1] = (float)(bits(sz, 10, 10) + 1);
        m->ind[10 + i][2] = 1.0f / m->ind[10 + i][0]; m->ind[10 + i][3] = 1.0f / m->ind[10 + i][1];
    }
}

/* the fog distance from the interpolated v (clip w, or depth 0..1 when orthographic): (v x + y) / (v z + w), the
 * start already taken off; from the depth formula of gx.frag, without its rounding to whole depth steps */
static float gx_float(uint32_t v) { return f32(bits(v, 19, 1) << 31 | bits(v, 11, 8) << 23 | bits(v, 0, 11) << 12); }
static void fog(const GxUniforms* u, GxMatUniforms* m) {
    const double M = 16777216.0;
    double a = gx_float(u->bp[0xEE]), c = gx_float(u->bp[0xF1]), b = bits(u->bp[0xEF], 0, 24), s = pow(2.0, -(double)bits(u->bp[0xF0], 0, 5));
    double zf = f32(u->xfr[0x1F]), zr = f32(u->xfr[0x1C]);
    int persp = !u->xfr[0x26], pf = !bits(u->bp[0xF1], 20, 1);
    double dz = persp ? zf - zr * f32(u->xfr[0x24]) : M, d1 = persp ? zr * f32(u->xfr[0x25]) : 0.0;  /* depth = dz + d1 / v, or dz v */
    double nx, ny, x, y;
    if (persp) {
        if (pf) { nx = a * M; ny = 0; x = b - dz * s; y = -d1 * s; }
        else { nx = a * dz / M; ny = a * d1 / M; x = 1; y = 0; }
    } else {
        if (pf) { nx = 0; ny = a * M; x = -dz * s; y = b; }
        else { nx = a; ny = 0; x = 0; y = 1; }
    }
    nx -= c * x; ny -= c * y;
    double big = fmax(fabs(x), fabs(y));
    if (big == 0) big = 1;
    m->f[0] = (float)(nx / big); m->f[1] = (float)(ny / big); m->f[2] = (float)(x / big); m->f[3] = (float)(y / big);
    for (int k = 0; k < 3; k++) m->fc[k] = (float)(u->bp[0xF2] >> (16 - 8 * k) & 255) / 255.0f;
    m->fc[3] = 0;
}

int gx_material(const GxFrame* f, const GxUniforms* u, const GxXTab* x, const GxCmd* c, const GxLayout* l,
                GxFsKey* fk, GxVsKey* vk, GxMatUniforms* m) {
    g_f = f; g_x = x;
    fs_key(u, fk);
    uint32_t link = gx_material_link(fk);
    memset(vk, 0, sizeof *vk);
    vk->pos_n = l->pos.n;
    vk->mtx = l->mtx[0] != 0;
    vk->out_col = link & 3;
    vk->out_tex = (uint8_t)(link >> 8);
    vk->out_fog = (uint8_t)((link >> 24 & 1) << (u->xfr[0x26] != 0));  /* 1: clip w, 2: depth */

    /* projection; the depth as z / w in -1..1 */
    float P[6], proj[4][4] = {{0}}, mv[3][4];
    for (int i = 0; i < 6; i++) P[i] = f32(u->xfr[0x20 + i]);
    int ortho = u->xfr[0x26] != 0;
    proj[0][0] = P[0]; proj[0][ortho ? 3 : 2] = P[1];
    proj[1][1] = P[2]; proj[1][ortho ? 3 : 2] = P[3];
    proj[2][2] = P[4]; proj[2][3] = P[5];
    proj[3][ortho ? 3 : 2] = ortho ? 1.0f : -1.0f;
    float zs = 2.0f * f32(u->xfr[0x1C]) / 16777215.0f, zo = 2.0f * f32(u->xfr[0x1F]) / 16777215.0f - 1.0f;
    for (int j = 0; j < 4; j++) proj[2][j] = zo * proj[3][j] + zs * proj[2][j];

    uint32_t ma = c->copy[GXV_MTXA], mb = c->copy[GXV_MTXB];
    float ps = l->pos.scale;
    m->s[0] = ps; m->s[1] = m->s[2] = m->s[3] = 0;
    int any_rows = vk->mtx;
    if (vk->mtx) memcpy(m->m, proj, sizeof proj);
    else {
        xrows((ma & 63) * 4, mv, 3);
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 4; j++) m->mv[i][j] = mv[i][j] * (j < 3 ? ps : 1.0f);
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                m->m[i][j] = proj[i][0] * m->mv[0][j] + proj[i][1] * m->mv[1][j] + proj[i][2] * m->mv[2][j] + (j == 3 ? proj[i][3] : 0.0f);
    }

    /* texture coordinates */
    uint32_t ntex = bits(u->xfr[0x3F], 0, 4);
    int dual = u->xfr[0x12] & 1;
    int need_col = vk->out_col;
    for (uint32_t i = 0; i < 8; i++) {
        if (!(vk->out_tex >> i & 1) || i >= ntex) continue;
        uint32_t info = u->xfr[0x40 + i], src = bits(info, 7, 5), type = bits(info, 4, 3), post = u->xfr[0x50 + i];
        int tex = (int)src - 5;
        if (type == 2 || type == 3) { vk->gen[i] = type == 2 ? GXT_COLOR0 : GXT_COLOR1; need_col |= type == 2 ? 1 : 2; continue; }
        float sx = 1, sy = 1;
        if (src > 12) return 0;
        if (src > 4) {
            vk->tex_n[tex] = l->tex[tex].n;
            sx = l->tex[tex].n > 0 ? l->tex[tex].scale : 0; sy = l->tex[tex].n > 1 ? l->tex[tex].scale : 0;
            m->ts[tex][0] = sx; m->ts[tex][1] = sy; m->ts[tex][2] = m->ts[tex][3] = 0;
        } else if (src) { src = 1; vk->nrm = l->nrm.n != 0; sx = sy = l->nrm.scale; }
        else sx = sy = vk->mtx ? 1 : ps;  /* with matrix indices the shader scales the position first */
        vk->src[i] = (uint8_t)src;
        if (type == 1) { vk->gen[i] = GXT_EMBOSS; continue; }
        int stq = bits(info, 1, 1), zsrc = bits(info, 2, 1) && src < 5, indexed = l->mtx[1 + i] != 0;
        int norm = dual && bits(post, 8, 1);
        float pm[3][4], tm[3][4];
        int has_post = 0;
        if (dual) {
            xrows(0x500 + bits(post, 0, 6) * 4, pm, 3);
            static const float id[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
            has_post = memcmp(pm, id, sizeof id) != 0;
        }
        if (indexed) { any_rows = 1; vk->tmtx |= (uint8_t)(1u << i); }
        else {
            uint32_t mi = (i < 4 ? ma >> (6 + 6 * i) : mb >> (6 * (i - 4))) & 63;
            xrows(mi * 4, tm, 3);
            if (!stq) { tm[2][0] = tm[2][1] = tm[2][2] = 0; tm[2][3] = 1; }
            for (int r = 0; r < 3; r++) {
                if (!zsrc) { tm[r][3] += tm[r][2]; tm[r][2] = 0; }
                tm[r][0] *= sx; tm[r][1] *= sy; tm[r][2] *= sx;
            }
        }
        if (indexed || norm) {
            vk->gen[i] = GXT_GENERAL;
            vk->gflags[i] = (uint8_t)(stq | norm << 1 | has_post << 2 | zsrc << 3);
            if (!indexed) memcpy(m->t[3 * i], tm, sizeof tm);
            if (has_post) memcpy(m->post[3 * i], pm, sizeof pm);
            /* the third component is 1 for sure after a post matrix with the last row 0 0 0 1 */
            if (has_post ? pm[2][0] != 0 || pm[2][1] != 0 || pm[2][2] != 0 || pm[2][3] != 1.0f : stq || norm) fk->proj |= (uint8_t)(1u << i);
            continue;
        }
        vk->gen[i] = GXT_LINEAR;
        float (*o)[4] = &m->t[3 * i];
        if (has_post) mul34(pm, tm, o); else memcpy(o, tm, sizeof tm);
        if (o[2][0] != 0 || o[2][1] != 0 || o[2][2] != 0 || o[2][3] != 1.0f) fk->proj |= (uint8_t)(1u << i);
    }
    vk->out_proj = (uint8_t)(gx_material_link(fk) >> 16);

    /* colour channels and lights */
    uint32_t nchan = bits(u->xfr[0x09], 0, 2);
    uint8_t lights[8];
    for (uint32_t ch = 0; ch < 2; ch++) {
        if (!(need_col >> ch & 1) || ch >= nchan) continue;
        uint32_t ctl[2] = {u->xfr[0x0E + ch], u->xfr[0x10 + ch]};
        rgba8(u->xfr[0x0C + ch], m->mat[ch]);
        rgba8(u->xfr[0x0A + ch], m->amb[ch]);
        for (int a = 0; a < 2; a++) {
            uint32_t v = ctl[a], o = (v & 1) | 1u << 15;  /* bit 15: the channel exists */
            if (v & 2) {
                o |= v & (2 | 1 << 6);
                uint32_t mask = bits(v, 2, 4) | bits(v, 11, 4) << 4, nm = 0;
                for (uint32_t i = 0; i < 8; i++) {
                    if (!(mask >> i & 1)) continue;
                    uint8_t k = 0;
                    while (k < vk->nlights && lights[k] != i) k++;
                    if (k == vk->nlights) lights[vk->nlights++] = (uint8_t)i;
                    nm |= 1u << k;
                }
                if (nm) { o |= v & (7 << 7); o |= (nm & 15) << 2 | (nm >> 4) << 11; }
            }
            if ((o & 1) || ((o & 2) && (o & 1 << 6))) vk->cols |= l->col[ch] ? (uint8_t)(1u << ch) : 0;
            (a ? vk->actl : vk->cctl)[ch] = (uint16_t)o;
        }
    }
    for (int i = 0; i < vk->nlights; i++) {
        uint32_t b = 0x600 + lights[i] * 16u;
        float (*o)[4] = &m->light[5 * i];
        rgba8(xmu(b + 3), o[0]);
        for (uint32_t r = 0; r < 4; r++) {
            for (uint32_t k = 0; k < 3; k++) o[1 + r][k] = f32(xmu(b + 4 + 3 * r + k));
            o[1 + r][3] = 0;
        }
    }
    if (vk->nlights) {
        vk->nrm = l->nrm.n != 0;
        if (vk->mtx) {
            for (uint32_t r = 0; r < 34; r++)
                for (uint32_t k = 0; k < 3; k++) m->nrows[r][k] = f32(xmu(0x400 + (r * 3 + k) % 0x100));
        } else {
            for (uint32_t r = 0; r < 3; r++) {
                for (uint32_t k = 0; k < 3; k++) m->n[r][k] = f32(xmu(0x400 + (ma & 31) * 3 + r * 3 + k)) * l->nrm.scale;
                m->n[r][3] = 0;
            }
        }
    }
    if (any_rows) for (uint32_t k = 0; k < 4; k++) memcpy(m->rows[16 * k], f->xchunks + (size_t)x->xtab[k] * GX_XFM_CHUNK, 256);

    /* fragment registers */
    for (int r = 0; r < 4; r++) {
        uint32_t ra = u->bp[0xE0 + 2 * r], bg = u->bp[0xE1 + 2 * r];
        m->c[r][0] = s11(ra); m->c[r][1] = s11(bg >> 12); m->c[r][2] = s11(bg); m->c[r][3] = s11(ra >> 12);
        ra = u->konst[2 * r]; bg = u->konst[2 * r + 1];
        m->k[r][0] = (float)(ra & 255) / 255.0f; m->k[r][1] = (float)(bg >> 12 & 255) / 255.0f;
        m->k[r][2] = (float)(bg & 255) / 255.0f; m->k[r][3] = (float)(ra >> 12 & 255) / 255.0f;
    }
    m->a[0] = (float)(u->bp[0xF3] & 255); m->a[1] = (float)(u->bp[0xF3] >> 8 & 255);
    m->a[2] = (float)(u->bp[0x42] & 255) / 255.0f; m->a[3] = 0;
    if (fk->fog) fog(u, m);
    if (fk->nind) indirect(u->bp, m);
    return 1;
}

/* ---- texts ---- */
typedef struct { char* p; int n, size; } Out;
static void put(Out* o, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(o->p + o->n, o->n < o->size ? (size_t)(o->size - o->n) : 0, fmt, ap);
    va_end(ap);
    o->n += k;
}
static const char k_glsl[] = "#define F2 vec2\n#define F3 vec3\n#define F4 vec4\n#define H float\n#define H3 vec3\n#define H4 vec4\n"
                             "#define LERP mix\n#define SAT(x) clamp(x, 0.0, 1.0)\n#define TEX(s, c) texture(s, c)\n";
static const char k_cg[] = "#define F2 float2\n#define F3 float3\n#define F4 float4\n#define H half\n#define H3 half3\n#define H4 half4\n"
                           "#define LERP lerp\n#define SAT(x) saturate(x)\n#define TEX(s, c) tex2D(s, c)\n";

static const char k_c[] = "rgba";
/* color input i of a stage as an expression; k: its konst */
static const char* color_in(uint32_t i, const char* konst) {
    static const char* const n[16] = {"r0.rgb", "r0.aaa", "r1.rgb", "r1.aaa", "r2.rgb", "r2.aaa", "r3.rgb", "r3.aaa", "t.rgb", "t.aaa",
                                      "s.rgb", "s.aaa", "H3(1.0, 1.0, 1.0)", "H3(0.5, 0.5, 0.5)", NULL, "0"};
    return i == 14 ? konst : n[i];
}
static const char* alpha_in(uint32_t i, const char* konst) {
    static const char* const n[8] = {"r0.a", "r1.a", "r2.a", "r3.a", "t.a", "s.a", NULL, "0"};
    return i == 6 ? konst : n[i];
}
static void sat(char* o, size_t n, const char* e, int need) { snprintf(o, n, need ? "SAT(%s)" : "%s", e); }

/* d + (a (1 - c) + b c) + bias, times scale, into dst; "0" stands for a zero */
static void combine(Out* o, const char* dst, int color, const char* a, const char* b, const char* c, const char* d, uint32_t env) {
    uint32_t bias = bits(env, 16, 2), sub = bits(env, 18, 1), scale = bits(env, 20, 2);
    int za = !strcmp(a, "0"), zb = !strcmp(b, "0"), zc = !strcmp(c, "0"), zd = !strcmp(d, "0");
    char l[240];
    const char* one = color ? "H3(1.0, 1.0, 1.0)" : "1.0";
    if (zc) snprintf(l, sizeof l, "%s", a);
    else if (za && zb) strcpy(l, "0");
    else if (!strcmp(c, one)) snprintf(l, sizeof l, "%s", b);
    else if (za) snprintf(l, sizeof l, "%s * %s", b, c);
    else if (zb) snprintf(l, sizeof l, "%s * (%s - %s)", a, one, c);
    else snprintf(l, sizeof l, "LERP(%s, %s, %s)", a, b, c);
    int zl = !strcmp(l, "0");
    static const char* const ks[4] = {"", " * 2.0", " * 4.0", " * 0.5"};
    const char* b3 = bias == 1 ? (color ? " + H3(0.5, 0.5, 0.5)" : " + 0.5") : bias == 2 ? (color ? " - H3(0.5, 0.5, 0.5)" : " - 0.5") : "";
    const char* z = color ? "H3(0.0, 0.0, 0.0)" : "0.0";
    int clampit = bits(env, 19, 1);
    put(o, "  %s = %s(", dst, clampit ? "SAT" : "");
    if (zl) put(o, "(%s%s)%s", zd ? z : d, b3, ks[scale]);
    else if (zd && !sub) put(o, "(%s%s)%s", l, b3, ks[scale]);
    else put(o, "(%s %c %s%s)%s", zd ? z : d, sub ? '-' : '+', l, b3, ks[scale]);
    put(o, ");\n");
}

static void swizzle(char* o, uint8_t s) { for (int k = 0; k < 4; k++) o[k] = k_c[s >> (2 * k) & 3]; o[4] = 0; }

/* an alpha comparison: 0 never, 1 always, 2: in o */
static int acmp(char* o, size_t n, uint32_t f, const char* ref) {
    static const char* const op[8] = {"", "<", "==", "<=", ">", "!=", ">=", ""};
    if (f == 0 || f == 7) return f == 7;
    snprintf(o, n, "a8 %s %s", op[f], ref);
    return 2;
}

int gx_material_fs(const GxFsKey* k, int cg, char* text, int size) {
    Out o = {text, 0, size};
    uint32_t link = gx_material_link(k), maps = gx_material_maps(k);
    put(&o, "%s", cg ? k_cg : k_glsl);
    put(&o, "uniform F4 uC[4];\nuniform F4 uK[4];\nuniform F4 uA[1];\nuniform F4 uF[1];\nuniform F4 uG[1];\n");
    if (k->nind) put(&o, "uniform F4 uI[18];\n");
    for (int i = 0; i < 8; i++) if (maps >> i & 1) put(&o, cg ? "uniform sampler2D u%d : TEXUNIT%d;\n" : "uniform sampler2D u%d;\n", i, i);
    const char* sep = "";
    if (cg) put(&o, "H4 main(");
    for (int i = 0; i < 2; i++) if (link >> i & 1) { put(&o, cg ? "%sH4 v%d : COLOR%d" : "%sin H4 v%d;\n", cg ? sep : "", i, i); sep = ", "; }
    for (int i = 0; i < 8; i++)
        if (link >> (8 + i) & 1) {
            put(&o, cg ? "%sF%d q%d : TEXCOORD%d" : "%sin F%d q%d;\n", cg ? sep : "", link >> (16 + i) & 1 ? 3 : 2, i, i);
            sep = ", ";
        }
    if (link >> 24) { put(&o, cg ? "%sfloat vf : TEXCOORD8" : "%sin float vf;\n", cg ? sep : ""); sep = ", "; }
    put(&o, cg ? ") : COLOR {\n" : "layout(location = 0) out vec4 o_color;\nlayout(location = 0, index = 1) out vec4 o_blend;\nvoid main() {\n");
    put(&o, "  H4 r0 = uC[0];\n  H4 r1 = uC[1];\n  H4 r2 = uC[2];\n  H4 r3 = uC[3];\n  H4 t = H4(0.0, 0.0, 0.0, 0.0);\n  H4 s = t;\n  H3 c;\n  H a;\n");
    /* the indirect lookups: 0-255, of alpha, blue, green */
    for (int i = 0; i < k->nind; i++) {
        int q = k->icoord[i];
        if (link >> (16 + q) & 1) put(&o, "  F3 i%d = floor(F3(TEX(u%d, q%d.xy / q%d.z * uI[%d].xy).abg) * 255.0 + 0.5);\n", i, k->imap[i], q, q, 6 + i);
        else put(&o, "  F3 i%d = floor(F3(TEX(u%d, q%d * uI[%d].xy).abg) * 255.0 + 0.5);\n", i, k->imap[i], q, 6 + i);
    }
    if (k->nind) put(&o, "  F2 w;\n  F2 wp = F2(0.0, 0.0);\n");
    int over_c = 15, over_a = 15;  /* registers that may be outside 0..1 */
    for (int st = 0; st < k->stages; st++) {
        const GxFsStage* g = &k->s[st];
        char sw[5], kc[48], ka[24];
        if (g->map != 0xFF) {
            swizzle(sw, g->texswz);
            int i = g->coord;
            if (g->ind) {  /* in texels: wrapped, moved by the lookup, added to the stage's before */
                uint32_t v = g->ind, ws = bits(v, 13, 3), wt = bits(v, 16, 3), fmt = bits(v, 2, 2), bias = bits(v, 4, 3), mid = bits(v, 9, 2), n = bits(v, 0, 2);
                if (link >> (16 + i) & 1) put(&o, "  w = q%d.xy / q%d.z * uI[%d].xy;\n", i, i, 10 + g->map);
                else put(&o, "  w = q%d * uI[%d].xy;\n", i, 10 + g->map);
                for (int a = 0; a < 2; a++) {
                    uint32_t wr = a ? wt : ws; char x = "xy"[a];
                    if (wr >= 6) put(&o, "  w.%c = 0.0;\n", x);
                    else if (wr) put(&o, "  w.%c = w.%c - %d.0 * floor(w.%c / %d.0);\n", x, x, 512 >> wr, x, 512 >> wr);
                }
                if (mid && (int)n < k->nind) {
                    int low = fmt == 1 ? 32 : fmt == 2 ? 16 : 8;
                    const char* b = fmt ? "1.0" : "-128.0";
                    put(&o, "  { F3 d = i%u", n);
                    if (fmt) put(&o, " - %d.0 * floor(i%u / %d.0)", low, n, low);
                    if (bias) put(&o, " + F3(%s, %s, %s)", bias & 1 ? b : "0.0", bias & 2 ? b : "0.0", bias & 4 ? b : "0.0");
                    put(&o, "; w = w + F2(dot(uI[%u].xyz, d), dot(uI[%u].xyz, d)); }\n", 2 * mid - 2, 2 * mid - 1);
                }
                if (bits(v, 20, 1)) put(&o, "  w = w + wp;\n");
                put(&o, "  wp = w;\n  t = TEX(u%d, w * uI[%d].zw).%s;\n", g->map, 10 + g->map, sw);
            } else if (link >> (16 + i) & 1) put(&o, "  t = TEX(u%d, q%d.xy / q%d.z).%s;\n", g->map, i, i, sw);
            else put(&o, "  t = TEX(u%d, q%d).%s;\n", g->map, i, sw);
        } else put(&o, "  t = H4(0.0, 0.0, 0.0, 0.0);\n");
        if (g->ras != 0xFF) { swizzle(sw, g->rasswz); put(&o, "  s = v%d.%s;\n", g->ras, sw); }
        else put(&o, "  s = H4(0.0, 0.0, 0.0, 0.0);\n");
        if (g->kc < 8) { float v = 1.0f - (float)g->kc / 8.0f; snprintf(kc, sizeof kc, "H3(%.3f, %.3f, %.3f)", v, v, v); }
        else if (g->kc < 12) strcpy(kc, "0");
        else if (g->kc < 16) snprintf(kc, sizeof kc, "uK[%d].rgb", g->kc - 12);
        else { char x = k_c[(g->kc - 16) >> 2]; snprintf(kc, sizeof kc, "uK[%d].%c%c%c", g->kc & 3, x, x, x); }
        if (g->ka < 8) snprintf(ka, sizeof ka, "%.3f", 1.0f - (float)g->ka / 8.0f);
        else if (g->ka < 16) strcpy(ka, "0");
        else snprintf(ka, sizeof ka, "uK[%d].%c", g->ka & 3, k_c[(g->ka - 16) >> 2]);

        uint32_t e = g->cenv, bias = bits(e, 16, 2);
        char x[4][48], y[4][48];
        for (int i = 0; i < 4; i++) {  /* a, b, c, d */
            uint32_t v = bits(e, 12 - 4 * i, 4), w = bits(g->aenv, 13 - 3 * i, 3);
            sat(x[i], sizeof x[i], color_in(v, kc), i < 3 && v < 8 && (v & 1 ? over_a : over_c) >> (v >> 1) & 1);
            sat(y[i], sizeof y[i], alpha_in(w, ka), i < 3 && w < 4 && over_a >> w & 1);
        }
        const char* zero3 = "H3(0.0, 0.0, 0.0)";
        if (bias != 3) combine(&o, "c", 1, x[0], x[1], x[2], x[3], e);
        else {
            for (int i = 0; i < 4; i++) if (!strcmp(x[i], "0")) strcpy(x[i], zero3);
            uint32_t mode = bits(e, 20, 2) << 1 | bits(e, 18, 1);
            const char* op = mode & 1 ? "==" : ">";
            put(&o, "  { F3 m = floor(F3(%s) * 255.0 + 0.5), n = floor(F3(%s) * 255.0 + 0.5);\n", x[0], x[1]);
            if (mode < 6) {
                const char* w = mode < 2 ? "1.0, 0.0, 0.0" : mode < 4 ? "1.0, 256.0, 0.0" : "1.0, 256.0, 65536.0";
                put(&o, "    c = %s; if (dot(m, F3(%s)) %s dot(n, F3(%s))) c += %s; }\n", x[3], w, op, w, x[2]);
            } else {
                put(&o, "    c = %s; H3 w = %s;\n", x[3], x[2]);
                for (int i = 0; i < 3; i++) put(&o, "    if (m.%c %s n.%c) c.%c += w.%c;\n", k_c[i], op, k_c[i], k_c[i], k_c[i]);
                put(&o, "  }\n");
            }
            if (bits(e, 19, 1)) put(&o, "  c = SAT(c);\n");
        }
        uint32_t ae = g->aenv;
        if (bits(ae, 16, 2) != 3) combine(&o, "a", 0, y[0], y[1], y[2], y[3], ae);
        else {
            for (int i = 0; i < 4; i++) if (!strcmp(y[i], "0")) strcpy(y[i], "0.0");
            uint32_t mode = bits(ae, 20, 2) << 1 | bits(ae, 18, 1);
            const char* op = mode & 1 ? "==" : ">";
            /* below mode 6 the colour inputs' red is compared, as gx.frag */
            char p[64], q[64];
            snprintf(p, sizeof p, mode >= 6 ? "%s" : "(%s).r", mode >= 6 ? y[0] : !strcmp(x[0], "0") ? zero3 : x[0]);
            snprintf(q, sizeof q, mode >= 6 ? "%s" : "(%s).r", mode >= 6 ? y[1] : !strcmp(x[1], "0") ? zero3 : x[1]);
            put(&o, "  a = %s; if (floor(%s * 255.0 + 0.5) %s floor(%s * 255.0 + 0.5)) a += %s;\n", y[3], p, op, q, y[2]);
            if (bits(ae, 19, 1)) put(&o, "  a = SAT(a);\n");
        }
        uint32_t cd = bits(e, 22, 2), ad = bits(ae, 22, 2);
        put(&o, "  r%u.rgb = c;\n  r%u.a = a;\n", cd, ad);
        over_c = bits(e, 19, 1) ? over_c & ~(1 << cd) : over_c | 1 << cd;
        over_a = bits(ae, 19, 1) ? over_a & ~(1 << ad) : over_a | 1 << ad;
    }
    if (over_c & 1 || over_a & 1) put(&o, "  r0 = SAT(r0);\n");
    char t0[32], t1[32];
    int f0 = acmp(t0, sizeof t0, k->atest & 7, "uA[0].x"), f1 = acmp(t1, sizeof t1, k->atest >> 3 & 7, "uA[0].y");
    uint32_t lg = k->atest >> 6 & 3;  /* and, or, xor, xnor */
    if (f0 != 2) strcpy(t0, f0 ? "true" : "false");
    if (f1 != 2) strcpy(t1, f1 ? "true" : "false");
    int pass = f0 != 2 && f1 != 2 ? (lg == 0 ? f0 & f1 : lg == 1 ? f0 | f1 : lg == 2 ? f0 != f1 : f0 == f1)
             : lg == 1 && (f0 == 1 || f1 == 1) ? 1 : lg == 0 && (!f0 || !f1) ? 0 : 2;
    static const char* const lop[4] = {"&&", "||", "!=", "=="};
    if (pass == 2) put(&o, "  H a8 = floor(r0.a * 255.0 + 0.5);\n  if (!((%s) %s (%s))) discard;\n", t0, lop[lg], t1);
    else if (!pass) put(&o, "  discard;\n");
    if (k->fog) {
        put(&o, "  H g = SAT((vf * uF[0].x + uF[0].y) / (vf * uF[0].z + uF[0].w));\n");
        if (k->fog == 4) put(&o, "  g = 1.0 - exp2(-8.0 * g);\n");
        else if (k->fog == 5) put(&o, "  g = 1.0 - exp2(-8.0 * g * g);\n");
        else if (k->fog == 6) put(&o, "  g = exp2(-8.0 * (1.0 - g));\n");
        else if (k->fog == 7) put(&o, "  g = 1.0 - g; g = exp2(-8.0 * g * g);\n");
        put(&o, "  r0.rgb = LERP(r0.rgb, uG[0].rgb, g);\n");
    }
    if (!cg) put(&o, "  o_blend = r0;\n");  /* render_gl.c blends with the second output */
    if (k->const_alpha) put(&o, "  r0.a = uA[0].z;\n");
    put(&o, cg ? "  return r0;\n}\n" : "  o_color = r0;\n}\n");
    return o.n < size;
}

/* ---- the file of materials ---- */
#define MAGIC 0x3354414Du  /* "MAT3": another number when a key changes its meaning */
void gx_material_append(const char* path, const GxFsKey* fk, const GxVsKey* vk) {
    FILE* f = fopen(path, "ab");
    if (!f) return;
    uint32_t h[3] = {MAGIC, sizeof *fk, sizeof *vk};
    fwrite(h, sizeof h, 1, f); fwrite(fk, sizeof *fk, 1, f); fwrite(vk, sizeof *vk, 1, f);
    fclose(f);
}
int gx_material_read(const char* path, void (*each)(const GxFsKey* fk, const GxVsKey* vk)) {
    FILE* f = fopen(path, "rb");
    uint32_t h[3];
    GxFsKey fk; GxVsKey vk;
    int n = 0;
    while (f && fread(h, sizeof h, 1, f) == 1 && h[0] == MAGIC && h[1] == sizeof fk && h[2] == sizeof vk &&
           fread(&fk, sizeof fk, 1, f) == 1 && fread(&vk, sizeof vk, 1, f) == 1) { each(&fk, &vk); n++; }
    if (f) fclose(f);
    if (f && !n) remove(path);  /* of another version: what is appended to it would never be read */
    return n;
}

/* one lit sum (colour, or alpha, or both when they agree) into `name` */
static void lit_sum(Out* o, const char* name, uint32_t ctl) {
    uint32_t mask = bits(ctl, 2, 4) | bits(ctl, 11, 4) << 4, diff = bits(ctl, 7, 2);
    int atten = bits(ctl, 9, 1), spot = bits(ctl, 10, 1);
    put(o, "  F4 %s = F4(0.0, 0.0, 0.0, 0.0);\n", name);
    for (int i = 0; i < 8; i++) {
        if (!(mask >> i & 1)) continue;
        int b = 5 * i;
        put(o, "  { F3 l = uL[%d].xyz - pv; float att = 1.0;\n", b + 3);
        if (atten && spot)
            put(o, "    float d2 = dot(l, l); float d = sqrt(d2); l = l / max(d, 1e-6); float e = max(0.0, dot(l, uL[%d].xyz));\n"
                   "    att = max(0.0, dot(uL[%d].xyz, F3(1.0, e, e * e))) / max(1e-6, dot(uL[%d].xyz, F3(1.0, d, d2)));\n", b + 4, b + 1, b + 2);
        else if (atten)
            put(o, "    l = normalize(l); float e = 0.0; if (dot(n, l) >= 0.0) e = max(0.0, dot(n, uL[%d].xyz));\n"
                   "    att = max(0.0, dot(uL[%d].xyz, F3(1.0, e, e * e))) / max(1e-6, dot(uL[%d].xyz, F3(1.0, e, e * e)));\n", b + 4, b + 1, b + 2);
        else if (diff) put(o, "    l = normalize(l);\n");
        if (diff == 1) put(o, "    att = att * dot(l, n);\n");
        else if (diff) put(o, "    att = att * max(0.0, dot(l, n));\n");
        put(o, "    %s += att * uL[%d]; }\n", name, b);
    }
}

int gx_material_vs(const GxVsKey* k, int cg, char* text, int size) {
    Out o = {text, 0, size};
    int ntex = 0;
    for (int i = 0; i < 8; i++) if (k->gen[i]) ntex = i + 1;
    put(&o, "%s", cg ? k_cg : k_glsl);
    for (int i = 0; i < 11; i++) {
        int rows = i == 4 ? 5 * k->nlights : i == 5 || i == 6 ? 3 * ntex : (i == 9 && !k->mtx && !k->tmtx) || (i == 10 && (!k->mtx || !k->nlights)) ? 0 : g_gx_mat_vs[i].rows;
        if (rows) put(&o, "uniform F4 %s[%d];\n", g_gx_mat_vs[i].name, rows);
    }
    const char* e = cg ? ",\n  " : ";\n";
    const char* in = cg ? "" : "in ";
    if (cg) put(&o, "void main(\n  ");
    put(&o, "%sF%d aPos%s", in, k->pos_n, e);
    if (k->nrm) put(&o, "%sF3 aNrm%s", in, e);
    for (int i = 0; i < 2; i++) if (k->cols >> i & 1) put(&o, "%sF4 aCol%d%s", in, i, e);
    for (int i = 0; i < 8; i++) if (k->tex_n[i]) put(&o, k->tex_n[i] == 1 ? "%sfloat aTex%d%s" : "%sF2 aTex%d%s", in, i, e);
    if (k->mtx) put(&o, "%sfloat aMtx%s", in, e);
    for (int i = 0; i < 8; i++) if (k->tmtx >> i & 1) put(&o, "%sfloat aTm%d%s", in, i, e);
    for (int i = 0; i < 2; i++) if (k->out_col >> i & 1) put(&o, cg ? "out F4 v%d : COLOR%d,\n  " : "out F4 v%d;\n", i, i);
    for (int i = 0; i < 8; i++)
        if (k->out_tex >> i & 1) put(&o, cg ? "out F%d q%d : TEXCOORD%d,\n  " : "out F%d q%d;\n", k->out_proj >> i & 1 ? 3 : 2, i, i);
    if (k->out_fog) put(&o, cg ? "out float vf : TEXCOORD8,\n  " : "out float vf;\n");
    put(&o, cg ? "out F4 oPos : POSITION) {\n" : "void main() {\n  F4 oPos;\n");
    put(&o, k->pos_n == 2 ? "  F4 p = F4(aPos, 0.0, 1.0);\n" : "  F4 p = F4(aPos, 1.0);\n");
    int lit = k->nlights > 0;
    if (k->mtx)
        put(&o, "  int i = int(aMtx);\n  p.xyz = p.xyz * uS[0].x;\n  F3 pv = F3(dot(uR[i], p), dot(uR[i + 1], p), dot(uR[i + 2], p));\n"
                "  F4 pc = F4(pv, 1.0);\n");
    else {
        if (lit) put(&o, "  F3 pv = F3(dot(uV[0], p), dot(uV[1], p), dot(uV[2], p));\n");
        put(&o, "  F4 pc = p;\n");
    }
    put(&o, "  oPos = F4(dot(uM[0], pc), dot(uM[1], pc), dot(uM[2], pc), dot(uM[3], pc));\n");
    if (lit) {
        if (!k->nrm) put(&o, "  F3 n = F3(0.0, 0.0, 0.0);\n");
        else {
            if (k->mtx) put(&o, "  int j = i; if (j > 31) j = j - 32;\n  F3 n = F3(dot(uQ[j].xyz, aNrm), dot(uQ[j + 1].xyz, aNrm), dot(uQ[j + 2].xyz, aNrm));\n");
            else put(&o, "  F3 n = F3(dot(uN[0].xyz, aNrm), dot(uN[1].xyz, aNrm), dot(uN[2].xyz, aNrm));\n");
            put(&o, "  n = n * (1.0 / sqrt(max(dot(n, n), 1e-20)));\n");
        }
    }
    int cols = k->out_col;
    for (int i = 0; i < 8; i++) if (k->gen[i] == GXT_COLOR0 || k->gen[i] == GXT_COLOR1) cols |= 1 << (k->gen[i] - GXT_COLOR0);
    for (int c = 0; c < 2; c++) {
        if (!(cols >> c & 1)) continue;
        uint32_t cc = k->cctl[c], ac = k->actl[c];
        if (!(cc >> 15)) { put(&o, "  F4 w%d = F4(0.0, 0.0, 0.0, 0.0);\n", c); continue; }
        char vc[24];
        snprintf(vc, sizeof vc, k->cols >> c & 1 ? "aCol%d" : "F4(1.0, 1.0, 1.0, 1.0)", c);
        put(&o, "  F4 w%d = F4((%s).rgb, (%s).a);\n", c, cc & 1 ? vc : c ? "uB[1]" : "uB[0]", ac & 1 ? vc : c ? "uB[1]" : "uB[0]");
        const uint32_t LB = 0x787C | 7 << 7;  /* the bits of the sum: lights, diffuse, attenuation */
        char nc[8] = "", na[8] = "";
        snprintf(nc, sizeof nc, "lc%d", c); snprintf(na, sizeof na, "la%d", c);
        if (cc & 2) lit_sum(&o, nc, cc);
        if (ac & 2) { if (cc & 2 && (cc & LB) == (ac & LB)) strcpy(na, nc); else lit_sum(&o, na, ac); }
        if (cc & 2) put(&o, "  w%d.rgb = w%d.rgb * SAT((%s).rgb + %s.rgb);\n", c, c, cc & 1 << 6 ? vc : c ? "uB[3]" : "uB[2]", nc);
        if (ac & 2) put(&o, "  w%d.a = w%d.a * SAT((%s).a + %s.a);\n", c, c, ac & 1 << 6 ? vc : c ? "uB[3]" : "uB[2]", na);
        if (k->out_col >> c & 1) put(&o, "  v%d = w%d;\n", c, c);
    }
    for (int i = 0; i < 8; i++) {
        if (!(k->out_tex >> i & 1)) continue;
        int pr = k->out_proj >> i & 1, src = k->src[i], tn = src > 4 ? k->tex_n[src - 5] : 0;
        const char* xy = pr ? "" : ".xy";
        char raw[64];  /* the source as stored, x and y */
        if (src > 4) snprintf(raw, sizeof raw, tn == 0 ? "F2(0.0, 0.0)" : tn == 1 ? "F2(aTex%d, 0.0)" : "aTex%d", src - 5);
        else snprintf(raw, sizeof raw, "%s", src ? (k->nrm ? "aNrm.xy" : "F2(0.0, 0.0)") : "p.xy");
        const char* z = src > 4 ? "1.0" : src ? (k->nrm ? "aNrm.z" : "0.0") : "p.z";
        switch (k->gen[i]) {
        case GXT_NONE: put(&o, "  q%d = F3(0.0, 0.0, 1.0)%s;\n", i, xy); break;
        case GXT_COLOR0: case GXT_COLOR1: put(&o, "  q%d = F3(w%d.rg, 1.0)%s;\n", i, k->gen[i] - GXT_COLOR0, xy); break;
        case GXT_EMBOSS:
            if (src > 4) put(&o, "  q%d = F3(%s * uX[%d].xy, 1.0)%s;\n", i, raw, src - 5, xy);
            else put(&o, "  q%d = F3(%s, 1.0)%s;\n", i, raw, xy);  /* shortcut: unscaled geometry source, no such state seen */
            break;
        case GXT_LINEAR:
            put(&o, "  { F4 b = F4(%s, %s, 1.0);\n", raw, z);
            if (pr) put(&o, "    q%d = F3(dot(uT[%d], b), dot(uT[%d], b), dot(uT[%d], b)); }\n", i, 3 * i, 3 * i + 1, 3 * i + 2);
            else put(&o, "    q%d = F2(dot(uT[%d], b), dot(uT[%d], b)); }\n", i, 3 * i, 3 * i + 1);
            break;
        default: {
            int fl = k->gflags[i], ix = k->tmtx >> i & 1;
            put(&o, "  { F4 b = F4(%s%s, %s, 1.0); F3 d;\n", raw, "", !ix || fl & 8 ? z : "1.0");
            if (ix) {
                if (src > 4) put(&o, "    b.xy = b.xy * uX[%d].xy;\n", src - 5);
                else if (!src && !k->mtx) put(&o, "    b.xy%s = b.xy%s * uS[0].x;\n", fl & 8 ? "z" : "", fl & 8 ? "z" : "");
                put(&o, "    int h = int(aTm%d);\n    d = F3(dot(uR[h], b), dot(uR[h + 1], b), %s);\n", i, fl & 1 ? "dot(uR[h + 2], b)" : "1.0");
            } else put(&o, "    d = F3(dot(uT[%d], b), dot(uT[%d], b), dot(uT[%d], b));\n", 3 * i, 3 * i + 1, 3 * i + 2);
            if (fl & 2) put(&o, "    d = normalize(d);\n");
            if (fl & 4) put(&o, "    F4 g = F4(d, 1.0); d = F3(dot(uP[%d], g), dot(uP[%d], g), dot(uP[%d], g));\n", 3 * i, 3 * i + 1, 3 * i + 2);
            put(&o, "    q%d = d%s; }\n", i, xy);
        } }
    }
    /* perspective: clip w; orthographic (w is 1): the depth 0..1. As one formula the uniforms of fog() expect */
    if (k->out_fog) put(&o, k->out_fog & 2 ? "  vf = oPos.z * 0.5 + 0.5;\n" : "  vf = oPos.w;\n");
    put(&o, cg ? "}\n" : "  gl_Position = oPos;\n}\n");
    return o.n < size;
}
