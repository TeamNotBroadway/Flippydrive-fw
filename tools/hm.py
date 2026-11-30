#!/usr/bin/env python3
"""Hand-matching jobs for the functions the exact builds still copy from the original (WSL).

    python3 tools/hm.py setup             fresh workspace per function, baseline score, tier
    python3 tools/hm.py prompt FUNC       agent prompt for FUNC (docs/DECOMP_AGENT.md brief)
    python3 tools/hm.py status            rescore every workspace against its baseline
    python3 tools/hm.py apply             copy EXACT workspace bodies into the tree (ws_apply.py)

Jobs come from ~/fd-build/exact-nb-IMAGE/status.tsv rows marked 'original' and are kept in
permute_out/hm/jobs.tsv. Tier 'hard' (Opus first) when the function is over 1500 bytes or under
10% of its windows match; 'easy' (Sonnet first, Opus if it stalls) otherwise.
"""
import os, pathlib, re, shutil, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
HM = ROOT / "permute_out/hm"
JOBS = HM / "jobs.tsv"
IMGS = ("main-ode", "bootloader")


def score(img, func, addr):
    """(hits, total, size, calls distance, raw line) of FUNC in its workspace."""
    r = subprocess.run(["bash", str(ROOT / "tools/ws.sh"), "score", func, addr], capture_output=True,
                       text=True, cwd=ROOT, env=dict(os.environ, IMG=img))
    line = next((l for l in r.stdout.splitlines() if re.search(rf"\s{re.escape(func)}\s", l + " ")), "")
    m = re.match(r"\s*(\d+)/(\d+)\s+(\d+)", line)
    d = re.search(r"distance\s+(\d+)", line)
    if not m:
        return None, None, None, None, (r.stdout + r.stderr).strip()[-300:]
    return int(m[1]), int(m[2]), int(m[3]), int(d[1]) if d else -1, line.strip()


def dp_best(func):
    d = ROOT / "permute_out/dp" / func
    scores = [int(m[1]) for p in d.glob("output-*") if (m := re.match(r"output-(\d+)-", p.name))] \
        if d.is_dir() else []
    return min(scores) if scores else -1


def jobs():
    rows = [l.rstrip("\n").split("\t") for l in JOBS.read_text().splitlines()[1:]]
    return {r[1]: r for r in rows}


def setup():
    HM.mkdir(parents=True, exist_ok=True)
    out = ["img\tfunc\taddr\thits\ttotal\tsize\tcalls\tdp_best\ttier"]
    for img in IMGS:
        st = pathlib.Path(os.path.expanduser(f"~/fd-build/exact-nb-{img}/status.tsv"))
        for l in st.read_text().splitlines():
            a, func, kind = l.split("\t")[:3]
            if kind != "original":
                continue
            ws = ROOT / "permute_out/ws" / func
            if ws.exists():
                old = ROOT / "permute_out/ws_old" / func
                shutil.rmtree(old, ignore_errors=True)
                old.parent.mkdir(exist_ok=True)
                shutil.move(str(ws), str(old))
            ws.mkdir(parents=True)
            for p in (ROOT / img).glob("*.[ch]"):
                shutil.copy(p, ws)
            h, t, size, calls, raw = score(img, func, a)
            if h is None:
                print(f"{func}: {raw}")
                continue
            best = dp_best(func)
            hard = size > 1500 or h < 0.1 * t
            out.append(f"{img}\t{func}\t{a}\t{h}\t{t}\t{size}\t{calls}\t{best}\t{'hard' if hard else 'easy'}")
            print(out[-1])
    JOBS.write_text("\n".join(out) + "\n")


def prompt(func):
    img, _, a, h, t, size, calls, best, tier = jobs()[func]
    print(f"""Match one function per E:\\flippydrive-fw\\docs\\DECOMP_AGENT.md (read it first; it is binding).

Function {func}, image {img}, address {a}, {size} bytes. Baseline {h}/{t} windows, calls distance {calls}.
Workspace: E:\\flippydrive-fw\\permute_out\\ws\\{func}\\ (a fresh copy of {img}/; our C is the definition of {func} there).
Run every command from Git Bash as
  MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu -- env IMG={img} bash /mnt/e/flippydrive-fw/tools/ws.sh score {func} {a} [--show]
  MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu -- python3 /mnt/e/flippydrive-fw/tools/ghidra_fn.py {img} {a[2:]}
  MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu -- env IMG={img} bash /mnt/e/flippydrive-fw/tools/ws.sh permute {func} {a} 300
The decomp-permuter's best variant so far (score {best}; lower is better) is under
E:\\flippydrive-fw\\permute_out\\dp\\{func}\\output-*\\source.c if present; borrow from it only if it raises hits.
Edit only files in your workspace. Do not build, commit, or touch any other file.
Keep the edited function readable C. End with the report the brief specifies, under 15 lines.""")


def status():
    for func, (img, _, a, h, t, *_r) in jobs().items():
        nh, nt, _s, calls, raw = score(img, func, a)
        tag = "EXACT" if "EXACT" in raw else ""
        print(f"{func:20} {h}/{t} -> {nh}/{nt} calls {calls} {tag}")


def apply():
    for func, (img, _, a, *_r) in jobs().items():
        raw = score(img, func, a)[4]
        if "EXACT" in raw:
            subprocess.run([sys.executable, str(ROOT / "tools/ws_apply.py"), f"../{img}", func], cwd=ROOT)


if __name__ == "__main__":
    cmd = sys.argv[1:2]
    {"setup": setup, "status": status, "apply": apply}.get(cmd[0] if cmd else "", lambda: None)() \
        if cmd != ["prompt"] else prompt(sys.argv[2])
    if not cmd or cmd[0] not in ("setup", "status", "apply", "prompt"):
        sys.exit(__doc__)
