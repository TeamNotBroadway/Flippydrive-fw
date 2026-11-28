#!/usr/bin/env python3
"""Section order of one source file as the C build compiles it (run under WSL).

    python3 tools/secorder.py IMAGE SRC.c

The linker keeps an object's input sections in this order, so it is the order a stock link
gives the file's functions and data within each output section.
"""
import os, re, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import permute as P
import equiv as E

img, src = sys.argv[1:3]
with tempfile.TemporaryDirectory() as td:
    o = os.path.join(td, "f.o")
    r = subprocess.run(f"{P.CC} -I{os.path.dirname(os.path.abspath(src))} {P.build_flags(img, src)} -c {src} -o {o}",
                       shell=True, capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stderr[-3000:])
    h = subprocess.run([E.OBJDUMP, "-h", o], capture_output=True, text=True, env=E.ENV).stdout
for m in re.finditer(r"^\s*\d+\s+(\S+)\s+([0-9a-f]+)", h, re.M):
    name, size = m.group(1), int(m.group(2), 16)
    if size and not name.startswith((".debug", ".comment", ".ARM.attributes")):
        print(f"{size:6} {name}")
