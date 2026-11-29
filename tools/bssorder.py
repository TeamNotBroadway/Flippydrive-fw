#!/usr/bin/env python3
"""Which .bss names put the plain build's .bss in the original's order (run under WSL).

    python3 tools/bssorder.py IMAGE

The SDK linker script places .bss as SORT_BY_ALIGNMENT(SORT_BY_NAME(.bss*)): alignment
descending, then input-section name (.bss.<variable> with -fdata-sections). So the original's
order fixes each variable's name to an interval. Takes the original order from the exact build's
.bss symbols and the plain build's sections from its map, keeps the longest run of sections
already in the original's relative order, and for each other section prints its original
position and the names of the in-order sections on either side: its name (at the same
alignment) must sort between them, or its alignment differs from the original's.
"""
import bisect, os, re, subprocess, sys

img = sys.argv[1]
NM = "/mnt/c/Tools/arch-arm-none-eabi-14.2.0/bin/arm-none-eabi-nm"
EX = os.path.expanduser(f"~/fd-build/exact-nb-{img}/exact.elf")
MAP = os.path.expanduser(f"~/fd-build/fw-nb/flippydrive-{img}.elf.map")
ELF = os.path.expanduser(f"~/fd-build/fw-nb/{img}/flippydrive-{img}.elf")


def bss_syms(elf):
    out = {}
    for l in subprocess.run([NM, "-S", elf], capture_output=True, text=True).stdout.splitlines():
        p = l.split()
        if len(p) == 4 and p[2] in "Bb":
            out.setdefault(p[3], int(p[0], 16))
    return out


def map_bss(path):
    """[(section name, object, address, [symbols])] for .bss input sections, in map order."""
    secs, pend, cur = [], None, None
    for line in open(path, errors="replace"):
        m = re.match(r"^ (\.bss\S*|COMMON)(?:\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+))?\s*$", line)
        if m:
            pend = m.group(1)
            if m.group(2):
                cur = None
                if int(m.group(3), 16):
                    cur = [pend, os.path.basename(m.group(4)), int(m.group(2), 16), [], int(m.group(3), 16)]
                    secs.append(cur)
                pend = None
            continue
        m = re.match(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)\s*$", line)
        if m and pend:
            cur = None
            if int(m.group(2), 16):
                cur = [pend, os.path.basename(m.group(3)), int(m.group(1), 16), [], int(m.group(2), 16)]
                secs.append(cur)
            pend = None
            continue
        m = re.match(r"^\s+0x([0-9a-f]+)\s+(\S+)\s*$", line)
        if m and cur:
            cur[3].append(m.group(2))
            continue
        if line.strip() and not line.startswith(" "):
            cur = pend = None
    return secs


orig = bss_syms(EX)
secs = map_bss(MAP)
for n, a in bss_syms(ELF).items():  # statics are not named in the map: place them by address
    s = next((s for s in secs if s[2] <= a < s[2] + s[4]), None)
    if s and n not in s[3]:
        s[3].append(n)
for s in secs:
    del s[4]
secs = [s for s in secs if any(n in orig for n in s[3])]
for s in secs:
    s.append(min(orig[n] for n in s[3] if n in orig))  # original address of the section
by_plain = sorted(secs, key=lambda s: s[2])
by_orig = sorted(secs, key=lambda s: s[4])
rank = {id(s): i for i, s in enumerate(by_plain)}
seq = [rank[id(s)] for s in by_orig]

# longest increasing subsequence of plain ranks taken in original order
tails, tail_i, prev = [], [], [-1] * len(seq)
for i, r in enumerate(seq):
    k = bisect.bisect_left(tails, r)
    if k == len(tails):
        tails.append(r); tail_i.append(i)
    else:
        tails[k] = r; tail_i[k] = i
    prev[i] = tail_i[k - 1] if k else -1
keep, i = set(), tail_i[-1] if tail_i else -1
while i >= 0:
    keep.add(i); i = prev[i]

print(f"{img}: {len(by_orig)} .bss sections, {len(keep)} in the original's relative order, "
      f"{len(by_orig) - len(keep)} out of place\n")
print(f"{'orig addr':10} {'section (ours)':34} {'object':26} must sort between")
for i, s in enumerate(by_orig):
    if i in keep:
        continue
    lo = next((by_orig[j][0] for j in range(i - 1, -1, -1) if j in keep), "(start)")
    hi = next((by_orig[j][0] for j in range(i + 1, len(by_orig)) if j in keep), "(end)")
    print(f"0x{s[4]:08x} {s[0][:34]:34} {s[1][:26]:26} {lo}  ..  {hi}")
