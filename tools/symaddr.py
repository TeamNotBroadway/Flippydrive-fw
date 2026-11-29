#!/usr/bin/env python3
"""Compare where the plain build puts things with the original's addresses (run under WSL).

    python3 tools/symaddr.py IMAGE [-v]

Reference: the exact build (rp_exact.py), whose sections.tsv gives each placed input section
(object, section) at its original address and whose exact.elf gives .bss symbols. Plain build:
~/fd-build/fw-nb/IMAGE/flippydrive-IMAGE.elf and the map beside fw-nb. Prints per kind (code, rodata, data, bss)
how many agree, then the first disagreement in address order and the runs of constant shift
after it: a run starts where something was inserted, dropped or resized. -v lists every
disagreement. Sections the plain build does not have are listed as missing.
"""
import os, re, subprocess, sys
from collections import Counter

img = sys.argv[1]
verbose = "-v" in sys.argv
EX = os.path.expanduser(f"~/fd-build/exact-nb-{img}")
NB = os.path.expanduser("~/fd-build/fw-nb")
NM = "/mnt/c/Tools/arch-arm-none-eabi-14.2.0/bin/arm-none-eabi-nm"


def obj(path):
    m = re.search(r"\(([^()]+)\)$", path)
    return m.group(1) if m else os.path.basename(path)


def kind(sec):
    for k, p in (("code", (".text", ".time_critical", ".vectors", ".reset", ".init", ".boot2")),
                 ("rodata", (".rodata",)), ("data", (".data", ".mutex_array", ".binary_info")),
                 ("bss", (".bss", "COMMON", ".uninitialized"))):
        if sec.startswith(p):
            return k
    return "other"


def map_sections(path):
    """{(object, section): address} for input sections with nonzero size in a GNU ld map."""
    out, pend = {}, None
    for line in open(path, errors="replace"):
        if line.startswith("Linker script and memory map"):
            pend = ""
            continue
        if pend is None:
            continue
        m = re.match(r"^ (\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$", line)
        if not m and pend:
            m2 = re.match(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$", line)
            if m2:
                m = (None, pend, *m2.groups())
        pend = ""
        if m:
            sec, a, sz, o = m[1:] if isinstance(m, tuple) else m.groups()
            if int(sz, 16) and int(a, 16):
                out[(obj(o.strip()), sec)] = int(a, 16)
            continue
        m = re.match(r"^ (\.\S+|COMMON)\s*$", line)
        if m:
            pend = m.group(1)
    return out


def syms(elf, types):
    r = subprocess.run([NM, elf], capture_output=True, text=True).stdout
    c, out = Counter(), {}
    for l in r.splitlines():
        p = l.split()
        if len(p) == 3 and p[1] in types:
            c[p[2]] += 1
            out[p[2]] = int(p[0], 16)
    return {n: a for n, a in out.items() if c[n] == 1}


ref = {}
for l in open(f"{EX}/sections.tsv"):
    a, _sz, o, sec = l.rstrip("\n").split("\t")[:4]
    ref[(obj(o), sec)] = int(a, 16)
plain = map_sections(f"{NB}/flippydrive-{img}.elf.map")

rows = []  # (orig, plain or None, kind, label)
for key, a in ref.items():
    rows.append((a, plain.get(key), kind(key[1]), f"{key[0]}:{key[1]}"))
rb, pb = syms(f"{EX}/exact.elf", "Bb"), syms(f"{NB}/{img}/flippydrive-{img}.elf", "Bb")
for n, a in rb.items():
    rows.append((a, pb.get(n), "bss", n))
rows.sort()

print(f"{img}: {'kind':7} agree / total   (missing in plain build)")
for k in ("code", "rodata", "data", "bss", "other"):
    rs = [r for r in rows if r[2] == k]
    if rs:
        ok = sum(r[0] == r[1] for r in rs)
        miss = sum(r[1] is None for r in rs)
        print(f"  {k:7} {ok:5} / {len(rs):<5}  ({miss})")

for k in ("code", "rodata", "data", "bss"):
    bad = [r for r in rows if r[2] == k and r[1] is not None and r[0] != r[1]]
    if not bad:
        continue
    a, p, _, lab = bad[0]
    print(f"\n{k}: first wrong address 0x{a:08x} {lab} (plain 0x{p:08x}, shift {p - a:+#x})")
    runs, last = [], None
    for a, p, _, lab in bad:
        d = p - a
        if d != last:
            runs.append([a, d, lab, 0])
            last = d
        runs[-1][3] += 1
    for a, d, lab, n in runs[:12]:
        print(f"  from 0x{a:08x} shift {d:+#7x}  x{n:<4} {lab}")
    if len(runs) > 12:
        print(f"  ... {len(runs) - 12} more runs")
    if verbose:
        for a, p, _, lab in bad:
            print(f"    0x{a:08x} -> 0x{p:08x}  {lab}")
miss = [r for r in rows if r[1] is None]
if miss:
    print(f"\nmissing in plain build: {len(miss)}" + ("" if verbose else " (-v lists them)"))
    if verbose:
        for a, _, k, lab in miss:
            print(f"    0x{a:08x} {k:6} {lab}")
