"""What the recompiled code costs on the Vita, per kind of instruction, without a console.

A counting PC build (gcrecomp.py with RECOMP_COUNT=1, perftest.c with -DRECOMP_COUNT, the generated code with
-DRECOMP_SITES and declarations of g_block_runs/g_site) writes during SR_PERFTEST=1:
  build/block_runs.bin   how often each basic block ran per step in the 1P demo race
  build/block_sites.bin  which blocks ever ran, and which loads and stores left cached RAM (0x80000000-0xBFFFFFFF)

  python tools/vita/codecost.py sites <counting gen dir> <out.txt>
      the loads and stores that ran and only ever saw cached RAM, for RECOMP_RAMSITES (a local file: not for the repo)
  python tools/vita/codecost.py cost <counting gen dir> <gen dir> <Vita obj dir> <objdump>
      executed ARM instructions per step: by instruction, by ppc.h helper, by PowerPC opcode, by function

The cost counts an ARM basic block as often as its PowerPC block ran; blocks that call the slow paths (devices, quantized
formats out of line, interrupts) count as never run. Code of the runtime itself is not included."""
import array
import bisect
import collections
import glob
import os
import re
import struct
import subprocess
import sys
from multiprocessing import Pool

NBLOCKS = 0x800000
GUEST = re.compile(r"/\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/")
COLD = re.compile(r"mmio_|gx_pipe_write|_slow_|ppc_preempt|ppc_trace_enter|ppc_mod_run|ppc_unimpl")


def read_blocks(gen):
    """{guest address: (word, block index, function)} and the sites (address: block) from the counting build's C"""
    words, sites = {}, {}
    for path in sorted(glob.glob(gen + "/code_*.c")):
        block = func = site = None
        for line in open(path):
            if line.startswith("void f_"):
                func = int(line[7:15], 16)
                continue
            m = re.match(r"\s+g_(block_runs\[|site = )0x([0-9A-F]+)u", line)
            if m and m[1][0] == "b":
                block = int(m[2], 16)
            elif m:
                site = int(m[2], 16)
            else:
                m = GUEST.search(line)
                if m:
                    a = int(m[1], 16)
                    words[a] = (int(m[2], 16), block, func)
                    if site == a:
                        sites[a] = block
    return words, sites


def write_sites(gen, out):
    data = open("build/block_sites.bin", "rb").read()
    ever, bad = data[:NBLOCKS], data[NBLOCKS:]
    _, sites = read_blocks(gen)
    ran = [a for a, b in sites.items() if ever[b]]
    clean = sorted(a for a in ran if not bad[(a & 0x7FFFFFFF) >> 2])
    open(out, "w").write("".join("%08X\n" % a for a in clean))
    print("%d loads and stores: %d ran, %d of them only in cached RAM" % (len(sites), len(ran), len(clean)))


def scan(job):
    """Counter {(guest address, ARM instruction, ppc.h line or ""): how many} of one object file"""
    obj, gen, objdump = job
    code = os.path.basename(obj)[len("build_gen_"):-2]
    addr = {}
    for i, line in enumerate(open(gen + "/" + code), 1):
        m = GUEST.search(line)
        if m:
            addr[i] = int(m[1], 16)
        elif line.startswith("void f_"):
            addr[i] = int(line[7:15], 16)  # the prologue follows
    lines = sorted(addr)
    text = subprocess.run([objdump, "-dlr", "--inlines", "--no-show-raw-insn", obj], capture_output=True, text=True).stdout
    src = re.compile(r"(\w+\.[ch]):(\d+)")
    ins, targets, func, tag, outer = [], set(), "", "", None  # ins: function, address, op, operands, source, relocation
    for line in text.split("\n"):
        if line.startswith("\t\t\t"):
            if ins:
                ins[-1][5] = line
            continue
        m = re.match(r"\s+([0-9a-f]+):\t(\S+)\s*(.*)", line)
        if m:
            op = m[2]
            ins.append([func, int(m[1], 16), op, m[3], (tag, outer), ""])
            t = re.search(r"([0-9a-f]+) <", m[3]) if is_branch(op) else None
            if t:
                targets.add((func, int(t[1], 16)))
            continue
        m = re.match(r"[0-9a-f]+ <(.+)>:", line)
        if m:
            func = m[1]
            continue
        m = src.search(line)
        if m and m[1] == code:
            outer = int(m[2])
        if m and not line.startswith("inlined by"):
            tag = "" if m[1] == code else m[2]
    cost, block = collections.Counter(), []

    def flush():
        if not any(COLD.search(x[3] + x[5]) for x in block):
            for x in block:
                if x[4][1] is not None:
                    guest = addr[lines[bisect.bisect_right(lines, x[4][1]) - 1]]
                    cost[(guest, x[2] if x[2][0] == "v" else x[2].split(".")[0], x[4][0])] += 1
        block.clear()
    for x in ins:
        if (x[0], x[1]) in targets:
            flush()
        block.append(x)
        call = x[2][:2] == "bl" and x[2][:3] not in ("blt", "ble", "bls")
        if (is_branch(x[2]) and not call) or x[2][:3] == "pop":
            flush()
    flush()
    return cost


def is_branch(op):
    return (op[0] == "b" and op[:3] not in ("bic", "bfi", "bfc", "bkp")) or op[:2] == "cb"


def helper_names():
    names, cur = {}, ""
    for i, line in enumerate(open("runtime/include/ppc.h", encoding="utf-8"), 1):
        m = (re.match(r"(?:static |inline |PPC_ALWAYS_INLINE |__attribute__\(\(always_inline\)\) )+[\w\s\*]*?(\w+)\(", line)
             or re.match(r"#define (\w+)\(", line))
        if m:
            cur = m[1]
        names[str(i)] = cur
    return names


def report(count_gen, gen, objs, objdump):
    f = open("build/block_runs.bin", "rb")
    steps = struct.unpack("<2I", f.read(8))
    words, _ = read_blocks(count_gen)
    files = sorted(glob.glob(objs + "/build_gen_code_*.o"))
    with Pool(8) as pool:
        total = sum(pool.map(scan, [(o, gen, os.path.abspath(objdump)) for o in files], 1), collections.Counter())
    names = helper_names()
    for kind in range(2):
        runs = array.array("Q")
        runs.frombytes(f.read(8 * NBLOCKS))
        if not steps[kind]:
            continue
        guest = sum(runs[b] for _, b, _ in words.values() if b is not None) / steps[kind]
        by = [collections.Counter() for _ in range(4)]
        for (a, op, tag), n in total.items():
            w, b, fn = words.get(a, (0, None, 0))
            x = n * runs[b] / steps[kind] if b is not None else 0
            for c, key in zip(by, (op, names.get(tag, "generated C"), "op %d" % (w >> 26), "%08X" % (fn or 0))):
                c[key] += x
        arm = sum(by[0].values())
        print("%s steps: %.2f M PowerPC instructions, %.2f M ARM, %.2f each" % (("drawn", "undrawn")[kind], guest / 1e6, arm / 1e6, arm / guest))
        for title, c in zip(("instruction", "ppc.h helper", "PowerPC opcode", "function"), by):
            print("  %% by %s: %s" % (title, ", ".join("%s %.1f" % (k, v * 100 / arm) for k, v in c.most_common(25))))


if __name__ == "__main__":
    if sys.argv[1:2] == ["sites"] and len(sys.argv) == 4:
        write_sites(*sys.argv[2:])
    elif sys.argv[1:2] == ["cost"] and len(sys.argv) == 6:
        report(*sys.argv[2:])
    else:
        sys.exit(__doc__)
