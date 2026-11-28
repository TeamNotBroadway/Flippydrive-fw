#!/usr/bin/env python3
"""Split one source file into translation units (a partition tusim.py reports as MATCH).

    python3 tools/splittu.py SRC.c PARTITION.json OUT1.c OUT2.c ...

Each output gets every #include, macro, declaration and helper of SRC in file order, then its
functions in partition order. A global data definition stays in the first output whose functions
name it (the first output if none does); the others get an extern declaration instead.
"""
import json, pathlib, re, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import regroup
from dp_setup import drop_attrs

src, part = pathlib.Path(sys.argv[1]), json.loads(pathlib.Path(sys.argv[2]).read_text())
outs = [pathlib.Path(p) for p in sys.argv[3:]]
assert len(outs) == len(part), "one output per TU"
its = regroup.items(src.read_text())
names = set(sum(part, []))
defs = {n: t for k, n, t in its if k == "func"}
missing = names - defs.keys()
assert not missing, missing


def strip_comments(t):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", t, flags=re.S).strip()


def data_def(t):
    """(extern declaration, [names]) if T defines global data, else None."""
    b = strip_comments(t)
    if not b.endswith(";") or re.match(r"(extern|typedef|static)\b", b):
        return None
    head = drop_attrs(re.split(r"=", b, maxsplit=1)[0].rstrip(";")).strip()
    fp = re.fullmatch(r"[^()]*\(\s*\*\s*(\w+)\s*(\[[^\]]*\])*\s*\)\s*\([^()]*\)", head, re.S)
    if fp:
        return "extern " + head + ";\n", [fp.group(1)]  # pointer to function, or array of them
    if "(" in head or not re.search(r"\w", head):
        return None
    if re.match(r"(struct|union|enum)\s+\w+\s*\{?$", head) or head.endswith("}"):
        return None  # type definition
    m = re.match(r"(.*?)(\b\w+\s*(\[[^\]]*\])*\s*(,\s*\w+\s*(\[[^\]]*\])*\s*)*)$", head, re.S)
    if not m:
        return None
    ids = re.findall(r"(\w+)\s*(?:\[[^\]]*\])*\s*(?:,|$)", m.group(2))
    return "extern " + head + ";\n", ids


bodies = ["".join(defs[n] for n in tu) for tu in part]
for i, out in enumerate(outs):
    text = []
    for k, n, t in its:
        if k == "func" and n in names:
            continue
        d = data_def(t) if k == "decl" else None
        if d:
            decl, ids = d
            owner = next((j for j, b in enumerate(bodies) if any(re.search(rf"\b{x}\b", b) for x in ids)), 0)
            if owner != i:
                lead = re.match(r"\s*", t).group(0)
                t = lead + decl
        text.append(t)
    out.write_text("".join(text).rstrip("\n") + "\n\n" + "\n".join(defs[n].strip("\n") + "\n" for n in part[i]),
                   newline="\n")
    print(out, len(part[i]), "functions")
