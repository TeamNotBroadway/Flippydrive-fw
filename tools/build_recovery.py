"""Reconstruct the original 1.4.6 recovery UF2 using only a verified update.

The input can be the result of build_from_source.sh. No recovery template,
host FAT tools, device or system clock are involved. The UF2 is sparse.
"""
import argparse
from hashlib import sha256
from pathlib import Path
from struct import pack, pack_into, unpack_from

UPDATE_SHA256 = "867a7fd81bfa4fff42676a5d8c7f411a24e8ec7f1fcd976f410783aef1af0b1b"
RECOVERY_SHA256 = "8c8fba535717b8f5dd3e104b51866e0bf7fd3f9e82488bfcb1ff23114266bf3d"
SECTOR = 4096                 # One FAT12 cluster or one manifest slot
PAGE = 256                    # UF2 data bytes per block
LABEL = b"FLIPPYDRIVE"
STAMP = (5 << 11) | (7 << 5) | (48 // 2)
DATE = ((2025 - 1980) << 9) | (6 << 5) | 6


def boot_sector():
    """Reconstruct the FAT12 BIOS parameter block and non-bootable DOS record."""
    sector = bytearray(SECTOR)
    pack_into("<3s8sHBHBHHBHHHII", sector, 0, b"\xeb\x3c\x90", b"mkfs.fat",
              SECTOR, 1, 1, 1, 512, 0xD00, 0xF8, 2, 16, 2, 0, 0)
    pack_into("<BBBI11s8s", sector, 36, 0x80, 0, 0x29, 0x7A587F28, LABEL, b"FAT12   ")
    # The formatter's x86 message loop is part of the volume header. Neither
    # the RP2040 nor GameCube executes it. SI points at the message at 7c5b.
    message_loop = (
        b"\x0e\x1f\xbe\x5b\x7c"          # push cs / pop ds / mov si,7c5b
        b"\xac\x22\xc0\x74\x0b"          # lodsb / and al,al / jz end
        b"\x56\xb4\x0e\xbb\x07\x00"     # push si / mov ah,0e / mov bx,7
        b"\xcd\x10\x5e\xeb\xf0"          # int 10 / pop si / jmp lodsb
        b"\x32\xe4\xcd\x16\xcd\x19\xeb\xfe"  # wait for key, reboot, hang
    )
    message = b"Excuuuuuuuuuse me princess\r\nYour boot disk is in another castle\r\n\0"
    sector[62:91] = message_loop
    sector[91:91 + len(message)] = message
    sector[510:512] = b"\x55\xaa"
    return sector


def directory_entry(short, attr, cluster=0, length=0, *, lower=False, long=None):
    """Build a FAT short entry with an optional single VFAT long-name slot."""
    if len(short) != 11:
        raise ValueError("expected an 11-byte FAT short name")
    entry = pack("<11sBBB7HI", short, attr, 8 if lower else 0, 0,
                 STAMP, DATE, DATE, 0, STAMP, DATE, cluster, length)
    if long is None:
        return entry
    units = (long + "\0").encode("utf-16le")
    if len(units) > 26:
        raise ValueError("release long names must fit in one VFAT slot")
    units = units.ljust(26, b"\xff")
    check = 0
    for c in short:
        check = (((check & 1) << 7) + (check >> 1) + c) & 255
    return pack("<B10sBBB12sH4s", 0x41, units[:10], 0x0F, 0, check,
                units[10:22], 0, units[22:]) + entry


def filesystem_header(length):
    """Emit the nine sectors preceding /bootloader/update.fpkg."""
    count = (length + SECTOR - 1) // SECTOR
    if not 1 <= count <= 0xD00 - 9:
        raise ValueError("update does not fit the release FAT12 layout")
    # Clusters 0 and 1 are reserved. Each directory takes one cluster.
    # The update occupies a single consecutive chain starting at cluster 4.
    links = [0xFF8, 0xFFF, 0xFFF, 0xFFF, *range(5, 4 + count), 0xFFF]
    fat = bytearray(2 * SECTOR)
    for i, value in enumerate(links):
        offset = 3 * i // 2
        bits = value << (4 * (i & 1))
        fat[offset] |= bits & 0xFF
        fat[offset + 1] |= bits >> 8

    root = (directory_entry(LABEL, 0x08)
            + directory_entry(b"BOOTLO~1   ", 0x10, 2, long="bootloader")
            + directory_entry(b"FACTORY    ", 0x20, lower=True)
            + directory_entry(b"FORCEU~1   ", 0x20, long="forceupdate"))
    boot = (directory_entry(b".          ", 0x10, 2)
            + directory_entry(b"..         ", 0x10)
            + directory_entry(b"CONFIGS    ", 0x10, 3, lower=True)
            + directory_entry(b"UPDATE~1FPK", 0x20, 4, length, long="update.fpkg"))
    configs = (directory_entry(b".          ", 0x10, 3)
               + directory_entry(b"..         ", 0x10, 2))
    return (boot_sector() + fat + root.ljust(4 * SECTOR, b"\0")
            + boot.ljust(SECTOR, b"\0") + configs.ljust(SECTOR, b"\0"))


def manifest(update):
    """Build the installed-image list. Only the first four FIM1 headers appear."""
    block = bytearray(11 * SECTOR)
    pack_into("<4sII", block, 0, b"FPK1", 0, 4)
    for i, slot in enumerate((1, 2, 7, 8)):
        offset, = unpack_from("<I", update, 12 + 4 * i)
        size, = unpack_from("<I", update, 76 + 4 * i)
        pack_into("<I", block, 12 + 4 * i, offset)
        pack_into("<I", block, 76 + 4 * i, size)
        block[slot * SECTOR:slot * SECTOR + 512] = update[offset:offset + 512]
    return block


def encode_uf2(segments):
    """Pad each flash region out to a sector, counting blocks across gaps."""
    total = sum((len(data) + SECTOR - 1) // SECTOR for _, data in segments) * (SECTOR // PAGE)
    image = bytearray()
    for address, data in segments:
        if address % SECTOR or len(data) % PAGE:
            raise ValueError("unaligned release segment")
        for off in range(0, len(data) + (-len(data) % SECTOR), PAGE):
            image += pack("<8I", 0x0A324655, 0x9E5D5157, 0x2000,
                          address + off, PAGE, len(image) // 512, total, 0xE48BFF56)
            # Alignment blocks use erased bytes even in the 220-byte UF2
            # reserved field. Normal blocks leave that field zero-filled.
            if off < len(data):
                image += data[off:off + PAGE] + bytes(220)
            else:
                image += b"\xff" * 476
            image += pack("<I", 0x0AB16F30)
    return image


def build(update):
    if sha256(update).hexdigest() != UPDATE_SHA256:
        raise ValueError("expected the exact 1.4.6 update.fpkg")

    def firmware(index):
        offset, = unpack_from("<I", update, 12 + 4 * index)
        length, = unpack_from("<I", update, offset + 16)
        return update[offset + 512:offset + 512 + length]

    # All three stored regions omit exactly one trailing zero-filled
    # 512-byte record. The update directory entry retains the full size.
    # A general rstrip would remove real bytes at the ends of these pages.
    boot, main = firmware(0), firmware(1)
    image = encode_uf2((
        (0x10000000, boot[:-512]),
        (0x10075000, manifest(update) + main[:-512]),
        (0x10300000, filesystem_header(len(update)) + update[:-512]),
    ))
    if sha256(image).hexdigest() != RECOVERY_SHA256:
        raise ValueError("constructed UF2 does not match the 1.4.6 release")
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("update", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        if (args.update.resolve() == args.output.resolve()
                or (args.output.exists() and args.output.samefile(args.update))):
            raise ValueError("input and output must be different files")
        image = build(args.update.read_bytes())
        args.output.write_bytes(image)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(f"{RECOVERY_SHA256}  {args.output} ({len(image)} bytes)")


if __name__ == "__main__":
    main()
