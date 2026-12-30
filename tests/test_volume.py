"""Read the newly generated recovery volume using the linked RP2040 FatFs code."""
from hashlib import sha256
from pathlib import Path
import struct
import unittest

from unicorn import UC_HOOK_CODE, UC_PROT_READ
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1

from boot_disc import BootDisc
from build_recovery import RECOVERY_SHA256, UPDATE_SHA256

SOURCE = Path(__file__).resolve().parents[1] / "build/source"
VOLUME = 0x10300000
UNCACHED = 0x13300000  # disk_read selects the XIP alias with no cache or allocation.
PATH = 0x20020000
INFO = 0x20020200
FILE = 0x20021000
COUNT = 0x20023000
OUTPUT = 0x20024000
CHUNK = 0x10000
HEAP = 0x20035000


class MountedVolume(unittest.TestCase):
    def setUp(self):
        self.drive = BootDisc()
        self.cpu = self.drive.cpu
        self.heap = {}
        self.sectors = []
        uf2 = (SOURCE / "recovery.uf2").read_bytes()
        self.assertEqual(sha256(uf2).hexdigest(), RECOVERY_SHA256)
        # The physical flash outside the stored sectors is erased for this test.
        self.cpu.mem_map(UNCACHED, 0xD00000, UC_PROT_READ)
        self.cpu.mem_write(UNCACHED, b"\xff" * 0xD00000)
        for i in range(0, len(uf2), 512):
            address, size = struct.unpack_from("<II", uf2, i + 12)
            if address >= VOLUME:
                self.cpu.mem_write(UNCACHED + address - VOLUME, uf2[i + 32:i + 32 + size])
        for name in ("__wrap_memcpy", "__wrap_memset", "ff_memalloc", "ff_memfree",
                     "__wrap___aeabi_uidiv", "disk_write", "disk_read"):
            pc = self.drive.symbol[name]
            self.cpu.hook_add(UC_HOOK_CODE, self.service, name, begin=pc, end=pc)
        self.invoke("f_mount", self.drive.symbol["fs"], PATH, 1)
        self.assertEqual(self.cpu.mem_read(self.drive.symbol["fs"], 1)[0], 1)  # FS_FAT12

    def service(self, cpu, pc, size, name):
        a, b, c, d = [cpu.reg_read(UC_ARM_REG_R0 + i) for i in range(4)]
        result = a
        if name == "disk_read":
            self.assertEqual(a, 0)
            self.assertLessEqual(c + d, 0xD00)
            self.sectors.extend(range(c, c + d))
            return  # Run the real sector-to-XIP address translation.
        if name == "disk_write":
            self.fail("unexpected write during a read-only mount")
        if name == "__wrap_memcpy":
            if c:
                cpu.mem_write(a, bytes(cpu.mem_read(b, c)))
        elif name == "__wrap_memset":
            if c:
                cpu.mem_write(a, bytes([b & 255]) * c)
        elif name == "ff_memalloc":
            self.assertLessEqual(a, 4096)
            result = next(addr for addr in range(HEAP, HEAP + 0x8000, 4096) if addr not in self.heap)
            self.heap[result] = a
            cpu.mem_write(result, b"\xa5" * a)
        elif name == "ff_memfree":
            self.heap.pop(a)
        elif name == "__wrap___aeabi_uidiv":
            result, remainder = divmod(a, b)
            cpu.reg_write(UC_ARM_REG_R1, remainder)
        cpu.reg_write(UC_ARM_REG_R0, result)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    def invoke(self, name, *args):
        result = self.drive.call(self.drive.symbol[name], *args)
        self.assertEqual(result, 0, f"{name} returned FatFs error {result}")
        self.assertFalse(self.heap)

    def test_directory_records(self):
        for path, expected in (
            ("/", {"bootloader": (16, 0), "factory": (32, 0), "forceupdate": (32, 0)}),
            ("/bootloader", {"configs": (16, 0), "update.fpkg": (32, 0x2D5200)}),
            ("/bootloader/configs", {}),
        ):
            self.cpu.mem_write(PATH, path.encode() + b"\0")
            folder = self.drive.symbol["dir_bootloader"]
            self.invoke("f_opendir", folder, PATH)
            files = {}
            for _ in range(len(expected) + 1):
                self.invoke("f_readdir", folder, INFO)
                record = self.cpu.mem_read(INFO, 282)
                name = record[26:].split(b"\0")[0].decode()
                if not name:
                    break
                files[name] = (record[12], struct.unpack_from("<Q", record)[0])
            else:
                self.fail("end of directory not reached")
            self.assertEqual(files, expected)
            self.invoke("f_closedir", folder)

    def test_update_read(self):
        pkg = (SOURCE / "update.fpkg").read_bytes()
        self.assertEqual(sha256(pkg).hexdigest(), UPDATE_SHA256)
        self.cpu.mem_write(PATH, b"/bootloader/update.fpkg\0")
        self.invoke("f_open", FILE, PATH, 1)  # FA_READ
        read = bytearray()
        for _ in range(len(pkg) // CHUNK + 2):
            self.invoke("f_read", FILE, OUTPUT, CHUNK, COUNT)
            length, = struct.unpack("<I", self.cpu.mem_read(COUNT, 4))
            self.assertLessEqual(length, CHUNK)
            if not length:
                break
            read += self.cpu.mem_read(OUTPUT, length)
        else:
            self.fail("end of file not reached")
        self.invoke("f_close", FILE)
        self.assertEqual(len(read), len(pkg))
        self.assertTrue(read[:-512] == pkg[:-512])
        self.assertEqual(read[-512:], b"\xff" * 512)
        self.assertEqual(pkg[-512:], bytes(512))
        self.assertTrue(set(range(9, 735)).issubset(self.sectors))


if __name__ == "__main__":
    unittest.main(verbosity=2)
