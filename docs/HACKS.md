# Reproducing the 1.4.6 binaries

A byte match fixes the instructions and data that reached the device.
Several choices in the build can produce those same bytes. Function names,
file boundaries, control-flow hints and the original source spelling are
reconstructions. The [source index](BUILD.md#source-index)
and [behavior walkthrough](FIRMWARE.md) are the starting points for edits.

## RP2040 image layout

- Both linker scripts put `.image_header` after `.reset`. The bootloader
  includes boot2, starts at `0x10000000` and uses the SDK's copy-to-RAM
  layout. Main-ODE has its own vectors at `0x10080000`. Boot transfers
  control using offset `0x80000`. See [launch.c](../bootloader/launch.c)
  and the [boot](../bootloader/memmap_bootloader.ld) and
  [main](../main-ode/memmap_main_ode.ld) linker scripts.
- [flash_blob.S](../bootloader/flash_blob.S) puts the rebuilt GameCube disc
  at `0x100002d0`, at the front of the binary information region. Its
  length, `0x258f4`, is stored at `0x10025bd0` after 16-byte alignment.
  The input is the product of [gamecube/disc](../gamecube/disc/).
- The linker sorts `.bss` subsections by alignment, then name. Inferred
  identifiers therefore affect pointer literals in the program. The
  reconstructed order matches all 99 bootloader and 132 main-ODE BSS
  subsections checked by [bssorder.py](../tools/bssorder.py). The named
  address check covers 102 bootloader and 135 main-ODE symbols. The DI and
  ESP receive buffers need 8-byte alignment. `dir_bootloader` uses 4.
- The last constructor in each image stores the system clock rate. Both
  builds use [common/sysclk.c](../common/sysclk.c) for it. The name
  `SystemCoreClock` is inferred.
- The SDK's assembler builds all seven [PIO programs](../tools/check_pio.py)
  from four source files. The checker compares their words and descriptors,
  plus the generated wrap and side-set settings. The ordinary image match
  covers the code that initializes the state machines.

## Compiler and linker details

[The project](../CMakeLists.txt) uses the Pico SDK 2.1.1 build with GCC
14.2.0 and GNU binutils 2.43. [The build driver](../tools/wsl_build.sh)
sets `SOURCE_DATE_EPOCH=1749211200` for the `Jun  6 2025` date string.

- The [bootloader](../bootloader/CMakeLists.txt) uses
  `-fno-toplevel-reorder` for `app_d.c`. This keeps the DI handlers and
  their strings ahead of the GPIO callback. Two success hints in
  [install_file](../bootloader/update.c) affect register allocation.
- [Main-ODE](../main-ode/CMakeLists.txt) compiles [adpcm.c](../main-ode/adpcm.c)
  with `-fno-tree-partial-pre` to preserve the operand order of a loop
  comparison. The hints in [ipc.c](../main-ode/ipc.c),
  [audio.c](../main-ode/audio.c) and [stream.c](../main-ode/stream.c)
  guide block order. Empty assembly constraints in audio and streaming
  guide register selection without supplying instructions. These
  probabilities are compiler inputs, not measurements of real traffic.
- The 25 words at `0x10093c94` are GCC's switch table for `cmd_ipc`.
  The object has a relocation for each destination. Its instruction stream
  includes 149 Thumb BL instructions that act as jumps within the routine.
  [The Ghidra importer](GHIDRA.md) marks these as internal branches.

### Matching details worth preserving

| Location | Why the construct matters |
|---|---|
| [RP2040 programming loop](../bootloader/update.c) | The mask `& 0xFFFFFFFFu` leaves the result unchanged. It keeps GCC 14.2 from rotating the loop differently. |
| [Update handling](../bootloader/boot.c) | Two empty assembly constraints keep the zero test on `opened` and keep `empty_package` live across reset. Removing them changes the generated comparisons. |
| [Connection defaults](../bootloader/esp_port.c) | GCC loads the values directly, yet the release also retains the constant pair at `0x200193e4` before the pin configuration at `0x200193ec`. |
| [IPC remote request](../main-ode/ipc.c) | Naming the external `memcpy` symbol through `ipc_memcpy` preserves the out-of-line call for a 32-byte copy. |
| [Boot](../bootloader/memmap_bootloader.ld) and [main](../main-ode/memmap_main_ode.ld) linker scripts | `EXTERN` retains the FatFs entry points. The main script also pulls in two newlib helpers early and aligns `.tbss` to eight bytes. These details affect archive order and data addresses. |
| Both linker scripts | `.package_padding` rounds up to 512 bytes and adds one extra zero sector beyond the SDK's reported end. Removing the padding changes the package lengths. The installed manifest starts at `0x10075000`, before main-ODE. |

### Long calls between flash and SRAM

In main-ODE, 23 short linker stubs in flash and 88 in SRAM allow calls
across the address gap. Each has 16 bytes. GNU ld 2.43 builds all 111
during the normal link. No table of replacement instructions is used.

For 107 global targets, GNU ld's ordering depends on symbol spelling and
the caller group. Forty application names were inferred using the target
addresses, surrounding library calls and related API names. The
[GameCube client](../gamecube/payload/source/cubeboot/flippy_sync.c) calls
command `0xb5` `DVD_FLIPPY_FILEAPI_BASE`. The `fileapi_` prefix places the
seven file operations in the required order relative to their neighbours.
The `fileapi_net_` prefix gives the matching order for the four network
operations. Other descriptive names have weaker evidence.
An identical binary cannot uniquely determine the original names.

The other four stubs use local symbol and section numbers. The link order
of [main-ODE](../main-ode/CMakeLists.txt) and its translation units restores
the required numbering, including caller groups 24 and 2766. The disabled
TinyUSB audio class is empty. Compiling that one input with `-g0` removes
five debug sections and preserves the needed input section IDs. The
application and SDK code keep their normal debug information.

## Libraries

[FatFs R0.15](../third_party/fatfs/CMakeLists.txt) builds `ff.c` at `-O2`
through the `#pragma GCC optimize ("O2")` at the top of [ff.c](../third_party/fatfs/ff.c).
The rest of the firmware uses `-O3`. The FatFs build uses separate function
sections and ordinary data sections. The bootloader library
orders `ff.c`, `ffsystem.c` and `ffunicode.c`. Main-ODE overrides
`FF_FS_LOCK=2` and `FF_USE_LFN=2`. The library maps identify 41 bootloader
and 40 main-ODE routines from `ff.c`.

The [serial flasher](../third_party/esp-serial-flasher/src/esp_loader.c)
derives from revision `3937d49`. The release selects ESP32 after chip
detection and retries sync every 10 ms. The flash-size log is emitted by
`esp_loader_flash_start` after successful size detection. Moving the log
inside the detector changes the stack layout. These are RP2040 host-side
routines. The three encrypted package entries are copied unchanged.

## GameCube and data

- The [boot menu](../gamecube/payload/source/main.c) uses explicit
  branch probabilities to reproduce the compiler's basic block order.
  They do not describe how often players choose those actions. The name
  `logo_texture` affects GCC's choice of spill slots in `main_menu`.
  If you change either detail, compare `payload.dol` before checking the
  gzip member, the disc and the bootloader that embed it.

- [The disc loader's `memset`](../gamecube/stub/source/memset.c) at
  `0x81101478` is a C reconstruction of the newlib implementation. Its
  384 bytes match `libc.a(libc_a-memset.o)` in devkitPPC r47.1. It uses
  the compiler's default PowerPC target, `-O2`, `-fno-builtin` and
  `-fno-strict-aliasing`. The loader's startup code also contains a
  separate [`_memset`](../gamecube/stub/source/start.S) at `0x81100108`.
- The disc header utility left 544 bytes of host memory in the image
  between offsets `0x7de0` and `0x8000`. The [disc builder](../gamecube/disc/create_iso_header/create_iso_header.c)
  supplies the recorded values deterministically.
- Each of the boot menu, backup and remote programs uses an editable
  font and logo. The backup database has 2,192 ordered records.
  [The texture tool](../tools/gc_textures.c) rebuilds the TPL data.
  The backup utility also depends on Swiss's zlib-ng archive.
- The [release constants](ROADMAP.md) include both gzip timestamps,
  tool revisions and two bytes of Swiss texture padding. The
  [dependency notes](THIRD_PARTY.md) identify the two upstream programs.

## How to check a change

Use [the source build](BUILD.md) to compile without reference files, or
the full checker for comparison with the release. The [reference linker](EXACT_BUILD.md)
can attribute a difference to an object section. Both RP2040 gap tables
currently contain zero spans. Each ordinary image, the embedded GameCube
disc and the final package also pass independent whole-file comparisons.
