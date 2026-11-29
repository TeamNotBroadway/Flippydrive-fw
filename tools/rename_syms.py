#!/usr/bin/env python3
"""Rename identifiers across source directories (whole words, .c/.h/.S).

    python3 tools/rename_syms.py DIR [DIR ...] -- OLD=NEW [OLD=NEW ...]

Refuses if a NEW name already occurs as a word in any file of DIRs. Prints the files changed.
"""
import pathlib, re, sys

i = sys.argv.index("--")
dirs, pairs = [pathlib.Path(d) for d in sys.argv[1:i]], [p.split("=") for p in sys.argv[i + 1:]]
files = [f for d in dirs for f in sorted(d.iterdir()) if f.suffix in (".c", ".h", ".S")]
texts = {f: f.read_text() for f in files}
clash = [(n, f.name) for _, n in pairs for f, t in texts.items() if re.search(rf"\b{re.escape(n)}\b", t)]
if clash:
    sys.exit(f"new names already used: {clash}")
for f, t in texts.items():
    new = t
    for o, n in pairs:
        new = re.sub(rf"\b{re.escape(o)}\b", n, new)
    if new != t:
        f.write_text(new, newline="\n")
        print(f)
