"""Check real trail/particle publications against their per-view, per-material proofs.

The last complete cumulative report in a generation is a lower bound. Outstanding
proofs or changes after it are diagnostic only. Shared UI terminal counters alone
cannot identify a particle material.
"""
from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field
import math
import re
import struct


_ROUTES = {
    ('1154898', 0): ('ribbon', 0, 52),
    ('1154E1B', 0): ('indexed_ribbon', 1, 52),
    ('1155CDE', 0): ('billboard', 1, 40),
    ('1155525', 1): ('pixel_lit', 1, 52),
    ('1155525', 2): ('vertex_lit', 1, 52),
}
_TAG = re.compile(r'\bUI12 (trails (?:installed|proof|publish|summary|invalid)|trailPages|trailStream|stream source)(?:=| )')
_MAP = re.compile(r'\bSTREAMWORLD map ([\w-]+):')
_RESET = re.compile(r'\bMISSION phase resets \(')
_SUMMARY = 'requests eligible other proofs accepted published indexed particles shared privateDepth expandedMips stock decodeDispatches exact bounded'
_PAGE = 'appended bytes peak inFlight pendingProof cached copies11 decode12'
_STREAM = 'early terminalPublished mappedBuffersSaved bytesSaved'


def _need(ok, reason):
    if not ok:
        raise ValueError(reason)


def _int(value):
    _need(re.fullmatch(r'0|[1-9][0-9]{0,19}', value) and int(value) < 1 << 64, 'invalid count')
    return int(value)


def _values(line):
    record = {}
    for token in line.split(' reason=')[0].split():
        k, eq, v = token.partition('=')
        _need(k and eq and v and '=' not in v and k not in record, 'duplicate or malformed field')
        record[k] = v
    return record


def _counters(row, keys):
    return {k: _int(row[k]) for k in keys.split()}


def _route(row):
    route = row['site'], _int(row['lighting'])
    _need(route in _ROUTES, 'unknown strip producer or lighting stage')
    profile, indexed, stride = _ROUTES[route]
    _need((_int(row['indexed']), _int(row['stride'])) == (indexed, stride), 'incompatible IA layout')
    _need(row['borrowed'] in ('0', '1') and (route[1] or row['borrowed'] == '0'), 'invalid shadow loan')
    return profile, indexed, stride


def _f32(value):
    return struct.unpack('<f', struct.pack('<f', float(value)))[0]


def _proof(row):
    name, indexed, stride = _route(row)
    w, h = map(_int, row['extent'].split('x'))
    v = _counters(row, 'vertices indices mips fmt depthFunc directEligible pixels changed drawn different '
                       'missing extra alphaDiff nonfinite leaks overflow checks noticeable cluster power')
    _need(0 < w <= 16384 and 0 < h <= 16384 and v['pixels'] == w*h and v['checks'] == 1, 'incomplete proof')
    _need(0 < v['mips'] <= 13 and v['fmt'] in (71, 77, 87, 88, 98) and
          row['blend'] in ('2/2', '5/6') and v['depthFunc'] <= 8 and v['directEligible'] <= 1, 'invalid state')
    _need(3 <= v['vertices'] <= (4000 if stride == 40 or _int(row['lighting']) else 2000 if indexed else 1024)
          and (3 <= v['indices'] <= 6000 if indexed else v['indices'] == 0), 'invalid strip bounds')
    if _int(row['lighting']):
        _need(not v['vertices'] % 4 and v['indices'] == v['vertices']//4*6-2, 'malformed lit strip')
    touched, delta = v['changed'], v['different']
    _need(not any(v[k] for k in ('missing', 'extra', 'alphaDiff', 'nonfinite', 'leaks', 'overflow')) and
          delta <= touched == v['drawn'] <= v['pixels'], 'missing, additional or invalid writes')
    for k, limit in (('peakAbs', .25), ('peakRel', .025), ('peakDisplay', .5)):
        observed = _f32(row[k])
        _need(math.isfinite(observed) and 0 <= observed <= _f32(limit), 'unacceptable '+k)
    _need(delta <= max(1, touched//16) and v['noticeable'] <= min(delta, max(1, touched//400)) and
          v['cluster'] <= min(4, v['noticeable']) and v['power']/4096 <= .0625+.0004*touched, 'visible error')
    verdict = 'empty' if not touched else 'bounded' if delta else 'exact'
    _need(row['hr'] == '00000000' and row['result'] == verdict and _int(row['accepted']) == int(bool(touched)),
          'rejected or incorrectly approved proof')
    return dict(profile=name, indexed=indexed, stride=stride, borrowed=_int(row['borrowed']),
                depth=int(bool(v['depthFunc'])), direct=v['directEligible'], result=verdict,
                changed=touched, different=delta, published=0, early=0)


@dataclass
class _Epoch:
    scene: int
    tickets: dict = field(default_factory=dict)
    active: dict = field(default_factory=dict)
    approved: Counter = field(default_factory=Counter)
    sites: Counter = field(default_factory=Counter)
    totals: Counter = field(default_factory=Counter)
    last: dict = field(default_factory=dict)
    pending: dict = field(default_factory=dict)
    retired: bool = False

    def receive(self, tag, row, source):
        _need(not self.retired, 'activity after retirement')
        if self.pending:
            expected = 'trailStream' if 'pages' in self.pending else 'trailPages'
            _need(tag == expected and self.pending['stage'] == row['stage'], 'incomplete or mixed report')
        if tag in ('proof', 'publish'):
            key, ticket = _int(row['key']), _int(row['ticket'])
            _need(0 < key <= 24 and ticket, 'invalid proof identity')
            if tag == 'proof':
                _need(ticket == len(self.tickets)+1, 'missing or repeated proof')
                p = _proof(row)
                self.tickets[ticket] = p
                self.active[key] = ticket
                self.approved[p['result']] += 1
                return
            _need(self.active.get(key) == ticket, 'publication has no current proof')
            p = self.tickets[ticket]
            _need(p['result'] != 'empty' and _route(row)[0] == p['profile'] and
                  all(_int(row[k]) == p[k] for k in ('direct', 'depth', 'borrowed')), 'different or empty material')
            n, early = _int(row['published']), _int(row['early'])
            change = n-p['published']
            _need(row['stage'] in ('first', 'replace', 'active', 'retire') and
                  ((row['stage'] == 'first' and n == 1) if not p['published'] else row['stage'] != 'first'),
                  'missing or repeated first submission')
            _need(change > 0 and 0 <= early-p['early'] <= change and (not early or source and p['direct']),
                  'invalid publication delta')
            self.sites[p['profile']] += change
            self.totals['published'] += change
            self.totals['indexed'] += change*p['indexed']
            self.totals['particles'] += change*(p['stride'] == 40)
            self.totals['shared'] += change*p['direct']
            self.totals['privateDepth'] += change*p['depth']
            self.totals['borrowed'] += change*p['borrowed']
            self.totals['early'] += early-p['early']
            self.totals['saved_maps'] += (early-p['early'])*(1+p['indexed'])
            p.update(published=n, early=early)
        elif tag == 'summary':
            d = _counters(row, _SUMMARY)
            _need(row['stage'] in ('active', 'retire') and d['requests'] == d['eligible']+d['other'] and
                  d['eligible'] == d['proofs']+d['published']+d['stock'], 'unaccounted strip input')
            _need(d['proofs'] == len(self.tickets) and d['accepted'] == d['exact']+d['bounded'] and
                  all(d[k] == self.approved[k] for k in ('exact', 'bounded')), 'incorrect proof totals')
            for k in ('indexed', 'particles', 'published', 'shared', 'privateDepth'):
                _need(d[k] == self.totals[k], 'unverified '+k+' total')
            _need(all(n >= self.last.get(k, 0) for k, n in d.items()), 'decreasing summary')
            self.pending = dict(d, sites=dict(self.sites), borrowed=self.totals['borrowed'], stage=row['stage'])
        elif tag == 'trailPages':
            v, d = _counters(row, _PAGE), self.pending
            _need(d and v['inFlight']+v['pendingProof'] <= d['stock'] and v['decode12'] == d['decodeDispatches'],
                  'invalid page counts')
            issued = d['published']+d['proofs']
            _need(v['peak'] <= 16 and bool(v['peak']) == bool(issued) and v['appended'] <= issued and
                  v['cached'] <= issued and issued*120 <= v['bytes'] <= issued*229376, 'invalid upload ranges')
            _need(all(n >= self.last.get('pages', {}).get(k, 0) for k, n in v.items()), 'decreasing pages')
            d['pages'] = v
        elif tag == 'trailStream':
            v, d = _counters(row, _STREAM), self.pending
            _need(d and 'pages' in d and v['early'] == self.totals['early'] and
                  v['terminalPublished']+v['early'] == d['published'] and
                  v['mappedBuffersSaved'] == self.totals['saved_maps'] and
                  v['early']*120 <= v['bytesSaved'] <= min(v['early']*229376, d['pages']['bytes']),
                  'invalid stream counts')
            _need(all(n >= self.last.get('stream', {}).get(k, 0) for k, n in v.items()), 'decreasing stream')
            d.update(stream=v, scene=self.scene)
            self.retired = d['stage'] == 'retire'
            self.last, self.pending = d, {}
        else:
            raise ValueError('invalid renderer report')


def review(text: str, mode: str = 'native') -> dict:
    """A valid aggregate never qualifies a map where a raw publication was not witnessed."""
    problems, epochs, names = [], {}, []
    marker = _MAP if _MAP.search(text) else _RESET
    installed = source = False
    for number, line in enumerate(text.splitlines(), 1):
        if found := marker.search(line):
            names.append(found[1] if marker is _MAP else f'mission-{len(names)+1}')
        match = _TAG.search(line)
        if not match:
            continue
        try:
            tag = match[1].removeprefix('trails ')
            if tag == 'installed':
                row = _values(line[match.start(1):].removeprefix('trails '))
                _need(not installed and mode in ('native','proof') and row['mode'] == mode and
                      all(row[k] == '1' for k in ('installed','verified','indexed','offlineOnly')) and
                      row['verifiedSites'] == '1/1', 'unverified or duplicated install')
                installed = True
                continue
            if tag == 'stream source':
                row = _values(line[match.start(1):].removeprefix('stream '))
                _need(row['source'] in ('0','1') and row['terminal'] == '1', 'invalid early stream registration')
                source = row['source'] == '1'
                continue
            _need(installed, 'no matching trail installation')
            row = _values(line[match.end():])
            generation = _int(row['generation'])
            _need(generation and generation < 1 << 32, 'invalid generation')
            scene = max(0,len(names)-1)
            if generation not in epochs:
                _need(not epochs or generation>max(epochs), 'old generation reopened')
                epochs[generation] = _Epoch(scene)
            epoch = epochs[generation]
            _need((generation == max(epochs) and epoch.scene == scene) or row.get('stage') == 'retire',
                  'generation used by another scene')
            epoch.receive(tag,row,source)
        except (KeyError,ValueError,OverflowError) as exc:
            if len(problems)<24:
                problems.append(f'line {number}: {exc}')
    if not installed:
        problems.append('missing trail installation')
    generations = {str(i):e.last for i,e in epochs.items() if e.last}
    for generation, epoch in epochs.items():
        if epoch.pending or not epoch.last:
            problems.append(f'incomplete report in generation {generation}')
        elif mode=='proof' and epoch.last['published']:
            problems.append('proof mode published a draw')
    names = names or ['scene']
    unobserved=[]
    for i,name in enumerate(names):
        witnesses = [g for g in generations.values() if g['scene']==i and g['accepted'] and
                     (g['published'] or mode=='proof')]
        if not witnesses:unobserved.append(name)
    if unobserved:problems.append('no confirmed trial or native delivery in '+', '.join(unobserved))
    totals, sites, pages = Counter(), Counter(), Counter()
    for g in generations.values():
        totals.update({k:g[k] for k in _SUMMARY.split()})
        sites.update(g['sites'])
        totals.update(early=g['stream']['early'], saved_maps=g['stream']['mappedBuffersSaved'],borrowed=g['borrowed'])
        pages.update({k:n for k,n in g['pages'].items() if k!='peak'})
        pages['peak']=max(pages['peak'],g['pages']['peak'])
    required = sorted(profile[0] for profile in _ROUTES.values())
    missing = [k for k in required if not sites[k]]
    coverage = {}
    if 'RCOV begin ' in text:
        import render_coverage
        try:
            receipt=render_coverage.parse(text.splitlines())
            coverage = dict(finished=receipt['finished'], version=receipt['begin']['version'],
                            channels=receipt.get('channels',{}).get('trails',{}))
        except (KeyError, ValueError) as exc:
            problems.append(f'invalid RCOV report: {exc}')
    return dict(verified=not problems,complete=not problems and not missing and not totals['stock'],
                problems=problems,installed=installed,mode=mode,generations=generations,scenes=names,
                unobserved=unobserved,unobserved_routes=missing,sites=dict(sites),pages=dict(pages),
                lighting={k:sites[k] for k in ('pixel_lit','vertex_lit')},coverage=coverage,
                **{k:totals[k] for k in (*_SUMMARY.split(),'early','saved_maps','borrowed')})
