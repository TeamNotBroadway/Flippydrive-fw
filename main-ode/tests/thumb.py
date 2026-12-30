"""Run one main-ODE function at a time in an isolated RP2040 memory map."""
from hashlib import sha256
from pathlib import Path
import re
import struct
import sys

from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn import UC_HOOK_BLOCK, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE
from unicorn import UC_PROT_READ, UC_PROT_EXEC
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_M0, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_PRIMASK, UC_ARM_REG_R0, UC_ARM_REG_R1,
                               UC_ARM_REG_SP)

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from rp_exact import Image, Obj, VENEER

FLASH = 0x10080000
SRAM = 0x20000000
DMA = 0x50000000
PIO = 0x50200000
SIO = 0xd0000000
RING = 0x2d000
ORIGINAL = "cadba95956d8df7a247e3d872714ebda83ff6911c0a46108f759e14ec7be7f34"
# A fallback section in exact.elf can have the C object's size. Use the next
# known release function to bound execution of the actual 1.4.6 code.
RELEASE = {"cmd_ipc": (0x2000178c, 0x200035e4),
           "di_stream_net": (0x20004884, 0x20005048),
           "audio_process_buffers": (0x100816b8, 0x10081bcc)}
# These BSS variables can be absent in exact.elf when their only users were
# unplaced. Get their addresses from the identified 1.4.6 literal pools.
LITERALS = {"di_file_size": (0x20001b44, 8), "cache_disabled": (0x20001b64, 1),
            "last_net_addr": (0x20004bac, 4), "last_net_len": (0x20004bb0, 4),
            "decode_buffer": (0x100819e0, 0x1240)}


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def pattern(n, seed=0):
    """A non-constant, deterministic byte stream, including at DMA boundaries."""
    return bytes((seed + i * 17 + (i >> 8) * 31 + (i >> 16) * 67) & 255 for i in range(n))


class Firmware:
    def __init__(self, binary, elf, release=False):
        obj = Obj(elf)
        img = self.img = Image(binary, FLASH)
        self.digest = sha256(img.data).hexdigest()
        if release:
            check(self.digest == ORIGINAL, f"{binary} must be the 1.4.6 release")
        check(struct.unpack_from("<HH", obj.data, 16) == (2, 40), f"Expected an ARM executable: {elf}")
        # Match every file-backed PT_LOAD against the .bin before trusting any
        # addresses. In particular, reject a stale or accidentally swapped ELF.
        phoff, = struct.unpack_from("<I", obj.data, 28)
        stride, count = struct.unpack_from("<HH", obj.data, 42)
        segments = []
        for i in range(count):
            kind, off, vma, lma, size = struct.unpack_from("<5I", obj.data, phoff + i * stride)
            if kind == 1 and size:
                start = lma - FLASH
                check(start >= 0 and img.data[start:start + size] == obj.data[off:off + size],
                      f"{elf} disagrees with {binary} at {lma:#x}")
                segments.append((vma, lma, size))
        check(any(v == FLASH for v, _, _ in segments) and img.ram and
              all(seg in segments for seg in img.ram), f"Missing flash/RAM load segment in {elf}")
        self.names = {}
        self.bounds = {}
        self.objects = {}
        for s in obj.syms:
            if s["shndx"] and s["name"] and not s["name"].startswith("$"):
                name = s["name"]
                addr = s["value"] & (~1 if s["type"] == 2 else -1)
                self.names[name] = addr
                if s["type"] == 1 and SRAM <= addr < SRAM + 0x40000:
                    self.objects[name] = (addr, s["size"])
                if name in RELEASE:
                    self.bounds[name] = addr, addr + s["size"]
        if not release:
            # An ordinary link can eventually match the original bytes. Reject
            # exact.elf by its missing executable entry point.
            entry, = struct.unpack_from("<I", obj.data, 24)
            check(entry == (self.names["_entry_point"] | 1) and entry != 0,
                  f"{elf} must be the ordinary C build with a Thumb entry point")
        else:
            for name, (start, end) in RELEASE.items():
                check(self.names[name] == start, f"Bad reference symbol {name}")
                self.bounds[name] = start, end
            for name, (pointer, size) in LITERALS.items():
                addr, = struct.unpack("<I", img.read(pointer, 4))
                check(self.names.setdefault(name, addr) == addr, f"Bad reference literal for {name}")
                self.objects.setdefault(name, (addr, size))


class Thumb:
    """Execute the target and real linker veneers. All other calls need a model."""
    common = """__wrap_memcpy __wrap_memset strncpy __wrap___aeabi_idivmod
                __wrap___aeabi_uidiv __wrap_printf __wrap_puts __wrap_snprintf
                log_buf_reserve queue_try_add""".split()

    def __init__(self, firmware, case, core=0, queue="open", stack_fill=0xa5, trace=False):
        self.case = case
        self.objects = firmware.objects
        self.stores = {}
        self.trace = [] if trace else None
        self.sym = firmware.names
        self.start, self.end = firmware.bounds[self.function]
        self.stubs = {self.sym[n]: n for n in self.common + self.calls.split()}
        self.events = []
        self.veneer_tail = None
        self.tx_full = True
        self.queue = queue
        self.log = self.sym["core1_log_slots"] + 4
        self.top = 0x20041000 if core else 0x20042000
        cpu = self.cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M0)
        img = firmware.img
        cpu.mem_map(FLASH, (len(img.data) + 4095) & ~4095, UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_map(SRAM, 0x42000)
        for dev in (DMA, PIO, SIO):
            cpu.mem_map(dev, 4096)
        cpu.mem_write(FLASH, img.data)
        for vma, lma, size in img.ram:
            cpu.mem_write(vma, img.data[lma - FLASH:lma - FLASH + size])
        self.guard = pattern(32, 0x7d)
        cpu.mem_write(self.top - 4096, self.guard + bytes([stack_fill]) * (4096 - len(self.guard)))
        self.put(SIO, core)
        self.put("print_queue", SIO + 0x100)
        # Capacity 10 uses 11 indices. Write=0/read=1 exercises the wrapped
        # full-queue path in the SDK code inlined by each LOG call.
        self.put("print_queue", 0, 2, 8)
        self.put("print_queue", int(queue == "full"), 2, 10)
        self.put("print_queue", 10, 2, 14)
        self.hooks = (
            cpu.hook_add(UC_HOOK_BLOCK, self._block),
            cpu.hook_add(UC_HOOK_MEM_WRITE, self._store, begin=SRAM, end=SRAM + 0x3ffff),
            cpu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self._mmio,
                         begin=DMA, end=SIO + 4095),
        )

    def read(self, src, n, offset=0):
        addr = self.sym[src] if isinstance(src, str) else src
        return bytes(self.cpu.mem_read(addr + offset, n))

    def put(self, dst, value, n=4, offset=0):
        addr = self.sym[dst] if isinstance(dst, str) else dst
        data = value if isinstance(value, bytes) else value.to_bytes(n, "little")
        if data:
            self.cpu.mem_write(addr + offset, data)

    def word(self, src, offset=0):
        return int.from_bytes(self.read(src, 4, offset), "little")

    def string(self, ptr):
        # Strings may reside just below the caller's stack top.
        limit = min(512, self.top - ptr) if SRAM <= ptr < self.top else 512
        data = self.read(ptr, limit)
        check(b"\0" in data, f"Unterminated string at {ptr:#x}")
        return data.split(b"\0", 1)[0]

    def stack(self, ptr, n):
        check(self.cpu.reg_read(UC_ARM_REG_SP) <= ptr <= self.top - n,
              f"Expected {n} bytes in the current frame at {ptr:#x}")
        return self.read(ptr, n)

    def event(self, *items):
        self.events.append(items)
        if self.trace is not None:
            pc = self.cpu.reg_read(UC_ARM_REG_PC)
            if pc in self.stubs:
                # These calls use four-byte Thumb BLs. A linker veneer leaves
                # LR intact, so the trace can point straight at the caller.
                pc = (self.cpu.reg_read(UC_ARM_REG_LR) & ~1) - 4
            self.trace.append((pc, items))

    def _store(self, cpu, access, addr, size, value, _):
        # Direct Thumb stores to main SRAM, excluding both dedicated stacks.
        # Compare each location's entire sequence of widths and values. Stores
        # to independent globals may be scheduled in a different order.
        for name, (base, n) in self.objects.items():
            if base <= addr <= base + n - size:
                key = name, addr - base
                self.stores.setdefault(key, []).append((size, value))
                if self.trace is not None:
                    self.trace.append((cpu.reg_read(UC_ARM_REG_PC), ("store", *key, size, value)))
                return
        raise AssertionError(f"Store outside a known RAM object at {addr:#x}")

    def _mmio(self, cpu, access, addr, size, value, _):
        write = access == UC_MEM_WRITE
        check(size == 4, f"Unexpected peripheral width {size} at {addr:#x}")
        if addr == SIO + 0x100:  # Queue spinlock, uncontended.
            if write:
                self.event("unlock", value)
            else:
                self.event("lock")
                self.put(addr, 1)
        elif not write and addr in (SIO, SIO + 4):
            self.event("core_id" if addr == SIO else "gpio_get_all")
        elif not write and addr == PIO + 4:
            # One full-FIFO poll before each word, then the selected SM can write.
            self.event("tx_full", self.tx_full)
            self.put(addr, 1 << (16 + self.word("sm_di")) if self.tx_full else 0)
            self.tx_full = False
        elif write and PIO + 0x10 <= addr < PIO + 0x20:
            check(not self.tx_full, "PIO transfer before checking FIFO")
            self.event("PIO", (addr - PIO - 0x10) // 4, value)
            self.tx_full = True
        elif DMA <= addr < DMA + 0x1000 and hasattr(self, "dma"):
            self.dma(addr, write, value)
        else:
            raise AssertionError(f"Unexpected peripheral access at {addr:#x}")

    def _format(self, first, fmt):
        # AAPCS32 variadic arguments continue on the stack. The two 64-bit
        # counters in FS_INFO each start on an even word boundary.
        def arg(i):
            if i < 4:
                return self.cpu.reg_read(UC_ARM_REG_R0 + i)
            return self.word(self.cpu.reg_read(UC_ARM_REG_SP), 4 * (i - 4))

        args = []
        i = first
        for spec in re.findall(rb"%[0-9]*(llu|[usXxd])", fmt):
            if spec == b"llu":
                i += i & 1
                v = arg(i) | arg(i + 1) << 32
                i += 2
            else:
                v = arg(i)
                i += 1
                if spec == b"s":
                    v = self.string(v)
                elif spec == b"d" and v >= 1 << 31:
                    v -= 1 << 32
            args.append(v)
        return tuple(args)

    def region(self, ptr, n):
        check(0 <= n <= RING, f"Invalid memory operation length {n}")
        # Stack frame layouts differ. Bound-check temporaries and compare their
        # contents at the call boundary. Keep offsets into shared buffers.
        if self.top - 4096 <= ptr <= self.top:
            self.stack(ptr, n)
            return "stack"
        if FLASH <= ptr < SRAM:
            return "flash"
        for name, size in (("di_buffer", 0x4000), ("data_from_esp", RING), ("core1_log_slots", 840)):
            offset = ptr - self.sym[name]
            if 0 <= offset <= size - n:
                return name, offset
        raise AssertionError(f"Unknown buffer at {ptr:#x}, length {n}")

    def _common(self, name, a, b, c, d):
        if name == "__wrap_memset":
            self.event(name, self.region(a, c), b, c)
            self.put(a, bytes([b & 255]) * c)
            return a
        if name in ("__wrap_memcpy", "strncpy"):
            dst, src = self.region(a, c), self.region(b, c)
            data = self.read(b, c)
            if name == "strncpy":
                data = data.split(b"\0", 1)[0].ljust(c, b"\0")
            self.event(name, dst, src, c, data)
            self.put(a, data)
            return a
        if name.startswith("__wrap___aeabi_"):
            self.event(name, a, b)
            check(b > 0, "Unmodelled division by zero")
            q, r = divmod(a, b)
            self.cpu.reg_write(UC_ARM_REG_R1, r)
            return q
        if name == "log_buf_reserve":
            self.event(name)
            return 0 if self.queue == "exhausted" else self.log
        if name == "queue_try_add":
            self.stack(b, 4)
            check(a == self.sym["print_queue"] and self.word(b) == self.log, "Bad log queue entry")
            self.event(name, self.string(self.log))
            return 1
        if name == "__wrap_puts":
            self.event("puts", self.string(a))
            return 0
        if name == "__wrap_printf":
            fmt = self.string(a)
            args = self._format(1, fmt)
            self.event("printf", fmt, args)
        elif name == "__wrap_snprintf":
            fmt = self.string(c)
            args = self._format(3, fmt)
            check(self.log <= a <= self.log + 80 - b and b > 0, "Bad log destination")
            self.event("snprintf", a - self.log, b, fmt, args)
        else:
            raise AssertionError(f"Unmodelled helper {name}")
        text = fmt.replace(b"%llu", b"%u") % args
        if name == "__wrap_snprintf":
            self.put(a, text[:b - 1] + b"\0")
        return len(text)

    def _block(self, cpu, pc, size, _):
        # Unicorn can split a long-branch veneer at a translation page
        # boundary. Only allow the remainder of a verified veneer to run.
        if self.veneer_tail is not None:
            check((pc, size) == self.veneer_tail, f"Unexpected veneer continuation at {pc:#x}")
            self.veneer_tail = None
            return
        if self.start <= pc < self.end:
            return
        name = self.stubs.get(pc)
        if name is None:
            check(self.read(pc, len(VENEER)) == VENEER, f"Unmodelled branch to {pc:#x}")
            if size < 10:  # Through bx ip, excluding the trailing nop.
                self.veneer_tail = (pc + size, 10 - size)
            return
        check(cpu.reg_read(UC_ARM_REG_SP) % 8 == 0, f"Misaligned stack at {name}")
        check(cpu.reg_read(UC_ARM_REG_LR) & 1, f"Invalid Thumb return address at {name}")
        args = [cpu.reg_read(UC_ARM_REG_R0 + i) for i in range(4)]
        ret = (self._common if name in self.common else self.call)(name, *args)
        cpu.reg_write(UC_ARM_REG_R0, (ret or 0) & 0xffffffff)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    def execute(self, *args):
        cpu = self.cpu
        cpu.reg_write(UC_ARM_REG_SP, self.top)
        cpu.reg_write(UC_ARM_REG_LR, FLASH | 1)
        for i, v in enumerate(args):
            cpu.reg_write(UC_ARM_REG_R0 + i, v)
        for i in range(4, 12):
            cpu.reg_write(UC_ARM_REG_R0 + i, 0x52520000 + i)
        try:
            cpu.emu_start(self.start | 1, FLASH, count=100000)
            check(cpu.reg_read(UC_ARM_REG_PC) == FLASH, "Instruction budget exhausted")
            check(cpu.reg_read(UC_ARM_REG_SP) == self.top, "Stack pointer not restored")
            check(self.read(self.top - 4096, 32) == self.guard, "Stack guard overwritten")
            check(cpu.reg_read(UC_ARM_REG_PRIMASK) == 0, "Interrupts left disabled")
            for i in range(4, 12):
                check(cpu.reg_read(UC_ARM_REG_R0 + i) == 0x52520000 + i, f"Clobbered r{i}")
        except (AssertionError, UcError) as exc:
            raise AssertionError(f"{exc} at PC={cpu.reg_read(UC_ARM_REG_PC):#x}, "
                                 f"LR={cpu.reg_read(UC_ARM_REG_LR):#x}") from exc
        finally:
            # Drop references to bound methods promptly across hundreds of VMs.
            for handle in self.hooks:
                cpu.hook_del(handle)
        result = {"events": self.events, "stores": self.stores}
        if self.function != "audio_process_buffers":  # void
            result["return"] = cpu.reg_read(UC_ARM_REG_R0)
        return result
