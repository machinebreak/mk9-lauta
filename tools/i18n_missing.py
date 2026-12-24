#!/usr/bin/env python3
"""mk9-lauta (2026-12-22): the interface's texts with no English or Portuguese.

The Spanish text is the key of the table (app/src/online/i18n.cpp, i18n_ui.inc and i18n_menu.inc). This reads every source of the app,
takes the texts that go through T() and Tf(), and says which are not in it; with --tables, also the literals of the
sources that look like a text of the interface and are not (a table's label, that goes through T() later).
With --unused, the table's keys no source has any more.

    python tools/i18n_missing.py [--tables] [--unused]
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent / "app" / "src"
TABLE = [ROOT / "online" / name for name in ("i18n.cpp", "i18n_ui.inc", "i18n_menu.inc")]
SKIP = {"imgui", "thirdparty"}

TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|R"([^()\s]*)\((.*?)\)\1"|"((?:[^"\\\n]|\\.)*)"|\'(?:[^\'\\\n]|\\.)+\'|'
                   r'^[ \t]*#[ \t]*(?:include|error|pragma)[^\n]*|[A-Za-z_]\w*|\S', re.S | re.M)
ESCAPE = re.compile(r'\\(x[0-9a-fA-F]+|[0-7]{1,3}|.)', re.S)


def unescape(s):
    def one(m):
        c = m.group(1)
        if c[0] == "x":
            return chr(int(c[1:], 16))
        if c[0].isdigit():
            return chr(int(c, 8))
        return {"n": "\n", "t": "\t", "r": "\r"}.get(c, c)
    return ESCAPE.sub(one, s)


def tokens(path):
    """(kind, text, line): 's' a string literal with the ones next to it joined, 'w' anything else."""
    text = path.read_text(encoding="utf-8")
    out = []
    for m in TOKEN.finditer(text):
        t = m.group(0)
        if t.startswith("//") or t.startswith("/*") or t.lstrip().startswith("#"):
            if t.lstrip().startswith("#") and t.strip() == "#":
                out.append(("w", "#", 0))
            continue
        line = text.count("\n", 0, m.start()) + 1
        if m.group(3) is not None or m.group(2) is not None:
            s = unescape(m.group(3)) if m.group(3) is not None else m.group(2)
            if out and out[-1][0] == "s":
                out[-1] = ("s", out[-1][1] + s, out[-1][2])
            else:
                out.append(("s", s, line))
        else:
            out.append(("w", t, line))
    return out


def table():
    """key -> its English and Portuguese, the file and the line: {"es", {"en", "pt"}} in each of the files."""
    keys = {}
    for path in TABLE:
        toks = tokens(path)
        for i in range(len(toks) - 6):
            kinds = [t[1] if t[0] == "w" else "s" for t in toks[i:i + 7]]
            if kinds == ["{", "s", ",", "{", "s", ",", "s"]:
                keys[toks[i + 1][1]] = (toks[i + 4][1], toks[i + 6][1], path.name, toks[i + 1][2])
    return keys


def main():
    keys = table()
    seen, missing, others = set(), {}, {}
    for path in sorted(ROOT.rglob("*")):
        if path.suffix not in (".cpp", ".h", ".inc") or path in TABLE or SKIP & set(path.relative_to(ROOT).parts):
            continue
        toks = tokens(path)
        inside = set()
        for i, (kind, t, line) in enumerate(toks):
            if kind != "w" or t not in ("T", "Tf") or i + 1 >= len(toks) or toks[i + 1][1] != "(":
                continue
            depth, j = 0, i + 1
            while j < len(toks):
                k, u, at = toks[j]
                if k == "w" and u in "([{":
                    depth += 1
                elif k == "w" and u in ")]}":
                    depth -= 1
                    if not depth:
                        break
                elif k == "w" and u == "," and depth == 1:
                    break  # Tf's values
                elif k == "s" and toks[j - 1][1] not in ("==", "!=") and toks[j + 1][1] not in ("==", "!="):
                    inside.add(j)
                    seen.add(u)
                    if u and u not in keys:
                        missing.setdefault(u, f"{path.relative_to(ROOT).as_posix()}:{at}")
                j += 1
        # (a file with no texts of the interface: nothing to look at; nor the settings' descriptions and the log's lines)
        ours = any(k == "w" and u in ("i18n", "T", "Tf") for k, u, _ in toks)
        skip = 0
        for i, (kind, t, line) in enumerate(toks):
            if skip:
                skip += (kind == "w" and t == "(") - (kind == "w" and t == ")")
                skip = -skip if skip == 1 else skip  # the call's own parenthesis closed
                if skip < 0:
                    skip = 0
                continue
            if kind == "w" and re.match(r"REXCVAR_|REXLOG_|assert$|printf$", t) and toks[i + 1][1] == "(":
                skip = 1
                continue
            if kind != "s" or i in inside:
                continue
            seen.add(t)
            if not ours:
                continue
            if t in keys or t in others:
                continue
            if re.search(r"[áéíóúñ¿¡ÁÉÍÓÚÑ«»]", t) or re.fullmatch(r"[A-Z][a-z]+(?: [\w()]+)*", t):
                others[t] = f"{path.relative_to(ROOT).as_posix()}:{line}"
    print(f"{len(keys)} texts in the table; {len(missing)} without English and Portuguese:")
    for t, where in missing.items():
        print(f"  {where}  {t!r}")
    if "--tables" in sys.argv:
        print(f"\n{len(others)} other literals:")
        for t, where in others.items():
            print(f"  {where}  {t!r}")
    if "--unused" in sys.argv:
        unused = [(k, v) for k, v in keys.items() if k not in seen]
        print(f"\n{len(unused)} keys no source has:")
        for k, v in unused:
            print(f"  {v[2]}:{v[3]}  {k!r}")
    return 1 if missing else 0


sys.stdout.reconfigure(encoding="utf-8")
sys.exit(main())
