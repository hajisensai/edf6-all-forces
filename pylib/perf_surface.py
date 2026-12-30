"""Validate a complete hidden, single-player 4K/8x measurement receipt.

The game's original client may be smaller than its private render targets.
Read every witness. A requested resolution or a desktop capture alone does
not establish what the renderer or the DX12 queue actually received.
"""
from __future__ import annotations

import re

_FULL = "3840x2160"
_HALF = "1920x1080"
_WIDE = "2944x1080"
_ISOLATED = re.compile(
    r"PERF SURFACE isolate=2944x1080 visible=(1920x1080|2944x1080) content=1920x1080 "
    r"offset=(512|0),0 visual=3840x2160 origin=0,0 sites=20")
_ORIGIN = "PERF SURFACE slotOrigin=0,0 screenOrigin=0,0 physical=1"
_TIME = re.compile(r"^\[\d{2}:\d{2}:\d{2}(?:\.\d+)?\]\s+")
_SIZE = r"[1-9][0-9]{0,4}x[1-9][0-9]{0,4}"
_REQUEST = re.compile(
    rf"PERF SURFACE request=3840x2160x8 source=({_SIZE}) client=({_SIZE}) mode=([02]) "
    r"samples=8 quality=FFFFFFFF hidden=1 driver=1 eligible=1")
_DEVICE = re.compile(
    rf"PERF SURFACE device=({_SIZE}) wrapper=3840x2160 colour=3840x2160x8 "
    rf"chain=3840x2160x1 present=3840x2160x1 client=({_SIZE}) unchanged=1 verified=1")
_TARGETS = re.compile(
    r"PERF SURFACE targets=3840x2160 rect=3840x2160 hdr=5/5 depth=2/2 gbuffer=8/8 "
    rf"scratch=4/4 half=1920x1080 client=({_SIZE}) unchanged=1 offline=1 verified=1")
_VIEW = "PERF SURFACE viewport=3840x2160 origin=0,0 count=1 verified=1"
_DIRECT = re.compile(r"PRESENT12 direct 3840x2160 source_samples=8 format=(?:10|24|28|87) status=00000000 active")
_PRESENT = re.compile(r"PRESENT12 direct frames=([1-9][0-9]{0,18}) ring_waits=([0-9]{1,19})")
_CHAIN = re.compile(
    r"PERF RENDER swap chain 3840x2160 [0-9]+/[0-9]+ Hz, 2 buffer\(s\), swap effect 4, "
    r"flags 0x[0-9A-Fa-f]+, windowed 1, samples 1")
_MARKERS = ("PERF SURFACE", "PRESENT12 ", "PERF RENDER swap chain", "FLIP swap chain", "FLIP kept blt",
            "RENDER DX12 post ", "HUD draw ", "FIELD12 pass=")


def review(text: str) -> dict:
    """Check the single launch, the actual scene and every paired observation."""
    problems: list[str] = []
    source = client = device = mode = first = last = None
    requests = devices = targets = viewports = direct = swaps = presented = waits = 0
    pending = False
    isolated = None
    origins = 0
    unchanged = offline = True
    previous_epoch = None

    def reject(line: int, reason: str) -> None:
        # Keep a corrupted or concatenated trace from flooding a report.
        if len(problems) < 32:
            problems.append(f"line {line}: {reason}" if line else reason)

    for line, raw in enumerate(text.splitlines(), 1):
        if not any(token in raw for token in _MARKERS):
            continue
        body = _TIME.sub("", raw.strip().lstrip("\ufeff"))
        if body.startswith("PERF SURFACE "):
            if hit := _REQUEST.fullmatch(body):
                requests += 1
                if requests != 1 or devices or direct or presented:
                    reject(line, "duplicate or late surface request")
                source, client, mode = hit[1], hit[2], int(hit[3])
                if source not in (_HALF, _FULL) and (source,client,mode) != (_WIDE,_WIDE,2):
                    reject(line, "unexpected original dimensions")
            elif hit := _ISOLATED.fullmatch(body):
                if (source != _WIDE or devices or presented or not direct or isolated or
                        (hit[1],hit[2]) not in ((_HALF,'512'),(_WIDE,'0'))):
                    reject(line, "inconsistent or late physical origin")
                isolated = dict(visible=hit[1],content=_HALF,offset=[int(hit[2]),0],sites=20)
            elif body == _ORIGIN:
                origins += 1
                if source != _WIDE or not isolated or devices != 1 or not presented or pending or origins != targets+1:
                    reject(line, "unpaired physical origin")
            elif hit := _DEVICE.fullmatch(body):
                devices += 1
                device = hit[1]
                if requests != 1 or devices != 1 or presented or device != _FULL:
                    reject(line, "missing request, wrong device or repeated device setup")
                if source == _WIDE and not isolated:
                    reject(line, "missing wide-window isolation evidence")
                if hit[2] != client:
                    unchanged = False
                    reject(line, "client changed at device creation")
            elif hit := _TARGETS.fullmatch(body):
                targets += 1
                if source == _WIDE and origins != targets:
                    reject(line, "missing slot and renderer origin")
                if devices != 1 or not presented or pending:
                    reject(line, "target arrays without a device, presentation or previous viewport")
                pending = True
                if hit[1] != client:
                    unchanged = False
                    reject(line, "client changed during measurement")
            elif body == _VIEW:
                viewports += 1
                if not pending:
                    reject(line, "unpaired rasterizer viewport")
                pending = False
                # Presentation runs on the render thread. A target survey
                # on the game thread may precede or follow the matching
                # counter, but the ensuing RS observation is ordered there.
                epoch = presented // 600
                if previous_epoch is not None and epoch != previous_epoch + 1:
                    reject(line, "duplicate or missing 600-frame surface sample")
                previous_epoch = epoch
                last = dict(line=line, presented=presented)
                if first is None:
                    first = last
            else:
                if "unchanged=0" in body or "hidden=0" in body or "physical=0" in body:
                    unchanged = False
                if "offline=0" in body or "driver=0" in body or "reason=network" in body:
                    offline = False
                reject(line, f"invalid or refused surface evidence: {body[:180]}")
        elif _DIRECT.fullmatch(body):
            direct += 1
            if requests != 1 or direct != 1 or presented:
                reject(line, "duplicate or misplaced native presentation source")
        elif hit := _PRESENT.fullmatch(body):
            frames, current_waits = int(hit[1]), int(hit[2])
            expected = 1 if not presented else 600 if presented == 1 else presented + 600
            if not (direct == devices == swaps == 1):
                reject(line, "native submissions before surface setup")
            if frames != expected or not waits <= current_waits <= frames:
                reject(line, "native presentation counter interrupted or reset")
            presented, waits = frames, current_waits
        elif body.startswith("PRESENT12 "):
            reject(line, f"invalid or failed native presentation: {body[:150]}")
        elif body.startswith("PERF RENDER swap chain "):
            swaps += 1
            if swaps != 1 or presented or not _CHAIN.fullmatch(body):
                reject(line, "invalid or repeated native swap chain")
        elif body.startswith(("FLIP swap chain ", "FLIP kept blt")):
            if not body.startswith("FLIP swap chain 3840x2160: flip discard, 2 buffers, windowed 1,"):
                reject(line, "unexpected flip-chain dimensions or mode")
        elif body.startswith(("RENDER DX12 post full ", "RENDER DX12 post plain ")):
            scratch = _HALF if body.startswith("RENDER DX12 post full ") else "0x0"
            if f" scratch={scratch} " not in body or not body.endswith(" extent=" + _FULL):
                reject(line, "post-processing extent or scratch mismatch")
        elif body.startswith("RENDER DX12 post texture "):
            if not body.startswith("RENDER DX12 post texture 3840x2160 "):
                reject(line, "unexpected shared HDR texture extent")
        elif body.startswith("HUD draw "):
            if not body.startswith("HUD draw 3840x2160 (screen 3840x2160,"):
                reject(line, "unexpected HUD extent")
        elif body.startswith(("FIELD12 pass=0 ", "FIELD12 pass=1 ")):
            if " 3840x2160 samples=1 " not in body or " vp=1/0,0,3840,2160 " not in body:
                reject(line, "main terrain target or viewport mismatch")
        elif "PERF SURFACE" in body:
            reject(line, "malformed surface marker")

    for count, label in ((requests, "request"), (devices, "device"), (direct, "native source"),
                         (swaps, "swap chain"), (presented, "submissions"), (targets, "target arrays"),
                         (viewports, "rasterizer viewport")):
        if not count:
            reject(0, f"missing {label}")
    if source == _WIDE and (origins != targets or not isolated):
        reject(0, "incomplete wide-window origin checks")
    if pending or targets != viewports:
        reject(0, "incomplete target/viewport pairs")
    if previous_epoch is not None and previous_epoch != presented // 600:
        reject(0, "surface samples stopped before native presentation")
    return dict(verified=not problems, problems=problems, source=source, client=client, device=device,
                isolated=isolated, origins=origins,
                targets=targets, viewports=viewports, unchanged=bool(unchanged and requests and devices and targets),
                offline=bool(offline and requests and targets), first=first, last=last, mode=mode, presented=presented)


# Separate verification for a bounded RCOV interval. The existing whole-run
# review above retains all of its periodic and swap-chain requirements.
_EDGE_TARGET = re.compile(
    rf"RVIEW targets=(before|after) extent={_FULL} rect={_FULL} hdr=5/5 depth=2/2 gbuffer=8/8 "
    rf"scratch=4/4 slot=0,0 renderer=0,0 client=({_SIZE}) physical=1 offline=1 verified=1")
_EDGE_OUTPUT = re.compile(
    rf"RVIEW output=(before|after) chain={_FULL}x1 buffers=2/2 flip=4 windowed=1 colour={_FULL}x8 "
    rf"format=(10|24|28|87) quality=FFFFFFFF viewport={_FULL} origin=0,0 count=1 sameContext=1 verified=1")


def review_window(text: str) -> dict:
    """Require live measurements around one trace, independently of later map transitions."""
    lines = text.splitlines()
    events = []
    clients, formats = set(), set()
    issues = []
    for index, line in enumerate(lines):
        if 'RVIEW ' not in line and 'RCOV ' not in line:
            continue
        body = _TIME.sub('',line.strip().lstrip('\ufeff'))
        if hit := _EDGE_TARGET.fullmatch(body):
            events.append(('targets-'+hit[1], index))
            clients.add(hit[2])
        elif hit := _EDGE_OUTPUT.fullmatch(body):
            events.append(('output-'+hit[1], index))
            formats.add(hit[2])
        elif 'RVIEW ' in body:
            issues.append(f'invalid RCOV surface observation at line {index+1}')
        elif body.startswith('RCOV begin '):
            events.append(('begin',index))
        elif body.startswith('RCOV end '):
            events.append(('end',index))
    expected = ['targets-before','output-before','begin','end','targets-after','output-after']
    if [tag for tag,_ in events] != expected:
        issues.append('missing, repeated or unordered RCOV surface observations')
        return dict(verified=False,problems=issues,scope='window')
    # No synthetic replacement of an incomplete periodic witness. Only
    # observations up to and including the independent after-edge count.
    prefix = '\n'.join(lines[:events[-1][1]+1])
    setup = review(prefix)
    issues.extend(setup['problems'])
    direct = re.findall(r'PRESENT12 direct 3840x2160 source_samples=8 format=(10|24|28|87) status=00000000 active',prefix)
    if clients != {setup['client']} or len(direct) != 1 or formats != set(direct):
        issues.append('changed client or presentation format at RCOV edges')
    from render_coverage import parse
    try:
        trace = parse(lines)
        end = trace['end'] or {}
        if (not trace['finished'] or trace['sessions'] != 1 or any(f['worlds'] != 1 for f in trace['frames'])
                or any(end.get(k) for k in ('losses','otherWorld','otherPresent','menu'))):
            issues.append('incomplete or interrupted view during RCOV')
    except ValueError:
        issues.append('unparseable RCOV frame ledger')
    return dict(verified=not issues,scope='window',problems=issues,observations={k:n+1 for k,n in events},
                client=setup['client'],source=setup['source'],device=setup['device'],presentation=setup['presented'])
