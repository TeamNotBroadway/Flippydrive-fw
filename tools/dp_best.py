#!/usr/bin/env python3
"""Best decomp-permuter output per function: python3 tools/dp_best.py [FUNC ...]

Prints FUNC, base score, best score and the output directory (permute_out/dp/FUNC/output-S-N).
"""
import pathlib, re, subprocess, sys

DP = pathlib.Path(__file__).resolve().parent.parent / "permute_out/dp"
for d in sorted(DP.iterdir()) if len(sys.argv) < 2 else [DP / f for f in sys.argv[1:]]:
    if not (d / "settings.toml").exists():
        continue
    outs = sorted((int(m.group(1)), int(m.group(2)), p) for p in d.glob("output-*")
                  if (m := re.match(r"output-(\d+)-(\d+)$", p.name)))
    base = (d / "base.score").read_text().strip() if (d / "base.score").exists() else "?"
    best = f"{outs[0][0]} {outs[0][2].name}" if outs else "-"
    print(f"{d.name:24} base {base:>6}  best {best}")
