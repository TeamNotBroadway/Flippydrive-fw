"""Run the nine-slot audio producer with deterministic file and decoder stubs."""
from dataclasses import dataclass

from thumb import Thumb, RING, check, pattern

CHUNK = 0x1240
SLOT_BYTES = 0xff8 * 4
END = 0x30000


@dataclass(frozen=True)
class Track:
    name: str
    remaining: int = 0x10000
    free: tuple = (0,)
    start: int = 0
    repeat: bool = False
    queued: bool = False
    fd: int = 13


def tracks():
    yield Track("all-busy", free=())
    yield Track("one-free")
    yield Track("all-free", free=tuple(range(9)))
    yield Track("wrap-slots", free=(0, 2, 7, 8), start=7, fd=21)
    yield Track("stop-before-next-slot", CHUNK + 0x100, (0, 1, 7, 8), 7)
    yield Track("loop-continues", CHUNK + 0x240, (0, 1, 2, 8), 8, repeat=True)
    yield Track("next-continues", 0x240, (0, 1, 2, 8), 8, queued=True)
    yield Track("repeat-before-next", 0x540, repeat=True, queued=True)
    for left in (0, 32, 0x800, CHUNK - 32, CHUNK):
        yield Track(f"stop-{left:#x}", left, (8,), 8)
        yield Track(f"loop-{left:#x}", left, repeat=True)
        yield Track(f"next-{left:#x}", left, queued=True)


class Audio(Thumb):
    function = "audio_process_buffers"
    calls = "fileapi_read_buf adpcm_decode gc_adpcm_reset audio_set_buffer_status"

    def run(self):
        t = self.case
        initial = dict(active_fs=t.fd, dac_next=t.start, aud_addr=0x20000, aud_end=END,
                       aud_cur_start=END - t.remaining, aud_play_len=0x10000,
                       aud_cycle_start=0x20000, last_track_len=0x600,
                       next_audio_addr=0x80000 if t.queued else 0,
                       next_audio_len=0x18000 if t.queued else 0,
                       aud_mode=1, aud_running=1, aud_repeat=int(t.repeat))
        for name, value in initial.items():
            self.put(name, value)
        self.put("buf_state", bytes(0 if i in t.free else 1 + i % 2 for i in range(9)))
        self.put("decode_buffer", b"\x55" * CHUNK)
        self.put("data_from_esp", b"\x96" * RING)
        result = self.execute()
        result.update((name, self.word(name)) for name in initial)
        result["buf_state"] = self.read("buf_state", 9)
        result["decode_buffer"] = self.read("decode_buffer", CHUNK)
        result["data_from_esp"] = self.read("data_from_esp", RING)
        return result

    def call(self, name, a, b, c, d):
        if name == "fileapi_read_buf":
            check(c == self.sym["decode_buffer"] and b <= CHUNK, "Bad audio read buffer")
            self.event(name, a, b, d)
            self.put(c, pattern(b, (a >> 5) ^ (a >> 12) ^ d))
        elif name == "adpcm_decode":
            offset = b - self.sym["data_from_esp"]
            n = c // 32 * 28 * 4
            check(a == self.sym["decode_buffer"] and c <= CHUNK and
                  0 <= offset <= 9 * SLOT_BYTES - n, "Bad decoder buffer")
            data = self.read(a, c)
            self.event(name, offset, c, data)
            # Overwrite exactly the PCM bytes a real decoder would produce.
            # Keep unwritten portions visible for the terminal memset.
            self.put(b, (data * 4)[:n])
        elif name == "gc_adpcm_reset":
            self.event(name)
        elif name == "audio_set_buffer_status":
            check(a < 9, "Invalid PCM slot")
            self.event(name, a, b, self.word("aud_cur_start"), self.word("last_track_len"))
            self.put("buf_state", b, 1, a)
        else:
            raise AssertionError(f"Missing audio stub for {name}")
