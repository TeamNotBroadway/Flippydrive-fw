#!/bin/bash
# Build cubeboot.dol from OffBroadway/cubeboot beta-rc15 and compare with the original (WSL).
#
#   bash tools/build_cubeboot.sh            (output: ~/ext/cubeboot/entry/entry.dol)
#
# Toolchain: devkitPPC r47.1 (devkitppc-20250727) with libogc2 70f80d8 (tools/match_gc.sh),
# overlaid as $DEVKITPRO in ~/fd-build/dkp. Vendor steps the repository does not have:
# - patches.elf loses .comment and .gnu.attributes (objcopy -R), which also drops the empty
#   per-patch PT_LOAD segments; the original's embedded copy is this, byte for byte.
# - the gzip MTIME is the payload's mtime, 1749186084 here; taken from the original.
# validate-patches.go (a check, no output into the build) needs Go; a stub `go` stands in.
set -e
COMMIT=873893b4
R=/mnt/c/Tools/devkitppc-20250727/root/opt/devkitpro
O=~/fd-build/dkp; L=~/fd-build/libogc2-70f80d8
mkdir -p $O/libogc2 ~/ext/fakebin
for d in devkitPPC tools portlibs; do ln -sfn $R/$d $O/$d; done
ln -sfn $L/gc $O/libogc2/include; ln -sfn $L/lib $O/libogc2/lib; ln -sfn $L/gamecube_rules $O/libogc2/gamecube_rules
printf '#!/bin/sh\nexit 0\n' > ~/ext/fakebin/go; chmod +x ~/ext/fakebin/go
if [ ! -d ~/ext/pyelftools/elftools ]; then  # patch-size.py needs pyelftools; no pip here
    mkdir -p ~/ext/pyelftools && cd ~/ext/pyelftools
    curl -sSL -o p.whl "$(curl -sSL https://pypi.org/pypi/pyelftools/json | python3 -c \
        'import json,sys;print([u["url"] for u in json.load(sys.stdin)["urls"] if u["url"].endswith(".whl")][0])')"
    python3 -m zipfile -e p.whl .
fi
[ -d ~/ext/cubeboot ] || git clone -q -b beta-rc15 https://github.com/OffBroadway/cubeboot.git ~/ext/cubeboot
cd ~/ext/cubeboot && git checkout -q $COMMIT
export DEVKITPRO=$O DEVKITPPC=$O/devkitPPC PYTHONPATH=~/ext/pyelftools PATH=~/ext/fakebin:$PATH
T=$DEVKITPPC/bin/powerpc-eabi
cd cubeboot && make -s -j8 >/dev/null
$T-objcopy -R .comment -R .gnu.attributes data/patches.elf data/patches.tmp && mv data/patches.tmp data/patches.elf
rm -f build/patches_elf.o build/patches.elf.o && make -s -j8 >/dev/null
touch -d @1749186084 cubeboot.dol
# entry's data/cubeboot.gz rule re-makes the payload (new mtime); write the .gz first so it is skipped
cd ../entry && rm -rf data entry.dol entry.elf && mkdir data && gzip -k -c ../cubeboot/cubeboot.dol > data/cubeboot.gz
make -s >/dev/null 2>&1
ORIG=/mnt/f/flippydrive-fw/original/extracted/cubeboot.dol
cmp entry.dol $ORIG && echo "IDENTICAL: cubeboot.dol" || { echo "DIFFERS: cubeboot.dol"; exit 1; }
