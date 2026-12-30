#!/usr/bin/env python3
"""Export the two application source trees used in the 1.4.6 rebuild.

Run after building the pinned upstream programs. The output can be browsed
on Windows and built on Linux without the original Git histories. Existing
directories are never replaced.
"""
import argparse
from io import BytesIO
import os
from pathlib import Path, PurePosixPath
import subprocess
import tarfile
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / "build/source/upstream"
COMMITS = {
    "cubeboot": "873893b425df192585da8d68b20860f59d70e12d",
    "swiss-gc": "40a65cb37d1efd9271500d3e0566dec0bbd77930",
}
HEADERS = {
    "patches/include/bnr.h": "../../cubeboot/include/bnr.h",
    "patches/include/gcm.h": "../../cubeboot/include/gcm.h",
    "patches/include/ipc.h": "../../cubeboot/source/ipc.h",
}


def snapshot(name):
    repo = ROOT / "build/third-party" / (name + ".git")
    if name == "swiss-gc" and not repo.is_dir():
        work = Path(os.environ.get("FD_THIRD_PARTY", Path.home() / "fd-build/third-party"))
        repo = work / "swiss/src/swiss-gc"
    if not repo.is_dir():
        raise FileNotFoundError(f"Missing {repo}. Run a full GameCube build first.")
    trees = ["cubeboot", "entry", "patches", "CREDIT.md"] if name == "cubeboot" else ["cube"]
    # Windows Git can otherwise change a Python shebang to end in CRLF.
    cmd = ["git", "-c", "core.autocrlf=false", "-c", "core.eol=lf", "-C", str(repo),
           "archive", "--format=tar", COMMITS[name], "LICENSE", "README.md", *trees]
    with tarfile.open(fileobj=BytesIO(subprocess.check_output(cmd)), mode="r:") as archive:
        for item in archive:
            path = PurePosixPath(item.name)
            if item.isdir():
                continue
            if path.is_absolute() or ".." in path.parts or "\\" in item.name or ":" in item.name:
                raise ValueError(f"Invalid archive path {item.name}")
            if name == "swiss-gc" and (path.suffix.lower() in {".psd", ".bat", ".exe", ".ttf"}
                                       or path.is_relative_to("cube/swiss/source/resources")):
                continue  # Design files and Windows utilities unused in the GameCube build.
            if item.issym() and name == "cubeboot" and HEADERS.get(item.name) == item.linkname:
                data = f'#include "{item.linkname}"\n'.encode()
            elif item.isfile():
                data = archive.extractfile(item).read()
            else:
                raise ValueError(f"Unexpected file type for {item.name}")
            if name == "swiss-gc" and item.name == "cube/swiss/Makefile":
                # No tags were fetched by the 1.4.6 build. Keep its exact version
                # strings without consulting a parent checkout on this machine.
                for expr, value in ((b"$(shell git rev-parse --short HEAD)", b"40a65cb3"),
                                    (b"$(shell git rev-list origin/master --count)", b"1867"),
                                    (b"$(shell git rev-list origin/master..HEAD --count)", b"4"),
                                    (b"""git for-each-ref --format='"%(objectname:short)",' refs/tags""", b":")):
                    if expr not in data:
                        raise ValueError("Unexpected Swiss Makefile revision")
                    data = data.replace(expr, value)
            yield path, data


def export(dest):
    if dest.exists():
        raise FileExistsError(f"Preserving {dest}. Choose another directory with --dest.")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=dest.parent) as temp:
        new = Path(temp) / "upstream"
        for name, commit in COMMITS.items():
            count = 0
            for relative, data in snapshot(name):
                target = new / name / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("xb") as output:
                    output.write(data)
                count += 1
            print(f"{name} {commit}  {count} files")
        (new / "REVISIONS").write_bytes("".join(f"{c}  {n}\n" for n, c in COMMITS.items()).encode())
        new.rename(dest)
    print(f"Exported editable source to {dest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dest", type=Path, default=DEST)
    try:
        export(parser.parse_args().dest.resolve())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error)) from error
