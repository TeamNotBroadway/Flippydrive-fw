#!/bin/bash
# Ordinary 1.4.6 link and assembly. No reference package or comparison linker.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: bash tools/build_from_source.sh [--assets DIR] [--esp-dir DIR]
       [--no-package] [--reuse-third-party] [--no-verify]

Run on Linux or WSL with the toolchains documented in docs/BUILD.md.
--assets DIR   Six PNGs and backup/titles.inc. Default is build/.
               See tools/build_gamecube.sh --help for the directory layout.
--esp-dir DIR  Location of esp_bootldr.bin, esp_parttab.bin and esp_ode.bin.
               Default is original/extracted/. These stay encrypted.
--no-package   Build just the seven source entries, without any ESP32 inputs.
--reuse-third-party  Reuse the previously built cubeboot, Swiss and zlib-ng.
--no-verify    Allow changes to the source and assets. Print new hashes.
               The three opaque entries must always be the 1.4.6 originals.

The default build verifies all release hashes and creates build/source/update.fpkg
and build/source/recovery.uf2. Either --no-verify or --no-package skips the UF2.
EOF
}

root=$(cd "$(dirname "$0")/.." && pwd -P)
esp=$root/original/extracted
gc=()
verify=true
package=true
while (( $# )); do
    case "$1" in
        --assets|--esp-dir)
            [[ $# -ge 2 && -n $2 && $2 != --* ]] || { usage >&2; exit 2; }
            path=$(realpath -m -- "$2")
            if [[ $1 == --assets ]]; then gc+=(--assets "$path"); else esp=$path; fi
            shift 2 ;;
        --no-package) package=false; shift ;;
        --reuse-third-party) gc+=("$1"); shift ;;
        --no-verify) verify=false; gc+=("$1"); shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option $1" >&2; usage >&2; exit 2 ;;
    esac
done
cd "$root"
source tools/env.sh
fd_check_arm_build "$root" fw-source

digest() {
    local path=$1 expected=$2 actual
    [[ -s $path && -f $path ]] || { echo "Missing or empty file $path" >&2; exit 1; }
    actual=$(sha256sum < "$path")
    actual=${actual%% *}
    printf '%s  %s\n' "$actual" "${path##*/}"
    if [[ ${3:-true} == true && $actual != "$expected" ]]; then
        echo "SHA-256 mismatch for $path. Expected $expected for release 1.4.6." >&2
        exit 1
    fi
}

if "$package"; then
    echo "Checking opaque ESP32 entries"
    digest "$esp/esp_bootldr.bin" 988d28c702ce2e336bbbc86f0c00d0257b63a1ebff3c7d789ff2aa369b9bb216
    digest "$esp/esp_parttab.bin" c4aa801ca2b6bd133a189f7b7c3654c76fa1b0be665f579f280c9721b64b7528
    digest "$esp/esp_ode.bin" 7548ab45f7ade7b088c5cc351de888f5915c463624cbfa283aac2822ff39995d
fi

bash tools/build_gamecube.sh "${gc[@]}"
echo "Building RP2040 firmware"
B=$HOME/fd-build
# Keep the ordinary link separate from the comparison build's CMake cache.
bash tools/wsl_build.sh . fw-source "-DGC_DISC=$B/gc-disc/disc.iso"
out=build/source
for image in bootloader main-ode; do
    mkdir -p "$out/$image"
    cp "$B/fw-source/$image/flippydrive-$image."{elf,bin} \
       "$B/fw-source/flippydrive-$image.elf.map" "$out/$image/"
done
boot=$out/bootloader/flippydrive-bootloader.bin
main=$out/main-ode/flippydrive-main-ode.bin
digest "$boot" fe5e50476db8ed0efd653b67fe064031da2e44882d64e948d769c93c0a64bf7e "$verify"
digest "$main" cadba95956d8df7a247e3d872714ebda83ff6911c0a46108f759e14ec7be7f34 "$verify"
cp build/backup/backup.dol build/remote/remote.dol build/{cubeboot,swiss-gc}.dol "$out/gamecube/"
if "$package"; then
    echo "Assembling all ten entries with fresh headers"
    python3 -I tools/fpkg.py --assemble "$out/update.fpkg" "$boot" "$main" \
        "$out/gamecube/"{stub.bin,backup.dol,remote.dol,cubeboot.dol,swiss-gc.dol} \
        "$esp/"{esp_bootldr.bin,esp_parttab.bin,esp_ode.bin}
    digest "$out/update.fpkg" 867a7fd81bfa4fff42676a5d8c7f411a24e8ec7f1fcd976f410783aef1af0b1b "$verify"
    echo "Built $out/update.fpkg"
    if "$verify"; then
        python3 -I tools/build_recovery.py "$out/update.fpkg" "$out/recovery.uf2"
    else
        echo "Skipping release-only recovery.uf2. Any previous UF2 is unchanged."
    fi
else
    echo "Built seven entries in $out. Package assembly skipped."
fi
