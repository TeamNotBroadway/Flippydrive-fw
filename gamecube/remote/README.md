# FlippyDrive remote tool (1.4.6)

The rebuilt `remote.dol` is 271,968 bytes. Its SHA-256 is
`4d40eb8e48cecdda8b777533fa23e2f660012402842c28f4ce6155153674d97f`.
All 14 application functions in `[0x80005348, 0x80006a10)` compile from C.
Names in [symbols.tsv](symbols.tsv) are inferred from the linked code. The
DOL entry point at `0x80003100` belongs to the runtime.

## Source and licenses

The remote-specific routines were reconstructed from entry 6 of the
[1.4.6 package](../../docs/THIRD_PARTY.md). The [Makefile](Makefile)
reuses graphics, text and drive code from [the payload](../payload/).
The shared [status layout](../payload/source/flippy_ext.h) follows
cubeboot's IPC definitions. See the [cubeboot provenance](../payload/source/cubeboot/README.md)
and [license](../payload/source/cubeboot/LICENSE). The two textures are
imported locally from the release and are absent from the Git tree.

## Build and verify

Use GNU make, Python 3, a host C compiler with libpng, devkitPPC r47.1
(GCC 15.1.0), elf2dol and libogc2 at `70f80d8` built for GameCube.
The [Makefile](Makefile) defaults to `~/fd-build/toolchain/devkitpro` and
`~/fd-build/libogc2-70f80d8`. Override `DEVKITPRO` and `OGC` for other
installations. From the repository root in WSL, run the extraction once
if the release has not already been unpacked.

```sh
python3 -I tools/fpkg.py original/update.fpkg original/extracted
make -C gamecube/remote -j8 check
```

`check` compares the full file against `original/extracted/remote.dol`,
checks the release hash and verifies every application address in
`symbols.tsv`. The default output directory `build/remote/` contains
`remote.dol`, `remote.elf`, the linker map `remote.map` and a full
address-sorted symbol list `remote.sym`. This is an offline comparison.
No hardware or network operation is part of the test.

### Artwork

On the first build [the shared texture rules](../textures.mk) import two images from the
original data section, verify their individual hashes and save editable
PNGs under `build/remote/art/`. Existing PNGs are preserved. The font is the
same 960x16 RGBA8 atlas as the boot menu. This tool uses a different
400x32 RGB5A3 logo. Opacity 254 denotes the highest three-bit alpha,
leaving 255 for the opaque RGB555 representation.

The encoder builds fresh TPL headers and tiled pixel data from the PNGs.
All code, strings and numeric constants come from source.
Once the two images exist, a fresh build can use just those images and
the source tree. For example, from the repository root run

```sh
make -C gamecube/remote -j8 BUILD="$PWD/build/remote/rebuild" ART="$PWD/build/remote/art"
```

### Matching details

- [main.c](main.c) implements the controller loop, status display, texture
  setup and timestamped logging. [di.c](di.c) implements the switch request.
  The boot menu already has matching implementations of drawing, video,
  formatted text and status polling in `../payload/source/`.
- [constants.c](constants.c) places ten floating-point values in a shared
  constant pool. The linker folds equal compiler literals into that pool
  to reproduce the renderer's original data order.
- The link forces early resolution of `LWP_GetSelf` and `strncpy` to match
  archive member order. The two writable texture arrays are placed at the
  original read-only data section addresses in RAM because libogc2 updates
  the TPL header pointers in place.

## Recovered behavior

The GameCube polls the drive with DI command `0xb5000003`. In its 160-byte
reply, byte 1 carries the stage in bits 0 through 2 and the failure flag in bit 3.
Only a full byte value of 3 advances to the connected screen. In remote
mode the tool reads little-endian sector counters at offsets `0x8c` and
`0x90`. The status polling return code is ignored, as in the release.

| State | Behavior |
| --- | --- |
| 0 Connecting | Show network, address or server progress. An error selects state 4. |
| 1 Connected | A shows the switching message. Start exits with status 0. |
| 2 Switching | Before drawing the next frame, send `0xb5000015` with 32 bytes of `0xd9`. Proceed to state 3 or 4 in that same frame. |
| 3 Remote | Display sectors read and written. A disconnect selects state 4. Z selects state 5 even if a disconnect occurred in the same frame. |
| 4 Error or completion | Show both messages on a red background. Start exits with status 1. |
| 5 Reboot | Draw the reboot message and call `exit(0)` before the usual frame-end call. |

The displayed version is the literal `v0.0.0`. This program delegates the
network connection to the drive. The linked GameCube code has no separate
network client loop.
