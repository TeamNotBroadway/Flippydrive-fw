#!/usr/bin/env python3
"""Map 1.4.6 entry addresses back to the source lines in the ordinary build.

Run after building the unmodified release with tools/env.sh sourced.
No Ghidra installation, reference image, or original package is needed.
"""
import argparse
from collections import defaultdict
from functools import lru_cache
import os
from pathlib import Path
import re
import subprocess

from analyze_named import (BASE, ROOT, UPSTREAM, UPSTREAM_ROOT, application_symbols,
                           elf32, paths, release_image)
from exact_summary import LIBRARY_ANCHORS

OUT = ROOT / "build/source"
SDK_FILES = {
    "__aeabi_uidiv": "src/rp2_common/pico_divider/divider_hardware.S",
    "puts": "src/rp2_common/pico_stdio/stdio.c",
}
PROGRAMS = {
    "bootloader": ("RP2040 bootloader", 73),
    "main-ode": ("RP2040 main-ODE", 95),
    "apploader": ("GameCube apploader", 31),
    "main": ("GameCube disc loader", 43),
    "payload": ("GameCube boot menu", 55),
    "stub-bin": ("GameCube return stub", 33),
    "backup": ("GameCube backup", 28),
    "remote": ("GameCube remote", 14),
    "cubeboot": ("Cubeboot loader", UPSTREAM["cubeboot"]),
    "cubeboot-inner": ("Cubeboot menu", UPSTREAM["cubeboot-inner"]),
    "swiss-gc": ("Swiss loader", UPSTREAM["swiss-gc"]),
    "swiss-inner": ("Swiss application", UPSTREAM["swiss-inner"]),
}


def line_info(tool, elf, addresses, *, all_frames=False):
    """By default use the outermost DWARF frame for the function index."""
    rows = {}
    # Read addresses from stdin so a long disassembly fits within ARG_MAX.
    output = subprocess.check_output(
        [tool, "-afi", "-e", elf], input="".join(f"{pc:x}\n" for pc in addresses), text=True)
    for line in output.splitlines():
        if re.fullmatch("0x[0-9a-fA-F]+", line):
            frame = rows[int(line, 16)] = []
        else:
            frame.append(line)
    if all_frames:
        return rows
    return {addr: values[-2:] for addr, values in rows.items()}


@lru_cache(None)
def source_file(path):
    file = Path(path).resolve()
    return file, len(file.read_bytes().splitlines())


def location(name, symbol, frame):
    func, where = frame
    # GCC can emit several specialized clones with a common DWARF name.
    clone = name in UPSTREAM and re.fullmatch(re.escape(func) + r"\.(?:(?:part|isra|constprop)\.)?\d+", symbol)
    if func not in (symbol, "__wrap_" + symbol) and not clone:
        raise ValueError(f"{name}: {symbol} resolves to {func} at {where}")
    match = re.match(r"(.+):(\d+)", where)
    if not match or not int(match[2]):
        raise ValueError(f"{name}: missing line information for {symbol}. Rebuild with -g.")
    file, count = source_file(match[1])
    number = int(match[2])
    if number > count:
        raise ValueError(f"{name}: missing source at {where}. Rebuild in this checkout.")
    if name == "bootloader" and symbol in SDK_FILES:
        relative = SDK_FILES[symbol]
        if file != (Path(os.environ["PICO_SDK_PATH"]) / relative).resolve():
            raise ValueError(f"{symbol}: unexpected SDK path {file}. Check PICO_SDK_PATH.")
        return "Pico SDK", "build/source/pico-sdk/" + relative, number
    if name in UPSTREAM:
        if not file.is_relative_to(UPSTREAM_ROOT):
            raise ValueError(f"{name}: unexpected upstream path {file}")
        rel = Path(os.path.relpath(file, ROOT)).as_posix()
    else:
        rel = file.relative_to(ROOT).as_posix()
    if name == "bootloader" and symbol in LIBRARY_ANCHORS:
        return "FatFs", rel, number
    if name == "swiss-inner" and "/source/patches/" in rel and file.suffix.lower() == ".s":
        return "assembly fragment", rel, number
    return "assembly" if file.suffix.lower() == ".s" else "C", rel, number


def program(name, expected):
    arm = name in BASE
    elf = paths(name)[2]
    _, _, symbols, _ = elf32(elf.read_bytes(), arm)
    code = defaultdict(set)
    for addr, sym, kind in symbols:
        if kind == "code":
            code[addr].add(sym)
    tool = ("arm-none-eabi" if arm else "powerpc-eabi") + "-addr2line"
    if name in UPSTREAM:
        release_image(name)
        # Separate the upstream project's translation units from linked SDK code.
        frames = line_info(tool, elf, code)
        prefix = UPSTREAM_ROOT.as_posix() + "/"
        required = {a: min(code[a]) for a, (_, where) in frames.items() if where.startswith(prefix)}
    else:
        required = application_symbols(name, code)
        frames = line_info(tool, elf, required)
    if len(required) != expected:
        raise ValueError(f"{name}: expected {expected} entries, have {len(required)}")
    for addr, sym in sorted(required.items()):
        if not {sym, "__wrap_" + sym}.intersection(code[addr]):
            raise ValueError(f"{name}: missing {sym} at {addr:#x} in {elf}")
        kind, filename, line = location(name, sym, frames[addr])
        yield f"{addr:#010x}", sym, kind, filename, line


def render():
    rows = ["program\taddress\tfunction\tkind\tsource\tline"]
    md = ["# FlippyDrive 1.4.6 source index", "",
          "Look up an execution address in the matching program. The two RP2040 images",
          "and several GameCube programs reuse addresses. Links point to the first",
          "compiled instruction's source line, which can be inside a function or macro.",
          "Names are reconstructed. A shared function can appear in several programs.", "",
          "Generated by [source_index.py](../../tools/source_index.py) from the ordinary",
          "ELFs. It includes five bootloader library anchors and matching C for the disc",
          "loader's `memset`. The two SDK files are local snapshots of the build inputs.", "",
          "The two compressed programs each have a loader and an inner application.",
          "Swiss enters at `0x802545e0` and switches to physical addresses after `rfi`.",
          "Its loader symbols use those low addresses. The Swiss application also",
          "includes 48 assembly fragments stored in its text section.", ""]
    for title, count in PROGRAMS.values():
        anchor = title.lower().replace(" ", "-")
        md.append(f"- [{title}](#{anchor}) ({count})")
    linked = 0
    for name, (title, count) in PROGRAMS.items():
        md.extend(["", f"## {title}", "", "| Address | Symbol | Kind | Source |", "|---|---|---|---|"])
        for addr, sym, kind, filename, line in program(name, count):
            rows.append("\t".join((name, addr, sym, kind, filename, str(line))))
            link = f"[`{filename}:{line}`](../../{filename}#L{line})"
            linked += 1
            md.append(f"| `{addr}` | `{sym}` | {kind} | {link} |")
    outputs = {"functions.tsv": ("\n".join(rows) + "\n").encode(),
               "index.md": ("\n".join(md) + "\n").encode()}
    # Preserve the original license alongside the two read-only references.
    sdk = Path(os.environ["PICO_SDK_PATH"])
    for rel in ("LICENSE.TXT", *SDK_FILES.values()):
        outputs["pico-sdk/" + rel] = (sdk / rel).read_bytes()
    return len(rows) - 1, linked, outputs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail if the existing index is stale")
    args = parser.parse_args()
    total, linked, outputs = render()
    for filename, data in outputs.items():
        path = OUT / filename
        if args.check:
            if not path.is_file() or path.read_bytes() != data:
                raise SystemExit(f"Regenerate {path} with tools/source_index.py")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
    print(f"Source index: {total} entries across {len(PROGRAMS)} programs, {linked} local lines")


if __name__ == "__main__":
    main()
