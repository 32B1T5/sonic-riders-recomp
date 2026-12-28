/* Accesses recompiled without the device test and address mask (ppc.h ld32k...) that meet something else than cached
 * RAM: the host address is not mapped, the CPU faults, and kubridge calls fault_handler on the same thread. It
 * decodes the Thumb-2 load or store, does it through the normal path (ld32/st32: devices, uncached and low mirrors)
 * and resumes after it. Anything it does not know goes on to the default handler: a crash dump, as without it.
 * vita/tools/fault_test.py checks the decoder on the PC against the disassembly of the built objects. */
#include <stdint.h>
#include <string.h>

typedef struct { uint32_t r[16]; uint64_t d[32]; uint32_t spsr; } Regs;  /* the start of KuKernelAbortContext */
static int guest_ok(uint32_t host, int n);
static void guest_access(uint32_t host, uint8_t* p, int n, int load);

static uint32_t sext_n(uint32_t v, int bits) { return (uint32_t)((int32_t)(v << (32 - bits)) >> (32 - bits)); }

/* n bytes between memory and a register image; 0 = not an address this file handles */
static int xfer(uint32_t a, void* p, int n, int load) {
    if (!guest_ok(a, n)) return 0;
    guest_access(a, p, n, load);
    return 1;
}

static int core_xfer(Regs* c, uint32_t a, int t, int n, int load, int sign) {
    if (t == 15) return 0;
    uint32_t v = c->r[t];
    if (load) v = 0;
    if (!xfer(a, &v, n, load)) return 0;
    if (load) c->r[t] = sign ? sext_n(v, 8 * n) : v;
    return 1;
}

/* words of a register list from a; the base register is written last (it may be in the list) */
static int list_xfer(Regs* c, uint32_t a, uint32_t list, int load) {
    int n = __builtin_popcount(list);
    if (!n || list & 0xA000 || !guest_ok(a, 4 * n)) return 0;
    for (int i = 0; i < 16; i++)
        if (list >> i & 1) { guest_access(a, (uint8_t*)&c->r[i], 4, load); a += 4; }
    return 1;
}

static int emulate16(Regs* c, uint32_t w) {
    int t = w & 7, n = w >> 3 & 7, imm = w >> 6 & 31;
    if (w >> 12 == 5) {
        static const struct { uint8_t n, load, sign; } k[8] = {{4, 0, 0}, {2, 0, 0}, {1, 0, 0}, {1, 1, 1}, {4, 1, 0}, {2, 1, 0}, {1, 1, 0}, {2, 1, 1}};
        int o = w >> 9 & 7;
        return core_xfer(c, c->r[n] + c->r[w >> 6 & 7], t, k[o].n, k[o].load, k[o].sign);
    }
    if (w >> 13 == 3) {
        int size = w >> 12 & 1 ? 1 : 4;
        return core_xfer(c, c->r[n] + imm * size, t, size, w >> 11 & 1, 0);
    }
    if (w >> 12 == 8) return core_xfer(c, c->r[n] + imm * 2, t, 2, w >> 11 & 1, 0);
    if (w >> 12 == 12) {  /* ldmia/stmia */
        int b = w >> 8 & 7, load = w >> 11 & 1;
        uint32_t a = c->r[b], list = w & 0xFF;
        if (!list_xfer(c, a, list, load)) return 0;
        if (!load || !(list >> b & 1)) c->r[b] = a + 4 * __builtin_popcount(list);
        return 1;
    }
    return 0;
}

static int emulate32(Regs* c, uint32_t h, uint32_t w) {
    int n = h & 15, load = h >> 4 & 1, t = w >> 12;
    uint32_t base = c->r[n], imm8 = w & 0xFF;
    if (n == 15) return 0;
    if (h >> 9 == 0x7C && (h >> 5 & 3) != 3 && (load || !(h & 0x100))) {  /* ldr/str, b, h, sb, sh */
        int size = 1 << (h >> 5 & 3), sign = h >> 8 & 1;
        if (h >> 7 & 1) return core_xfer(c, base + (w & 0xFFF), t, size, load, sign);
        if (!(w & 0xFC0)) return (w & 15) != 15 && core_xfer(c, base + (c->r[w & 15] << (w >> 4 & 3)), t, size, load, sign);
        if (!(w & 0x800)) return 0;
        uint32_t moved = w & 0x200 ? base + imm8 : base - imm8;
        if (!core_xfer(c, w & 0x400 ? moved : base, t, size, load, sign)) return 0;
        if (w & 0x100) c->r[n] = moved;
        return 1;
    }
    if ((h & 0xFE40) == 0xE840 && h & 0x120) {  /* ldrd/strd */
        uint32_t moved = h & 0x80 ? base + 4 * imm8 : base - 4 * imm8, a = h & 0x100 ? moved : base;
        int t2 = w >> 8 & 15;
        if (t == 15 || t2 == 15 || !guest_ok(a, 8)) return 0;
        guest_access(a, (uint8_t*)&c->r[t], 4, load);
        guest_access(a + 4, (uint8_t*)&c->r[t2], 4, load);
        if (h & 0x20) c->r[n] = moved;
        return 1;
    }
    if ((h & 0xFE40) == 0xE800 && ((h >> 7 & 3) == 1 || (h >> 7 & 3) == 2)) {  /* ldm/stm, ia and db */
        int down = h >> 8 & 1, len = 4 * __builtin_popcount(w);
        if (!list_xfer(c, down ? base - len : base, w, load)) return 0;
        if (h & 0x20) c->r[n] = down ? base - len : base + len;
        return 1;
    }
    int vd = (h >> 6 & 1) << 4 | t;
    if ((h & 0xFE00) == 0xEC00 && (w & 0xE00) == 0xA00) {  /* vldr/vstr, vldm/vstm */
        int dbl = w >> 8 & 1, up = h >> 7 & 1, single = (h & 0x120) == 0x100;
        int len = single ? (dbl ? 8 : 4) : 4 * (imm8 & ~(uint32_t)dbl);
        uint32_t a = single ? (up ? base + 4 * imm8 : base - 4 * imm8) : h & 0x100 ? base - len : base;
        uint8_t* p = dbl ? (uint8_t*)&c->d[vd] : (uint8_t*)c->d + 4 * (t << 1 | (h >> 6 & 1));
        if (!single && (h & 0x180) != 0x80 && (h & 0x1A0) != 0x120) return 0;  /* 64-bit moves to core registers */
        if (!len || p + len > (uint8_t*)&c->d[32] || !xfer(a, p, len, load)) return 0;
        if (!single && h & 0x20) c->r[n] = up ? base + len : base - len;
        return 1;
    }
    if ((h & 0xFF10) == 0xF900) {  /* vld1/vst1 */
        int type = w >> 8 & 15, m = w & 15, len;
        uint8_t* p = (uint8_t*)&c->d[vd];
        load = h >> 5 & 1;
        if (!(h & 0x80)) {
            len = type == 7 ? 8 : type == 10 ? 16 : type == 6 ? 24 : type == 2 ? 32 : 0;
            if (!len || vd + len / 8 > 32 || !xfer(base, p, len, load)) return 0;
        } else {
            int size = type >> 2;
            if (type & 3 || (size == 3 && !load)) return 0;
            if (size == 3) {  /* one element to all lanes */
                len = 1 << (w >> 6 & 3);
                int regs = 1 + (w >> 5 & 1);
                uint8_t e[8];
                if (len == 8 || vd + regs > 32 || !xfer(base, e, len, 1)) return 0;
                for (int i = 0; i < 8 * regs; i++) p[i] = e[i % len];
            } else {
                len = 1 << size;
                if (!xfer(base, p + (w >> (5 + size) & (7 >> size)) * len, len, load)) return 0;
            }
        }
        if (m == 13) c->r[n] = base + len;
        else if (m != 15) c->r[n] = base + c->r[m];
        return 1;
    }
    return 0;
}

/* do the instruction at pc and move past it, in an IT block too */
static int emulate(Regs* c, const uint16_t* pc) {
    if (!(c->spsr & 0x20)) return 0;  /* ARM state: not our code */
    int wide = pc[0] >> 11 >= 0x1D;
    if (!(wide ? emulate32(c, pc[0], pc[1]) : emulate16(c, pc[0]))) return 0;
    c->r[15] += wide ? 4 : 2;
    uint32_t it = (c->spsr >> 25 & 3) | (c->spsr >> 8 & 0xFC);
    it = it & 7 ? (it & 0xE0) | (it << 1 & 0x1F) : 0;
    c->spsr = (c->spsr & ~0x0600FC00u) | (it & 3) << 25 | (it & 0xFC) << 8;
    return 1;
}

#ifdef __vita__
#include <kubridge.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include "ppc.h"
#include "runtime.h"

#define GUEST_EA(host) ((host) - ((uint32_t)(PPC_VITA_BASE) - 0x80000000u))
static KuKernelAbortHandler g_old;
static atomic_uint g_faults;
static uint32_t g_last[2];  /* host pc and guest address of the last one, for the log */

/* a guest address the normal path serves, and not cached RAM (which is mapped: a fault there is a real error) */
static int guest_ok(uint32_t host, int n) {
    uint32_t ea = GUEST_EA(host), phys = ea & PPC_PHYS_MASK;
    if (ea >> 30 == 2) return 0;
    return PPC_IS_MMIO(ea) || phys + n <= GUEST_RAM_SIZE || (phys >= LOCKED_CACHE_PHYS && phys + n <= LOCKED_CACHE_PHYS + 0x10000);
}
static void guest_access(uint32_t host, uint8_t* p, int n, int load) {
    uint32_t ea = GUEST_EA(host);
    while (n) {
        int k = n >= 4 ? 4 : n >= 2 ? 2 : 1;
        uint32_t v = 0;
        if (load) {
            v = k == 4 ? __builtin_bswap32(ld32(ea)) : k == 2 ? __builtin_bswap16(ld16(ea)) : ld8(ea);
            memcpy(p, &v, k);
        } else {
            memcpy(&v, p, k);
            if (k == 4) st32(ea, __builtin_bswap32(v)); else if (k == 2) st16(ea, __builtin_bswap16((uint16_t)v)); else st8(ea, (uint8_t)v);
        }
        ea += k; p += k; n -= k;
    }
}

_Static_assert(offsetof(KuKernelAbortContext, vfpRegisters) == offsetof(Regs, d) && offsetof(KuKernelAbortContext, SPSR) == offsetof(Regs, spsr), "Regs");
/* Where the unchecked helpers put the uncached mirror of RAM and the device registers must stay unmapped, or a wrong
 * access would read or change someone else's memory instead of faulting (the system had blocks at 0xD0001000-0xD0040000
 * on firmware 3.65, which rules out a window at 0x90000000). kubridge cannot reserve up there (0x80024804), so this
 * looks at start and every 10 s. */
static void check_unmapped(void) {
    static const uint32_t r[][2] = {{0xC0000000u, 0x02000000u}, {0xCC000000u, 0x00100000u}};
    for (int k = 0; k < 2; k++) {
        uint32_t base = r[k][0] + ((uint32_t)(PPC_VITA_BASE) - 0x80000000u);
        for (uint32_t a = base; a < base + r[k][1]; a += 0x1000u) {
            SceKernelMemBlockInfo i;
            memset(&i, 0, sizeof i);
            i.size = sizeof i;
            if (sceKernelGetMemBlockInfoByAddr((void*)(uintptr_t)a, &i) >= 0 && i.mappedSize)
                rt_fatal("the address 0x%08X must stay free but holds a memory block (%p, 0x%X bytes)", a, i.mappedBase, (unsigned)i.mappedSize);
        }
    }
}

static void fault_handler(KuKernelAbortContext* c) {
    uint32_t pc = c->pc & ~1u;
    if (c->abortType == KU_KERNEL_ABORT_TYPE_DATA_ABORT && emulate((Regs*)c, (const uint16_t*)(uintptr_t)pc)) {
        atomic_fetch_add_explicit(&g_faults, 1, memory_order_relaxed);
        g_last[0] = pc; g_last[1] = GUEST_EA(c->FAR);
        return;
    }
    g_old(c);
}

/* once per [vita] line: how many since the last one */
void fault_report(void) {
    check_unmapped();
    static unsigned seen;
    unsigned n = atomic_load(&g_faults);
    if (n != seen) rt_log("[fault] %u accesses redone by the fault handler, the last at pc %08X, address %08X", n - seen, g_last[0], g_last[1]);
    seen = n;
}

/* SR_VITA_FAULTTEST=1: the uncached mirror of a RAM area through the unchecked helpers, against the normal ones */
static __attribute__((noinline)) int fault_test(uint32_t ea) {
    int bad = 0;
    uint32_t u = ea | 0x40000000u;
    uint8_t keep[64];
    memcpy(keep, ppc_ptr(ea), sizeof keep);
    st32k(u, 0x12345678u); bad |= (ld32(ea) != 0x12345678u) << 0;
    st16k(u + 4, 0x9ABC); bad |= (ld16(ea + 4) != 0x9ABC) << 1;
    st8k(u + 6, 0xDE); bad |= (ld8(ea + 6) != 0xDE) << 2;
    st64k(u + 8, 0x0102030405060708ull); bad |= (ld64(ea + 8) != 0x0102030405060708ull) << 3;
    stf32k(u + 16, 1.5); bad |= (ldf32k(u + 16) != 1.5 || ld32(ea + 16) != 0x3FC00000u) << 4;
    stf64k(u + 24, -2.25); bad |= (ldf64k(u + 24) != -2.25 || ldf64(ea + 24) != -2.25) << 5;
    bad |= (ld32k(u) != 0x12345678u || ld16k(u + 4) != 0x9ABC || ld8k(u + 6) != 0xDE || ld64k(u + 8) != 0x0102030405060708ull) << 6;
    st16(ea + 32, 0x8001); bad |= ((int32_t)(int16_t)ld16k(u + 32) != -32767) << 7;
    volatile int which = 0xA;
    for (int i = 0; i < 4; i++) if (which >> i & 1) st32k(u + 36 + 4 * i, 0xA0 + i);  /* conditional (an IT block) */
    bad |= (ld32(ea + 40) != 0xA1 || ld32(ea + 48) != 0xA3) << 8;
    memcpy(ppc_ptr(ea), keep, sizeof keep);
    return bad;
}

/* every memory block this process can see (SR_VITA_FAULTTEST=1) */
static void map_log(void) {
    for (uint32_t a = 0x60000000u; a < 0xF0000000u;) {
        SceKernelMemBlockInfo i;
        memset(&i, 0, sizeof i);
        i.size = sizeof i;
        if (sceKernelGetMemBlockInfoByAddr((void*)(uintptr_t)a, &i) < 0 || !i.mappedSize) { a = (a + 0x10000u) & ~0xFFFFu; continue; }
        uint32_t b = (uint32_t)(uintptr_t)i.mappedBase;
        rt_log("[map] %08X-%08X type %08X access %X", b, b + (uint32_t)i.mappedSize, (unsigned)i.type, (unsigned)i.access);
        a = b + (uint32_t)i.mappedSize > a ? b + (uint32_t)i.mappedSize : a + 0x10000u;
    }
}

void fault_init(void) {
    if (getenv("SR_VITA_FAULTTEST")) map_log();
    uint64_t t0 = sceKernelGetProcessTimeWide();
    check_unmapped();
    rt_log("[fault] the addresses that must fault are free (checked in %u us)", (unsigned)(sceKernelGetProcessTimeWide() - t0));
    int rc = kuKernelRegisterAbortHandler(fault_handler, &g_old, NULL);
    if (rc < 0) { rt_log("[fault] no handler (0x%X): an unexpected device access will crash", rc); return; }
    if (!getenv("SR_VITA_FAULTTEST")) return;
    int bad = fault_test(0x80003000u);
    unsigned n = atomic_load(&g_faults);
    uint64_t t = sceKernelGetProcessTimeWide();
    for (int i = 0; i < 10000; i++) { uint32_t v = ld32k(0xC0003000u); __asm__ volatile("" :: "r"(v) : "memory"); }
    t = sceKernelGetProcessTimeWide() - t;
    rt_log("[fault] test: errors 0x%X, %u faults, then %u in %u us", bad, n, atomic_load(&g_faults) - n, (unsigned)t);
}
#endif
