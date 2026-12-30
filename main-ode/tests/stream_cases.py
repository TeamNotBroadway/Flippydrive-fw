"""Network file transfers with an in-memory source and simulated RP2040 DMA."""
from dataclasses import dataclass
import struct

from thumb import DMA, RING, Thumb, check, pattern

BASE = 0x10000
DATA = pattern(BASE + 2 * RING, seed=33)
CHANNEL = 3
CH = DMA + CHANNEL * 0x40


@dataclass(frozen=True)
class Request:
    name: str
    size: int = 0x1000
    offset: int = 0x1000
    fd: int = 13
    sm: int = 2
    no_cache: bool = False
    audio: str = ""
    split: bool = False
    start_audio: str = ""
    active: bool = False
    ready: int = 0
    reserved: int = 0
    sequential: bool = False
    ahead: int = 2


def requests():
    for n in (0, 4, 0x1fc, 0x200, 0x400, 0x4000, 0x4004, 0x16800, 0x16804):
        yield Request(f"cold-{n:#x}", n)
    yield Request("sequential-growth", 0x800, sequential=True, ahead=4)
    yield Request("sequential-cap", 0x1800, sequential=True, ahead=8)
    yield Request("sequential-minimum", 0x6000, sequential=True)
    yield Request("nonsequential-reset", ahead=8)
    yield Request("join", split=True, active=True, ready=0x4000, reserved=0x8000)
    yield Request("split", start_audio="aud_mode")
    yield Request("split-running", start_audio="aud_running")
    yield Request("stay-split", split=True, start_audio="aud_mode", active=True,
                  ready=0x4000, reserved=0x8000)
    yield Request("split-limit", 0x12800, split=True, start_audio="aud_running")
    # Eligible with the whole cache, then limited by the smaller audio window.
    yield Request("split-clamp", 0x16800, start_audio="aud_running")
    yield Request("split-direct", 0x12804, split=True)
    yield Request("audio-mode", audio="aud_mode")
    yield Request("audio-running", audio="aud_running")
    yield Request("no-cache", no_cache=True)
    yield Request("drain-before-direct", 0x8200, fd=27, active=True, ready=0x4000,
                  reserved=0x8000)
    for n in (0, 4, 0x3ffc, 0x4000, 0x4004, 0x9124):
        yield Request(f"direct-{n:#x}", n, fd=27, sm=3)
    for name, offset in (("before", -4), ("base", 0), ("ready", 0x200),
                         ("partial", 0x3e00), ("pending", 0x4000), ("beyond", 0x5400),
                         ("cross-end", 0x7ffc), ("miss-end", 0x8000)):
        yield Request(f"cache-{name}", 0x1800, offset, active=True, ready=0x4000,
                      reserved=0x8000, sequential=True)
    yield Request("cache-complete", active=True, ready=0x4000, reserved=0x4000)
    yield Request("cache-refill", 0x9000, active=True, ready=0x2000, reserved=0x3000)
    yield Request("cache-refill-minimum", 8, 0x7ffc, active=True, ready=0x8000, reserved=0x8000)
    yield Request("cache-inactive", ready=0x4000, reserved=0x8000)


class Stream(Thumb):
    function = "di_stream_net"
    calls = """dma_claim_unused_channel dma_channel_cleanup dma_channel_unclaim
               mutex_enter_blocking mutex_exit qspi_abort_rx qspi_tx_data qspi_rx_data esp_dma_wait"""

    def run(self):
        t = self.case
        addr = BASE + t.offset
        self.put("active_fs", 13)
        self.put("cache_disabled", int(t.no_cache), 1)
        self.put("fs_result", 7, 1)  # Independent of the no-cache flag.
        if t.audio:
            self.put(t.audio, 1)
        self.put("last_net_addr", addr - 0x800 if t.sequential else 0x6000)
        self.put("last_net_len", 0x800)
        self.put("net_readahead", t.ahead)
        self.put("data_from_esp", DATA[BASE:BASE + t.ready] + b"\x96" * (RING - t.ready))
        self.put("data_from_esp", struct.pack("<IIIBB", BASE, BASE + t.reserved,
                                      BASE + t.ready, t.active, t.split), offset=RING)
        self.cursor = BASE + t.ready
        self.remaining = t.reserved - t.ready
        self.pending = None
        self.held = set()
        self.switch = t.start_audio
        self.busy = False
        self.out = bytearray()
        result = self.execute(addr, t.size, t.sm, t.fd)
        check(not self.held and not self.busy and self.pending is None, "Transfer incomplete")
        result["transmitted"] = bytes(self.out)
        result["data_from_esp"] = self.read("data_from_esp", RING)
        result["cache"] = self.cache()
        result["remaining"] = self.remaining
        for name in ("last_net_addr", "last_net_len", "net_readahead", "aud_mode", "aud_running"):
            result[name] = self.word(name)
        return result

    def cache(self):
        return struct.unpack("<IIIBB", self.read("data_from_esp", 14, RING))

    def dma(self, addr, write, value):
        reg = addr - CH
        if not write:
            check(reg == 0x10, f"Unexpected DMA read at {addr:#x}")
            self.event("dma_poll", self.busy)
            # The first poll after a trigger sees BUSY. The next sees completion.
            self.put(addr, (self.word(addr) & ~(1 << 24)) | (int(self.busy) << 24))
            self.busy = False
        elif reg == 0:
            offset = value - self.sym["data_from_esp"] if value else None
            self.event("dma_source", offset)
        elif reg in (4, 8, 0x10):
            self.event("dma_setup", reg, value)
        elif reg == 0x1c:  # AL1_TRANS_COUNT_TRIG, in 32-bit words
            src = self.word(CH)
            offset = src - self.sym["data_from_esp"]
            check(not self.busy and 0 <= offset <= RING - 4 * value, "Bad DMA transfer")
            self.busy = True
            self.event("dma_trigger", offset, value)
            self.out.extend(self.read(src, 4 * value))
        else:
            raise AssertionError(f"Unexpected DMA write at {addr:#x}")

    def call(self, name, a, b, c, d):
        if name in ("mutex_enter_blocking", "mutex_exit"):
            lock = next((k for k in ("link_mutex", "qspi_flash_mutex") if self.sym[k] == a), None)
            check(lock is not None, f"Unknown mutex {a:#x}")
            self.event(name, lock)
            if name == "mutex_enter_blocking":
                check(lock not in self.held, f"Recursive lock {lock}")
                self.held.add(lock)
                # Deterministically start audio after the initial cache eligibility test.
                if lock == "link_mutex" and self.switch:
                    self.put(self.switch, 1)
                    self.switch = ""
            else:
                check(lock in self.held, f"Unbalanced unlock {lock}")
                self.held.remove(lock)
        elif name == "dma_claim_unused_channel":
            self.event(name, a)
            return CHANNEL
        elif name in ("dma_channel_cleanup", "dma_channel_unclaim"):
            self.event(name, a)
        elif name == "qspi_abort_rx":
            self.event(name, self.cache(), self.remaining)
            self.remaining = 0
        elif name == "qspi_tx_data":
            packet = self.stack(a, b)
            self.event(name, packet, b, c, self.cache())
            check(b == 32, "Bad request header size")
            self.cursor, length = struct.unpack_from("<II", packet, 8)
            check(length == c and self.cursor + c <= len(DATA), "Bad simulated file range")
            self.remaining = c
        elif name == "qspi_rx_data":
            self.stack(c, 4)
            offset = a - self.sym["data_from_esp"]
            self.event(name, offset, b, d)
            n = min(b, 0x4000)
            check(self.pending is None and n <= self.remaining and 0 <= offset <= RING - n,
                  "Overlapping or out-of-range ESP transfer")
            data = DATA[self.cursor:self.cursor + n]
            self.cursor += n
            self.remaining -= n
            self.put(c, n)
            if d and n:
                self.pending = a, data
            else:
                self.put(a, data)
        elif name == "esp_dma_wait":
            self.event(name)
            check(self.pending is not None, "Wait without an asynchronous transfer")
            self.put(*self.pending)
            self.pending = None
        else:
            raise AssertionError(f"Missing stream stub for {name}")
