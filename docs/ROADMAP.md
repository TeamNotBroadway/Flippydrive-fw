# Release 1.4.6 source recovery

## Verified results

The ordinary RP2040 bootloader, main-ODE firmware, embedded GameCube
disc and five standalone GameCube programs reproduce release 1.4.6 in
full. The independent source build assembles the complete update using
fresh package headers and the three unchanged encrypted entries.
The [recovery generator](RECOVERY.md) reproduces the entire 6,864,896-byte
UF2 from this update, including its manifest, FAT12 volume and sparse layout.

All 68 bootloader and 95 main-ODE application functions match, including
[cmd_ipc](../main-ode/ipc.c) at `0x2000178c` and
[di_stream_net](../main-ode/stream.c) at `0x20004884`. The GNU linker
recreates all 111 main-ODE long-branch stubs in release order.

The 25-way switch table at `0x10093c94` is entirely compiler-generated.
All 25 entries are relocations to offsets within `cmd_ipc`. The verifier
uses the function start and object addends to locate the table, then checks
the linked bytes. All 183 strings in the merged pool at `0x10092d60` and both
sets of PIO programs match. [The ARM test suite](../main-ode/tests/README.md)
runs byte-identical code on both sides for this release. Its comparisons
help detect regressions after edits. Separate tests check the file API
and ADPCM decoder against independent models.

A function is complete when the linked section and its relocation targets
match, including padding. A full ordinary image match also requires the
release section layout, string order, startup tables, long-branch stubs and
trailing fill. The comparison build's equality alone cannot establish that.
See [how to reproduce the checks](BUILD.md) and [what the linker reports](EXACT_BUILD.md).

## Data and dependencies

- The boot menu, backup and remote builds use editable PNGs. The backup
  utility additionally needs 2,192 ordered title records. Both kinds of data
  are imported once from the release. The independent GameCube build reads
  only the resulting PNGs and C initializers.
- [Swiss and cubeboot](THIRD_PARTY.md) use pinned upstream revisions and
  matching libraries. The [return stub](../gamecube/stub-bin/) uses recovered
  PowerPC assembly and C. Their full output hashes are checked.
- Three ESP32 entries are encrypted. The release build keeps them byte for
  byte. Their contents are outside the recovered source set.
- Symbols, types and file boundaries are inferred. Hardware timing and
  concurrent behavior remain unverified.

## Release-specific constants

| Item | Value or observed behavior | Source |
|---|---|---|
| Disc padding at `0x7de0..0x8000` | 0x220 bytes. The upstream utility leaves this region uninitialized. The release contains host stack data. | [Disc header](../gamecube/disc/create_iso_header/create_iso_header.c) |
| Embedded payload gzip timestamp | 1749186142 | [Stub makefile](../gamecube/stub/Makefile) |
| cubeboot gzip timestamp | 1749186084 | [cubeboot build](../tools/build_cubeboot.sh) |
| cubeboot patch ELF | Remove `.comment` and `.gnu.attributes` before compression | [cubeboot build](../tools/build_cubeboot.sh) |
| Swiss buttons texture at `0x14dd..0x14df` | `55 31` in the final partial tile of image 4. The pinned converter emits `00 0b`. | [Swiss build](../tools/build_swiss.sh) |
| Swiss revision string | `1867-fd-4` with historical `origin/master` at `a6ca4c9c` | [Swiss build](../tools/build_swiss.sh) |

These values are reproducibility inputs. They cannot all be inferred from
the behavior of the source alone.
