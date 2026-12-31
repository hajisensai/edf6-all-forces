"""Offline attribution and comparison of format 1 D3D call segments."""
from __future__ import annotations

import _paths  # noqa: F401
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
from contextlib import closing
import csv
from dataclasses import dataclass, field
from functools import lru_cache
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sqlite3
import sys
import zipfile
import zlib

DEVICE = """
QueryInterface AddRef Release CreateBuffer CreateTexture1D CreateTexture2D CreateTexture3D CreateShaderResourceView CreateUnorderedAccessView
CreateRenderTargetView CreateDepthStencilView CreateInputLayout CreateVertexShader CreateGeometryShader CreateGeometryShaderWithStreamOutput
CreatePixelShader CreateHullShader CreateDomainShader CreateComputeShader CreateClassLinkage CreateBlendState CreateDepthStencilState
CreateRasterizerState CreateSamplerState CreateQuery CreatePredicate CreateCounter CreateDeferredContext OpenSharedResource CheckFormatSupport
CheckMultisampleQualityLevels CheckCounterInfo CheckCounter CheckFeatureSupport GetPrivateData SetPrivateData SetPrivateDataInterface GetFeatureLevel
GetCreationFlags GetDeviceRemovedReason GetImmediateContext SetExceptionMode GetExceptionMode GetImmediateContext1 CreateDeferredContext1
CreateBlendState1 CreateRasterizerState1 CreateDeviceContextState OpenSharedResource1 OpenSharedResourceByName GetImmediateContext2
CreateDeferredContext2 GetResourceTiling CheckMultisampleQualityLevels1 CreateTexture2D1 CreateTexture3D1 CreateRasterizerState2
CreateShaderResourceView1 CreateUnorderedAccessView1 CreateRenderTargetView1 CreateQuery1 GetImmediateContext3 CreateDeferredContext3
WriteToSubresource ReadFromSubresource RegisterDeviceRemovedEvent UnregisterDeviceRemoved OpenSharedFence CreateFence
""".split()
CONTEXT = """
QueryInterface AddRef Release GetDevice GetPrivateData SetPrivateData SetPrivateDataInterface VSSetConstantBuffers PSSetShaderResources PSSetShader
PSSetSamplers VSSetShader DrawIndexed Draw Map Unmap PSSetConstantBuffers IASetInputLayout IASetVertexBuffers IASetIndexBuffer DrawIndexedInstanced
DrawInstanced GSSetConstantBuffers GSSetShader IASetPrimitiveTopology VSSetShaderResources VSSetSamplers Begin End GetData SetPredication
GSSetShaderResources GSSetSamplers OMSetRenderTargets OMSetRenderTargetsAndUnorderedAccessViews OMSetBlendState OMSetDepthStencilState SOSetTargets
DrawAuto DrawIndexedInstancedIndirect DrawInstancedIndirect Dispatch DispatchIndirect RSSetState RSSetViewports RSSetScissorRects
CopySubresourceRegion CopyResource UpdateSubresource CopyStructureCount ClearRenderTargetView ClearUnorderedAccessViewUint
ClearUnorderedAccessViewFloat ClearDepthStencilView GenerateMips SetResourceMinLOD GetResourceMinLOD ResolveSubresource ExecuteCommandList
HSSetShaderResources HSSetShader HSSetSamplers HSSetConstantBuffers DSSetShaderResources DSSetShader DSSetSamplers DSSetConstantBuffers
CSSetShaderResources CSSetUnorderedAccessViews CSSetShader CSSetSamplers CSSetConstantBuffers VSGetConstantBuffers PSGetShaderResources PSGetShader
PSGetSamplers VSGetShader PSGetConstantBuffers IAGetInputLayout IAGetVertexBuffers IAGetIndexBuffer GSGetConstantBuffers GSGetShader
IAGetPrimitiveTopology VSGetShaderResources VSGetSamplers GetPredication GSGetShaderResources GSGetSamplers OMGetRenderTargets
OMGetRenderTargetsAndUnorderedAccessViews OMGetBlendState OMGetDepthStencilState SOGetTargets RSGetState RSGetViewports RSGetScissorRects
HSGetShaderResources HSGetShader HSGetSamplers HSGetConstantBuffers DSGetShaderResources DSGetShader DSGetSamplers DSGetConstantBuffers
CSGetShaderResources CSGetUnorderedAccessViews CSGetShader CSGetSamplers CSGetConstantBuffers ClearState Flush GetType GetContextFlags
FinishCommandList CopySubresourceRegion1 UpdateSubresource1 DiscardResource DiscardView VSSetConstantBuffers1 HSSetConstantBuffers1
DSSetConstantBuffers1 GSSetConstantBuffers1 PSSetConstantBuffers1 CSSetConstantBuffers1 VSGetConstantBuffers1 HSGetConstantBuffers1
DSGetConstantBuffers1 GSGetConstantBuffers1 PSGetConstantBuffers1 CSGetConstantBuffers1 SwapDeviceContextState ClearView DiscardView1
UpdateTileMappings CopyTileMappings CopyTiles UpdateTiles ResizeTilePool TiledResourceBarrier IsAnnotationEnabled SetMarkerInt BeginEventInt EndEvent
Flush1 SetHardwareProtectionState GetHardwareProtectionState Signal Wait
""".split()
SLOTS = {(kind, name): slot for kind, names in (("device", DEVICE), ("context", CONTEXT))
         for slot, name in enumerate(names)}
EDF = "EDF.dll"
PLUGIN = "EDF6VehicleCrew.dll"
START, END = 0x113B000, 0x1140000
FILE_NAME = re.compile(r"calls-([0-9a-f]{16})-([0-9]{2,3})\.json")
LIMIT = 8 * 1024 * 1024
LOSSES = ("vptrLost", "lostThreads", "lostRows", "unresolvedFrames", "missedSegments",
          "droppedRows", "droppedCalls")


def require(condition, field_name):
    if not condition:
        raise ValueError(f"无效字段 {field_name}")


def number(value, name, low=0, high=2**64 - 1):
    require(type(value) is int and low <= value <= high, name)


def string(value, name):
    require(isinstance(value, str) and value and value.isprintable(), name)


def array(value, name, size=None):
    require(isinstance(value, list) and (size is None or len(value) == size), name)
    return value


def check_method(kind, method, name):
    require(isinstance(kind, str) and isinstance(method, str) and (kind, method) in SLOTS, name)


def validate(data, match):
    require(isinstance(data, dict), "JSON")
    number(data["format"], "format", 1, 1)
    require(data["edf"] == "678CCB46", "edf")
    for key in ("plugin", "build"):
        string(data[key], key)
    require(data["session"] == match[1], "session")
    number(data["segment"], "segment", int(match[2]), int(match[2]))
    require(data["phase"] in ("mission", "boot", "menu"), "phase")
    for key in ("mission", "content"):
        if data["phase"] == "mission":
            number(data[key], key, -1)
        else:
            number(data[key], key, -1, -1)
    require(type(data["final"]) is bool, "final")
    seconds = data["seconds"]
    require(type(seconds) in (int, float) and 0 <= seconds and math.isfinite(seconds), "seconds")
    for key in ("frames", "sampleInterval", "tscHz", "emptyTicks"):
        number(data[key], key)
    # No present was seen yet, or its thread found no free table.
    number(data["presentThread"], "presentThread", -1)
    number(data["mode"], "mode", 1, 2)
    timing = data["mode"] == 2
    require(data["tscHz"] > 0 if timing else data["tscHz"] == data["emptyTicks"] == 0, "tscHz/emptyTicks")
    health = data["health"]
    require(isinstance(health, dict) and type(health["presentHook"]) is bool, "health.presentHook")
    for key in ("deviceVersion", "contextVersion", *LOSSES):
        number(health[key], f"health.{key}")
    for item in array(health["lost"], "health.lost"):
        kind, method, count = array(item, "health.lost", 3)
        check_method(kind, method, "health.lost")
        number(count, "health.lost")
    modules = array(data["modules"], "modules")
    for item in modules:
        name, stamp = array(item, "modules", 2)
        string(name, "module")
        require(not re.search(r"[/\\:]", name) and name not in (".", ".."), "module")
        require(isinstance(stamp, str) and re.fullmatch(r"[0-9A-F]{8}", stamp), "TimeDateStamp")
        if name.casefold() == EDF.casefold():
            require(stamp == data["edf"], "EDF.dll TimeDateStamp")
    rows = array(data["rows"], "rows")
    require(len(rows) <= 16384, "rows")
    for i, row in enumerate(rows):
        key = f"rows[{i}]"
        array(row, key, 11)
        check_method(row[1], row[2], key)
        for col in (0, 7, 8, 9, 10):
            number(row[col], f"{key}[{col}]")
        number(row[3], key + ".site", -1, len(modules) - 1)
        number(row[5], key + ".caller", -3, len(modules) - 1)
        for col in (3, 5):
            # PE RVAs are 32-bit. Anonymous allocations use a pointer-sized offset.
            limit = 0xFFFFFFFF if row[col] >= 0 else (2**64 - 1 if row[col] == -1 else 0)
            number(row[col + 1], f"{key}[{col + 1}]", 0, limit)
        require(timing or not any(row[8:]), key + ".timing")


def unique_fields(pairs):
    result = dict(pairs)
    require(len(result) == len(pairs), "重复 JSON 键")
    return result


def read_segment(stream, name, source):
    try:
        raw = stream.read(LIMIT + 1)
        require(len(raw) <= LIMIT, "文件超过 8 MiB")
        data = json.loads(raw.decode("utf-8"), object_pairs_hook=unique_fields)
        validate(data, FILE_NAME.fullmatch(name))
        return data, hashlib.sha256(raw).digest(), source
    except (KeyError, ValueError, OverflowError, RecursionError) as exc:
        raise ValueError(f"{source}：{exc}") from exc


def files(path):
    if path.is_dir():
        for member in sorted(path.rglob("calls-*.json")):
            if FILE_NAME.fullmatch(member.name) and member.is_file():
                yield from files(member)
    elif path.suffix.lower() == ".zip":
        total = 0
        with zipfile.ZipFile(path) as archive:
            for item in archive.infolist():
                parts = item.filename.replace("\\", "/").split("/")
                name = parts[-1]
                if not FILE_NAME.fullmatch(name) or any(p in ("", "..") or ":" in p for p in parts):
                    continue
                total += item.file_size
                if item.file_size > LIMIT or total > 8 * LIMIT:
                    raise ValueError(f"{name}：ZIP 成员超过 8 MiB 或累计超过 64 MiB")
                with archive.open(item) as stream:
                    yield read_segment(stream, name, f"{path}!{item.filename}")
    else:
        require(FILE_NAME.fullmatch(path.name), "文件名")
        with path.open("rb") as stream:
            yield read_segment(stream, path.name, str(path))


def segments(paths):
    selected = {}
    origins = {}
    for path in paths:
        try:
            for data, digest, source in files(path):
                key = data["session"], data["segment"]
                if key in origins:
                    previous, first = origins[key]
                    if digest != previous:
                        raise ValueError(f"分段冲突 {key[0]}-{key[1]:02d}：{first} 与 {source}")
                    continue
                origins[key] = digest, source
                selected[key] = data
        except (OSError, ValueError, zipfile.BadZipFile, RuntimeError, zlib.error, EOFError) as exc:
            raise ValueError(f"{path}：{exc}") from exc
    if not selected:
        raise ValueError("未找到记录文件")
    last = {}
    for session, segment in selected:
        last[session] = max(segment, last.get(session, 0))
    for (session, segment), data in selected.items():
        # The last segment of a session is an interim write when the game exits. It holds whole frames, just fewer.
        data["cut"] = not data["final"] and segment < last[session]
    return list(selected.values())


def chosen(data, args):
    return [d for d in data if (args.phase == "all" or args.phase == d["phase"])
            and (args.mission is None or args.mission == d["mission"])]


def session_gaps(data):
    """What the session's files leave open, whatever the filters keep."""
    reasons = set()
    present = defaultdict(set)
    for segment in data:
        present[segment["session"]].add(segment["segment"])
        # The context is usually created at boot, but hides calls in every later segment.
        if any(row[2].startswith("CreateDeferredContext") and row[7] for row in segment["rows"]):
            reasons.add("创建过延迟上下文，其调用没有记录")
    for numbers in present.values():
        missing = sorted(set(range(1, max(numbers) + 1)) - numbers)
        if missing:
            reasons.add("缺少段 " + ", ".join(map(str, missing)))
    return reasons


MEMORY_CALL = re.compile(r"qword ptr \[(?:r(?:[abcd]x|[sb]p|[sd]i|[89]|1[0-5]))(?: \+ (0x[\da-f]+|\d+))?\]")
DIRECT_CALL = re.compile(r"0x[0-9a-f]+")


def displacement(operand):
    match = MEMORY_CALL.fullmatch(operand)
    return int(match[1] or "0", 0) if match else None


def wrapper(rva):
    return START <= rva < END


def table(root, name, required):
    path = root / "function-index" / name
    with path.open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream, delimiter="\t")
        require(required.issubset(reader.fieldnames or ()), str(path))
        for row in reader:
            if row.get("module", EDF) == EDF:
                yield row


def addr(value):
    return f"0x{value:X}" if isinstance(value, int) else value


@dataclass(frozen=True)
class Origin:
    module: str
    function: int | str
    wrapper: int | str | None = None
    via: int | str | None = None
    flag: str = ""
    outer: int | None = None  # the wrapper the caller entered, when another one made the call
    hidden: frozenset = frozenset()  # functions that may lie between them and left no address

    def roles(self):
        return self.function, self.wrapper, self.via, self.outer


class Index:
    def __init__(self, root, db):
        self.db = db
        db.execute("SELECT module, rva, bytes, mnemonic, operands FROM instruction LIMIT 0")
        self.ranges = sorted((int(row["begin_rva"], 16), int(row["end_rva"], 16), int(row["owner_rva"], 16))
                             for row in table(root, "unwind-ranges.tsv", {"module", "begin_rva", "end_rva", "owner_rva"})
                             if row["owner_rva"])
        self.begins = [item[0] for item in self.ranges]
        self.labels = {int(row["rva"], 16): row["label"]
                       for row in table(root, "functions.tsv", {"rva", "label"})}
        require(self.ranges and self.labels, "EDF.dll 索引为空")
        self.owned = defaultdict(list)
        for begin, end, owner in self.ranges:
            self.owned[owner].append((begin, end))
        self.before = lru_cache(maxsize=65536)(self.before)
        self.exits = lru_cache(maxsize=65536)(self.exits)
        self.chain = lru_cache(maxsize=65536)(self.chain)

    def owner(self, ret):
        pos = bisect_right(self.begins, ret - 1) - 1
        if pos >= 0 and ret <= self.ranges[pos][1]:
            return self.ranges[pos][2]
        return "?" + addr(ret)

    def before(self, ret):
        row = self.db.execute("""
            SELECT mnemonic, operands FROM instruction WHERE module=? AND rva>=? AND rva<?
            AND rva+length(bytes)=? ORDER BY rva DESC LIMIT 1
        """, (EDF, ret - 8, ret, ret)).fetchone()
        return row[1].lower() if row and row[0].lower() == "call" else ""

    def exits(self, function):
        """Functions entered without leaving a recorded address, and displacements of indirect tail jumps."""
        parts = self.owned.get(function)
        if not parts:
            # Frameless thunks have no unwind range.
            pos = bisect_right(self.begins, function)
            parts = [(function, self.begins[pos] if pos < len(self.begins) else function + 0x1000)]
        direct, indirect = set(), set()
        for begin, end in parts:
            for mnemonic, operands in self.db.execute("""
                SELECT mnemonic, operands FROM instruction WHERE module=? AND rva>=? AND rva<? ORDER BY rva
            """, (EDF, begin, end)):
                operands = operands.lower()
                jump = mnemonic.startswith("j")
                # The recorder skips return addresses inside the wrappers, so their calls count too.
                if (jump or mnemonic == "call" and wrapper(function)) and DIRECT_CALL.fullmatch(operands):
                    target = int(operands, 16)
                    if not any(low <= target < high for low, high in parts):
                        direct.add(target)
                elif mnemonic == "jmp" and displacement(operands) is not None:
                    indirect.add(displacement(operands))
                if function not in self.owned and mnemonic in ("jmp", "ret", "int3"):
                    break
        return direct, indirect

    def chain(self, first, last, slot):
        """Other functions on the ways from first to the wrapper last, or to a D3D tail jump. None: no way."""
        edges, pending = {}, [first]
        while pending:
            function = pending.pop()
            if function not in edges:
                edges[function] = self.exits(function)[0]
                pending.extend(edges[function])
        found = {f for f in edges if (f == last if last is not None else 8 * slot in self.exits(f)[1])}
        if not found:
            return None
        while True:
            more = {f for f in edges if f not in found and edges[f] & found}
            if not more:
                return frozenset(found - {first, last})
            found |= more

    def attribute(self, site, caller_module, caller, slot):
        enclosure = None
        ret = site
        if wrapper(site):
            enclosure = self.owner(site)
            if caller_module in (-3, -2):
                return Origin(EDF, enclosure, enclosure, flag="unresolved")
            if caller_module != EDF:
                return Origin(caller_module, caller, enclosure)
            if wrapper(caller):
                # The recorder gave up inside the wrappers: the real caller is unknown.
                return Origin(EDF, enclosure, enclosure, flag="unresolved")
            ret = caller
        owner = self.owner(ret)
        operand = self.before(ret)
        if DIRECT_CALL.fullmatch(operand):
            target = int(operand, 16)
            hidden = self.chain(target, enclosure, slot)
            flag = "indirect" if hidden is None else ""
            hidden = hidden or frozenset()
            if not wrapper(target):
                return Origin(EDF, target, enclosure, owner, flag, hidden=hidden)
            if enclosure is None or enclosure == target:
                return Origin(EDF, owner, target, flag=flag, hidden=hidden)
            return Origin(EDF, owner, enclosure, flag=flag, outer=target, hidden=hidden)
        if enclosure is None and displacement(operand) == 8 * slot:
            return Origin(EDF, owner)
        return Origin(EDF, owner, enclosure, flag="indirect")

    def selfcheck(self):
        count = 0
        missing = []
        for ret, operand in self.db.execute("""
            SELECT rva+length(bytes), operands FROM instruction
            WHERE module=? AND rva>=? AND rva<? AND mnemonic='call'
        """, (EDF, START, END)):
            if displacement(operand.lower()) is not None:
                count += 1
                if not isinstance(self.owner(ret), int):
                    missing.append(addr(ret))
        print(f"薄封装区调用 {count} / 119，找到 owner {count - len(missing)} / {count}")
        if missing:
            print("缺失 owner " + ", ".join(missing))
        return int(count != 119 or bool(missing))


class Symbols:
    def __init__(self, path):
        self.starts = []
        self.names = {}
        if path is None:
            return
        base = None
        with path.open(encoding="utf-8", errors="replace") as stream:
            for line in stream:
                header = re.search(r"Preferred load address is\s+([0-9a-fA-F]+)", line)
                if header:
                    base = int(header[1], 16)
                symbol = re.match(r"\s*[\da-fA-F]+:[\da-fA-F]+\s+(\S+)\s+([\da-fA-F]+)\s+f\b", line)
                if symbol and base is not None:
                    self.names[int(symbol[2], 16) - base] = symbol[1]
        require(self.names, f"{path} 缺少 MSVC 函数符号")
        self.starts = sorted(self.names)

    def external(self, module, ret):
        if module != PLUGIN:
            return module
        pos = bisect_right(self.starts, ret - 1) - 1
        return self.names[self.starts[pos]] if pos >= 0 else f"{PLUGIN}+{addr(ret)}"


def module_name(modules, i):
    if i < 0:
        return "anonymous" if i == -1 else i
    name = modules[i][0]
    return {EDF.casefold(): EDF, PLUGIN.casefold(): PLUGIN}.get(name.casefold(), name)


def origin(index, symbols, modules, row):
    site_module = module_name(modules, row[3])
    if site_module == EDF:
        result = index.attribute(row[4], module_name(modules, row[5]), row[6], SLOTS[row[1], row[2]])
        if result.module == EDF:
            return result
        return Origin(result.module, symbols.external(result.module, row[6]), result.wrapper)
    return Origin(site_module, symbols.external(site_module, row[4]))


@dataclass
class Stats:
    count: int = 0
    samples: int = 0
    ms: float = 0.0
    threads: set = field(default_factory=set)
    methods: Counter = field(default_factory=Counter)
    marks: set = field(default_factory=set)

    def add(self, row, hz):
        thread, kind, method, _, _, _, _, count, samples, ticks, _ = row
        self.count += count
        self.samples += samples
        self.threads.add(thread)
        self.methods[f"{kind}.{method}"] += count
        if samples:
            self.ms += ticks / samples * count * 1000 / hz
        elif count:
            self.marks.add("无样本")

    def time(self, frames):
        if not self.samples or not frames:
            return "—"
        return f"{self.ms / frames:.6f}" + ("~" if self.samples < 30 else "")

    def flags(self):
        marks = self.marks.copy()
        if "无样本" in marks and self.samples:
            marks.remove("无样本")
            marks.add("部分行无样本")
        return ", ".join(sorted(marks))


def surface_methods():
    with Path(__file__).with_name("d3d_surface.txt").open(encoding="utf-8") as stream:
        entries = (line.partition("#")[0].split() for line in stream)
        return {tuple(entry) for entry in entries if entry}


UNKNOWN_MODULE = "未知模块"


class Summary:
    def __init__(self, data, index, symbols, *, comparing=False):
        self.files = 0
        self.frames = sum(d["frames"] for d in data)
        self.versions = sorted({f'{d["plugin"]} ({d["build"]})' for d in data})
        self.modes = {d["mode"] for d in data}
        self.tasks = Counter()
        self.phases = sorted({d["phase"] for d in data})
        self.problems = set()
        self.lost = set()
        self.idle = 0
        self.uncertain = set()
        self.modules = defaultdict(Stats)
        self.functions = defaultdict(Stats)
        self.roles = defaultdict(Counter)
        self.task_roles = defaultdict(Counter)
        self.hidden = set()
        self.foreign = set()
        self.outside = defaultdict(set)
        self.deferred = 0
        surface = surface_methods()
        # other-N is assigned in load order and has meaning only within one session.
        group_unknown = comparing or len({d["session"] for d in data}) > 1
        for segment in data:
            modules = segment["modules"]
            if group_unknown:
                modules = [(UNKNOWN_MODULE if re.fullmatch(r"other-[0-9]+\.dll", name, re.I) else name, stamp)
                           for name, stamp in modules]
            if segment["health"]["presentHook"] and not segment["frames"]:
                # Loading cut short by the exit: no frame to average over, but a call there is still a call.
                self.idle += 1
                for row in segment["rows"]:
                    for role in set(origin(index, symbols, modules, row).roles()):
                        if isinstance(role, int):
                            self.roles[role][f"{row[1]}.{row[2]}"] += row[7]
                continue
            self.files += 1
            self.health(segment)
            task = None
            if segment["phase"] == "mission":
                task = segment["content"], segment["mission"]
                self.tasks[task] += segment["frames"]
            for row in segment["rows"]:
                if not row[7]:
                    continue
                who = origin(index, symbols, modules, row)
                method = f"{row[1]}.{row[2]}"
                for role in set(who.roles()):
                    if isinstance(role, int):
                        self.roles[role][method] += row[7]
                        self.task_roles[task][role] += row[7]
                    elif who.module == EDF and isinstance(role, str) and role.startswith("?"):
                        self.uncertain.add("未知 owner")
                if who.flag:
                    self.uncertain.add(who.flag)
                self.hidden |= who.hidden
                if who.module != EDF:
                    self.foreign.add((who.wrapper, SLOTS[row[1], row[2]]))
                if who.module in ("anonymous", UNKNOWN_MODULE):
                    self.uncertain.add(UNKNOWN_MODULE)
                key = who.module, who.function
                stats = self.functions[key]
                stats.add(row, segment["tscHz"])
                self.modules[who.module].add(row, segment["tscHz"])
                if who.flag:
                    stats.marks.add(who.flag)
                if who.wrapper is not None:
                    stats.marks.add(f"封装={addr(who.wrapper)}")
                if who.outer is not None:
                    stats.marks.add(f"外层封装={addr(who.outer)}")
                if who.via is not None:
                    stats.marks.add(f"via={addr(who.via)}")
                if who.module in (EDF, PLUGIN) and (row[1], row[2]) not in surface:
                    self.outside[method].add(key)
                if row[2].startswith("CreateDeferredContext"):
                    self.deferred += row[7]

    def health(self, segment):
        health = segment["health"]
        if segment["cut"]:
            self.problems.add("final=false")
        if not health["presentHook"]:
            self.problems.add("presentHook=false")
        for name in LOSSES:
            if health[name]:
                self.problems.add(f"{name}={health[name]}")
        for kind, method, count in health["lost"]:
            if count:
                self.lost.add(f"{kind}.{method}")
                self.problems.add(f"lost {kind}.{method}={count}")

    def header(self, prefix, show_time):
        if not self.files:
            print(f"{prefix}没有符合筛选条件的记录")
            return
        missions = ", ".join(f"{content}/{mission} ({frames} 帧)"
                             for (content, mission), frames in sorted(self.tasks.items()))
        idle = f" (另有 {self.idle} 段 0 帧，不计入)" if self.idle else ""
        print(f"**{prefix}文件 {self.files}**{idle} · 插件 {escape(', '.join(self.versions))} · "
              f"阶段 {', '.join(self.phases)} · 任务 (content/mission) {missions or '—'} · "
              f"{self.frames} 帧 · 模式 {', '.join(map(str, sorted(self.modes)))} · "
              f"健康 {'不完整' if self.problems else '完整'}\n")
        print("### " + prefix + "按模块汇总")
        columns = ["模块", "次数/帧"]
        if show_time:
            columns.extend(["估算 ms/帧", "标记"])
        rows = []
        for module, stats in sorted(self.modules.items(), key=lambda pair: -pair[1].count):
            row = [module, rate(stats.count, self.frames)]
            if show_time:
                row.extend([stats.time(self.frames), stats.flags()])
            rows.append(row)
        markdown(columns, rows)

    def notes(self, index, prefix=""):
        print("### " + prefix + "表外方法")
        for method, keys in sorted(self.outside.items()):
            names = [f"{rva} {label}".strip() for rva, label in (describe(index, key) for key in keys)]
            print(f"- {method} — {escape(', '.join(sorted(names)))}")
        if not self.outside:
            print("无")
        if self.deferred:
            print(f"\n**警告** CreateDeferredContext* 共 {self.deferred} 次，延迟上下文上的调用没有记录。")
        print()


def escape(value):
    return str(value).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("|", r"\|")


def markdown(columns, rows):
    print("\n| " + " | ".join(columns) + " |")
    print("|" + "---|" * len(columns))
    for row in rows:
        print("| " + " | ".join(map(escape, row)) + " |")
    print()


def output(path, columns, rows, top):
    markdown(columns, rows[:top])
    if path:
        with path.open("w", encoding="utf-8-sig", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(columns)
            for row in rows:
                # Module names may otherwise be interpreted as spreadsheet formulas.
                writer.writerow(["'" + v if isinstance(v, str) and v.startswith(("=", "+", "-", "@")) and
                                 not re.fullmatch(r"-\d+\.\d+", v) else v for v in row])


def rate(count, frames):
    return f"{count / frames:.6f}" if frames else "—"


def describe(index, key):
    module, function = key
    if module == EDF:
        return addr(function), index.labels.get(function, "")
    return "", function


def ranking(args, groups, comparable=True):
    keys = {key for group in groups for key in group.functions if args.module in ("all", key[0])}
    timed = comparable and args.by == "time" and any(
        stats.samples for group in groups for key, stats in group.functions.items() if key in keys)
    reason = ""
    if not comparable:
        reason = "（模式不同，只比较次数）"
    elif not timed and args.by == "time":
        reason = "（无样本，自动按次数排序）"
    print(f"### 函数表 · 按 {'time' if timed else 'count'} 排序{reason} · {args.module}")

    def weight(key):
        return max((s.ms if timed else s.count) / (group.frames or 1)
                   for group in groups if (s := group.functions.get(key)))

    return sorted(keys, key=lambda k: (-weight(k), k[0], addr(k[1]))), timed


def report(args, index, group):
    keys, timed = ranking(args, [group])
    total = sum(group.functions[k].ms if timed else group.functions[k].count for k in keys)
    rows = []
    for rank, key in enumerate(keys, 1):
        stats = group.functions[key]
        share = (stats.ms if timed else stats.count) / total if total else 0
        threads = ", ".join(map(str, sorted(stats.threads)))
        methods = ", ".join(f"{m} {n}" for m, n in stats.methods.most_common(5))
        rows.append([rank, *describe(index, key), rate(stats.count, group.frames), stats.time(group.frames),
                     stats.samples, f"{share:.2%}", threads, methods, stats.flags()])
    output(args.csv, ["名次", "RVA", "名字", "次数/帧", "估算 ms/帧", "样本数", "占比", "线程",
                      "方法明细 (前 5)", "标记"], rows, args.top)


def compare(args, index, a, b, comparable):
    keys, _ = ranking(args, [a, b], comparable)
    columns = ["RVA", "名字", "A 次数/帧", "B 次数/帧", "Δ 次数/帧"]
    timing = comparable and a.modes == {2}
    if timing:
        columns.extend(["A ms/帧", "B ms/帧", "Δ ms/帧"])
    rows = []
    only = {"只在 A": [], "只在 B": []}
    for key in keys:
        left, right = a.functions.get(key, Stats()), b.functions.get(key, Stats())
        name = describe(index, key)
        matched = key[0] != UNKNOWN_MODULE
        delta = right.count / b.frames - left.count / a.frames if matched and a.frames and b.frames else None
        row = [*name, rate(left.count, a.frames), rate(right.count, b.frames),
               f"{delta:.6f}" if delta is not None else "—"]
        if timing:
            diff = "—"
            if delta is not None and left.samples and right.samples:
                diff = f"{right.ms / b.frames - left.ms / a.frames:.6f}"
                if min(left.samples, right.samples) < 30:
                    diff += "~"
            row.extend([left.time(a.frames), right.time(b.frames), diff])
        side = "只在 A" if not right.count else "只在 B" if not left.count else ""
        if not matched:
            side = "按会话匿名，无法匹配"
        elif side:
            only[side].append(" ".join(name).strip())
        rows.append([*row, side, left.flags(), right.flags()])
    output(args.csv, columns + ["范围", "A 标记", "B 标记"], rows, args.top)
    for side, names in only.items():
        print(f"**{side}** {escape(', '.join(names)) or '无'}\n")


def zero(targets, index, a, b, gaps):
    reasons = []
    for name, group, gap in zip("AB", (a, b), gaps):
        # Unrecorded calls keep their method, so each function answers for its own below.
        problems = sorted({p for p in group.problems if not p.startswith("lost")} | gap)
        if problems:
            reasons.append(f"{name} 不完整 " + ", ".join(problems))
    if b.uncertain:
        reasons.append("B 有 " + ", ".join(sorted(b.uncertain)) + " 行可能掩盖调用")
    if b.frames and not b.functions:
        reasons.append("B 没有任何调用")
    common = {task for task in a.tasks.keys() & b.tasks.keys() if min(task) >= 0}
    # A function that only ran in A's other missions proves nothing about B.
    enough = {task for task in common if b.tasks[task] >= 600}
    if not common:
        reasons.append("任务不重合")
    elif not enough:
        reasons.append("B 同一重合任务不足 600 帧")
    status = 0
    for target in targets:
        before = sum(a.task_roles[task][target] for task in enough)
        after = b.roles[target]
        if after:
            methods = ", ".join(f"{method} {n}" for method, n in after.most_common())
            print(f"仍有调用 {addr(target)} A={sum(a.roles[target].values())} B={sum(after.values())} {methods}")
            status = max(status, 1)
            continue
        why = list(reasons)
        # What A failed to record may be a method of this function that nobody saw.
        unseen = b.lost & (a.lost | a.roles[target].keys())
        if unseen:
            why.append("B 丢过 " + ", ".join(sorted(unseen)))
        if not before:
            why.append("A 的同一任务中次数为 0")
        if target in b.hidden or any(index.chain(target, *call) is not None for call in b.foreign):
            why.append("B 有调用可能经过该函数而没留下地址")
        if why:
            print(f"无法判断 {addr(target)} " + "；".join(why))
            status = 2
        else:
            print(f"ZERO {addr(target)} A={before} B=0")
    return status


def run(args, index):
    symbols = Symbols(getattr(args, "map", None))
    if args.command == "zero":
        values = args.function.split(",")
        require(all(re.fullmatch(r"0[xX][0-9a-fA-F]{1,8}", v) for v in values), "--function")
        data = [segments(paths) for paths in (args.a, args.b)]
        a, b = (Summary(chosen(d, args), index, symbols) for d in data)
        return zero([int(v, 16) for v in values], index, a, b, [session_gaps(d) for d in data])

    require(args.top > 0, "--top")
    inputs = [("", args.files)] if args.command == "report" else [("A ", args.a), ("B ", args.b)]
    groups = [(prefix, Summary(chosen(segments(paths), args), index, symbols, comparing=args.command == "compare"))
              for prefix, paths in inputs]
    comparable = len(groups) == 1 or (groups[0][1].modes == groups[1][1].modes and len(groups[0][1].modes) == 1)
    problems = [prefix + problem for prefix, group in groups for problem in sorted(group.problems)]
    if problems:
        print("不完整：" + "，".join(problems) + "\n")
    for prefix, group in groups:
        group.header(prefix, comparable)
    if args.command == "report":
        report(args, index, groups[0][1])
    else:
        compare(args, index, groups[0][1], groups[1][1], comparable)
        print("差值按 B − A 计算。\n")
    if comparable:
        print("估算耗时未扣除 emptyTicks，包含被调用内部的全部时间。~ 表示样本少于 30，"
              "无样本的行只计次数。\n")
    for prefix, group in groups:
        group.notes(index, prefix)
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for command in ("report", "compare", "zero", "selfcheck"):
        sub = commands.add_parser(command)
        sub.add_argument("--index", type=Path,
                         default=os.environ.get("EDF6_VANILLA_CODE") or "D:/APP/edf6-all-forces/vanilla-code")
        if command == "selfcheck":
            continue
        if command == "report":
            sub.add_argument("files", nargs="+", type=Path)
        else:
            for key in ("--a", "--b"):
                sub.add_argument(key, nargs="+", required=True, type=Path)
        sub.add_argument("--phase", choices=("mission", "menu", "boot", "all"), default="mission")
        sub.add_argument("--mission", type=int)
        if command == "zero":
            sub.add_argument("--function", required=True)
        else:
            sub.add_argument("--module", choices=(EDF, "all"), default=EDF)
            sub.add_argument("--by", choices=("time", "count"), default="time")
            sub.add_argument("--top", type=int, default=60)
            sub.add_argument("--map", type=Path)
            sub.add_argument("--csv", type=Path)
    args = parser.parse_args(argv)
    try:
        uri = (args.index / "vanilla.sqlite").resolve().as_uri() + "?mode=ro"
        with closing(sqlite3.connect(uri, uri=True)) as db:
            index = Index(args.index, db)
            if args.command == "selfcheck":
                return index.selfcheck()
            return run(args, index)
    except (ValueError, OSError, sqlite3.Error, csv.Error, OverflowError) as exc:
        print(f"错误（索引 {args.index}） {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    sys.exit(main())
