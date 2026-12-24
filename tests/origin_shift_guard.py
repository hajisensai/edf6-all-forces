"""Every position kept over a frame follows a move of the room's origin (common/edf/origin_shift.h).

tests/origin_state_scan.py finds what the plugins declare; tests/origin_shift_state.tsv says of each what the move does with it.
A declaration not in the table, a row whose declaration is gone, or a "moved" one no hook moves is a failure. After adding a
member: `python tests/origin_shift_guard.py --missing` prints the rows to add; decide each, and register a hook for a kept
place. The guard proves itself first: it must catch a new unlisted place and a hook taken out.
"""
import functools
import re
import sys

import origin_state_scan as scanner
import srcscan

scan_text = functools.lru_cache(None)(scanner.scan_text)   # the self-tests read the same files again

TABLE = "tests/origin_shift_state.tsv"
VERDICTS = {"moved", "frame", "local", "vector", "net", "scratch", "type", "world", "elsewhere", "mission"}
FILE = re.compile(r"[\w/]+\.(?:cpp|h|inc)\b")
MOVER = re.compile(r"\b\w*(?:Move|Shift|Moved)\w*\s*\([^;{}]*\)\s*(?:const\s*)?(?:noexcept\s*)?\{")


def rows(text):
    return [line.split("\t") for line in text.splitlines() if line and not line.startswith("#")]


def _body(t, at):
    """The text from the bracket at `at` to its match."""
    pair = {"(": ")", "{": "}"}
    opening, depth = t[at], 0
    for i in range(at, len(t)):
        depth += (t[i] == opening) - (t[i] == pair[opening])
        if not depth:
            return t[at:i + 1]
    return t[at:]


@functools.lru_cache(None)
def movers(text):
    """(whether a hook is registered here, the text of the hooks and of the functions that move for them)."""
    t = srcscan.masked(text)
    hooks = [_body(t, m.end() - 1) for m in re.finditer(r"\bOriginShiftHook\s+\w+\s*\(", t)]
    named = [_body(t, m.end() - 1) for m in MOVER.finditer(t)]
    return bool(hooks), "\n".join(hooks + named)


def check(sources, table):
    """The failures; `sources`: {file: text}."""
    bad, listed, by_name = [], {}, {}
    for rel in sources:
        by_name.setdefault(rel.rsplit("/", 1)[-1], []).append(rel)
    for r in table:
        if len(r) != 5 or r[3] not in VERDICTS or not r[4].strip():
            bad.append(f"{TABLE}: a row without a verdict and a reason: {r}")
            continue
        key = tuple(r[:3])
        if key in listed:
            bad.append(f"{TABLE}: twice: {key}")
        listed[key] = r
    seen = set()
    for rel, text in sources.items():
        for line, scope, names in scan_text(text):
            key = (rel, scope or "-", ",".join(names))
            seen.add(key)
            if key not in listed:
                bad.append(f"{rel}:{line}: {scope or '-'} {key[2]} may keep a place over a move of the origin: not in {TABLE}")
    bad += [f"{TABLE}: gone from the source: {key}" for key in listed if key not in seen]
    found = {rel: movers(text) for rel, text in sources.items()}
    for key, r in listed.items():
        if r[3] != "moved" or key not in seen:
            continue
        owners = [key[0]]
        for name in FILE.findall(r[4]):
            owners += [rel for rel in by_name.get(name.rsplit("/", 1)[-1], []) if rel.endswith(name)]
        if not any(found[o][0] for o in owners):
            bad.append(f"{key}: moved, but none of {owners} registers an OriginShiftHook")
        elif not any(re.search(rf"\b{re.escape(n)}\b", found[o][1]) for o in owners for n in key[2].split(",")):
            bad.append(f"{key}: moved, but no hook of {owners} touches it")
    return bad


def wiring(sources, common):
    """The hooks have no fixed number, and EDF6AutoTurret's are told too."""
    bad = []
    if re.search(r"\bhooks?\s*\[|\bkMost|\bOriginShiftFn\s+\w+\s*\[", srcscan.masked(common["common/edf/origin_shift.h"])):
        bad.append("common/edf/origin_shift.h: a fixed number of hooks: one past it would be left out unseen")
    if "EDF6AutoTurret_OriginShiftedV1(const float* off) {" not in sources["autoturret/src/plugin.cpp"]:
        bad.append("autoturret/src/plugin.cpp: EDF6AutoTurret_OriginShiftedV1 is not exported")
    if "link::kOriginShifted" not in movers_raw(sources["src/turretaim.cpp"]):
        bad.append("src/turretaim.cpp: its hook does not tell EDF6AutoTurret")
    if "TellOriginShifted(" not in sources["src/streamworld_shift.cpp"]:
        bad.append("src/streamworld_shift.cpp: a move tells nobody")
    return bad


def movers_raw(text):
    return movers(text)[1]


def proves(sources, table):
    """The guard's own red cases, on the real tree."""
    bad = []
    injected = dict(sources)
    injected["src/blast_wave.cpp"] += "\nnamespace crew { struct NewShell { float at[3]{}; }; NewShell shells[4]; }\n"
    if not any("NewShell at" in b for b in check(injected, table)):
        bad.append("self-test: a new kept place not in the table goes unseen")
    for rel in ("src/blast_wave.cpp", "src/jet.cpp", "autoturret/src/designate.cpp"):
        cut = dict(sources)
        cut[rel] = re.sub(r"\bOriginShiftHook\s+\w+\s*\(", "NoHook(", cut[rel])
        if cut[rel] == sources[rel] or not any(rel in b and "moved, but" in b for b in check(cut, table)):
            bad.append(f"self-test: {rel} without its hook goes unseen")
    return bad


def main():
    sources = {rel: srcscan.read(rel) for rel in scanner.files()}
    common = {"common/edf/origin_shift.h": srcscan.read("common/edf/origin_shift.h")}
    table = rows(srcscan.read(TABLE))
    if "--missing" in sys.argv[1:]:
        have = {tuple(r[:3]) for r in table}
        for rel, text in sources.items():
            for line, scope, names in scan_text(text):
                key = (rel, scope or "-", ",".join(names))
                if key not in have:
                    print("\t".join(key) + f"\t?\tline {line}")
        return 0
    bad = check(sources, table) + wiring(sources, common) + proves(sources, table)
    for b in bad:
        print("FAIL", b)
    if not bad:
        print(f"origin shift guard: {len(table)} declarations, {sum(r[3] == 'moved' for r in table)} moved: ok")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
