#!/usr/bin/env python3
"""Prepare the FlippyDrive 1.4.6 reference package and matching RP2040 build tools.

    python3 -I tools/setup_arm.py
    source tools/env.sh

If WSL has no network access, run "python -I tools/setup_arm.py --download-only"
from Windows first. Both use build/toolchain and original/update.fpkg in this
checkout. Linux installation needs git, GNU tar, zstd and dpkg-deb.
"""
import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / "build/toolchain"
DEST = Path.home() / "fd-build/toolchain"
RELEASE = "https://github.com/OffBroadway/flippydrive-assets/releases/download/1.4.6/update.fpkg"
RELEASE_SHA = "867a7fd81bfa4fff42676a5d8c7f411a24e8ec7f1fcd976f410783aef1af0b1b"
RECOVERY_SHA = "8c8fba535717b8f5dd3e104b51866e0bf7fd3f9e82488bfcb1ff23114266bf3d"
SDK_REPO = "https://github.com/raspberrypi/pico-sdk.git"
SDK_COMMIT = "bddd20f928ce76142793bef434d4f75f4af6e433"  # 2.1.1
USB_COMMIT = "86ad6e56c1700e85f1c5678607a762cfe3aa2f47"

ARCH = {
    "arm-none-eabi-gcc": ("14.2.0-1-x86_64", "006fce51f32bbebaff7499c69266ac9ea0b9ea387fc00453c9ca21fb794cb583"),
    "arm-none-eabi-binutils": ("2.43-1-x86_64", "8ce5d126ec5edc56756129383abf064d517fb449e6b81e1245178182e6dcf277"),
    "arm-none-eabi-newlib": ("4.5.0.20241231-1-any", "f5667a9b2de91630c71b9b3205015958ab129dabfaaf4a31aba2a835f0445889"),
}
# The live Debian pool drops superseded versions of these host libraries.
DEBIAN_POOL = "https://snapshot.debian.org/archive/debian/20250901T000000Z/pool/main/"
DEBIAN = {
    "libdebuginfod.deb": ("e/elfutils/libdebuginfod1t64_0.192-4_amd64.deb", "libdebuginfod.so.1",
                           "399d156a8a631889c71b1fdeb853d8effc40f812870a0b7b0eb09e04eb0dfa5e"),
    "libjson.deb": ("j/json-c/libjson-c5_0.18+ds-1_amd64.deb", "libjson-c.so.5",
                    "4fbd5fb4d54c626f05d68abf38a31533fbf1bf4a87068696abe041ee9c974fe0"),
}


def verify(path, digest):
    sha = hashlib.sha256()
    with path.open("rb") as src:
        for block in iter(lambda: src.read(1024 * 1024), b""):
            sha.update(block)
    if sha.hexdigest() != digest:
        raise SystemExit(f"SHA-256 mismatch for {path}. Expected {digest}, got {sha.hexdigest()}.")


def fetch(path, url, digest):
    if os.path.lexists(path):
        verify(path, digest)
    else:
        print(f"Fetching {url}", flush=True)
        path.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=path.parent) as temp:
            partial = Path(temp) / path.name
            with urllib.request.urlopen(url, timeout=120) as src, partial.open("wb") as out:
                shutil.copyfileobj(src, out, length=256 * 1024)
            verify(partial, digest)
            partial.rename(path)
    print(f"Verified {path}", flush=True)


def verify_git(repo, commit):
    head = subprocess.check_output(["git", "-C", repo, "rev-parse", "HEAD"], text=True).strip()
    if head != commit:
        raise SystemExit(f"Unexpected revision in {repo}. Expected {commit}, got {head}.")


def fetch_sdk(sdk):
    if not os.path.lexists(sdk):
        with tempfile.TemporaryDirectory(dir=sdk.parent) as temp:
            clone = Path(temp) / "pico-sdk"
            subprocess.run(["git", "-c", "core.autocrlf=false", "clone", "--depth=1",
                            "--branch", "2.1.1", SDK_REPO, clone], check=True)
            verify_git(clone, SDK_COMMIT)
            subprocess.run(["git", "-C", clone, "submodule", "update", "--init",
                            "--depth=1", "--", "lib/tinyusb"], check=True)
            verify_git(clone / "lib/tinyusb", USB_COMMIT)
            clone.rename(sdk)
    verify_git(sdk, SDK_COMMIT)
    verify_git(sdk / "lib/tinyusb", USB_COMMIT)
    print(f"Verified Pico SDK 2.1.1 and TinyUSB in {sdk}", flush=True)


def install_sdk(sdk, dest):
    # Export the pinned objects directly. This keeps executable bits on WSL
    # and ignores Windows line endings and local edits in the cache.
    dest.mkdir()
    for subdir, commit in ((".", SDK_COMMIT), ("lib/tinyusb", USB_COMMIT)):
        out = dest / subdir
        out.mkdir(exist_ok=True)
        archive = dest.parent / "sdk.tar"
        subprocess.run(["git", "-C", sdk / subdir, "archive", "--format=tar",
                        "-o", archive, commit], check=True)
        subprocess.run(["tar", "-xf", archive, "--no-same-owner", "-C", out], check=True)
    for name in ("pico_sdk_init.cmake", "lib/tinyusb/src/tusb.c"):
        if not (dest / name).is_file():
            raise SystemExit(f"Missing SDK file {name}")


def check_host():
    libc, version = platform.libc_ver()
    if libc != "glibc" or tuple(map(int, version.split(".")[:2])) < (2, 38):
        raise SystemExit("The pinned Arm tools require glibc 2.38 or newer (tested on Debian 13).")
    try:
        ctypes.CDLL("libelf.so.1")
    except OSError as error:
        raise SystemExit("Arm binutils needs libelf.so.1. Install libelf1t64 on Debian 13.") from error


def check_versions(dest, env):
    for tool, version in (("gcc", "14.2.0"), ("objdump", "2.43")):
        path = dest / f"bin/arm-none-eabi-{tool}"
        line = subprocess.check_output([path, "--version"], env=env, text=True).splitlines()[0]
        if not line.endswith(" " + version):
            raise SystemExit(f"Expected {version} at {path}, found {line}")


def check_installed():
    arm = Path(os.environ["PICO_TOOLCHAIN_PATH"])
    sdk = Path(os.environ["PICO_SDK_PATH"])
    usb = Path(os.environ.get("PICO_TINYUSB_PATH") or sdk / "lib/tinyusb")
    check_versions(arm, os.environ)
    if not (sdk / "pico_sdk_init.cmake").is_file() or not (usb / "src/tusb.c").is_file():
        raise SystemExit(f"Missing Pico SDK or TinyUSB at {sdk}, {usb}. Run tools/setup_arm.py.")
    marker = sdk / ".flippydrive-arm"
    if marker.is_file() and marker.read_text().splitlines() != [SDK_COMMIT, USB_COMMIT]:
        raise SystemExit(f"Wrong Pico SDK or TinyUSB revision in {marker}")
    for directory, commit in ((sdk, SDK_COMMIT), (usb, USB_COMMIT)):
        if (directory / ".git").exists():
            verify_git(directory, commit)
        elif not marker.is_file() or directory not in (sdk, sdk / "lib/tinyusb"):
            print(f"Unmarked source tree {directory}. Cannot verify revision {commit}.", file=sys.stderr)
    print(f"Arm GCC 14.2.0 and binutils 2.43 in {arm}. Pico SDK in {sdk}, TinyUSB in {usb}.")


def install_arm(packages, dest):
    dest.mkdir()
    hostlib = dest / "hostlib"
    hostlib.mkdir()
    for path, digest in packages:
        # Check the exact copy being extracted on the Linux filesystem.
        print(f"Extracting {path.name}", flush=True)
        local = dest.parent / path.name
        shutil.copyfile(path, local)
        verify(local, digest)
        if path.name in DEBIAN:
            lib = DEBIAN[path.name][1]
            deb = dest.parent / "debian"
            subprocess.run(["dpkg-deb", "-x", local, deb], check=True)
            shutil.copyfile(deb / "usr/lib/x86_64-linux-gnu" / lib, hostlib / lib)
        else:
            subprocess.run(["tar", "--zstd", "-xf", local, "--no-same-owner",
                            "--strip-components=1", "-C", dest, "usr"], check=True)
    env = dict(os.environ, LD_LIBRARY_PATH=str(hostlib))
    gcc = dest / "bin/arm-none-eabi-gcc"
    check_versions(dest, env)
    subprocess.run([gcc, "-mcpu=cortex-m0plus", "-mthumb", "-x", "c", "-c", "-",
                    "-o", dest.parent / "test.o"], check=True, env=env,
                   input=b"#include <newlib.h>\n#include <stdint.h>\nuint32_t check(void) { return 1; }\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cache", type=Path, default=CACHE, help="shared download directory")
    parser.add_argument("--dest", type=Path, default=DEST, help="parent of arm/ and pico-sdk/ (default ~/fd-build/toolchain)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--download-only", action="store_true", help="populate the cache without installing")
    mode.add_argument("--check-installed", action="store_true", help="check tools selected by tools/env.sh offline")
    firmware = parser.add_mutually_exclusive_group()
    firmware.add_argument("--skip-firmware", action="store_true", help="skip fetching and checking release files")
    firmware.add_argument("--with-recovery", action="store_true", help="also fetch and verify original/recovery.uf2")
    args = parser.parse_args()
    if not args.download_only and (platform.system(), platform.machine()) != ("Linux", "x86_64"):
        parser.error("Install on x86-64 Linux or in WSL. Use --download-only on other hosts.")
    if args.check_installed:
        if not os.environ.get("PICO_SDK_PATH") or not os.environ.get("PICO_TOOLCHAIN_PATH"):
            parser.error("source tools/env.sh before checking the installed tools")
        # A caller-supplied compiler can have different runtime requirements.
        # Run the selected tools instead of testing the pinned binaries' host ABI.
        check_installed()
        return
    if not args.download_only:
        check_host()

    if not args.skip_firmware:
        fetch(ROOT / "original/update.fpkg", RELEASE, RELEASE_SHA)
    if args.with_recovery:
        fetch(ROOT / "original/recovery.uf2", RELEASE.rsplit("/", 1)[0] + "/recovery.uf2", RECOVERY_SHA)
    cache = args.cache.resolve()
    dest = args.dest.resolve()
    packages = []
    for name, (version, digest) in ARCH.items():
        filename = f"{name}-{version}.pkg.tar.zst"
        path = cache / (filename + ".win")
        fetch(path, f"https://archive.archlinux.org/packages/a/{name}/{filename}", digest)
        packages.append((path, digest))
    for name, (url, _, digest) in DEBIAN.items():
        fetch(cache / name, DEBIAN_POOL + url, digest)
        packages.append((cache / name, digest))
    fetch_sdk(cache / "pico-sdk")
    if args.download_only:
        return

    markers = {"arm": "\n".join(h for _, h in packages), "pico-sdk": SDK_COMMIT + "\n" + USB_COMMIT}
    pending = []
    for name, expected in markers.items():
        target = dest / name
        marker = target / ".flippydrive-arm"
        if not os.path.lexists(target):
            pending.append(name)
        elif marker.is_file() and marker.read_text().strip() == expected:
            print(f"Already installed in {target}")
        else:
            parser.error(f"Preserving existing {target}. Choose an unused path with --dest.")
    if not pending:
        return
    dest.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest) as temp:
        stage = Path(temp)
        if "arm" in pending:
            install_arm(packages, stage / "arm")
        if "pico-sdk" in pending:
            install_sdk(cache / "pico-sdk", stage / "pico-sdk")
        for name in pending:
            (stage / name / ".flippydrive-arm").write_text(markers[name] + "\n")
            (stage / name).rename(dest / name)
            print(f"Installed {dest / name}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"ARM setup failed: {error}") from error
