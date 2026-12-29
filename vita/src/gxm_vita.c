/* PS Vita renderer (docs/notes/vita-research.md): the game's geometry, textures and materials (lighting, TEV, alpha
 * test, fog, blending). Not yet: draws that use a copy of the picture, points, exact scissor.
 *
 * - The vertices are drawn where gx_vcache.c keeps them, in the compact format (GxLayout).
 * - Each material has a small shader pair of its own (gx_material.c), compiled with the user's libshacccg
 *   (ur0:data/libshacccg.suprx) and kept in ux0:data/sonicriders/shaders/. The materials met are listed in
 *   materials.bin there, and made ready at the next start; one that is not ready is compiled when it is first drawn
 *   (~80 ms, logged). Without the compiler, or with SR_VITA_NULL=1, null_vita.c goes on without a picture.
 * - The game's EFB is an off-screen 640 x 528 surface; at a copy to the XFB it is shown 4:3 on the screen.
 * - SR_SCREENSHOT=<frame>[,...]: shot_<frame>.bmp in ux0:data/sonicriders/debug/ (needs SR_DEBUG=1), the same frame numbers as on the PC.
 * All calls are on the render thread (null_vita.c), except gxm_map. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/shacccg.h>

#include "gx_material.h"
#include "gx_render.h"
#include "runtime.h"

#define SCR_W 960
#define SCR_H 544
#define EFB_W 640
#define EFB_H 528
#define NBUF 2
#define ALIGN(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
#define DIR "ux0:data/sonicriders/"
int vita_debug(void);  /* platform_vita.c */

static int g_on;
static SceGxmContext* g_ctx;
static SceGxmRenderTarget *g_rt_efb, *g_rt_scr;
static SceGxmColorSurface g_efb, g_scr[NBUF];
static SceGxmDepthStencilSurface g_efb_ds, g_scr_ds;
static SceGxmSyncObject* g_sync[NBUF];
static void *g_efb_px, *g_scr_px[NBUF];
static SceGxmTexture g_efb_tex;
static SceGxmShaderPatcher* g_patcher;
static int g_back;

/* a step of the set-up failed: say which and go on without a picture */
#define TRY(call) do { int rc_ = (call); if (rc_ < 0) { rt_log("[gxm] %s failed (0x%08X)", #call, rc_); return 0; } } while (0)

/* ---- memory ---- */
int gxm_map(void* mem, uint32_t size) { return g_on ? sceGxmMapMemory(mem, size, SCE_GXM_MEMORY_ATTRIB_READ) : 0; }

static void* mem_alloc(SceKernelMemBlockType type, unsigned size) {
    size = ALIGN(size, type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW ? 256 * 1024 : 4096);
    SceUID uid = sceKernelAllocMemBlock("gxm", type, size, NULL);
    void* mem = NULL;
    if (uid < 0 || sceKernelGetMemBlockBase(uid, &mem) < 0) { rt_log("[gxm] no memory for %u KB (0x%08X)", size >> 10, uid); return NULL; }
    return mem;
}
static void* gpu_alloc(SceKernelMemBlockType type, unsigned size) {
    void* mem = mem_alloc(type, size);
    size = ALIGN(size, type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW ? 256 * 1024 : 4096);
    int rc = mem ? sceGxmMapMemory(mem, size, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE) : -1;
    if (rc < 0) { rt_log("[gxm] mapping %u KB failed (0x%08X)", size >> 10, rc); return NULL; }
    return mem;
}
static void* usse_alloc(int fragment, unsigned size, unsigned* off) {
    void* mem = mem_alloc(SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, size);
    if (!mem) return NULL;
    size = ALIGN(size, 4096);
    int rc = fragment ? sceGxmMapFragmentUsseMemory(mem, size, off) : sceGxmMapVertexUsseMemory(mem, size, off);
    if (rc < 0) { rt_log("[gxm] mapping shader memory failed (0x%08X)", rc); return NULL; }
    return mem;
}
static void* patcher_alloc(void* user, unsigned size) { (void)user; return malloc(size); }
static void patcher_free(void* user, void* mem) { (void)user; free(mem); }

/* ---- shaders ---- */
static const char k_fs[] = "float4 main(float4 c : COLOR) : COLOR { return c; }\n";
/* a rectangle: clears and the picture on the screen */
static const char k_rect_vs[] =
    "void main(float2 aPos, uniform float4 uRect, uniform float4 uUv, uniform float4 uCol, uniform float4 uZ,\n"
    "  out float4 oPos : POSITION, out float4 oCol : COLOR, out float2 oUv : TEXCOORD0) {\n"
    "  oPos = float4(uRect.xy + aPos * uRect.zw, uZ.x, 1.0);\n"
    "  oCol = uCol;\n"
    "  oUv = uUv.xy + aPos * uUv.zw;\n"
    "}\n";
static const char k_tex_fs[] =
    "float4 main(float2 uv : TEXCOORD0, uniform sampler2D t : TEXUNIT0) : COLOR { return float4(tex2D(t, uv).rgb, 1.0); }\n";

static SceShaccCgSourceFile g_src;
static SceShaccCgSourceFile* open_cb(const char* name, const SceShaccCgSourceLocation* loc, const SceShaccCgCompileOptions* o,
                                     const char** err) {
    (void)name; (void)loc; (void)o; (void)err;
    return &g_src;
}
static unsigned g_compiled, g_cached;
/* the file of a compiled shader: the hash of its text */
static void cache_path(const char* text, int fragment, char* path, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (const char* p = text; *p; p++) h = (h ^ (uint8_t)*p) * 0x100000001B3ull;
    snprintf(path, n, DIR "shaders/%016llx.%cgxp", (unsigned long long)h, fragment ? 'f' : 'v');
}
static SceGxmProgram* cache_load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    SceGxmProgram* p = n > 0 ? malloc((size_t)n) : NULL;
    /* a file cut short (power lost while writing) must not reach the GPU: its size is checked first */
    if (p && (fread(p, 1, (size_t)n, f) != (size_t)n || n < 16 || ALIGN(sceGxmProgramGetSize(p), 4) != (SceSize)n || sceGxmProgramCheck(p) < 0)) { free(p); p = NULL; }
    fclose(f);
    return p;
}
static SceGxmProgram* compile(const char* text, int fragment) {
    char path[96];
    cache_path(text, fragment, path, sizeof path);
    SceGxmProgram* p = cache_load(path);
    if (p) { g_cached++; return p; }
    g_compiled++;
    g_src.fileName = fragment ? "f.cg" : "v.cg";
    g_src.text = text;
    g_src.size = strlen(text);
    SceShaccCgCallbackList cb;
    sceShaccCgInitializeCallbackList(&cb, SCE_SHACCCG_TRIVIAL);
    cb.openFile = open_cb;
    SceShaccCgCompileOptions o;
    sceShaccCgInitializeCompileOptions(&o);
    o.mainSourceFile = g_src.fileName;
    o.targetProfile = fragment ? SCE_SHACCCG_PROFILE_FP : SCE_SHACCCG_PROFILE_VP;
    o.entryFunctionName = "main";
    o.locale = SCE_SHACCCG_ENGLISH;
    o.useFx = 1;
    o.optimizationLevel = 3;
    o.useFastmath = 1;
    o.useFastint = 1;
    const SceShaccCgCompileOutput* out = sceShaccCgCompileProgram(&o, &cb, 0);
    if (out && out->programData) {
        p = malloc(out->programSize);
        memcpy(p, out->programData, out->programSize);
        FILE* f = fopen(path, "wb");
        if (f) { fwrite(p, 1, out->programSize, f); fclose(f); }
    }
    for (int i = 0; out && !p && i < out->diagnosticCount; i++) rt_log("[gxm] shader: %s", out->diagnostics[i].message);
    if (out) sceShaccCgDestroyCompileOutput(out);
    if (p && sceGxmProgramCheck(p) < 0) p = NULL;
    if (!p) rt_log("[gxm] a %s shader did not compile:\n%s", fragment ? "fragment" : "vertex", text);
    return p;
}

typedef struct { SceGxmProgram* gxp; SceGxmShaderPatcherId id; } Prog;
static int prog(Prog* p, const char* text, int fragment) {
    p->gxp = compile(text, fragment);
    if (!p->gxp) return 0;
    TRY(sceGxmShaderPatcherRegisterProgram(g_patcher, p->gxp, &p->id));
    return 1;
}
#define PARAM(p, name) sceGxmProgramFindParameterByName((p)->gxp, name)

static Prog g_fs, g_rect_vs, g_tex_fs;
static const SceGxmProgramParameter *g_rect_uRect, *g_rect_uUv, *g_rect_uCol, *g_rect_uZ;
static SceGxmVertexProgram* g_rect_vp;
static SceGxmFragmentProgram* g_present_fp;

/* BP 0x41 as the shader patcher wants it */
static SceGxmBlendInfo blend_info(uint32_t cm, int efb_alpha, int const_alpha) {
    const uint8_t sf[8] = {SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE, SCE_GXM_BLEND_FACTOR_DST_COLOR,
                           SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_COLOR, SCE_GXM_BLEND_FACTOR_SRC_ALPHA, SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                           efb_alpha ? SCE_GXM_BLEND_FACTOR_DST_ALPHA : SCE_GXM_BLEND_FACTOR_ONE,
                           efb_alpha ? SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : SCE_GXM_BLEND_FACTOR_ZERO};
    uint8_t df[8];
    memcpy(df, sf, sizeof df);
    df[2] = SCE_GXM_BLEND_FACTOR_SRC_COLOR;
    df[3] = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    SceGxmBlendInfo b;
    memset(&b, 0, sizeof b);
    b.colorMask = (cm >> 3 & 1 ? SCE_GXM_COLOR_MASK_R | SCE_GXM_COLOR_MASK_G | SCE_GXM_COLOR_MASK_B : 0) | (cm >> 4 & 1 ? SCE_GXM_COLOR_MASK_A : 0);
    b.colorFunc = b.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    b.colorSrc = b.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    b.colorDst = b.alphaDst = SCE_GXM_BLEND_FACTOR_ZERO;
    if (cm & 1) {
        if (cm >> 11 & 1) {
            b.colorFunc = b.alphaFunc = SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT;
            b.colorDst = b.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
        } else {
            b.colorSrc = sf[cm >> 8 & 7];
            b.colorDst = df[cm >> 5 & 7];
            if (!const_alpha) { b.alphaSrc = b.colorSrc; b.alphaDst = b.colorDst; }
        }
    }
    return b;
}
static SceGxmFragmentProgram* fragment_program(const Prog* fs, const Prog* vs, uint32_t cm, int efb_alpha, int const_alpha) {
    SceGxmBlendInfo b = blend_info(cm, efb_alpha, const_alpha);
    SceGxmFragmentProgram* fp = NULL;
    int rc = sceGxmShaderPatcherCreateFragmentProgram(g_patcher, fs->id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                                                      &b, vs->gxp, &fp);
    if (rc < 0) rt_log("[gxm] fragment program (blend %05X) failed (0x%08X)", cm, rc);
    return fp;
}
/* the plain rectangle's (clears), by the write masks */
static SceGxmFragmentProgram* rect_program(uint32_t mask) {
    static SceGxmFragmentProgram* fp[4];
    uint32_t i = mask >> 3 & 3;
    if (!fp[i]) fp[i] = fragment_program(&g_fs, &g_rect_vs, mask & 0x18, 0, 0);
    return fp[i];
}

/* ---- materials (gx_material.c) ---- */
/* a pair of shaders; its programs by vertex format and by blending are made when they are first used (no compiler) */
#define MAX_MAT 512
typedef struct Mat {
    GxFsKey fk; GxVsKey vk;
    int ok;
    Prog vs, fs;
    const SceGxmProgramParameter *uv[11], *uf[6];
    uint16_t nv[11], nf[6];                 /* components of each */
    int nvp, nfp;
    struct { uint32_t layout; SceGxmVertexProgram* p; } vp[16];
    struct { uint32_t key; SceGxmFragmentProgram* p; } fp[24];
} Mat;
static Mat* g_mat[MAX_MAT];
static int g_nmat;

static Mat* material(const GxFsKey* fk, const GxVsKey* vk) {
    for (int i = 0; i < g_nmat; i++)
        if (!memcmp(&g_mat[i]->vk, vk, sizeof *vk) && !memcmp(&g_mat[i]->fk, fk, sizeof *fk)) return g_mat[i];
    if (g_nmat == MAX_MAT) return NULL;
    Mat* m = calloc(1, sizeof *m);
    static char text[16384];
    m->fk = *fk; m->vk = *vk;
    g_mat[g_nmat++] = m;
    m->ok = gx_material_vs(vk, 1, text, sizeof text) && prog(&m->vs, text, 0) &&
            gx_material_fs(fk, 1, text, sizeof text) && prog(&m->fs, text, 1);
    if (!m->ok) return m;
    for (int i = 0; i < 17; i++) {
        const GxMatArray* a = i < 11 ? &g_gx_mat_vs[i] : &g_gx_mat_fs[i - 11];
        const SceGxmProgramParameter* p = PARAM(i < 11 ? &m->vs : &m->fs, a->name);
        unsigned n = p ? 4 * sceGxmProgramParameterGetArraySize(p) : 0;
        if (n > 4u * (unsigned)a->rows) n = 4u * (unsigned)a->rows;
        if (i < 11) { m->uv[i] = p; m->nv[i] = (uint16_t)n; } else { m->uf[i - 11] = p; m->nf[i - 11] = (uint16_t)n; }
    }
    return m;
}
static void material_ready(const GxFsKey* fk, const GxVsKey* vk) {
    GxFsKey k = *fk;
    if (k.const_alpha == 2) { k.const_alpha = 0; material(&k, vk); k.const_alpha = 1; }  /* two passes: apply_material */
    material(&k, vk);
}

static void add_attr(SceGxmVertexAttribute* a, int* n, const Mat* m, const char* name, int off, int fmt, int comps) {
    const SceGxmProgramParameter* p = PARAM(&m->vs, name);
    if (!p) return;  /* the compiler found it unused */
    a[*n].streamIndex = 0;
    a[*n].offset = (uint16_t)off;
    a[*n].format = (uint8_t)fmt;
    a[*n].componentCount = (uint8_t)comps;
    a[(*n)++].regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(p);
}
static SceGxmVertexProgram* vertex_program(Mat* m, uint32_t li) {
    for (int i = 0; i < m->nvp; i++) if (m->vp[i].layout == li) return m->vp[i].p;
    if (m->nvp == 16) return NULL;
    static const uint8_t fmt[5] = {SCE_GXM_ATTRIBUTE_FORMAT_U8, SCE_GXM_ATTRIBUTE_FORMAT_S8, SCE_GXM_ATTRIBUTE_FORMAT_U16,
                                   SCE_GXM_ATTRIBUTE_FORMAT_S16, SCE_GXM_ATTRIBUTE_FORMAT_F32};
    const GxLayout* l = &g_gx_layouts[li];
    SceGxmVertexAttribute a[24];
    int n = 0;
    char name[8];
    add_attr(a, &n, m, "aPos", l->pos.off, fmt[l->pos.fmt], l->pos.n);
    if (m->vk.nrm) add_attr(a, &n, m, "aNrm", l->nrm.off, fmt[l->nrm.fmt], 3);
    for (int i = 0; i < 2; i++) {
        snprintf(name, sizeof name, "aCol%d", i);
        if (m->vk.cols >> i & 1) add_attr(a, &n, m, name, l->col[i] - 1, SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4);
    }
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof name, "aTex%d", i);
        if (m->vk.tex_n[i]) add_attr(a, &n, m, name, l->tex[i].off, fmt[l->tex[i].fmt], l->tex[i].n);
        snprintf(name, sizeof name, "aTm%d", i);
        if (m->vk.tmtx >> i & 1) add_attr(a, &n, m, name, l->mtx[1 + i] - 1, SCE_GXM_ATTRIBUTE_FORMAT_U8, 1);
    }
    if (m->vk.mtx) add_attr(a, &n, m, "aMtx", l->mtx[0] - 1, SCE_GXM_ATTRIBUTE_FORMAT_U8, 1);
    SceGxmVertexStream st = {l->stride, SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    SceGxmVertexProgram* p = NULL;
    int rc = sceGxmShaderPatcherCreateVertexProgram(g_patcher, m->vs.id, a, (unsigned)n, &st, 1, &p);
    if (rc < 0) rt_log("[gxm] vertex program for format %u failed (0x%08X)", (unsigned)li, rc);
    m->vp[m->nvp].layout = li;
    m->vp[m->nvp++].p = p;
    return p;
}
static SceGxmFragmentProgram* material_blend(Mat* m, const GxUniforms* u, uint32_t cm) {
    if (!(cm & 1)) cm &= 0x18;
    int ea = (u->bp[0x43] & 7) == 1;
    uint32_t key = (cm & 0xFF9) | (uint32_t)ea << 16;
    for (int i = 0; i < m->nfp; i++) if (m->fp[i].key == key) return m->fp[i].p;
    if (m->nfp == 24) return NULL;
    m->fp[m->nfp].key = key;
    return m->fp[m->nfp++].p = fragment_program(&m->fs, &m->vs, cm, ea, m->fk.const_alpha);
}

/* ---- textures ---- */
/* by GxTexture id, in video memory until the texture is retired. Sizes that are powers of two are stored in the GPU's
 * order (Morton: y in bit 0), the others row by row */
#define TEX_POOL (48 << 20)
static SceClibMspace g_pool;
static struct { SceGxmTexture t; void* mem; uint32_t bytes; uint8_t state; } g_vt[65536];  /* state 1: ready, 2: no memory */
static SceGxmTexture g_no_tex;
static uint32_t g_tex_bytes, g_tex_peak, g_tex_new;

static inline uint32_t spread(uint32_t v) { v = (v | v << 8) & 0xFF00FF; v = (v | v << 4) & 0xF0F0F0F; v = (v | v << 2) & 0x33333333; return (v | v << 1) & 0x55555555; }
/* w x h elements of `size` bytes (4: pixels, 8: BC1 blocks) into Morton order; past the smaller side the squares follow one another */
static void to_morton(uint32_t* o, const uint32_t* s, uint32_t w, uint32_t h, uint32_t words) {
    uint32_t m = w < h ? w : h, sq = m * m;
    static uint32_t mx[1024];
    for (uint32_t x = 0; x < w; x++) mx[x] = (spread(x & (m - 1)) << 1) + x / m * (w > h ? sq : 0);
    for (uint32_t y = 0; y < h; y++) {
        uint32_t my = spread(y & (m - 1)) + (h > w ? y / m * sq : 0);
        if (words == 1) for (uint32_t x = 0; x < w; x++) o[my + mx[x]] = *s++;
        else for (uint32_t x = 0; x < w; x++, s += 2) { uint32_t i = 2 * (my + mx[x]); o[i] = s[0]; o[i + 1] = s[1]; }
    }
}

static const SceGxmTexture* texture(int id) {
    if (id < 0) return &g_no_tex;
    if (g_vt[id].state) return g_vt[id].state == 1 ? &g_vt[id].t : &g_no_tex;
    GxTexture* t = gx_texture_get(id);
    if (!t || !t->rgba) return &g_no_tex;
    uint32_t w = t->width, h = t->height, row = ALIGN(w, 8), bytes = t->bc1 ? w * h / 2 : row * h * 4;
    int pow2 = !(w & (w - 1)) && !(h & (h - 1)) && w >= 8 && h >= 8;
    uint32_t* mem = sceClibMspaceMemalign(g_pool, 16, bytes);
    g_vt[id].state = 2;
    if (!mem) { static int n; if (n++ < 10) rt_log("[gxm] no video memory for a %ux%u texture (%u KB in use)", w, h, g_tex_bytes >> 10); return &g_no_tex; }
    int rc;
    if (t->bc1) {
        to_morton(mem, (const uint32_t*)(const void*)t->rgba, w / 4, h / 4, 2);
        rc = sceGxmTextureInitSwizzled(&g_vt[id].t, mem, SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR, w, h, 0);
    } else if (pow2) {
        to_morton(mem, (const uint32_t*)(const void*)t->rgba, w, h, 1);
        rc = sceGxmTextureInitSwizzled(&g_vt[id].t, mem, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, w, h, 0);
    } else {
        for (uint32_t y = 0; y < h; y++) memcpy(mem + y * row, t->rgba + (size_t)y * w * 4, w * 4);
        rc = sceGxmTextureInitLinear(&g_vt[id].t, mem, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, w, h, 0);
    }
    if (rc < 0) { rt_log("[gxm] %ux%u texture failed (0x%08X)", w, h, rc); sceClibMspaceFree(g_pool, mem); return &g_no_tex; }
    free(t->rgba);  /* nobody else reads it */
    t->rgba = NULL;
    g_vt[id].mem = mem;
    g_vt[id].bytes = bytes;
    g_vt[id].state = 1;
    g_tex_new++;
    g_tex_bytes += bytes;
    if (g_tex_bytes > g_tex_peak) g_tex_peak = g_tex_bytes;
    return &g_vt[id].t;
}
/* the GPU is done with it (after sceGxmFinish) */
static void texture_free(int id) {
    if (g_vt[id].state == 1) {
        g_tex_bytes -= g_vt[id].bytes;
        sceClibMspaceFree(g_pool, g_vt[id].mem);
    }
    g_vt[id].state = 0;
}
static void bind_textures(const Mat* m, const GxCmd* c, const GxUniforms* u) {
    uint32_t maps = gx_material_maps(&m->fk);
    for (uint32_t k = 0; k < 8; k++) {
        if (!(maps >> k & 1)) continue;
        SceGxmTexture t = *texture(c->tex[k]);
        uint32_t mode = u->bp[(k >= 4 ? 0xA0 : 0x80) + (k & 3)];
        static const SceGxmTextureAddrMode wrap[4] = {SCE_GXM_TEXTURE_ADDR_CLAMP, SCE_GXM_TEXTURE_ADDR_REPEAT, SCE_GXM_TEXTURE_ADDR_MIRROR,
                                                      SCE_GXM_TEXTURE_ADDR_REPEAT};
        sceGxmTextureSetUAddrMode(&t, wrap[mode & 3]);
        sceGxmTextureSetVAddrMode(&t, wrap[mode >> 2 & 3]);
        sceGxmTextureSetMagFilter(&t, mode >> 4 & 1 ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMinFilter(&t, (mode >> 5 & 7) >= 4 ? SCE_GXM_TEXTURE_FILTER_LINEAR : SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmSetFragmentTexture(g_ctx, k, &t);
    }
}

/* ---- set-up ---- */
typedef struct { void* px; } DisplayData;
static void display_cb(const void* data) {
    SceDisplayFrameBuf fb = {sizeof fb, ((const DisplayData*)data)->px, SCR_W, SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, SCR_W, SCR_H};
    sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
    sceDisplayWaitVblankStart();  /* the other buffer is off the screen now */
}

#define MAX_IDX 65536
static uint16_t *g_idx_seq, *g_idx_quad, *g_idx_lstrip;  /* 0 1 2..; 0 1 2 0 2 3..; 0 1 1 2.. */
static float* g_unit;                                    /* the rectangle's corners, a strip */

static int depth_surface(SceGxmDepthStencilSurface* ds, unsigned w, unsigned h) {
    w = ALIGN(w, SCE_GXM_TILE_SIZEX); h = ALIGN(h, SCE_GXM_TILE_SIZEY);
    void* mem = gpu_alloc(SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 4 * w * h);
    if (!mem) return 0;
    TRY(sceGxmDepthStencilSurfaceInit(ds, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24, SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, w, mem, NULL));
    return 1;
}
static int target(SceGxmRenderTarget** rt, unsigned w, unsigned h) {
    SceGxmRenderTargetParams rp;
    memset(&rp, 0, sizeof rp);
    rp.width = (uint16_t)w;
    rp.height = (uint16_t)h;
    rp.scenesPerFrame = 1;
    rp.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rp.driverMemBlock = -1;
    TRY(sceGxmCreateRenderTarget(&rp, rt));
    return 1;
}

static int shaders(void) {
    if (!prog(&g_fs, k_fs, 1) || !prog(&g_rect_vs, k_rect_vs, 0) || !prog(&g_tex_fs, k_tex_fs, 1)) return 0;
    g_rect_uRect = PARAM(&g_rect_vs, "uRect"); g_rect_uUv = PARAM(&g_rect_vs, "uUv");
    g_rect_uCol = PARAM(&g_rect_vs, "uCol"); g_rect_uZ = PARAM(&g_rect_vs, "uZ");
    const SceGxmProgramParameter* pa = PARAM(&g_rect_vs, "aPos");
    if (!g_rect_uRect || !g_rect_uUv || !g_rect_uCol || !g_rect_uZ || !pa) { rt_log("[gxm] rectangle shader: a parameter is missing"); return 0; }
    SceGxmVertexAttribute a;
    memset(&a, 0, sizeof a);
    a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a.componentCount = 2;
    a.regIndex = sceGxmProgramParameterGetResourceIndex(pa);
    SceGxmVertexStream s = {8, SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    TRY(sceGxmShaderPatcherCreateVertexProgram(g_patcher, g_rect_vs.id, &a, 1, &s, 1, &g_rect_vp));
    TRY(sceGxmShaderPatcherCreateFragmentProgram(g_patcher, g_tex_fs.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, NULL,
                                                 g_rect_vs.gxp, &g_present_fp));
    return 1;
}

static int g_shots[64], g_nshots;

int gxm_start(void) {
    const SceKernelMemBlockType RAM = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, VRAM = SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW;
    const char* e = getenv("SR_VITA_NULL");
    if (e && atoi(e)) return 0;
    TRY(sceKernelLoadStartModule("ur0:data/libshacccg.suprx", 0, NULL, 0, NULL, NULL));
    sceShaccCgSetDefaultAllocator(malloc, free);
    uint64_t t0 = platform_now_ns();

    SceGxmInitializeParams ip;
    memset(&ip, 0, sizeof ip);
    ip.displayQueueMaxPendingCount = NBUF - 1;
    ip.displayQueueCallback = display_cb;
    ip.displayQueueCallbackDataSize = sizeof(DisplayData);
    ip.parameterBufferSize = SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE;
    TRY(sceGxmInitialize(&ip));

    unsigned off, voff, foff;
    SceGxmContextParams cp;
    memset(&cp, 0, sizeof cp);
    cp.hostMem = malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);
    cp.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
    cp.vdmRingBufferMemSize = 4 * SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE;  /* thousands of small draws */
    cp.vdmRingBufferMem = gpu_alloc(RAM, cp.vdmRingBufferMemSize);
    cp.vertexRingBufferMemSize = 2 * SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE;
    cp.vertexRingBufferMem = gpu_alloc(RAM, cp.vertexRingBufferMemSize);
    cp.fragmentRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE;
    cp.fragmentRingBufferMem = gpu_alloc(RAM, cp.fragmentRingBufferMemSize);
    cp.fragmentUsseRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE;
    cp.fragmentUsseRingBufferMem = usse_alloc(1, cp.fragmentUsseRingBufferMemSize, &off);
    cp.fragmentUsseRingBufferOffset = off;
    if (!cp.hostMem || !cp.vdmRingBufferMem || !cp.vertexRingBufferMem || !cp.fragmentRingBufferMem || !cp.fragmentUsseRingBufferMem) return 0;
    TRY(sceGxmCreateContext(&cp, &g_ctx));

    SceGxmShaderPatcherParams pp;
    memset(&pp, 0, sizeof pp);
    pp.hostAllocCallback = patcher_alloc;
    pp.hostFreeCallback = patcher_free;
    pp.bufferMemSize = pp.vertexUsseMemSize = pp.fragmentUsseMemSize = 1024 * 1024;
    pp.bufferMem = gpu_alloc(RAM, pp.bufferMemSize);
    pp.vertexUsseMem = usse_alloc(0, pp.vertexUsseMemSize, &voff);
    pp.fragmentUsseMem = usse_alloc(1, pp.fragmentUsseMemSize, &foff);
    pp.vertexUsseOffset = voff;
    pp.fragmentUsseOffset = foff;
    if (!pp.bufferMem || !pp.vertexUsseMem || !pp.fragmentUsseMem) return 0;
    TRY(sceGxmShaderPatcherCreate(&pp, &g_patcher));

    if (!target(&g_rt_efb, EFB_W, EFB_H) || !target(&g_rt_scr, SCR_W, SCR_H)) return 0;
    if (!depth_surface(&g_efb_ds, EFB_W, EFB_H) || !depth_surface(&g_scr_ds, SCR_W, SCR_H)) return 0;
    /* the game may go on drawing over what it left: the depth is kept between scenes, as the colours are */
    sceGxmDepthStencilSurfaceSetForceLoadMode(&g_efb_ds, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
    sceGxmDepthStencilSurfaceSetForceStoreMode(&g_efb_ds, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    if (!(g_efb_px = gpu_alloc(VRAM, 4 * EFB_W * EFB_H))) return 0;
    memset(g_efb_px, 0, 4 * EFB_W * EFB_H);
    TRY(sceGxmColorSurfaceInit(&g_efb, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                               SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, EFB_W, EFB_H, EFB_W, g_efb_px));
    TRY(sceGxmTextureInitLinear(&g_efb_tex, g_efb_px, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, EFB_W, EFB_H, 0));
    sceGxmTextureSetMagFilter(&g_efb_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMinFilter(&g_efb_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    for (int i = 0; i < NBUF; i++) {
        if (!(g_scr_px[i] = gpu_alloc(VRAM, 4 * SCR_W * SCR_H))) return 0;
        memset(g_scr_px[i], 0, 4 * SCR_W * SCR_H);
        TRY(sceGxmColorSurfaceInit(&g_scr[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                   SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, SCR_W, SCR_H, SCR_W, g_scr_px[i]));
        TRY(sceGxmSyncObjectCreate(&g_sync[i]));
    }

    g_idx_seq = gpu_alloc(RAM, 2 * MAX_IDX);
    g_idx_quad = gpu_alloc(RAM, 2 * MAX_IDX / 4 * 6);
    g_idx_lstrip = gpu_alloc(RAM, 2 * 2 * MAX_IDX);
    g_unit = gpu_alloc(RAM, 32);
    if (!g_idx_seq || !g_idx_quad || !g_idx_lstrip || !g_unit) return 0;
    for (uint32_t i = 0; i < MAX_IDX; i++) {
        g_idx_seq[i] = (uint16_t)i;
        g_idx_lstrip[2 * i] = (uint16_t)i;
        g_idx_lstrip[2 * i + 1] = (uint16_t)(i + 1);
    }
    static const uint8_t q[6] = {0, 1, 2, 0, 2, 3};
    for (uint32_t i = 0; i < MAX_IDX / 4; i++)
        for (int k = 0; k < 6; k++) g_idx_quad[6 * i + (uint32_t)k] = (uint16_t)(4 * i + q[k]);
    static const float unit[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    memcpy(g_unit, unit, sizeof unit);

    void* pool = gpu_alloc(VRAM, TEX_POOL);
    if (!pool || !(g_pool = sceClibMspaceCreate(pool, TEX_POOL))) { rt_log("[gxm] no texture memory"); return 0; }
    uint32_t* none = sceClibMspaceMemalign(g_pool, 16, 8 * 8 * 4);
    for (int i = 0; none && i < 64; i++) none[i] = 0xFF000000;
    TRY(sceGxmTextureInitLinear(&g_no_tex, none, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, 8, 8, 0));
    g_gx_tex_bc1 = 1;

    mkdir(DIR "shaders", 0777);
    uint64_t t1 = platform_now_ns();
    if (!shaders()) return 0;
    int listed = gx_material_read(DIR "shaders/materials.bin", material_ready);
    rt_log("[gxm] ready in %u ms; %d materials listed, %u shaders compiled and %u loaded in %u ms (%s)",
           (unsigned)((platform_now_ns() - t0) / 1000000), listed, g_compiled, g_cached, (unsigned)((platform_now_ns() - t1) / 1000000),
           sceShaccCgGetVersionString());
    for (const char* s = vita_debug() ? getenv("SR_SCREENSHOT") : NULL; s && *s && g_nshots < 64; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL)
        g_shots[g_nshots++] = atoi(s);
    g_on = 1;
    return 1;
}

/* ---- a frame ---- */
static struct { unsigned draws, uniforms, copy_draws, undrawable, late, two, full, points, copies, culled, frames; double send_ms, gpu_ms, send_max, gpu_max; } g_st;

static inline float f32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }

static void rect(float x, float y, float w, float h, float tw, float th, const float* uv, const float* col, float z) {
    void* ub;
    sceGxmSetVertexProgram(g_ctx, g_rect_vp);
    sceGxmSetFrontPolygonMode(g_ctx, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    sceGxmSetCullMode(g_ctx, SCE_GXM_CULL_NONE);
    sceGxmSetViewport(g_ctx, tw / 2, tw / 2, th / 2, th / 2, 0.5f, 0.5f);
    sceGxmReserveVertexDefaultUniformBuffer(g_ctx, &ub);
    float r[4] = {2 * x / tw - 1, 2 * y / th - 1, 2 * w / tw, 2 * h / th}, zz[4] = {2 * z - 1, 0, 0, 0};
    sceGxmSetUniformDataF(ub, g_rect_uRect, 0, 4, r);
    sceGxmSetUniformDataF(ub, g_rect_uUv, 0, 4, uv);
    sceGxmSetUniformDataF(ub, g_rect_uCol, 0, 4, col);
    sceGxmSetUniformDataF(ub, g_rect_uZ, 0, 4, zz);
    sceGxmSetVertexStream(g_ctx, 0, g_unit);
    sceGxmDraw(g_ctx, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, g_idx_seq, 4);
}

static int g_scene;
static void scene_begin(void) {
    if (g_scene) return;
    int rc = sceGxmBeginScene(g_ctx, 0, g_rt_efb, NULL, NULL, NULL, &g_efb, &g_efb_ds);
    if (rc < 0) rt_fatal("sceGxmBeginScene failed (0x%08X)", rc);
    g_scene = 1;
}
static void scene_end(void) {
    if (!g_scene) return;
    int rc = sceGxmEndScene(g_ctx, NULL, NULL);
    if (rc < 0) rt_fatal("sceGxmEndScene failed (0x%08X)", rc);
    g_scene = 0;
}

static void clear(const GxCmd* c, const GxUniforms* u) {
    uint32_t argb = c->copy[6];
    float col[4] = {(argb >> 16 & 255) / 255.0f, (argb >> 8 & 255) / 255.0f, (argb & 255) / 255.0f, (argb >> 24) / 255.0f};
    static const float uv[4] = {0};
    scene_begin();
    SceGxmFragmentProgram* fp = rect_program(u->bp[0x41]);
    if (!fp) return;
    sceGxmSetRegionClip(g_ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, EFB_W - 1, EFB_H - 1);
    sceGxmSetFragmentProgram(g_ctx, fp);
    sceGxmSetFrontDepthFunc(g_ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(g_ctx, u->bp[0x40] >> 4 & 1 ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
    rect((float)c->copy[0], (float)c->copy[1], (float)c->copy[2], (float)c->copy[3], EFB_W, EFB_H, uv, col, (float)c->copy[7] / 16777215.0f);
}

static void viewport(const GxUniforms* u, float z) {
    int sox = (int)(u->bp[0x59] & 0x3FF) * 2, soy = (int)(u->bp[0x59] >> 10 & 0x3FF) * 2;
    sceGxmSetViewport(g_ctx, f32(u->xfr[0x1D]) - (float)sox, f32(u->xfr[0x1A]), f32(u->xfr[0x1E]) - (float)soy, f32(u->xfr[0x1B]), z, 0.5f);
}
/* Menus and the HUD draw all their pictures at one depth and count on "less or equal". The GPU's depth inside a turned
 * rectangle is off by a rounding error that depends on the tile, so later pictures lost whole pieces. Each such draw
 * (orthographic, less or equal) therefore lies a little nearer than the one before.
 * shortcut: 500 draws come 0.1 % of the depth range nearer; a step per depth value if a 2D picture ever shows through another */
static unsigned g_flat;  /* those draws since the last picture */
static float g_flat_step = 1.0f / (1 << 19);
static void flat_depth(const GxUniforms* u) {
    if (u->xfr[0x26] == 1 && (u->bp[0x40] & 0xF) == 7) viewport(u, 0.5f - g_flat_step * (float)++g_flat);
}

/* viewport, scissor, depth and culling of a state (as render_gl.c apply_state); 0: nothing of it can be seen */
static int apply_state(const GxUniforms* u) {
    int sox = (int)(u->bp[0x59] & 0x3FF) * 2, soy = (int)(u->bp[0x59] >> 10 & 0x3FF) * 2;
    viewport(u, 0.5f);
    int x0 = (int)(u->bp[0x20] >> 12 & 0x7FF) - sox, y0 = (int)(u->bp[0x20] & 0x7FF) - soy;
    int x1 = (int)(u->bp[0x21] >> 12 & 0x7FF) - sox, y1 = (int)(u->bp[0x21] & 0x7FF) - soy;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= EFB_W) x1 = EFB_W - 1;
    if (y1 >= EFB_H) y1 = EFB_H - 1;
    if (x1 < x0 || y1 < y0) return 0;
    /* shortcut: whole tiles (32 pixels) only; an exact scissor needs a stencil mask, with the complete picture (stage 7) */
    sceGxmSetRegionClip(g_ctx, SCE_GXM_REGION_CLIP_OUTSIDE, (unsigned)x0, (unsigned)y0, (unsigned)x1, (unsigned)y1);
    uint32_t z = u->bp[0x40];
    sceGxmSetFrontDepthFunc(g_ctx, z & 1 ? (SceGxmDepthFunc)((z >> 1 & 7) << 22) : SCE_GXM_DEPTH_FUNC_ALWAYS);  /* the same order as GX */
    sceGxmSetFrontDepthWriteEnable(g_ctx, (z & 1) && (z >> 4 & 1) ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
    uint32_t cull = u->bp[0x00] >> 14 & 3;
    if (cull == 3) return 0;
    sceGxmSetCullMode(g_ctx, cull == 0 ? SCE_GXM_CULL_NONE : cull == 1 ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW);
    return 1;
}

/* the programs and uniforms of a draw; NULL: cannot be drawn. GXM has one alpha output, so a draw that blends with the TEV's
 * alpha and stores a constant one takes two passes (*two): alpha_pass 1 stores the constant, 0 draws the colour */
static Mat* apply_material(const GxFrame* f, const GxUniforms* u, const GxXTab* x, const GxCmd* c, int alpha_pass, int* two) {
    static GxMatUniforms m;
    static GxFsKey fk;
    static GxVsKey vk;
    static Mat* last;
    uint32_t li = c->copy[GXV_LAYOUT];
    if (!gx_material(f, u, x, c, &g_gx_layouts[li], &fk, &vk, &m)) return NULL;
    uint32_t cm = u->bp[0x41];
    if ((*two = fk.const_alpha == 2)) { fk.const_alpha = (uint8_t)alpha_pass; cm = alpha_pass ? 0x10 : cm & ~0x10u; }
    Mat* t = last && !memcmp(&last->vk, &vk, sizeof vk) && !memcmp(&last->fk, &fk, sizeof fk) ? last : NULL;
    if (!t) {
        int known = g_nmat;
        uint64_t t0 = platform_now_ns();
        t = material(&fk, &vk);
        if (g_nmat != known) {
            gx_material_append(DIR "shaders/materials.bin", &fk, &vk);
            rt_log("[gxm] material %d was not ready: %u ms", known, (unsigned)((platform_now_ns() - t0) / 1000000));
            g_st.late++;
        }
        last = t;
    }
    if (!t || !t->ok) return NULL;
    SceGxmVertexProgram* vp = vertex_program(t, li);
    SceGxmFragmentProgram* fp = material_blend(t, u, cm);
    if (!vp || !fp) return NULL;
    sceGxmSetVertexProgram(g_ctx, vp);
    sceGxmSetFragmentProgram(g_ctx, fp);
    void *vb, *fb;
    int rc = sceGxmReserveVertexDefaultUniformBuffer(g_ctx, &vb);
    if (rc >= 0) rc = sceGxmReserveFragmentDefaultUniformBuffer(g_ctx, &fb);
    if (rc < 0) rt_fatal("the uniform buffers are full (0x%08X)", rc);
    for (int i = 0; i < 11; i++) if (t->uv[i]) sceGxmSetUniformDataF(vb, t->uv[i], 0, t->nv[i], (const float*)(const void*)((const char*)&m + g_gx_mat_vs[i].off));
    for (int i = 0; i < 6; i++) if (t->uf[i]) sceGxmSetUniformDataF(fb, t->uf[i], 0, t->nf[i], (const float*)(const void*)((const char*)&m + g_gx_mat_fs[i].off));
    g_st.uniforms++;
    return t;
}

static void save_bmp(unsigned frame, const GxCmd* c) {
    uint32_t w = c->copy[2], h = c->copy[3], row = (w * 3 + 3) & ~3u;
    if (c->copy[0] + w > EFB_W || c->copy[1] + h > EFB_H) return;
    char path[80];
    snprintf(path, sizeof path, DIR "debug/shot_%u.bmp", frame);
    FILE* o = fopen(path, "wb");
    uint8_t* line = malloc(row);
    if (o && line) {
        uint32_t size = 54 + row * h, hd[13] = {size, 0, 54, 40, w, h, 1 | 24 << 16, 0, row * h, 2835, 2835, 0, 0};
        fwrite("BM", 1, 2, o);
        fwrite(hd, 4, 13, o);
        memset(line, 0, row);
        for (uint32_t y = h; y-- > 0;) {
            const uint32_t* s = (const uint32_t*)g_efb_px + (c->copy[1] + y) * EFB_W + c->copy[0];
            for (uint32_t x = 0; x < w; x++) {
                uint32_t p = s[x];
                line[3 * x] = (uint8_t)(p >> 16); line[3 * x + 1] = (uint8_t)(p >> 8); line[3 * x + 2] = (uint8_t)p;
            }
            fwrite(line, 1, row, o);
        }
        rt_log("[gxm] screenshot %s (VI field %u)", path, vi_field_count());
    } else {
        rt_log("[gxm] cannot write %s", path);
    }
    free(line);
    if (o) fclose(o);
}

static unsigned g_presented;
static void present(const GxCmd* c, uint64_t t0) {
    scene_end();
    uint64_t t1 = platform_now_ns();
    sceGxmFinish(g_ctx);
    uint64_t t2 = platform_now_ns();
    double send = (double)(t1 - t0) / 1e6, gpu = (double)(t2 - t1) / 1e6;
    g_st.send_ms += send; g_st.gpu_ms += gpu;
    if (send > g_st.send_max) g_st.send_max = send;
    if (gpu > g_st.gpu_max) g_st.gpu_max = gpu;
    g_presented++;
    g_flat = 0;
    for (int i = 0; i < g_nshots; i++) if (g_presented == (unsigned)g_shots[i]) save_bmp(g_presented, c);

    int front = g_back;
    g_back = (g_back + 1) % NBUF;
    if (sceGxmBeginScene(g_ctx, 0, g_rt_scr, NULL, NULL, g_sync[g_back], &g_scr[g_back], &g_scr_ds) < 0) return;
    float w = SCR_H * 4 / 3.0f;
    float uv[4] = {(float)c->copy[0] / EFB_W, (float)c->copy[1] / EFB_H, (float)c->copy[2] / EFB_W, (float)c->copy[3] / EFB_H};
    static const float white[4] = {1, 1, 1, 1};
    sceGxmSetRegionClip(g_ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, SCR_W - 1, SCR_H - 1);
    sceGxmSetFrontDepthFunc(g_ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    /* black at both sides, every frame: another program's overlay (PSVshell's counter) stays in the buffers otherwise */
    static const float black[4] = {0, 0, 0, 1};
    SceGxmFragmentProgram* plain = rect_program(0x18);
    if (plain) {
        sceGxmSetFragmentProgram(g_ctx, plain);
        rect(0, 0, (SCR_W - w) / 2, SCR_H, SCR_W, SCR_H, uv, black, 0.5f);
        rect((SCR_W + w) / 2, 0, (SCR_W - w) / 2, SCR_H, SCR_W, SCR_H, uv, black, 0.5f);
    }
    sceGxmSetFragmentProgram(g_ctx, g_present_fp);
    sceGxmSetFragmentTexture(g_ctx, 0, &g_efb_tex);
    rect((SCR_W - w) / 2, 0, w, SCR_H, SCR_W, SCR_H, uv, white, 0.5f);
    sceGxmEndScene(g_ctx, NULL, NULL);
    sceGxmFinish(g_ctx);  /* the next frame draws into the EFB this one reads */
    sceGxmPadHeartbeat(&g_scr[g_back], g_sync[g_back]);
    DisplayData dd = {g_scr_px[g_back]};
    sceGxmDisplayQueueAddEntry(g_sync[front], g_sync[g_back], &dd);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
}

void gxm_frame(const GxFrame* f) {
    uint64_t t0 = platform_now_ns();
    const GxUniforms* u = NULL;
    const GxXTab* x = NULL;
    uint32_t regs = ~0u;
    int visible = 0, applied = 0, poly = -1;
    Mat* mat = NULL;                                          /* what the bound programs and uniforms were made for */
    int have = 0, two = 0;
    uint32_t last_layout = ~0u, last_mtx = 0, last_mtxb = 0;
    int32_t last_tex[8];
    for (uint32_t i = 0; i < f->ncmds; i++) {
        const GxCmd* c = &f->cmds[i];
        if (c->type == GXC_STATE) {
            x = &f->xtabs[c->b];
            if (c->a != regs) { regs = c->a; u = &f->unis[regs]; applied = 0; }
            have = 0;
        } else if (c->type == GXC_COPY && u) {
            g_st.copies += !c->copy[4];
            if (c->copy[4]) present(c, t0);
            if (c->copy[5]) clear(c, u);
            applied = 0; have = 0; poly = -1;  /* the rectangle changed them */
        } else if (c->type == GXC_DRAW && u) {
            if (c->copy[GXV_WHERE] == GXV_FULL) { g_st.full++; continue; }
            int copy = 0;
            for (int k = 0; k < 8; k++)
                if (c->tex[k] >= 0 && (!have || c->tex[k] != last_tex[k])) { GxTexture* t = gx_texture_get(c->tex[k]); copy |= t && t->is_copy; }
            if (copy) { g_st.copy_draws++; continue; }  /* a copy of the picture: with the effects (stage 7) */
            uint32_t n = c->copy[GXV_COUNT], li = c->copy[GXV_LAYOUT], prim = c->copy[GXV_PRIM], cnt;
            const uint16_t* idx = g_idx_seq;
            SceGxmPrimitiveType pt = SCE_GXM_PRIMITIVE_TRIANGLES;
            switch (prim) {
            case 0: case 1: idx = g_idx_quad; cnt = n / 4 * 6; break;
            case 2: cnt = n / 3 * 3; break;
            case 3: pt = SCE_GXM_PRIMITIVE_TRIANGLE_STRIP; cnt = n; break;
            case 4: pt = SCE_GXM_PRIMITIVE_TRIANGLE_FAN; cnt = n; break;
            case 5: pt = SCE_GXM_PRIMITIVE_LINES; cnt = n / 2 * 2; break;
            case 6: pt = SCE_GXM_PRIMITIVE_LINES; idx = g_idx_lstrip; cnt = (n - 1) * 2; break;
            case GXV_PRIM_LIST: idx = (const uint16_t*)(const void*)(gx_vertex_data(f, c) + n * g_gx_layouts[li].stride); cnt = c->b; break;
            default: g_st.points++; continue;
            }
            scene_begin();
            if (!applied) { visible = apply_state(u); applied = 1; }
            if (!visible) { g_st.culled++; continue; }
            flat_depth(u);
            int line = prim == 5 || prim == 6;
            if (line != poly) {
                sceGxmSetFrontPolygonMode(g_ctx, line ? SCE_GXM_POLYGON_MODE_LINE : SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
                poly = line;
            }
            int fresh = !have || li != last_layout || c->copy[GXV_MTXA] != last_mtx || c->copy[GXV_MTXB] != last_mtxb;
            if (fresh) {
                mat = apply_material(f, u, x, c, 0, &two);
                have = 1;
                last_layout = li; last_mtx = c->copy[GXV_MTXA]; last_mtxb = c->copy[GXV_MTXB];
            }
            if (!mat) { g_st.undrawable++; memcpy(last_tex, c->tex, sizeof last_tex); continue; }
            if (fresh || memcmp(last_tex, c->tex, sizeof last_tex)) { bind_textures(mat, c, u); memcpy(last_tex, c->tex, sizeof last_tex); }
            sceGxmSetVertexStream(g_ctx, 0, gx_vertex_data(f, c));
            if (two) {  /* the alpha first, without writing depth: the colour's depth test then sees what it should */
                Mat* a = apply_material(f, u, x, c, 1, &two);
                if (a) {
                    bind_textures(a, c, u);
                    sceGxmSetFrontDepthWriteEnable(g_ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
                    sceGxmDraw(g_ctx, pt, SCE_GXM_INDEX_FORMAT_U16, idx, cnt);
                    sceGxmSetFrontDepthWriteEnable(g_ctx, (u->bp[0x40] & 1) && (u->bp[0x40] >> 4 & 1) ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
                    g_st.two++;
                }
                if (!apply_material(f, u, x, c, 0, &two)) continue;
                bind_textures(mat, c, u);
            }
            int rc = sceGxmDraw(g_ctx, pt, SCE_GXM_INDEX_FORMAT_U16, idx, cnt);
            if (rc < 0) { static int logged; if (logged++ < 10) rt_log("[gxm] sceGxmDraw failed (0x%08X)", rc); }
            g_st.draws++;
        }
    }
    if (g_scene) { scene_end(); sceGxmFinish(g_ctx); }
    for (uint32_t i = 0; i < f->nretired; i++) texture_free(f->retired[i]);
    if (++g_st.frames == 120) {
        rt_log("[gxm] per frame: sending %.2f ms (max %.1f), then GPU %.2f ms (max %.1f); %u draws, %u uniform sets, not drawn: %u with a copy "
               "of the picture, %u culled, %u full format, %u points, %u other; %u copies", g_st.send_ms / 120, g_st.send_max,
               g_st.gpu_ms / 120, g_st.gpu_max, g_st.draws / 120, g_st.uniforms / 120, g_st.copy_draws / 120, g_st.culled / 120, g_st.full / 120,
               g_st.points / 120, g_st.undrawable / 120, g_st.copies / 120);
        rt_log("[gxm] %d materials (%u not ready in these frames), %u draws in two passes; textures: %u new, %u KB in use, at most %u KB", g_nmat, g_st.late, g_st.two / 120, g_tex_new,
               g_tex_bytes >> 10, g_tex_peak >> 10);
        g_tex_new = 0;
        memset(&g_st, 0, sizeof g_st);
    }
}
