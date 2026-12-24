"""The positions the plugins keep over a frame, as declared: tests/origin_shift_guard.py's reader.

scan(file) lists every float / double vector, matrix or {x, z} pair declared as a member, a namespace-scope variable or a
function's static: what may hold a place in the world after the frame that wrote it. A plain local variable cannot, and is not
listed; neither is a constant. Run it alone to print the rows the table (tests/origin_shift_state.tsv) needs.
"""
import os
import re

import srcscan

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOPS = ("src", "autoturret/src")
VEC = r"(?:[\w:]*::)?(?:Vec3|V3|P3|Point|Pose|Vector3|XMFLOAT[34]|Vec|Float3|Pos)"
NUM = r"\b(?:float|double)\b"
KEEPS = (
    re.compile(NUM + r"[^;(){}]*?\b\w+\s*(?:\[[^\]]*\])*\[\s*(?:3|4|8|12|16|k\w*(?:Floats|Row|Matrix))\s*\]"),
    re.compile(r"^(?:static |inline |mutable |thread_local |volatile )*" + VEC + r"\s+\w+"),
    re.compile(NUM + r"[^;(){}]*?\b\w*[xX]\b[^;(){}]*?\b\w*[zZ]\b"),
    re.compile(r"std::array<\s*(?:float|double)\s*,\s*(?:3|4|12|16)\s*>"),
    re.compile(r"\b(?:std::)?(?:vector|deque|array|map|unordered_map)<[^;(){}]*\b" + VEC + r"\b[^;(){}]*>"),
)
NOT = re.compile(r"\bconstexpr\b|\busing\b|\btypedef\b|\bfriend\b|\boperator\b|\bconst\s+(?:float|double)\b(?!\s*\*)|^\s*(?:return|extern|template)\b")
FUNCTION = re.compile(r"\w\s*\([^()]*(?:\([^()]*\)[^()]*)*\)\s*(?:const)?\s*(?:noexcept)?\s*(?:override|final)?\s*(?:=\s*(?:0|default|delete))?$")
COLOUR = re.compile(r"^(?:.*(?:[cC]olou?r\w*|[rR]gba?|[tT]int\w*)|ink|core|uv\w*|texels|wear)$")


def _names(d):
    """The declared names of a statement with its initialisers and brackets taken off."""
    while True:
        e = re.sub(r"\{[^{}]*\}|\[[^\[\]]*\]", "", d)
        if e == d:
            break
        d = e
    while re.search(r"<[^<>]*>", d):
        d = re.sub(r"<[^<>]*>", "", d)
    out = []
    for part in d.split(","):
        m = re.search(r"([A-Za-z_]\w*)\s*(?::\s*\d+\s*)?(?:=.*)?$", part.strip().split("=")[0].strip())
        if m:
            out.append(m.group(1))
    return out


def scan_text(text):
    """[(line, scope, [names])]: scope is Struct.Inner, or "" at namespace scope, with "/static" for a function's."""
    t = srcscan.masked(text)
    n = len(t)
    stack, out = [("ns", "")], []
    saved, par, seg, i = [], 0, 0, 0

    def decl(s, at):
        infn = any(k == "fn" for k, _ in stack)
        d = re.sub(r"\s+", " ", re.sub(r"\balignas\s*\([^)]*\)", "", re.sub(r"^\s*(?:public|private|protected)\s*:", "", s))).strip()
        if not d or (infn and not re.match(r"(?:static|thread_local)\b", d)):
            return
        if NOT.search(d.split("{")[0].split("=")[0]) or FUNCTION.search(re.sub(r"\{[^{}]*\}", "", d)):
            return
        bare = re.sub(r"\{[^{}]*\}", "", d)
        if not any(k.search(bare) for k in KEEPS):
            return
        names = [x for x in _names(d) if not COLOUR.match(x)]
        if names:
            scope = ".".join(x for k, x in stack if k == "st" and x)
            out.append((t.count("\n", 0, at) + 1, scope + ("/static" if infn else ""), names))

    while i < n:
        c = t[i]
        if c == "#" and (i == 0 or t[:i].rstrip(" \t")[-1:] in ("\n", "")):
            while i < n and t[i] != "\n":
                i += 2 if t[i] == "\\" else 1
            seg = i
            continue
        if c == "(":
            par += 1
        elif c == ")":
            par -= 1
        elif c == "{":
            head = t[seg:i]
            clean = re.sub(r"\balignas\s*\([^)]*\)", "", head)
            m = re.search(r"\b(?:struct|class|union)\b\s*([A-Za-z_]\w*)?[^;=()]*$", clean)
            tail = re.search(r"(?:\)|\bconst|\bnoexcept|\boverride|\bfinal|\btry|\bdo|\belse|\b__try|\b__finally|(?:^|[=(,])\s*\[[^\[\]]*\])\s*$", head)
            if par > 0:
                kind = ("fn", "") if re.search(r"\]\s*(?:\([^()]*\)?)?[^=,]*$", head) and tail else ("init", "")
            elif re.search(r"\bnamespace\b[^;={]*$", head) or re.search(r'\bextern\s+""\s*$|\bextern\s*"[^"]*"\s*$', head):
                kind = ("ns", "")
            elif re.search(r"\benum\b", head):
                kind = ("init", "")
            elif m:
                kind = ("st", m.group(1) or "")
            elif tail or re.search(r"\)\s*(?:noexcept(?:\([^)]*\))?\s*)?(?::|->)[^;]*$", head) or not head.strip():
                kind = ("fn", "")
            else:
                kind = ("init", "")
            if kind[0] == "init":
                depth, i = 1, i + 1
                while i < n and depth:
                    depth += (t[i] == "{") - (t[i] == "}")
                    i += 1
                continue
            stack.append(kind)
            saved.append(par)
            par, seg = 0, i + 1
        elif c == "}":
            if len(stack) > 1:
                stack.pop()
                par = saved.pop()
            seg = i + 1
        elif c == ";" and par == 0:
            decl(t[seg:i], i)
            seg = i + 1
        i += 1
    return out


def files(root=ROOT):
    for top in TOPS:
        for d, _, names in sorted(os.walk(os.path.join(root, top))):
            for f in sorted(names):
                if f.endswith((".cpp", ".h", ".inc")):
                    yield os.path.relpath(os.path.join(d, f), root).replace("\\", "/")


def scan(rel, root=ROOT):
    return scan_text(srcscan.read(rel, root))


def main():
    for rel in files():
        for line, scope, names in scan(rel):
            print(f"{rel}\t{scope or '-'}\t{','.join(names)}\t?\tline {line}")


if __name__ == "__main__":
    main()
