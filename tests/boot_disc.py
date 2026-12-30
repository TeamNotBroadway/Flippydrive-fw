"""Run the RP2040 side of the disc interface on the ordinary 1.4.6 link."""
from pathlib import Path
import struct
import sys

from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_MODE_MCLASS, UC_MODE_THUMB, UC_HOOK_CODE,
                     UC_HOOK_MEM_WRITE, UC_PROT_READ, UC_PROT_EXEC)
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_M0, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP)

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from analyze_named import elf32, paths, release_image

FLASH = 0x10000000
STACK = 0x20041000
PIO = 0x50200000
SIO = 0xD0000000
SM = 2


class BootDisc:
    def __init__(self):
        raw = release_image("bootloader")
        _, loads, symbols, _ = elf32(paths("bootloader")[2].read_bytes(), arm=True)
        self.symbol = {name: address for address, name, _ in symbols}
        self.disc = raw[0x2D0:0x2D0 + 0x258F4]
        self.fifo = bytearray()
        self.pins = []
        self.reset_after = None
        cpu = self.cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M0)
        cpu.mem_map(FLASH, 0x41000, UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_map(0x20000000, 0x42000)
        cpu.mem_map(PIO, 4096)
        cpu.mem_map(SIO, 4096)
        cpu.mem_write(FLASH, raw)
        for address, origin, data in loads:
            if data != raw[origin - FLASH:origin - FLASH + len(data)]:
                raise ValueError("bootloader ELF and release binary disagree")
            if origin != address:
                cpu.mem_write(address, data)
        cpu.mem_write(self.symbol["sm_di"], struct.pack("<I", SM))
        cpu.mem_write(SIO, struct.pack("<I", 1))  # core 1
        cpu.mem_write(SIO + 4, struct.pack("<I", 1 << 26))  # RESET is high
        cpu.hook_add(UC_HOOK_MEM_WRITE, self._transmit, begin=PIO, end=PIO + 4095)
        for name in ("cdc_printf", "expander_set", "sleep_ms"):
            pc = self.symbol[name]
            cpu.hook_add(UC_HOOK_CODE, self._external, name, begin=pc, end=pc)

        # Run the command constructors from .init_array, in link order.
        table = cpu.mem_read(self.symbol["__init_array_start"] + 4, 9 * 4)
        for code, function in zip((0xE0, 0xE3, 0x12, 0xAB, 0xA8, 0xDC, 0xE4, 0xB4, 0xB3),
                                  struct.unpack("<9I", table)):
            if function != (self.symbol[f"register_{code:02x}"] | 1):
                raise ValueError(f"unexpected DI constructor for {code:#x}")
            self.call(function)

    def _external(self, cpu, pc, size, name):
        if name == "expander_set":
            self.pins.append((cpu.reg_read(UC_ARM_REG_R0), cpu.reg_read(UC_ARM_REG_R1)))
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    def _transmit(self, cpu, access, address, width, value, _):
        if address != PIO + 16 + 4 * SM or width != 4:
            raise AssertionError(f"unexpected PIO access at {address:#x}")
        self.fifo.extend(struct.pack("<I", value))
        if self.reset_after == len(self.fifo):
            cpu.mem_write(SIO + 4, bytes(4))

    def call(self, function, *args):
        cpu = self.cpu
        cpu.reg_write(UC_ARM_REG_SP, STACK)
        cpu.reg_write(UC_ARM_REG_LR, FLASH | 1)
        for i, arg in enumerate(args):
            cpu.reg_write(UC_ARM_REG_R0 + i, arg)
        try:
            cpu.emu_start(function | 1, FLASH, count=2_000_000)
        except UcError as exc:
            raise AssertionError(f"Thumb failure at {cpu.reg_read(UC_ARM_REG_PC):#x}: {exc}") from exc
        if cpu.reg_read(UC_ARM_REG_PC) != FLASH or cpu.reg_read(UC_ARM_REG_SP) != STACK:
            raise AssertionError(f"Thumb routine at {function:#x} did not return cleanly")
        return cpu.reg_read(UC_ARM_REG_R0)

    def command(self, op, b=0, c=0):
        self.fifo.clear()
        result = self.call(self.symbol["di_dispatch"], op << 24, b, c)
        if result:
            raise AssertionError(f"unhandled DI command {op:#x}")
        return bytes(self.fifo)

    def read(self, offset, length):
        if offset % 4:
            raise ValueError("DI offsets use words")
        return self.command(0xA8, offset // 4, length)
