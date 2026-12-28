"""Checks the load/store decoder of fault_vita.c on the PC: every distinct load and store in the given Vita objects goes
through it with known registers and memory, and the result is compared with what the disassembly text says.

  python tools/vita/fault_test.py <objdump> <C compiler for this PC> <object>...
"""
import os
import re
import subprocess
import sys
import tempfile

MAIN = r"""
#include <stdio.h>
#include "%s"
static uint8_t mem[0x200000]; static uint32_t lo, hi;
static int guest_ok(uint32_t a, int n) { return a >= 0x10000 && a + n <= sizeof mem; }
static void guest_access(uint32_t a, uint8_t* p, int n, int load) {
    if (a < lo) lo = a;
    if (a + n > hi) hi = a + n;
    if (load) memcpy(p, mem + a, n); else memcpy(mem + a, p, n);
}
int main(void) {
    unsigned a, b;
    while (scanf("%%x %%x", &a, &b) == 2) {
        Regs c; uint16_t pc[2] = {(uint16_t)a, (uint16_t)b};
        for (int i = 0; i < 16; i++) c.r[i] = 0x20000 + 0x410 * i;
        for (int i = 0; i < 32; i++) c.d[i] = 0x0101010101010101ull * (i + 1) + 0x0706050403020100ull;
        for (unsigned i = 0; i < sizeof mem; i++) mem[i] = (uint8_t)(i * 37 + (i >> 8) * 11 + 0x80);
        c.spsr = 0x20; lo = ~0u; hi = 0;
        int ok = emulate(&c, pc);
        printf("%%d %%x %%x", ok, lo, ok ? hi - lo : 0);
        for (int i = 0; i < 16; i++) printf(" %%x", c.r[i]);
        for (int i = 0; i < 32; i++) printf(" %%llx", (unsigned long long)c.d[i]);
        printf(" ");
        for (uint32_t i = lo; ok && i < hi; i++) printf("%%02x", mem[i]);
        printf("\n");
    }
}
"""
NAMES = {"sb": 9, "sl": 10, "fp": 11, "ip": 12, "sp": 13, "lr": 14, "pc": 15}
CC = "eq|ne|cs|cc|mi|pl|vs|vc|hi|ls|ge|lt|gt|le"


def reg(s):
    return NAMES[s] if s in NAMES else int(s[1:])


def reg_list(s):
    out = []
    for part in s.strip("{} ").split(","):
        lo, _, hi = part.strip().partition("-")
        k = lo[0] if lo[0] in "sd" else "r"
        out += [(k, i) for i in range(reg(lo), reg(hi or lo) + 1)]
    return out


def expect(op, args):
    """(address, bytes, registers, d registers, memory after) from the disassembly text, or None: not a guest access form"""
    r = [0x20000 + 0x410 * i for i in range(16)]
    d = bytearray(b"".join((0x0101010101010101 * (i + 1) + 0x0706050403020100).to_bytes(8, "little") for i in range(32)))
    mem = lambda a, n: bytes((i * 37 + (i >> 8) * 11 + 0x80) & 255 for i in range(a, a + n))
    m = re.match(r"(ldrs?[bhd]?|str[bhd]?|ldmia|stmia|ldmdb|stmdb|vldr|vstr|vldmia|vstmia|vldmdb|vstmdb|vld1|vst1)(%s)?(\.\w+)*$" % CC, op)
    if not m:
        return None
    name, load = m[1], "ld" in m[1]
    bits = re.search(r"\.(8|16|32|64)$", op)
    if name[:3] in ("ldm", "stm") or name[:4] in ("vldm", "vstm"):
        b, regs = args.split(",", 1)
        wb, b = "!" in b, reg(b.strip(" !"))
        regs = reg_list(regs)
        if any(k == "r" and i in (13, 15) for k, i in regs):
            return None
        total = sum(8 if k == "d" else 4 for k, _ in regs)
        a = r[b] - total if name.endswith("db") else r[b]
        new = (a if name.endswith("db") else r[b] + total) if wb else None
    else:
        m = re.match(r"(.*?),? *\[(\w+)(?:, (#-?\d+|\w+)(?:, lsl #(\d+))?)?(?: :\d+)?\](!)?(?:, (#-?\d+|\w+))?$", args)
        if not m:
            return None
        b, wb = reg(m[2]), m[5]
        val = lambda s, sh=0: 0 if not s else int(s[1:]) if s[0] == "#" else r[reg(s)] << sh
        off, post = val(m[3], int(m[4] or 0)), val(m[6])
        a = r[b] + off
        if name in ("vld1", "vst1"):
            lane = re.match(r"\{(d\d+(?:-d\d+)?|d\d+, d\d+)\[(\d*)\]\}", m[1])
            size = int(bits[1]) // 8
            if lane:
                regs = reg_list(lane[1])
                data = mem(a, size)
                if lane[2]:
                    at = 8 * regs[0][1] + size * int(lane[2])
                    if load:
                        d[at:at + size] = data
                    else:
                        data = bytes(d[at:at + size])
                else:
                    for _, i in regs:
                        d[8 * i:8 * i + 8] = data * (8 // size)
                if wb:
                    r[b] = a + size
                elif m[6]:
                    r[b] = a + post
                return a, size, r, d, data
            regs = reg_list(m[1])
            total = 8 * len(regs)
            new = a + total if wb else a + post if m[6] else None
        else:
            regs = [(s.strip()[0] if name[0] == "v" else "r", reg(s.strip())) for s in m[1].split(",")]
            new = a if wb else r[b] + post if m[6] else None
        if any(k == "r" and i == 15 for k, i in regs) or b == 15:
            return None
    data, size = b"", {"b": 1, "h": 2}.get(name[-1] if name[0] != "v" and "m" not in name else "", 4)
    for k, i in regs:
        n = 8 if k == "d" else size
        x = mem(a + len(data), n)
        if k == "r":
            if load:
                r[i] = int.from_bytes(x, "little", signed=name[:4] == "ldrs") & 0xFFFFFFFF
            else:
                x = r[i].to_bytes(4, "little")[:n]
        elif load:
            d[n * i:n * i + n] = x
        else:
            x = bytes(d[n * i:n * i + n])
        data += x
    if new is not None and not (load and ("r", b) in regs):
        r[b] = new & 0xFFFFFFFF
    return a, len(data), r, d, data


def main():
    objdump, cc, objs = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3:]
    forms = {}
    for p in [subprocess.Popen([objdump, "-d", o], stdout=subprocess.PIPE, text=True) for o in objs]:
        for line in p.stdout:
            m = re.match(r"\s+[0-9a-f]+:\t([0-9a-f]{4})(?: ([0-9a-f]{4}))?\s*\t(\S+)\s*([^@;<]*)", line)
            if m and re.match(r"v?(ld|st)", m[3]) and not re.match(r"sp\b|.*\[(sp|pc)\b|pc,", m[4]):  # own stack, constants, jumps
                forms[(m[1], m[2] or "0")] = (m[3], m[4].strip())
    want = {k: expect(*v) for k, v in forms.items()}
    skipped = sorted({forms[k][0] + " " + re.sub(r"\d+", "#", forms[k][1]) for k, v in want.items() if v is None})
    todo = [k for k, v in want.items() if v is not None]
    src = os.path.abspath(os.path.join(os.path.dirname(__file__), "../../runtime/src/platform/vita/fault_vita.c")).replace("\\", "/")
    with tempfile.TemporaryDirectory() as tmp:
        open(tmp + "/t.c", "w").write(MAIN % src)
        subprocess.run([cc, "-O1", "-Wall", "-o", tmp + "/t.exe", tmp + "/t.c"], check=True)
        out = subprocess.run([tmp + "/t.exe"], input="\n".join(" ".join(k) for k in todo), capture_output=True, text=True, check=True).stdout.split("\n")
    bad = 0
    for k, line in zip(todo, out):
        f = line.split()
        a, n, r, d, data = want[k]
        r[15] += 4 if k[1] != "0" or int(k[0], 16) >> 11 >= 0x1D else 2
        exp = ["1", "%x" % a, "%x" % n] + ["%x" % x for x in r] + ["%x" % int.from_bytes(d[8 * i:8 * i + 8], "little") for i in range(32)] + [data.hex()]
        if f != exp:
            bad += 1
            if bad <= 12:
                print("WRONG", k, *forms[k], "got", f[:3], "expected", exp[:3])
    print("%d distinct loads and stores: %d decoded right, %d wrong; %d not covered" % (len(forms), len(todo) - bad, bad, len(forms) - len(todo)))
    for s in skipped[:20]:
        print("  not covered:", s)
    return bad != 0


if __name__ == "__main__":
    sys.exit(main())
