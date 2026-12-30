"""Synthetic fixtures for the 1.4.6 package and embedded GameCube disc."""
from contextlib import ExitStack, redirect_stderr, redirect_stdout
import gzip
import hashlib
import io
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import DEFAULT, patch

with patch.object(sys, 'path', [str(Path(__file__).resolve().parents[1]), *sys.path]):
    import fpkg
    import gcdisc


class ToolTest(unittest.TestCase):
    def setUp(self):
        self.stack = ExitStack()
        self.addCleanup(self.stack.close)
        temp = TemporaryDirectory(dir=Path(__file__).resolve().parent)
        self.root = Path(self.stack.enter_context(temp))
        self.stack.enter_context(redirect_stdout(io.StringIO()))
        self.out = self.root / 'out'


class PackageTests(ToolTest):
    def setUp(self):
        super().setUp()
        names = ('flippydrive-bootloader.bin', 'flippydrive-main-ode.bin',
                 'esp_bootldr.bin', 'esp_parttab.bin', 'stub.bin', 'backup.dol',
                 'remote.dol', 'cubeboot.dol', 'swiss-gc.dol', 'esp_ode.bin')
        self.files = [self.root / name for name in names]
        for i, path in enumerate(self.files):
            path.write_bytes(bytes([i + 1]) * (511, 512, 513, 1, 2)[i % 5])
        self.pkg = self.root / 'update.fpkg'
        fpkg.pack(None, self.pkg, reversed(self.files))
        self.data = self.pkg.read_bytes()

    def test_release_headers_and_padding(self):
        # Expected sector positions are independent of the packer's alignment code.
        offsets = [512 * i for i in (1, 3, 5, 8, 10, 12, 14, 16, 19, 21)]
        sizes = [1024, 1024, 1536, 1024, 1024] * 2
        header = b'FPK1\x01\x04\x06\0' + struct.pack('<I10I24x10I', 10, *offsets, *sizes)
        self.assertEqual(self.data[:512], header.ljust(512, b'\0'))
        self.assertEqual(len(self.data), offsets[-1] + sizes[-1])
        # Numeric versions, group IDs, load addresses and types in release order.
        metadata = ([(0x010400, 0xe48bff56, 0x10000000, 0),
                     (0x010400, 0xe48bff56, 0x10080000, 0x101),
                     (0x000200, 0x1c5f21b0, 0, 6),
                     (0x010200, 0x1c5f21b0, 0xf000, 7)]
                    + [(0, 0xa8a66268, 0, 0xff)] * 5
                    + [(0x020200, 0x1c5f21b0, 0x60000, 9)])
        for path, offset, size, fields in zip(self.files, offsets, sizes, metadata):
            payload = path.read_bytes()
            version, group, load, kind = fields
            name = '/' + path.name if group == 0xa8a66268 else path.stem
            ver = '.'.join(map(str, version.to_bytes(3, 'little')))
            h = struct.pack('<4s5I64s16s16s', b'FIM1', version, group, load, len(payload),
                            kind, name.encode(), ver.encode(), hashlib.md5(payload).digest())
            self.assertEqual(self.data[offset:offset + 512], h.ljust(512, b'\0'), path.name)
            self.assertEqual(self.data[offset + 512:offset + size], payload.ljust(size - 512, b'\0'))

    def test_round_trip_and_resized_replacement(self):
        fpkg.unpack(self.pkg, self.out)
        self.assertEqual({p.name: p.read_bytes() for p in self.out.iterdir()},
                         {p.name: p.read_bytes() for p in self.files})
        copy = self.root / 'copy.fpkg'
        fpkg.pack(None, copy, self.out.iterdir())
        self.assertEqual(copy.read_bytes(), self.data)
        fpkg.pack(self.pkg, copy, [])
        self.assertEqual(copy.read_bytes(), self.data)
        self.files[0].write_bytes(b'x' * 513)
        fpkg.pack(self.pkg, copy, self.files[:1])
        fpkg.pack(None, self.pkg, self.files)
        self.assertEqual(copy.read_bytes(), self.pkg.read_bytes())
        self.assertEqual(len(copy.read_bytes()), len(self.data) + 512)

    def test_invalid_assembly_inputs(self):
        for paths in (self.files[:-1], self.files + self.files[:1], self.files + [self.pkg]):
            with self.subTest(paths=paths), self.assertRaises(ValueError):
                fpkg.pack(None, self.out, paths)
            self.assertFalse(self.out.exists())

    def test_pack_preserves_template_and_payloads(self):
        self.files[0].write_bytes(b'edited')
        for template, target in ((self.pkg, self.pkg), (None, self.files[0]),
                                 (self.pkg, self.files[0])):
            with self.subTest(target=target), self.assertRaisesRegex(ValueError, 'overwrite'):
                fpkg.pack(template, target, self.files)
            self.assertEqual(self.files[0].read_bytes(), b'edited')
            self.assertEqual(self.pkg.read_bytes(), self.data)

    def test_pack_missing_output_preserves_first_replacement(self):
        edited = self.files[0]
        edited.write_bytes(b'local edit')
        for files in ([edited], [edited, self.files[1]], [self.root / 'STUB.BIN']):
            argv = ['fpkg.py', '--pack', str(self.pkg), *map(str, files)]
            with self.subTest(argv=argv), patch.object(sys, 'argv', argv), \
                    redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit) as exit_:
                fpkg.main()
            self.assertEqual(exit_.exception.code, 2)
            self.assertIn('Specify a separate OUT package', err.getvalue())
            self.assertEqual(edited.read_bytes(), b'local edit')
            self.assertEqual(self.pkg.read_bytes(), self.data)

    def test_pack_preserves_renamed_replacement_without_out(self):
        edited = self.root / 'stub-edited.bin'
        edited.write_bytes(b'local edit')
        for extra in ([], [str(self.files[1])]):
            argv = ['fpkg.py', '--pack', str(self.pkg), str(edited), *extra]
            with self.subTest(extra=extra), patch.object(sys, 'argv', argv), \
                    redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit) as exit_:
                fpkg.main()
            self.assertEqual(exit_.exception.code, 2)
            self.assertIn('refusing to overwrite a non-package', err.getvalue())
            self.assertEqual(edited.read_bytes(), b'local edit')
            self.assertEqual(self.pkg.read_bytes(), self.data)

    def test_assemble_preserves_unrelated_file(self):
        existing = self.root / 'other.fpkg'
        existing.write_bytes(b'my notes')
        with self.assertRaisesRegex(ValueError, 'refusing to overwrite a non-package'):
            fpkg.pack(None, existing, self.files)
        self.assertEqual(existing.read_bytes(), b'my notes')

    def test_unpack_refreshes_stale_reference(self):
        fpkg.unpack(self.pkg, self.out)
        entry = self.out / self.files[0].name
        entry.write_bytes(b'outdated')
        fpkg.unpack(self.pkg, self.out)
        self.assertEqual(entry.read_bytes(), self.files[0].read_bytes())

    def test_invalid_header_magic(self):
        for offset, kind in ((0, 'FPK1'), (512, 'FIM1')):
            data = bytearray(self.data)
            data[offset] ^= 1
            self.pkg.write_bytes(data)
            with self.subTest(offset=offset), self.assertRaisesRegex(ValueError, f'invalid {kind} header'):
                fpkg.unpack(self.pkg, self.out)
            self.assertFalse(self.out.exists())

    def test_invalid_filenames(self):
        for bad in ('', '/', '.', '..', 'a\\b', 'C:x', 'a/b', '//abs', 'stub.bin.', 'stub.bin '):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, 'invalid package filename'):
                fpkg.filename(bad)

    def test_unpack_checks_all_outputs_before_writing(self):
        self.out.mkdir()
        target = self.out / self.files[-1].name
        target.hardlink_to(self.files[0])
        saved = self.files[0].read_bytes()
        with self.assertRaises(ValueError):
            fpkg.unpack(self.pkg, self.out)
        self.assertEqual(list(self.out.iterdir()), [target])
        self.assertEqual(self.files[0].read_bytes(), saved)

    def test_invalid_package_leaves_no_partial_extraction(self):
        last = 21 * 512
        for field, bad in ((8, 17), (0x10, 512), (0x4c, 1023), (0x70, 1536),
                           (last + 0x10, 513), (last + 0x18, b'/STUB\0'),
                           (last + 0x18, b'../bad\0'), (last + 0x58, b'\xff')):
            with self.subTest(field=hex(field), bad=bad):
                data = bytearray(self.data)
                if isinstance(bad, int):
                    bad = struct.pack('<I', bad)
                data[field:field + len(bad)] = bad
                self.pkg.write_bytes(data)
                with self.assertRaises(ValueError):
                    fpkg.unpack(self.pkg, self.out)
                self.assertFalse(self.out.exists())

    def test_bad_final_checksum_prevents_unpack_and_repack(self):
        data = bytearray(self.data)
        data[21 * 512 + 0x68] ^= 1
        self.pkg.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'MD5 mismatch'):
            fpkg.unpack(self.pkg, self.out)
        self.assertFalse(self.out.exists())
        self.out.write_bytes(b'keep')
        with self.assertRaisesRegex(ValueError, 'MD5 mismatch'):
            fpkg.pack(self.pkg, self.out, [])
        self.assertEqual(self.out.read_bytes(), b'keep')


class DiscTests(ToolTest):
    def setUp(self):
        super().setUp()
        # A tiny DOL with synthetic artwork, inside a gzip stream in the stub.
        payload = bytearray(0x160) + b'fontlogo'
        struct.pack_into('>I', payload, 0x1c, 0x100)
        struct.pack_into('>I', payload, 0xac, 0x68)
        compressed = gzip.compress(payload, mtime=0)
        self.stack.enter_context(patch.multiple(
            gcdisc, FONT=(4, hashlib.sha256(b'font').hexdigest()),
            LOGOS={'payload': (4, hashlib.sha256(b'logo').hexdigest())},
            write_elf=DEFAULT))
        self.boot = self.root / 'bootloader.bin'
        self.stack.enter_context(patch.object(sys, 'argv', ['gcdisc.py', str(self.boot), str(self.out)]))
        self.img = bytearray(0x25bd0 + 4)
        self.disc = memoryview(self.img)[0x2d0:0x25bd0]
        self.disc[0x1c:0x20] = b'\xc2\x33\x9f\x3d'
        struct.pack_into('>III', self.disc, 0x420, 0x2500, 0x2480, 0x24)
        struct.pack_into('>III', self.disc, 0x2450, 0x81200000, 4, 2)
        struct.pack_into('>6I12s', self.disc, 0x2480, 0x01000000, 0, 2, 0,
                         0x258f0, 4, b'opening.bnr')
        struct.pack_into('>I', self.disc, 0x2500, 0x100)
        struct.pack_into('>I', self.disc, 0x2590, len(compressed))
        self.compressed_size = len(compressed)
        self.disc[0x2600:0x2600 + len(compressed)] = compressed
        self.disc[0x258f0:] = b'file' + b'!' * 12
        struct.pack_into('<I', self.img, 0x25bd0, 0x258f4)

    def test_disc_excludes_alignment_padding(self):
        for length in (0x258f4, 0x25900):
            with self.subTest(length=length):
                struct.pack_into('<I', self.img, 0x25bd0, length)
                self.boot.write_bytes(self.img)
                gcdisc.main()
                self.assertEqual((self.out / 'disc.iso').read_bytes(), self.disc[:length])
                self.assertEqual((self.out / 'opening.bnr').read_bytes(), b'file')
                self.assertEqual((self.out / 'apploader.img').stat().st_size, 0x26)
                self.assertEqual((self.out / 'logo.tpl').read_bytes(), b'logo')

    def test_invalid_disc_extents(self):
        for offset, value in ((0x2454, 0x258f4), (0x420, 0x25800), (0x428, 0x258f4),
                              (0x428, 11), (0x428, 35), (0x2488, 4), (0x2494, 5),
                              (0x2590, 0x258f4), (0x2590, self.compressed_size - 1)):
            with self.subTest(offset=hex(offset), value=value):
                image = self.img.copy()
                struct.pack_into('>I', image, 0x2d0 + offset, value)
                self.boot.write_bytes(image)
                with self.assertRaises(ValueError):
                    gcdisc.main()
                self.assertFalse(self.out.exists())

    def test_disc_checks_elf_destinations_before_extraction(self):
        self.boot.write_bytes(self.img)
        self.out.mkdir()
        target = self.out / 'apploader.elf'
        target.hardlink_to(self.boot)
        with self.assertRaises(ValueError):
            gcdisc.main()
        self.assertEqual(list(self.out.iterdir()), [target])
        self.assertEqual(self.boot.read_bytes(), self.img)

    def test_invalid_artwork_prevents_extraction(self):
        gcdisc.LOGOS['payload'] = (4, hashlib.sha256(b'other').hexdigest())
        self.boot.write_bytes(self.img)
        with self.assertRaisesRegex(ValueError, 'unexpected artwork'):
            gcdisc.main()
        self.assertFalse(self.out.exists())

    def test_fst_cannot_replace_generated_files(self):
        for name in (b'BOOT.BIN', b'payload.dol', b'main.elf'):
            with self.subTest(name=name):
                self.disc[0x2498:0x24a4] = name.ljust(12, b'\0')
                self.boot.write_bytes(self.img)
                with self.assertRaisesRegex(ValueError, 'invalid FST filename'):
                    gcdisc.main()
                self.assertFalse(self.out.exists())

    def test_invalid_disc_lengths(self):
        for length in (0x245f, 0x25901, None):
            with self.subTest(length=length):
                word = struct.pack('<I', length) if length is not None else b'\0' * 3
                self.boot.write_bytes(self.img[:-4] + word)
                with self.assertRaises(ValueError):
                    gcdisc.main()
                self.assertFalse(self.out.exists())
