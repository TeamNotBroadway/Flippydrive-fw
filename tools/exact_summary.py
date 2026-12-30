#!/usr/bin/env python3
"""Per-component byte table of the RP2040 exact builds, as Markdown (run under WSL after
tools/check_all.sh).

    python3 tools/exact_summary.py

Reads ~/fd-build/exact-IMAGE/{sections,status,gaps}.tsv. Placed sections are bytes compiled
from this project's sources; gaps.tsv bytes are copied from the original image.
"""
import argparse
import os
import re
from pathlib import Path

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMAGES = {"bootloader": 0x40600, "main-ode": 0x1b800}
TINYUSB = {"usbd", "usbd_control", "dcd_rp2040", "rp2040_usb", "cdc_device", "vendor_device",
           "tusb_fifo", "tusb"}
ORDER = ["Application (decompiled)", "FatFs R0.15 (vendor-edited)", "esp-serial-flasher (fork-edited)",
         "pico-sdk 2.1.1", "TinyUSB (SDK 2.1.1)", "newlib / libgcc", "Embedded GameCube disc and data"]

# The address map also pins five library calls so a wrong relocation cannot
# silently move a callee. Those functions are accounted for as library code.
LIBRARY_ANCHORS = {"__aeabi_uidiv", "puts", "f_open", "f_read", "f_lseek"}
# No fallback ranges remain in either 1.4.6 image.
OPEN_RANGES = {}


def check_coverage(img, status, gaps):
    """Catch newly copied code even when cmp of the reconstructed file passes."""
    expected = {}
    for line in (Path(ROOT) / "syms" / f"{img}.src.tsv").read_text().splitlines():
        addr, name = line.split()[:2]
        if img != "bootloader" or name not in LIBRARY_ANCHORS:
            expected[name] = int(addr, 16)
    actual = {r[1]: int(r[0], 16) for r in status}
    if len(actual) != len(status) or actual != expected:
        missing = sorted(set(expected.items()) ^ set(actual.items()))
        raise SystemExit(f"{img} has missing, duplicate or misplaced functions: {missing}")
    allowed = OPEN_RANGES if img == "main-ode" else {}
    unmatched = {row[1] for row in status if row[2] != "C"}
    if unmatched - allowed.keys():
        raise SystemExit(f"{img} lost source matches for {sorted(unmatched - allowed.keys())}")
    used = dict.fromkeys(allowed, 0)
    previous_end = 0
    for addr, size in sorted(gaps):
        if size <= 0 or addr < previous_end:
            raise SystemExit(f"{img} overlapping or empty gap at {addr:#x}")
        previous_end = addr + size
        for name, (lo, hi, maximum) in allowed.items():
            if lo <= addr and addr + size <= hi:
                used[name] += size
                if used[name] > maximum or (name in actual and name not in unmatched):
                    raise SystemExit(f"{img} unexpected fallback for {name}")
                break
        else:
            raise SystemExit(f"{img} unexpected original bytes at {addr:#x} (length {size})")
    for name in unmatched:
        if not used[name]:
            raise SystemExit(f"{img} missing gaps for {name}")


def component(obj, app):
    o = obj.split("(")[-1].rstrip(")")
    base = re.sub(r"\.(c|S)\.o$", "", o)
    if "fatfs" in obj:
        return ORDER[1]
    if "esp_serial_flasher" in obj:
        return ORDER[2]
    if obj.startswith(("libg.a", "libc", "libm", "libgcc", "libnosys")) or "libc_a-" in obj:
        return ORDER[5]
    if base == "flash_blob":
        return ORDER[6]
    if base in TINYUSB:
        return ORDER[4]
    if base in app or base == "sysclk":  # Shared constructor in common/sysclk.c
        return ORDER[0]
    return ORDER[3]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail on source coverage regressions")
    args = parser.parse_args()
    home = os.path.expanduser("~/fd-build")
    out = ["Fallback counts only gaps supplied directly by the comparison linker. "
           "The rebuilt GameCube disc includes imported artwork and release-specific padding."]
    for img, size in IMAGES.items():
        d = f"{home}/exact-{img}"
        app = {os.path.splitext(f)[0] for f in os.listdir(os.path.join(ROOT, img)) if f.endswith(".c")}
        tot = {}
        for l in open(f"{d}/sections.tsv"):
            c = l.rstrip("\n").split("\t")
            if len(c) >= 3 and c[1].isdigit():
                k = component(c[2], app)
                tot[k] = tot.get(k, 0) + int(c[1])
        gaps = [(int(a, 16), int(n)) for a, n, *_ in
                (line.split("\t") for line in Path(d, "gaps.tsv").read_text().splitlines())]
        orig = sum(n for _, n in gaps)
        st = [line.split("\t") for line in Path(d, "status.tsv").read_text().splitlines()]
        if args.check:
            check_coverage(img, st, gaps)
        n_c = sum(1 for r in st if r[2] == "C")
        placed = sum(tot.values())
        out.append(f"\n**{img}** ({size:#x} bytes, {n_c} of {len(st)} tracked functions from source)\n")
        out.append("| Component | Bytes | Share of image |")
        out.append("|---|---:|---:|")
        for k in ORDER:
            if k in tot:
                out.append(f"| {k} | {tot[k]} | {100 * tot[k] / size:.1f}% |")
        rest = size - placed - orig
        out.append(f"| Strings, veneers, padding and fill | {rest} | {100 * rest / size:.1f}% |")
        out.append(f"| **Comparison linker fallback** | **{orig}** | **{100 * orig / size:.1f}%** |")
        names = [r[1] for r in st if r[2] != "C"]
        if names:
            out.append("\nThe exact build still uses original bytes for " +
                       ", ".join(f"`{n}`" for n in names) + ".")
    print("\n".join(out))


if __name__ == "__main__":
    main()
