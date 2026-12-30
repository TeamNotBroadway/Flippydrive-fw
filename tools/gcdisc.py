"""Split the GameCube disc image embedded in the bootloader into its parts.

Usage: gcdisc.py BOOTLOADER.bin OUTDIR
       gcdisc.py --texture {payload,backup,remote}.dol {font,logo}.tpl
Writes disc.iso, boot.bin, bi2.bin, apploader.img (header + code + trailer), fst.bin,
main.dol, every FST file, and payload.dol: main.dol is a stub that gunzips a second DOL
(named updater.dol in the gzip header) and loads it. From payload.dol, font.tpl and logo.tpl,
the two textures gamecube/payload links. Also writes main.elf, payload.elf and
apploader.elf (tools/dol2elf.py) for Ghidra.
"""
import hashlib
import pathlib
import struct
import sys
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).parent))
from dol2elf import dol_sections, write_elf  # noqa: E402
from fpkg import check_output  # noqa: E402

DISC_OFF, LENGTH_OFF = 0x2d0, 0x25bd0   # file offsets in flippydrive-bootloader.bin
# The three linked programs have the same atlas followed by a different logo.
FONT = (0xf040, '9d90f387bb50ea312ee73d19043743f5aa190cbb9291998504444c0ec4d5da94')
LOGOS = {
    'payload': (0x5f40, 'b6d11241d813c8e0b2ef3cb32cf716d0cccc83ab9fd3c51f887ffef1a75bc63a'),
    'backup':  (0x6440, 'e9d27efb365e2d9affc7c20d3e396e5812750b2e1dafbea1791bebf72e774e9f'),
    'remote':  (0x6440, '34feffa7339656574110fb3592239a9acf4f1671145ba7edf625d8dfb88b32b3'),
}


def texture(dol, program, name):
    offset, = struct.unpack_from('>I', dol, 0x1c)  # first data section
    offset += 0x60
    if name == 'font.tpl':
        size, expected = FONT
    elif name == 'logo.tpl' and program in LOGOS:
        offset += FONT[0]
        size, expected = LOGOS[program]
    else:
        raise ValueError(f'unknown texture {program}/{name}')
    data = dol[offset:offset + size]
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError(f'unexpected artwork for {program}/{name}')
    return data


def main():
    if sys.argv[1] == '--texture':
        dol, output = map(pathlib.Path, sys.argv[2:])
        check_output(output, (dol,))
        output.write_bytes(texture(dol.read_bytes(), dol.stem, output.name))
        return
    img = pathlib.Path(sys.argv[1]).read_bytes()
    out = pathlib.Path(sys.argv[2])
    # The word after the aligned disc contains its unpadded size.
    if len(img) < LENGTH_OFF + 4:
        raise ValueError('missing embedded disc length')
    length, = struct.unpack_from('<I', img, LENGTH_OFF)
    if not 0x2460 <= length <= LENGTH_OFF - DISC_OFF:
        raise ValueError('invalid embedded disc length')
    d = img[DISC_OFF:DISC_OFF + length]
    if d[0x1c:0x20] != b'\xc2\x33\x9f\x3d':
        raise ValueError('no GameCube magic')

    def extent(offset, size):
        if offset + size > length:
            raise ValueError(f'invalid disc extent at {offset:#x} of size {size:#x}')
        return d[offset:offset + size]

    parts = {'disc.iso': d, 'boot.bin': d[:0x440], 'bi2.bin': d[0x440:0x2440]}
    _, entry, size, trailer = struct.unpack_from('>16sIII', d, 0x2440)
    parts['apploader.img'] = extent(0x2440, 0x20 + size + trailer)
    dol, fst, fst_size = struct.unpack_from('>III', d, 0x420)
    table = extent(fst, fst_size)
    parts['fst.bin'] = table
    header = extent(dol, 0x100)
    offs = struct.unpack_from('>7I11I', header)
    sizes = struct.unpack_from('>7I11I', header, 0x90)
    text = extent(dol, max(o + s for o, s in zip(offs, sizes) if s))
    parts['main.dol'] = text
    if fst_size < 12:
        raise ValueError('missing FST root')
    n = struct.unpack_from('>I', table, 8)[0]
    if not 1 <= n <= fst_size // 12:
        raise ValueError('invalid FST entry count')
    names = n * 12
    reserved = set(parts) | {'payload.dol', 'font.tpl', 'logo.tpl',
                             'main.elf', 'payload.elf', 'apploader.elf'}
    for i in range(1, n):
        flags_name, off, ln = struct.unpack_from('>III', table, i * 12)
        if flags_name >> 24 == 0:
            o = names + (flags_name & 0xffffff)
            end = table.find(b'\0', o)
            if end < 0:
                raise ValueError(f'invalid FST name at {o:#x}')
            name = table[o:end].decode()
            if (not name or name.casefold() in reserved or name in ('.', '..') or
                    any(c in name for c in '/\\:')):
                raise ValueError(f'invalid FST filename {name!r}')
            reserved.add(name.casefold())
            parts[name] = extent(off, ln)
    gz = text.index(b'\x1f\x8b\x08', offs[0])
    z = zlib.decompressobj(31)
    parts['payload.dol'] = z.decompress(text[gz:])
    if not z.eof:
        raise ValueError('truncated payload gzip stream')
    for name in ('font.tpl', 'logo.tpl'):
        parts[name] = texture(parts['payload.dol'], 'payload', name)
    for name in (*parts, 'main.elf', 'payload.elf', 'apploader.elf'):
        check_output(out / name, (sys.argv[1],))
    out.mkdir(parents=True, exist_ok=True)
    for name, data in parts.items():
        path = out / name
        if not path.exists() or path.read_bytes() != data:
            path.write_bytes(data)
        print(f'{name:16} {len(data):#8x}')
    for name in ('main', 'payload'):
        write_elf(out / f'{name}.elf', *dol_sections(parts[f'{name}.dol']))
    code = parts['apploader.img'][0x20:0x20 + size]
    write_elf(out / 'apploader.elf', [('.text0', 0x81200000, code, True)], (0x81200000 + size, 0), entry)
    print(f'apploader entry {entry:#x} size {size:#x} trailer {trailer:#x}')
    print(f'payload: gzip at main.dol offset {gz:#x}, {len(text) - len(z.unused_data) - gz:#x} bytes')


if __name__ == '__main__':
    main()
