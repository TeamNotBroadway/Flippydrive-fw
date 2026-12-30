"""Compare every mapped application function against the 1.4.6 DOL."""
from pathlib import Path
import struct
import subprocess
import sys

from assets import original, TABLE, COUNT, DATA_BASE, DATA_OFFSET

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
from symmatch import dol_segments, elf_functions  # noqa: E402


def extract(segments, address, size):
    for base, data in segments:
        start = address - base
        if 0 <= start <= len(data) - size:
            return data[start:start + size]
    raise ValueError(f"unmapped address {address:#x}, size {size}")


def title_records(segments, table, count):
    records = []
    for crc, address in struct.iter_unpack(">II", extract(segments, table, 8 * count)):
        title = extract(segments, address, 256).split(b"\0", 1)[0]
        records.append((crc, title))
    return records


def verify(source, build, nm, release=False):
    image = original(source)
    src = dol_segments(image)
    rebuilt = (build / "backup.dol").read_bytes()
    dst = dol_segments(rebuilt)
    symbols = subprocess.check_output([nm, "-S", build / "backup.elf"], text=True)
    linked = {}
    for line in symbols.splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[1] in ("R", "D"):
            addr, _, name = fields
            linked[name] = int(addr, 16), 0
        elif len(fields) == 4:
            addr, size, _, name = fields
            linked[name] = int(addr, 16), int(size, 16)

    count, = struct.unpack_from(">I", image, DATA_OFFSET + COUNT - DATA_BASE)
    rebuilt_count, = struct.unpack(">I", extract(dst, linked["title_count"][0], 4))
    if (rebuilt_count != count or linked["titles"][1] != 8 * count or
            title_records(src, TABLE, count) != title_records(dst, linked["titles"][0], count)):
        raise ValueError("CRC/title database mismatch")
    for name, addr, size in (("font_tpl", 0x8002bca0, 0xf040), ("logo_tpl", 0x8003ace0, 0x6440)):
        if extract(src, addr, size) != extract(dst, linked[name][0], size):
            raise ValueError(f"{name} mismatch")
    print(f"Two TPLs and all {count} CRC/title pairs verified in rebuilt DOL")

    entries = (HERE / "symbols.tsv").read_text().splitlines()
    objects = {}
    exact, matched, total_bytes, matched_bytes = 0, 0, 0, 0
    expected = 0x80005348
    print("Original    Function                Bytes   Rebuilt  Comparison")
    for row in entries:
        address, name, size, obj = row.split()
        address, size = int(address, 16), int(size)
        if address != expected:
            raise ValueError(f"non-contiguous map at {address:#x}")
        expected += size
        if obj not in objects:
            objects[obj] = {fn: (code, mask) for fn, code, mask
                            in elf_functions((build / obj).read_bytes())}
        code, mask = objects[obj][name]
        built_addr, built_size = linked[name]
        if release and address != built_addr:
            raise ValueError(f"{name} moved from {address:#x} to {built_addr:#x}")
        old = extract(src, address, size)
        new = extract(dst, built_addr, built_size)
        if len(code) != built_size:
            raise ValueError(f"{name} size differs between object and ELF")
        if any(a != b and keep for a, b, keep in zip(new, code, mask)):
            raise ValueError(f"{name} linked body differs from object outside relocations")
        total_bytes += size
        if old == new:
            exact += 1
            status = "identical"
        elif size == built_size and all(a == b or not keep
                                       for a, b, keep in zip(old, code, mask)):
            status = "relocations masked"
        else:
            status = "different"
        if status != "different":
            matched += 1
            matched_bytes += size
        print(f"{address:#010x}  {name:22} {size:5}   {built_size:7}  {status}")

    if expected != 0x80007b90:
        raise ValueError("incomplete application map")
    print(f"{matched}/{len(entries)} functions ({matched_bytes}/{total_bytes} text bytes) "
          f"match allowing for relocations, including {exact} byte-identical linked bodies")
    if release and rebuilt != image:
        first = next((i for i, (a, b) in enumerate(zip(image, rebuilt)) if a != b),
                     min(len(image), len(rebuilt)))
        raise SystemExit(f"backup.dol differs at file offset {first:#x}")
    if matched != len(entries) or exact < (len(entries) if release else 6):
        raise SystemExit("match count regressed")


if __name__ == "__main__":
    verify(sys.argv[1], Path(sys.argv[2]), sys.argv[3], "--release" in sys.argv[4:])
