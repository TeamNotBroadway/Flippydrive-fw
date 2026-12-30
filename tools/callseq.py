#!/usr/bin/env python3
"""Check that a compiled function calls the same things in the same order as the original.

    callseq.py IMAGE BASE OBJ FUNC ADDR      (run in WSL; prints the edit distance)

Window scoring masks relocations, so it cannot see that two calls were swapped. This compares
the R_ARM_THM_CALL targets in OBJ's FUNC with the BL targets in the image from ADDR, naming
image addresses from the exact ELF and syms/<image>.{lib,src}.tsv. Follow the
linker's Thumb veneers in both directions. Unknown calls count as unverified.
"""
import functools
import os
import pathlib
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from symmatch import segments  # noqa: E402
from rp_exact import Obj, R_ARM_THM_CALL, R_ARM_THM_JUMP24, STT_FUNC, VENEER, bl_target  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent


def application_objects(img):
    """Index the actual application objects loaded by this build, including file-specific flags."""
    fw = pathlib.Path.home() / "fd-build/fw"
    prefix = pathlib.Path(img) / "CMakeFiles" / f"flippydrive-{img}.dir"
    index = {}
    project_map = (fw / f"flippydrive-{img}.elf.map").read_text()
    for line in re.findall(r"^LOAD (.+\.c\.o)$", project_map, re.MULTILINE):
        path = fw / line
        if path.parent != fw / prefix:
            continue
        for sym in Obj(path).syms:
            if sym["type"] == STT_FUNC and sym["size"] and sym["shndx"]:
                index.setdefault(sym["name"], []).append(path)
    return index


def functions(img):
    """Yield (reference address, symbol, object, matching) for all tracked functions."""
    index = application_objects(img)
    path = pathlib.Path.home() / f"fd-build/exact-{img}/status.tsv"
    for line in path.read_text().splitlines():
        addr, name, status, explanation = line.split("\t")
        choices = index.get(name, [])
        if status == "C":
            choices = [p for p in choices if p.name == explanation + ".o"]
        if len(choices) != 1:
            raise ValueError(f"{img} {name} needs one linked object, got {choices}")
        yield int(addr, 16), name, choices[0], status == "C"


@functools.lru_cache(None)
def names(img):
    out = {}
    for kind in ("lib", "src"):
        p = ROOT / "syms" / f"{img}.{kind}.tsv"
        if p.exists():
            for line in p.read_text().splitlines():
                f = line.split("\t")
                out[int(f[0], 16) & ~1] = f[1]
    # SDK wrappers can have multiple valid symbol names at the same address.
    # Prefer resolved ELF functions over the library byte-search candidates.
    elf = pathlib.Path.home() / f"fd-build/exact-{img}/exact.elf"
    if elf.is_file():
        funcs = {}
        for sym in Obj(elf).syms:
            if sym["type"] == STT_FUNC and sym["shndx"] and sym["name"]:
                funcs.setdefault(sym["value"] & ~1, set()).add(sym["name"])
        for addr, aliases in funcs.items():
            out[addr] = "|".join(sorted(aliases))
    return out


def ours(obj, func):
    o = Obj(obj)
    for sym in o.syms:
        if sym["type"] == STT_FUNC and sym["name"] == func and sym["size"]:
            start = sym["value"] & ~1
            seq = [o.syms[i]["name"] for off, typ, i, _ in sorted(o.rels.get(sym["shndx"], ()))
                   if typ in (R_ARM_THM_CALL, R_ARM_THM_JUMP24) and start <= off < start + sym["size"]]
            return seq, sym["size"]
    raise ValueError(f"No sized function {func} in {obj}")


def theirs(segs, addr, size, known):
    def rd16(a):
        for base, data in segs:
            if base <= a < base + len(data) - 1:
                return struct.unpack_from("<H", data, a - base)[0]
        return None

    def resolve(a):
        for base, data in segs:
            off = a - base
            if 0 <= off <= len(data) - len(VENEER) - 4 and data.startswith(VENEER, off):
                target, = struct.unpack_from("<I", data, off + len(VENEER))
                if target & 1:
                    return target & ~1
        return a

    seq, literals = [], set()
    a = addr
    while a < addr + size:
        if a in literals:
            a += 4
            continue
        h = rd16(a)
        if h is None:
            break
        if h & 0xf800 == 0x4800:  # Cortex-M0+ LDR literal (T1)
            literals.add(((a + 4) & ~3) + 4 * (h & 0xff))
        h2 = rd16(a + 2) or 0
        if h & 0xf800 == 0xf000 and h2 & 0xd000 in (0xd000, 0x9000):  # BL, or B.W tail call
            t = bl_target(h, h2, a)
            if addr <= t < addr + size:   # a far branch within the function, not a call
                a += 4
                continue
            t = resolve(t)
            seq.append(known.get(t, f"?{t:08x}"))
            a += 4
        elif h & 0xe000 == 0xe000 and h & 0x1800:
            a += 4
        else:
            a += 2
    return seq


def check(image_bin, base, obj, func, addr, img):
    known = names(img)
    segs = segments(pathlib.Path(image_bin).read_bytes(), base)
    a, size = ours(obj, func)
    nxt = min((k for k in known if addr < k < addr + size), default=addr + size)
    b = theirs(segs, addr, nxt - addr, known)
    return distance(a, b), a, b


def same(x, y):
    x = x.removeprefix("__wrap_")
    return not y.startswith("?") and x in (n.removeprefix("__wrap_") for n in y.split("|"))


def distance(a, b):
    """Edit distance between call sequences, counting unresolved targets as differences."""
    prev = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        cur = [i]
        for j, y in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (not same(x, y))))
        prev = cur
    return prev[-1]


def main():
    image_bin, base, obj, func, addr = sys.argv[1:6]
    img = "bootloader" if "bootloader" in image_bin else "main-ode"
    d, a, b = check(image_bin, int(base, 0), obj, func, int(addr, 0), img)
    for i in range(max(len(a), len(b))):
        x = a[i] if i < len(a) else "-"
        y = b[i] if i < len(b) else "-"
        print(f"{' ' if same(x, y) else '*'} {x:32} {y[:60]}")
    print("OK" if d == 0 else f"distance {d}")
    sys.exit(0 if d == 0 else 1)


if __name__ == "__main__":
    main()
