"""Audit the cluster dispatch. Empty and populated lists have separate proofs."""
from __future__ import annotations

import re

from render_lifetime import by_scope, checked

_TAG = re.compile(r"\bCLUSTER12\b(.*)$")
_KINDS = ("empty", "populated")
_INPUT, _OUTPUT, _AXIS, _FLAGS = 231920, 99840, 33280, 512
_INSTALL = "installed verified capture offlineOnly"
_COMMON = "generation n kind host native inputs inputDifferent returnedDifferent compared changed different flagErrors maskErrors approved"
_PROOF = _COMMON + " lights groups first status hr"
_CONTROL = _COMMON + " executed reference seedErrors"
_PUBLISH = "generation n kind count frame native outputs bytes executed original control"
_SUMMARY = ("generation frames native proof fallback approved count lights empty reused copies status hr "
            "calls skipped populated emptyProof populatedProof controls")
_STRINGS = {"kind", "groups", "first", "status", "hr", "copies"}


def _number(value):
    if not re.fullmatch(r"0|[1-9][0-9]{0,19}", value) or int(value) >= 1 << 64:
        raise ValueError("invalid unsigned integer")
    return int(value)


def _fields(row, names):
    fields = {}
    keys = names.split()
    for token in row.split():
        name, sep, value = token.partition("=")
        if not sep or not value or "=" in value or name in fields or name not in keys:
            raise ValueError("malformed, duplicate or unknown field")
        if name == "changed":
            fields[name] = [_number(v) for v in value.split("/")]
            if len(fields[name]) != 3 or max(fields[name]) > _AXIS:
                raise ValueError("invalid changed byte counts")
        else:
            fields[name] = value if name in _STRINGS else _number(value)
    if len(keys) != len(fields):
        raise ValueError("missing field")
    return fields


def _need(ok, message):
    if not ok:
        raise ValueError(message)


def _kind(count):
    _need(0 <= count <= 2048, "point-light count out of range")
    return "populated" if count else "empty"


def _comparison(record, count):
    _need(record["kind"] == _kind(count), "count and profile differ")
    _need(record["host"] == record["native"] == count, "count changed between devices")
    _need(record["inputs"] == _INPUT and record["compared"] == _OUTPUT, "incomplete buffers")
    _need(not any(record[k] for k in ("inputDifferent", "returnedDifferent", "different",
                                       "flagErrors", "maskErrors")), "buffer or flag mismatch")
    _need(record["approved"] == 1, "unapproved proof")
    if count:
        _need(any(record["changed"]), "unchanged populated output")
        active_bytes = 512 * (1 + (count + 31) // 32)
        _need(max(record["changed"]) <= active_bytes, "inactive mask words changed")
    else:
        _need(max(record["changed"]) <= _FLAGS, "empty list modified mask words")


def review(text: str) -> dict:
    """Validate observed profiles and distinguish an unobserved or proof-only profile.

    A valid empty scene does not establish populated coverage. The separate
    complete flag requires a genuine native publication of both kinds.
    """
    scopes = by_scope(text, "CLUSTER12", _review)
    result = checked(scopes)
    result["complete"] = result["verified"] and all(r["complete"] for r in scopes)
    return result


def _review(rows):
    problems, proofs, controls, publications, summaries = [], [], [], [], []
    tickets, live = {}, {}
    counts = {name: 0 for name in _KINDS}
    epoch = 0
    installed = False
    pending = None
    pending_type = ""
    expect_control = False
    previous = {key: 0 for key in _SUMMARY.split()}
    witnessed = set()

    def bad(message):
        if len(problems) < 24:
            problems.append(message)

    for number, line in rows:
        match = _TAG.search(line)
        if not match:
            continue
        row = match[1].strip()
        try:
            if row.startswith("installed="):
                _need(not installed and not epoch, "duplicate or late install")
                record = _fields(row, _INSTALL)
                _need(all(n == 1 for n in record.values()), "incomplete or unrestricted install")
                installed = True
                continue
            _need(installed, "missing install")
            event = row.split(" ", 1)[0]
            if event in ("proof", "control", "publish"):
                names = {"proof": _PROOF, "control": _CONTROL, "publish": _PUBLISH}[event]
                record = _fields(row[len(event):], names)
            else:
                event = "summary"
                record = _fields(row, _SUMMARY)
            gen = record["generation"]
            _need(gen and gen >= epoch, "generation regressed or invalid")
            if gen != epoch:
                _need(event == "proof" and not pending, "new generation without a fresh proof")
                epoch = gen
                tickets.clear()
                live.clear()

            if expect_control:
                _need(event == "control", "empty-list private control missing or out of order")
                _need(record["kind"] == "empty" and record["n"] == pending["n"], "stale private control")
                _comparison(record, 0)
                _need(record["executed"] == record["reference"] == 1 and not record["seedErrors"],
                      "control inputs or dispatch missing")
                _need(record["changed"] == [_FLAGS] * 3, "all 128 flags of all three arrays must change")
                controls.append(record)
                expect_control = False
                continue
            _need(event != "control", "unexpected private control")
            if event in ("proof", "publish"):
                _need(not pending, "event interrupted before its summary")
                kind, seq = record["kind"], record["n"]
                if event == "proof":
                    _need(seq == len(proofs) + 1, "proof sequence skipped or repeated")
                    _comparison(record, record["lights"])
                    _need(record["groups"] == "1x128x1" and record["first"] == "0/00000000/00000000",
                          "dispatch shape or first difference invalid")
                    _need(record["status"] == "proof" and record["hr"] == "00000000", "failed proof")
                    _need(kind not in tickets or live.get(kind), "unpublished earlier approval")
                    expect_control = kind == "empty"
                    counts[kind] += 1
                    proofs.append(record)
                else:
                    _need(kind == _kind(record["count"]) and tickets.get(kind) == seq and not live.get(kind),
                          "publication without matching fresh proof")
                    _need(record["outputs"] == 3 and record["bytes"] == _OUTPUT and
                          record["executed"] == 1 and not record["original"] and not record["control"],
                          "incomplete or non-native publication")
                pending_type, pending = event, record
                continue

            f = record
            kind = _kind(f["count"])
            _need(f["hr"] == "00000000" and f["copies"] == "13/8", "failed or incomplete transfer")
            _need(f["fallback"] == 0 and f["frames"] == f["native"] + f["proof"], "fallback or invalid denominator")
            _need(f["calls"] == f["frames"] + f["skipped"], "invalid total calls")
            _need(f["approved"] == f["proof"] == len(proofs) and f["controls"] == len(controls) and
                  f["emptyProof"] == counts["empty"] == len(controls) and f["populatedProof"] == counts["populated"],
                  "proof totals disagree")
            _need(f["native"] == f["empty"] + f["populated"] and f["reused"] <= f["native"],
                  "native and profile totals disagree")
            delta = {k: f[k] - previous[k] for k in ("frames", "native", "calls", "skipped", "reused",
                                                     "lights", "empty", "populated")}
            _need(delta["frames"] > 0 and min(delta.values()) >= 0, "counter decreased or duplicate frame")
            _need(delta["reused"] <= delta["native"], "more reused lists than submissions")
            _need((f["frames"] - 1) // 1800 == previous["frames"] // 1800, "missing periodic summary")
            if pending_type == "proof":
                _need(f["status"] == "proof" and pending["lights"] == f["count"], "wrong proof summary")
            else:
                _need(f["status"] == "active" and delta[kind] > 0, "summary lacks its live submission")
                if pending_type == "publish":
                    _need(pending["frame"] == f["frames"] and pending["native"] == f["native"] and
                          pending["count"] == f["count"] and pending["kind"] == kind and delta[kind] == 1,
                          "publication counters disagree")
                    live[kind] = pending["n"]
                    witnessed.add(kind)
                    publications.append(pending)
                else:
                    _need(f["frames"] % 1800 == 0, "unexpected standalone summary")
            for name in _KINDS:
                _need(not delta[name] or live.get(name), "unproven profile increment")
            last = int(f["status"] == "active" and kind == "populated")
            extra = delta["populated"] - last
            _need(extra <= delta["lights"] - last * f["count"] <= 2048 * extra, "impossible light total")
            if pending_type == "proof":
                tickets[kind] = pending["n"]
                live.pop(kind, None)
            previous = f
            summaries.append(f)
            pending_type, pending = "", None
        except (ValueError, KeyError) as exc:
            bad(f"line {number} {exc}")

    if not installed:
        bad("no verified offline cluster installation")
    if pending or expect_control:
        bad("incomplete proof or publication at end of log")
    if not summaries:
        bad("no checked cluster summaries")
    if not witnessed:
        bad("no real native cluster publication")
    observed = [k for k in _KINDS if counts[k]]
    profiles = {}
    for name in _KINDS:
        submitted = name in witnessed and previous[name] > 0
        profiles[name] = dict(state="native" if submitted else "proof_only" if counts[name] else "unobserved",
                              native=previous[name], proofs=counts[name], observed=bool(counts[name]),
                              controls=len(controls) if name == "empty" else 0,
                              published=submitted, verified=submitted and not problems,
                              last_generation_published=bool(live.get(name)))
    return dict(verified=not problems, complete=not problems and len(witnessed) == len(_KINDS),
                profiles=profiles, observed=observed, unobserved=[k for k in _KINDS if k not in observed],
                proof_only=[k for k in observed if k not in witnessed],
                native_profiles=[k for k in _KINDS if k in witnessed],
                problems=problems, installed=installed, generation=epoch,
                native=previous["native"], frames=previous["frames"], fallback=previous["fallback"],
                empty=previous["empty"], populated=previous["populated"], lights=previous["lights"],
                calls=previous["calls"], skipped=previous["skipped"], proofs=proofs, controls=controls,
                publications=publications, summaries=len(summaries), first=summaries[0] if summaries else None,
                last=summaries[-1] if summaries else None)
