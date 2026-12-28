/* PS Vita renderer, first stage (docs/notes/vita-research.md): the geometry of every draw with the game's
 * matrices, depth, blending and culling, in plain colours: vertex or material colour times the average colour
 * of the draw's first texture. No textures, lighting, TEV, fog or copies of the picture yet.
 *
 * - The vertices are drawn where gx_vcache.c keeps them, in the compact format (GxLayout).
 * - The game's EFB is an off-screen 640 x 528 surface; at a copy to the XFB it is shown 4:3 on the screen.
 * - Shaders are compiled at start with the user's libshacccg (ur0:data/libshacccg.suprx). Without it, or with
 *   SR_VITA_NULL=1, null_vita.c goes on without a picture.
 * - SR_SCREENSHOT=<frame>[,...]: shot_<frame>.bmp in ux0:data/sonicriders/, the same frame numbers as on the PC.
 * All calls are on the render thread (null_vita.c), except gxm_map. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/shacccg.h>

#include "gx_render.h"
#include "runtime.h"

#define SCR_W 960
#define SCR_H 544
#define EFB_W 640
#define EFB_H 528
#define NBUF 2
#define ALIGN(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
#define DIR "ux0:data/sonicriders/"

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
/* P: position components, C: vertex colour, S: a matrix index per vertex. uM: clip space rows (S: of the
 * projection, uR: the XF position matrix rows). The vertex colour counts by uV.x, uV.y is added. */
static const char k_vs[] =
    "void main(\n"
    "#if P == 2\n  float2 aPos,\n#else\n  float3 aPos,\n#endif\n"
    "#if C\n  float4 aCol,\n#endif\n"
    "#if S\n  float aMtx, uniform float4 uR[64], uniform float4 uS,\n#endif\n"
    "  uniform float4 uM[4], uniform float4 uCol, uniform float4 uV,\n"
    "  out float4 oPos : POSITION, out float4 oCol : COLOR) {\n"
    "#if P == 2\n  float4 p = float4(aPos, 0.0, 1.0);\n#else\n  float4 p = float4(aPos, 1.0);\n#endif\n"
    "#if S\n"
    "  int i = int(aMtx);\n"
    "  p.xyz = p.xyz * uS.x;\n"
    "  p = float4(dot(uR[i], p), dot(uR[i + 1], p), dot(uR[i + 2], p), 1.0);\n"
    "#endif\n"
    "  oPos = float4(dot(uM[0], p), dot(uM[1], p), dot(uM[2], p), dot(uM[3], p));\n"
    "#if C\n  oCol = uCol * (aCol * uV.x + uV.y);\n#else\n  oCol = uCol;\n#endif\n"
    "}\n";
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
static SceGxmProgram* compile(const char* text, int fragment, const char** defs, unsigned ndefs) {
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
    o.macroDefinitionCount = ndefs;
    o.macroDefinitions = defs;
    o.locale = SCE_SHACCCG_ENGLISH;
    o.useFx = 1;
    o.optimizationLevel = 3;
    o.useFastmath = 1;
    o.useFastint = 1;
    const SceShaccCgCompileOutput* out = sceShaccCgCompileProgram(&o, &cb, 0);
    SceGxmProgram* p = NULL;
    if (out && out->programData) {
        p = malloc(out->programSize);
        memcpy(p, out->programData, out->programSize);
    }
    for (int i = 0; out && !p && i < out->diagnosticCount; i++) rt_log("[gxm] shader: %s", out->diagnostics[i].message);
    if (out) sceShaccCgDestroyCompileOutput(out);
    if (p && sceGxmProgramCheck(p) < 0) p = NULL;
    if (!p) rt_log("[gxm] a %s shader did not compile", fragment ? "fragment" : "vertex");
    return p;
}

typedef struct { SceGxmProgram* gxp; SceGxmShaderPatcherId id; } Prog;
static int prog(Prog* p, const char* text, int fragment, const char** defs, unsigned ndefs) {
    p->gxp = compile(text, fragment, defs, ndefs);
    if (!p->gxp) return 0;
    TRY(sceGxmShaderPatcherRegisterProgram(g_patcher, p->gxp, &p->id));
    return 1;
}
#define PARAM(p, name) sceGxmProgramFindParameterByName((p)->gxp, name)

typedef struct { Prog p; const SceGxmProgramParameter *uM, *uCol, *uV, *uR, *uS; } Vs;
static Vs g_vs[8];  /* P == 2 | C << 1 | S << 2 */
static Prog g_fs, g_rect_vs, g_tex_fs;
static const SceGxmProgramParameter *g_rect_uRect, *g_rect_uUv, *g_rect_uCol, *g_rect_uZ;
static SceGxmVertexProgram* g_rect_vp;
static SceGxmFragmentProgram* g_present_fp;

/* the vertex program of a layout (GxLayout) */
static struct { int state; SceGxmVertexProgram* vp; const Vs* vs; } g_layout_vp[256];  /* state 0: not made yet, -1: cannot */
static int layout_program(uint32_t li) {
    const GxLayout* l = &g_gx_layouts[li];
    g_layout_vp[li].state = -1;
    const Vs* vs = &g_vs[(l->pos.n == 2) | (l->col[0] != 0) << 1 | (l->mtx[0] != 0) << 2];
    static const uint8_t fmt[5] = {SCE_GXM_ATTRIBUTE_FORMAT_U8, SCE_GXM_ATTRIBUTE_FORMAT_S8, SCE_GXM_ATTRIBUTE_FORMAT_U16,
                                   SCE_GXM_ATTRIBUTE_FORMAT_S16, SCE_GXM_ATTRIBUTE_FORMAT_F32};
    SceGxmVertexAttribute a[3];
    memset(a, 0, sizeof a);
    int n = 0;
    a[n].offset = l->pos.off;
    a[n].format = fmt[l->pos.fmt];
    a[n].componentCount = l->pos.n;
    a[n++].regIndex = sceGxmProgramParameterGetResourceIndex(PARAM(&vs->p, "aPos"));
    if (l->col[0]) {
        a[n].offset = l->col[0] - 1;
        a[n].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
        a[n].componentCount = 4;
        a[n++].regIndex = sceGxmProgramParameterGetResourceIndex(PARAM(&vs->p, "aCol"));
    }
    if (l->mtx[0]) {
        a[n].offset = l->mtx[0] - 1;
        a[n].format = SCE_GXM_ATTRIBUTE_FORMAT_U8;
        a[n].componentCount = 1;
        a[n++].regIndex = sceGxmProgramParameterGetResourceIndex(PARAM(&vs->p, "aMtx"));
    }
    SceGxmVertexStream s = {l->stride, SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
    TRY(sceGxmShaderPatcherCreateVertexProgram(g_patcher, vs->p.id, a, (unsigned)n, &s, 1, &g_layout_vp[li].vp));
    g_layout_vp[li].vs = vs;
    g_layout_vp[li].state = 1;
    return 1;
}

/* the fragment program of a blend mode (BP 0x41, the EFB's alpha, a constant stored alpha); rect: for the rectangle shader */
static struct { uint32_t key; SceGxmFragmentProgram* fp; } g_fp[128];
static int g_nfp;
static SceGxmFragmentProgram* blend_program(uint32_t cm, int efb_alpha, int const_alpha, int rect) {
    if (!(cm & 1)) cm &= 0x18;
    uint32_t key = (cm & 0xFF9) | (uint32_t)efb_alpha << 16 | (uint32_t)const_alpha << 17 | (uint32_t)rect << 18;
    for (int i = 0; i < g_nfp; i++) if (g_fp[i].key == key) return g_fp[i].fp;
    if (g_nfp == 128) return g_fp[0].fp;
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
    SceGxmFragmentProgram* fp = NULL;
    int rc = sceGxmShaderPatcherCreateFragmentProgram(g_patcher, g_fs.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, &b,
                                                      rect ? g_rect_vs.gxp : g_vs[0].p.gxp, &fp);
    if (rc < 0) rt_log("[gxm] blend program %05X failed (0x%08X)", key, rc);
    g_fp[g_nfp].key = key;
    g_fp[g_nfp++].fp = fp;
    return fp;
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
    for (int i = 0; i < 8; i++) {
        const char* defs[3] = {i & 1 ? "P=2" : "P=3", i & 2 ? "C=1" : "C=0", i & 4 ? "S=1" : "S=0"};
        Vs* v = &g_vs[i];
        if (!prog(&v->p, k_vs, 0, defs, 3)) return 0;
        v->uM = PARAM(&v->p, "uM"); v->uCol = PARAM(&v->p, "uCol"); v->uV = PARAM(&v->p, "uV");
        v->uR = PARAM(&v->p, "uR"); v->uS = PARAM(&v->p, "uS");
        if (!v->uM || !v->uCol || !PARAM(&v->p, "aPos") || (i & 2 && (!v->uV || !PARAM(&v->p, "aCol"))) ||
            (i & 4 && (!v->uR || !v->uS || !PARAM(&v->p, "aMtx")))) { rt_log("[gxm] vertex shader %d: a parameter is missing", i); return 0; }
    }
    if (!prog(&g_fs, k_fs, 1, NULL, 0) || !prog(&g_rect_vs, k_rect_vs, 0, NULL, 0) || !prog(&g_tex_fs, k_tex_fs, 1, NULL, 0)) return 0;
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
    pp.bufferMemSize = pp.vertexUsseMemSize = pp.fragmentUsseMemSize = 256 * 1024;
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

    uint64_t t1 = platform_now_ns();
    if (!shaders()) return 0;
    rt_log("[gxm] ready in %u ms, %u of them compiling 11 shaders (%s)", (unsigned)((platform_now_ns() - t0) / 1000000),
           (unsigned)((platform_now_ns() - t1) / 1000000), sceShaccCgGetVersionString());
    for (const char* s = getenv("SR_SCREENSHOT"); s && *s && g_nshots < 64; s = strchr(s, ',') ? strchr(s, ',') + 1 : NULL)
        g_shots[g_nshots++] = atoi(s);
    g_on = 1;
    return 1;
}

/* ---- a frame ---- */
static struct { unsigned draws, uniforms, copy_draws, full, points, copies, culled, frames; double send_ms, gpu_ms, send_max, gpu_max; } g_st;

static inline float f32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }

/* the average colour of a texture, 256 samples; alpha: of the samples, colour: weighted by it */
static struct { uint8_t known; uint8_t c[4]; } g_avg[65536];
static const uint8_t* tex_average(int id) {
    if (!g_avg[id].known) {
        GxTexture* t = gx_texture_get(id);
        uint32_t sum[4] = {0}, n = 0;
        if (t && t->rgba) {
            uint32_t px = t->width * t->height, step = px / 256 | 1;
            for (uint32_t i = 0; i < px; i += step, n++) {
                const uint8_t* q = t->rgba + 4 * i;
                for (int k = 0; k < 3; k++) sum[k] += (uint32_t)q[k] * q[3];
                sum[3] += q[3];
            }
        }
        for (int k = 0; k < 3; k++) g_avg[id].c[k] = sum[3] ? (uint8_t)(sum[k] / sum[3]) : 255;
        g_avg[id].c[3] = n ? (uint8_t)(sum[3] / n) : 255;
        g_avg[id].known = 1;
    }
    return g_avg[id].c;
}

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
    SceGxmFragmentProgram* fp = blend_program(u->bp[0x41] & 0x18, 0, 0, 1);
    if (!fp) return;
    sceGxmSetRegionClip(g_ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, EFB_W - 1, EFB_H - 1);
    sceGxmSetFragmentProgram(g_ctx, fp);
    sceGxmSetFrontDepthFunc(g_ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(g_ctx, u->bp[0x40] >> 4 & 1 ? SCE_GXM_DEPTH_WRITE_ENABLED : SCE_GXM_DEPTH_WRITE_DISABLED);
    rect((float)c->copy[0], (float)c->copy[1], (float)c->copy[2], (float)c->copy[3], EFB_W, EFB_H, uv, col, (float)c->copy[7] / 16777215.0f);
}

/* viewport, scissor, depth, blending and culling of a state (as render_gl.c apply_state); 0: nothing of it can be seen */
static int apply_state(const GxUniforms* u) {
    int sox = (int)(u->bp[0x59] & 0x3FF) * 2, soy = (int)(u->bp[0x59] >> 10 & 0x3FF) * 2;
    sceGxmSetViewport(g_ctx, f32(u->xfr[0x1D]) - (float)sox, f32(u->xfr[0x1A]), f32(u->xfr[0x1E]) - (float)soy, f32(u->xfr[0x1B]), 0.5f, 0.5f);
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
    SceGxmFragmentProgram* fp = blend_program(u->bp[0x41], (u->bp[0x43] & 7) == 1, u->bp[0x42] >> 8 & 1, 0);
    if (!fp) return 0;
    sceGxmSetFragmentProgram(g_ctx, fp);
    return 1;
}

static void draw_uniforms(const GxFrame* f, const GxUniforms* u, const GxXTab* x, const GxCmd* c, const Vs* vs, const GxLayout* l, int tex) {
    float P[6], proj[4][4] = {{0}}, m[4][4];
    for (int i = 0; i < 6; i++) P[i] = f32(u->xfr[0x20 + i]);
    int ortho = u->xfr[0x26] != 0;
    proj[0][0] = P[0]; proj[0][ortho ? 3 : 2] = P[1];
    proj[1][1] = P[2]; proj[1][ortho ? 3 : 2] = P[3];
    proj[2][2] = P[4]; proj[2][3] = P[5];
    proj[3][ortho ? 3 : 2] = ortho ? 1.0f : -1.0f;
    /* GX depth 0..2^24-1 = far + range * z / w; here as z / w in -1..1 */
    float zs = 2.0f * f32(u->xfr[0x1C]) / 16777215.0f, zo = 2.0f * f32(u->xfr[0x1F]) / 16777215.0f - 1.0f;
    for (int j = 0; j < 4; j++) proj[2][j] = zo * proj[3][j] + zs * proj[2][j];

    void* ub;
    int rc = sceGxmReserveVertexDefaultUniformBuffer(g_ctx, &ub);
    if (rc < 0) rt_fatal("sceGxmReserveVertexDefaultUniformBuffer failed (0x%08X)", rc);
    if (vs->uR) {
        static float rows[256];
        for (int k = 0; k < 4; k++) memcpy(rows + 64 * k, f->xchunks + (size_t)x->xtab[k] * GX_XFM_CHUNK, 256);
        float s[4] = {l->pos.scale, 0, 0, 0};
        sceGxmSetUniformDataF(ub, vs->uR, 0, 256, rows);
        sceGxmSetUniformDataF(ub, vs->uS, 0, 4, s);
        memcpy(m, proj, sizeof m);
    } else {
        float mv[3][4];
        for (uint32_t k = 0, a = (c->copy[GXV_MTXA] & 63) * 4; k < 12; k++, a++) {
            uint32_t w = a < 256 ? f->xchunks[x->xtab[a >> 6] * GX_XFM_CHUNK + (a & 63)] : 0;
            memcpy(&mv[k / 4][k % 4], &w, 4);
        }
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                float v = proj[i][0] * mv[0][j] + proj[i][1] * mv[1][j] + proj[i][2] * mv[2][j] + (j == 3 ? proj[i][3] : 0.0f);
                m[i][j] = j < 3 ? v * l->pos.scale : v;
            }
    }
    sceGxmSetUniformDataF(ub, vs->uM, 0, 16, &m[0][0]);
    float col[4] = {1, 1, 1, 1}, v[4] = {1, 0, 0, 0};
    if (!(u->xfr[0x0E] & 1)) {  /* the material colour comes from the register */
        for (int k = 0; k < 4; k++) col[k] = (float)(u->xfr[0x0C] >> (24 - 8 * k) & 255) / 255.0f;
        v[0] = 0; v[1] = 1;
    }
    if (tex >= 0) {
        const uint8_t* a = tex_average(tex);
        for (int k = 0; k < 4; k++) col[k] *= (float)a[k] / 255.0f;
    }
    sceGxmSetUniformDataF(ub, vs->uCol, 0, 4, col);
    if (vs->uV) sceGxmSetUniformDataF(ub, vs->uV, 0, 4, v);
    g_st.uniforms++;
}

static void save_bmp(unsigned frame, const GxCmd* c) {
    uint32_t w = c->copy[2], h = c->copy[3], row = w * 3 + 3 & ~3u;
    if (c->copy[0] + w > EFB_W || c->copy[1] + h > EFB_H) return;
    char path[80];
    snprintf(path, sizeof path, DIR "shot_%u.bmp", frame);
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
    for (int i = 0; i < g_nshots; i++) if (g_presented == (unsigned)g_shots[i]) save_bmp(g_presented, c);

    int front = g_back;
    g_back = (g_back + 1) % NBUF;
    if (sceGxmBeginScene(g_ctx, 0, g_rt_scr, NULL, NULL, g_sync[g_back], &g_scr[g_back], &g_scr_ds) < 0) return;
    float w = SCR_H * 4 / 3.0f;
    float uv[4] = {(float)c->copy[0] / EFB_W, (float)c->copy[1] / EFB_H, (float)c->copy[2] / EFB_W, (float)c->copy[3] / EFB_H};
    static const float white[4] = {1, 1, 1, 1};
    sceGxmSetRegionClip(g_ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, SCR_W - 1, SCR_H - 1);
    sceGxmSetFrontDepthFunc(g_ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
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
    const Vs* vs = NULL;                                      /* what the bound uniforms were made for */
    uint32_t last_layout = ~0u, last_mtx = 0;
    int last_tex = -2;
    for (uint32_t i = 0; i < f->ncmds; i++) {
        const GxCmd* c = &f->cmds[i];
        if (c->type == GXC_STATE) {
            x = &f->xtabs[c->b];
            if (c->a != regs) { regs = c->a; u = &f->unis[regs]; applied = 0; }
            vs = NULL;
        } else if (c->type == GXC_COPY && u) {
            g_st.copies += !c->copy[4];
            if (c->copy[4]) present(c, t0);
            if (c->copy[5]) clear(c, u);
            applied = 0; vs = NULL; last_layout = ~0u; poly = -1;  /* the rectangle changed them */
        } else if (c->type == GXC_DRAW && u) {
            if (c->copy[GXV_WHERE] == GXV_FULL) { g_st.full++; continue; }
            int tex = -1, copy = 0;
            for (int k = 0; k < 8; k++)
                if (c->tex[k] >= 0) {
                    GxTexture* t = gx_texture_get(c->tex[k]);
                    copy |= t && t->is_copy;
                    if (tex < 0) tex = c->tex[k];
                }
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
            if (!g_layout_vp[li].state) layout_program(li);
            if (g_layout_vp[li].state < 0) continue;
            scene_begin();
            if (!applied) { visible = apply_state(u); applied = 1; }
            if (!visible) { g_st.culled++; continue; }
            int line = prim == 5 || prim == 6;
            if (line != poly) {
                sceGxmSetFrontPolygonMode(g_ctx, line ? SCE_GXM_POLYGON_MODE_LINE : SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
                poly = line;
            }
            if (li != last_layout) sceGxmSetVertexProgram(g_ctx, g_layout_vp[li].vp);
            if (!vs || li != last_layout || tex != last_tex || c->copy[GXV_MTXA] != last_mtx) {
                vs = g_layout_vp[li].vs;
                draw_uniforms(f, u, x, c, vs, &g_gx_layouts[li], tex);
                last_layout = li; last_tex = tex; last_mtx = c->copy[GXV_MTXA];
            }
            sceGxmSetVertexStream(g_ctx, 0, gx_vertex_data(f, c));
            int rc = sceGxmDraw(g_ctx, pt, SCE_GXM_INDEX_FORMAT_U16, idx, cnt);
            if (rc < 0) { static int logged; if (logged++ < 10) rt_log("[gxm] sceGxmDraw failed (0x%08X)", rc); }
            g_st.draws++;
        }
    }
    if (g_scene) { scene_end(); sceGxmFinish(g_ctx); }
    for (uint32_t i = 0; i < f->nretired; i++) g_avg[f->retired[i]].known = 0;
    if (++g_st.frames == 120) {
        rt_log("[gxm] per frame: sending %.2f ms (max %.1f), then GPU %.2f ms (max %.1f); %u draws, %u uniform sets, not drawn: %u with a copy "
               "of the picture, %u culled, %u full format, %u points; %u copies; %d blend programs", g_st.send_ms / 120, g_st.send_max,
               g_st.gpu_ms / 120, g_st.gpu_max, g_st.draws / 120, g_st.uniforms / 120, g_st.copy_draws / 120, g_st.culled / 120, g_st.full / 120,
               g_st.points / 120, g_st.copies / 120, g_nfp);
        memset(&g_st, 0, sizeof g_st);
    }
}
