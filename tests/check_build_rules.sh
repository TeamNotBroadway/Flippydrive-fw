#!/bin/bash
# Exercise rebuilds with disposable inputs after check_all.sh --third-party.
set -euo pipefail
cd -P "$(dirname "$0")/.."
source tools/env.sh
work=$(mktemp -d "$HOME/fd-build/test-rules.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
jobs=${JOBS:-4}
reference=$PWD/original/extracted

# Import once. The optional editor metadata must also survive an import.
mkdir -p "$work/backup/art"
echo "local metadata" > "$work/backup/art/logo.scf"
make -s -j"$jobs" -C gamecube/backup BUILD="$work/backup"
cmp "$work/backup/backup.dol" "$reference/backup.dol"
grep -Fxq "local metadata" "$work/backup/art/logo.scf"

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
