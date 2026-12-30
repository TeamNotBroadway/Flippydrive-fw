#!/usr/bin/env python3
"""Check calls in the firmware objects used by CMake after tools/check_all.sh.

    python3 tools/callseq_all.py [--strict] [IMAGE ...]

Always fail on a disagreement inside a byte-matched function. With --strict
also fail on any unmatched function whose call sequence differs.
"""
import argparse

import callseq
from rp_exact import BASE, ROOT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("images", nargs="*")
    args = parser.parse_args()
    failed = False
    for img in args.images or BASE:
        if img not in BASE:
            parser.error(f"Unknown image {img}")
        image = ROOT / f"original/extracted/flippydrive-{img}.bin"
        total = equal = resolved = count = 0
        for addr, func, obj, matched in callseq.functions(img):
            distance, ours, theirs = callseq.check(image, BASE[img], obj, func, addr, img)
            total += 1
            count += len(theirs)
            resolved += sum(not target.startswith("?") for target in theirs)
            if distance:
                print(f"{img} {func} ({obj.name}): distance {distance}, "
                      f"{len(ours)} compiled calls, {len(theirs)} original calls")
                failed |= matched or args.strict
            else:
                equal += 1
        if not total:
            raise ValueError(f"No functions checked for {img}")
        print(f"{img}: {equal}/{total} matching call sequences, {resolved}/{count} resolved targets")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
