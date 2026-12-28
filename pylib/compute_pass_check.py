"""Audit GPUFX compute activation. The log records first uses, not dispatch totals."""
from __future__ import annotations

import math
import re

_STAGES = ("slots", "air", "advance", "view")
# Minimum increment in the cumulative byte count for a nonempty comparison.
# The view minimum includes 1024 cover/key rows, histogram, misc and args.
_MIN_BYTES = (80, 16384 * 48, 80, 1024 * 12 + 512 + 8 + 16)
_ROW = re.compile(r"\bGPUFX COMPUTE12\b(.*)$")
_FAILED = re.compile(r"fallback=([A-Za-z0-9 _./-]+) hr=([0-9A-F]{8}) mismatches=([0-9]+) first=([0-9]+)")
_U32, _U64 = (1 << 32) - 1, (1 << 64) - 1


def _number(s, maximum=_U32):
    if not re.fullmatch(r"0|[1-9][0-9]{0,19}", s) or int(s) > maximum:
        raise ValueError("invalid unsigned count")
    return int(s)


def _parse(body, keys):
    fields = {}
    for token in body.split():
        key, eq, value = token.partition("=")
        if not eq or not value or key not in keys or key in fields or "=" in value:
            raise ValueError("unknown, duplicate or malformed field")
        fields[key] = value
    if len(fields) != len(keys):
        raise ValueError("missing field")
    return fields


def review(text: str, mode: str) -> dict:
    """Require a matching device and same-epoch approval for every activation.

    Byte and proof-read counters are cumulative on one device. Unlogged
    comparisons can increase them. Never sum the snapshots or infer that a
    first-use record represents one dispatch, one frame or all four stages.
    """
    problems, devices, fallbacks, restored = [], [], [], []
    stages, differences = {}, []
    current = None
    seen, live = set(), set()
    epoch = reads = total = mismatches = 0

    def fail(message):
        if len(problems) < 24:
            problems.append(message)

    if mode not in ("native", "proof"):
        fail("expected native or proof mode")
    for line_no, line in enumerate(text.splitlines(), 1):
        match = _ROW.search(line)
        if not match:
            continue
        body = match[1].strip()
        try:
            if body.startswith("diff "):
                f = _parse(body[5:], ("stage", "epoch", "key", "kernel", "region", "bytes", "first",
                                      "offset", "value11", "value12", "changedBytes", "changedWords",
                                      "nonfinite", "maxAbs", "maxAt", "maxUnits", "max11", "max12"))
                item = dict(line=line_no, device=len(devices), kernel=f["kernel"], region=f["region"])
                for name in ("stage", "epoch", "key", "bytes", "first", "offset", "changedBytes",
                             "changedWords", "nonfinite", "maxAt", "maxUnits"):
                    item[name] = _number(f[name])
                for name in ("value11", "value12", "max11", "max12"):
                    if not re.fullmatch("[0-9A-F]{8}", f[name]):
                        raise ValueError("invalid difference word")
                    item[name] = f[name]
                if not re.fullmatch(r"[0-9]+(?:\.[0-9]+)?(?:e[+-]?[0-9]+)?", f["maxAbs"]):
                    raise ValueError("invalid maximum difference")
                item["maxAbs"] = float(f["maxAbs"])
                if (not current or item["stage"] > 4 or item["key"] >= 8192 or
                        not 0 < item["changedWords"] <= item["changedBytes"] <= item["bytes"] or
                        item["changedBytes"] > 4*item["changedWords"] or item["maxAt"] % 4 or
                        item["nonfinite"] > item["changedWords"] or not math.isfinite(item["maxAbs"]) or
                        item["value11"] == item["value12"]):
                    raise ValueError("inconsistent stage difference")
                differences.append(item)
                raise ValueError(f"byte mismatch in {f['kernel']} {f['region']}")
            if body.startswith("fallback="):
                item = {"line": line_no, "device": len(devices)}
                fallbacks.append(item)
                found = _FAILED.fullmatch(body)
                if not found or not found[1].strip():
                    raise ValueError("malformed compute fallback")
                count = _number(found[3])
                item.update(reason=found[1], hr=found[2], mismatches=count, first=_number(found[4], _U64))
                mismatches = max(mismatches, count)
                raise ValueError("reference fallback " + found[1])

            if body.startswith("mode="):
                f = _parse(body, ("mode", "shaders", "shared"))
                if f["mode"] != mode or f["shaders"] != "14" or f["shared"] != "1":
                    raise ValueError("incomplete or wrong-mode compute device")
                if current and not current["proofs"]:
                    raise ValueError("repeated initialization without a comparison")
                current = dict(line=line_no, proofs=0, publications=0, bytes=0, proofReads=0, epoch=0)
                devices.append(current)
                seen, live = set(), set()
                epoch = reads = total = 0
                continue

            if not current:
                raise ValueError("compute event before device initialization")
            event, _, fields = body.partition(" ")
            if event not in ("verified", "native", "restored"):
                raise ValueError("unknown compute event")
            if event == "restored":
                f = _parse(fields, ("epoch", "domains", "bytes"))
                domains = _number(f["domains"], 2)
                n = _number(f["epoch"])
                value = _number(f["bytes"], _U64)
                if n != epoch + 1 or value < total + 65536*80 + domains*16384*16 or value % 8:
                    raise ValueError("inconsistent recovery generation or round-trip bytes")
                epoch, total = n, value
                reads += 1 + int(domains > 0)
                seen, live = set(), set()
                restored.append(dict(line=line_no, device=len(devices), epoch=n, domains=domains, bytes=value))
                current.update(bytes=total, epoch=epoch)
                continue

            required = ["stage", "epoch", "bytes" if event == "verified" else "proofReads"]
            if event == "native" and "joined=" in fields:
                required.append("joined")
            f = _parse(fields, required)
            index = _number(f["stage"], len(_STAGES)-1)
            stage = _STAGES[index]
            n = _number(f["epoch"])
            if not n or n < epoch or n > epoch + 1:
                raise ValueError("invalid compute epoch")
            if n != epoch:
                if event != "verified" or (epoch and index != 0):
                    raise ValueError("new epoch without clear or restoration")
                seen, live = set(), set()
                epoch = n
            if event == "verified":
                value = _number(f["bytes"], _U64)
                if index in seen or value < total + _MIN_BYTES[index] or value % 8:
                    raise ValueError("duplicate or incomplete stage comparison")
                total = value
                seen.add(index)
                reads += 1
                current["proofs"] += 1
                current.update(bytes=value, epoch=n)
                entry = stages.setdefault(stage, dict(id=index, verified=True, native=False, proofs=0,
                                                     publications=0, bytesAtProof=0, proofReads=0))
                entry.update(proofs=entry["proofs"]+1, bytesAtProof=value)
            else:
                value = _number(f["proofReads"])
                if mode != "native" or index not in seen or index in live or value < reads:
                    raise ValueError("duplicate, unproved or out-of-order native stage")
                if "joined" in f and (stage != "advance" or f["joined"] not in ("air", "slots") or
                                      _STAGES.index(f["joined"]) not in seen):
                    raise ValueError("unproved joined producer")
                reads = value
                live.add(index)
                current["publications"] += 1
                current["proofReads"] = reads
                entry = stages[stage]
                entry.update(native=True, publications=entry["publications"]+1, proofReads=reads)
        except ValueError as exc:
            fail(f"GPUFX COMPUTE12 line {line_no} {exc}")

    if not devices:
        fail("no initialized compute device")
    if not stages or not seen:
        fail("no stage comparison in the active epoch")
    if mode == "native" and not live:
        fail("no verified native activation in the active epoch")
    native = [name for name in _STAGES if stages.get(name, {}).get("native")]
    return dict(mode=mode, verified=not problems, problems=problems, installed=bool(devices),
                devices=devices, restored=restored, stages=stages, native_stages=native,
                proof_only=[name for name in _STAGES if name in stages and name not in native],
                unobserved=[name for name in _STAGES if name not in stages],
                verifiedBytes=sum(d["bytes"] for d in devices), proofReads=sum(d["proofReads"] for d in devices),
                fallback=len(fallbacks), fallbacks=fallbacks, mismatches=mismatches, differences=differences,
                proofs=sum(d["proofs"] for d in devices),
                publications=sum(d["publications"] for d in devices))
