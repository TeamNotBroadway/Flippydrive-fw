#!/usr/bin/env python3
"""Check the ordinary Cortex-M0 ADPCM decoder with synthetic frames in memory."""
import argparse
from pathlib import Path
import struct

from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE,
                     UC_MEM_READ, UC_MODE_MCLASS, UC_MODE_THUMB, UC_PROT_EXEC, UC_PROT_READ)
from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP,
                               UC_CPU_ARM_CORTEX_M0)

from thumb import FLASH, ROOT, SRAM, Firmware, check

FRAME = 32
SAMPLES = 28
HISTORY = ("pcm_hist_l", "pcm_hist_r")
COEFFICIENTS = ((0, 0), (60, 0), (115, -52), (98, -55))


def reference(data, history):
    """Model each channel separately with unbounded integer arithmetic."""
    channels = [[], []]
    for start in range(0, len(data) - FRAME + 1, FRAME):
        for side in (0, 1):
            header = data[start + side]
            a, b = COEFFICIENTS[(header // 16) % 4]
            divisor = 2 ** (header % 16)
            newer, older = history[side]
            for packed in data[start + 4:start + FRAME]:
                nibble = packed % 16 if side == 0 else packed // 16
                signed = (nibble + 8) % 16 - 8
                delta = (signed * 4096) // divisor
                # History holds six fractional bits. Predictor ties round up.
                whole, fraction = divmod(a * newer + b * older, 64)
                prediction = min(2097151, max(-2097152, whole + (fraction >= 32)))
                older, newer = newer, prediction + delta * 64
                channels[side].append(min(32767, max(-32768, newer // 64)))
            history[side] = newer, older
    return [sample for pair in zip(*channels) for sample in pair]


class Decoder:
    """Keep real decoder state across calls. Only the stack, histories and I/O are used."""
    def __init__(self, firmware):
        self.symbols = firmware.names
        self.src, self.capacity = firmware.objects["decode_buffer"]
        self.dst, self.space = firmware.objects["data_from_esp"]
        self.hist = [self.symbols[name] for name in HISTORY]
        self.history = [(0, 0), (0, 0)]
        cpu = self.cpu = Uc(UC_ARCH_ARM, UC_MODE_MCLASS | UC_MODE_THUMB)
        cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M0)
        image = firmware.img
        cpu.mem_map(FLASH, (len(image.data) + 4095) & ~4095, UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(FLASH, image.data)
        cpu.mem_map(SRAM, 0x42000)
        for vma, lma, size in image.ram:
            cpu.mem_write(vma, image.data[lma - FLASH:lma - FLASH + size])
        cpu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self.access,
                     begin=SRAM, end=SRAM + 0x3ffff)

    def access(self, cpu, access, addr, size, value, user):
        if any(base <= addr <= base + 8 - size for base in self.hist):
            return
        if access == UC_MEM_READ:
            check(self.src <= addr <= self.src + self.frames * FRAME - size,
                  f"Read outside complete input frames at {addr:#x}")
        else:
            check(self.dst <= addr <= self.dst + self.frames * SAMPLES * 4 - size,
                  f"Write outside PCM destination at {addr:#x}")

    def call(self, function, frames, *args):
        self.frames = frames
        cpu = self.cpu
        top = SRAM + 0x42000
        cpu.reg_write(UC_ARM_REG_SP, top)
        cpu.reg_write(UC_ARM_REG_LR, FLASH | 1)
        for index, arg in enumerate(args):
            cpu.reg_write(UC_ARM_REG_R0 + index, arg)
        cpu.emu_start(self.symbols[function] | 1, FLASH, count=500 + 10000 * frames)
        check(cpu.reg_read(UC_ARM_REG_PC) == FLASH, f"{function} exceeded instruction budget")
        check(cpu.reg_read(UC_ARM_REG_SP) == top, f"{function} did not restore SP")
        for name, addr, expected in zip(HISTORY, self.hist, self.history):
            actual = struct.unpack("<ii", cpu.mem_read(addr, 8))
            check(actual == expected, f"{name} got {actual}, expected {expected}")

    def seed(self, left, right):
        self.history = [left, right]
        for addr, pair in zip(self.hist, self.history):
            self.cpu.mem_write(addr, struct.pack("<ii", *pair))

    def reset(self):
        self.history = [(0, 0), (0, 0)]
        self.call("gc_adpcm_reset", 0)

    def decode(self, data, single=False):
        frames = len(data) // FRAME
        size = frames * SAMPLES * 4
        check(len(data) <= self.capacity and size <= self.space, "Fixture exceeds buffers")
        if data:
            self.cpu.mem_write(self.src, data)
        if size:
            self.cpu.mem_write(self.dst, b"\xa5" * size)
        expected = reference(data, self.history)
        if single:
            check(len(data) == FRAME, "Expected one complete frame")
            self.call("adpcm_decode_frame", 1, self.src, self.dst)
        else:
            self.call("adpcm_decode", frames, self.src, self.dst, len(data))
        if not size:
            return []
        actual = struct.unpack(f"<{len(expected)}h", self.cpu.mem_read(self.dst, size))
        for i, (got, want) in enumerate(zip(actual, expected)):
            check(got == want, f"Sample {i // 2} channel {i % 2} got {got}, expected {want}")
        return list(actual)


def run(vm):
    # All four filters and all sixteen scales on each channel. Each frame
    # covers every nibble on both sides, with nonzero reserved header bits.
    frames = [bytes([0xc0 | n, 0xc0 | (63 - n), 0xde, 0xad]) +
              bytes(((i * 5 + n) % 16) + 16 * ((i * 7 - 3 * n) % 16) for i in range(SAMPLES))
              for n in range(64)]
    vm.seed((12345, -23456), (-45678, 56789))
    vm.reset()
    split = []
    for n, frame in enumerate(frames):
        try:
            split.extend(vm.decode(frame, single=True))
        except AssertionError as exc:
            raise AssertionError(f"Mode {n:#04x} / {63 - n:#04x} failed: {exc}") from exc
    vm.reset()
    clean = b"".join(bytes([n, 63 - n, 0, 0]) + frame[4:] for n, frame in enumerate(frames))
    check(vm.decode(clean) == split, "Batch and split calls differ after clearing reserved bits")
    # A complete 0x1240-byte read and partial final frames, including no input.
    vm.decode(b"".join(frames * 3)[:0x1240])
    for length in range(3 * FRAME):
        vm.decode(clean[32 * FRAME:32 * FRAME + length])

    # Predictor 2 produces 63.5 and -0.5 at the center pair, with adjacent
    # cases one sixty-fourth below and above both rounding boundaries.
    for left, right, first in (((29, -14), (-3, -6), [0, -1]),
                               ((48, 28), (16, 36), [1, 0]),
                               ((67, 70), (35, 78), [1, 0])):
        vm.seed(left, right)
        check(vm.decode(b"\x20\x20" + bytes(30))[:2] == first, "Predictor rounding")

    vm.reset()
    tiny = vm.decode(b"\x0f\x0f\0\0" + b"\xf7" * SAMPLES)
    check(tiny[:2] == [0, -1], "Expected signed floor division at scale 15")
    vm.reset()
    saturated = vm.decode(b"\x10\x10\0\0" + b"\x87" * SAMPLES)
    check(saturated[-2:] == [32767, -32768], "Expected clipping on both channels")
    check(vm.history == [(3932159, 3932159), (-4194304, -4194304)],
          "Expected both predictor limits and pre-clipping histories")
    decay = b"\x10\x10" + bytes(30)
    check(any(vm.decode(decay)), "Missing carry from clipped frame")
    vm.reset()
    check(not any(vm.decode(decay)), "Reset left stale history")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT / "build/source/main-ode")
    base = parser.parse_args().source / "flippydrive-main-ode"
    try:
        firmware = Firmware(base.with_suffix(".bin"), base.with_suffix(".elf"))
        run(Decoder(firmware))
    except (OSError, KeyError, struct.error, AssertionError, UcError) as exc:
        raise SystemExit(f"ADPCM test failed: {exc}") from exc
    print("ADPCM passed all 64 modes per channel, rounding, clipping, history, reset and frame bounds")


if __name__ == "__main__":
    main()
