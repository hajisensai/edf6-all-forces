"""Exercise the CLI against synthetic records and a private index."""
from contextlib import closing
import csv
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "d3d_calls_report.py"
WRAP = 0x113B100
INNER = 0x113B300
MIDDLE = 0x113B500
SESSION = "0123456789abcdef"
LOSSES = ("vptrLost", "lostThreads", "lostRows", "unresolvedFrames", "missedSegments",
          "droppedRows", "droppedCalls")
checks = 0


def check(condition, message):
    global checks
    checks += 1
    if not condition:
        raise AssertionError(message)


def make_index(root):
    ranges = [(0x100, 0x200, 0x100), (0x200, 0x300, 0x200), (0x300, 0x400, 0x100),
              (0x400, 0x500, 0x400), (0x500, 0x600, 0x500), (0x600, 0x700, 0x600), (0x900, 0xA00, 0x900),
              (WRAP, WRAP + 0x100, WRAP), (INNER, INNER + 0x100, INNER), (MIDDLE, MIDDLE + 0x100, MIDDLE)]
    folder = root / "function-index"
    folder.mkdir()
    with (folder / "unwind-ranges.tsv").open("w", encoding="utf-8") as f:
        print("module\tbegin_rva\tend_rva\tinfo_rva\tclassification\towner_rva", file=f)
        for start, end, owner in ranges:
            print(f"EDF.dll\t{start:#x}\t{end:#x}\t0x01\tchain\t{owner:#x}", file=f)
    with (folder / "functions.tsv").open("w", encoding="utf-8") as f:
        print("module\trva\tlabel", file=f)
        for start, _, _ in ranges:
            print(f"EDF.dll\t{start:#x}\tname_{start:X}", file=f)
        print("other.dll\t0x100\twrong", file=f)
    calls = {0x110: "qword ptr [rax + 0x68]", 0x120: "0x500", 0x130: hex(WRAP),
             0x140: "rax", 0x150: "qword ptr [rip + 0x68]", 0x160: "qword ptr [rax + 0x60]",
             0x170: "qword ptr [r11 + 8]", 0x180: "qword ptr [rcx]", 0x200: "qword ptr [rax + 0x68]",
             0x210: "qword ptr [rax + 0x68]", 0x310: "qword ptr [rax + 0x68]",
             0x410: "qword ptr [rax + 0x68]", WRAP + 16: "qword ptr [rax + 0x68]",
             0x1A0: "0x600", 0x1B0: "0x900", INNER + 16: "qword ptr [rax + 0x68]",
             WRAP + 32: hex(INNER), WRAP + 48: hex(MIDDLE), MIDDLE + 16: hex(INNER)}
    # 0x500 and WRAP tail jump to D3D, 0x600 does so through 0x500, 0x900 never does.
    jumps = {0x540: "qword ptr [rax + 0x68]", 0x550: hex(WRAP), 0x640: "0x500",
             WRAP + 0x40: "qword ptr [r10 + 0x68]"}
    with closing(sqlite3.connect(root / "vanilla.sqlite")) as db:
        db.execute("CREATE TABLE instruction(module TEXT,rva INTEGER,bytes BLOB,mnemonic TEXT,operands TEXT)")
        db.executemany("INSERT INTO instruction VALUES ('EDF.dll', ?, ?, 'call', ?)",
                       [(ret - 4, bytes(4), op) for ret, op in calls.items()])
        db.executemany("INSERT INTO instruction VALUES ('EDF.dll', ?, ?, 'jmp', ?)",
                       [(rva, bytes(4), op) for rva, op in jumps.items()])
        db.commit()


def row(site=0x110, count=600, samples=0, ticks=0, *, method="Draw", kind="context", module=0,
        caller=0, parent=-2):
    return [3, kind, method, module, site, parent, caller, count, samples, ticks, 0]


def record(*rows, **changes):
    health = dict.fromkeys(LOSSES, 0)
    health.update(deviceVersion=5, contextVersion=4, presentHook=True, lost=[])
    data = dict(format=1, plugin="6.7.0", build="test", edf="678CCB46", session=SESSION,
                segment=1, phase="mission", content=0, mission=12, final=True, seconds=12.3,
                frames=600, mode=2, sampleInterval=64, tscHz=1000000, emptyTicks=38, health=health,
                presentThread=0, modules=[["EDF.dll", "678CCB46"], ["EDF6VehicleCrew.dll", "ABCDEF12"],
                                          ["other.dll", "00000001"]], rows=list(rows))
    data.update(changes)
    return data


def write(folder, data):
    folder.mkdir(exist_ok=True)
    path = folder / f"calls-{data['session']}-{data['segment']:02}.json"
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def cli(root, *args, status=0):
    env = dict(os.environ, EDF6_VANILLA_CODE=str(root))
    result = subprocess.run([sys.executable, "-B", TOOL, *args], capture_output=True, encoding="utf-8", env=env)
    out = result.stdout + result.stderr
    check(result.returncode == status, f"{args}: expected {status}, got {result.returncode}\n{out}")
    return out


def attribution(root):
    def table(*rows, **options):
        path = write(root, record(*rows, **options))
        dest = root / "out.csv"
        out = cli(root, "report", path, "--csv", dest)
        with dest.open(encoding="utf-8-sig", newline="") as stream:
            return list(csv.DictReader(stream)), out

    rows, out = table(row(0x200), row(0x310), row(0x170, method="AddRef"), row(0x180, method="QueryInterface"))
    check(len(rows) == 1 and rows[0]["RVA"] == "0x100" and rows[0]["名字"] == "name_100", out)
    check(rows[0]["次数/帧"] == "4.000000" and "indirect" not in rows[0]["标记"], out)
    enclosure = f"封装=0x{WRAP:X}"
    for item, function, marks in [
        (row(0x110), "0x100", []), (row(0x120), "0x500", ["via=0x100"]),
        (row(0x130), "0x100", [enclosure]), (row(0x140), "0x100", ["indirect"]),
        (row(0x150), "0x100", ["indirect"]), (row(0x160), "0x100", ["indirect"]),
        (row(0x111), "0x100", ["indirect"]), (row(0x800), "?0x800", ["indirect"]),
        (row(WRAP + 16, parent=0, caller=0x130), "0x100", [enclosure]),
        (row(WRAP + 16, parent=0, caller=0x120), "0x500", [enclosure, "via=0x100"]),
        (row(WRAP + 16, parent=0, caller=0x140), "0x100", [enclosure, "indirect"]),
        (row(WRAP + 16, parent=-3), f"0x{WRAP:X}", [enclosure, "unresolved"]),
        (row(WRAP + 16, parent=0, caller=WRAP + 32), f"0x{WRAP:X}", [enclosure, "unresolved"]),
        (row(INNER + 16, parent=0, caller=0x130), "0x100", [f"封装=0x{INNER:X}", f"外层封装=0x{WRAP:X}"]),
        (row(0x1A0), "0x600", ["via=0x100"]), (row(0x1B0), "0x900", ["via=0x100", "indirect"]),
    ]:
        rows, out = table(item)
        check(rows[0]["RVA"] == function, out)
        check(set(rows[0]["标记"].split(", ")) == set(marks + ["无样本"]), out)

    rows, out = table(row(0x110, 600, 29, 29000), row(0x210, 1200, 30, 3000), row(0x410, 3000))
    check([r["估算 ms/帧"] for r in rows] == ["1.000000~", "0.200000", "—"], out)
    check([r["RVA"] for r in rows] == ["0x100", "0x200", "0x400"], out)
    check(out.count("emptyTicks") == 1 and rows[0]["占比"] == "83.33%", out)
    rows, out = table(row(0x110, 100), row(0x210), mode=1, tscHz=0, emptyTicks=0)
    check("自动按次数" in out and rows[0]["RVA"] == "0x200", out)
    rows, out = table(row(0x110, 600, 30, 3000), row(0x310, 1200, 10, 10000))
    check(rows[0]["估算 ms/帧"] == "2.100000", out)
    path = write(root, record(row(0x110, 600, 30, 30000), row(0x210, 1200)))
    out = cli(root, "report", path, "--top", "1", "--by", "count")
    check("name_200" in out and "name_100" not in out, out)


def inputs(root):
    folder = root / "records"
    first = write(folder, record(row()))
    (folder / (first.name + ".tmp")).write_bytes(b"bad")
    archive = root / "input.zip"
    with zipfile.ZipFile(archive, "w") as z:
        z.write(first, "calls/" + first.name)
        z.writestr("../x", b"bad")
        z.writestr("../" + first.name, b"bad")
    out = cli(root, "report", folder)
    check(cli(root, "report", archive) == out, out)
    partial = write(root / "partial", record(row(0x210), final=False, frames=800))
    check(cli(root, "report", archive, first, folder) == out, out)
    bigger = write(root / "bigger", record(row(0x210), frames=900))
    different = write(root / "different", record(row(0x210)))
    second = root / "second.zip"
    with zipfile.ZipFile(second, "w") as z:
        z.write(different, "calls/" + first.name)
    for left, right in ((partial, archive), (bigger, folder), (archive, second), (second, archive)):
        error = cli(root, "report", left, right, status=2)
        check(str(left) in error and str(right) in error and first.name in error and "冲突" in error, error)
    write(folder, record(row(0x210), segment=2, mission=13, build="second", plugin="6.8"))
    write(folder, record(row(0x410), segment=3, phase="menu", content=-1, mission=-1))
    mixed = cli(root, "report", folder)
    check("6.8 (second)" in mixed and "6.7.0 (test)" in mixed and "name_400" not in mixed, mixed)
    check(cli(root, "report", folder, "--mission", "12") == out, out)
    check("name_400" in cli(root, "report", folder, "--phase", "all"), "phase")
    check("name_400" in cli(root, "report", folder, "--phase", "menu"), "menu")

    symbols = root / "test.map"
    symbols.write_text(" Preferred load address is 0000000180000000\n"
                       " 0001:00000000  PluginCall  0000000180001000 f   plugin.obj\n", encoding="ascii")
    path = write(root, record(row(0x1010, module=1, method="CreateDeferredContext1", kind="device"),
                              row(module=-1), row(module=2), row(0x110, method="DrawAuto")))
    out = cli(root, "report", path, "--module", "all", "--map", symbols)
    check("anonymous" in out and "other.dll" in out and "PluginCall" in out, out)
    check("延迟上下文上的调用没有记录" in out and "context.DrawAuto — 0x100 name_100" in out, out)
    check("EDF6VehicleCrew.dll+0x1010" in cli(root, "report", path), "unmapped")
    for field in (*LOSSES, "presentHook", "lost"):
        data = record(row())
        data["health"][field] = [["context", "Draw", 1]] if field == "lost" else False if field == "presentHook" else 1
        out = cli(root, "report", write(root, data))
        check(out.startswith("不完整：") and field in out.splitlines()[0], out)


def anonymous_modules(root):
    a = write(root / "unknown-a", record(row(module=0), row(module=1),
                                        modules=[["other-1.dll", "00000001"], ["other-2.dll", "00000002"]]))
    b = write(root / "unknown-b", record(row(module=0, count=1800), session="a" * 16,
                                        modules=[["other-1.dll", "00000003"]]))
    single = cli(root, "report", a, "--module", "all")
    check("other-1.dll" in single and "other-2.dll" in single, single)
    combined = cli(root, "report", a, b, "--module", "all")
    check("other-" not in combined and "| 未知模块 | 2.500000 |" in combined, combined)
    pair = cli(root, "compare", "--a", a, "--b", b, "--module", "all")
    check("other-" not in pair and "| 未知模块 | 2.000000 | 3.000000 | — |" in pair, pair)


def comparison(root):
    a = write(root / "a", record(row(0x110, 600, 30, 30000), row(0x210)))
    b = write(root / "b", record(row(0x110, 1200, 30, 30000), row(0x410)))
    out = cli(root, "compare", "--a", a, "--b", b)
    check("1.000000 | 2.000000 | 1.000000 | 1.000000 | 2.000000 | 1.000000" in out, out)
    check("**只在 A** 0x200 name_200" in out and "**只在 B** 0x400 name_400" in out, out)
    b = write(root / "b", record(row(), mode=1, tscHz=0, emptyTicks=0))
    out = cli(root, "compare", "--a", a, "--b", b)
    check("模式不同" in out and "ms/帧" not in out, out)

    tail = row(WRAP + 16, parent=0, caller=0x120)
    source = record(tail)
    other = row(0x210)
    nested = row(INNER + 16, parent=0, caller=0x130)
    lossy = record(tail)
    lossy["health"]["droppedRows"] = 1
    bad = record(row(0x210))
    bad["health"].update(lostThreads=1, lost=[["context", "Draw", 1]])
    unrelated = record(row(0x210))
    unrelated["health"].update(lostThreads=1, lost=[["device", "CreateBuffer", 9]])
    blind = record(tail)
    blind["health"].update(lostThreads=1, lost=[["device", "CreateBuffer", 9]])
    for before, after, target, code, expected in [
        (record(row()), record(other), "0x100", 0, "ZERO 0x100"),
        (source, record(row(0x210)), "0x100,0x500,0x113B100", 0, "ZERO 0x113B100"),
        (source, record(tail), "0x100", 1, "context.Draw 600"),
        (source, record(tail), "0x113B100", 1, "context.Draw 600"),
        (record(), record(row()), "0x100", 1, "context.Draw 600"),
        (record(), record(), "0x100", 2, "次数为 0"),
        (source, record(), "0x100", 2, "B 没有任何调用"),
        (lossy, record(other), "0x100", 2, "A 不完整 droppedRows=1"),
        (record(tail, final=False), record(other), "0x100", 0, "ZERO 0x100"),
        (record(tail, mission=-1), record(other, mission=-1), "0x100", 2, "任务不重合"),
        (source, record(other, presentThread=-1), "0x100", 0, "ZERO 0x100"),
        (source, record(other, segment=2), "0x100", 2, "B 不完整 缺少段 1"),
        (source, record(other, row(0x210, method="CreateDeferredContext", kind="device")), "0x100", 2, "延迟上下文"),
        (source, record(row(module=-1)), "0x100", 2, "未知模块"),
        (source, record(row(WRAP + 16, parent=-1)), "0x100", 2, "未知模块"),
        (source, record(row(WRAP + 16, parent=0, caller=WRAP + 32)), "0x100", 2, "unresolved"),
        # A wrapper entered through another one is still called.
        (source, record(nested), "0x113B100", 1, "context.Draw 600"),
        (record(row(MIDDLE + 16, parent=0, caller=0x130), row(INNER + 16, parent=0, caller=0x130)),
         record(nested), "0x113B500", 2, "无法判断"),
        # Tail jumps leave only their caller's address: 0x1A0 calls 0x600, which jumps to 0x500.
        (source, record(row(0x1A0)), "0x500", 2, "没留下地址"),
        (source, record(row(0x1010, module=1)), "0x500", 2, "没留下地址"),
        (record(row()), record(row(0x1010, module=1)), "0x100", 0, "ZERO 0x100"),
        (source, record(other, mission=13), "0x100", 2, "任务不重合"),
        (source, record(other, content=1), "0x100", 2, "任务不重合"),
        (source, record(other, frames=599), "0x100", 2, "不足 600"),
        (source, bad, "0x100", 2, "B 丢过 context.Draw"),
        (source, unrelated, "0x100", 0, "ZERO 0x100"),
        (blind, unrelated, "0x100", 2, "B 丢过 device.CreateBuffer"),
        (source, record(other, final=False), "0x100", 0, "ZERO 0x100"),
        (source, record(row(WRAP + 16, parent=-3)), "0x100", 2, "unresolved"),
        (source, record(row(0x140)), "0x500", 2, "indirect"),
    ]:
        out = cli(root, "zero", "--a", write(root / "a", before), "--b", write(root / "b", after),
                  "--function", target, status=code)
        check(expected in out, out)
        check(sum(line.startswith("ZERO ") for line in out.splitlines()) == (len(target.split(",")) if not code else 0), out)
    write(root / "a", source)
    write(root / "b", record(other, frames=300))
    write(root / "b", record(other, frames=300, segment=2, mission=14))
    args = ("zero", "--a", root / "a", "--b", root / "b", "--function", "0x100")
    check("不足 600" in cli(root, *args, status=2), "different missions")
    write(root / "b", record(other, frames=300, segment=2))
    check("ZERO 0x100" in cli(root, *args), "same mission")
    for folder in ("a2", "b2"):
        write(root / folder, record(other, phase="boot", content=-1, mission=-1, presentThread=-1))
        write(root / folder, record(other, segment=2))
    args = ("zero", "--a", root / "a2", "--b", root / "b2", "--function", "0x100")
    # Calls in A outside the shared mission are no evidence.
    write(root / "a2", record(row(), segment=3, mission=13))
    check("次数为 0" in cli(root, *args, status=2), "other mission")
    write(root / "a2", record(row(), phase="boot", content=-1, mission=-1))
    check("次数为 0" in cli(root, *args, "--phase", "all", status=2), "boot")
    write(root / "a2", record(row(), segment=2))
    check("ZERO 0x100" in cli(root, *args), "complete session")
    write(root / "b2", record(row(0x210, method="CreateDeferredContext", kind="device"), phase="boot",
                              content=-1, mission=-1))
    check("延迟上下文" in cli(root, *args, status=2), "deferred context at boot")
    write(root / "b2", record(other, phase="boot", content=-1, mission=-1))
    write(root / "b2", record(other, segment=4))
    check("缺少段 3" in cli(root, *args, status=2), "lost file")


def exits(root):
    """The game exits inside the third mission's loading; an interim write is all that remains of it."""
    menu = dict(phase="menu", content=-1, mission=-1)
    loading = record(row(0x110, 5000), segment=3, final=False, frames=0)
    loading["health"].update(lostThreads=9, lost=[["context", "Draw", 9]])
    write(root / "exit", record(row(0x210)))
    write(root / "exit", record(row(0x210), segment=2, **menu))
    path = write(root / "exit", loading)
    out = cli(root, "report", root / "exit")
    check(out.count("健康 完整") == 1 and "另有 1 段 0 帧" in out and "name_100" not in out, out)
    check("没有符合" in cli(root, "report", path), "only an idle segment")
    before = write(root / "exit-a", record(row()))
    args = ("zero", "--a", before, "--b", root / "exit", "--function", "0x100")
    check("仍有调用 0x100" in cli(root, *args, status=1), "a call while loading is still a call")
    write(root / "exit", record(row(0x210), segment=3, final=False, frames=0))
    check("ZERO 0x100" in cli(root, *args), "idle")
    # Without the present hook every segment has 0 frames, which must not pass for loading.
    hookless = record(row(0x210), segment=3, frames=0)
    hookless["health"]["presentHook"] = False
    write(root / "exit", hookless)
    check("presentHook=false" in cli(root, *args, status=2), "hookless")
    # An interim file with later segments behind it lost its final write, even when a filter hides those.
    write(root / "exit", record(row(0x210), final=False))
    check("final=false" in cli(root, "report", root / "exit").splitlines()[0], "cut")


def invalid(root):
    bad = record()
    bad["health"]["lostRows"] = True
    for data in (record(format=2), record(edf="00000000"), record(row(module=3)),
                 record(row(parent=-4)), record(row(parent=3)), record(row(caller=1)),
                 record(row(count=-1)), record(row(ticks=-1)), record(row(samples=1.5)), record(row(2**64 - 1)),
                 record(row(method="Unknown")), record(row()[:-1]), record(frames=False),
                 record(seconds=float("nan")), record(modules=[["../x", "12345678"]]),
                 record(tscHz=0), record(final=0), bad):
        path = write(root, data)
        out = cli(root, "report", path, status=2)
        check(path.name in out and "Traceback" not in out, out)
    path.write_bytes(b"x" * (8 * 1024 * 1024 + 1))
    check(path.name in cli(root, "report", path, status=2), "size")
    archive = root / "oversize.zip"
    padded = json.dumps(record()).encode().ljust(8 * 1024 * 1024)
    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as z:
        for i in range(9):
            z.writestr(f"{i}/{path.name}", padded)
    out = cli(root, "report", archive, status=2)
    check("64 MiB" in out and path.name in out, out)
    wrong = root / "calls-1234-01.json"
    wrong.write_text("{}", encoding="utf-8")
    check(wrong.name in cli(root, "report", wrong, status=2), "name")
    missing = root / "missing"
    cli(root, "selfcheck", "--index", missing, status=2)
    check(not missing.exists(), "index must be read-only")
    check("2 / 119" in cli(root, "selfcheck", status=1), "synthetic selfcheck")


def main():
    result = subprocess.run([sys.executable, "-B", "-c",
                             "import d3d_calls_report as d; print(len(d.DEVICE),len(set(d.DEVICE)),"
                             "len(d.CONTEXT),len(set(d.CONTEXT)),d.surface_methods() <= d.SLOTS.keys())"],
                            cwd=TOOL.parent, capture_output=True, text=True, check=True)
    check(result.stdout.split() == ["69", "69", "149", "149", "True"], result.stdout)
    with tempfile.TemporaryDirectory(prefix=f"d3d-calls-{os.getpid()}-", dir=ROOT) as folder:
        root = Path(folder)
        make_index(root)
        attribution(root)
        inputs(root)
        comparison(root)
        anonymous_modules(root)
        exits(root)
        invalid(root)
    print(f"d3d_calls_report: {checks} assertions passed")


if __name__ == "__main__":
    main()
