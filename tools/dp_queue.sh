#!/bin/bash
# Run tools/dp_batch.sh over IMAGE:FUNC arguments K at a time, SECONDS per group (WSL, background).
#
#   bash tools/dp_queue.sh SECONDS K IMAGE:FUNC [IMAGE:FUNC ...]
#
# Each group's permuter log is kept as permute_out/dp_queue_N.log; dp_best.py output for all
# functions goes to permute_out/dp_queue.txt at the end.
cd "$(dirname "$0")/.."
T=$1; K=$2; shift 2
all=("$@"); fns=()
for a in "${all[@]}"; do fns+=("${a#*:}"); done
for ((i = 0; i < ${#all[@]}; i += K)); do
    bash tools/dp_batch.sh "$T" "${all[@]:i:K}"
    cp permute_out/dp_batch.log "permute_out/dp_queue_$((i / K)).log"
done
python3 tools/dp_best.py "${fns[@]}" > permute_out/dp_queue.txt 2>&1
echo DONE >> permute_out/dp_queue.txt
