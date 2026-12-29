/* SR_GENSHADER=1 (needs SR_VCACHE=1): the desktop draws with the Vita's own material shaders (gx_material.c, as
 * GLSL) from its compact vertices, so they are tested here against the ubershader's picture. A draw they cannot do
 * is left to the ubershader. SR_GENTEXT=1: the texts to build/gen_shaders.txt,
 * and as Cg to build/gen_cg/ (an existing folder). SR_GENKEYS=<file>: the materials met, for the Vita to have them ready. Slow: a buffer upload per draw. */
#include <SDL.h>
#include <SDL_opengl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gx_material.h"
#include "runtime.h"

#define FN(X) \
    X(PFNGLGENBUFFERSPROC, glGenBuffers) X(PFNGLBINDBUFFERPROC, glBindBuffer) X(PFNGLBUFFERDATAPROC, glBufferData) \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray) \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) X(PFNGLCREATESHADERPROC, glCreateShader) \
    X(PFNGLSHADERSOURCEPROC, glShaderSource) X(PFNGLCOMPILESHADERPROC, glCompileShader) X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, glCreateProgram) X(PFNGLATTACHSHADERPROC, glAttachShader) \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram) X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) X(PFNGLUNIFORM1IPROC, glUniform1i) \
    X(PFNGLUNIFORM4FVPROC, glUniform4fv) X(PFNGLGETATTRIBLOCATIONPROC, glGetAttribLocation)
#define DECL(t, n) static t p_##n;
FN(DECL)

typedef struct { GxFsKey fk; GxVsKey vk; GLuint prog; GLint u[17], pos, nrm, col[2], tex[8], mtx, tm[8]; } Prog;
static Prog g_progs[512];
static int g_n;
static GLuint g_vao, g_vbo, g_ibo;
static FILE* g_text;

int gen_on(void) {
    static int on = -1;
    if (on < 0) { const char* e = getenv("SR_GENSHADER"); on = e && atoi(e); }
    return on;
}
/* a texture handed over as BC1 (SR_GENSHADER), to the bound GL texture */
void gen_bc1(const GxTexture* t) {
    static PFNGLCOMPRESSEDTEXIMAGE2DPROC up;
    if (!up) up = (PFNGLCOMPRESSEDTEXIMAGE2DPROC)SDL_GL_GetProcAddress("glCompressedTexImage2D");
    up(GL_TEXTURE_2D, 0, 0x83F1 /* RGBA_S3TC_DXT1 */, (GLsizei)t->width, (GLsizei)t->height, 0, (GLsizei)(t->width * t->height / 2), t->rgba);
}

static GLuint shader(GLenum type, const char* text) {
    const char* parts[2] = {"#version 330 core\n", text};
    GLuint s = p_glCreateShader(type);
    p_glShaderSource(s, 2, parts, NULL);
    p_glCompileShader(s);
    GLint ok;
    p_glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[4096]; p_glGetShaderInfoLog(s, sizeof log, NULL, log); rt_fatal("[gen] %s\n%s", log, text); }
    return s;
}
static Prog* program(const GxFsKey* fk, const GxVsKey* vk) {
    for (int i = 0; i < g_n; i++) if (!memcmp(&g_progs[i].fk, fk, sizeof *fk) && !memcmp(&g_progs[i].vk, vk, sizeof *vk)) return &g_progs[i];
    if (g_n == 512) rt_fatal("[gen] too many materials");
    static char vt[32768], ft[32768];
    if (!gx_material_vs(vk, 0, vt, sizeof vt) || !gx_material_fs(fk, 0, ft, sizeof ft)) rt_fatal("[gen] a shader text is too long");
    if (g_text) fprintf(g_text, "==== %d vertex\n%s==== %d fragment\n%s", g_n, vt, g_n, ft), fflush(g_text);
    if (g_text) {  /* the Vita's texts, to check them with another compiler */
        gx_material_vs(vk, 1, vt, sizeof vt); gx_material_fs(fk, 1, ft, sizeof ft);
        char path[64]; FILE* o;
        snprintf(path, sizeof path, "build/gen_cg/%03d.vs", g_n); if ((o = fopen(path, "w"))) { fputs(vt, o); fclose(o); }
        snprintf(path, sizeof path, "build/gen_cg/%03d.fs", g_n); if ((o = fopen(path, "w"))) { fputs(ft, o); fclose(o); }
        gx_material_vs(vk, 0, vt, sizeof vt); gx_material_fs(fk, 0, ft, sizeof ft);
    }
    if (getenv("SR_GENKEYS")) gx_material_append(getenv("SR_GENKEYS"), fk, vk);
    Prog* p = &g_progs[g_n++];
    p->fk = *fk; p->vk = *vk;
    p->prog = p_glCreateProgram();
    p_glAttachShader(p->prog, shader(GL_VERTEX_SHADER, vt));
    p_glAttachShader(p->prog, shader(GL_FRAGMENT_SHADER, ft));
    p_glLinkProgram(p->prog);
    GLint ok;
    p_glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[4096]; p_glGetProgramInfoLog(p->prog, sizeof log, NULL, log); rt_fatal("[gen] %s\n%s\n%s", log, vt, ft); }
    p_glUseProgram(p->prog);
    char n[16];
    for (int i = 0; i < 17; i++) p->u[i] = p_glGetUniformLocation(p->prog, i < 11 ? g_gx_mat_vs[i].name : g_gx_mat_fs[i - 11].name);
    for (int i = 0; i < 8; i++) {
        snprintf(n, sizeof n, "u%d", i); GLint l = p_glGetUniformLocation(p->prog, n); if (l >= 0) p_glUniform1i(l, i);
        snprintf(n, sizeof n, "aTex%d", i); p->tex[i] = p_glGetAttribLocation(p->prog, n);
        snprintf(n, sizeof n, "aTm%d", i); p->tm[i] = p_glGetAttribLocation(p->prog, n);
    }
    p->pos = p_glGetAttribLocation(p->prog, "aPos"); p->nrm = p_glGetAttribLocation(p->prog, "aNrm");
    p->col[0] = p_glGetAttribLocation(p->prog, "aCol0"); p->col[1] = p_glGetAttribLocation(p->prog, "aCol1");
    p->mtx = p_glGetAttribLocation(p->prog, "aMtx");
    rt_log("[gen] material %d: %d stages, link %07X, %d lights", g_n - 1, fk->stages, gx_material_link(fk), vk->nlights);
    return p;
}

static uint32_t g_on_attr;
static void attr(GLint loc, int n, GLenum type, int norm, int stride, int off) {
    if (loc < 0) return;
    p_glEnableVertexAttribArray((GLuint)loc);
    p_glVertexAttribPointer((GLuint)loc, n, type, (GLboolean)norm, stride, (void*)(size_t)off);
    g_on_attr |= 1u << loc;
}

/* 1: drawn (its program, vertex array and array buffer stay bound) */
int gen_draw(const GxFrame* f, const GxUniforms* u, const GxXTab* x, const GxCmd* c, unsigned frame) {
    static GxMatUniforms m;
    GxFsKey fk; GxVsKey vk;
    /* SR_GENONLY=1: what the Vita cannot draw is left out here too, not given to the ubershader */
    static int only = -1;
    if (only < 0) only = getenv("SR_GENONLY") && atoi(getenv("SR_GENONLY"));
    if (!c->copy[GXV_WHERE]) return only;
    if (!g_vao) {
#define LOAD(t, n) p_##n = (t)SDL_GL_GetProcAddress(#n);
        FN(LOAD)
        p_glGenVertexArrays(1, &g_vao); p_glGenBuffers(1, &g_vbo); p_glGenBuffers(1, &g_ibo);
        if (getenv("SR_GENTEXT")) g_text = fopen("build/gen_shaders.txt", "w");
    }
    const GxLayout* l = &g_gx_layouts[c->copy[GXV_LAYOUT]];
    if (!gx_material(f, u, x, c, l, &fk, &vk, &m)) return only;
    for (int j = 0; j < 4; j++) {  /* the viewport's signs, as gx.vert */
        if (u->xfr[0x1A] >> 31) m.m[0][j] = -m.m[0][j];
        if (u->xfr[0x1B] >> 31) m.m[1][j] = -m.m[1][j];
    }
    Prog* p = program(&fk, &vk);
    /* SR_GENSKIP=FRAME (debugging): on presented frame FRAME + k the ubershader draws material k: which one differs */
    static int skip = -1;
    if (skip < 0) { const char* e = getenv("SR_GENSKIP"); skip = e ? atoi(e) : 0; }
    if (skip && (int)frame - skip == (int)(p - g_progs)) return 0;
    static unsigned draws, twice, last;
    draws++; twice += fk.const_alpha == 2;
    if (frame / 300 != last) { last = frame / 300; rt_log("[gen] frame %u: %u draws, %u blended with a constant stored alpha", frame, draws, twice); draws = twice = 0; }
    p_glUseProgram(p->prog);
    for (int i = 0; i < 17; i++) {
        const GxMatArray* a = i < 11 ? &g_gx_mat_vs[i] : &g_gx_mat_fs[i - 11];
        int rows = i == 4 ? (vk.nlights ? 5 * vk.nlights : 1) : a->rows;
        if (p->u[i] >= 0) p_glUniform4fv(p->u[i], rows, (const float*)((const char*)&m + a->off));
    }
    static const GLenum ty[5] = {GL_UNSIGNED_BYTE, GL_BYTE, GL_UNSIGNED_SHORT, GL_SHORT, GL_FLOAT};
    p_glBindVertexArray(g_vao);
    p_glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    p_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)c->copy[GXV_COUNT] * l->stride, gx_vertex_data(f, c), GL_STREAM_DRAW);
    for (GLuint i = 0; i < 32; i++) if (g_on_attr >> i & 1) p_glDisableVertexAttribArray(i);
    g_on_attr = 0;
    attr(p->pos, l->pos.n, ty[l->pos.fmt], 0, l->stride, l->pos.off);
    attr(p->nrm, l->nrm.n, ty[l->nrm.fmt], 0, l->stride, l->nrm.off);
    for (int i = 0; i < 2; i++) attr(p->col[i], 4, GL_UNSIGNED_BYTE, 1, l->stride, l->col[i] - 1);
    for (int i = 0; i < 8; i++) {
        attr(p->tex[i], l->tex[i].n, ty[l->tex[i].fmt], 0, l->stride, l->tex[i].off);
        attr(p->tm[i], 1, GL_UNSIGNED_BYTE, 0, l->stride, l->mtx[1 + i] - 1);
    }
    attr(p->mtx, 1, GL_UNSIGNED_BYTE, 0, l->stride, l->mtx[0] - 1);
    uint32_t base = f->idx[c->a];  /* the expanded indices, from this draw's first vertex */
    for (uint32_t i = 1; i < c->b; i++) if (f->idx[c->a + i] < base) base = f->idx[c->a + i];
    static uint32_t* ix; static uint32_t cap;
    if (c->b > cap) ix = realloc(ix, (cap = 2 * c->b) * sizeof *ix);
    for (uint32_t i = 0; i < c->b; i++) ix[i] = f->idx[c->a + i] - base;
    p_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    p_glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)c->b * 4, ix, GL_STREAM_DRAW);
    glDrawElements(c->prim == GXP_TRIANGLES ? GL_TRIANGLES : c->prim == GXP_LINES ? GL_LINES : GL_POINTS, (GLsizei)c->b, GL_UNSIGNED_INT, NULL);
    return 1;
}
