"""Unpack, repack, or construct a FlippyDrive FPK1 update.

    python fpkg.py PKG OUTDIR                   verify MD5s and unpack the entries
    python fpkg.py --pack PKG OUT [FILE ...]    replace entries in a template
    python fpkg.py --assemble OUT FILE ...      build 1.4.6 from ten named files

OUT must be a new file or an existing FPK1 package distinct from all inputs.

The little-endian FPK1 header has a version (major, minor, patch, zero),
an entry count and two arrays of 16 u32 offsets and padded lengths. Each
entry starts with a 512-byte FIM1 header followed by a payload padded to a
sector boundary. Only the unpadded payload contributes to the entry MD5.
"""
import argparse
import hashlib
from pathlib import Path
import struct

HDR = 0x200
MAX_ENTRIES = 16
RP2040, ESP32, GAMECUBE = 0xE48BFF56, 0x1C5F21B0, 0xA8A66268

# On-disk names, version, group, load address and type in package order.
# The encrypted entries are passed through as opaque files.
RELEASE_146 = (
    ("flippydrive-bootloader", "0.4.1", RP2040, 0x10000000, 0x000),
    ("flippydrive-main-ode", "0.4.1", RP2040, 0x10080000, 0x101),
    ("esp_bootldr", "0.2.0", ESP32, 0, 6),
    ("esp_parttab", "0.2.1", ESP32, 0xF000, 7),
    ("/stub.bin", "0.0.0", GAMECUBE, 0, 0xFF),
    ("/backup.dol", "0.0.0", GAMECUBE, 0, 0xFF),
    ("/remote.dol", "0.0.0", GAMECUBE, 0, 0xFF),
    ("/cubeboot.dol", "0.0.0", GAMECUBE, 0, 0xFF),
    ("/swiss-gc.dol", "0.0.0", GAMECUBE, 0, 0xFF),
    ("esp_ode", "0.2.2", ESP32, 0x60000, 9),
)


def filename(name):
    name = name.removeprefix("/")
    if not name or name.endswith((".", " ")) or any(c in name for c in "/\\:"):
        raise ValueError(f"invalid package filename {name!r}")
    return name if "." in name else name + ".bin"


def check_output(path, inputs):
    """Preflight a generated file before writing any part of an extraction."""
    if path.is_symlink():
        raise ValueError(f"refusing to write through a link: {path}")
    if path.exists():
        if not path.is_file() or path.stat().st_nlink > 1:
            raise ValueError(f"refusing to replace a hard link or special file: {path}")
        if any(path.samefile(source) for source in inputs):
            raise ValueError(f"output would overwrite an input: {path}")


def entries(d):
    if len(d) < HDR or d[:4] != b"FPK1":
        raise ValueError("invalid FPK1 header")
    n, = struct.unpack_from("<I", d, 8)
    if not 0 < n <= MAX_ENTRIES:
        raise ValueError(f"invalid entry count {n}")
    offsets = struct.unpack_from(f"<{n}I", d, 0x0C)
    sizes = struct.unpack_from(f"<{n}I", d, 0x4C)
    seen = set()
    end = HDR
    for offset, size in zip(offsets, sizes):
        if (offset < end or offset % HDR or size < HDR or size % HDR or
                offset + size > len(d)):
            raise ValueError(f"invalid entry extent at {offset:#x}")
        end = offset + size
        h = d[offset:offset + HDR]
        if h[:4] != b"FIM1":
            raise ValueError(f"invalid FIM1 header at {offset:#x}")
        length, = struct.unpack_from("<I", h, 0x10)
        name = filename(h[0x18:0x58].split(b"\0")[0].decode())
        if name.casefold() in seen or length > size - HDR:
            raise ValueError(f"duplicate name or invalid length for {name}")
        seen.add(name.casefold())
        p = d[offset + HDR:offset + HDR + length]
        if hashlib.md5(p).digest() != h[0x68:0x78]:
            raise ValueError(f"MD5 mismatch for {name}")
        yield name, h, p


def unpack(pkg, out):
    verified = []
    for name, h, p in entries(Path(pkg).read_bytes()):
        load, length, typ = struct.unpack_from("<3I", h, 0x0c)
        ver = h[0x58:0x68].split(b"\0")[0].decode()
        verified.append((name, ver, load, length, typ, p))
    out = Path(out)
    for name, *_ in verified:
        check_output(out / name, (pkg,))
    out.mkdir(parents=True, exist_ok=True)
    for name, ver, load, length, typ, p in verified:
        path = out / name
        if not path.exists() or path.read_bytes() != p:
            path.write_bytes(p)
        print(f"{name:28} {ver:6} type=0x{typ:03x} load=0x{load:08x} len=0x{length:06x} md5=ok")


def release_headers():
    head = bytearray(HDR)
    struct.pack_into("<4s4BI", head, 0, b"FPK1", 1, 4, 6, 0, len(RELEASE_146))
    items = []
    for name, ver, group, load, typ in RELEASE_146:
        h = bytearray(HDR)
        struct.pack_into("<4s4B4I64s16s", h, 0, b"FIM1", *map(int, ver.split(".")), 0,
                         group, load, 0, typ, name.encode(), ver.encode())
        items.append((filename(name), h, None))
    return head, items


def pack(pkg, out, files):
    if pkg is None:
        head, items = release_headers()
    else:
        data = Path(pkg).read_bytes()
        head, items = bytearray(data[:HDR]), list(entries(data))
    files = [Path(f) for f in files]
    repl = {f.name: f for f in files}
    if len(repl) != len(files):
        raise ValueError("duplicate input filenames")
    expected = {name for name, _, _ in items}
    if repl.keys() - expected:
        raise ValueError(f"unknown entries {sorted(repl.keys() - expected)}")
    if pkg is None and expected - repl.keys():
        raise ValueError(f"missing entries {sorted(expected - repl.keys())}")
    out = Path(out)
    check_output(out, files if pkg is None else [pkg, *files])
    # With --pack, a missing OUT would otherwise turn the first replacement
    # into the package destination and silently destroy it.
    if out.name.casefold() in {name.casefold() for name in expected}:
        raise ValueError(f"output has an entry filename: {out}. Specify a separate OUT package.")

    # A renamed input is not in the entry list. Only replace a previous
    # package, never an unrelated file parsed as OUT.
    if out.exists():
        with out.open("rb") as previous:
            if previous.read(4) != b"FPK1":
                raise ValueError(f"refusing to overwrite a non-package: {out}. Specify a separate OUT package.")

    body = bytearray()
    for k, (name, h, payload) in enumerate(items):
        if name in repl:
            payload = repl[name].read_bytes()
            h = bytearray(h)
            struct.pack_into("<I", h, 0x10, len(payload))
            h[0x68:0x78] = hashlib.md5(payload).digest()
        slot = bytes(h) + payload + bytes(-len(payload) % HDR)
        struct.pack_into("<I", head, 0x0C + 4 * k, HDR + len(body))
        struct.pack_into("<I", head, 0x4C + 4 * k, len(slot))
        body += slot
        choice = str(repl[name]) if pkg is None else "replaced" if name in repl else "original"
        print(f"{name:28} {choice} len=0x{len(payload):06x}")
    new = bytes(head + body)
    out.write_bytes(new)
    result = "" if pkg is None else f", {'identical to' if new == data else 'differs from'} {pkg}"
    print(f"{out}: {len(new):#x} bytes{result}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--pack", metavar="PKG", help="use entry headers from PKG")
    action.add_argument("--assemble", action="store_true", help="generate all headers from the 1.4.6 layout")
    parser.add_argument("paths", nargs="+")
    args = parser.parse_args()
    try:
        if args.pack or args.assemble:
            pack(args.pack, args.paths[0], args.paths[1:])
        elif len(args.paths) == 2:
            unpack(*args.paths)
        else:
            parser.error("expected PKG OUTDIR")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
