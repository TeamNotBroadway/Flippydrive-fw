#!/bin/bash
# OffBroadway/cubeboot beta-rc15 using devkitPPC r47.1 and libogc2 70f80d8.
# Optional offline inputs in build/third-party: cubeboot.git and pyelftools.whl.
set -euo pipefail
# Make's wildcard order determines the link order of the embedded patches.
export LC_ALL=C
root=$(cd "$(dirname "$0")/.." && pwd -P)
source "$root/tools/env.sh"
source "$root/tools/prepare_gc.sh"
if (( $# > 1 )) || [[ $# == 1 && $1 != --no-verify ]]; then
    echo "Usage: bash tools/build_cubeboot.sh [--no-verify]" >&2
    exit 2
fi
cache=$root/build/third-party
work=${FD_THIRD_PARTY:-$HOME/fd-build/third-party}/cubeboot
image=${DEVKITPRO:-}
check_devkitppc "$image"
ogc=${LIBOGC2:-${OGC_BUILD:-$HOME/fd-build/libogc2-70f80d8}}
commit=873893b425df192585da8d68b20860f59d70e12d
[[ -x $image/devkitPPC/bin/powerpc-eabi-gcc && -f $ogc/lib/cube/libogc.a ]] || {
    echo "Need devkitPPC r47.1 in $image and built libogc2 70f80d8 in $ogc" >&2
    exit 1
}

export DEVKITPRO=$work/dkp TMPDIR=$work/tmp
export DEVKITPPC=$DEVKITPRO/devkitPPC
export PATH=$DEVKITPPC/bin:$DEVKITPRO/tools/bin:$PATH
mkdir -p "$cache" "$DEVKITPRO/libogc2" "$TMPDIR"
for d in devkitPPC tools portlibs; do ln -sfn "$image/$d" "$DEVKITPRO/$d"; done
ln -sfn "$ogc/gc" "$DEVKITPRO/libogc2/include"
ln -sfn "$ogc/lib" "$DEVKITPRO/libogc2/lib"
ln -sfn "$ogc/gamecube_rules" "$DEVKITPRO/libogc2/gamecube_rules"

# Python can import directly from the pinned wheel, without installing it.
wheel=$cache/pyelftools.whl
digest=013df952a006db5e138b1edf6d8a68ecc50630adbd0d83a2d41e7f846163d738
if [[ ! -f $wheel ]]; then
    (
        partial=$(mktemp "$wheel.XXXXXXXX")
        trap 'rm -f -- "$partial"' EXIT
        curl -fsSL --retry 3 -o "$partial" https://files.pythonhosted.org/packages/af/43/700932c4f0638c3421177144a2e86448c0d75dbaee2c7936bda3f9fd0878/pyelftools-0.32-py3-none-any.whl
        echo "$digest  $partial" | sha256sum -c --quiet
        mv "$partial" "$wheel"
    )
fi
echo "$digest  $wheel" | sha256sum -c --quiet
export PYTHONPATH=$wheel

# A fresh source tree prevents stale embedded patches or compressed data.
src=$(mktemp -d "$work/src.XXXXXXXX")
trap 'rm -rf -- "$src"' EXIT
select_upstream cubeboot "$commit"
if [[ -n $upstream ]]; then
    cp -R "$upstream/"{cubeboot,entry,patches} "$src/"
    # ZIP extraction on Windows or with python -m zipfile drops the mode.
    chmod u+x "$src/patches/scripts/patch-size.py"
else
    repo=$cache/cubeboot.git
    if [[ ! -d $repo ]]; then git init -q --bare "$repo"; fi
    if ! git -C "$repo" cat-file -e "$commit^{commit}" 2>/dev/null; then
        git -C "$repo" fetch -q --no-tags --depth=1 https://github.com/OffBroadway/cubeboot.git "$commit:refs/heads/beta-rc15"
    fi
    git -C "$repo" archive "$commit" | tar -x -C "$src"
fi
cd "$src"
make -s -C patches -j"${JOBS:-8}" >"$work/patches.log"
# Repeat validate-patches.go's relocation check with the same pyelftools
# dependency as patch-size.py, so this build needs no Go installation.
python3 - <<'PY'
from elftools.elf.elffile import ELFFile

with open("patches/patches.elf", "rb") as src:
    elf = ELFFile(src)
    symbols = list(elf.get_section_by_name(".symtab").iter_symbols())
    targets = {s.name for s in symbols if s["st_shndx"] == "SHN_ABS"}
    reloc = elf.get_section_index(".reloc")
    patches = {s.name for s in symbols if s["st_shndx"] == reloc} - {"", "_patches_end"}
    versions = "ntsc10 ntsc11 ntsc12_001 ntsc12_101 pal10 pal11 pal12".split()
    missing = {f"{v}_{name}" for v in versions for name in patches} - targets
    if not patches or missing:
        raise SystemExit(f"Invalid patch table. Missing targets {sorted(missing)}")
PY

# Reproduce the vendor's objcopy passes, including removal of empty PT_LOADs.
mkdir -p cubeboot/data
objcopy=$DEVKITPPC/bin/powerpc-eabi-objcopy
"$objcopy" -R .comment -R .gnu.attributes patches/patches.elf cubeboot/data/patches.elf
"$objcopy" -R .comment -R .gnu.attributes cubeboot/data/patches.elf
# Retain source lines in the two executable ELFs. patches.elf is an embedded
# resource and must be built without the extra debug sections.
debug="-g -fdebug-prefix-map=$src=${upstream:-$root/build/source/upstream/cubeboot}"
make -s -C cubeboot CPPFLAGS="$debug" >"$work/cubeboot.log"

# gzip stores both the basename and the original build's Unix timestamp.
touch -d @1749186084 cubeboot/cubeboot.dol
mkdir -p entry/data
gzip -c cubeboot/cubeboot.dol >entry/data/cubeboot.gz
make -s -C entry CPPFLAGS="$debug" >"$work/entry.log"
check_gc_image cubeboot.dol entry/entry.dol "$@"
cp entry/entry.dol "$root/build/cubeboot.dol"
out=$root/build/source/gamecube
mkdir -p "$out"
for ext in elf dol; do
    cp "entry/entry.$ext" "$out/cubeboot.$ext"
    cp "cubeboot/cubeboot.$ext" "$out/cubeboot-inner.$ext"
done
echo "Built build/cubeboot.dol"
