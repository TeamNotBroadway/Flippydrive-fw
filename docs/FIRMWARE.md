# Following a request through FlippyDrive 1.4.6

Start with the [address index](BUILD.md#source-index) when working from
a program counter. Choose the image first. For example, both ARM programs
copy code to `0x200000c0` at startup. Their flash addresses differ, and
the same SRAM address can have different meanings before and after boot.

## Boot and the menu disc

1. The [bootloader entry](../bootloader/boot.c) brings up the board, starts
   the second core, mounts the internal FatFs volume and scans for boot
   options. [Core 1](../bootloader/app_d.c) handles the console's disc
   interface (DI) requests while core 0 handles boot and update state.
2. The console initially sees a small [GameCube disc](../gamecube/disc/).
   The built image is linked into [the bootloader](../bootloader/flash_blob.S)
   at `0x100002d0`. The [apploader](../gamecube/apploader/ppc/apploader/apploader.c)
   loads [main.dol](../gamecube/stub/source/main.c), which expands the
   boot menu. The [menu code](../gamecube/payload/source/main.c) handles
   progress display, boot selection and application loading.
3. Bootloader commands `0xb3` and `0xb4` expose the DOL list and status
   block. The inquiry handler signals an update request, direct boot or
   ESP readiness. See [the registration table](../bootloader/di.c) and
   [the handlers](../bootloader/app_d.c).
4. For an update, `fetch_update` and `update_and_boot` in
   [boot.c](../bootloader/boot.c) coordinate the file transfer and progress
   display. [install_update](../bootloader/fs.c) reads the FPK1 entry table
   and each FIM1 header. The chip field chooses an RP2040 image, ESP32 image
   or filesystem entry. [update.c](../bootloader/update.c) implements those
   three operations. The ESP32 payloads remain opaque throughout the rebuild.
5. Both normal handoff paths call [launch_app](../bootloader/launch.c)
   with flash offset `0x80000`. The main firmware has its own vector table
   at `0x10080000`.

## The two cores in main-ODE

[Core 0](../main-ode/main.c) initializes GPIO, the I²C expander, USB logging,
QSPI and the local filesystem. It launches `di_worker` and then drains
[the log queue](../main-ode/log.c), advances pending reads, services audio,
and monitors bus ownership. The two cores use the same log API. Core 1
formats a message in a pooled slot and queues it for core 0 to print.

[Core 1](../main-ode/di.c) configures DMA interrupts and PIO and reads
three 32-bit command words. `di_perform_command` looks up the top byte of
word A in a 256-entry callback table. Constructors in
[di_init.c](../main-ode/di_init.c) and [audio.c](../main-ode/audio.c)
populate that table. An unregistered command returns a zero reply and is
logged. The active handlers share [wire definitions](../main-ode/flippy.h).

| DI byte | Operation | Implementation |
|---|---|---|
| `12`, `e0`, `e3` | Inquiry, request error and stop motor | [diskio.c](../main-ode/diskio.c) |
| `a8`, `ab`, `df` | Read, seek and WKF | [cmd.c](../main-ode/cmd.c) |
| `b5` | File, configuration and service commands | [ipc.c](../main-ode/ipc.c) |
| `dc` | Bus bypass | [bypass.c](../main-ode/bypass.c) |
| `e1`, `e2`, `e4` | Audio stream, status and configuration | [audio.c](../main-ode/audio.c) |

## A disc read

For `0xa8`, word B is a **word offset**. The handler multiplies it by
four to get a byte address. It rounds the length down to a multiple of
32 and substitutes the active handle for handle zero. Handle 64 selects
the internal FatFs file. Other nonzero handles use the external file API.
[The handle bitmap](../main-ode/handles.c) controls the short per-read delay.

- [Internal reads](../main-ode/drive_file.c) use 512-byte chunks. If a
  successful read returns zero bytes, the code supplies zeros. DMA sends
  the data to the PIO transmit FIFO.
- [External reads](../main-ode/stream.c) either alternate between two 16 KiB
  DMA buffers or read through a cache. The cache tracks its base, the end
  requested from the peer (`wr`), and the end received (`rd`). Sequential
  reads increase readahead within a bounded window. Audio changes the space
  available to the cache.
- [QSPI](../main-ode/qspi.c) uses three state machines on PIO1.
  [The DMA interrupt](../main-ode/dma_irq.c) dispatches audio and DI
  completions. [The GPIO handler](../main-ode/drive_irq.c) handles bus
  direction changes, breaks and resets.

## File API and configuration

`cmd_ipc` starts at `0x2000178c` and occupies 7,768 bytes. The low five bits
of word A select the command. Bits 16–23 hold the handle where applicable.
The compiler emits 25 jump-table entries at `0x10093c94`, including entries
that lead to the default case. Selectors above 24 also take the default.
The table below uses decimal subcommand numbers.

| Selector | Operation | What to follow |
|---|---|---|
| 0, 1 | Status and mount | Status words, active handle and second disc handle |
| 2 | Reload configuration | [INI reader](../main-ode/ini.c) and [configuration callback](../main-ode/config.c) |
| 3, 20, 21, 24 | Network status, presence, remote and disable | [File API requests](../main-ode/fileapi.c) |
| 5 | Reset | [GameCube return stub](../gamecube/stub-bin/main.c) and the acknowledgement in [ipc.c](../main-ode/ipc.c) |
| 6 | Filesystem information | Packed size and free-space reply in [flippy.h](../main-ode/flippy.h) |
| 7, 10, 11, 14, 15, 19 | Create directory, open, close, unlink, read directory and rename | File API requests and the local directory state |
| 8, 9 | Read and write | Byte addresses, DI buffer and local or external file operations |
| 16 | Set configuration | The selector is defined in the protocol and sent to the ESP by the reload path. There is no matching inbound switch case. |
| 17, 18 | Open or unlink in internal flash | FatFs calls in [ipc.c](../main-ode/ipc.c) |

The [request helpers](../main-ode/fileapi.c) send a 32-byte header and
operation-specific data. They take the link mutex before the flash mutex,
drain any outstanding receive data and read the reply in chunks. The
[GameCube client](../gamecube/payload/source/cubeboot/flippy_sync.c)
provides the other side of several calls. The visible protocol establishes
how the RP2040 talks to the ESP32. It does not reveal the implementation
inside the encrypted ESP32 program.

## Streaming audio

[The decoder](../main-ode/adpcm.c) reads a 32-byte frame containing 28
stereo sample pairs. Left and right predictors keep independent histories.
[The audio worker](../main-ode/audio.c) fills nine PCM slots, tracks repeat
and next-track transitions, and feeds a pair of chained DMA channels.
[The PIO program](../main-ode/ai.pio) shifts the words out on the audio bus.
The other PIO sources implement [DI](../common/di.pio),
[QSPI](../common/qspi.pio) and [bypass](../main-ode/bypass.pio).

## Known release behavior

These observations come from the matching 1.4.6 code. Their effects on
physical hardware remain untested. They matter when interpreting logs or
deciding what to change in a separate, nonmatching build.

| Path | Observed behavior |
|---|---|
| [Bootloader installer](../bootloader/fs.c) | Each image-header read in the install loop passes a null byte-count pointer to FatFs, which writes through that argument. The installer ignores the RP2040 programming return value, so a completion message alone cannot confirm success. |
| [Local file streaming](../main-ode/drive_file.c) | A failed file read exits before the normal DMA cleanup. |
| [File requests](../main-ode/fileapi.c) | A failed link transmission can return without filling in the reply for the caller. |
| [Status and configuration](../main-ode/ipc.c) | The flash status path fills only part of its reply. The configuration path rounds the read length up to four bytes and does not append a string terminator before parsing. |
| [Boot menu](../gamecube/payload/source/main.c) | If a requested flash file fails to open, the message uses the empty local path buffer. |
| [Disc backup](../gamecube/backup/README.md) | The rename request drops the old path and puts the new name in the first entry. The worker also has unusual error handling for read and write failures. |
| [Return stub](../gamecube/stub-bin/start.S) | The second reset write uses the value left in register `r3` after `_memset`. |

## Checking behavior

The [integration tests](../tests/README.md) pass the GameCube apploader's
requests to the actual RP2040 disc handler in emulation. They also check
both gzip loaders, the Swiss XZ loader, IPC exchanges and the bootloader's
view of the recovery filesystem.

The [ARM tests](../main-ode/tests/README.md) exercise the IPC, streaming,
audio and packet paths without external hardware. The
[PowerPC tests](../gamecube/backup/README.md) cover the backup menu,
disc identification and dump worker. The full linked comparisons include
code, literal pools, strings, initialized data, alignment and padding.
Names and C types can be inferred in several ways even when every byte agrees.
