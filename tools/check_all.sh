#!/bin/bash
# Build the recovered code and compare ordinary links with release 1.4.6 (in WSL).
# Needs original/update.fpkg. Stops at the first image that is not identical; ends with each RP2040
# image's bytes by source (docs/EXACT_BUILD.md).
#
#   bash tools/check_all.sh [--skip-gc] [--third-party]
# --skip-gc reuses the GameCube outputs in ~/fd-build. --third-party also builds Swiss and cubeboot.
set -eo pipefail
cd -P "$(dirname "$0")/.."
source tools/env.sh
O=original/extracted
B=~/fd-build
FD_THIRD_PARTY=$(realpath -m -- "${FD_THIRD_PARTY:-$B/third-party}")
export FD_THIRD_PARTY
LOG=$B/check_all.log
skip_gc=false
third_party=false
for arg in "$@"; do
    case "$arg" in
        --skip-gc) skip_gc=true ;;
        --third-party) third_party=true ;;
        *) echo "Unknown option $arg" >&2; exit 2 ;;
    esac
done

fd_check_arm_build "$PWD" fw
if ! "$skip_gc" || "$third_party"; then
    source tools/prepare_gc.sh
    check_devkitppc "$DEVKITPRO"
fi
mkdir -p "$B" build
: > "$LOG"

same() {  # same BUILT ORIGINAL LABEL
    if cmp -s "$1" "$2"; then echo "identical  $3"; else echo "DIFFERS    $3 ($1 vs $2)"; exit 1; fi
}
step() { echo "--- $*" >> $LOG; "$@" >> $LOG 2>&1 || { echo "FAILED: $* (see $LOG)"; exit 1; }; }

echo '867a7fd81bfa4fff42676a5d8c7f411a24e8ec7f1fcd976f410783aef1af0b1b  original/update.fpkg' | sha256sum -c -
step python3 -I tools/fpkg.py original/update.fpkg $O
step python3 -I tools/gcdisc.py $O/flippydrive-bootloader.bin $O/gc

if ! "$skip_gc"; then
    # An edited build can leave newer objects compiled from another
    # --assets directory. Rebuild from this checkout's inputs every time.
    step make -B -C gamecube/apploader
    step bash tools/match_gc.sh
    step make -B -C gamecube/payload
    step make -B -C gamecube/stub
    step make -B -C gamecube/disc
    step make -B -C gamecube/stub-bin
    step make -B -C gamecube/remote check
fi
if "$third_party"; then
    # backup.dol uses the zlib-ng archive built by Swiss.
    step bash tools/build_cubeboot.sh
    step bash tools/build_swiss.sh
fi
if ! "$skip_gc"; then
    if ! zlib=$(gc_swiss_zlib "$FD_THIRD_PARTY/swiss"); then
        if "$third_party"; then
            echo "Swiss portlibs did not pass verification. See $LOG." >&2
            exit 1
        fi
        zlib=$DEVKITPRO/portlibs/ppc/lib/libz.a
    fi
    step make -B -C gamecube/backup ZLIB="$zlib" check
    grep 'byte-identical linked bodies' "$LOG"
fi
same $B/gc-stub-bin/stub.bin $O/stub.bin "GameCube return stub.bin"
same build/remote/remote.dol $O/remote.dol "GameCube remote.dol"
same $B/gc-apploader/apploader.img $O/gc/apploader.img "GameCube apploader.img"
same $B/gc-payload/payload.dol $O/gc/payload.dol "GameCube payload.dol"
for asset in font logo; do
    same "$B/gc-payload/textures/$asset.tpl" "$O/gc/$asset.tpl" "GameCube $asset.tpl"
done
same $B/gc-stub/main.dol $O/gc/main.dol "GameCube main.dol"
same $B/gc-disc/disc.iso $O/gc/disc.iso "GameCube disc image"
mkdir -p build/source/gamecube
cp "$B/gc-apploader/"apploader.{img,elf} "$B/gc-stub/"main.{dol,elf} \
    "$B/gc-payload/"payload.{dol,elf} "$B/gc-stub-bin/"stub.{bin,elf} \
    "$B/gc-disc/disc.iso" build/source/gamecube/

step bash tools/wsl_build.sh . fw "-DGC_DISC=$B/gc-disc/disc.iso"
step python3 tools/check_pio.py
for i in bootloader main-ode; do
    same "$B/fw/$i/flippydrive-$i.bin" "$O/flippydrive-$i.bin" "RP2040 $i (ordinary link)"
    step python3 tools/rp_exact.py $i
    same $B/exact-$i/flippydrive-$i.bin $O/flippydrive-$i.bin "RP2040 $i (exact build)"
    mkdir -p "build/source/$i" "build/exact-$i"
    cp "$B/fw/$i/flippydrive-$i."{elf,bin} "$B/fw/flippydrive-$i.elf.map" "build/source/$i/"
    cp "build/source/$i/flippydrive-$i.bin" build/
    cp "$B/exact-$i/"{status,sections,unplaced,gaps}.tsv "$B/exact-$i/exact.elf" "build/exact-$i/"
done
python3 tools/exact_summary.py --check > build/summary.md
python3 tools/equiv.py --md > build/equivalence.md
python3 tools/callseq_all.py --strict | tee build/calls.txt

cp "$B/gc-stub-bin/stub.bin" build/
entries=(build/flippydrive-bootloader.bin build/flippydrive-main-ode.bin build/stub.bin build/remote/remote.dol)
if "$third_party" || cmp -s build/backup/backup.dol "$O/backup.dol"; then
    same build/backup/backup.dol "$O/backup.dol" "GameCube backup.dol"
    entries+=(build/backup/backup.dol)
else
    echo "original   GameCube backup.dol (use --third-party for the matching zlib)"
fi
if "$third_party"; then
    for dol in cubeboot.dol swiss-gc.dol; do
        same "build/$dol" "$O/$dol" "$dol"
        entries+=("build/$dol")
    done
fi
# Test the existing replacement workflow and also generate every FPK1 and
# FIM1 field independently from the recovered package layout.
step python3 -I tools/fpkg.py --pack original/update.fpkg "$B/repacked.fpkg" "${entries[@]}"
same "$B/repacked.fpkg" original/update.fpkg "update.fpkg (template repack)"
if (( ${#entries[@]} == 7 )); then
    step python3 -I tools/fpkg.py --assemble build/update.fpkg "${entries[@]}" \
        "$O/esp_bootldr.bin" "$O/esp_parttab.bin" "$O/esp_ode.bin"
else
    cp "$B/repacked.fpkg" build/update.fpkg
fi
same build/update.fpkg original/update.fpkg "update.fpkg"
step python3 -I tools/build_recovery.py build/update.fpkg build/recovery.uf2
if [[ -e original/recovery.uf2 ]]; then
    same build/recovery.uf2 original/recovery.uf2 "recovery.uf2"
fi
if "$third_party"; then
    cp build/backup/backup.dol build/remote/remote.dol build/{cubeboot,swiss-gc}.dol build/source/gamecube/
    if [[ ! -e build/source/upstream && -z ${FD_UPSTREAM:-} ]]; then
        step python3 -I tools/export_upstream.py
    fi
    step python3 -B tools/source_index.py
    grep 'Source index:' "$LOG"
fi
sha256sum build/update.fpkg build/recovery.uf2
grep -E ' (original|replaced) +len=' "$LOG" > build/package-entries.txt
cat build/package-entries.txt
cp "$LOG" build/check_all.log

echo
grep -A1 "src.tsv functions from C" "$LOG" | grep -v "^--"
