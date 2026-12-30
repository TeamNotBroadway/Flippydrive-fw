"""Pass commands from the linked PowerPC clients to the ARM command handlers.

Only the DI register transfer, external SDK services and the IPC helper
environment are modeled. All transfers use emulator memory.
"""
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import patch

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ
from unicorn.ppc_const import (UC_PPC_REG_LR, UC_PPC_REG_PC, UC_PPC_REG_2,
                               UC_PPC_REG_3, UC_PPC_REG_6, UC_PPC_REG_7, UC_PPC_REG_13)

from boot_disc import BootDisc
from test_loaders import machine, load, call, RAM
from analyze_named import elf32, paths, release_image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "main-ode/tests"))
from ipc_cases import Command, IPC, FILE_SIZE
from thumb import Firmware, pattern

DI = 0xCC006000
BUFFER = 0x81000000


class ClientIPC(IPC):
    """Receive the actual client DMA data in the existing Thumb test model."""

    def transfer(self, words, data):
        self.data = data
        self.put("sm_di", 2)
        self.put("link_stream_active", 1, 1)
        result = self.execute(*words)
        if result["return"]:
            raise AssertionError(f"unexpected IPC error for {words!r}")
        self.reply = result["events"]
        return b"".join(struct.pack("<I", event[2]) for event in self.reply if event[0] == "PIO")

    def receive(self, length, offset):
        if length != len(self.data):
            raise AssertionError(f"expected {length} DI bytes, received {len(self.data)}")
        self.put("di_buffer", self.data, offset=offset)


class DiscInterface(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        release_image("main-ode")
        _, binary, linked = paths("main-ode")
        cls.firmware = Firmware(binary, linked)

    def setUp(self):
        self.drive = BootDisc()
        self.transactions = []
        self.device_error = False
        self.events = []

    def client(self, name):
        cpu = self.cpu = machine()
        if name == "stub-bin":
            cpu.mem_write(0x80001800, release_image(name))
        else:
            load(cpu, name)
        _, _, symbols, _ = elf32(paths(name)[2].read_bytes(), arm=False)
        self.labels = {text: address for address, text, _ in symbols}
        for register, symbol in ((UC_PPC_REG_2, "_SDA2_BASE_"), (UC_PPC_REG_13, "_SDA_BASE_")):
            if symbol in self.labels:
                cpu.reg_write(register, self.labels[symbol])
        cpu.mem_map(DI, 4096)
        cpu.hook_add(UC_HOOK_MEM_READ, self.complete, begin=DI + 28, end=DI + 31)
        # Real cache lines and libogc's asynchronous DVD worker are external.
        for label in ("DCFlushRange", "DCInvalidateRange", "DVD_ReadDmaPrio"):
            if label in self.labels:
                pc = self.labels[label]
                cpu.hook_add(UC_HOOK_CODE, self.service, label, begin=pc, end=pc)

    def send(self, words, payload):
        self.transactions.append((words, payload))
        a, b, c = words
        if a >> 24 != 0xB5:
            self.assertEqual(a & 0xFFFFFF, 0)
            return self.drive.command(a >> 24, b, c)
        case = Command("client", a & 31, fd=(a >> 16) & 255, address=b, size=c)
        handler = ClientIPC(self.firmware, case)
        response = handler.transfer(words, payload)
        self.events = handler.reply
        return response

    def complete(self, cpu, access, addr, width, value, _):
        self.assertEqual((addr, width), (DI + 28, 4))
        a, b, c, dest, length, control = struct.unpack(">6I", cpu.mem_read(DI + 8, 24))
        if not control & 1:
            return
        dest |= RAM
        self.assertIn(control, (1, 3, 7))
        payload = bytes(cpu.mem_read(dest, length)) if control == 7 else b""
        response = self.send((a, b, c), payload)
        if control == 3:
            self.assertEqual(len(response), length)
            cpu.mem_write(dest, response)
        elif control == 7:
            self.assertEqual(response, b"")
        elif response:
            cpu.mem_write(DI + 32, response[:4])
        cpu.mem_write(DI, struct.pack(">I", 4 if self.device_error else 0x10))
        cpu.mem_write(DI + 28, bytes(4))

    def service(self, cpu, pc, size, name):
        if name == "DVD_ReadDmaPrio":
            words, dest, length, priority = [cpu.reg_read(UC_PPC_REG_3 + i) for i in range(1, 5)]
            self.assertEqual(priority, 2)
            command = struct.unpack(">3I", cpu.mem_read(words, 12))
            data = self.send(command, b"")
            self.assertEqual(length, len(data))
            cpu.mem_write(dest, data)
            cpu.reg_write(UC_PPC_REG_3, 0xFFFFFFFF if self.device_error else length)
        cpu.reg_write(UC_PPC_REG_PC, cpu.reg_read(UC_PPC_REG_LR))

    def invoke(self, name, arg=BUFFER):
        return call(self.cpu, self.labels[name], arg)

    def test_menu_bootloader(self):
        self.client("payload")
        inquiry = self.invoke("dvd_inquiry")
        self.assertEqual(self.cpu.mem_read(inquiry, 32), struct.pack("<II", 1, 0x20042220)
                         + struct.pack(">I", 0x06000000) + struct.pack("<I16x", 0x0C000401))
        for name, symbol, size in (("dvd_bootloader_status", "fd_status", 256),
                                   ("dvd_bootloader_status_ext", "dol_list", 352)):
            data = bytearray(pattern(size, 11))
            self.drive.cpu.mem_write(self.drive.symbol[symbol], bytes(data))
            self.assertEqual(self.invoke(name), 0)
            if symbol == "fd_status":
                data[71] = data[135] = 0  # The client terminates both strings.
            self.assertEqual(self.cpu.mem_read(BUFFER, size), data)
        for name, symbol in (("dvd_bootloader_update", "boot_update_request"),
                             ("dvd_bootloader_noupdate", "boot_request"),
                             ("dvd_bootloader_boot", "boot_esp_ready")):
            address = self.drive.symbol[symbol]
            self.assertEqual(self.drive.cpu.mem_read(address, 1), b"\0")
            self.invoke(name)
            self.assertEqual(self.drive.cpu.mem_read(address, 1), b"\1")

    def test_file_status(self):
        for client in ("payload", "backup", "cubeboot-inner"):
            with self.subTest(client=client):
                self.client(client)
                self.device_error = False
                self.assertEqual(self.invoke("dvd_custom_status"), 0)
                self.assertEqual(self.transactions[-1], ((0xB5000000, 0, 0), b""))
                self.assertEqual(self.cpu.mem_read(BUFFER, 32),
                                 struct.pack("<IQBB", 0, FILE_SIZE, 23, 0) + pattern(18))
                self.device_error = True
                expected = 0xFFFFFFFF if client == "cubeboot-inner" else 1
                self.assertEqual(self.invoke("dvd_custom_status"), expected)

    def test_backup_write_chunk(self):
        self.client("backup")
        data = pattern(64, 77)
        self.cpu.mem_write(BUFFER, data)
        for error in (False, True):
            self.device_error = error
            self.cpu.reg_write(UC_PPC_REG_6, 13)  # fourth argument, file descriptor
            result = call(self.cpu, self.labels["dvd_write_chunk"], BUFFER, 0x1200, 33)
            self.assertEqual(result, int(error))
            self.assertEqual(self.transactions[-1], ((0xB50D0009, 0x1200, 33), data))
            (_, fd, request), = [e for e in self.events if e[0] == "fileapi_write"]
            self.assertEqual((fd, request[32:96]), (13, data))

    def test_backup_disc_read(self):
        self.client("backup")
        read = self.labels["dvd_read_yield"]
        # The aligned 64-bit byte offset uses r5:r6. The descriptor follows in r7.
        self.cpu.reg_write(UC_PPC_REG_6, 0x2440)
        self.cpu.reg_write(UC_PPC_REG_7, 0)
        self.assertEqual(call(self.cpu, read, BUFFER, 64, 0), 0)
        self.assertEqual(self.transactions, [((0xA8000000, 0x2440 // 4, 64), b"")])
        self.assertEqual(self.cpu.mem_read(BUFFER, 64), self.drive.disc[0x2440:0x2480])
        # A word offset that does not fit in CMD1 must fail before touching DI.
        self.assertEqual(call(self.cpu, read, BUFFER, 64, 4), 0xFFFFFFFF)
        self.assertEqual(len(self.transactions), 1)

    def test_backup_rename_quirk(self):
        self.client("backup")
        old, new = BUFFER, BUFFER + 512
        self.cpu.mem_write(old, b"/Old.iso\0")
        self.cpu.mem_write(new, b"/New.iso\0")
        self.assertEqual(call(self.cpu, self.labels["dvd_custom_rename"], old, new), 0)
        (words, payload), = self.transactions
        self.assertEqual((words, len(payload)), ((0xB5000013, 0, 0), 576))
        # Release 1.4.6 ignores the old path and leaves most of entry two undefined.
        self.assertNotIn(b"/Old.iso", payload)
        self.assertEqual(payload[255], 0)
        self.assertEqual(payload[288 + 255], 0)
        (_, request), = [e for e in self.events if e[0] == "fileapi_rename"]
        self.assertEqual(request[32:608], payload)
        self.assertEqual(bytes(request[32:288]).split(b"\0")[0], b"/New.iso")

    def test_backup_leave_bypass(self):
        self.client("backup")
        # Exercise the client only. The drive's mode transition is hardware-specific.
        with patch.object(self.drive, "command", return_value=b"") as drive:
            self.invoke("dvd_leave_bypass")
            drive.assert_called_once_with(0xDC, 0xE3F72BAB, 0x72648977)
        self.assertEqual(self.cpu.mem_read(DI + 20, 8), bytes(8))

    def test_remote(self):
        self.client("remote")
        self.assertEqual(self.invoke("dvd_custom_net_status"), 0)
        self.assertEqual(self.transactions[-1], ((0xB5000003, 0, 0), b""))
        self.assertEqual(self.cpu.mem_read(BUFFER, 160), pattern(160, 19))
        for error in (False, True):
            self.device_error = error
            self.assertEqual(self.invoke("dvd_enter_remote"), int(error))
            self.assertEqual(self.transactions[-1], ((0xB5000015, 0, 0), b"\xd9" * 32))
            event, = [e for e in self.events if e[0] == "fileapi_net_remote"]
            self.assertEqual(event[1][32:], b"\xd9" * 32)

    def test_return_stub(self):
        self.client("stub-bin")
        self.assertEqual(self.invoke("_main", 0x11223344), 0x11223344)
        self.assertEqual(self.transactions, [((0xB5000005, 0xAA55F641, 0), b"")])
        self.assertEqual(self.cpu.mem_read(DI + 32, 4), bytes(4))
        observed = [e for e in self.events if e[0] in ("PIO", "busy_wait_ms", "watchdog_reboot")]
        self.assertEqual(observed, [("PIO", 2, 0), ("busy_wait_ms", 100),
                                    ("watchdog_reboot", 0, 0, 0), ("busy_wait_ms", 100)])

    def test_swiss_boot_status(self):
        self.client("swiss-inner")
        data = pattern(256, 11)
        self.drive.cpu.mem_write(self.drive.symbol["fd_status"], data)
        dest = self.invoke("flippy_getbootstatus")
        self.assertEqual(self.transactions, [((0xB4000000, 0, 0), b"")])
        self.assertEqual(self.cpu.mem_read(dest, len(data)), data)
        self.device_error = True
        self.assertEqual(self.invoke("flippy_getbootstatus"), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
