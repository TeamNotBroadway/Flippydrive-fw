# Third-party code and standalone programs

## RP2040 configuration parser

The [configuration parser](../main-ode/ini.c) reconstructs the firmware's
variant of Ben Hoyt's [inih](https://github.com/benhoyt/inih). The string
reader, callback interface and parsing loop identify the library. The exact
revision is unknown. The 200-byte line buffer, 50-byte names and comment
rules follow this firmware. The [BSD-3-Clause notice](../third_party/inih/LICENSE.txt)
is retained from [upstream](https://github.com/benhoyt/inih/blob/523093ea012a3591550a676f9d811557a1243ee0/LICENSE.txt).

## GameCube loader and release data

The disc loader's [`memset`](../gamecube/stub/source/memset.c) is a 32-bit
PowerPC reconstruction of the routine at `0x81101478`. All 384 bytes match
the copy in devkitPPC r47.1's newlib 4.5.0. See `newlib/libc/string/memset.c`
in the [newlib source archive](https://sourceware.org/pub/newlib/newlib-4.5.0.20241231.tar.gz)
and the [newlib notices](../third_party/newlib/COPYING.NEWLIB). The loader
also has a distinct [startup routine named `_memset`](../gamecube/stub/source/start.S).

The first build imports two textures each from the 1.4.6 boot menu, backup
utility and remote utility. It extracts 2,192 ordered disc titles from
`backup.dol`. These PNGs and title records stay under the ignored `build/`
directory by default. The [disc builder](../gamecube/disc/create_iso_header/create_iso_header.c)
retains 544 bytes of release padding. See [the matching notes](HACKS.md#gamecube-and-data)
for the disc offsets and [the input list](ROADMAP.md#data-and-dependencies)
for the release constants.

## Standalone programs

All hashes and version numbers refer to the
[OffBroadway/flippydrive-assets 1.4.6 release](https://github.com/OffBroadway/flippydrive-assets/releases/tag/1.4.6).
The package header assigns version 0.0.0 to each GameCube program.
The application versions below come from the programs themselves.

| Entry | Identification and source | Reproduction |
|---|---|---|
| `swiss-gc.dol` | Swiss v0.6, revision `1867-fd-4`, [OffBroadway 40a65cb3](https://github.com/OffBroadway/swiss-gc/commit/40a65cb37d1efd9271500d3e0566dec0bbd77930). The XZ stream starts at offset `0x3700`. | [Build](../tools/build_swiss.sh) with devkitPPC r47.1, libogc2 4887481, gxtexconv r88 and 7-Zip 24.09. The complete packed DOL matches. |
| `cubeboot.dol` | [OffBroadway beta-rc15, 873893b4](https://github.com/OffBroadway/cubeboot/commit/873893b425df192585da8d68b20860f59d70e12d). The gzip member starts at `0x16c0`. | [Build](../tools/build_cubeboot.sh) with devkitPPC r47.1 and libogc2 70f80d8. The complete loader and compressed payload match. |
| `stub.bin` | The `STUBHAXX` marker identifies the return-stub layout. The 19 revisions of the Swiss patch stub checked during recovery had different entry code and sizes. | [Reconstructed C and assembly](../gamecube/stub-bin/) match all 2,268 bytes. |
| `backup.dol` | [Disc backup utility](https://github.com/OffBroadway/flippydrive/blob/main/source/backup.rst). The UI strings and call patterns identify the application. | [Reconstructed C](../gamecube/backup/) matches all 28 application functions and the entire DOL using the Swiss zlib-ng archive. |
| `remote.dol` | FlippyDrive remote utility, identified by its on-screen messages and shared GameCube client routines. | [Reconstructed C](../gamecube/remote/) matches all 14 application functions and the entire DOL. |
| `esp_bootldr.bin`, `esp_parttab.bin`, `esp_ode.bin` | Encrypted bootloader, partition table and application, versions 0.2.0, 0.2.1 and 0.2.2. | The package build checks each digest and preserves these entries byte for byte. Their source is unavailable. |

## Editable upstream trees

The full build places the editable application sources under
`build/source/upstream/` and records the commit IDs in `REVISIONS` there.
The two useful entry points are [cubeboot](https://github.com/OffBroadway/cubeboot/tree/873893b425df192585da8d68b20860f59d70e12d/cubeboot/source)
and [Swiss](https://github.com/OffBroadway/swiss-gc/blob/40a65cb37d1efd9271500d3e0566dec0bbd77930/cube/swiss/source/main.c).
The Swiss [FlippyDrive device implementation](https://github.com/OffBroadway/swiss-gc/tree/40a65cb37d1efd9271500d3e0566dec0bbd77930/cube/swiss/source/devices/flippydrive)
shows the console side of the protocol.

A fresh repository can build directly from pinned Git objects. The full
checker creates the editable trees with `python3 -I tools/export_upstream.py`. It
preserves existing files by refusing to replace a destination. Use `--dest DIR`
to create a separate export. Set `export FD_UPSTREAM=/absolute/path/to/DIR`
in the shell used for the build, source index, explorer and Ghidra checks.
Both build drivers compile private copies so their generated files stay out of the
editable source tree. `--reuse-third-party` skips those builds.

The [exporter](../tools/export_upstream.py) retains the upstream licenses,
replaces three cubeboot symlinks with forwarding includes for Windows, and
records the Swiss Git version strings and empty tag list in its Makefile.
The original Swiss build used historical `origin/master` at `a6ca4c9c`.
The export omits unrelated host utilities and unused design files. The
SDKs and supporting libraries still come from the [pinned setup](BUILD.md).

See [the release constants](ROADMAP.md) for the gzip timestamps, patch ELF
sections and Swiss texture padding that affect the final bytes.
