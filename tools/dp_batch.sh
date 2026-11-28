#!/bin/bash
# decomp-permuter over several functions in one run (WSL, meant for the background).
#
#   bash tools/dp_batch.sh SECONDS IMAGE:FUNC [IMAGE:FUNC ...]
#
# Sets up permute_out/dp/FUNC with tools/dp_setup.py (overwriting it), then runs one permuter
# over all of them for SECONDS with 18 threads. `python3 tools/dp_best.py FUNC...` lists the
# best output per function.
cd "$(dirname "$0")/.."
T=$1; shift
dirs=()
for a in "$@"; do
    img=${a%%:*}; fn=${a#*:}
    rm -rf permute_out/dp/$fn
    python3 tools/dp_setup.py $img $fn > permute_out/dp_setup_$fn.log 2>&1 \
        && dirs+=(permute_out/dp/$fn) || echo "setup failed: $fn" >&2
done
PYTHONPATH=~/ext/dp-shim timeout $T python3 ~/ext/decomp-permuter/permuter.py \
    --better-only --quiet -j18 "${dirs[@]}" > permute_out/dp_batch.log 2>&1
echo DONE >> permute_out/dp_batch.log
