#!/usr/bin/env python3
"""Prepare the x86-64 Linux devkitPPC r47.1 SDK for the GameCube builds.

    python3 -I tools/setup_ppc.py
    source tools/env.sh

Without WSL networking, run "python -I tools/setup_ppc.py --download-only"
in Windows first. Both commands use the same project-local cache. The separate
tools/match_gc.sh step builds the matching revision of libogc2.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import urllib.request

# devkitpro/devkitppc:20250727, linux/amd64, final layer. Its digest also
# identifies the blob directly, so installation is independent of tag changes.
IMAGE = "devkitpro/devkitppc"
DIGEST = "ddfb5257c5ce70591e3afb21204e371d0756d60a8dca23aba3a15d74e707580e"
PARTS = ("cmake", "devkitPPC", "libogc", "portlibs/gamecube", "portlibs/ppc", "tools", "licenses")
CACHE = Path(__file__).resolve().parents[1] / "build/third-party/devkitppc-20250727-amd64.tar.gz"
SDK = Path.home() / "fd-build/toolchain/devkitpro"


def verify(archive):
    sha = hashlib.sha256()
    with archive.open("rb") as src:
        for block in iter(lambda: src.read(1024 * 1024), b""):
            sha.update(block)
    if sha.hexdigest() != DIGEST:
        raise SystemExit(f"SHA-256 mismatch for {archive}. Expected {DIGEST}, got {sha.hexdigest()}.")


def fetch(archive):
    if archive.exists():
        return
    print(f"Fetching devkitPPC r47.1 (332 MiB) into {archive}", flush=True)
    auth = f"https://auth.docker.io/token?service=registry.docker.io&scope=repository:{IMAGE}:pull"
    with urllib.request.urlopen(auth, timeout=30) as response:
        token = json.load(response)["token"]
    request = urllib.request.Request(f"https://registry-1.docker.io/v2/{IMAGE}/blobs/sha256:{DIGEST}")
    request.add_unredirected_header("Authorization", "Bearer " + token)
    archive.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=archive.parent) as temp:
        partial = Path(temp) / "layer.tar.gz"
        with urllib.request.urlopen(request, timeout=120) as response, partial.open("wb") as out:
            shutil.copyfileobj(response, out, length=256 * 1024)
        verify(partial)
        partial.rename(archive)


def install(archive, dest):
    # Preserve Unix executable bits and relative symlinks. Unpack into a fresh
    # sibling and expose the entire directory only after checking the tools.
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        # Keep extraction on the Linux filesystem even for a Windows cache.
        # Verify the private copy to avoid a race with changes to the cache.
        layer = Path(temp) / "layer.tar.gz"
        shutil.copyfile(archive, layer)
        verify(layer)
        subprocess.run(["tar", "-xzf", layer, "-C", temp, "--no-same-owner",
                        *(f"opt/devkitpro/{part}" for part in PARTS)], check=True)
        sdk = Path(temp) / "opt/devkitpro"
        compiler = sdk / "devkitPPC/bin/powerpc-eabi-gcc"
        version = subprocess.check_output([compiler, "--version"], text=True).splitlines()[0]
        if "devkitPPC release 47.1" not in version or "15.1.0" not in version:
            raise SystemExit(f"Unexpected compiler version: {version}")
        for path in ("tools/bin/elf2dol", "cmake/GameCube.cmake"):
            if not (sdk / path).is_file():
                raise SystemExit(f"Missing SDK file: {path}")
        (sdk / ".flippydrive-ppc").write_text(DIGEST + "\n")
        sdk.rename(dest)
        print(f"Installed {version} in {dest}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--archive", type=Path, default=CACHE, help="reuse or download the pinned layer here")
    parser.add_argument("--dest", type=Path, default=SDK, help="new SDK directory (default ~/fd-build/toolchain/devkitpro)")
    parser.add_argument("--download-only", action="store_true", help="populate and verify the cache without installing")
    args = parser.parse_args()
    if args.download_only:
        fetch(args.archive)
        verify(args.archive)
        print(f"Verified {args.archive}")
        return
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        parser.error("Install on x86-64 Linux or in WSL. Use --download-only on other hosts.")
    if os.path.lexists(args.dest):
        marker = args.dest / ".flippydrive-ppc"
        if marker.is_file() and marker.read_text().strip() == DIGEST:
            print(f"Already installed in {args.dest}")
            return
        parser.error(f"Preserving existing {args.dest}. Choose an unused path with --dest.")
    fetch(args.archive)
    install(args.archive, args.dest)


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"devkitPPC setup failed: {error}") from error
