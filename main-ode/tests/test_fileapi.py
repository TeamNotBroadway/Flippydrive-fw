#!/usr/bin/env python3
"""Check the ordinary main-ODE Thumb build against the 1.4.6 file API wire format.

Run with python -B main-ode/tests/test_fileapi.py from the repository root.
Each request runs its real submit loop with a fresh in-memory QSPI endpoint.
"""
import struct
import unittest

from unicorn.arm_const import UC_ARM_REG_R0

from thumb import Firmware, Obj, RING, ROOT, Thumb, check, pattern


MAGIC = bytes.fromhex("41 f6 55 aa")
HANDLE = 0x123456ab  # The wire handle occupies one byte.
OFFSET = 0x89abcde0
INPUT = pattern(0x4000, seed=0x37)
REPLY_OFFSET = 64  # Inside the synthetic ESP ring, with room for guard bytes.
IDLE = (0x10000, 0x10200, 0x10200, 1, 1)  # base, write, read, active, split
PENDING = (0x10000, 0x10600, 0x10200, 1, 1)


def load_firmware():
    path = ROOT / "build/source/main-ode/flippydrive-main-ode"
    elf = path.with_suffix(".elf")
    fw = Firmware(path.with_suffix(".bin"), elf)
    # The shared Thumb runner normally only needs bounds for the IPC, audio
    # and streaming entries. Get this build's file API bounds from STT_FUNC.
    for sym in Obj(elf).syms:
        name = sym["name"]
        if name.startswith("fileapi_") and sym["type"] == 2 and sym["size"]:
            start = fw.names[name]
            fw.bounds[name] = start, start + sym["size"]
    return fw


class FileAPI(Thumb):
    calls = "mutex_enter_blocking mutex_exit qspi_abort_rx qspi_tx_data qspi_rx_data"

    def __init__(self, fw, name, cache=IDLE, chunks=(), error=0, **kwargs):
        self.function = "fileapi_" + name
        self.submit = fw.bounds["fileapi_submit"]
        self.invalidate = fw.bounds["fileapi_cache_invalidate"]
        super().__init__(fw, name, **kwargs)
        self.put("data_from_esp", struct.pack("<IIIBB", *cache), offset=RING)
        self.bus = []
        self.submitted = None
        self.packet = None
        self.error = error
        self.chunks = iter(chunks)
        self.received = 0
        self.reply = pattern(sum(chunks), seed=0xc9)

    def cache(self):
        return struct.unpack("<IIIBB", self.read("data_from_esp", 14, RING))

    def _block(self, cpu, pc, size, data):
        # Let the wrapper enter these two functions, including a non-inlined
        # cache invalidation. All other external calls go through Thumb's stubs.
        if self.submit[0] <= pc < self.submit[1]:
            if pc == self.submit[0]:
                check(self.submitted is None, "Request submitted twice")
                self.submitted = tuple(cpu.reg_read(UC_ARM_REG_R0 + i) for i in range(4))
            return
        if self.invalidate[0] <= pc < self.invalidate[1]:
            return
        super()._block(cpu, pc, size, data)

    def call(self, name, a, b, c, d):
        if name in ("mutex_enter_blocking", "mutex_exit"):
            locks = {self.sym["link_mutex"]: "link", self.sym["qspi_flash_mutex"]: "flash"}
            check(a in locks, f"Unknown mutex at {a:#x}")
            action = "take" if name == "mutex_enter_blocking" else "release"
            self.bus.append((f"{action} {locks[a]}", self.cache()))
            return

        self.bus.append((name, self.cache()))
        if name == "qspi_abort_rx":
            return
        check(self.submitted is not None, "QSPI transfer bypassed fileapi_submit")
        src, length, dst, expected = self.submitted
        if name == "qspi_tx_data":
            check(self.packet is None, "Duplicate QSPI send")
            check((a, b, c) == (src, length, expected), "Submit arguments changed before QSPI")
            check(0 < b <= len(INPUT), f"Bad send length {b}")
            self.packet = self.read(a, b) if a == self.sym["di_buffer"] else self.stack(a, b)
            return self.error
        check(name == "qspi_rx_data" and self.packet is not None, "Unexpected QSPI receive")
        check(dst == self.sym["data_from_esp"] + REPLY_OFFSET and expected == len(self.reply),
              "Unexpected reply buffer or size")
        check((a, b, d) == (dst + self.received, expected - self.received, 0),
              "Wrong receive address, remaining length or async flag")
        check(self.stack(c, 4) == bytes(4), "Received count was not reset")
        count = next(self.chunks, None)
        check(count is not None and 0 <= count <= b, "Unexpected receive iteration")
        self.put(a, self.reply[self.received:self.received + count])
        self.put(c, count)
        self.received += count


class FileAPITests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fw = load_firmware()
        cls.tx = cls.fw.names["di_buffer"]
        cls.rx = cls.fw.names["data_from_esp"] + REPLY_OFFSET

    def request(self, name, args, command, *, handle=None, window=None, payload=None,
                reply=None, chunks=(), cache=IDLE, error=0, fill=0xa5, core=0):
        # None selects a null reply pointer. A zero-length read still passes
        # the caller's destination. Unwritten stack bytes keep the fill pattern.
        response = reply or 0
        if response and not error and not chunks:
            chunks = (response,)
        self.assertEqual(sum(chunks), 0 if error else response)
        vm = FileAPI(self.fw, name, cache, chunks, error, core=core, stack_fill=fill)
        packet = bytearray(payload if payload is not None else bytes([fill]) * 32)
        packet[:5] = MAGIC + bytes([command])
        if handle is not None:
            packet[5] = handle & 0xff
        if window is not None:
            struct.pack_into("<II", packet, 8, *window)
        initial = INPUT if payload is None else payload + INPUT[len(payload):]
        vm.put(self.tx, initial)
        guard = bytes([0x6e]) * 16
        untouched = bytes([0xcc]) * response
        vm.put(self.rx - 16, guard + untouched + guard)
        result = vm.execute(*args)
        self.assertEqual(result["return"], 0)
        self.assertIsNotNone(vm.submitted)
        src, count, dst, size = vm.submitted
        self.assertEqual((count, dst, size), (len(packet), self.rx if reply is not None else 0, response))
        self.assertEqual(vm.packet, bytes(packet))
        if payload is None:
            self.assertNotEqual(src, self.tx)  # The endpoint checked the stack range.
        else:
            self.assertEqual(src, self.tx)
            initial = bytes(packet) + INPUT[len(packet):]
        self.assertEqual(vm.read(self.tx, len(INPUT)), initial)
        self.assertEqual(vm.received, sum(chunks))
        expected = untouched if error else vm.reply
        self.assertEqual(vm.read(self.rx - 16, response + 32), guard + expected + guard)

        # Observe the metadata at every bus boundary. An outstanding read is
        # cancelled under both mutexes. Only the flash mutex spans the transfer.
        base, wr, rd, active, split = cache
        synced = (base, rd, rd, active, split)
        bus = [("take link", cache), ("take flash", cache)]
        stores = {}
        if wr != rd:
            bus.append(("qspi_abort_rx", synced))
            stores[RING + 4] = [(4, rd)]
        bus.extend([("release link", synced), ("qspi_tx_data", synced)])
        bus.extend(("qspi_rx_data", synced) for _ in chunks)
        bus.append(("release flash", synced))
        final = synced
        if name in ("open", "write"):
            final = (base, rd, rd, 0, split)
            bus.extend([("take link", synced), ("release link", final)])
            stores[RING + 12] = [(1, 0)]
        self.assertEqual(vm.bus, bus)
        self.assertEqual(vm.cache(), final)
        self.assertEqual({offset: writes for (obj, offset), writes in result["stores"].items()
                          if obj == "data_from_esp"}, stores)
        return result["events"]

    def test_stack_requests(self):
        for fill in (0xa5, 0):
            for name, cmd, reply, handle in (
                ("status", 0, 32, HANDLE), ("net_status", 3, 160, None),
                ("fs_info", 6, 32, None), ("close", 11, None, HANDLE),
                ("readdir", 15, 288, HANDLE), ("net_disable", 24, None, None),
            ):
                with self.subTest(name=name, fill=fill):
                    args = (() if reply is None else (self.rx,)) + (() if handle is None else (handle,))
                    events = self.request(name, args, cmd, handle=handle, reply=reply, fill=fill)
                    if name == "readdir":
                        self.assertIn(("puts", b"READDIR complete"), events)

    def test_caller_packets(self):
        for name, cmd, size in (
            ("mkdir", 7, 320), ("open", 10, 320), ("unlink", 14, 320),
            ("write_config", 16, 256), ("rename", 19, 608),
            ("net_presence", 20, 288), ("net_remote", 21, 64),
        ):
            with self.subTest(name=name):
                payload = INPUT[:32] + bytes(224) if name == "write_config" else INPUT[:size]
                self.request(name, (self.tx,), cmd, payload=payload, cache=PENDING)

    def test_write_header_and_limit(self):
        for length, sent in ((0, 32), (1, 33), (0x3fdf, 0x3fff), (0x3fe0, 0x4000),
                             (0x3fe1, 0x4000), (0x4000, 0x4000)):
            with self.subTest(length=length):
                # The send is capped at 16 KiB including the header, while
                # the requested length and offset in the packet stay intact.
                packet = INPUT[:8] + struct.pack("<II", OFFSET, length) + INPUT[16:sent]
                self.request("write", (self.tx, HANDLE), 9, payload=packet, handle=HANDLE)

    def test_read_and_short_transfers(self):
        for length, chunks in ((0, ()), (1, (1,)), (32, (0, 7, 25)),
                               (0x4004, (0x4000, 4)), (512, (8, 100, 404))):
            with self.subTest(length=length):
                self.request("read_buf", (OFFSET, length, self.rx, HANDLE), 8, handle=HANDLE,
                             window=(OFFSET, length), reply=length, chunks=chunks, cache=PENDING)

    def test_readdir_split_reply(self):
        events = self.request("readdir", (self.rx, HANDLE), 15, handle=HANDLE, reply=288,
                              chunks=(32, 128, 128), core=1)
        self.assertIn(("queue_try_add", b"Core 1: FILE READDIR complete\n"), events)

    def test_transmit_failure(self):
        # A rejected send skips receive and still releases the flash mutex.
        self.request("status", (self.rx, HANDLE), 0, handle=HANDLE, reply=32, cache=PENDING, error=-1)
        self.request("open", (self.tx,), 10, payload=INPUT[:320], error=1)
        packet = INPUT[:8] + struct.pack("<II", OFFSET, 32) + INPUT[16:64]
        self.request("write", (self.tx, HANDLE), 9, payload=packet, handle=HANDLE, error=1)
        events = self.request("readdir", (self.rx, HANDLE), 15, handle=HANDLE, reply=288, error=1)
        self.assertIn(("puts", b"READDIR complete"), events)

    def test_pending_receive_depends_on_cursors(self):
        # An inactive cache may still have a pending transfer. The comparison
        # uses cursor inequality even if the write counter wrapped first.
        for cache in ((0x10000, 0x10600, 0x10200, 0, 0),
                      (0xfffff000, 0x40, 0xffffffe0, 1, 0),
                      (0x18800, 0x18800, 0x18800, 0, 0)):
            with self.subTest(cache=cache):
                self.request("net_status", (self.rx,), 3, reply=160, cache=cache)

    def test_cache_invalidate(self):
        vm = FileAPI(self.fw, "cache_invalidate", cache=PENDING)
        vm.execute()
        cleared = (*PENDING[:3], 0, PENDING[4])
        self.assertEqual(vm.bus, [("take link", PENDING), ("release link", cleared)])
        self.assertEqual(vm.cache(), cleared)

    def test_handle_rules(self):
        for fd in (0, 1, 63, 64, 65, 0x100, 0x140, 0xffffffff):
            for name, expected in (("is_fd_present", fd != 0), ("is_external_fd", fd != 64)):
                with self.subTest(fd=fd, name=name):
                    vm = FileAPI(self.fw, name)
                    self.assertEqual(vm.execute(fd)["return"], int(expected))
                    self.assertEqual(vm.bus, [])


if __name__ == "__main__":
    unittest.main()
