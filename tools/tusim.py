#!/usr/bin/env python3
"""Try a split of one source file into translation units and compare the section order a stock
link would give with the original's (run under WSL after rp_exact.py and layout's inputs).

    python3 tools/tusim.py IMAGE SRC.c PARTITION.json

PARTITION is a list of function-name lists, one per TU in link order. Each TU is SRC.c with
the definitions of every other TU's functions removed (declarations kept). Prints, for each
output-section kind (.text, .time_critical), the predicted order and the original's for the
functions involved, and whether they agree.
"""
import json, os, pathlib, re, subprocess, sys, tempfile

TOOLS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import regroup

img, src, part = sys.argv[1], pathlib.Path(sys.argv[2]), json.loads(pathlib.Path(sys.argv[3]).read_text())
its = regroup.items(src.read_text())
names = set(sum(part, []))
pred = {"text": [], "time_critical": []}
for tu in part:
    # declarations and helpers in file order, then this TU's functions in the order listed
    defs = {n: t for k, n, t in its if k == "func"}
    text = "".join(t for k, n, t in its if not (k == "func" and n in names)) \
        + "".join(defs[n] for n in tu)
    tmp = src.parent / f"_tusim_{os.getpid()}.c"
    tmp.write_text(text)
    try:
        r = subprocess.run(["python3", str(TOOLS / "secorder.py"), img, str(tmp)], capture_output=True, text=True)
    finally:
        tmp.unlink()
    if r.returncode:
        sys.exit(r.stderr[-2000:] + r.stdout[-2000:])
    for l in r.stdout.splitlines():
        m = re.match(r"\s*\d+\s+\.(text(?:\.startup)?|time_critical)\.(\S+)$", l)
        if m:
            pred["time_critical" if m.group(1) == "time_critical" else "text"].append(m.group(2))
orig = {"text": [], "time_critical": []}
ex = pathlib.Path(os.path.expanduser(f"~/fd-build/exact-nb-{img}"))
rows = sorted((int(a, 16), s) for a, _, o, s in (l.rstrip("\n").split("\t")[:4] for l in open(ex / "sections.tsv")))
st = {}
for l in open(ex / "status.tsv"):
    a, n = l.split("\t")[:2]
    st[int(a, 16)] = n
allrows = sorted(set((a, s) for a, s in rows) | {(a, "?." + n) for a, n in st.items()})
for a, s in allrows:
    m = re.match(r"\.(text(?:\.startup)?|time_critical)\.(\S+)$", s)
    kind, n = (("time_critical" if m.group(1) == "time_critical" else "text"), m.group(2)) if m else \
        (("time_critical" if a >= 0x20000000 else "text"), s[2:]) if s.startswith("?.") else (None, None)
    if kind and (n in names or n.endswith(".constprop.0")) and n not in orig[kind]:
        orig[kind].append(n)
ok = True
for k in pred:
    p = [n for n in pred[k] if n in orig[k]]
    o = [n for n in orig[k] if n in pred[k]]
    same = p == o
    ok &= same
    print(f"{k}: {'same' if same else 'DIFFERS'}")
    if not same:
        i = next(i for i, (x, y) in enumerate(zip(p + [None] * 99, o + [None] * 99)) if x != y)
        print("  predicted:", " ".join(p[max(0, i - 2):i + 6]))
        print("  original: ", " ".join(o[max(0, i - 2):i + 6]))
print("MATCH" if ok else "no match")
