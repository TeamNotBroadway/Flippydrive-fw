#!/bin/bash
# Exercise rebuilds with disposable inputs after check_all.sh --third-party.
set -euo pipefail
cd -P "$(dirname "$0")/.."
source tools/env.sh
work=$(mktemp -d "$HOME/fd-build/test-rules.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
jobs=${JOBS:-4}
reference=$PWD/original/extracted

# A stale CMake cache must fail before the driver builds GameCube code.
(
    export HOME="$work/home"
    mkdir -p "$HOME/fd-build/fw"
    for key in CMAKE_HOME_DIRECTORY CMAKE_C_COMPILER PICO_SDK_PATH; do
        printf '%s:INTERNAL=%s\n' "$key" "$work/wrong" > "$HOME/fd-build/fw/CMakeCache.txt"
        if fd_check_arm_build "$PWD" fw >"$work/error" 2>&1; then
            echo "Stale $key accepted" >&2
            exit 1
        fi
        grep -q 'Use a separate HOME' "$work/error"
    done
)

# An incomplete Swiss build can leave a stock libz.a in the SDK overlay.
# The drivers must check the installed archives and compiler before reuse.
(
    source tools/prepare_gc.sh
    gc_compiler=test-compiler
    swiss="$work/swiss"
    lib="$swiss/dkp/portlibs/ppc/lib"
    mkdir -p "$lib" "$swiss/libbuild"
    for file in "$lib"/lib{deflate,xxhash,z}.a; do echo fixture > "$file"; done
    if gc_swiss_zlib "$swiss"; then echo "Unstamped libraries accepted" >&2; exit 1; fi
    gc_library_stamp "$gc_portlibs_version" "$lib"/lib{deflate,xxhash,z}.a > "$swiss/libbuild/portlibs.done"
    test "$(gc_swiss_zlib "$swiss")" = "$lib/libz.a"
    if gc_compiler=wrong gc_swiss_zlib "$swiss"; then echo "Wrong compiler accepted" >&2; exit 1; fi
    echo stock > "$lib/libz.a"
    if gc_swiss_zlib "$swiss"; then echo "Substituted zlib accepted" >&2; exit 1; fi
)
echo "Rejected stale CMake caches and unverified Swiss archives."

# Import once. The optional editor metadata must also survive an import.
mkdir -p "$work/backup/art"
echo "local metadata" > "$work/backup/art/logo.scf"
make -s -j"$jobs" -C gamecube/backup BUILD="$work/backup"
cmp "$work/backup/backup.dol" "$reference/backup.dol"
grep -Fxq "local metadata" "$work/backup/art/logo.scf"
mkdir "$work/pristine"
cp -a "$work/backup/art" "$work/backup/titles.inc" "$work/pristine/"

# Use a blank 960x16 RGBA8 fixture with a valid TPL header. Decode it to a
# new PNG so the test can check the linked texture independently of mtime.
head -c 64 "$work/backup/font.tpl" > "$work/blank.tpl"
truncate -s $((64 + 960 * 16 * 4)) "$work/blank.tpl"
"$work/backup/gc_textures" decode "$work/blank.tpl" "$work/backup/art/font.png"
sed -i '1s/"[^"]*"/"FD regression title"/' "$work/backup/titles.inc"
sha256sum "$work/backup/art/"* "$work/backup/titles.inc" > "$work/inputs.sha256"
make -sB -j"$jobs" -C gamecube/backup BUILD="$work/backup" ORIGINAL="$work/absent.dol"
sha256sum -c --quiet "$work/inputs.sha256"
cmp "$work/blank.tpl" "$work/backup/font.tpl"
grep -aq "FD regression title" "$work/backup/backup.dol"
echo "Forced rebuild preserved edited PNGs and titles and used them in the backup build."

# Reuse the object directory but switch back to the older, unedited inputs.
make -sB -j"$jobs" -C gamecube/backup BUILD="$work/backup" ORIGINAL="$work/absent.dol" \
    ART="$work/pristine/art" TITLE_DIR="$work/pristine"
cmp "$work/backup/backup.dol" "$reference/backup.dol"
sha256sum -c --quiet "$work/inputs.sha256"
echo "Switching asset directories restored the original DOL without touching the edits."

make -s -j"$jobs" -C gamecube/apploader BUILD="$work/loader"
cmp "$work/loader/apploader.img" "$reference/gc/apploader.img"
make -n -C gamecube/apploader BUILD="$work/loader" -W ppc/apploader/config.h > "$work/loader.plan"
grep -q ' -c .*apploader.c' "$work/loader.plan"

stub=(-C gamecube/stub BUILD="$work/stub" PAYLOAD="$reference/gc/payload.dol")
make -B -j"$jobs" "${stub[@]}" > "$work/stub.log"
test "$(grep -c 'bin2s -a' "$work/stub.log")" = 1
cmp "$work/stub/main.dol" "$reference/gc/main.dol"
make -n "${stub[@]}" -W source/asm.h > "$work/asm.plan"
grep -q ' -c .*\.S' "$work/asm.plan"
make -n "${stub[@]}" -W "$reference/gc/payload.dol" > "$work/payload.plan"
grep -q 'gzip -6' "$work/payload.plan"
echo "The apploader and stub track their headers and payload. Parallel bin2s ran once."
