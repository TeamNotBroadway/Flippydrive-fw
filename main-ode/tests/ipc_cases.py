"""DI IPC commands, simulated request helpers and the FatFs ABI used by 1.4.6."""
from dataclasses import dataclass
import struct

from thumb import Thumb, RING, check, pattern

FLASH_FD = 64
MAGIC = 0xaa55f641
FILE_SIZE = 0x100123456
PATH = b"/games/Disc 1.iso"
CONFIG = b"[network]\nserver=test.invalid\n\0"


@dataclass(frozen=True)
class Command:
    name: str
    sub: int
    fd: int = 13
    address: int = 0x87654321
    size: int = 0x1234
    flags: int = 0
    kind: int = 0
    opened: bool = False
    fail: str = ""
    eof: bool = False
    delay: bool = False
    pending_error: bool = False
    long_name: bool = False
    server: bool = False


def commands():
    yield Command("status-net", 0)
    yield Command("status-no-delay", 0, flags=4)
    yield Command("status-flash", 0, FLASH_FD)
    yield Command("status-flash-write", 0, FLASH_FD, flags=8)
    yield Command("mount-new", 1, 21, pending_error=True)
    yield Command("mount-same", 1)
    yield Command("reload-server", 2, size=len(CONFIG), server=True)
    yield Command("reload-no-server", 2, size=29)
    yield Command("reload-parse-failure", 2, size=37, fail="ini_parse_string")
    yield Command("reload-open-failure", 2, fail="fileapi_status")
    yield Command("reload-limit", 2, size=RING)
    yield Command("reload-too-large", 2, size=RING + 1)
    yield Command("net-status", 3)
    yield Command("reset-invalid", 5)
    yield Command("reset", 5, address=MAGIC)
    yield Command("fs-info", 6)
    yield Command("mkdir", 7, kind=1)
    yield Command("read-net", 8, delay=True)
    yield Command("read-net-failure", 8, fail="di_stream_net")
    yield Command("read-invalid", 8, 0, pending_error=True)
    yield Command("read-flash", 8, FLASH_FD)
    yield Command("read-seek-failure", 8, FLASH_FD, fail="f_lseek", delay=True)
    for n in (0, 1, 31, 32, 33, 0x3fe0, 0x3fe1, 0xffffffff):
        yield Command(f"write-net-{n:#x}", 9, size=n)
    yield Command("write-flash", 9, FLASH_FD, size=77)
    yield Command("write-flash-max", 9, FLASH_FD, size=0x4000)
    yield Command("write-seek-failure", 9, FLASH_FD, fail="f_lseek")
    yield Command("write-flash-failure", 9, FLASH_FD, fail="f_write")
    yield Command("open", 10, flags=8)
    yield Command("open-no-cache", 10, flags=7, long_name=True)
    yield Command("close-net", 11)
    yield Command("close-flash", 11, FLASH_FD)
    yield Command("close-flash-error", 11, FLASH_FD, fail="f_close")
    yield Command("unlink", 14, long_name=True)
    yield Command("readdir-net", 15)
    yield Command("readdir-net-failure", 15, fail="fileapi_readdir")
    yield Command("readdir-flash", 15, FLASH_FD)
    yield Command("readdir-open", 15, FLASH_FD, opened=True, kind=1)
    yield Command("readdir-eof", 15, FLASH_FD, opened=True, eof=True)
    yield Command("readdir-error", 15, FLASH_FD, fail="f_readdir")
    yield Command("readdir-error-empty", 15, FLASH_FD, fail="f_readdir", eof=True)
    yield Command("readdir-root-error", 15, FLASH_FD, fail="f_opendir")
    yield Command("flash-open", 17, FLASH_FD)
    yield Command("flash-create", 17, FLASH_FD, flags=8, long_name=True)
    yield Command("flash-open-error", 17, FLASH_FD, fail="f_open")
    yield Command("flash-opendir", 17, FLASH_FD, kind=1)
    yield Command("flash-reopen-dir", 17, FLASH_FD, kind=1, opened=True)
    yield Command("flash-opendir-error", 17, FLASH_FD, kind=1, opened=True, fail="f_opendir")
    yield Command("flash-invalid-type", 17, FLASH_FD, kind=2)
    yield Command("flash-unlink", 18, FLASH_FD)
    yield Command("flash-unlink-error", 18, FLASH_FD, fail="f_unlink")
    yield Command("rename", 19, long_name=True)
    yield Command("presence", 20)
    yield Command("remote", 21)
    yield Command("net-disable", 24)
    for sub in (4, 12, 13, 16, 22, 23, *range(25, 32)):
        yield Command(f"unused-{sub}", sub, pending_error=sub == 31)


class IPC(Thumb):
    function = "cmd_ipc"
    calls = """io_expander_put fileapi_is_external_fd fileapi_is_fd_present id_bitmap_set id_bitmap_test
               fileapi_status fileapi_open fileapi_close fileapi_cache_invalidate fileapi_write_config fileapi_rename
               fileapi_net_presence fileapi_net_remote fileapi_unlink fileapi_mkdir fileapi_write fileapi_readdir
               fileapi_net_status fileapi_net_disable fileapi_fs_info ini_parse_string fileapi_read_buf
               di_blocking_recv di_stream_net di_stream_file di_error sleep_us busy_wait_ms
               watchdog_reboot f_open f_close f_lseek f_write f_unlink f_opendir
               f_readdir f_closedir"""

    def run(self):
        t = self.case
        self.put("active_fs", 13)
        self.put("di_fs", 27)
        self.put("sm_di", 2)
        self.put("di_error_status", 0x31100 if t.pending_error else 0)
        # STATUS consults the current medium. For the other commands seed the
        # opposite value so a missed transition remains visible.
        network = t.fd != FLASH_FD
        self.put("link_stream_active", int(network if t.sub == 0 else not network), 1)
        self.put("dir_open", int(t.opened), 1)
        self.put("fs_result", 9, 1)
        self.put("di_file_size", FILE_SIZE, 8)
        self.put("di_file", 2 if t.flags & 8 else 1, 1, 0x30)
        self.put("msg_cfg", 0x80, 1, 32)
        self.put("res_ini", 0xdecafbad)
        self.put("ipc_cfg_dirty", int(t.sub == 2), 1)
        self.put("cache_disabled", int(t.sub == 10), 1)
        self.put("di_buffer", b"\x96" * 0x4000)
        self.put("fid_bitmap", 1 << (t.fd & 7) if t.delay else 0, 1, t.fd >> 3)
        if t.flags & 4:
            self.put("fid_bitmap", 0xff, 1, 23 >> 3)
        # Nonzero discarded bits test the low-five-bit mask and handle extraction.
        command = 0xb5000000 | (t.fd << 16) | 0x1aa0 | t.sub
        result = self.execute(command, t.address, t.size)
        for name in ("active_fs", "di_fs", "di_error_status", "res_ini"):
            result[name] = self.word(name)
        for name in ("fs_result", "dir_open", "link_stream_active", "cache_disabled", "ipc_cfg_dirty"):
            result[name] = self.read(name, 1)[0]
        for name, n in (("di_buffer", 0x4000), ("di_file_size", 8), ("fid_bitmap", 32),
                        ("msg_cfg", 256), ("di_file", 0x1050), ("di_dir", 0x50)):
            result[name] = self.read(name, n)
        if t.sub == 2:
            result["data_from_esp"] = self.read("data_from_esp", RING)
        return result

    def receive(self, length, offset):
        t = self.case
        check(length + offset <= 0x4000, "DI receive outside di_buffer")
        src = bytearray(pattern(length, 67))
        if t.sub in (7, 10, 14, 17, 18, 19):
            for i in range(0, length, 288):
                name = b"/" + bytes([65 + i // 288]) * 255 if t.long_name else PATH + b"\0"
                src[i:i + len(name)] = name
                src[i + 256:i + 258] = bytes([t.kind, t.flags])
        self.put("di_buffer", bytes(src), offset=offset)

    def call(self, name, a, b, c, d):
        t = self.case
        error = 6 if name == t.fail else 0
        if name in ("f_open", "f_close", "f_lseek", "f_write"):
            check(a == self.sym["di_file"], f"{name}: wrong FIL")
        if name in ("f_opendir", "f_readdir", "f_closedir"):
            check(a == self.sym["di_dir"], f"{name}: wrong DIR")
        if name == "di_blocking_recv":
            self.event(name, a, b)
            self.receive(a, b)
        elif name == "fileapi_is_fd_present" or name == "fileapi_is_external_fd":
            self.event(name, a)
            return int(a != (0 if name == "fileapi_is_fd_present" else FLASH_FD))
        elif name in ("id_bitmap_test", "id_bitmap_set"):
            check(a <= 255, f"Bitmap index {a} out of range")
            pos, bit = a >> 3, 1 << (a & 7)
            v = self.read("fid_bitmap", 1, pos)[0]
            if name == "id_bitmap_test":
                self.event(name, a)
                return int(bool(v & bit))
            self.event(name, a, b)
            self.put("fid_bitmap", v | bit if b else v & ~bit, 1, pos)
        elif name in ("fileapi_open", "fileapi_unlink", "fileapi_mkdir", "fileapi_rename",
                      "fileapi_net_presence", "fileapi_net_remote"):
            n = {"fileapi_rename": 608, "fileapi_net_presence": 288, "fileapi_net_remote": 64}.get(name, 320)
            self.event(name, self.stack(a, n))
        elif name == "fileapi_write":
            check(a == self.sym["di_buffer"], "fileapi_write: wrong DI buffer")
            self.event(name, b, self.read(a, 0x4000))
        elif name == "fileapi_status":
            self.stack(a, 32)
            self.event(name, b)
            size = t.size if t.sub == 2 else FILE_SIZE
            self.put(a, struct.pack("<IQBB", error, size, 23, t.flags) + pattern(18))
        elif name == "fileapi_readdir":
            self.stack(a, 288)
            self.event(name, b)
            self.put(a, PATH + b"\0" + pattern(287 - len(PATH)))
            self.put(a, error, offset=274)
        elif name in ("fileapi_net_status", "fileapi_fs_info"):
            n = 160 if name == "fileapi_net_status" else 32
            self.stack(a, n)
            self.event(name)
            self.put(a, pattern(n, 19))
        elif name == "fileapi_read_buf":
            check(c == self.sym["data_from_esp"] and b <= RING, "Bad config read destination/length")
            self.event(name, a, b, d)
            self.put(c, CONFIG[:b].ljust(b, b"\0"))
        elif name == "ini_parse_string":
            check(a == self.sym["data_from_esp"] and b == (self.sym["config_ini_handler"] | 1),
                  "Wrong INI input or callback")
            self.event(name, self.string(a), c)
            self.put("res_ini", 0x12345678)
            if t.server:
                self.put("msg_cfg", b"test.invalid\0", offset=195)
            return -error
        elif name == "fileapi_write_config":
            check(a == self.sym["msg_cfg"], "Wrong config pointer")
            self.event(name, self.read(a, 256))
        elif name == "f_open":
            self.event(name, self.string(b), c)
            if not error:
                self.put(a, FILE_SIZE + 0x3344, 8, 0x10)
                self.put(a, c, 1, 0x30)
        elif name == "f_opendir":
            self.event(name, self.string(b))
        elif name == "f_unlink":
            self.event(name, self.string(a))
        elif name == "f_readdir":
            self.stack(b, 282)
            self.event(name)
            # FatFs FILINFO: FSIZE_t, date, time, attributes, altname[13], fname.
            entry = struct.pack("<QHHB13x", FILE_SIZE, 0x5658, 0x3910, 0x21 | (t.kind << 4))
            self.put(b, entry + (b"" if t.eof else PATH) + b"\0")
        elif name == "f_lseek":
            self.event(name, c | (d << 32))  # 64-bit FSIZE_t skips r1.
        elif name == "f_write":
            check(b == self.sym["di_buffer"] + 32 and c <= 0x3fe0, "Bad f_write buffer/length")
            self.stack(d, 4)
            self.event(name, c, self.read(b, c))
            self.put(d, 0 if error else c)
        elif name == "di_error":
            self.event(name, a)
            self.put("di_error_status", a)
        elif name == "di_stream_net":
            self.event(name, a, b, c, d)
        elif name == "watchdog_reboot":
            self.event(name, a, b, c)
        elif name in ("io_expander_put", "sleep_us"):
            self.event(name, a, b)
        elif name in ("di_stream_file", "busy_wait_ms", "fileapi_close"):
            self.event(name, a)
        elif name in ("f_close", "f_closedir", "fileapi_cache_invalidate", "fileapi_net_disable"):
            self.event(name)
        else:
            raise AssertionError(f"Missing IPC stub for {name}")
        return error if name.startswith("f_") or name == "di_stream_net" else 0
