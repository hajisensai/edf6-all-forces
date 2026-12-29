"""Verify native mark and foliage publication independently of private proof draws."""
from __future__ import annotations

import re

from render_lifetime import by_mission

_TAG = re.compile(r"\b(PLANT12|MARKS12|MATERIAL12|FIELDCOLOR12|RCOV) (.+)$")
_SITES = ("15EC6D", "15EF57", "15F227")
_MRT = (26, 26, 10, 34, 10, 26, 26)
_SHADERS = {
    0: ("7BBBFD66", "B2D08727", 224, (0, 3)),
    1: ("7BBBFD66", "A99448DE", 304, (0, 3)),
    2: ("F3665CFB", "F7756BB8", 224, (0, 3, 4)),
    3: ("F3665CFB", "1C5A5233", 240, (2, 3)),
    6: ("782A3258", "5631F0B2", 272, (0, 5)),
    7: ("782A3258", "C77338F5", 208, (0, 5)),
}
_NAMES = ("splash", "projected", "snow", "rain", "bullet", "explosion")
_ROLES = {0: 5, 1: 5, 2: 7, 3: 6, 6: 5, 7: 5}


def _need(value, message):
    if not value:
        raise ValueError(message)


def _number(value, base=10):
    pattern = r"0|[1-9][0-9]{0,19}" if base == 10 else r"[0-9a-fA-F]{1,16}"
    _need(re.fullmatch(pattern, value) and int(value, base) < 1 << 64, "invalid count")
    return int(value, base)


def _row(text):
    fields = {}
    for token in text.split():
        name, sep, val = token.partition("=")
        if not sep and "status" in fields and "hr" not in fields:
            fields["status"] += " " + name
            continue
        _need(sep and val and name not in fields and "=" not in val, "bad or duplicate field")
        fields[name] = val
    return fields


def _nums(row, names):
    return tuple(_number(row[k]) for k in names.split())


def _array(row, name, length, sep="/"):
    result = tuple(_number(n) for n in row[name].split(sep))
    _need(len(result) == length, f"invalid {name}")
    return result


def _extent(row):
    w, h = _array(row, "extent", 2, "x")
    _need(0 < w <= 16384 and 0 < h <= 16384, "invalid extent")
    return w, h


def _mark_inputs(profile, info, images, out, extent):
    vs, ps, minimum, roles = _SHADERS[profile]
    _need((info["vs"], info["ps"]) == (vs, ps), "unrecognized material program")
    _need(_nums(info, "layout topo gs pred") == (1, 5, 0, 0), "incompatible mark layout")
    _need(info["vb"].startswith("24+") and info["ib"].startswith(("57+", "42+")), "invalid geometry")
    cb = _array(info, "cb", 4)
    _need(cb[0] >= (112 if profile in (2, 3) else 192) and cb[1] >= 48 and cb[2] >= 112 and cb[3] >= minimum,
          "truncated mark constants")
    for slot in range(roles[-1]+1):
        image = images[slot]
        fmt, resource = _array(image, "format", 2)
        _need(_number(image["kind"]) == 4 and fmt and resource and _number(image["layers"]) == 1 and
              _number(image["mips"]), "invalid input layout")
        actual = _extent(image)
        if slot in roles:
            expected = 41 if slot == roles[-1] else 10
            _need(fmt == resource == expected and image["mips"] == "1" and actual == extent,
                  "wrong surface role, size or format")
    if profile == 3:
        _need(images[4]["kind"] in ("1", "11") and _extent(images[4])[1] == 4, "invalid rain table")
    _need(_array(out, "formats", 8) == (26, 26, 10, 34, 0, 26, 26, 0) and out["shared"] == "6F",
          "unshared or incorrect sparse targets")
    _need(out["depth"] == f"40/39/0/{extent[0]}x{extent[1]}" and out["z"] == "1/0/5/0",
          "mark depth mismatch")


def _plant_inputs(site, info, buffers, outputs, extent):
    _need(info["status"] == "observed" and info["bound"] == "1/1" and
          _nums(info, "gs sys wind pred topo") == (1, 1, 1, 0, 5), "missing live GS or wind")
    _need(all(_array(info, "volume", 2)) and all(1 < n <= 96 for n in _array(info, "dims", 2, "x")),
          "invalid published wind")
    expected = {"15EC6D": "C0B31C1E", "15EF57": "77945145", "15F227": "0DDFBB26"}
    pixels = {"15EC6D": ("372B1BFC", "B2207081"), "15EF57": ("241DC55D", "47AD7F91", "FEA78686"),
              "15F227": ("47AD7F91", "FEA78686")}
    _need(info["vs"] == expected[site] and info["ps"] in pixels[site], "wrong plant material")
    vs0 = _array(buffers, "vs0", 3)
    _need(vs0[2] == (8 if site == "15EC6D" else 80) and vs0[0] >= vs0[1]*vs0[2] > 0 and
          _array(buffers, "gs", 2)[1] == 24672, "wrong geometry buffer")
    depth = outputs["depth"].split("/")
    _need(len(depth) == 5 and depth[0] == "40" and depth[1] in ("39", "40") and
          depth[3] == f"{extent[0]}x{extent[1]}" and depth[4] == "1" and
          outputs["z"].startswith("1/1/") and outputs["z"].endswith("/0"), "plant depth mismatch")
    mrt = _array(outputs, "mrt", 8)
    if info["ps"] not in ("B2207081", "FEA78686"):
        _need(mrt[:5] == _MRT[:5], "wrong deferred attachments")


def review(text: str, required=()) -> dict:
    """Count only published work. Unseen materials remain explicitly unobserved."""
    return by_mission(text,lambda part:_review(part,required),
                      install=r'\b(?:(?:PLANT12|MARKS12) installed=|MATERIAL12 shaders=)',
                      activity=r'\b(?:PLANT12|MARKS12) (?!installed=)',
                      generations=r'\b(PLANT12|MARKS12) .*?\bgeneration=(\d+)')


def _review(text, requested):
    problems = []
    installed, extents, observed = set(), {}, {}
    proofs, tickets, summaries, reports = [], {}, {}, {}
    pending = {}
    materials = 0
    shared = 0
    mark_gen = plant_gen = 0
    mark_surveys, mark_textures, mark_targets, plants = {}, {}, {}, {}
    coverage = {site: {"native": 0, "host": 0, "proof": 0, "extra": 0} for site in (*_SITES, "2D47C0")}
    phases = {"plant": set(), "marks": set()}
    rcov = False

    def bad(msg):
        if len(problems) < 32:
            problems.append(msg)

    for line_number, line in enumerate(text.splitlines(), 1):
        found = _TAG.search(line)
        if not found:
            continue
        tag, body = found.groups()
        try:
            if tag == "RCOV":
                if body.startswith("ops "):
                    rcov = True
                    for item in body.partition("data=")[2].split(","):
                        site = item.split(".", 1)[0].upper().lstrip("0")
                        if site not in coverage:
                            continue
                        _, path, operation, total = item.split(".")
                        key = {"0": "host", "1": "native", "3": "extra", "7": "proof"}.get(path)
                        _need(key and operation == ("1" if key == "host" else "3"), "invalid RCOV material operation")
                        coverage[site][key] += _number(total)
                continue
            if tag == "FIELDCOLOR12":
                if body.startswith("MRT "):
                    match = re.fullmatch(r"MRT slot=(\d) format=(\d+) (\d+)x(\d+) shared=([01])", body)
                    _need(match, "invalid shared target record")
                    slot, fmt, w, h, active = map(int, match.groups())
                    _need(slot < 7 and fmt == _MRT[slot] and w*h, "wrong shared attachment")
                    extents[slot] = (w, h)
                    shared = shared | 1 << slot if active else shared & ~(1 << slot)
                continue
            event, _, tail = body.partition(" ")
            fields = _row(body if "=" in event else tail)
            if tag == "MATERIAL12":
                _need(_nums(fields, "shaders layouts surfaces") == (1, 1, 1), "material registration failed")
                materials = _number(fields["requested"], 16)
                _need(materials in (0x1f, 0x6f, 0x7f), "invalid material target mask")
                continue
            kind = "plant" if tag == "PLANT12" else "marks"
            if "installed" in fields:
                _need(kind not in installed and _nums(fields, "installed offlineOnly survey") == (1, 1, 0),
                      "missing installation, offline restriction or publication mode")
                if kind == "plant":
                    _need(_nums(fields, "privateDepth sharedColour") == (1, 1), "plant depth/colour isolation missing")
                else:
                    _need(_nums(fields, "verified ordered") == (1, 1), "ordered marks not installed")
                installed.add(kind)
                continue
            _need(kind in installed, "missing installation")
            name = event.split("=")[0]
            if kind == "marks" and name in ("survey", "input", "targets"):
                profile = _number(fields[name])
                if name == "survey":
                    generation = _number(fields["generation"])
                    _need(generation >= mark_gen and generation > 0, "regressing mark generation")
                    mark_gen = generation
                    mark_surveys[(generation, profile)] = fields
                    mark_textures[(generation, profile)] = {}
                elif name == "targets":
                    mark_targets[(mark_gen, profile)] = fields
                else:
                    slot = _number(fields["slot"])
                    images = mark_textures[(mark_gen, profile)]
                    _need(slot not in images and slot < 6, "duplicate input")
                    images[slot] = fields
                continue
            if kind == "plant":
                site = fields[name]
                pass_id = _number(fields["pass"])
                _need(site in _SITES and pass_id < 3, "unknown plant site or pass")
                if "generation" in fields:
                    gen = _number(fields["generation"])
                    _need(gen >= plant_gen and gen > 0, "regressing plant generation")
                    plant_gen = gen
                key = (kind, plant_gen, site, pass_id)
                if name in ("survey", "bindings", "targets"):
                    if name == "survey":
                        plants[key] = {}
                    plants[key][name] = fields
                    continue
            else:
                gen = _number(fields["generation"])
                _need(gen >= mark_gen and gen > 0, "regressing mark generation")
                mark_gen = gen
                key = (kind, gen, "2D47C0")
                if name == "observed":
                    calls, groups, last, longest = _nums(fields, "calls groups last longest")
                    _need(calls == sum(_nums(fields, " ".join(_NAMES))) + _number(fields["unknown"]) and
                          calls >= longest >= last > 0 and calls >= groups > 0, "mark observation count mismatch")
                    observed[key] = fields
                    continue
            _need(name in ("proof", "draw"), "unknown material record")
            previous = summaries.get(key, {})
            if name == "proof":
                _need(key not in pending, "unaccounted preceding proof")
                extent = _extent(fields)
                w, h = extent
                if kind == "plant":
                    info = plants[key]
                    _plant_inputs(site, info["survey"], info["bindings"], info["targets"], extent)
                    mrt = _number(fields["mrt"])
                    _need(mrt in (0, 1, 5) and _number(fields["indices"]) >= 3 and all(_array(fields, "volume", 2)),
                          "missing plant geometry or wind sample")
                    required = (1 << mrt)-1
                    pixel_bytes = 4 + sum((4, 4, 8, 4, 8)[:mrt])
                    if mrt == 1:
                        fmt = _array(info["targets"], "mrt", 8)[0]
                        pixel_bytes = 4 + {61: 1, 54: 2, 26: 4, 28: 4, 41: 4, 34: 4, 10: 8}[fmt]
                    changed = _array(fields, "changed", 2)
                    _need(max(changed) <= w*h and _array(fields, "different", 2) == (0, 0), "plant output mismatch")
                    _need(_number(fields["n"]) == previous.get("proof", 0)+1, "skipped plant proof")
                    visible = any(changed)
                    evidence = (extent, mrt)
                else:
                    count, recorded, original, executed = _nums(fields, "draws recorded original executed")
                    _need(0 < count <= 256 and count == recorded == original == executed, "incomplete ordered replay")
                    mask = _number(fields["profiles"], 16)
                    _need(mask and not mask & ~0xcf, "invalid material mask")
                    inputs = 0
                    for p in _SHADERS:
                        if mask & 1 << p:
                            q = (gen, p)
                            _mark_inputs(p, mark_surveys[q], mark_textures[q], mark_targets[q], extent)
                            inputs |= _ROLES[p]
                    _need(inputs == _number(fields["inputs"], 16), "incorrect projected input mask")
                    required, pixel_bytes = 0x6f, 28
                    changed, diff, rounded, unsafe, visibility, steps = _nums(fields, "changed different rounded unsafe visibility maxSteps")
                    planes = _number(fields["slots"], 16)
                    _need(changed <= w*h and not unsafe and not visibility, "material identity or visible coverage changed")
                    _need((not diff and not rounded and not steps and not planes) or
                          (0 < rounded <= diff <= rounded*8 and steps == 1 and 0 < planes <= 15),
                          "unsafe mark colour differences")
                    visible = changed > 0
                    evidence = (extent, mask)
                _need(shared & required == required and all(extents.get(i) == extent for i in range(7) if required & 1 << i),
                      "shared target extent or identity incomplete")
                _need(_number(fields["compared"]) == w*h*pixel_bytes, "incomplete proof images")
                success = fields["approved"] == "1"
                _need((success and visible and fields["status"] == "proof" and fields["hr"] == "00000000") or
                      (fields["approved"] == "0" and not visible and fields["status"] == "no coverage" and
                       fields["hr"] == "00000001"), "invalid proof disposition")
                pending[key] = (fields, success, evidence)
                proofs.append(fields)
                continue
            counts = dict(zip(("calls", "native", "proof", "fallback", "extra"),
                              _nums(fields, "calls native proof fallback extra")))
            _need(counts["calls"] > previous.get("calls", 0) and
                  all(n >= previous.get(k, 0) for k, n in counts.items()), "regressing counter")
            _need(not counts["extra"] and counts["calls"] == counts["native"]+counts["proof"]+counts["fallback"],
                  "inconsistent draw denominator")
            new = counts["native"] - previous.get("native", 0)
            item = pending.pop(key, None)
            delta = counts["proof"] - previous.get("proof", 0)
            _need(delta == (0 if not item else 1 if kind == "plant" else _number(item[0]["draws"])),
                  "missing or miscounted proof")
            if item:
                raw, success, evidence = item
                _need((fields["status"], fields["hr"]) == (raw["status"], raw["hr"]), "proof status mismatch")
                if kind == "marks":
                    _need(raw["list"] == fields["lists"] and raw["inputs"] == fields["inputs"], "mark proof boundary")
                if success:
                    if kind == "marks":
                        tickets[key] = tickets.get(key, 0) | evidence[1]
                    else:
                        tickets[key] = evidence
            if kind == "marks":
                mask = _number(fields["profiles"], 16)
                issued, size = _array(fields, "last", 2)
                lists, retained = _nums(fields, "lists recorded")
                _need(0 < lists <= counts["calls"] and lists > previous.get("lists", 0) and
                      issued in (0, size) and 0 < size <= counts["calls"] and retained <= size and
                      new >= issued and (not issued or retained == size), "invalid sorted-list publication")
                _need(not mask & ~tickets.get(key, 0) and bool(mask) == bool(counts["native"]) and
                      mask & previous.get("mask", 0) == previous.get("mask", 0), "unverified mark material")
                counts.update(lists=lists, mask=mask)
                if issued:
                    _need(fields["status"] == "active" and fields["hr"] == "00000000", "failed mark publication")
                    phases[kind].update(p for p in _SHADERS if mask & 1 << p)
            else:
                with_grid, uploads, direct, indices, approved = _nums(fields, "withGrid uploads direct indices approved")
                _need(counts["native"] + counts["proof"] <= with_grid <= counts["calls"] and
                      uploads <= counts["proof"] + counts["native"] and
                      approved == previous.get("approved", 0) + int(bool(item and item[1])) and
                      indices >= previous.get("indices", 0)+new*3 and direct <= counts["native"], "plant count mismatch")
                counts.update(approved=approved, indices=indices, direct=direct, with_grid=with_grid, uploads=uploads)
                if new:
                    _need(key in tickets, "unverified plant generation")
                if fields["status"] == "active":
                    _need(new and fields["hr"] == "00000000" and tickets[key] == (_extent(fields), _number(fields["mrt"])) and
                          uploads and (not _number(fields["mrt"]) or direct == counts["native"]), "invalid plant publication")
                    phases[kind].add(site)
            summaries[key] = counts
            reports[key] = fields
        except (KeyError, ValueError, IndexError) as exc:
            bad(f"line {line_number}: {exc}")
    if pending:
        bad("proof without matching draw summary")
    if not installed:
        bad("no published material path installed")
    if materials and materials != ((0x1f if "plant" in installed else 0) | (0x6f if "marks" in installed else 0)):
        bad("material selection and registered routes differ")
    result = {}
    for kind, profiles in (("plant", _SITES), ("marks", tuple(_SHADERS))):
        actual = phases[kind]
        rows = [values for key, values in summaries.items() if key[0] == kind]
        total = {key: sum(row[key] for row in rows) for key in ("native", "proof", "fallback", "calls", "extra")}
        sites = actual if kind == "plant" else ("2D47C0",) if actual else ()
        witnessed = bool(actual) and (not rcov or all(coverage[site]["native"] > 0 for site in sites))
        if rcov and actual and not witnessed:
            bad(f"{kind}: publication absent from RCOV sample")
        result[kind] = dict(total, installed=kind in installed, observed=bool(rows), published=bool(actual),
                            sampled=witnessed and rcov, native_profiles=sorted(actual),
                            unobserved=[p for p in profiles if p not in actual],
                            state="native" if actual else "fallback" if rows else "unobserved",
                            last=[fields for key, fields in reports.items() if key[0] == kind])
    if not any(phases.values()):
        bad("no real native material publication")
    for name in requested:
        if not result[name]["published"]:
            bad("missing native material publication for "+name)
    for kind in ("plant", "marks"):
        result[kind]["verified"] = result[kind]["published"] and not problems
    result.update(verified=not problems, problems=problems, proofs=proofs, coverage=coverage,
                  complete=not problems and all(not result[k]["unobserved"] for k in ("marks", "plant")))
    return result
