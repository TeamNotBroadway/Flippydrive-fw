#!/bin/bash
# Identify functions in the payload and standalone GameCube tools. Run under Linux/WSL.
set -e
cd "$(dirname "$0")/.."
source tools/env.sh
source tools/prepare_gc.sh
prepare_libogc2
O=$OGC_BUILD
CC="powerpc-eabi-gcc -mogc -mcpu=750 -meabi -mhard-float"
L=$DEVKITPPC/powerpc-eabi/lib/$($CC -print-multi-directory)
G=$(dirname "$($CC -print-libgcc-file-name)")
mkdir -p syms
for name in gc/payload backup remote; do
    python3 -I tools/symmatch.py "original/extracted/$name.dol" 0 "syms/gc-${name##*/}.lib.tsv" \
        "$O"/lib/cube/*.a "$O"/cube/*asm*.o "$O"/cube/ogc_crt0.o "$L"/{libc.a,libm.a,libsysbase.a,crtmain.o} \
        "$G"/{libgcc.a,crtbegin.o,crtend.o,ecrti.o,ecrtn.o} "$@"
done
