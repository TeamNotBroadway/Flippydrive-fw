# FlippyDrive 1.4.6 disc backup utility

The rebuilt `backup.dol` is byte-identical to the 353,088-byte release. All 28 mapped
application functions compile from C. The expected SHA-256 is
`5c7466427960884e9ec820fafa837e77530c7e5fda86f0687d8391e886cb8c00`.

## Source and licenses

The backup-specific routines were reconstructed from entry 5 of the
[1.4.6 package](../../docs/THIRD_PARTY.md). The [Makefile](Makefile) also
compiles shared graphics and text code from [the payload](../payload/) and
the adapted cubeboot DI routines. See their [origins](../payload/source/cubeboot/README.md)
and [GPLv2 license](../payload/source/cubeboot/LICENSE). The title database
and artwork are imported locally from the release. This reconstruction
does not establish redistribution rights for those assets.

The earlier roadmap asked about a possible CleanRip connection. Comparing
the application in [backup.c](backup.c) with the main programs in
[CleanRip a58af55](https://github.com/emukidid/cleanrip/blob/a58af553d27915b2519b222fa6f6e5a6ede7c6ad/source/main.c)
and [OffBroadway's fork c4a54ed](https://github.com/OffBroadway/cleanrip/blob/c4a54ed0d3480a046d899a7aa649b00e5fe10b18/source/main.c)
did not identify a matching implementation. Function names here are
inferred, and similar disc titles alone cannot establish the origin of
the code. Derivation from other files or earlier revisions remains open.

The complete DOL comparison establishes the match. The emulated reference
and rebuilt workers run identical code for release 1.4.6. Their scenarios
and expected results serve as regression tests for later changes.

## Build and verify

Run from the repository root in WSL after extracting the release. The build uses a host C compiler with libpng, devkitPPC r47.1 with elf2dol, zlib-ng 2.2.4 in compatibility mode and the same libogc2 revision (70f80d8) as the payload.

```sh
make -C gamecube/backup check RELEASE=true \
    DEVKITPRO="$HOME/fd-build/toolchain/devkitpro" \
    OGC="$HOME/fd-build/libogc2-70f80d8"
```

The paths shown are the defaults. Run `bash tools/build_swiss.sh` first
or set `ZLIB=/absolute/path/to/libz.a`. The Makefile prefers the archive in
`$FD_THIRD_PARTY/swiss/dkp/portlibs/ppc/lib` after Swiss records a completed
portlibs build. `FD_THIRD_PARTY` defaults to `$HOME/fd-build/third-party`.
The build drivers also check the recorded compiler and archive digests.
Stock portlibs zlib 1.3 changes library addresses. Use `RELEASE=true`
to require a complete byte match. The Swiss archive selects that check
by default.

Output goes under `build/backup/`. The Makefile compiles the payload's GX, text and shared DI sources directly. `backup_video.c` adds two framebuffer diagnostics before video configuration. `order.ld` interleaves the additional DI routines with those shared with the payload. No executable bytes are extracted from the reference.

`assets.py` checks the original SHA-256 and decodes the 2,192 big-endian CRC and title-pointer records into C initializers, preserving order, duplicate CRCs and the original title encoding. The first match matters. The first build also imports two editable PNGs under `build/backup/art/`. [The shared rules](../textures.mk) rebuild both TPLs from these PNGs. Existing images and `titles.inc` are preserved. Set `ART` and `TITLE_DIR` to the directories containing the PNGs and `titles.inc` to reuse them in an independent build.

[titles.c](titles.c) compiles the title table once. Its object comes before the
video and worker objects so the linker sees the title strings first. All log
messages come from their C call sites. The ID check in [backup.c](backup.c)
puts the successful read message before the error diagnostics, preserving
the release string order. [constants.s](constants.s) sets the order of the
mergeable floating-point constants.

`layout.c` overrides libogc2's weak arena limit at 0x800592ec to reserve the dump buffer. Each DI routine is partially linked on its own so the linker can interleave both code and unwind records from the shared and backup-specific sources. The section order in `order.ld` reproduces all function addresses without padding individual functions. Branch probabilities in `dump_thread` and `check_disc` reproduce GCC block order, register saves and unwind metadata. They are compiler hints only.

`symbols.tsv` lists the original address, function name, decimal size and build object for the contiguous application region `[0x80005348, 0x80007b90)`. Names are inferred. Startup, libraries and data are excluded. `verify.py` checks the linked textures and all title records, compares linked function bodies, then uses the relocation masks from `tools/symmatch.py` to compare the object code at the mapped original addresses. Masked comparisons do not validate resolved call targets or data addresses.

With the matching dependencies all 10,312 application text bytes match after linking, including call targets and absolute data addresses. The release check also compares the entire DOL, including the header, libraries, graphics, title data, unwind records and initialized variables.

## Differential tests

Run with Python 3, Unicorn 2.1.4 and llvm-nm on PATH. The optional `--nm` argument accepts a path to powerpc-eabi-nm instead.

```sh
python -B gamecube/backup/test_ppc.py --full
```

The test executes the menu, disc probe and worker from each DOL. It compares traces and results for single- and multi-disc headers, drive and read errors, write errors, successful and failed CRC lookups, file-open failure and a complete batch. With `--full` it checks all 8,911 reads and 142,576 writes through the final close. DI, CRC, scheduling, graphics and other external calls are simulated. The test uses a sentinel to check CRC chaining. It does not exercise the library's CRC implementation. Hardware and concurrent execution remain untested.

## Recovered behavior

A starts a disc check. The probe switches to the physical drive, waits 100 ms, resets it, requests the disc ID and checks the magic at header offset 0x1c. It derives the temporary filename from the title, revision and optional disc number. X starts fallback mode. Z is advertised as disabled and has no action.

The worker fills `[0x80338000, 0x81800000)` in 133 reads of 160 KiB each, feeding each read into CRC32. It switches back to the file API, waits 10 ms, then writes 2,128 chunks of 10 KiB. There are 67 batches per 0x57058000-byte image. The UI averages bytes read and written for progress, displays 1392 MiB and recalculates ETA every 60 frames. After the file closes, the menu searches the CRC table and requests a rename on the first hit.

| Original address | Data |
| --- | --- |
| 0x8002bca0 / 0x8003ace0 | Font and backup logo TPLs |
| 0x80041120 / 0x80049da8 | Title strings and CRC records |
| 0x800592dc | Title count |
| 0x800592ec / 0x800592f0 | Arena high bound 0x80338000 and worker handle initialized to -1 |
| 0x80059348 / 0x8005934c / 0x80059350 | Error message pointer, menu state, running CRC |
| 0x80059368 / 0x8005936c / 0x80059370 | Bytes written, bytes read, output descriptor |
| 0x8005d5e0 / 0x80065c58 | Disc header and dump buffer pointer |
| 0x8005dc58 / 0x80065cc0 | Worker stack (0x8000 bytes) and result buffer (40-byte slot) |
| 0x80065ce8 / 0x80065de8 | Sanitized name and output path |

**Use this build for comparison only.** It preserves apparent release bugs. A failed worker ID check returns without setting the error screen. A failed write exits only the inner loop. The rename routine discards the original path, copies the new path into the first entry and leaves the second entry largely uninitialized. The filename and logging paths also retain the original fixed-buffer assumptions.
