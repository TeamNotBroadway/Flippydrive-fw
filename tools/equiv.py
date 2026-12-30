#!/usr/bin/env python3
"""Classify each non-identical application function by how it differs from the original
(run under WSL after tools/check_all.sh).

    python3 tools/equiv.py [IMAGE ...] [--md]

For each application function still supplied by the release image, compare the actual
CMake object from the link map with the original instructions.

  register-only  same instruction sequence once registers and branch targets are erased
  reordered      same instructions (as a multiset) in a different order or block layout;
                 stack offsets and push/pop lists are erased for this test
  differs        neither; `match` is the share of instructions both sides have in common

Both tests keep mnemonics and immediates, so a changed constant, condition or operation shows
as `differs`. Also reported: the call sequence (same/differs, tools/callseq.py) and the
literal-pool words (same/differs; a word ours loads from an unresolved section such as a string
table or a static variable matches any flash or RAM pointer). Equivalence is not proven by any of these; `differs` means
the code may behave differently.
"""
import collections, functools, os, pathlib, re, struct, subprocess, sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
from rp_exact import BASE
import callseq
from funcdiff import OBJDUMP, disasm
from symmatch import segments, elf_functions

ROOT = pathlib.Path(TOOLS).parent
ENV = dict(os.environ, LD_LIBRARY_PATH=os.path.join(os.path.dirname(os.path.dirname(OBJDUMP)), "hostlib"))
NM = OBJDUMP.replace("objdump", "nm")
REG = r"\b(?:r1[0-5]|r[0-9]|sl|fp|ip|sb|lr)\b"


def norm(mn, ops, loose):
    ops = re.sub(r"\s*[;@].*$", "", ops)
    if mn.startswith("b") and not mn.startswith(("bic", "bkpt")) or mn in ("cbz", "cbnz"):
        ops = re.sub(r"^.*?([0-9a-f]+)(\s*<.*>)?$", "T", ops) if mn not in ("bx", "blx") else ops
    if "[pc" in ops:
        ops = re.sub(r"\[pc.*", "LIT", ops)
    ops = re.sub(REG, "R", ops)
    if loose:
        if mn in ("push", "pop", "stmia", "ldmia"):
            ops = "{..}"
        ops = re.sub(r"\[sp, #\d+\]", "[sp,S]", ops)
        ops = re.sub(r"(sp, #)\d+", r"\1S", ops)
    return f"{mn} {ops}".strip()


def ours(obj, func, syms):
    """Instructions and literal-pool words of FUNC in OBJ. Pool words are read from the
    section bytes at the addresses its pc-relative loads name (objdump elides zero words)."""
    out = subprocess.run([OBJDUMP, "-dr", obj], capture_output=True, text=True, env=ENV, check=True).stdout
    ins, pool, rel, inside = [], set(), {}, False
    for l in out.splitlines():
        m = re.match(r"[0-9a-f]+ <(.+)>:", l)
        if m:
            inside = m.group(1) == func
            continue
        if not inside:
            continue
        m = re.match(r"\s+([0-9a-f]+): R_ARM_ABS32\s+(\S+)", l)
        if m:
            rel[int(m.group(1), 16)] = m.group(2)
            continue
        m = re.match(r"\s+[0-9a-f]+:\s+([0-9a-f]{8}|[0-9a-f]{4}(?: [0-9a-f]{4})?)\s+(\S+)\s*(.*)", l)
        if not m or m.group(2) == ".word":
            continue
        p = re.search(r"\[pc, #\d+\]\s*@ \(([0-9a-f]+)", m.group(3))
        if p:
            pool.add(int(p.group(1), 16))
        ins.append((m.group(2), m.group(3)))
    code = next((c for n, c, _ in elf_functions(pathlib.Path(obj).read_bytes()) if n == func), b"")
    lits = []
    for a in sorted(pool):
        w = struct.unpack_from("<I", code, a)[0]
        if a in rel:
            s = syms.get(rel[a].split("+")[0])
            w = (s + w) if s is not None and not rel[a].startswith(".") else "SECTION"
        lits.append(w)
    return ins, lits


def theirs(segs, addr, end):
    code = b""
    for base, data in segs:
        if base <= addr < base + len(data):
            code = data[addr - base:end - base]
    if not code or len(code) != end - addr:
        raise ValueError(f"Missing original bytes at {addr:#x}..{end:#x}")
    # A pool word can look like a 32-bit Thumb instruction beginning at
    # the preceding word's second half (e.g. 0x20004bba). Read the literal
    # values from their actual addresses, then hide the pools from objdump
    # so they cannot also swallow an instruction after the pool.
    pool = set()
    pos = 0
    while pos + 2 <= len(code):
        pc = addr + pos
        if pc in pool:
            pos += 4
            continue
        h, = struct.unpack_from("<H", code, pos)
        if h & 0xf800 == 0x4800:
            target = ((pc + 4) & ~3) + 4 * (h & 255)
            if target + 4 > end:
                raise ValueError(f"Literal reference at {pc:#x} past function end {end:#x}")
            pool.add(target)
        pos += 4 if h & 0xf800 >= 0xe800 else 2
    ins, lits = [], []
    masked = bytearray(code)
    for a in sorted(pool):
        off = a - addr
        lits.append(struct.unpack_from("<I", code, off)[0])
        struct.pack_into("<I", masked, off, 0xbf00bf00)
    lines = disasm(masked, addr)
    for l in lines:
        m = re.match(r"\s*([0-9a-f]+):\s+([0-9a-f]{4}(?: [0-9a-f]{4})?)\s+(\S+)\s*(.*)", l)
        if not m:
            continue
        a = int(m.group(1), 16)
        if (a & ~3) in pool:
            continue
        if m.group(2) == "0000" and a + 2 in pool:
            continue  # pool alignment
        ins.append((m.group(3), m.group(4)))
    return ins, lits


def lits_unmatched(a, b):
    """Words of ours with no counterpart in the original, and the original's left over."""
    b = collections.Counter(b)
    miss = []
    for x in sorted(a, key=lambda x: x == "SECTION"):  # resolved words first
        if x == "SECTION":
            k = next((v for v in b if v and 0x10000000 <= v < 0x20042000 and b[v]), None)
        else:
            k = x if b[x] else None
        if k is None:
            miss.append(x)
        else:
            b[k] -= 1
    return miss, [v for v, n in b.items() for _ in range(n)]


@functools.lru_cache(None)
def source_of(img, func):
    pat = re.compile(r"^[A-Za-z_][^;\n]*\b%s\b\)?\s*\([^;\n]*$" % re.escape(func), re.M)
    for p in sorted((ROOT / img).glob("*.c")):
        if pat.search(p.read_text(errors="replace")):
            return p
    return None


def main():
    imgs = [a for a in sys.argv[1:] if not a.startswith("--")] or ["bootloader", "main-ode"]
    md = "--md" in sys.argv
    printed = False
    for img in imgs:
        d = pathlib.Path.home() / f"fd-build/exact-{img}"
        elf = d / "exact.elf"
        nm = subprocess.run([NM, "-n", str(elf)], capture_output=True, text=True, env=ENV, check=True).stdout
        syms, starts = {}, set()
        for l in nm.splitlines():
            p = l.split()
            if len(p) == 3:
                syms.setdefault(p[2], int(p[0], 16))
                if p[1] in "tTwW" and not p[2].startswith(("$", ".L")):
                    starts.add(int(p[0], 16) & ~1)
        known = callseq.names(img)
        funcs = [(a, f, o) for a, f, o, exact in callseq.functions(img) if not exact]
        binp = ROOT / f"original/extracted/flippydrive-{img}.bin"
        segs = segments(binp.read_bytes(), BASE[img])
        bounds = sorted(starts | set(known))
        for addr, f, obj in funcs:
            end = next(b for b in bounds if b > addr)
            a_ins, a_lit = ours(obj, f, syms)
            dist, _, _ = callseq.check(binp, BASE[img], obj, f, addr, img)
            b_ins, b_lit = theirs(segs, addr, end)
            if not a_ins or not b_ins:
                raise ValueError(f"{img} {f}: no instructions to compare")
            if md and not printed:
                print("| Image | Function | Address | Original bytes | Instructions ours/orig | Class | Match | Calls | Literals |")
                print("|---|---|---|---:|---:|---|---:|---|---|")
            printed = True
            na = [norm(m, x, False) for m, x in a_ins]
            nb = [norm(m, x, False) for m, x in b_ins]
            la = collections.Counter(norm(m, x, True) for m, x in a_ins)
            lb = collections.Counter(norm(m, x, True) for m, x in b_ins)
            if na == nb:
                cls = "register-only"
            elif la == lb:
                cls = "reordered"
            else:
                cls = "differs"
            matched = sum((la & lb).values())
            total = max(sum(la.values()), sum(lb.values()), 1)
            match = f"{matched}/{total} ({100 * matched / total:.2f}%)"
            calls = "same" if dist == 0 else f"differs ({dist})"
            miss, left = lits_unmatched(a_lit, b_lit)
            lit = "same" if not miss and not left else \
                "differs (ours " + " ".join(x if isinstance(x, str) else f"{x:#x}" for x in miss) + \
                "; orig " + " ".join(f"{x:#x}" if x is not None else "?" for x in left) + ")"
            row = (img, f, f"{addr:#x}", end - addr, f"{len(a_ins)}/{len(b_ins)}", cls, match, calls, lit)
            if md:
                print("| " + " | ".join(f"`{x}`" if i == 1 else str(x) for i, x in enumerate(row)) + " |")
            else:
                print("\t".join(map(str, row)), flush=True)
    if not printed:
        print("All tracked application functions match. No fallback functions to compare.")


if __name__ == "__main__":
    main()
