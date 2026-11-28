#!/usr/bin/env python3
"""Move function definitions between source files and order them (for a stock link order).

    python3 tools/regroup.py DIR PLAN.json [--dry-run]

PLAN maps each output file to {"from": [files whose declarations it takes], "funcs": [function
names in output order]}. A function is taken from whichever file in DIR defines it.
REGISTER_CMD(c, fn) counts as the function register_fn. Each output file gets, in order: the
#includes of its "from" files (deduplicated), their other top-level items (declarations,
macros, definitions of functions not named in any plan, i.e. inline helpers; duplicates
dropped), prototypes for the named functions, then the named functions. A "from" file that is
left with no function definitions is deleted unless it is an output file.
"""
import json, pathlib, re, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from dp_setup import drop_attrs


def items(src):
    """Top-level items of SRC as (kind, name, text): kind is 'pp', 'func' or 'decl'."""
    out, i, n, start = [], 0, len(src), 0
    depth = 0

    def emit(j):
        nonlocal start
        text = src[start:j]
        start = j
        if not text.strip():
            if out:
                out[-1] = (out[-1][0], out[-1][1], out[-1][2] + text)
            else:
                out.append(("decl", None, text))
            return
        body = re.sub(r"^(\s*(//[^\n]*\n|/\*.*?\*/\s*\n?))*", "", text, flags=re.S).strip()
        if body.startswith("#"):
            out.append(("pp", None, text))
            return
        m = re.match(r"REGISTER_CMD\(\s*\w+\s*,\s*(\w+)\s*\)", body)
        if m:
            out.append(("func", "register_" + m.group(1), text))
            return
        if body.endswith("}") and "{" in body:
            head = drop_attrs(body[:body.index("{")]).strip()
            if head.endswith(")") and "=" not in head and not re.match(r"(typedef|struct|union|enum)\b", head):
                nf = re.search(r"__not_in_flash_func\((\w+)\)", head)
                name = nf.group(1) if nf else re.search(r"(\w+)\s*\([^()]*(\([^()]*\)[^()]*)*\)\s*$", head).group(1)
                out.append(("func", name, text))
                return
        out.append(("decl", None, text))

    while i < n:
        c = src[i]
        if src.startswith("//", i):
            i = src.find("\n", i)
            i = n if i < 0 else i
            continue
        if src.startswith("/*", i):
            i = src.index("*/", i) + 2
            continue
        if c in "\"'":
            j = i + 1
            while src[j] != c:
                j += 2 if src[j] == "\\" else 1
            i = j + 1
            continue
        if c == "#" and depth == 0 and src[src.rfind("\n", 0, i) + 1:i].strip() == "":
            if src[start:src.rfind("\n", 0, i) + 1].strip():
                emit(src.rfind("\n", 0, i) + 1)
            j = i
            while True:
                e = src.find("\n", j)
                e = n if e < 0 else e
                if src[e - 1:e] == "\\":
                    j = e + 1
                    continue
                break
            i = min(e + 1, n)
            emit(i)
            continue
        if c in "{(":
            depth += 1
        elif c in "})":
            depth -= 1
            if depth == 0 and c == "}":
                # a closing brace alone at the end of its line ends a function body; struct and
                # initializer bodies continue to their ';'
                e = src.find("\n", i)
                e = n if e < 0 else e
                tail = re.sub(r"//.*", "", src[i + 1:e]).strip()
                if not tail:
                    emit(min(e + 1, n))
                    i = min(e + 1, n)
                    continue
        elif c == ";" and depth == 0:
            e = src.find("\n", i)
            j = n if e < 0 else e + 1
            if src[i + 1:j].strip().startswith("//") or not src[i + 1:j].strip():
                emit(j)
                i = j
                continue
            emit(i + 1)
        i += 1
    if start < n:
        emit(n)
    return out


def proto(text):
    body = re.sub(r"^(\s*(//[^\n]*\n|/\*.*?\*/\s*\n?))*", "", text, flags=re.S)
    return body[:body.index("{")].strip() + ";\n"


def main():
    d = pathlib.Path(sys.argv[1])
    plan = json.loads(pathlib.Path(sys.argv[2]).read_text())
    dry = "--dry-run" in sys.argv
    files = {p.name: items(p.read_text()) for p in sorted(d.glob("*.c"))}
    where = {}
    for f, its in files.items():
        for k, nm, t in its:
            if k == "func":
                where.setdefault(nm, []).append(f)
    named = {nm for o in plan.values() for nm in o["funcs"]}
    for nm in sorted(named):
        if len(where.get(nm, [])) != 1:
            sys.exit(f"{nm}: defined in {where.get(nm, [])}")
    taken = set()
    results = {}
    for out, o in plan.items():
        inc, decls, seen, helpers = [], [], set(), {}
        for f in o["from"]:
            for k, nm, t in files[f]:
                key = t.strip()
                if k == "pp" and key.startswith("#include"):
                    if key not in seen:
                        inc.append(t if t.endswith("\n") else t + "\n")
                    seen.add(key)
                elif k == "func" and nm in named:
                    continue
                elif k == "func":
                    if nm in helpers:
                        if helpers[nm] != key:
                            print(f"warning: {nm} differs between files; kept {out}'s first copy")
                        continue
                    helpers[nm] = key
                    decls.append(t)
                elif key not in seen or not key:
                    seen.add(key)
                    decls.append(t)
        fn = []
        for nm in o["funcs"]:
            f = where[nm][0]
            t = next(t for k, n2, t in files[f] if k == "func" and n2 == nm)
            fn.append((nm, t))
            taken.add(nm)
        # no prototypes for constructors: a declaration carrying the attribute makes GCC emit the
        # function ahead of its source position
        protos = [proto(t) for nm, t in fn if "REGISTER_CMD" not in t and "constructor" not in proto(t)]
        text = "".join(inc) + "".join(decls).rstrip("\n") + "\n\n" + "".join(protos) + "\n" \
            + "\n".join(t.strip("\n") + "\n" for nm, t in fn)
        results[out] = text
    # files that lose functions keep everything else
    for f, its in files.items():
        if f in results:
            continue
        if not any(k == "func" and nm in taken for k, nm, t in its):
            continue
        rest = [t for k, nm, t in its if not (k == "func" and nm in taken)]
        if any(k == "func" and nm not in taken for k, nm, t in its) or f not in sum((o["from"] for o in plan.values()), []):
            results[f] = "".join(rest)
        else:
            results[f] = None
    for f, text in results.items():
        print(f"{f}: {'deleted' if text is None else str(text.count(chr(10))) + ' lines'}")
        if dry:
            continue
        if text is None:
            (d / f).unlink()
        else:
            (d / f).write_text(text, newline="\n")


if __name__ == "__main__":
    main()
