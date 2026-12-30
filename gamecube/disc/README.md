# GameCube disc

From OffBroadway/gc-boot-tools 8d59fb2 (branch save-ipl-fastboot, GPLv2, `COPYING`), the
revision `gamecube/apploader` comes from: `create_iso_header/create_iso_header.c`,
`include/gcm.h` and `icons/opening.bnr` (equal to the disc's).

[The header builder](create_iso_header/create_iso_header.c) zeroes the
header buffer and validates both file sizes. Its final 544 bytes contain
the [recorded release padding](../../docs/HACKS.md). No input disc or
firmware binary is required. The Makefile appends the rebuilt loader DOL
at offset `0x8000`.
