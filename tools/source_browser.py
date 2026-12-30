#!/usr/bin/env python3
"""Make a self-contained offline explorer for the matching 1.4.6 program links.

Run after source_index.py, with tools/env.sh sourced. Add --ghidra to embed
the separately verified Ghidra exports as a third view.
"""
import argparse
from bisect import bisect_left, bisect_right
from collections import defaultdict
import csv
from functools import lru_cache
import json
import os
from pathlib import Path
import re
import subprocess

import analyze_named as named
from source_index import OUT, PROGRAMS, ROOT, line_info


def listing(name, elf):
    """Use the architecture's decoder, retaining addresses and instruction operands."""
    arm = name in named.BASE
    tool = ("arm-none-eabi" if arm else "powerpc-eabi") + "-objdump"
    mode = "force-thumb" if arm else "gekko"
    output = subprocess.check_output(
        [tool, "-d", "-z", "-M", mode, "--no-show-raw-insn", elf], text=True, errors="replace")
    labels, instructions = set(), {}
    for line in output.splitlines():
        match = re.match(r"^\s*([0-9a-f]+)(:|\s+<)(.*)$", line)
        if not match:
            continue
        addr = int(match[1], 16)
        if match[2] == ":":
            instructions[addr] = match[3].strip().expandtabs(8)
        else:
            labels.add(addr)
    return sorted(labels), sorted(instructions), instructions


def source_allowed(path):
    """Accept resolved paths in the checkout or an explicitly selected export."""
    if path.is_relative_to(ROOT):
        return True
    return bool(os.environ.get("FD_UPSTREAM")) and any(
        path.is_relative_to(named.UPSTREAM_ROOT / project) for project in ("swiss-gc", "cubeboot"))


def read_source(filename):
    path = (ROOT / filename).resolve()
    if not source_allowed(path):
        raise ValueError(f"Source outside the checkout: {filename}")
    data = path.read_bytes()
    try:
        source = data.decode("utf-8")
    except UnicodeDecodeError:
        source = data.decode("latin1")  # The title database in Swiss uses Latin-1.
    source = source.replace("\r\n", "\n")
    if filename == "bootloader/boot.c":
        # Keep release line numbers when the checkout has optional diagnostic code.
        source = re.sub(r"(?ms)^#ifdef FD_ESP_EXTRACT\n.*?^#endif[^\n]*\n?",
                        lambda match: "\n" * match[0].count("\n"), source)
    return source


@lru_cache(None)
def local_path(path):
    """The SDK debug path belongs to the installed copy, not the snapshot."""
    path = Path(path).resolve()
    if os.environ.get("PICO_SDK_PATH"):
        sdk = Path(os.environ["PICO_SDK_PATH"]).resolve()
        if path.is_relative_to(sdk):
            return "build/source/pico-sdk/" + path.relative_to(sdk).as_posix()
    if source_allowed(path):
        return Path(os.path.relpath(path, ROOT)).as_posix()
    return None


def debug_lines(name, elf, owners):
    """Prefer the outermost frame with a line in the function's source file.

    Some GCC frames name a libc declaration outside the project. For example,
    the Swiss memmove loop has a second frame pointing at string.h.
    """
    tool = ("arm-none-eabi" if name in named.BASE else "powerpc-eabi") + "-addr2line"
    addresses = sorted(owners)
    locations = {}
    for start in range(0, len(addresses), 16384):
        frames = line_info(tool, elf, addresses[start:start + 16384], all_frames=True)
        for pc, stack in frames.items():
            for where in stack[::-2]:
                match = re.match(r"(.+):(\d+)", where)
                if match and int(match[2]) and local_path(match[1]) == owners[pc]:
                    locations[pc] = int(match[2])
                    break
    return locations


def pseudocode(image, maps, required):
    out = named.EXPORT / image
    for path, text in maps.items():
        if (out / path).read_text(encoding="utf-8") != text:
            raise ValueError(f"Stale Ghidra export for {image}. See docs/GHIDRA.md.")
    named.check_export(out, required)
    text = (out / "app.c").read_text(encoding="utf-8")
    return {int(addr, 16): body.strip() for addr, body in re.findall(
        r"(?ms)^// (0x[0-9a-f]+), \d+ bytes\s+(.*?)(?=^// 0x|\Z)", text)}


def assemble(with_ghidra):
    groups = defaultdict(list)
    with named.INDEX.open(encoding="utf-8") as src:
        for row in csv.DictReader(src, delimiter="\t"):
            groups[row["program"]].append(row)
    files, lengths, functions = {}, {}, []
    for name, (title, expected) in PROGRAMS.items():
        image, _, _, maps, required = named.prepare(name)
        if len(groups[name]) != expected or len(required) != expected:
            raise ValueError(f"Regenerate the source index for {name}")
        pseudo = pseudocode(image, maps, required) if with_ghidra else {}
        elf = named.paths(name)[2]
        _, _, _, sizes = named.elf32(elf.read_bytes(), name in named.BASE)
        labels, addresses, asm = listing(name, elf)
        intervals = []
        for row in groups[name]:
            addr, symbol, kind = int(row["address"], 16), row["function"], row["kind"]
            if required.get(addr) != symbol or addr not in asm:
                raise ValueError(f"{name}: missing instruction at {addr:#x} for {symbol}")
            filename, line = row["source"], int(row["line"] or 0)
            if filename not in files:
                files[filename] = read_source(filename)
                lengths[filename] = len(files[filename].rstrip("\n").split("\n"))
            if not 1 <= line <= lengths[filename]:
                raise ValueError(f"{name}: stale line for {symbol}")
            size = sizes.get((addr, symbol)) or sizes.get((addr, "__wrap_" + symbol))
            # Assembly routines may omit .size. In that case show one symbol
            # interval and explicitly label it as a listing, not a function size.
            limit = bisect_right(labels, addr)
            end = addr + size if size else labels[limit] if limit < len(labels) else addresses[-1] + 4
            block = addresses[bisect_left(addresses, addr):bisect_left(addresses, end)]
            intervals.append(([name, addr, symbol, kind, filename, line, end, bool(size)], block))

        owners = {pc: record[4] for record, block in intervals for pc in block
                  if not asm[pc].startswith(".")}
        locations = debug_lines(name, elf, owners)
        for record, block in intervals:
            addr, filename = record[1], record[4]
            numbers = [locations.get(pc, 0) for pc in block]
            if numbers[0] != record[5] or max(numbers) > lengths[filename]:
                raise ValueError(f"{name}: inconsistent source at {addr:#x}. Rebuild the source index.")
            disasm = "\n".join(f"{a:08x} {asm[a]}" for a in block)
            body = pseudo.get(addr, "")
            if body.startswith("// Matching upstream C from Swiss"):
                body = ""  # Already available in the matching source view.
            functions.append([*record, disasm, body, numbers])
        print(f"{title}: {expected} locations")
    return dict(programs={k: title for k, (title, _) in PROGRAMS.items()}, files=files, rows=functions)


def render(data):
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    payload = json.dumps(data, separators=(",", ":"), ensure_ascii=True).replace("<", "\\u003c")
    if template.count("__FIRMWARE_DATA__") != 1:
        raise ValueError("Missing data slot in the HTML template")
    return template.replace("__FIRMWARE_DATA__", payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ghidra", action="store_true", help="include verified pseudocode where available")
    parser.add_argument("--out", type=Path, default=OUT / "explorer.html")
    args = parser.parse_args()
    data = assemble(args.ghidra)
    html = render(data)
    args.out.write_bytes(html.encode())
    count = sum(sum(bool(n) for n in row[10]) for row in data["rows"])
    print(f"Linked {count} instruction addresses to source lines")
    print(f"Wrote {args.out} with {len(data['rows'])} locations in {len(data['files'])} source records")


if __name__ == "__main__":
    main()
