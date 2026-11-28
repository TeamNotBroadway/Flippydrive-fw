#!/usr/bin/env python3
"""Check a TU partition for codegen as well as order (run under WSL after rp_exact.py).

    python3 tools/tucheck.py IMAGE SRC.c PARTITION.json

Runs tusim.py for the section order, then splits SRC.c with splittu.py and scores each
partition function from its own TU with fnscore.py at its original address (exact build's
status.tsv). Prints the functions that are not EXACT; shared inlining or cloning across a
boundary shows up here.
"""
import json, os, pathlib, re, subprocess, sys

TOOLS = pathlib.Path(__file__).resolve().parent
img, src, part = sys.argv[1], pathlib.Path(sys.argv[2]).resolve(), pathlib.Path(sys.argv[3]).resolve()
print(subprocess.run(["python3", str(TOOLS / "tusim.py"), img, str(src), str(part)],
                     capture_output=True, text=True).stdout, end="")
addr = {}
for l in open(os.path.expanduser(f"~/fd-build/exact-nb-{img}/status.tsv")):
    a, n = l.split("\t")[:2]
    addr[n] = a
tus = json.loads(part.read_text())
bad = 0
outs = [str(src.parent / f"_tucheck_{os.getpid()}_{i}.c") for i in range(len(tus))]
try:
    subprocess.run(["python3", str(TOOLS / "splittu.py"), str(src), str(part)] + outs,
                   check=True, capture_output=True)
    for f, tu in zip(outs, tus):
        for n in tu:
            if n not in addr:
                continue
            r = subprocess.run(["python3", str(TOOLS / "fnscore.py"), img, f, n, addr[n]],
                               capture_output=True, text=True)
            line = next((l for l in r.stdout.splitlines() if re.search(rf"\s{re.escape(n)}(\s|$)", l)),
                        None)
            if line is None:
                sys.exit(r.stderr[-1500:])
            if "EXACT" not in line:
                bad += 1
                print(" ", line.strip())
finally:
    for f in outs:
        if os.path.exists(f):
            os.unlink(f)
print(f"{bad} functions not EXACT")
