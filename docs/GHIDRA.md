# Named Ghidra analysis for 1.4.6

Run this optional pass from the repository root with Python 3.10 or later.
First run [the full build](BUILD.md) or `bash tools/build_from_source.sh`.
The inputs are the ordinary ELF and binary pairs under `build/source/`
and the ELF and DOL pairs under `build/{backup,remote}/`. The backup build
needs the matching zlib-ng library. No original package, extracted code or
reference link is needed. Generate the [address index](BUILD.md#source-index)
before importing. The four Swiss and cubeboot imports use the index to
distinguish application code from library functions.

Set `GHIDRA_HOME` and `JAVA_HOME` to the Ghidra and JDK installation
directories. The named imports were tested with Ghidra 12.2 and JDK 25.

```powershell
python -IB tools/analyze_named.py
python -IB tools/analyze_named.py --check
```

Open `ghidra/named/flippydrive-named.gpr`. The project and `decomp/named/`
are ignored by Git and separate from the raw analysis. Close the named project
before reimporting. A repeat import requires explicit `--overwrite`. After
rebuilding, refresh selected programs with the following command or omit
`--images` to refresh all twelve.

```powershell
python -IB tools/analyze_named.py --overwrite --images main-ode stub-bin
```

Choose from `bootloader`, `main-ode`, `apploader`, `main`, `payload`, `backup`,
`remote`, `stub-bin`, `cubeboot`, `cubeboot-inner`, `swiss-gc` and
`swiss-inner`. GameCube export directories have a `gc-` prefix.
`main` is the disc loader at 0x81100000. `stub-bin` is the return stub at
0x80001800.

## Optional raw imports on Windows

[analyze.ps1](../tools/analyze.ps1) imports the extracted reference files
into a separate raw project. Complete the [full comparison and library
mapping](BUILD.md#tests) first. With `GHIDRA_HOME` and `JAVA_HOME` set,
run `.\tools\analyze.ps1 -Images bootloader,main-ode` from PowerShell.
The script preserves existing projects and export folders by default.
Back up manual edits before passing `-Overwrite` to replace selected programs
and their exports. The named workflow above does not need a raw import.

## Named import checks

The importer pins the release hashes, checks the linked ELF bytes at the
release addresses and verifies Ghidra's memory before analysis. The RP2040
inputs model flash and the startup copies into RAM. PowerPC wrappers contain
the rebuilt DOL sections or raw program code. `inputs.sha256` identifies each
program and its ELF. Absolute debug paths can change an ELF hash on a different
machine even when every program byte matches. `regions.tsv` records the
checked memory ranges.

`symbols.tsv` records the address, name, role, source and known size (zero when
unknown). The ordinary ELFs provide function names. Two bootloader anchors
use GNU linker wrappers. The importer verifies all 111 main-ODE veneers,
the short stubs that let ARM code call between flash and RAM.
`main-ode/branches.tsv` lists 149 internal Thumb BL instructions in `cmd_ipc`.
Ghidra treats them as long jumps within that function after checking each
destination. This changes only the analysis.

In each export, `sources.tsv` maps the selected
addresses to source files and lines. In the Ghidra Listing and the exported
pseudocode, look for `Matching build source` above each named function.
The first compiled instruction can point inside the body or a macro.

## Compressed programs

The two entry DOLs and their inner programs have different address spaces.
For cubeboot, the importer expands the gzip member at file offset `0x16c0`
and compares it with the complete inner DOL. Swiss packs a flat memory
image at `0x3700` with XZ. The importer compares that image with the
contiguous body of the inner DOL after its 256-byte header.

The Swiss loader uses both a cached mapping at `0x802545e0` and a
physical mapping at `0x002545e0`. The importer checks both load addresses
against the ELF. The first `0x74` bytes also appear in the cached block,
ending in `rfi`. That instruction continues at `startup` at `0x00254654`.
The Swiss application includes 48 named assembly fragments followed by
length words. The index marks the fragments separately. The importer
keeps their lengths as data labels. GCC clone names can contain dots in
`functions.tsv`. Ghidra prints them as underscores in C.

## Export checks

`functions.tsv` lists Ghidra's functions. `app.c` contains pseudocode for those
without the `LIB` tag, with three explicitly marked source excerpts in Swiss.
`Patch_Hypervisor`, `Patch_Miscellaneous` and `Patch_Video` are large enough
to exhaust the decompiler time or memory budget. Their exact C from
[patcher.c](https://github.com/OffBroadway/swiss-gc/blob/40a65cb37d1efd9271500d3e0566dec0bbd77930/cube/swiss/source/patcher.c)
is included at the corresponding addresses. The importer checks the source
file digest, matching ELF symbol, complete program bytes and exported text.
The offline explorer uses the source and disassembly views for these three.

Check `ghidra/named/*.log` for warnings about indirect
branches and unsupported instructions. `--check` verifies current inputs, maps,
function names and required C entries without starting Ghidra.

Ghidra's generic PowerPC decoder can stop at Gekko-specific instructions
such as `dcbz_l` and `psq_l`. The original assembly is available through
the source index. For complete instruction listings, run this optional step
in WSL after verification. The subshell protects existing listings.

```sh
source tools/env.sh
(
  set -eC
  powerpc-eabi-objdump -d -M gekko build/source/gamecube/main.elf > decomp/named/gc-main/gekko.asm
  powerpc-eabi-objdump -d -M gekko build/source/gamecube/stub.elf > decomp/named/gc-stub-bin/gekko.asm
  powerpc-eabi-objdump -d -M gekko build/source/gamecube/cubeboot.elf > decomp/named/gc-cubeboot/gekko.asm
)
```
