"""Decode the backup utility's CRC/title records from 1.4.6."""
import hashlib
from pathlib import Path
import struct
import sys

SHA256 = "5c7466427960884e9ec820fafa837e77530c7e5fda86f0687d8391e886cb8c00"
DATA_BASE = 0x8002BC40
DATA_OFFSET = 0x28C40
TITLES = 0x80041120
TABLE = 0x80049DA8
COUNT = 0x800592DC


def original(path):
    image = Path(path).read_bytes()
    if hashlib.sha256(image).hexdigest() != SHA256:
        raise ValueError("expected FlippyDrive 1.4.6 backup.dol")
    return image


def quote(s):
    # Preserve the original single-byte encoding, including accented titles.
    return '"' + "".join(chr(c) if 32 <= c < 127 and c not in b'"\\?' else
                         "\\%03o" % c for c in s) + '"'


def extract(image, output):
    def at(addr):
        return addr - DATA_BASE + DATA_OFFSET

    count, = struct.unpack_from(">I", image, at(COUNT))
    rows = []
    for i in range(count):
        crc, ptr = struct.unpack_from(">II", image, at(TABLE) + 8 * i)
        if not TITLES <= ptr < 0x800495CC:
            raise ValueError(f"bad title pointer in row {i}")
        title = image[at(ptr):image.index(b"\0", at(ptr), at(0x800495CC))]
        rows.append(f"    {{ 0x{crc:08x}, {quote(title)} }},\n")
    (output / "titles.inc").write_text("".join(rows), encoding="ascii")


if __name__ == "__main__":
    extract(original(sys.argv[1]), Path(sys.argv[2]))
