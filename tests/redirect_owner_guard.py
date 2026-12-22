"""Every code write goes through the code owner registry, and the call sites named by constant keep one owner.

Two ways, side by side. The static scan (owners() below, kept from before the registry) reads the k* constants in the
first argument of RedirectCall / PatchCall / RedirectImportCall across both plugins and common/ and fails when one RVA
is redirected from two files: it sees across the two DLLs (each has its own registry) and fails CI, where the registry
only logs. It also keeps 0x1198FA4 (the render recording) with src/render_record.cpp alone, frame_rate_view.cpp and
firstperson.cpp registering their turns there. It misses literal addresses (image+0x...), loops over tables, PatchCode
writing an E8 and hand-written writes; the registry (common/code_owner.cpp, edf/code_owner.h) covers those at run
time: each patch primitive (edf::RedirectCall, PatchCode, RedirectToThunk, RedirectToCode,
RedirectImportCall, PatchVtableSlot, ChainVtableSlot) claims its bytes for the calling file (__builtin_FILE() as a
default argument) before it looks at them, and a second file's claim is logged ("PATCH conflict: ..."; the first
person's culling was left out silently when the frame rate redirected 0x1198FA4 first, #395).
tests/code_owner_test.cpp covers the registry.

This guard keeps the registry seeing every write:
  - the primitives claim before they read or write, the import call and the vtable chain passing the caller on;
  - the plugins (src/, autoturret/) write no code by hand: no VirtualProtect at all (code and import / vtable slots go
    through PatchCode / RedirectToThunk / RedirectToCode / PatchVtableSlot, a fresh code page through AllocateNearCode /
    AllocateCodeAbove; design review 1126 P9), and a pointer swap (InterlockedCompareExchangePointer /
    InterlockedExchangePointer) of their own claims its bytes with edf::ClaimCode within the few lines before, unless
    it swaps a data pointer listed in DATA_SWAPS (the file and the swapped field: heap objects of the game's, not code;
    the registry is for code bytes, and a heap address freed and reused would be a false conflict);
  - no plugin file names an owner itself (__builtin_FILE / a file name passed), and only the files listed here chain
    (Claim::kLayered) over another's patch;
  - both plugins send conflicts to their log before the first patch and log the totals once loaded.
"""
import collections
import os
import re
import sys
import srcscan  # noqa: E402  (the one C++ reader: comments, literals, bodies, calls)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAYERED_OK = {
    "src/perf_probe.cpp",           # Chain: on top of whatever a site calls now, by design (perf_probe.h)
    "src/bullet_expand_cull.cpp",   # the damage settle 0x23426F chained at kLast over damagestats' redirect (its own Chain)
    "src/gpufx/gpufx.cpp",          # the map preload's two calls chained over terrain_destruct.cpp's redirect (ChainSite)
    "src/blast_present.cpp",        # ExplosionShake and BigShake chain over the two existing presentation hooks.
    "src/blast_wave.cpp",           # the blast's enqueue 0x542FD4 over sidecar.cpp's, the direct hit 0x23250E over damagestats.cpp's (Chain)
}
# (file, the swapped field as written in the call's first argument) -> why it is data, not code
DATA_SWAPS = {
    ("src/streamworld.cpp", "+kChunkSelf)"):
        "the streamed terrain leaf publishes or restores its render geometry in the heap chunk",
    ("src/terrain_destruct.cpp", "+kChunkSelf)"):   # the terrain render chunk's (heap, 0x190 bytes) pointer at +0xF8
        "the dug terrain's chunk published / restored: the renderer reads which copy to draw from the chunk's +0xF8",
    ("src/streamworld.cpp", "+kChunkSelf)"):        # the same chunk field, a streamed block's leaf
        "a streamed block's leaf drawn from its rebuilt copy / from itself again: the renderer reads +0xF8",
    ("src/terrain_destruct.cpp", "+kRecGeom)"):     # a model block's MDB mesh record (heap, 0x70 bytes) geometry at +0x58
        "a dug model block's mesh published / restored: the draw reads its geometry from the mesh record's +0x58",
}
failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as f:
        return f.read()


body = srcscan.body


memory = read("common/memory.cpp")
patch = read("common/patch.cpp")
redirect = body(memory, "bool RedirectCall(")
claim = redirect.find("ClaimCode(callSite,5,kind,owner)")
check(claim > 0 and claim < redirect.find("callSite[0]"), "RedirectCall claims its 5 bytes before it reads them")
code = body(patch, "bool PatchCode(")
check(0 < code.find("ClaimCode(at,size,kind,owner)") < code.find("WriteCode(at,expected,replacement,size)"),
      "PatchCode claims before it compares and writes")
for writer in ("bool WriteCode(", "bool WriteRedirect("):
    check("ClaimCode(" not in body(patch, writer) and patch.find(writer) < patch.find("}  // namespace\n"),
          f"{writer[5:-1]} (a write claimed by its caller) is patch.cpp's own")
vt = body(patch, "bool PatchVtableSlot(")
check(0 < vt.find("ClaimCode(slot,sizeof(void*),kind,owner)") < vt.find("VirtualProtect"), "PatchVtableSlot claims first")
check("PatchVtableSlot(slot,current,hook,Claim::kLayered,owner)" in body(patch, "bool ChainVtableSlot("),
      "ChainVtableSlot claims as layered for its caller")
check("PatchCode(site,sig,code,sizeof(code),Claim::kSole,owner)" in body(read("common/import_call.cpp"),
                                                                       "bool RedirectImportCall("),
      "RedirectImportCall's write is claimed for its caller")
thunk = body(patch, "bool RedirectToThunk(")
check(0 < thunk.find("ClaimCode(site,size,kind,owner)") < thunk.find("WriteRedirect(site,expected,size,thunk,branch,written)"),
      "RedirectToThunk claims first, then writes")
near = body(patch, "const unsigned char* RedirectToCode(")
check(0 < near.find("ClaimCode(site,size,kind,owner)") < near.find("memcmp") < near.find("AllocateNearCode(") <
      near.find("WriteRedirect(site,expected,size,page,branch,written)") < near.find("VirtualFree(page"),
      "RedirectToCode claims first, redirects for its caller and gives the page back when not written")
for header, names in (("common/edf/memory.h", ("RedirectCall",)),
                      ("common/edf/patch.h", ("PatchVtableSlot", "ChainVtableSlot", "PatchCode", "RedirectImportCall",
                                              "RedirectToThunk", "RedirectToCode"))):
    text = read(header)
    for name in names:
        decl = re.search(r"(?:bool|const unsigned char\*) " + name + r"\(([^;]*)\)\s*noexcept;", text)
        check(bool(decl) and "const char* owner=__builtin_FILE()" in decl.group(1),
              f"{name}'s owner defaults to the calling file")

PROTECT = re.compile(r"\bVirtualProtect\(")
SWAP = re.compile(r"Interlocked(CompareExchange|Exchange)Pointer\(")
scanned = owners = layered = 0
data_swaps = collections.Counter()
for top in ("src", "autoturret"):
    for dirpath, _, files in os.walk(os.path.join(ROOT, top)):
        for name in files:
            if not name.endswith((".cpp", ".h", ".inc")):
                continue
            rel = os.path.relpath(os.path.join(dirpath, name), ROOT).replace("\\", "/")
            lines = read(rel).splitlines()
            text = "\n".join(lines)
            scanned += 1
            for i, line in enumerate(lines):
                if PROTECT.search(line):
                    check(False, f"{rel}:{i + 1}: a hand-written VirtualProtect (write through edf::PatchCode / "
                                 f"RedirectToThunk / PatchVtableSlot, allocate code by AllocateNearCode / AllocateCodeAbove)")
                listed = [k for k in DATA_SWAPS if k[0] == rel and SWAP.search(line) and k[1] in line]
                if listed:
                    data_swaps[listed[0]] += 1
                elif SWAP.search(line):
                    before = "\n".join(lines[max(0, i - 4):i + 1])
                    check("edf::ClaimCode(" in before, f"{rel}:{i + 1}: a code write of its own claims its bytes first")
            if "__builtin_FILE" in text or re.search(r"(RedirectCall|PatchCode|RedirectToThunk|RedirectToCode|RedirectImportCall|PatchVtableSlot|"
                                                     r"ChainVtableSlot)\([^;]*\"[^\"]*\.(cpp|h)\"", text):
                owners += 1
                check(False, f"{rel}: names an owner itself (the registry's owner is the calling file)")
            if "Claim::kLayered" in text:
                layered += 1
                check(rel in LAYERED_OK, f"{rel}: chains over another's patch (Claim::kLayered) only where listed")
check(scanned >= 100, f"the plugin sources scanned ({scanned})")
check(layered == len(LAYERED_OK), "the listed files' Chains are layered")
for key in DATA_SWAPS:
    check(data_swaps[key] > 0, f"{key[0]}: the data pointer swap listed ({key[1]}) is still there ({data_swaps[key]})")

for rel in ("src/plugin.cpp", "autoturret/src/plugin.cpp"):
    text = read(rel)
    sink = text.find("edf::SetClaimConflictSink(&LogClaimConflict)")
    # the first patch: the module registry's install pass (its first entry the crash dump's), the turret's own list
    first = min(i for i in (text.find("modules::InstallAll(", sink), text.find("InstallCrashDump();", sink),
                            text.find("HookFlak();", sink)) if i > 0)
    check(0 < sink < first, f"{rel}: conflicts go to the log from before the first patch")
    check("edf::GetClaimStats()" in text and "PATCH owners:" in text, f"{rel}: the totals logged once loaded")

table = read("src/module_table.h")
table = table[table.index("constexpr InstallEntry kInstalls[]={"):]
entries = [line.lstrip() for line in table.split("\n")[1:] if line.lstrip().startswith("{")]
check(entries[0].startswith("{IP::kCrashDump,Id::kCrashDump,"),
      "src/module_table.h: the crash dump the load's first install (a crash in any patch after it is dumped)")

CALLS = ("RedirectCall(", "PatchCall(", "RedirectImportCall(")


def strip(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)


def first_arg(text, start):
    depth, i = 0, start
    while i < len(text):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                return text[start:i]
            depth -= 1
        elif c == "," and depth == 0:
            return text[start:i]
        i += 1
    return text[start:]


def call_owners():
    """RVA -> the files redirecting it, from the k* constants in the calls' first argument (scalars or arrays)."""
    sites = collections.defaultdict(set)
    for top in ("src", "autoturret", "common"):
        for dirpath, _, files in os.walk(os.path.join(ROOT, top)):
            for name in files:
                if not name.endswith((".cpp", ".h", ".inc")):
                    continue
                rel = os.path.relpath(os.path.join(dirpath, name), ROOT).replace("\\", "/")
                text = strip(read(rel))
                if not any(c in text for c in CALLS):
                    continue
                values = collections.defaultdict(list)
                for n, v in re.findall(r"\b(k\w+)\s*=\s*(0x[0-9A-Fa-f]+)\b", text):
                    values[n].append(int(v, 16))
                for n, table in re.findall(r"\b(k\w+)\s*\[\s*\w*\s*\]\s*=\s*\{([^}]*)\}", text):
                    values[n].extend(int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]+", table))
                for call in CALLS:
                    for m in re.finditer(r"(?<![\w:])(?:edf::)?" + re.escape(call), text):
                        for ident in re.findall(r"\bk\w+", first_arg(text, m.end())):
                            for v in values.get(ident, ()):
                                sites[v].add(rel)
    return sites


sites = call_owners()
shared = {rva: files for rva, files in sites.items() if len(files) > 1}
for rva, files in sorted(shared.items()):
    check(False, f"0x{rva:X} is redirected from {len(files)} files: {', '.join(sorted(files))}")
check(not shared, f"each of the {len(sites)} call sites named by constant is redirected from one file")
check(sites.get(0x1198FA4) == {"src/render_record.cpp"},
      f"0x1198FA4 (the render recording) is redirected by src/render_record.cpp alone ({sorted(sites.get(0x1198FA4, ()))})")
for rel, slot in (("src/frame_rate_view.cpp", "kFrameRate"), ("src/firstperson.cpp", "kFirstPerson")):
    text = strip(read(rel))
    check("renderrecord::Install()" in text and
          re.search(r"renderrecord::Set(Project)?\(renderrecord::Slot::" + slot + ",", text) is not None,
          f"{rel} installs render_record and registers its {slot} turn")
    check("SetBeforeProject" not in text,
          f"{rel} takes no projection turn of its own (render_record.cpp shares 0x1197B50 with the lens view)")
    check(not re.search(r"0x1198FA4|0x11978D0", text, re.I),
          f"{rel} does not name the render recording's call itself (render_record.cpp owns it)")

print(f"redirect_owner_guard: {len(failures)} failed")
sys.exit(1 if failures else 0)
