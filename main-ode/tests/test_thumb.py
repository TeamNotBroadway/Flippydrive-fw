#!/usr/bin/env python3
"""Differential ARM Thumb tests for the original and ordinary main-ODE builds."""
import argparse
from pathlib import Path
import struct
import sys

from thumb import Firmware, ROOT, check
from audio_cases import Audio, tracks
from ipc_cases import IPC, FLASH_FD, commands
from stream_cases import Stream, BASE, DATA, requests


def cases():
    for cls, inputs in ((IPC, commands), (Stream, requests), (Audio, tracks)):
        for case in inputs():
            prefix = f"{cls.function}/{case.name}"
            yield prefix + "/core0", cls, case, {}
            yield prefix + "/core1", cls, case, {"core": 1}
            # Simulate each early exit from core 1 logging. Start with a
            # different stack pattern to expose uninitialised reply fields.
            for queue in ("full", "exhausted"):
                yield prefix + "/core1-" + queue, cls, case, dict(core=1, queue=queue, stack_fill=0)


def verify_reference(cls, case, result):
    """Catch broken fixtures even if both images would produce the same trace."""
    events = result["events"]
    if cls is IPC:
        n = {0: 8, 1: 1, 2: 8, 3: 40, 5: 1, 6: 8, 11: 1, 15: 72, 24: 1}.get(case.sub, 0)
        if case.sub == 15 and case.fd == FLASH_FD and case.fail and not case.eof:
            n = 0
        words = [e for e in events if e[0] == "PIO"]
        check(len(words) == n and all(e[1] == 2 for e in words), f"Expected {n} PIO words on SM2")
        check(events.count(("gpio_get_all",)) == n, "Missing GPIO sample after PIO write")
        failed_read = case.sub == 8 and (case.fd == 0 or bool(case.fail))
        check(result["return"] == int(failed_read), "Unexpected IPC return")
        if case.fail:
            check(any(e[0] == case.fail for e in events), f"Did not reach {case.fail}")
    elif cls is Stream:
        start = BASE + case.offset
        check(result["return"] == 0 and result["transmitted"] == DATA[start:start + case.size],
              "DMA output disagrees with the requested synthetic file slice")
    else:
        reads = [e for e in events if e[0] == "fileapi_read_buf"]
        check(bool(reads) == bool(case.free) and all(e[3] == case.fd for e in reads),
              "Unexpected audio read count or file handle")


def brief(item):
    if isinstance(item, bytes) and (len(item) > 64 or len(repr(item)) > 96):
        return f"<{len(item)} bytes, {item[:16].hex()}...>"
    if isinstance(item, tuple):
        return "(" + ", ".join(brief(i) for i in item) + ")"
    return repr(item)


def difference(a, b):
    if isinstance(a, dict) and isinstance(b, dict):
        for key in sorted(a.keys() | b.keys()):
            if a.get(key) != b.get(key):
                return f"{key}: {difference(a.get(key), b.get(key))}"
    if isinstance(a, bytes) and isinstance(b, bytes):
        i = next((k for k, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        return (f"byte {i:#x} of {len(a)}/{len(b)}, "
                f"release={a[i:i + 12].hex()} C={b[i:i + 12].hex()}")
    msg = f"release={brief(a)} C={brief(b)}"
    if isinstance(a, tuple) and isinstance(b, tuple) and a[0] == b[0]:
        for i, (x, y) in enumerate(zip(a, b)):
            if isinstance(x, bytes) and isinstance(y, bytes) and x != y:
                return f"{a[0]} argument {i}, {difference(x, y)}"
    return msg


def compare(reference, rebuilt):
    check(reference.keys() == rebuilt.keys(), "Different observed fields")
    errors = []
    a, b = reference["events"], rebuilt["events"]
    if a != b:
        # Find a single insertion/deletion when that explains the divergence.
        i = next((k for k, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        delta = len(a) - len(b)
        if delta > 0 and a[i + delta:] == b[i:]:
            detail = "missing from C: " + ", ".join(map(brief, a[i:i + min(delta, 4)]))
        elif delta < 0 and a[i:] == b[i - delta:]:
            detail = "extra in C: " + ", ".join(map(brief, b[i:i + min(-delta, 4)]))
        else:
            detail = difference(a[i], b[i])
        errors.append(f"event {i} {detail}")
    for key in reference:
        if key != "events" and reference[key] != rebuilt[key]:
            errors.append(f"{key}: {difference(reference[key], rebuilt[key])}")
    if errors:
        raise AssertionError("\n    ".join(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT / "build/source/main-ode",
                        help="directory containing flippydrive-main-ode.{bin,elf}")
    parser.add_argument("--exact-elf", type=Path, default=ROOT / "build/exact-main-ode/exact.elf",
                        help="symbol map for the original 1.4.6 binary")
    parser.add_argument("--case", default="", help="run cases whose names contain this substring")
    parser.add_argument("--list", action="store_true", help="list the selected cases and exit")
    parser.add_argument("--trace", action="store_true", help="print both ordered call traces")
    opts = parser.parse_args()
    selected = [row for row in cases() if opts.case in row[0]]
    if not selected:
        parser.error(f"no case containing {opts.case!r}")
    if opts.list:
        for name, *_ in selected:
            print(name)
        return 0
    try:
        ref = Firmware(ROOT / "original/extracted/flippydrive-main-ode.bin", opts.exact_elf, True)
        src = Firmware(opts.source / "flippydrive-main-ode.bin", opts.source / "flippydrive-main-ode.elf")
    except (OSError, KeyError, AssertionError, struct.error) as exc:
        parser.error(f"{exc}. Check the outputs from tools/check_all.sh")
    print(f"1.4.6  {ref.digest}\nC      {src.digest}")
    counts = {}
    failures = 0
    for name, cls, case, settings in selected:
        count = counts.setdefault(cls.function, [0, 0])
        count[1] += 1
        phase = "release"
        try:
            original = cls(ref, case, trace=opts.trace, **settings)
            expected = original.run()
            verify_reference(cls, case, expected)
            phase = "C"
            ordinary = cls(src, case, trace=opts.trace, **settings)
            actual = ordinary.run()
            if opts.trace:
                print(name)
                for label, vm in (("release", original), ("C", ordinary)):
                    for pc, e in vm.trace:
                        print(f"  {label:7} {pc:#010x} {brief(e)}")
            phase = "comparison"
            compare(expected, actual)
            count[0] += 1
        except (AssertionError, KeyError) as exc:
            failures += 1
            print(f"FAIL {name} ({phase}) {exc}")
    for function, (passed, total) in counts.items():
        print(f"{function:15} {passed}/{total} matched")
    print(f"Comparisons {len(selected)}, failures {failures}")
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(main())
