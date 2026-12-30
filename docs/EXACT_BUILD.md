# Ordinary build and reference comparison

The [verification command](BUILD.md) builds each RP2040 program once, then
links the same objects in two ways.

**Ordinary CMake build.** The Pico SDK and GNU linker produce an ELF, map and
binary in `~/fd-build/fw/`. All application code comes from this tree. The
bootloader includes the independently rebuilt GameCube disc and matches all
263,680 bytes of the original. The main firmware matches all 112,640 bytes,
including its 111 linker-generated branch stubs. The standalone
[source build](../tools/build_from_source.sh) uses this link alone. After
[importing the data inputs](BUILD.md#individual-builds-and-assets), it can
run with the original package and unencrypted entries absent.

**Reference comparison.** [rp_exact.py](../tools/rp_exact.py) tries to
place the compiled sections at their original addresses. Bytes the tool
cannot reproduce are supplied by the release and individually accounted for
in `gaps.tsv`. The current release has **zero bytes supplied by the release**
in either RP2040 image as linker fallback. This count excludes the
release-derived artwork and the 544 padding bytes in the compiled
[disc image](HACKS.md#gamecube-and-data). Both gap tables have no data rows. The auditor
attributes 68/68 bootloader and 95/95 main-ODE application entries to source.
The [full checker](../tools/check_all.sh) also compares the ordinary outputs
directly against the release before running the audit.

## Reports

Run the following in Linux or WSL after [setting up the tools](BUILD.md)
and importing the release. The GameCube disc must already be built.

```sh
source tools/env.sh
bash tools/wsl_build.sh . fw "-DGC_DISC=$HOME/fd-build/gc-disc/disc.iso"
for image in bootloader main-ode; do
    python3 tools/rp_exact.py "$image"
    python3 tools/symaddr.py "$image"
done
python3 tools/exact_summary.py --check
python3 tools/callseq_all.py --strict
```

[check_all.sh](../tools/check_all.sh) exports the ordinary binaries to
`build/source/<image>/`. The following files are generated under
`~/fd-build/exact-<image>/`. The checker also exports the TSV files and
`exact.elf` to `build/exact-<image>/`.

| File | How to read it |
|---|---|
| `status.tsv` | Each tracked function, its address and its source file or mismatch reason |
| `sections.tsv` | Each placed section, address, size, object, section name and address evidence |
| `unplaced.tsv` | All other sections, including unused library members and discarded code |
| `gaps.tsv` | Exact address, size and inferred owner of each span supplied by the release |
| `exact.elf` | Reference-layout executable with symbols used by the differential tests |
| `flippydrive-<image>.bin` | Reconstructed image, checked byte for byte |
| `exact.ld`, `gaps.s`, `syms.s` and `exact.map` | Generated linker script, gap data, absolute symbols and linker map |

An unplaced section is only a problem if its bytes are needed. The release
also discarded unused sections. A `differs at +N` reason identifies a byte
outside relocations. A conflict between two derived addresses means that
at least one caller or data reference needs investigation. File offsets and
run addresses differ for code that startup copies to SRAM.

## Placement algorithm

1. Read the objects and archive members named by the ordinary link map. Use
   the vectors and startup copy tables to translate between load and run
   addresses. Seed application symbols from `syms/*.src.tsv`. The bootloader
   list includes five extra library anchors, which are excluded from the
   application count.
2. Compare section bytes outside relocations. Then check every relocated
   value. A direct call through a linker-generated Thumb veneer must reach
   the expected target. A pooled string must match the compiler's bytes,
   including its terminator. Check the complete section, including any
   alignment NOP after the function's reported size.
3. Resolve definitions and references consistently. The SDK wraps
   `malloc`, `calloc`, `realloc` and `free`. Only unresolved allocator
   references use the wrapped symbols. Global definitions retain their
   original entry points. Constructor, finalizer and preinitialization arrays
   are placed in the ordinary link order using the release bounds.
4. Follow references from placed sections and try unique aligned byte
   matches for other sections with at least 12 known bytes. For a jump
   table, the compiler supplies the offsets and the map supplies the base
   address of the function. This can identify all entries even before the
   complete function matches. Recheck every relocation before committing
   each placement and reject overlapping sections.
5. Generate a link script with assertions and link private copies of the
   objects. Unplaced sections can still supply an address as `NOLOAD`.
   References to merged strings and veneers use release-layout values only
   after verifying the targets. The comparison linker classifies material
   between placed sections as zero fill, verified strings, known veneers
   or bytes copied from the original. Only the last category uses
   `.incbin` of the firmware image.

## Regression checks

[exact_summary.py](../tools/exact_summary.py) checks the address and identity
of each tracked function and rejects any copied span for this release.
[callseq_all.py](../tools/callseq_all.py) reads the objects named by the
CMake map. The full checker uses `--strict` to reject unresolved calls and
differences in call order.
[equiv.py](../tools/equiv.py) compares normalized instructions and literal
values. Its percentages help locate differences. They cannot establish
behavioral equivalence or replace a complete linked byte comparison.
