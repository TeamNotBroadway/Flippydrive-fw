# FlippyDrive firmware 1.4.6

The recovered code builds all **seven unencrypted entries** of the
[1.4.6 pre-release](https://github.com/OffBroadway/flippydrive-assets/releases/tag/1.4.6)
byte for byte. Both RP2040 images report version 0.4.1. The normal compiler
and linker produce the release bytes with no function bodies supplied from
the firmware. The three encrypted ESP32 entries are preserved unchanged.
Their source has not been recovered.

**Use these builds for comparison. Do not flash modified or unverified
images.** A failed bootloader update can leave a drive unrecoverable.
This reconstruction has been tested offline only.

Both files match the published release. The build recreates them locally.

| Rebuilt file | Bytes | SHA-256 |
|---|---:|---|
| `update.fpkg` | 2,970,112 | `867a7fd81bfa4fff42676a5d8c7f411a24e8ec7f1fcd976f410783aef1af0b1b` |
| `recovery.uf2` | 6,864,896 | `8c8fba535717b8f5dd3e104b51866e0bf7fd3f9e82488bfcb1ff23114266bf3d` |

## Build from a fresh checkout

Install the [host dependencies](docs/BUILD.md#setting-up-a-new-checkout).
Run these commands from the project root in Bash on x86-64 Linux or WSL.

```sh
python3 -I tools/setup_arm.py --with-recovery
python3 -I tools/setup_ppc.py
bash tools/check_all.sh --third-party
```

The full check imports six textures and the title database, builds all
seven unencrypted entries and compares `build/update.fpkg` and
`build/recovery.uf2` with the published files. It also exports editable
[Swiss and cubeboot sources](docs/THIRD_PARTY.md#editable-upstream-trees).

After that first import, `bash tools/build_from_source.sh` builds both files in
`build/source/` without reading the original package, recovery image or
unencrypted programs. Add `--no-package` to build the seven entries without
any ESP32 inputs. See [working with edited inputs](docs/BUILD.md#moving-or-changing-the-build-inputs).

Whole-file comparisons establish the byte match. The emulator tests cover
selected behavior, including [known release quirks](docs/FIRMWARE.md#known-release-behavior).

## Explore the firmware

- The [offline source explorer](docs/BUILD.md#offline-source-explorer) lets you search
  by address, symbol or filename, follow calls and switch between matching
  source, disassembly and available Ghidra pseudocode. Open the HTML file
  in a browser. Press `/` to focus search. Click a linked line number or
  instruction address to switch between the two views.
- [Firmware walkthrough](docs/FIRMWARE.md) follows boot, drive commands,
  streaming, audio and the file API through the recovered code. The
  [pin table](docs/PINS.md) connects GPIO numbers to the PIO programs.
- [Recovery layout](docs/RECOVERY.md) describes the sparse UF2, installed
  image manifest and FAT12 filesystem generated from the rebuilt update.
- [Integration tests](tests/README.md) run the ARM and PowerPC programs
  together in emulation, from disc reads through boot menu entry. They
  also exercise the firmware's own FAT12 reader on the rebuilt recovery.
- The [source index](docs/BUILD.md#source-index) maps 1,289 release locations across
  12 programs, including the decompressed Swiss and cubeboot programs.
  Open `build/source/index.md` for local source links or use the same
  data in `build/source/functions.tsv`.
- [Named Ghidra analysis](docs/GHIDRA.md) covers the two RP2040 images and
  ten GameCube programs. [Reconstruction notes](docs/HACKS.md) distinguish
  compiler and linker choices from facts observed in the release.

## Source coverage

| Target | Tracked functions matched | Verification |
|---|---:|---|
| [RP2040 bootloader](bootloader/) | 68/68 | Entire 263,680-byte binary and embedded GameCube disc |
| [RP2040 main-ODE](main-ode/) | 95/95 | Entire 112,640-byte binary, including the IPC table and 111 long-branch stubs |
| [GameCube boot menu](gamecube/payload/) | 55/55 | Complete DOL and two textures |
| [Disc backup](gamecube/backup/) | 28/28 | Complete DOL with 2,192 ordered title records and the matching zlib-ng build |
| [Remote](gamecube/remote/) | 14/14 | Complete DOL and two textures |

The counts refer to tracked application routines. The SDK, standard libraries,
loaders and linked dependencies are included in the full-file comparisons.
The [apploader](gamecube/apploader/), [disc loader](gamecube/stub/),
[disc image](gamecube/disc/), [return stub](gamecube/stub-bin/), Swiss and
cubeboot also match. See [third-party provenance](docs/THIRD_PARTY.md) and
[verification details](docs/EXACT_BUILD.md). The 1.4.6 builds use six imported
PNGs, the title records, and release-specific layout values including
[544 bytes of disc padding](docs/HACKS.md#gamecube-and-data).
Identifiers, source boundaries and some C types are inferred.

## Package contents

The FPK1 header occupies the first 512 bytes. Each offset below points to
a 512-byte FIM1 header. Lengths exclude headers and sector padding.
[The packer](tools/fpkg.py) constructs all eleven headers from scratch.

| # | Entry | Offset | Length | Version | Rebuild |
|---:|---|---:|---:|---|---|
| 0 | `flippydrive-bootloader.bin` | 0x000200 | 0x40600 | 0.4.1 | Ordinary link at 0x10000000 |
| 1 | `flippydrive-main-ode.bin` | 0x040a00 | 0x1b800 | 0.4.1 | Ordinary link at 0x10080000 |
| 2 | `esp_bootldr.bin` | 0x05c400 | 0x0ac00 | 0.2.0 | Encrypted original |
| 3 | `esp_parttab.bin` | 0x067200 | 0x00e00 | 0.2.1 | Encrypted original |
| 4 | `stub.bin` | 0x068200 | 0x008dc | 0.0.0 | C and PowerPC assembly |
| 5 | `backup.dol` | 0x068e00 | 0x56340 | 0.0.0 | C, images and title data |
| 6 | `remote.dol` | 0x0bf400 | 0x42660 | 0.0.0 | C and images |
| 7 | `cubeboot.dol` | 0x101e00 | 0x36cb0 | 0.0.0 | [cubeboot beta-rc15](tools/build_cubeboot.sh) |
| 8 | `swiss-gc.dol` | 0x138e00 | 0xb36e0 | 0.0.0 | [Swiss 40a65cb3](tools/build_swiss.sh) |
| 9 | `esp_ode.bin` | 0x1ec800 | 0xe8800 | 0.2.2 | Encrypted original |

The bootloader contains a 0x258f4-byte disc image at file offset 0x2d0.
The disc stores `apploader.img` at 0x2440 and `main.dol` at 0x8000.
The latter carries the gzip-compressed boot menu, `payload.dol`.
