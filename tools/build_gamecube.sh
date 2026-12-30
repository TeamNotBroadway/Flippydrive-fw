#!/bin/bash
# Ordinary GameCube build. No package, extracted binaries or symbol analysis.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: bash tools/build_gamecube.sh [--assets DIR] [--no-verify] [--reuse-third-party]

Build the boot disc and five standalone GameCube entries in Linux/WSL.
Use devkitPPC r47.1 (tools/setup_ppc.py), a host compiler and libpng.
The default input directory is the project's build/. To save just the
editable inputs for a fresh tree, run this from an already imported tree:

  mkdir -p ~/fd-assets
  (cd build && cp --parents {art,backup/art,remote/art}/{font,logo}.png \
      backup/titles.inc ~/fd-assets/)
  bash tools/build_gamecube.sh --assets ~/fd-assets

The build reads those seven files in place. By default each output must
match FlippyDrive 1.4.6. Use --no-verify to rebuild after editing source,
PNGs or titles.inc and print the new hashes without comparing them.
After a full build, --reuse-third-party keeps the built cubeboot.dol,
swiss-gc.dol and Swiss zlib-ng archive for quicker local iterations.
EOF
}

root=$(cd "$(dirname "$0")/.." && pwd -P)
assets=$root/build
flags=()
reuse=false
while (( $# )); do
    case "$1" in
        --assets)
            [[ $# -ge 2 && -n $2 && $2 != --* ]] || { usage >&2; exit 2; }
            assets=$(realpath -m -- "$2")
            shift 2 ;;
        --no-verify) flags=(--no-verify); shift ;;
        --reuse-third-party) reuse=true; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option $1" >&2; usage >&2; exit 2 ;;
    esac
done
cd "$root"
source tools/env.sh
source tools/prepare_gc.sh
if ! "$reuse"; then fd_check_build_tools; fi

for input in {art,backup/art,remote/art}/{font,logo}.png backup/titles.inc; do
    if [[ ! -f $assets/$input || ! -s $assets/$input || ! -r $assets/$input ]]; then
        echo "Missing, empty or unreadable input $assets/$input. See --help for the required layout." >&2
        exit 1
    fi
done

B=$HOME/fd-build
jobs=${JOBS:-8}
FD_THIRD_PARTY=$(realpath -m -- "${FD_THIRD_PARTY:-$B/third-party}")
export FD_THIRD_PARTY
# Keep the linked inputs and output locations in sync across all seven makes.
unset BUILD TEXTURES PAYLOAD APPLOADER DOL
mkdir -p "$B"
prepare_libogc2

# The Makefiles use unquoted paths. Give external inputs with spaces a
# temporary, Make-friendly name without copying or overwriting any artwork.
if [[ $assets == *[!a-zA-Z0-9._/-]* ]]; then
    alias_dir=$(mktemp -d "$B/gc-inputs.XXXXXXXX")
    trap 'rm -f -- "$alias_dir/files"; rmdir -- "$alias_dir"' EXIT
    ln -s "$assets" "$alias_dir/files"
    assets=$alias_dir/files
fi

# Force a relink even when switching input directories or reusing older
# timestamps. -o excludes the Makefiles' one-time import rules from -B.
build_with_art() {
    local target=$1 art=$2
    shift 2
    make -sB -j"$jobs" -C "gamecube/$target" ART="$art" \
        -o "$art/font.png" -o "$art/logo.png" "$@"
}
check() { check_gc_image "${1##*/}" "$1" "${flags[@]}"; }

if "$reuse"; then
    echo "Reusing cubeboot and Swiss from the previous build"
    check build/cubeboot.dol
    check build/swiss-gc.dol
fi

echo "Building GameCube boot disc"
make -sB -j"$jobs" -C gamecube/apploader
check "$B/gc-apploader/apploader.img"
build_with_art payload "$assets/art"
check "$B/gc-payload/payload.dol"
make -sB -j"$jobs" -C gamecube/stub
check "$B/gc-stub/main.dol"
make -sB -j"$jobs" -C gamecube/disc
check "$B/gc-disc/disc.iso"

echo "Building standalone GameCube entries"
make -sB -j"$jobs" -C gamecube/stub-bin
check "$B/gc-stub-bin/stub.bin"
build_with_art remote "$assets/remote/art"
check build/remote/remote.dol
if ! "$reuse"; then
    bash tools/build_cubeboot.sh "${flags[@]}"
    bash tools/build_swiss.sh "${flags[@]}"
fi
# Require the zlib-ng archive built by Swiss, even for edited builds.
if ! zlib=$(gc_swiss_zlib "$FD_THIRD_PARTY/swiss"); then
    echo "Missing or stale Swiss libraries. Run a full GameCube build without --reuse-third-party." >&2
    exit 1
fi
build_with_art backup "$assets/backup/art" TITLE_DIR="$assets/backup" -o "$assets/backup/titles.inc" \
    ZLIB="$zlib"
check build/backup/backup.dol

mkdir -p build/source/gamecube
cp "$B/gc-apploader/"apploader.{img,elf} "$B/gc-stub/"main.{dol,elf} \
    "$B/gc-payload/"payload.{dol,elf} "$B/gc-stub-bin/"stub.{bin,elf} \
    "$B/gc-disc/disc.iso" build/source/gamecube/
cp "$B/gc-stub-bin/stub.bin" build/
if (( ${#flags[@]} )); then
    echo "GameCube build complete. Release comparisons skipped."
else
    echo "All nine GameCube images match FlippyDrive 1.4.6."
fi
