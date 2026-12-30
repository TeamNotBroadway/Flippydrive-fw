#!/usr/bin/env python3
"""Compare the SDK's generated PIO headers with the two extracted 1.4.6 images.

    python3 tools/check_pio.py [--builddir ~/fd-build/fw]

Read the instruction pointers from the original descriptors. The wrap and
side-set settings live in the SM init code, outside those descriptors.
"""
import argparse
import re
import struct
from pathlib import Path

from rp_exact import BASE, Image, ROOT


# Program name, header, bootloader and main-ode descriptors, wrap target,
# wrap, and side-set (bit count, pindirs). Side-set is always mandatory.
PROGRAMS = [
    ("di",              "di",     0x20018eb0, 0x10093d2c, 0, 21, (1, False)),
    ("di_dir",          "di",     0x20018ee4, 0x10093d60, 1,  2, (4, True)),
    ("qspi_out_status", "qspi",   0x20018ef4, 0x10093d70, 0,  5, None),
    ("qspi_out",        "qspi",   0x20018f08, 0x10093d84, 1,  3, None),
    ("qspi_in",         "qspi",   0x20018f18, 0x10093d94, 1,  3, None),
    ("bypass",          "bypass", None,       0x10093cf8, 0,  7, None),
    ("ai",              "ai",     None,       0x10093d10, 3,  9, None),
]


def check(image, header, name, desc, target, wrap, sideset):
    def find(pattern):
        match = re.search(pattern, header, re.S)
        if not match:
            raise ValueError(f"missing generated definition for {name} ({pattern})")
        return match[1]

    def define(suffix):
        return int(find(rf"#define {name}_{suffix}\s+(\d+)"))

    addr, count, origin, version = struct.unpack("<IBbH", image.read(desc, 8))
    program = find(rf"\b{name}_program = \{{(.*?)\}};")
    fields = dict(re.findall(r"\.(\w+) = ([-\w]+)", program))
    if (fields.get("instructions") != name + "_program_instructions"
            or fields.get("length") != str(count) or fields.get("origin") != str(origin)
            or fields.get("pio_version") != name + "_pio_version" or define("pio_version") != version):
        raise ValueError(f"descriptor differs at 0x{desc:08x}")
    body = find(rf"\b{name}_program_instructions\[\] = \{{(.*?)\}};")
    words = [int(w, 16) for w in re.findall(r"^\s*(0x\w+),", body, re.M)]
    if len(words) != count or struct.pack(f"<{count}H", *words) != image.read(addr, 2 * count):
        raise ValueError(f"instructions differ at 0x{addr:08x}")
    config = find(rf"\b{name}_program_get_default_config\([^)]*\)\s*\{{(.*?)\}}")
    side = re.search(r"sm_config_set_sideset\(&c, (.*?)\);", config)
    expected = f"{sideset[0]}, false, {str(sideset[1]).lower()}" if sideset else None
    if ((define("wrap_target"), define("wrap")) != (target, wrap)
            or (side[1] if side else None) != expected):
        raise ValueError("wrap or side-set differs from the original SM configuration")
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--builddir", type=Path, default=Path.home() / "fd-build/fw")
    args = parser.parse_args()
    for image_name in ("bootloader", "main-ode"):
        image = Image(ROOT / f"original/extracted/flippydrive-{image_name}.bin", BASE[image_name])
        total = 0
        for name, file, boot, ode, target, wrap, sideset in PROGRAMS:
            desc = boot if image_name == "bootloader" else ode
            if desc is None:
                continue
            try:
                header = (args.builddir / image_name / f"{file}.pio.h").read_text()
                total += check(image, header, name, desc, target, wrap, sideset)
            except (OSError, ValueError, struct.error) as error:
                raise SystemExit(f"{image_name} {name}: {error}") from error
        print(f"{image_name}: {total} PIO instructions and all program settings match")


if __name__ == "__main__":
    main()
