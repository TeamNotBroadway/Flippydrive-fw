# Building and checking release 1.4.6

## Setting up a new checkout

Run the shell commands in Bash from the repository root on x86-64 Linux
or WSL. The pinned Arm tools require glibc 2.38 or later and `libelf.so.1`.
The tested host is Debian 13 with glibc 2.41. Use a case-sensitive Linux
home directory and paths without spaces.
The builds use Python 3.10 or later, GCC and G++, GNU Make 4.3 or later, Git, CMake,
Ninja and the libpng development headers. On Debian, the host packages
include `build-essential`, `cmake`, `ninja-build`, `git`, `python3`,
`libpng-dev`, `libelf1t64`, `curl`, `ca-certificates`, `patch`, `tar`, `zstd`,
`dpkg`, `xz-utils`, `gzip` and `util-linux` (for `flock`).

```sh
python3 -I tools/setup_arm.py --with-recovery
python3 -I tools/setup_ppc.py
source tools/env.sh
bash tools/check_all.sh --third-party
```

Expected SHA-256 of the 2,970,112-byte package is
`867a7fd81bfa4fff42676a5d8c7f411a24e8ec7f1fcd976f410783aef1af0b1b`.
The checker validates the input hash and every entry checksum, rebuilds the
payloads, regenerates the package headers and compares complete files with
`cmp`. It also reconstructs the [recovery UF2](RECOVERY.md), verifies the
published SHA-256 and compares the file with `original/recovery.uf2` when
present. It ends on the first failed command or comparison. The log of the
current run is in `~/fd-build/check_all.log` in WSL. On success a copy is
available in `build/check_all.log`.

Run `bash tools/check_all.sh` without `--third-party` to skip rebuilding Swiss and
cubeboot. The checker reuses the original entries for those programs and may
also reuse the original backup utility if the matching zlib-ng is missing.
`--skip-gc` requires the existing GameCube build products, including the boot
disc. It still compares them. `build/package-entries.txt` records which entries
were replaced during the template repack. The source of each replacement is
described in [the coverage notes](EXACT_BUILD.md).

### Repeating the comparison from Windows

After setting up the default WSL distribution, open PowerShell in the
checkout root. If you installed the tools in another distribution, pass
`-d` with that distribution's name to `wsl.exe`.

```powershell
wsl.exe --cd $PWD.Path -- bash tools/check_all.sh --third-party
if ($LASTEXITCODE -ne 0) { throw 'Firmware comparison failed' }
Get-FileHash .\build\update.fpkg -Algorithm SHA256
Get-FileHash .\build\recovery.uf2 -Algorithm SHA256
```

### Dependencies and caches

[ARM setup](../tools/setup_arm.py) fetches the
[1.4.6 package](https://github.com/OffBroadway/flippydrive-assets/releases/tag/1.4.6)
into `original/update.fpkg`. The optional `--with-recovery` also fetches
`original/recovery.uf2` for direct comparison. The script pins Pico SDK
2.1.1 and TinyUSB and installs
Arm GCC 14.2.0, binutils 2.43 and newlib 4.5.0.20241231 under
`~/fd-build/toolchain`. [PowerPC setup](../tools/setup_ppc.py) extracts the
verified Linux devkitPPC r47.1 image layer. These installers preserve existing
unmarked toolchains. For another install, `--dest` selects an unused destination. It names
the parent of `arm/` and `pico-sdk/` for ARM setup and the `devkitpro/`
directory itself for PowerPC setup.

When WSL cannot download packages, first populate the shared cache on Windows.

```powershell
python -I tools/setup_arm.py --download-only --with-recovery
python -I tools/setup_ppc.py --download-only
```

Then run the two Linux installation commands. The full GameCube builds have
additional Git and archive inputs. For offline builds, populate
`build/third-party/` with Git mirrors named `<project>.git` for `libogc2`, `cubeboot`, `swiss-gc`,
`pacman-packages`, `gamecube-tools`, `fatfs-mod`, `libdvm` and `libpsoarchive`.
Include `pyelftools.whl`, `FreeImage3180.zip`, `7z.tar.xz`,
`libdeflate-1.24.tar.gz`, `zlib-ng-2.2.4.tar.gz` and `xxHash-0.8.3.tar.gz`.
The scripts can fetch missing inputs on a connected Linux machine. Keep
the full history of libogc2 and Swiss for their embedded revision strings.
[Third-party provenance](THIRD_PARTY.md) lists the known revisions.

The default Linux work directory is `~/fd-build`. The project tools there
take precedence over login profile defaults such as `DEVKITPRO=/opt/devkitpro`.
To select a different installation, set `export FD_USE_ENV=1` and export
`PICO_TOOLCHAIN_PATH`, `PICO_SDK_PATH` and `DEVKITPRO` before sourcing
`tools/env.sh`. The script also accepts `OGC_BUILD` and `LIBOGC2`.
Use `JOBS` to limit parallel builds. The drivers print the selected compilers
and check their versions. SDK installations made by `setup_arm.py` record
both revisions. A tree without a marker or Git history produces a warning.

Use a separate Linux home for each checkout. CMake records the source and
compiler paths, and the GameCube builds share intermediate files. If you
already built another tree, open a fresh shell and choose a new directory
before running the setup and build commands. This leaves the previous
checkout and its caches intact.

```sh
export HOME="$HOME/fd-work/another-checkout"
mkdir -p "$HOME"
```

The build verifies the libogc2 checkout and stores the compiler version,
source versions and archive checksums alongside cached GameCube libraries.
Changing a recorded input or replacing an archive triggers a rebuild.
The backup utility accepts the Swiss zlib-ng archive only after the
portlibs build finishes. If `--reuse-third-party` reports stale libraries,
run the source build once without that flag. A comparison without
`--skip-gc` forces a fresh GameCube build from the current inputs so
earlier edits in another `--assets` directory cannot leave stale objects.

## Rebuilding without the release package

The [source build](../tools/build_from_source.sh) runs the ordinary compilers,
linkers and packer. It uses no reference linker, symbol maps, original DOLs,
original ARM binaries or package template. First import the [assets](#individual-builds-and-assets)
and opaque entries with `bash tools/check_all.sh --third-party`, or copy
the [ten inputs](#moving-or-changing-the-build-inputs) from a prepared checkout.

```sh
# Only on a new machine
python3 -I tools/setup_arm.py --skip-firmware
python3 -I tools/setup_ppc.py

# Run from the source root
bash tools/build_from_source.sh
source tools/env.sh
python3 -B tools/source_index.py
```

The default build verifies the release hashes and writes
`build/source/update.fpkg` and `build/source/recovery.uf2`. Both ARM
builds include an ELF, a map and a
binary. The nine GameCube images, including the four inside the bootloader,
are in `build/source/gamecube/`. That directory also contains the two
inner DOLs for Swiss and cubeboot.

## Source index

The [indexer](../tools/source_index.py) uses the ELF debug information
and symbol maps. It writes `index.md` and
`functions.tsv` in `build/source/`. Every location has a local source link.
The index copies the two referenced Pico SDK files and their license into
`build/source/pico-sdk/`. Edit SDK code in the actual SDK tree if needed.
Use `--check` on the index command to
test for stale results. The full `check_all.sh --third-party` run generates
the index automatically. It exports the editable Swiss and cubeboot
sources after the first full build. If a source-only checkout has only
the upstream Git mirrors, run `python3 -I tools/export_upstream.py` once
after building, before generating the index. Keep the resulting
`build/source/upstream/` directory if you edit those applications.

## Offline source explorer

After the full comparison, generate the HTML file from the ordinary build.

```sh
source tools/env.sh
python3 -B tools/source_browser.py
```

Open `build/source/explorer.html` in a browser. All text,
instructions and search data are in the file. It makes no network requests.
Press `/` to search by symbol, file or hexadecimal program counter. Select
the correct program if several share the same address. Click an underlined
symbol to follow a reference within that program. The browser's Back button
returns to the previous selection.

The release explorer links 192,439 instruction addresses to source lines
using the ELF debug information. Click the address beside an instruction
to see its line. Click a linked line number to see the first instruction
for that line in the selected routine, or the one just selected. For example,
search for `200162fc` in the bootloader. The GPIO read maps to line 66
of [app_d.c](../bootloader/app_d.c#L66). Bookmarking the result preserves
the selected instruction. Data directives, alignment and locations without
a matching line in the source file have no line link.

The address range uses the ELF function size when available. For untyped
assembly, the explorer shows the interval up to the next listing symbol.
Ghidra pseudocode, when present, is an analysis aid. Use the matching C,
assembly and Gekko disassembly for the exact implementation.

Pass `--ghidra` to include the [verified named exports](GHIDRA.md) on a
machine that has them. The default generator needs only the matching links,
indexed sources and toolchains. It does not run Ghidra.

## Moving or changing the build inputs

To move the inputs to another directory, copy the following ten files from
a prepared checkout. The two directories can be outside the repository.

```sh
mkdir -p ~/fd-assets ~/fd-opaque
(cd build && cp --parents {art,backup/art,remote/art}/{font,logo}.png \
    backup/titles.inc ~/fd-assets/)
cp original/extracted/esp_{bootldr,parttab,ode}.bin ~/fd-opaque/
bash tools/build_from_source.sh --assets ~/fd-assets --esp-dir ~/fd-opaque
```

For a build without any encrypted inputs, use `--no-package`. This skips
both final files and leaves any older copies untouched. After one full
build, `--reuse-third-party` reuses cubeboot, Swiss and its zlib-ng library.
Use `--no-verify` when editing code, pictures or titles. It prints new hashes
and still checks the three encrypted entries if packaging is enabled.
The `--no-verify` build skips the release-only recovery step and leaves
any existing UF2 untouched. **Do not flash a modified or unverified build.**
The firmware preserves [release quirks](FIRMWARE.md#known-release-behavior)
and a bootloader failure may be unrecoverable.

## Individual builds and assets

Run the full check once to extract the data inputs. The editable images in
`build/art/`, `build/backup/art/` and `build/remote/art/` contain the
font and logo for each program. `build/backup/titles.inc` holds 2,192
CRC and title records. The first import preserves existing files at those
paths. Save them before removing a build directory.

```sh
source tools/env.sh
bash tools/build_gamecube.sh
bash tools/wsl_build.sh . fw "-DGC_DISC=$HOME/fd-build/gc-disc/disc.iso"
python3 tools/check_pio.py
python3 tools/rp_exact.py bootloader
python3 tools/rp_exact.py main-ode
python3 tools/exact_summary.py --check
python3 tools/callseq_all.py --strict
python3 tools/equiv.py --md
```

[build_gamecube.sh](../tools/build_gamecube.sh) builds from the imported
artwork, title list, project sources and third-party dependencies. It can
run without the original DOLs. See `--help` for an external input directory
and `--no-verify` for intentionally edited assets. For information on the
release-specific compiler settings see the [boot menu build rules](../gamecube/payload/Makefile),
[menu matching notes](HACKS.md#gamecube-and-data), [backup](../gamecube/backup/)
and [remote](../gamecube/remote/).

The regular CMake build writes `~/fd-build/fw/{bootloader,main-ode}/`.
The checker copies the ELF, map and binary for each image into
`build/source/`. These are the products to inspect when editing the C.
The [comparison linker](EXACT_BUILD.md) uses the original release to audit
those objects. Its separate outputs go into `~/fd-build/exact-*/`.

## Tests

The Python tooling tests need no SDK or network. Run them on Windows or
Linux. After the full comparison, run `bash tests/check_build_rules.sh`
in Linux or WSL to verify header dependencies, parallel loader generation
and preservation of edited assets. It uses private copies of the inputs.
For the emulator commands, run the full comparison and
`bash tools/build_from_source.sh` first. Install Unicorn 2.1.4 in the
Python environment running the tests. The PowerPC test also needs
`llvm-nm` on PATH or an equivalent tool such as `--nm powerpc-eabi-nm`.
Use `python3` in place of `python` where required.

```powershell
python -B -m unittest discover -s tools/tests
python -B -m unittest discover -s tests -v
python -B main-ode/tests/test_thumb.py
python -B main-ode/tests/test_fileapi.py
python -B main-ode/tests/test_adpcm.py
python -B gamecube/backup/test_ppc.py --full
```

The whole-file comparisons establish the byte match. The
[integration suite](../tests/README.md) uses the default source build,
including `build/source/update.fpkg` and `build/source/recovery.uf2`. The
other differential tests also need the full checker and reference files.
[ARM tests](../main-ode/tests/README.md) exercise both logging paths and
the IPC, streaming and audio routines. [PowerPC tests](../gamecube/backup/README.md)
exercise the backup menu, disc probe and dump worker. With matching release
images, the differential tests run identical code on both sides. They check
the fixtures and provide regression cases for future changes. External functions
and devices are simulated. The tests do not establish electrical behavior,
DMA timing, concurrency or safe operation on hardware.

For optional reverse engineering, build the reference objects with
`bash tools/wsl_build.sh ref ref` and then run `bash tools/match_libs.sh`
after the regular firmware build. This creates local SDK function maps
in `syms/*.lib.tsv`. The checked-in `*.src.tsv` maps name application
functions and a few library addresses used for validation. See
[the Ghidra guide](GHIDRA.md) for named decompiler output.
