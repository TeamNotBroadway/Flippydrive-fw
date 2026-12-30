"""Run the 1.4.6 GameCube loaders in Unicorn, stopping at the inner entry.

Uses the rebuilt release images only. No console boot ROM, hardware, or
original package is required. Cache operations are not hardware tests.
"""
from pathlib import Path
import struct
import sys
import unittest

from unicorn import Uc, UcError, UC_ARCH_PPC, UC_MODE_PPC32, UC_MODE_BIG_ENDIAN
from unicorn.ppc_const import (UC_PPC_REG_PC, UC_PPC_REG_LR, UC_PPC_REG_1,
                               UC_PPC_REG_3, UC_PPC_REG_4, UC_PPC_REG_5)

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from analyze_named import release_image
from dol2elf import dol_sections
from boot_disc import BootDisc

RAM = 0x80000000
RETURN = 0x81700000


def machine(base=RAM):
    cpu = Uc(UC_ARCH_PPC, UC_MODE_PPC32 | UC_MODE_BIG_ENDIAN)
    cpu.mem_map(base, 0x01800000)
    cpu.reg_write(UC_PPC_REG_1, base + 0x01780000)
    return cpu


def run(cpu, start, stop, timeout=15_000_000):
    try:
        cpu.emu_start(start, stop, timeout=timeout)
    except UcError as exc:
        raise AssertionError(f"Emulation failed at {cpu.reg_read(UC_PPC_REG_PC):#x}: {exc}") from exc
    pc = cpu.reg_read(UC_PPC_REG_PC)
    if pc != stop:
        raise AssertionError(f"Stopped at {pc:#x}, expected {stop:#x}")


def call(cpu, entry, a=0, b=0, c=0):
    for reg, value in ((UC_PPC_REG_LR, RETURN), (UC_PPC_REG_3, a),
                       (UC_PPC_REG_4, b), (UC_PPC_REG_5, c)):
        cpu.reg_write(reg, value)
    run(cpu, entry, RETURN)
    return cpu.reg_read(UC_PPC_REG_3)


def load(cpu, name, physical=False):
    sections, _, entry = dol_sections(release_image(name))
    for _, address, data, _ in sections:
        cpu.mem_write(address - (RAM if physical else 0), data)
    return entry - (RAM if physical else 0)


class Loaders(unittest.TestCase):
    def check_gzip(self, cpu, loader, program):
        # _main enters after the hardware-specific CRT. Run the linked tiny
        # inflater, section copies, BSS clear and indirect transfer of control.
        target = release_image(program)
        sections, (bss, length), start = dol_sections(target)
        cpu.mem_write(bss, b"\xa5" * (length + 32))
        for _, address, data, _ in sections:
            cpu.mem_write(address, b"\xa5" * len(data))
        run(cpu, loader + 0x8C8, start)
        scratch = {"payload": 0x81121C00, "cubeboot-inner": 0x8133AFC0}[program]
        self.assertTrue(cpu.mem_read(scratch, len(target)) == target, "complete inflated DOL")
        for name, address, data, _ in sections:
            self.assertTrue(cpu.mem_read(address, len(data)) == data, name)
        self.assertTrue(cpu.mem_read(bss, length) == bytes(length))
        self.assertEqual(cpu.mem_read(bss + length, 32), b"\xa5" * 32)
        self.assertEqual(cpu.mem_read(0x80000C00, 44), cpu.mem_read(loader + 0x4BC, 44))

    def test_disc_boot(self):
        # Feed the apploader its disc via the same request/response interface
        # as the IPL. Begin at al_enter with a no-op report callback.
        cpu = machine()
        drive = BootDisc()
        disc = drive.disc
        app = release_image("apploader")
        main = release_image("main")
        self.assertEqual(disc[0x2440:0x2440 + len(app)], app)
        self.assertEqual(disc[0x8000:0x8000 + len(main)], main)
        address, length = struct.unpack_from(">II", app, 16)
        self.assertEqual(address, 0x81200000)
        # Read the apploader through the bootloader's Thumb handler too.
        application = drive.read(0x2460, (length + 31) & ~31)
        self.assertEqual(application[:length], app[32:32 + length])
        cpu.mem_write(address, application[:length])
        report, io = 0x81701000, 0x81702000
        cpu.mem_write(report, bytes.fromhex("4e800020"))  # blr
        call(cpu, 0x812003E0, report)
        reads = []
        for _ in range(6):
            more = call(cpu, 0x81200414, io, io + 4, io + 8)
            dest, count, offset = struct.unpack(">3I", cpu.mem_read(io, 12))
            if not more:
                self.assertEqual(count, 0)
                break
            self.assertEqual(more, 1)
            self.assertLessEqual(offset + count, (len(disc) + 31) & ~31)
            reads.append((offset, count))
            response = drive.read(offset, count)
            self.assertTrue(response == disc[offset:offset + count].ljust(count, b"\0"))
            cpu.mem_write(dest, response)
        else:
            self.fail("the apploader did not finish")
        # The initial request includes the 0x440 header and the eight
        # disk-info words. The third request reads the entire BI2.
        self.assertEqual(reads, [(0, 0x460), (0x6440, 64), (0x440, 0x2000),
                                 (0x8000, 256), (0x8100, 0x1D800)])
        sections, _, entry = dol_sections(main)
        for _, dest, data, _ in sections:
            self.assertTrue(cpu.mem_read(dest, len(data)) == data)
        self.assertEqual(call(cpu, 0x812009B0), entry)
        self.assertEqual(struct.unpack(">II", cpu.mem_read(RAM + 32, 8)), (0x0D15EA5E, 1))
        self.assertEqual(cpu.mem_read(0x817FFFC0, 64), disc[0x6440:0x6480])
        self.assertEqual(cpu.mem_read(0x817FDFC0, 8192), disc[0x440:0x2440])
        self.check_gzip(cpu, entry, "payload")

    def test_cubeboot(self):
        cpu = machine()
        self.check_gzip(cpu, load(cpu, "cubeboot"), "cubeboot-inner")

    def test_boot_disc_boundaries(self):
        drive = BootDisc()
        for size in (0, 1, 31, 32, 33, 63, 64, 96, 128):
            for offset in (0, 4, 0x8000, len(drive.disc) - 20, len(drive.disc) + 4):
                count = size & ~31
                expected = drive.disc[offset:offset + count].ljust(count, b"\0")
                self.assertEqual(drive.read(offset, size), expected)
        # RESET is sampled after each transmitted word.
        drive.reset_after = 12
        self.assertEqual(drive.read(0x8100, 128), drive.disc[0x8100:0x810C])

    def test_boot_status_and_list(self):
        drive = BootDisc()
        for op, symbol, length in ((0xB3, "dol_list", 352), (0xB4, "fd_status", 256)):
            data = bytes((71 * i + 3) % 256 for i in range(length))
            drive.cpu.mem_write(drive.symbol[symbol], data)
            self.assertEqual(drive.command(op), data)
        for op in (0xAB, 0xE0, 0xE3, 0xE4):
            self.assertEqual(drive.command(op), bytes(4))
        self.assertEqual(drive.call(drive.symbol["di_dispatch"], 0xFF000000, 0, 0), 1)

    def test_inquiry(self):
        drive = BootDisc()
        flags = ("boot_update_request", "boot_request", "boot_esp_ready")
        for factory in (0, 1):
            for force in (0, 1):
                drive.cpu.mem_write(drive.symbol["restore_factory"], bytes([factory]))
                drive.cpu.mem_write(drive.symbol["force_update"], bytes([force]))
                for magic, selector, index in ((0, 0xDECAF420, -1), (0xABADBEEF, 0, -1),
                                                (0xABADBEEF, 0xDABFED69, 0),
                                                (0xABADBEEF, 0xDECAF420, 1),
                                                (0xABADBEEF, 0xCAFE6969, 2)):
                    drive.pins.clear()
                    for flag in flags:
                        drive.cpu.mem_write(drive.symbol[flag], b"\0")
                    reply = drive.command(0x12, magic, selector)
                    status = 0x06000000 | (factory << 1) | force
                    self.assertEqual(reply, struct.pack("<II", 1, 0x20042220)
                                     + struct.pack(">I", status) + struct.pack("<I16x", 0x0C000401))
                    for i, flag in enumerate(flags):
                        self.assertEqual(drive.cpu.mem_read(drive.symbol[flag], 1)[0], int(index == i))
                    self.assertEqual(drive.pins, [(6, 1)] if index > 0 else [])

    def test_swiss(self):
        cpu = machine(base=0)
        base = load(cpu, "swiss-gc", physical=True)
        self.assertEqual(base, 0x2545E0)
        # The packer uses physical addresses and copies the boot arguments
        # into the decompressed program before jumping to it.
        target = bytearray(release_image("swiss-inner")[256:])
        for off in (8, 40):
            args = bytes(range(off, off + 24))
            cpu.mem_write(base + off, args)
            target[off:off + 24] = args
        cpu.mem_write(0x3100, b"\xa5" * len(target))
        run(cpu, 0x257A64, 0x3100, timeout=30_000_000)
        self.assertTrue(cpu.mem_read(0x3100, len(target)) == target)

    def test_disc_loader_memset(self):
        cpu = machine()
        load(cpu, "main")
        area = 0x81000000
        guard = b"\xa5" * 320
        for align in range(4):
            for n in (*range(67), 95, 96, 97, 255):
                for value in (0, 0xFF, 0x12345678):
                    cpu.mem_write(area, guard)
                    pos = 16 + align
                    ret = call(cpu, 0x81101478, area + pos, value, n)
                    self.assertEqual(ret, area + pos)
                    expected = guard[:pos] + bytes([value & 255]) * n + guard[pos + n:]
                    self.assertEqual(cpu.mem_read(area, len(guard)), expected, (align, n, value))


if __name__ == "__main__":
    unittest.main(verbosity=2)
