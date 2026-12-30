# main-ODE Thumb comparisons

These tests execute FlippyDrive 1.4.6 firmware in Unicorn's Cortex-M0 backend.
Three entry points have differential tests. Two additional suites check the
file API and audio decoder against independent expectations. All use synthetic
data and emulated devices.

The ordinary 1.4.6 image already matches the release byte for byte. The
differential suite checks its fixtures against known outcomes and provides
regression cases for later edits. The file comparison establishes the match.

## Run

Run [the full comparison](../../docs/BUILD.md#setting-up-a-new-checkout)
in Linux or WSL first. Run the following from the repository root with
Python 3 and Unicorn 2.1.4. Windows Python can use the files copied by the WSL
build. The test needs no cross-toolchain on its own PATH.

```sh
python -B main-ode/tests/test_thumb.py
python -B main-ode/tests/test_thumb.py --case cmd_ipc --list
python -B main-ode/tests/test_thumb.py --case audio_process_buffers/one-free/core0 --trace
python -B main-ode/tests/test_thumb.py --case cmd_ipc/readdir-net-failure/core0
python -B main-ode/tests/test_thumb.py --case di_stream_net/cache-cross-end
python -B main-ode/tests/test_fileapi.py
python -B main-ode/tests/test_adpcm.py
```

`--case` filters by substring. `--trace` prints both event sequences,
including the caller's Thumb instruction address for each external call.
It abbreviates long buffers for display. Comparisons use the complete buffers.
Exit status 0 means all selected comparisons matched. Status 1 indicates
a difference or an emulation failure. Status 2 indicates a bad selection or
missing or inconsistent build inputs.

## Inputs

| Role | Default path |
| --- | --- |
| Reference code and data | `original/extracted/flippydrive-main-ode.bin` |
| Reference symbols | `build/exact-main-ode/exact.elf` |
| Ordinary C compiler and linker output | `build/source/main-ode/flippydrive-main-ode.{elf,bin}` |

Use `--source DIR` for a separate ordinary build directory and
`--exact-elf FILE` for a separate reference symbol map. The runner checks the
release SHA-256, each ELF's loadable bytes against its binary, and the ordinary
ELF's Thumb entry point. It loads both binaries using their own startup RAM copy
tables. [rp_exact.py](../../tools/rp_exact.py) provides the read-only image and
ELF parsers. The test does no reconstruction or relinking.

The exact ELF provides labels for the original code. When a reference BSS
label is unavailable, [thumb.py](thumb.py) reads the corresponding pointer
from a documented 1.4.6 literal pool. All C addresses come from the ordinary
ELF, including local symbols. The top-level `build/flippydrive-main-ode.bin`
is a copy of the ordinary binary. The runner needs the ELF alongside it,
so use the pair in `build/source/main-ode/`.

## Coverage

Each input runs on core 0, on core 1 with a log slot, and on core 1 with either
a wrapped full queue or a failed log allocation. The latter two variants use a
zeroed stack. The first two use `0xa5` to expose unwritten bytes in requests and
replies.

| Entry in 1.4.6 | Inputs | Comparisons | Observations |
| --- | ---: | ---: | --- |
| [cmd_ipc](ipc_cases.py) at `0x2000178c` | 74 | 296 | All 19 implemented subcommands and the 13 unused selectors. Includes network and flash handles, directory and configuration errors, write boundaries, file metadata, and each PIO word and GPIO sample. |
| [di_stream_net](stream_cases.py) at `0x20004884` | 42 | 168 | Direct and cached reads, partial hits, refills, readahead limits, split and join, QSPI packets, mutex ordering, DMA register writes and polling, ring contents and transmitted bytes. |
| [audio_process_buffers](audio_cases.py) at `0x100816b8` | 23 | 92 | Nine-slot order, occupied slots, wraparound, partial and exact ends, repeat and next-track transitions, file handle, decoder offsets, zero fills and final playback state. |

The comparison includes ordered helper calls, arguments, formatted log inputs,
queue contents, exposed buffers, selected globals and integer return values.
For each direct Thumb store to main SRAM, the harness checks the target symbol,
offset, width and value. It compares the sequence at each location separately.
The trace shows the full interleaving across locations. Shared pointers are
compared as symbols and offsets. Stack temporaries are bounds-checked and
compared by content. The test checks the return PC, stack
pointer, interrupt mask and callee-saved registers for each run. It also checks
the reference PIO counts, transmitted data against the requested synthetic file
slice, and audio reads against the mounted handle.

A compiler-inlined memory copy can produce the same payload as an out-of-line
`memcpy`. The call trace still flags the difference. An unexpected branch,
unknown peripheral access, store outside a known RAM object or exhausted
instruction budget fails the case.

## Independent tests

[test_fileapi.py](test_fileapi.py) runs the request helpers and their real
submit loop with an in-memory QSPI endpoint. It checks the bytes on the wire,
lengths, reply handling and interaction with pending streaming data.
[test_adpcm.py](test_adpcm.py) compares decoded PCM and predictor state with
a Python model for all 64 modes per channel, including rounding boundaries,
clipping, history across frames, reset and partial inputs. Both need only the
ordinary main-ODE ELF and binary from `tools/build_from_source.sh`.

## Differential test limits

Only the named entry and linker veneers run as firmware instructions.
Request helpers, FatFs, the INI parser, logging, division, memory routines,
ADPCM decoding, clocks, watchdog and device calls have deterministic models.
The audio stub writes a recognisable pattern of the expected decoded length.
DMA input is capped at 16 KiB per call and asynchronous data becomes visible at
the simulated wait. A selected mutex acquisition can change audio state to
exercise cache transitions. No two cores or real interrupts run concurrently.

These checks establish agreement on the specified inputs. Hardware timing,
the behavior of the stubbed functions, other firmware paths and machine-code
identity require separate verification.
