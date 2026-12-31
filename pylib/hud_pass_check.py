"""Audit per-scene HUD ownership, including the separately retired GPU receipts."""
from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field
import re

from render_lifetime import _MAP, _RESET
from ui_sample_check import _dimensions, _fields, _number

_FAMILIES = ('panel', 'radar', 'outline', 'plain')
_HOOKS = ('hud', 'radar', 'glyph', 'glyph')
_EVENT = re.compile(r'\bUI12 (hud|radar|glyph) (installed=|proof |summary |rejected\b|unavailable\b)')
_TOTALS = ('attempted captured published stock refused proofs accepted batches indirect checkedBatches '
           'checkedInputs actualDraws occupiedCells totalCells conservative radar radarBatches glyph '
           'glyphBatches glyphVertices copies plans12 streamTiles packIndirect11 returnIndirect11 '
           'panel outline plain').split()
# UI12 HUD reserves 64 fixed constant rows before the variable glyph stream.
_TEXT_VERTICES = (384-64)*1536//28


def _require(ok, message):
    if not ok:
        raise ValueError(message)


def _proof(row, installed):
    w, h = _dimensions(row)
    bands, cells = (h+255)//256, ((w+15)//16)*((h+15)//16)
    f = {k: _number(row,k) for k in ('count samples pixels changed visible approved actualDraws '
                                      'occupiedCells totalCells peakRGB family textVertices copies').split()}
    family = f['family']
    _require(family < 4 and _HOOKS[family] in installed and row['radar']==str(int(family==1)),
             'wrong or uninstalled family')
    n, vertices = f['count'], f['textVertices']
    _require((1 <= n <= 64 and 6*n <= vertices <= _TEXT_VERTICES and vertices%6==0 and f['copies']<=n)
             if family>=2 else (2 <= n <= 384 and (family!=1 or n%2==0) and not vertices and not f['copies']),
             'invalid input stream')
    _require(row['hr']=='00000000' and row['result']=='checked' and row['stencil'] in ('0','1') and
             row['original']==str(n) and row['bands']==f'{bands}/{bands}' and
             f['samples']==8*w*h and f['pixels']==w*h and f['changed']<=f['samples'] and
             f['visible']<=f['pixels'] and f['approved']==int(bool(f['changed'] and f['visible'])),
             'incomplete or unapproved comparison')
    _require(n<=f['actualDraws']<=n*bands and f['occupiedCells']<=f['totalCells']==cells and
             (not f['approved'] or f['occupiedCells']), 'inconsistent indirect arguments')
    rounding = row['rounding'].split('/')
    _require(len(rounding)==2 and row['errors']=='0/0' and row['outside']==row['alphaDiff']=='0' and
             _number(rounding,0)<=f['changed']//16 and _number(rounding,1)<=f['visible']//16 and
             f['peakRGB']==int(rounding!=['0','0']), 'HUD visibility, alpha or colour error')
    return dict(f, family=_FAMILIES[family], extent=row['extent'], bands=bands, rounding=row['rounding'])


@dataclass
class _Run:
    scene: int
    proofs: list = field(default_factory=list)
    last: dict = field(default_factory=dict)
    retired: bool = False

    def summary(self, row, mode):
        t = {k:_number(row,k) for k in _TOTALS}
        retired = _number(row,'retired')
        _require(retired<=1 and all(t[k]>=self.last.get(k,0) for k in t), 'counter regression or malformed retirement')
        # Flush may run in the middle of Take, with one input undecided.
        _require(0<=t['attempted']-t['captured']-t['refused']<=1-retired and
                 t['captured']==t['published']+t['stock'] and
                 t['proofs']==len(self.proofs) and t['accepted']==sum(p['approved'] for p in self.proofs) and
                 t['stock']>=sum(p['count'] for p in self.proofs) and
                 t['copies']>=sum(p['copies'] for p in self.proofs), 'unbalanced input or comparison counters')
        _require(t['published']==sum(t[k] for k in _FAMILIES) and t['glyph']==t['outline']+t['plain'],
                 'unattributed native publication')
        for key in _FAMILIES:
            if t[key]>self.last.get(key,0):
                last = next((p for p in reversed(self.proofs) if p['family']==key),None)
                _require(mode=='native' and last and last['approved'], 'no active '+key+' proof')
        b, r, g = t['batches'], t['radarBatches'], t['glyphBatches']
        panel = b-r-g
        _require(2*panel<=t['panel']<=384*panel and 2*r<=t['radar']<=384*r and not t['radar']%2
                 and g<=t['glyph']<=64*g and 6*t['glyph']<=t['glyphVertices']<=_TEXT_VERTICES*g
                 and not t['glyphVertices']%6, 'inconsistent batch sizes')
        plans = b+t['proofs']
        _require(t['plans12']==plans and plans<=t['streamTiles']<=9*plans and
                 t['packIndirect11']==t['returnIndirect11'], 'inconsistent planner or bridge accounting')
        if plans:
            _require(len({p['extent'] for p in self.proofs})==1, 'mixed or missing HUD extent')
            size = self.proofs[-1]
            bands = size['bands']
            # One ExecuteIndirect call per band for panels/glyphs, one per
            # input per band for radar. This is NOT the number of GPU draws.
            _require(t['packIndirect11']==bands*plans and t['indirect']==bands*(b-r+t['radar']),
                     'incomplete indirect transfer or submission')
            checked, inputs, draws = t['checkedBatches'], t['checkedInputs'], t['actualDraws']
            _require(checked<=b and checked<=inputs<=min(384*checked,t['published']) and
                     inputs<=draws<=inputs*bands and t['conservative']<=draws and
                     t['occupiedCells']<=t['totalCells']==checked*size['totalCells'],
                     'incomplete GPU argument accounting')
        else:
            _require(not any(t[k] for k in ('indirect','packIndirect11','checkedBatches','checkedInputs',
                                            'actualDraws','occupiedCells','totalCells','conservative')),
                     'activity without a plan')
        self.last, self.retired = t, bool(retired)

    def report(self, mode):
        approved = {p['family'] for p in self.proofs if p['approved']}
        delivered = {key for key in _FAMILIES if self.last.get(key)}
        observed = delivered if mode=='native' else approved
        missing = [key for key in _FAMILIES if key not in observed]
        stock = self.last.get('stock',0)-sum(p['count'] for p in self.proofs[:self.last.get('proofs',0)])
        return dict(self.last, scene=self.scene, retired=self.retired, controls=self.proofs, fallback=stock,
                    unobserved=missing, proof_only=sorted(approved-delivered))


def review(text: str, mode: str = 'native', *, official=False) -> dict:
    """Credit actual on-screen contributions only within their owning scene.

    Cumulative active summaries can lag the last capture. Explicit late retire
    records may close an already observed generation, never qualify another.
    """
    names, problems, runs, installed = [], [], {}, set()
    boundary = _MAP if _MAP.search(text) else _RESET
    has_boundary = bool(boundary.search(text))
    for number, line in enumerate(text.splitlines(),1):
        if marker := boundary.search(line):
            names.append(marker[1] if boundary is _MAP else f'mission-{len(names)+1}')
        if not (match := _EVENT.search(line)):
            continue
        hook, event = match[1], match[2].strip()
        try:
            if event=='installed=':
                row = _fields(line[match.start(2):])
                _require(hook not in installed and not runs and mode in ('native','proof') and row['mode']==mode
                         and row['installed']==row['verified']==row['offlineOnly']=='1'
                         and (hook!='radar' or row['calls']=='8') and (hook!='glyph' or row['pages']=='1'),
                         'unconfirmed or duplicate '+hook+' install')
                installed.add(hook)
                continue
            _require('hud' in installed and hook=='hud', 'missing install or invalid source')
            _require(event!='rejected', 'renderer rejected a batch')
            if event=='unavailable':
                # Ordinary incompatible inputs remain on the original path.
                status = re.search(r'\bhr=([0-9A-F]{8})\b',line)
                _require(status and status[1] in ('00000000','00000001','80070057','887A000A'),
                         'resource or device failure')
                continue
            row = _fields(line[match.end():])
            generation = _number(row,'generation')
            _require(0<generation<1<<32, 'invalid generation')
            _require(names or not has_boundary, 'work before first measured map')
            scene = max(0,len(names)-1)
            retire = event=='summary' and row['retired']=='1'
            if generation not in runs:
                _require(not retire and (not runs or generation>max(runs)), 'unknown retirement or old generation')
                runs[generation] = _Run(scene)
            run = runs[generation]
            _require(not run.retired and (retire or (generation==max(runs) and run.scene==scene)),
                     'reused or retired generation')
            if event=='proof':
                run.proofs.append(_proof(row,installed))
            else:
                run.summary(row,mode)
        except (KeyError, ValueError) as exc:
            if len(problems)<24:
                problems.append(f'UI12 hud line {number}: {exc}')
    required = {'hud', 'glyph'} if official else {'hud'}
    if missing := sorted(required-installed):
        problems.append('UI12 missing HUD hooks '+', '.join(missing))
    names = names or ['scene']
    reports, seen, totals = {}, set(), Counter()
    for generation,run in runs.items():
        record = reports[str(generation)] = run.report(mode)
        totals.update(run.last)
        if len(record['unobserved'])<4:
            seen.add(run.scene)
        else:
            problems.append(f'UI12 hud generation {generation} no confirmed {mode} work')
        if mode=='native' and record['proof_only']:
            problems.append(f'UI12 hud generation {generation} no publication for '+', '.join(record['proof_only']))
    absent = [f'{name}[{i}]' for i,name in enumerate(names) if i not in seen]
    if absent:
        problems.append('UI12 hud unobserved in '+', '.join(absent))
    # Readback is asynchronous. A native submission alone does not certify
    # the number of executed GPU draws or full replacement of fallback work.
    complete = mode=='native' and not problems and all(
        not r['unobserved'] and not r['refused'] and not r['fallback'] and r['checkedBatches']==r['batches']
        for r in reports.values())
    return dict(verified=not problems, complete=complete, mode=mode, problems=problems, installed=sorted(installed),
                scenes=names, unobserved=absent, generations=reports, **{k:totals[k] for k in _TOTALS})
