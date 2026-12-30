"""Run the original and rebuilt disc probe and worker with simulated DI calls.

Requires Unicorn 2's big-endian PowerPC backend and llvm-nm (or --nm).
No GameCube hardware, disc images or filesystem writes are involved.
"""
import argparse
from pathlib import Path
import struct
import subprocess

from unicorn import Uc, UC_ARCH_PPC, UC_MODE_PPC32, UC_MODE_BIG_ENDIAN, UC_HOOK_CODE
from unicorn.ppc_const import UC_PPC_REG_1, UC_PPC_REG_3, UC_PPC_REG_PC, UC_PPC_REG_LR, UC_PPC_REG_MSR

from assets import original

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ORIGINAL = {name: int(addr, 16) for addr, name, size, obj in
            (row.split() for row in (HERE / "symbols.tsv").read_text().splitlines())}
ORIGINAL.update(
    buffer=0x80065c58, state=0x8005934c, error_message=0x80059348,
    output_fd=0x80059370, bytes_read=0x8005936c, bytes_written=0x80059368,
    checksum=0x80059350, disc_name=0x80065ce8, LWP_YieldThread=0x80008174,
    udelay=0x800145f8, crc32=0x8001b1e4, snprintf=0x800281d8,
    strlen=0x80024b4c, strchr=0x8001f994, rmode=0x80059344, memset=0x8001f1dc,
    memcpy=0x80023c9c, SYS_GetArena1Hi=0x8000c830, SYS_GetArena1Lo=0x8000c80c,
    PAD_ScanPads=0x8000ba3c, PAD_ButtonsDown=0x8000bba8, stpcpy=0x80023f38,
    gettime=0x8001453c, LWP_CreateThread=0x80007e08, exit=0x8002819c,
)
BUFFER = 0x80338000
RETURN = 0x80001000
BATCH = 0x14c8000


def run(image, names, case):
    cpu = Uc(UC_ARCH_PPC, UC_MODE_PPC32 | UC_MODE_BIG_ENDIAN)
    cpu.mem_map(0x80000000, 0x1800000)
    fields = struct.unpack_from(">54I", image)
    for off, base, size in zip(fields, fields[18:], fields[36:]):
        if size:
            cpu.mem_write(base, image[off:off + size])
    cpu.reg_write(UC_PPC_REG_1, 0x80200000)
    cpu.reg_write(UC_PPC_REG_LR, RETURN)
    cpu.mem_write(names["buffer"], struct.pack(">I", BUFFER))
    cpu.mem_write(names["output_fd"], b"\x07")
    cpu.mem_write(names["state"], struct.pack(">I", 4))

    menu = case.startswith("menu")
    if menu:
        cpu.reg_write(UC_PPC_REG_MSR, cpu.reg_read(UC_PPC_REG_MSR) | 0x2000)
        cpu.mem_write(names["state"], b"\0" * 4)
        cpu.mem_write(names["rmode"], struct.pack(">I", 0x80100000))
        cpu.mem_write(0x80100004, struct.pack(">HHH", 640, 480, 480))
        cpu.mem_write(names["disc_name"], b"Test (v1.03)\0")
        # A checks, Z must do nothing on Ready, X starts fallback, X dismisses.
        buttons = iter((0x100, 0, 0x10, 0x400, 0, 0, 0x400))
    reads = writes = cycles = checks = yields = 0
    logs = []

    def string(ptr):
        return bytes(cpu.mem_read(ptr, 256)).split(b"\0", 1)[0] if ptr else b""

    def word(name):
        return struct.unpack(">I", cpu.mem_read(names[name], 4))[0]

    def mock(cpu, addr, size, name):
        nonlocal reads, writes, cycles, checks, yields
        ret = 0
        if name == "PAD_ButtonsDown":
            ret = next(buttons)
        elif name == "draw_textf":
            text = string(cpu.reg_read(UC_PPC_REG_3 + 4))
            if text == b"%s":
                text = string(cpu.reg_read(UC_PPC_REG_3 + 5))
            logs.append((cpu.reg_read(UC_PPC_REG_3), cpu.reg_read(UC_PPC_REG_3 + 1), text))
        elif name == "frame_end":
            state = word("state")
            logs.append(("frame", state))
            if state == 4:
                # Model the worker completing between frames.
                crc = 0x4bb518cd if case == "menu-pass" else 0
                cpu.mem_write(names["checksum"], struct.pack(">I", crc))
                cpu.mem_write(names["state"], struct.pack(">I", 5))
            if state in (0, 7):
                cpu.reg_write(UC_PPC_REG_PC, RETURN)
                cpu.reg_write(UC_PPC_REG_3, 0)
                return
        elif name == "dvd_custom_open":
            logs.append(("open", string(cpu.reg_read(UC_PPC_REG_3)),
                         cpu.reg_read(UC_PPC_REG_3 + 1), cpu.reg_read(UC_PPC_REG_3 + 2)))
        elif name == "dvd_custom_rename":
            logs.append(("rename", string(cpu.reg_read(UC_PPC_REG_3)),
                         string(cpu.reg_read(UC_PPC_REG_3 + 1))))
        elif name == "stpcpy":
            a, b = cpu.reg_read(UC_PPC_REG_3), cpu.reg_read(UC_PPC_REG_3 + 1)
            text = string(b)
            cpu.mem_write(a, text + b"\0")
            ret = a + len(text)
        elif name == "check_disc":
            ret = 1
        elif name == "LWP_CreateThread":
            assert cpu.reg_read(UC_PPC_REG_3 + 1) == names["dump_thread"]
            logs.append(("thread", cpu.reg_read(UC_PPC_REG_3 + 4), cpu.reg_read(UC_PPC_REG_3 + 5)))
        elif name == "LWP_YieldThread":
            yields += 1
        elif name == "dvd_custom_bypass":
            cycles += 1
        elif name == "dvd_read_id":
            ret = case == "bad-id" or (case in ("batch", "write-error") and cycles == 2)
        elif name == "dvd_get_error":
            ret = case == "drive-error"
        elif name == "dvd_custom_status":
            error = case in ("write-error", "menu-open-error")
            cpu.mem_write(cpu.reg_read(UC_PPC_REG_3), struct.pack(">I8xB", int(error), 7))
        elif name == "dvd_custom_close":
            assert cpu.reg_read(UC_PPC_REG_3) == 7
            logs.append(b"closed")
        elif name == "dvd_write_chunk":
            a, b, c, d = [cpu.reg_read(UC_PPC_REG_3 + i) for i in range(4)]
            assert (a, b, c, d) == (BUFFER + writes % BATCH, writes, 0x2800, 7)
            writes += c
        elif name == "dvd_read_yield":
            a, b, c, d, e = [cpu.reg_read(UC_PPC_REG_3 + i) for i in range(5)]
            assert (a, b, c, d, e) == (BUFFER + reads % BATCH, 0x28000, 0, reads, 0)
            ret = case == "read-error" and reads == 0x50000
            reads += b
        elif name == "crc32":
            a, b, c = [cpu.reg_read(UC_PPC_REG_3 + i) for i in range(3)]
            assert (a, b, c) == (checks, BUFFER + checks * 0x28000 % BATCH, 0x28000)
            checks += 1
            ret = checks  # Sentinel instead of hashing 1.36 GiB of empty buffers.
        elif name == "backup_log":
            logs.append(string(cpu.reg_read(UC_PPC_REG_3)))
        elif name == "dvd_read":
            a, b, c, d, e = [cpu.reg_read(UC_PPC_REG_3 + i) for i in range(5)]
            assert (b, c, d, e) == (0x460, 0, 0, 0)
            cpu.mem_write(a + 6, b"\x01\x03")
            if case != "bad-magic":
                cpu.mem_write(a + 28, bytes.fromhex("c2339f3d"))
            cpu.mem_write(a + 32, b"Ab/c:*?d\0")
            cpu.mem_write(a + 0x45c, struct.pack(">I", 2 if case == "multi" else 1))
        elif name == "snprintf":
            a, b, c, d, e, f = [cpu.reg_read(UC_PPC_REG_3 + i) for i in range(6)]
            fmt = string(c)
            args = (string(d), e, f) if b"Disc" in fmt else (string(d), e)
            text = fmt % args
            cpu.mem_write(a, text[:b - 1] + b"\0")
            ret = len(text)
        elif name == "strlen":
            ret = len(string(cpu.reg_read(UC_PPC_REG_3)))
        elif name == "strchr":
            p = cpu.reg_read(UC_PPC_REG_3)
            pos = string(p).find(cpu.reg_read(UC_PPC_REG_3 + 1))
            ret = p + pos if pos >= 0 else 0
        cpu.reg_write(UC_PPC_REG_3, int(ret))
        cpu.reg_write(UC_PPC_REG_PC, cpu.reg_read(UC_PPC_REG_LR))

    if menu:
        for name in ("gfx_init memset memcpy SYS_GetArena1Hi SYS_GetArena1Lo PAD_ScanPads "
                     "PAD_ButtonsDown stpcpy gettime LWP_CreateThread check_disc draw_progress "
                     "draw_texture draw_textf frame_begin frame_end set_clear_color "
                     "dvd_custom_open dvd_custom_rename").split():
            cpu.hook_add(UC_HOOK_CODE, mock, name, names[name], names[name])
    for name in ("backup_log dvd_custom_bypass dvd_leave_bypass dvd_reset udelay dvd_read_id "
                 "dvd_get_error dvd_read dvd_read_yield dvd_custom_status dvd_write_chunk "
                 "dvd_custom_close LWP_YieldThread crc32 snprintf strchr strlen").split():
        cpu.hook_add(UC_HOOK_CODE, mock, name, names[name], names[name])
    function = "dump_thread" if case in ("batch", "read-error", "write-error", "complete") else "check_disc"
    if menu:
        function = "backup_menu"
    cpu.emu_start(names[function], RETURN, count=10000000)
    assert cpu.reg_read(UC_PPC_REG_PC) == RETURN
    if menu:
        assert ("open", b"/Test (v1.03).iso", 0, 11) in logs
        expected = {"menu-pass": b"PASS", "menu-unknown": b"FAIL/UNKNOWN",
                    "menu-open-error": b"Failed to open output file"}
        assert (150, 216, expected[case]) in logs
        assert any(item[0] == "rename" for item in logs) == (case == "menu-pass")
        if case == "menu-pass":
            assert ("rename", b"/Test (v1.03).iso", b"/Hontai Kensa Disc DOL-USA.iso") in logs
    if case == "complete":
        assert word("bytes_written") == word("bytes_read") == 0x57058000
        assert word("state") == 5 and cycles == 67 and logs[-1] == b"closed"
    if case == "batch":
        assert word("bytes_written") == word("bytes_read") == BATCH
    return (cpu.reg_read(UC_PPC_REG_3), word("state"), word("bytes_read"), word("bytes_written"),
            word("checksum"), string(word("error_message")), string(names["disc_name"]),
            reads, writes, checks, cycles, yields, logs)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nm", default="llvm-nm")
    parser.add_argument("--build", type=Path, default=ROOT / "build/backup")
    parser.add_argument("--full", action="store_true", help="also trace all 67 batches")
    args = parser.parse_args()
    stock = original(ROOT / "original/extracted/backup.dol")
    rebuilt = (args.build / "backup.dol").read_bytes()
    symbols = subprocess.check_output([args.nm, "-n", args.build / "backup.elf"], text=True)
    names = {fields[2]: int(fields[0], 16) for row in symbols.splitlines()
             if len(fields := row.split()) == 3}
    cases = ["single", "multi", "bad-id", "drive-error", "bad-magic", "read-error", "write-error", "batch"]
    cases.extend(("menu-pass", "menu-unknown", "menu-open-error"))
    if args.full:
        cases.append("complete")
    for case in cases:
        ref = run(stock, ORIGINAL, case)
        got = run(rebuilt, names, case)
        assert ref == got, (case, ref, got)
        print(f"{case} matched", flush=True)
