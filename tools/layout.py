#!/usr/bin/env python3
"""Compare the original's link order with the C build's (run under WSL after rp_exact.py).

    python3 tools/layout.py IMAGE [--sections]

Reads the exact build's sections.tsv (where each of our sections sits in the original) and the
C build's map. Prints the original's object order as runs (object, section count, address
range); `!` marks objects whose run is out of the C build's order, `~` objects whose sections
sit in the original in a different order from the C build's. --sections lists those
sections in original order.
"""
import argparse, os, pathlib, re

ap = argparse.ArgumentParser()
ap.add_argument("image")
ap.add_argument("--sections", action="store_true")
a = ap.parse_args()
home = pathlib.Path(os.path.expanduser("~/fd-build"))
ex = home / f"exact-{a.image}" if (home / f"exact-{a.image}").exists() else None
for p in (home / f"exact-nb-{a.image}", home / f"exact-{a.image}"):
    if (p / "sections.tsv").exists():
        ex = p
        break
fw = home / ("fw-nb" if (home / "fw-nb").exists() else "fw")

placed = []
for l in open(ex / "sections.tsv"):
    addr, size, obj, sec = l.rstrip("\n").split("\t")[:4]
    placed.append((int(addr, 16), int(size), obj, sec))
placed.sort()

# C build order: input sections in map order, keyed by (object basename, section)
cpos = {}
sec_re = re.compile(r"^ (\.\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)$", re.M)
text = (fw / f"flippydrive-{a.image}.elf.map").read_text()
text = re.sub(r"^ (\.\S+)\n\s+", r" \1 ", text, flags=re.M)
for m in sec_re.finditer(text):
    src = m.group(4)
    am = re.match(r".+/(?:lib)?([^/]+)\.a\((.+)\)$", src)
    base = am.group(2) if am else os.path.basename(src)
    cpos.setdefault((base, m.group(1)), int(m.group(2), 16))

runs = []
for addr, size, obj, sec in placed:
    if runs and runs[-1][0] == obj:
        runs[-1][1].append((addr, size, sec))
    else:
        runs.append((obj, [(addr, size, sec)]))
last = -1
for obj, secs in runs:
    cp = [cpos.get((obj, s)) for _, _, s in secs]
    known = [c for c in cp if c is not None]
    flag = " "
    if known and min(known) < last:
        flag = "!"
    if known != sorted(known):
        flag += "~"
    if known:
        last = max(last, max(known))
    print(f"{flag:2} 0x{secs[0][0]:08x}-0x{secs[-1][0] + secs[-1][1]:08x} {len(secs):4} {obj}")
    if a.sections and "~" in flag:
        for (ad, sz, s), c in zip(secs, cp):
            print(f"       0x{ad:08x} {sz:6} {s}  (C build 0x{c or 0:08x})")
