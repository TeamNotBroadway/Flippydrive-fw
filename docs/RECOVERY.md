# Reconstructing recovery.uf2

The [1.4.6 release](https://github.com/OffBroadway/flippydrive-assets/releases/tag/1.4.6)
includes a 6,864,896-byte UF2. The [source build](BUILD.md) reproduces all
13,408 blocks using only the verified, rebuilt `update.fpkg`. The output
SHA-256 is `8c8fba535717b8f5dd3e104b51866e0bf7fd3f9e82488bfcb1ff23114266bf3d`.

```sh
# Already included in bash tools/build_from_source.sh
python3 -I tools/build_recovery.py build/source/update.fpkg build/source/recovery.uf2

# Optional comparison with the published file
python3 -I tools/setup_arm.py --download-only --with-recovery
cmp original/recovery.uf2 build/source/recovery.uf2
```

[The generator](../tools/build_recovery.py) checks the update SHA-256
before parsing its two RP2040 entries. It constructs a new manifest,
FAT12 filesystem and UF2 framing, checks the output hash and then writes
the file. It needs no reference UF2, mounting tools, device or system
clock. The release metadata below is fixed. Modified updates are outside
this generator's scope. The older [template workflow](../tools/recovery.py)
is separate from the source build.

## Sparse flash layout

Each 512-byte UF2 block contains 256 bytes of payload. The flags are
`0x2000` and the family ID is `0xe48bff56`. Block numbers run continuously
across three address ranges. End addresses are exclusive.

| First block | Address range | Contents |
|---:|---|---|
| 0 | `0x10000000–0x10041000` | Bootloader and 12 erased alignment pages |
| 1,040 | `0x10075000–0x1009c000` | Manifest, main-ODE from `0x10080000` and 10 erased alignment pages |
| 1,664 | `0x10300000–0x105de000` | FAT12 metadata and the update data |

The UF2 covers selected ranges of a 16 MiB flash. Gaps have no blocks.
The bootloader, main-ODE and update payloads each omit exactly one final
512-byte zero record present in the standalone files. Keep the zeros that
precede those records. Trimming all trailing zeros loses information.
The first two segments end with `0xff` pages up to a 4 KiB boundary.
The UF2 reserved area is also `0xff` for those 22 blocks and zero for
all other blocks.

## Installed-image manifest

The first 4 KiB slot starts with `FPK1`, version zero and a count of four.
Its offset and size arrays retain the first four update extents. The next
ten slots hold the corresponding `FIM1` headers in slots 1, 2, 7 and 8,
counting the `FPK1` slot as zero. Their entries describe the bootloader,
main-ODE, ESP bootloader and ESP partition table. Unused slots are zero.
The ESP entries remain opaque throughout package and recovery generation.

## FAT12 filesystem

The logical volume has 3,328 sectors of 4,096 bytes. Its label is
`FLIPPYDRIVE`, serial `7a58-7f28` and recorded directory time
`2025-06-06 05:07:48`. The BIOS parameter block, formatter message,
FAT chain, short names, VFAT names and timestamps are generated locally.
These are values observed in the release.

| Volume offset | Contents |
|---|---|
| `0x0000` | Volume header and DOS non-bootable disk message |
| `0x1000` | One FAT occupying two sectors |
| `0x3000` | Root directory with the volume label, `bootloader/`, empty `factory` and `forceupdate` files |
| `0x7000` | `bootloader/` in cluster 2, containing `configs/` and `update.fpkg` |
| `0x8000` | Empty `bootloader/configs/` in cluster 3 |
| `0x9000` | `bootloader/update.fpkg` starting in cluster 4 at flash address `0x10309000` |

The file occupies clusters 4 through 729. The directory declares the
full length `0x2d5200` even though the UF2 includes only `0x2d5000` bytes
of that file. The GameCube DOLs reside inside the package. The volume
has no separate DOL files.

[Regression tests](../tools/tests/test_recovery.py) decode the allocation
chain, directory records, manifest slots and sparse block framing on
synthetic inputs. `bash tools/check_all.sh --third-party` checks the
complete output hash and also compares every byte with
`original/recovery.uf2` when that file is present. The
[emulated filesystem test](../tests/test_volume.py) mounts this volume
using the rebuilt RP2040 code. It checks the actual directory entries,
update contents and omitted final record with the flash initially erased.
No device was written or tested.
