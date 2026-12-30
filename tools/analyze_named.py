"""Analyze release 1.4.6 using symbols from the matching builds. See docs/GHIDRA.md."""
import argparse
from collections import defaultdict
from hashlib import sha256
import lzma
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent))
from dol2elf import dol_sections, write_elf  # noqa: E402
from rp_exact import VENEER, bl_target  # noqa: E402
from symmatch import segments  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / 'ghidra/named'
EXPORT = ROOT / 'decomp/named'
NAME = 'flippydrive-named'
BASE = {'bootloader': 0x10000000, 'main-ode': 0x10080000}
IPC_START, IPC_END = 0x2000178c, 0x200035e4
# Pin the ordinary build products, including the decompressed payload.
RELEASE = {
    'bootloader': 'fe5e50476db8ed0efd653b67fe064031da2e44882d64e948d769c93c0a64bf7e',
    'main-ode': 'cadba95956d8df7a247e3d872714ebda83ff6911c0a46108f759e14ec7be7f34',
    'apploader': 'f9c16679e7e2d65b7d88409624db8e9fff7960578577aec5ceb5b5dbad319f6b',
    'main': '1b787f13a7dd552b3c223517b9d29aa3f9e09c206a94bb30f4f7450b08dc4c49',
    'payload': 'b855c27e891209c93c82d1f9794062dffe5d52ee6ec4b78da17ffe71413d76a4',
    'backup': '5c7466427960884e9ec820fafa837e77530c7e5fda86f0687d8391e886cb8c00',
    'remote': '4d40eb8e48cecdda8b777533fa23e2f660012402842c28f4ce6155153674d97f',
    'stub-bin': 'e966e0abc6ddad4670bbcec5377b8ee4028887f94805a0ba0395df952b6a16e2',
    'cubeboot': '27cc2e75596232120bd981f7306a5338c076caef312f8275d54aa6cf67c1c913',
    'cubeboot-inner': '334bb5a144e73a8464bd0657edb8f467d5855f2cc8a649fbf9cc2591f486d097',
    'swiss-gc': '75677ed738e938f21f841a368c77e977da68b767faf60e9bf590c3664f46c86c',
    'swiss-inner': 'a3ef7eb1af894da32b8258992fce751abc29e655f8f897546bc484c51ebe7f0f',
}
UPSTREAM = {'cubeboot': 42, 'cubeboot-inner': 32, 'swiss-gc': 20, 'swiss-inner': 823}
UPSTREAM_ROOT = Path(os.environ.get('FD_UPSTREAM') or ROOT / 'build/source/upstream').resolve()
INDEX = ROOT / 'build/source/functions.tsv'


def paths(name):
    build = ROOT / 'build'
    src = build / 'source/gamecube'
    if name in BASE:
        base = build / f'source/{name}/flippydrive-{name}'
        return name, base.with_suffix('.bin'), base.with_suffix('.elf')
    if name in ('backup', 'remote'):
        return f'gc-{name}', build / name / f'{name}.dol', build / name / f'{name}.elf'
    if name == 'stub-bin':
        return 'gc-stub-bin', src / 'stub.bin', src / 'stub.elf'
    ext = 'img' if name == 'apploader' else 'dol'
    return f'gc-{name}', src / f'{name}.{ext}', src / f'{name}.elf'


def release_image(name):
    """Verify both compressed containers and the executables built inside them."""
    source = paths(name)[1]
    raw = source.read_bytes()
    if sha256(raw).hexdigest() != RELEASE[name]:
        raise ValueError(f'{source} is not the 1.4.6 release input')
    if name == 'cubeboot-inner':
        # The entry stub carries the complete DOL as a gzip member.
        if zlib.decompress(release_image('cubeboot')[0x16c0:], 31) != raw:
            raise ValueError('cubeboot: embedded DOL differs from inner link')
    if name == 'swiss-inner':
        # objcopy -O binary emits the two contiguous sections without the DOL header.
        xz = lzma.LZMADecompressor()
        if xz.decompress(release_image('swiss-gc')[0x3700:]) != raw[0x100:] or not xz.eof:
            raise ValueError('Swiss: embedded executable differs from inner link')
    return raw


def elf32(elf, arm):
    """Read the load map and typed symbols of a linked ELF32, retaining section flags."""
    order = '<' if arm else '>'
    if (elf[:5] != b'\x7fELF\x01' or elf[5] != (1 if arm else 2) or
            struct.unpack_from(order + 'HH', elf, 16) != (2, 40 if arm else 20)):
        raise ValueError('expected a linked ARM little-endian or PowerPC big-endian ELF32')
    entry, phoff, shoff = struct.unpack_from(order + 'III', elf, 24)
    phsize, phnum, shsize, shnum = struct.unpack_from(order + '4H', elf, 42)
    loads = []
    for i in range(phnum):
        kind, off, vma, lma, size = struct.unpack_from(order + '5I', elf, phoff + i * phsize)
        if kind == 1 and size:
            loads.append((vma, lma, elf[off:off + size]))
    sections = [struct.unpack_from(order + '10I', elf, shoff + i * shsize) for i in range(shnum)]
    symbols, sizes = [], {}
    for s in sections:
        if s[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[s[6]][4]
        for pos in range(s[4], s[4] + s[5], s[9]):
            key, addr, size, info, _, index = struct.unpack_from(order + 'IIIBBH', elf, pos)
            typ, bind = info & 15, info >> 4
            if not key or typ not in (0, 1, 2) or not index:
                continue
            text = elf[strings + key:elf.index(b'\0', strings + key)].decode()
            if text.startswith(('$', '.L', '__gap')):
                continue
            if arm and typ == 2:
                addr &= ~1  # Thumb function pointers only, never odd-addressed objects
            if index == 0xfff1 and not arm and 0xcc000000 <= addr < 0xcc010000:
                symbols.append((addr, text, 'label'))
            elif index < len(sections):
                _, stype, flags, start, _, length = sections[index][:6]
                if not flags & 2 or not start <= addr < start + length:
                    continue
                if typ == 2 and stype == 8:  # SHT_NOBITS has no executable bytes
                    continue
                code = typ == 2 and flags & 4
                if code and size and addr + size <= start + length:
                    sizes[addr, text] = size
                if not arm and typ == 0 and flags & 4:
                    # The small PowerPC loaders also use untyped assembly routines.
                    code = (bind == 1 or text in ('__InitGPRS', '__InitHardware', '_memset')) and (
                        not text.endswith(('_end', '_patch')) and text not in ('dol_size', '__argv', '__envp'))
                    if entry == 0x802545e0 and text in ('startup', 'premain', 'reload'):
                        code = True
                    if text.endswith('_length'):
                        code = False  # Inline length words after the Swiss assembly fragments.
                symbols.append((addr, text, 'code' if code else 'label'))
    return entry, loads, symbols, sizes


def manifest(path):
    return {int(a, 16): n for a, n, *_ in
            (line.split('\t') for line in path.read_text(encoding='utf-8').splitlines() if line)}


def application_symbols(name, code):
    """Release entry points shared by the source index and Ghidra import."""
    if name in UPSTREAM:
        if not INDEX.is_file():
            raise ValueError('Generate the upstream source map with tools/source_index.py')
        rows = (line.split('\t') for line in INDEX.read_text(encoding='utf-8').splitlines()[1:])
        required = {int(a, 16): n for program, a, n, *_ in rows if program == name}
        if len(required) != UPSTREAM[name]:
            raise ValueError(f'{name}: incomplete upstream source map. Run tools/source_index.py')
        return required
    if name in BASE:
        return manifest(ROOT / f'syms/{name}.src.tsv')
    if name in ('backup', 'remote'):
        return manifest(ROOT / f'gamecube/{name}/symbols.tsv')
    if name == 'payload':
        # The matching link places texture_load through ARAMClear consecutively.
        required = {a: min(ns) for a, ns in code.items() if 0x8000533c <= a < 0x80009484}
        if len(required) != 55:
            raise ValueError('incomplete payload application map')
        return required
    return {a: min(ns) for a, ns in code.items() if not min(ns).startswith('_restgpr_')}


def names_for(name, image, symbols, regions):
    """Prefer application names over aliases at the same runtime address."""
    code, labels = defaultdict(set), defaultdict(set)
    for addr, text, kind in symbols:
        loaded = any(base <= addr < base + len(data) for base, data in regions)
        if kind == 'label':
            labels[addr].add(text)
        elif loaded:
            code[addr].add(text)
    required = application_symbols(name, code)

    libraries = {}
    for suffix in ('lib', 'fatfs'):
        path = ROOT / f'syms/{image}.{suffix}.tsv'
        if path.exists():
            libraries.update(manifest(path))
    rows = []
    for addr in sorted(code.keys() | labels.keys() | required.keys()):
        candidates = code.get(addr, set())
        if addr in required:
            text = required[addr]
            if text in candidates:
                source = 'elf'
            elif name in BASE and '__wrap_' + text in candidates:
                source = 'ld-wrap'
            else:
                raise ValueError(f'{image}: wrong or missing ELF symbol for {text} at {addr:#x}')
            rows.append((addr, text, 'app', source))
        elif name in BASE and any(s.endswith('_veneer') for s in candidates):
            text = next(s for s in sorted(candidates) if s.endswith('_veneer'))
            rows.append((addr, text, 'thunk', 'elf'))
        elif candidates:
            matches = candidates.intersection(libraries.get(addr, '').split('|'))
            text = min(matches or candidates, key=lambda n: (len(n), n))
            library = matches or text.startswith('_restgpr_') or (
                name in BASE and (text.startswith('isr_') or text in ('_init', '_fini')))
            kind = 'lib' if library or name in UPSTREAM else 'code'
            rows.append((addr, text, kind, 'elf'))
        else:
            text = None
        for alias in sorted((labels.get(addr, set()) | candidates) - {text}):
            rows.append((addr, alias, 'label', 'elf'))
    return rows


def rp_regions(name, raw, regions, loads, names, sizes):
    # First initialized writable object after the RAM code and literal pools.
    first = 'dol_list' if name == 'bootloader' else 'di_dma_chan'
    data_start, = [a for a, text, kind, _ in names if kind == 'label' and text == first]
    targets = {a for a, _, kind, _ in names if kind not in ('label', 'thunk')}
    stubs = {a: n for a, n, kind, _ in names if kind == 'thunk'}
    verified = set()
    checks = []
    for addr, data in regions:
        kind = 'load' if addr < 0x20000000 else 'ram-code'
        cut = min(len(data), data_start - addr)
        checks.append((addr, data[:cut], kind))
        if cut < len(data):
            checks.append((addr + cut, data[cut:], 'load'))
        # GNU ld's long-branch stubs have an exact opcode signature and a Thumb pointer.
        for pos in range(0, len(data) - len(VENEER) - 3, 4):
            if not data.startswith(VENEER, pos):
                continue
            dest, = struct.unpack_from('<I', data, pos + len(VENEER))
            pc = addr + pos
            if pc not in stubs or not dest & 1 or dest - 1 not in targets:
                raise ValueError(f'{name}: bad veneer at {pc:#x} to {dest:#x}')
            if sizes.get((pc, stubs[pc])) != len(VENEER) + 4:
                raise ValueError(f'{name}: bad veneer size at {pc:#x}')
            verified.add(pc)
    if verified != stubs.keys() or len(verified) != (111 if name == 'main-ode' else 0):
        raise ValueError(f'{name}: inconsistent veneer map')
    for vma, lma, body in loads:
        off = lma - BASE[name]
        if off < 0 or raw[off:off + len(body)] != body:
            raise ValueError(f'{name}: incorrect flash load address {lma:#010x}')
        if vma != lma:
            checks.append((lma, body, 'blob'))
    if name == 'bootloader':
        checks.append((BASE[name] + 0x2d0, raw[0x2d0:0x25bd4], 'blob'))
    return checks


def ipc_branches(regions):
    # On ARMv6-M, GCC also emits BL for long *jumps* within one function. The release
    # cmd_ipc ends at the next mapped function, qspi_reset_sms. No other entry lies
    # inside this interval. Only relabel transfers within it, never BLs to other code.
    lo, hi = IPC_START, IPC_END
    base, data = next((a, b) for a, b in regions if a <= lo < hi <= a + len(b))
    rows = []
    for pc in range(lo, hi - 3, 2):
        h1, h2 = struct.unpack_from('<HH', data, pc - base)
        if h1 & 0xf800 == 0xf000 and h2 & 0xd000 == 0xd000:
            dest = bl_target(h1, h2, pc)
            if lo < dest < hi:
                rows.append(f'{pc:#010x}\t{dest:#010x}\n')
    if len(rows) != 149:
        raise ValueError('unexpected cmd_ipc branch map')
    return ''.join(rows)


def swiss_layout(sections, bss, start, loads):
    """The Swiss loader enters at its cached alias and then disables translation."""
    alias = 0x80000000
    if start != 0x802545e0 or len(sections) != 2 or len(loads) != 2:
        raise ValueError('Unexpected Swiss loader layout')
    physical = []
    for (section, addr, body, executable), (vma, lma, segment) in zip(sections, loads):
        if addr != lma or addr - vma != alias or body != segment:
            raise ValueError('Swiss loader ELF and DOL load regions disagree')
        physical.append((section, vma, body, executable))
    # crt0.S executes the first 0x74 bytes through the cached address up
    # to rfi, which transfers to startup at physical address 0x00254654.
    initial = sections[0][2][:0x74]
    if initial[-4:] != bytes.fromhex('4c000064'):
        raise ValueError('Swiss loader does not end its entry stub with rfi')
    physical.append(('.cached', start, initial, True))
    return physical, (bss[0] - alias, bss[1])


def prepare(name):
    image, source, linked = paths(name)
    raw, elf = release_image(name), linked.read_bytes()
    entry, loads, symbols, sizes = elf32(elf, name in BASE)
    wrapper = None
    if name in BASE:
        regions = [(a, b) for a, b in segments(raw, BASE[name]) if b]
    else:
        if name == 'stub-bin':
            sections, bss, start = [('.text0', 0x80001800, raw, True)], (0x800020dc, 0x404), 0x80001800
        elif name == 'apploader':
            start, size = struct.unpack_from('>II', raw, 16)
            sections, bss = [('.text0', 0x81200000, raw[32:32 + size], True)], (0x81200000 + size, 0)
        else:
            sections, bss, start = dol_sections(raw)
        if entry != start:
            raise ValueError(f'{image}: ELF entry {entry:#x} differs from original {start:#x}')
        if name == 'swiss-gc':
            sections, bss = swiss_layout(sections, bss, start, loads)
            loads.append((start, start, sections[-1][2]))
            symbols.append((start, 'start', 'label'))
        regions = [(a, data) for _, a, data, _ in sections]
        wrapper = sections, bss, start

    # Check the ELF itself, not an adjacent .bin or .dol that might be stale.
    for addr, body in regions:
        if not any(vma <= addr and data[addr - vma:addr - vma + len(body)] == body
                   for vma, _, data in loads):
            raise ValueError(f'{linked}: release bytes differ at mapped region {addr:#010x}')
    names = names_for(name, image, symbols, regions)
    checks = (rp_regions(name, raw, regions, loads, names, sizes) if name in BASE else
              [(a, b, 'load') for a, b in regions])
    maps = {
        'regions.tsv': ''.join(f'{a:#010x}\t{len(b)}\t{sha256(b).hexdigest()}\t{k}\n' for a, b, k in checks),
        'symbols.tsv': ''.join(f'{a:#010x}\t{n}\t{k}\t{s}\t{sizes.get((a, n), 0)}\n'
                               for a, n, k, s in names),
        'inputs.sha256': ''.join(f'{sha256(b).hexdigest()}  {path.relative_to(ROOT).as_posix()}\n'
                                 for b, path in ((raw, source), (elf, linked))),
    }
    required = {a: n for a, n, kind, _ in names if kind == 'app'}
    if INDEX.is_file():
        locations = {}
        for row in INDEX.read_text(encoding='utf-8').splitlines()[1:]:
            program, addr, symbol, kind, path, line = row.split('\t')
            if program == name:
                if required.get(int(addr, 16)) != symbol:
                    raise ValueError(f'{program}: source index disagrees at {addr}')
                locations[int(addr, 16)] = path + (':' + line if line else '')
        if locations.keys() != required.keys():
            raise ValueError(f'{name}: incomplete source index. Run tools/source_index.py')
        maps['sources.tsv'] = ''.join(f'{a:#010x}\t{locations[a]}\n' for a in sorted(locations))
    if name == 'main-ode':
        if (required.get(IPC_START) != 'cmd_ipc' or required.get(IPC_END) != 'qspi_reset_sms' or
                any(IPC_START < a < IPC_END and kind != 'label' for a, _, kind, _ in names)):
            raise ValueError('unexpected main-ODE function boundary inside cmd_ipc')
        maps['branches.tsv'] = ipc_branches(regions)
    if not required:
        raise ValueError(f'{image}: no application symbols')
    return image, raw, wrapper, maps, required


def upstream_bodies():
    """Use the verified Swiss C for three functions too large for Ghidra's C printer."""
    path = UPSTREAM_ROOT / 'swiss-gc/cube/swiss/source/patcher.c'
    source = Path(os.path.relpath(path, ROOT)).as_posix()
    text = path.read_text(encoding='utf-8')
    if sha256(text.encode()).hexdigest() != '24823020728b75fa2cc2e470ee0e0f82627bf965a67575399b20872e904d0b82':
        raise ValueError(f'Unexpected Swiss 40a65cb3 source in {source}')
    lines = text.splitlines(keepends=True)
    for addr, name, first, last in (
            (0x80024568, 'Patch_Hypervisor', 1033, 7603),
            (0x80045bcc, 'Patch_Miscellaneous', 14888, 16766),
            (0x8004e7b0, 'Patch_Video', 7808, 10761)):
        body = ''.join(lines[first - 1:last])
        if name + '(' not in lines[first - 1] or not body.endswith('}\n'):
            raise ValueError(f'Unexpected Swiss source boundaries for {name}')
        yield addr, name, (f'// Matching upstream C from Swiss 40a65cb3 (GPLv2, emu_kidid)\n'
                           f'// {source}:{first}-{last}\n' + body)


def check_export(out, required):
    functions = {int(a, 16): n for a, _, n, _ in
                 (line.split('\t') for line in (out / 'functions.tsv').read_text(encoding='utf-8').splitlines())}
    primary = {int(a, 16): n for a, n, kind, *_ in
               (line.split('\t') for line in (out / 'symbols.tsv').read_text(encoding='utf-8').splitlines())
               if kind != 'label'}
    missing = [f'{a:#010x} {n}' for a, n in primary.items() if functions.get(a) != n]
    if missing:
        raise ValueError(f'{out}: missing named functions: {", ".join(missing)}')
    app = (out / 'app.c').read_text(encoding='utf-8')
    bodies = {int(a, 16): body for a, body in re.findall(
        r'(?ms)^// (0x[0-9a-f]+), \d+ bytes\s+(.*?)(?=^// 0x|\Z)', app)}
    # The symbol table above keeps exact ELF spellings. The C printer
    # converts GCC clone suffixes such as ".isra.0" into "_isra_0".
    absent = [n for a, n in required.items() if not re.search(
        r'\b' + re.escape(n.replace('.', '_')) + r'\s*\(', bodies.get(a, ''))]
    if '// decompile failed:' in app or absent:
        raise ValueError(f'{out}: decompilation failed or missing named bodies {absent}')
    if required.get(0x80024568) == 'Patch_Hypervisor':
        for addr, name, text in upstream_bodies():
            if required.get(addr) != name or text.rstrip() != bodies[addr].rstrip():
                raise ValueError(f'{out}: wrong upstream source for {name}')
    if (out / 'branches.tsv').is_file() and (
            any(IPC_START < a < IPC_END for a in functions) or
            'Could not recover jumptable' in bodies[IPC_START]):
        raise ValueError(f'{out}: incomplete cmd_ipc switch recovery')
    return len(functions)


def analyze(name, prepared, headless, env, overwrite):
    image, raw, wrapper, maps, required = prepared
    with tempfile.TemporaryDirectory(dir=PROJECT, prefix=f'{image}-') as temp:
        stage = Path(temp)
        for filename, data in maps.items():
            (stage / filename).write_text(data, encoding='utf-8', newline='\n')
        if name == 'swiss-inner':
            for addr, sym, body in upstream_bodies():
                if required.get(addr) != sym:
                    raise ValueError(f'{image}: missing upstream symbol {sym}')
                (stage / f'{addr:08x}.c').write_text(body, encoding='utf-8', newline='\n')
        if wrapper:
            path = stage / f'{image}.elf'
            write_elf(path, *wrapper)
            options = ['-processor', 'PowerPC:BE:32:default']
        else:
            path = stage / f'flippydrive-{name}.bin'
            path.write_bytes(raw)
            options = ['-loader', 'BinaryLoader', '-loader-baseAddr', hex(BASE[name]),
                       '-processor', 'ARM:LE:32:Cortex', '-preScript', 'FdSetup.java']
        cmd = [headless, PROJECT, NAME]
        if name == 'swiss-inner':
            cmd.extend(['-max-cpu', '2'])
        if overwrite:
            cmd.append('-overwrite')
        cmd.extend(['-import', path, '-scriptPath', ROOT / 'tools/ghidra', *options,
                    '-preScript', 'FdNamed.java', stage,
                    '-postScript', 'FdNamed.java', stage, 'finish',
                    '-postScript', 'FdExport.java', stage])
        log = PROJECT / f'{image}.log'
        with log.open('w' if overwrite else 'x', encoding='utf-8') as f:
            result = subprocess.run(cmd, cwd=ROOT, env=env, stdout=f, stderr=subprocess.STDOUT)
        output = log.read_text(errors='replace')
        if result.returncode or not all(s in output for s in (
                'FdNamed: verified release memory', 'FdNamed: checked functions', 'FdExport: app ',
                'REPORT: Analysis succeeded',
                'REPORT: Save succeeded', 'REPORT: Import succeeded')):
            raise RuntimeError(f'{image}: Ghidra analysis failed, see {log}')
        count = check_export(stage, required)
        dest = EXPORT / image
        dest.mkdir(parents=True, exist_ok=overwrite)
        for filename in [*maps, 'app.c', 'functions.tsv']:
            (stage / filename).replace(dest / filename)
        print(f'{image}: verified {len(required)} mapped entries, {count} total functions', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--images', nargs='+', choices=RELEASE, default=list(RELEASE))
    parser.add_argument('--ghidra', default=os.getenv('GHIDRA_HOME'))
    parser.add_argument('--java-home', default=os.getenv('JAVA_HOME'))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--overwrite', action='store_true', help='replace selected named imports and exports')
    mode.add_argument('--check', action='store_true', help='check existing named exports without starting Ghidra')
    args = parser.parse_args()
    prepared = {name: prepare(name) for name in args.images}
    if args.check:
        for image, _, _, maps, required in prepared.values():
            dest = EXPORT / image
            for filename, data in maps.items():
                if (dest / filename).read_text(encoding='utf-8') != data:
                    raise ValueError(f'{image}: {filename} changed, regenerate the named export')
            print(f'{image}: {len(required)} mapped entries, {check_export(dest, required)} total functions')
        return
    if not args.overwrite and (any(PROJECT.glob('*')) or any(
            (EXPORT / item[0]).exists() for item in prepared.values())):
        parser.error('named project or exports already exist. Use --check or explicitly pass --overwrite.')
    if not args.ghidra or not args.java_home:
        parser.error('set GHIDRA_HOME and JAVA_HOME or use --ghidra and --java-home')
    headless = Path(args.ghidra).resolve() / 'support' / ('analyzeHeadless.bat' if os.name == 'nt' else 'analyzeHeadless')
    java = Path(args.java_home).resolve()
    if not headless.is_file() or not (java / 'bin' / ('java.exe' if os.name == 'nt' else 'java')).is_file():
        parser.error('check the Ghidra installation and Java home paths')
    home = PROJECT / 'runtime'
    home.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, JAVA_HOME=str(java), PATH=str(java / 'bin') + os.pathsep + os.environ['PATH'])
    for key in ('XDG_CONFIG_HOME', 'XDG_CACHE_HOME', 'USERPROFILE', 'APPDATA', 'LOCALAPPDATA', 'TEMP', 'TMP'):
        env[key] = str(home)
    for name, item in prepared.items():
        print(f'Analyzing {item[0]}...', flush=True)
        analyze(name, item, headless, env, args.overwrite)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, struct.error) as error:
        sys.exit(str(error))
