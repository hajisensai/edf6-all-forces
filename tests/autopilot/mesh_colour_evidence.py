"""Verify the private image proof and the actual lifetime of each opaque run.

Sparse submission logs cannot prove a negative. A certified generation may
be replaced without publication only when its own counters, cancellation
and the following rebind agree. Older logs have no such exception.
"""
from __future__ import annotations

import re


def _require(condition, reason):
    if not condition:
        raise ValueError(reason)


def _numbers(values, *keys):
    result = tuple(int(values[key]) for key in keys)
    _require(min(result) >= 0, 'negative publication counter')
    return result


class _Run:
    """One independently qualified interval in the live commander list."""

    def __init__(self, lane, ledger, publish):
        self.lane, self.ledger, self.publish = lane, ledger, publish
        self.group = None
        self.published = False
        self.view = self.proof_view = self.last_submit = 0
        self.totals = self.baseline = (0, 0, 0)
        self.models = self.restored = self.resolved = self.renewed = 0
        self.replacement = None
        self.attempts = self.reports = self.retired = 0
        self.discarded = self.last_commit = 0
        self.loss = self.restart = None
        self.visits, self.retired_missing = [], []
        self.proofs, self.excluded, self.rebinds, self.superseded = [], [], [], []
        self.stats = {}
        self.last_scan = {}
        self.candidates = 0

    def availability(self):
        # These observations explain a result. They never convert a
        # sampled interval into proof of absence or an actual submission.
        if self.resolved != len(self.rebinds) or self.replacement:
            status = 'awaiting-resumption'
        elif self.group and self.published:
            status = 'publication-observed'
        elif self.group:
            status = 'proof-only'
        elif self.restart is not None:
            status = 'retired-missing-group'
        elif self.retired:
            status = 'retired-owner'
        elif self.excluded:
            status = 'insufficient-visible-coverage'
        elif self.discarded:
            status = 'interrupted-qualification'
        elif not self.last_scan:
            status = 'unobserved'
        elif not self.last_scan.get('multiple'):
            status = 'no-pair-in-last-sample'
        elif self.last_scan.get('pairs') and self.last_scan.get('stablePairs') == 0:
            status = 'no-stable-pair-in-last-sample'
        else:
            status = 'awaiting-proof'
        return dict(lane=self.lane, status=status, last_scan=self.last_scan, candidates=self.candidates,
                    discarded=self.discarded, proofs=len(self.proofs), submitted_reports=self.reports,
                    replacements=len(self.rebinds), resumed=self.renewed, superseded=len(self.superseded))

    def shape(self, v):
        group = _numbers(v, 'generation', 'models', 'draws', 'indices', 'textures')
        generation, models, draws, indices, textures = group
        _require(generation == len(self.rebinds) and 2 <= models <= draws <= 256 and indices and textures,
                 'invalid model count or non-contiguous binding generation')
        return group

    def account(self, v, first=False):
        """Validate even the native draws between sparse submission reports."""
        if not self.ledger:
            return
        totals = _numbers(v, 'batches', 'native', 'nativeIndices')
        batches, draws, indices = (a-b for a, b in zip(totals, self.totals))
        _require(batches >= 0 and (not first or batches == 1), 'unrecorded first submission')
        if batches:
            _require(self.group and (self.published or first) and
                     draws == batches*self.group[2] and indices == batches*self.group[3],
                     'unproved native counter increase')
            self.models += batches*self.group[1]
        else:
            _require(draws == indices == 0, 'native content changed without a batch')
        self.totals = totals

    def proof(self, body, v, view):
        self.attempts += 1
        _require(not self.group and view > self.view, 'overlapping or out-of-order proof')
        self.account(v)
        group = self.shape(v)
        generation, models, draws, _, _ = group
        self.loss = None
        self.visits.clear()
        if self.restart is not None:
            _require(self.restart == (generation, models, draws, group[3]) and view > self.view,
                     'fresh candidate required after group retirement')
            self.restart = None
        width, height = map(int, v['size'].split('x'))
        left, right = map(int, v['depth'].split('/'))
        size, pixels, split, early, late = _numbers(v, 'bytes', 'coverage', 'split', 'prefixPixels', 'suffixPixels')
        _require(int(v['hr'], 16) == int(v['different']) == int(v['mask'], 16) == int(v['delta']) == 0 and
                 0 < width <= 16384 and 0 < height <= 16384 and size == width*height*40 and
                 0 <= left == right <= width*height, 'incomplete or differing model image')
        _require(v['checkpoint'] == '1' and models//2 <= split <= draws-(models-models//2) and
                 early+late <= pixels <= width*height, 'invalid model checkpoint')
        record = dict(lane=self.lane, view=view, width=width, height=height, bytes=size, changes=pixels,
                      models=models, generation=generation, split=split, prefix_pixels=early, suffix_pixels=late)
        if v['qualified'] == '1':
            _require(v['status'] == 'identical' and early and late, 'missing two-sided model coverage')
            self.proofs.append(record)
            self.group = group
            self.proof_view, self.baseline, self.published = view, self.totals, False
        else:
            _require(v['qualified'] == '0' and
                     ((not pixels and not left and 'status=no coverage ' in body) or
                      (pixels and not min(early, late) and v['status'] == 'one-sided')),
                     'invalid model coverage exclusion')
            self.excluded.append(record)
        self.view = view

    def replay(self, v):
        held, restored = _numbers(v, 'captured', 'replayed')
        _require(self.group and held == restored < self.group[2], 'incomplete ordered replay')
        if self.ledger:
            _require(int(v['proofView']) == self.proof_view and int(v['recorded']) == held and
                     v['executed'] == v['copiedDepth'] == '0', 'replay after submission or wrong proof')
        return held

    def replace_unused(self, v, view):
        _require(self.ledger and self.publish and self.group and not self.published and
                 view > self.view and not self.replacement, 'unverified supersession')
        held = self.replay(v)
        previous, following = _numbers(v, 'generation', 'next')
        self.account(v)
        _require(previous == len(self.rebinds) and following == previous+1 and
                 self.baseline == self.totals == _numbers(v, 'proofBatches', 'proofNative', 'proofIndices'),
                 'superseded generation has an intervening publication')
        self.replacement = (view, previous, following, held, self.totals)

    def rebind(self, v, view, body):
        _require(self.publish and self.group and view > self.view, 'replacement without an active proof')
        held = self.replay(v)
        self.account(v)
        previous, following = len(self.rebinds), int(v['generation'])
        _require(following == previous+1 and (not self.ledger or
                 (int(v['previous']) == previous and int(v['ordinal']) == held)),
                 'non-contiguous replacement or wrong prefix')
        if not self.published:
            _require(self.replacement == (view, previous, following, held, self.totals),
                     'missing explicit supersession before first native submission')
            self.superseded.append(dict(lane=self.lane, generation=previous, next=following,
                                        proof_view=self.proof_view, view=view, captured=held,
                                        replayed=held, batches=self.totals[0]))
            if previous and self.resolved != previous:
                _require(self.rebinds[-1]['outcome'] == 'pending', 'already resolved generation')
                self.rebinds[-1]['outcome'] = 'superseded'
            self.resolved = previous
        _require(self.resolved == previous, 'unresolved previous generation')
        self.loss = None
        self.visits.clear()
        if v.get('lostOrder') == '1':
            _require(self.ledger and self.published and ' reason=opaque boundary slot=' in body,
                     'only a published group split by a real boundary can retire')
            self.loss = (following, self.proof_view, self.attempts, self.discarded)
        self.replacement = self.group = None
        self.published = False
        self.rebinds.append(dict(lane=self.lane, number=following, view=view, captured=held,
                                 replayed=held, reason=v['reason'], outcome='pending'))
        self.restored += held
        self.view = view

    def submit(self, v, view):
        _require(self.publish and self.group and self.shape(v) == self.group and view > self.view and
                 v['shared'] == '7F' and v['directDepth'] == '0', 'unapproved model publication')
        count = int(v['batches'])
        _require(count > self.last_submit and (not self.ledger or count > self.totals[0]),
                 'repeated or stale native submission')
        resume = self.resolved != len(self.rebinds)
        self.account(v, first=not self.published)
        if self.ledger:
            _require(int(v['proofView']) == self.proof_view and int(v['resumed']) == int(resume),
                     'incorrect model resumption')
        if resume:
            _require(not self.published and self.resolved+1 == len(self.rebinds) and
                     self.rebinds[-1]['outcome'] == 'pending', 'duplicate generation resumption')
            self.rebinds[-1].update(outcome='resumed', first_batch=count, submission_view=view)
            self.renewed += 1
            self.resolved += 1
        self.published = True
        self.reports += 1
        self.last_submit, self.view = count, view
        self.last_commit = view

    def absent(self, v, view, peer):
        """An absent pair cannot waive a failed image proof or a changed material."""
        _require(self.loss and self.loss == _numbers(v, 'generation', 'proofView', 'attempts', 'discarded') and
                 view > self.view and not self.group and self.resolved+1 == len(self.rebinds),
                 'no pending broken model interval')
        self.account(v)
        entries, expected, actors, consumed = _numbers(v, 'entries', 'expected', 'actors', 'consumed')
        groups, single, multiple = _numbers(v, 'groups', 'single', 'multiple')
        _require(v['lists'] == '1' and 0 < groups == single <= actors == consumed <= entries == expected <= 65536 and
                 not multiple and _numbers(v, 'excluded', 'unsupported', 'duplicates') == (0, 0, 0),
                 'incomplete or eligible opaque list')
        unlinked, delegated = _numbers(v, 'unlinked', 'delegated')
        tag, commit, batches, draws, indices = _numbers(v, 'peerView', 'peerCommit', 'peerBatches',
                                                        'peerDraws', 'peerIndices')
        _require(unlinked == delegated, 'unexplained opaque rows')
        if delegated:
            _require(peer and peer.group and peer.published and peer.group[2] == delegated and
                     tag == peer.proof_view and commit == view >= peer.view and
                     (batches > peer.totals[0] or peer.last_commit == view),
                     'missing other-lane ownership evidence')
            peer.account(dict(batches=batches, native=draws, nativeIndices=indices))
            peer.last_commit = view
        else:
            _require(not any((tag, commit, batches, draws, indices)), 'unclaimed other-lane metadata')
        serial, streak = _numbers(v, 'serial', 'streak')
        if streak == 1:
            self.visits.clear()
        _require(serial and 1 <= streak == len(self.visits)+1 <= 3 and
                 (not self.visits or serial == self.visits[-1]['serial']+1),
                 'non-consecutive missing group evidence')
        self.visits.append(dict(view=view, serial=serial, entries=entries, actors=actors,
                                singles=single, delegated=delegated))
        self.view = view

    def retire_missing(self, v, view):
        _require(self.loss and self.loss[:2] == _numbers(v, 'generation', 'proofView') and
                 not self.group and len(self.visits) == int(v['streak']) == 3 and view == self.view and
                 int(v['serial']) == self.visits[-1]['serial'] and int(v['renewed']) == self.renewed and
                 int(v['retired']) == len(self.retired_missing)+1 and self.rebinds[-1]['outcome']=='pending',
                 'missing evidence for interval retirement')
        self.account(v)
        self.retired_missing.append(dict(lane=self.lane, generation=self.loss[0],
                                         proof_view=self.loss[1], visits=self.visits.copy()))
        self.rebinds[-1]['outcome'] = 'retired_missing'
        self.resolved = self.loss[0]
        self.loss, self.restart = None, ()
        self.visits.clear()

    def coverage(self, v):
        stats = {k:int(n) for k, n in v.items() if n.isdecimal()}
        _require(stats.get('merged', 0) == stats.get('batches', 0) and
                 2*stats.get('batches', 0) <= stats.get('submittedModels', 0) <= stats.get('native', 0) and
                 stats.get('native', 0) <= stats.get('linkedDraws', 0) <= stats.get('draws', 0) and
                 stats.get('nativeIndices', 0) <= stats.get('linkedIndices', 0) <= stats.get('indices', 0),
                 'impossible multi-model coverage')
        self.account(v)
        if self.ledger:
            _require(stats['views'] >= self.view and stats['failed'] == 0 and
                     stats['proof'] == self.attempts and stats['approved'] == len(self.proofs) and
                     stats['rebinds'] == len(self.rebinds) and stats['renewed'] == self.renewed and
                     stats['superseded'] == len(self.superseded) and stats['resolved'] == self.resolved and
                     stats.get('retiredMissing', 0) == len(self.retired_missing) and
                     stats['replayed'] == self.restored and stats['submittedModels'] == self.models and
                     (not self.publish or not stats['stop']) and
                     (self.resolved == len(self.rebinds) or stats['waiting'] == 1),
                     'coverage disagrees with model lifecycle')
            _require(stats['streamDraws'] >= stats['draws'] and stats['streamIndices'] >= stats['indices']
                     and stats['streamDraws'] >= self.stats.get('streamDraws', 0)
                     and stats['streamIndices'] >= self.stats.get('streamIndices', 0),
                     'invalid full stream counters')
            if not self.lane:
                _require(stats['streamDraws'] == stats['draws'] and stats['streamIndices'] == stats['indices'],
                         'primary draw denominator changed')
        self.stats = stats

    def consume(self, event, body, v, peer):
        _require(not self.replacement or event == 'rebind', 'missing immediate rebind after supersession')
        _require(len(self.visits) < 3 or event == 'retiredMissing', 'missing interval retirement marker')
        if event == 'coverage':
            self.coverage(v)
            return
        if event == 'scan':
            self.last_scan = {k:int(n) for k,n in v.items() if n.isdecimal()}
            if 'stablePairs' in self.last_scan:
                _require(0 <= self.last_scan['stablePairs'] <= self.last_scan['pairs'] and
                         self.last_scan['minimum'] >= 4, 'invalid adjacency sample')
        if event == 'candidate':
            self.candidates += 1
        if event == 'candidate' and self.restart is not None:
            _require(int(v['view']) > self.view, 'stale candidate after retirement')
            self.restart = (len(self.rebinds), *_numbers(v, 'models', 'draws', 'indices'))
            self.view = int(v['view'])
        if event in ('candidate', 'scan', 'discover'):
            return
        view = int(v['view'])
        if event == 'proof':
            self.proof(body, v, view)
        elif event == 'superseded':
            self.replace_unused(v, view)
        elif event == 'rebind':
            self.rebind(v, view, body)
        elif event == 'absent':
            self.absent(v, view, peer)
        elif event == 'retiredMissing':
            self.retire_missing(v, view)
        elif event == 'submitted':
            self.submit(v, view)
        elif event == 'departed':
            _require(self.group and self.published and view >= self.view and int(v['total']) == self.retired+1,
                     'unverified model retirement')
            if self.ledger:
                _require(int(v['proofView']) == self.proof_view and int(v['generation']) == len(self.rebinds),
                         'retirement of a different binding')
            self.account(v)
            self.retired += 1
            self.view, self.group, self.published = view, None, False
        elif event == 'discarded':
            _require(not self.group and int(v['replayed']) == 0 and int(v['original']) >= 0 and
                     view >= self.view and int(v['generation']) == len(self.rebinds),
                     'invalid interrupted private proof')
            self.view = view
            self.loss = None
            self.visits.clear()
            self.discarded += 1
            if self.restart is not None:
                self.restart = ()
        elif event == 'excluded':
            _require(self.excluded and self.excluded[-1]['view'] == view and
                     int(v['generation']) == len(self.rebinds), 'unverified model exclusion')
        else:
            raise ValueError('stopped or unrecognized model event '+event)


class _Isolated:
    """A separately proved single owner cannot satisfy a joint claim."""

    def __init__(self):
        self.key = self.shape = None
        self.view = self.proof_view = self.depth = self.textures = 0
        self.totals, self.observed = (0, 0, 0), (0, 0)
        self.replayed = self.depth_bytes = 0
        self.published = False
        self.trials = []

    def account(self, v, publish=False):
        totals = _numbers(v, 'batches', 'native', 'nativeIndices')
        count, draws, indices = (a-b for a, b in zip(totals, self.totals))
        _require(count >= 0 and (not publish or count > 0) and
                 (self.published or count == int(publish)) and
                 (draws, indices) == tuple(count*c for c in self.shape),
                 'unproved isolated model counters')
        if count:
            _require(self.proof_view, 'isolated publication before qualification')
            self.depth_bytes += count*self.depth
        self.totals = totals

    def consume(self, event, v, run, peer):
        if event == 'singleStopped':
            raise ValueError('isolated model stopped: '+v.get('reason','unknown'))
        view = int(v['view'])
        key = _numbers(v, 'lane', 'generation', 'trial')
        _require(run.ledger and run.publish and run.restart == () and not run.group and
                 run.retired_missing and key[1] == run.resolved == len(run.rebinds) and
                 view >= self.view, 'no retired slot for an isolated owner')
        if event == 'singleCandidate':
            _require(not self.key and peer and peer.published and peer.group and
                     key[2] == len(self.trials)+1 and
                     run.retired_missing[-1]['visits'][-1]['view'] < int(v['first']) < view and
                     int(v['peerProof']) == peer.proof_view and view >= peer.view and
                     (int(v['peerBatches']) > peer.totals[0] or peer.last_commit == view),
                     'isolated model lacks stable disjoint observations')
            peer.account(dict(batches=v['peerBatches'], native=v['peerNative'], nativeIndices=v['peerIndices']))
            draws, indices, total, workload = _numbers(v, 'draws', 'indices', 'streamDraws', 'streamIndices')
            _require(v['models'] == '1' and 2 <= draws < 256 and draws+peer.group[2] <= total < 2*draws and
                     indices+peer.group[3] <= workload < 2*indices, 'isolated owner is not a majority')
            self.key, self.shape, self.view = key, (draws, indices), view
            self.proof_view = self.depth = self.textures = 0
            self.published = False
            self.trials.append(dict(lane=key[0], generation=key[1], trial=key[2], draws=draws,
                                    indices=indices, original_draws=total, original_indices=workload))
            return
        _require(self.key == key, 'wrong isolated model identity')
        current = self.trials[-1]
        if event == 'singleProof':
            width, height = map(int, v['size'].split('x'))
            pixels = width*height
            changed = int(v['coverage'])
            left, right = map(int, v['depth'].split('/'))
            self.account(v)
            _require('proof' not in current and view > self.view and v['models']=='1' and
                     self.shape == _numbers(v, 'draws', 'indices') and int(v['textures']) > 0 and
                     0 < width <= 16384 and 0 < height <= 16384 and
                     int(v['budget']) == pixels*60+width*min(height,512)*16 and
                     int(v['bytes']) == pixels*40 and int(v['hr'],16) == int(v['different']) ==
                     int(v['delta']) == int(v['mask'],16) == 0 and 0 <= left == right <= pixels,
                     'incomplete isolated image proof')
            current.update(proof=view, bytes=int(v['bytes']), coverage=changed, budget=int(v['budget']))
            if v['qualified']=='1':
                _require(v['status']=='identical' and 0 < changed <= pixels, 'no visible isolated owner')
                self.proof_view, self.depth, self.textures = view, pixels*8, int(v['textures'])
            else:
                _require(v['qualified']=='0' and v['status']=='invisible' and not changed and not left,
                         'invalid isolated exclusion')
            self.view = view
            return
        _require(self.proof_view == int(v['proofView']), 'stale isolated approval')
        seen = _numbers(v, 'observedDraws', 'observedIndices')
        _require(all(a >= b for a, b in zip(seen, self.observed)), 'isolated stream counters regressed')
        self.observed = seen
        if event == 'singleSubmitted':
            _require(self.proof_view and view > self.view and v['models']=='1' and
                     _numbers(v, 'draws', 'indices') == self.shape and int(v['textures']) == self.textures and
                     v['shared']=='7F' and v['directDepth']=='0' and v['depthCopies']=='2' and
                     int(v['depthBytes']) == self.depth and v['readback']=='0', 'invalid isolated model handoff')
            self.account(v, True)
            self.published = True
            current.setdefault('first_submission', view)
        elif event == 'singleCoverage':
            _require(self.published and int(v['replayed']) == self.replayed, 'invalid isolated coverage')
            self.account(v)
        elif event == 'singleRetired':
            held, recorded, restored = _numbers(v, 'captured', 'recorded', 'replayed')
            _require(held == recorded <= self.shape[0] and v['executed'] == v['copiedDepth'] == '0' and
                     v['private'] in ('0','1') and (not held or int(v['private']) == int(not self.proof_view)) and
                     restored == (held if self.proof_view else 0), 'incomplete isolated replay')
            self.account(v)
            self.replayed += restored
            current.update(retired=view, reason=v['reason'], replayed=restored)
            self.key = None
        else:
            raise ValueError('isolated model stopped or unrecognized event')
        self.view = view

    def summary(self):
        return dict(trials=self.trials, batches=self.totals[0], native=self.totals[1],
                    nativeIndices=self.totals[2], replayed=self.replayed, depth_bytes=self.depth_bytes)


def verify_mesh_colour(text: str, requested: str) -> dict:
    """Check legacy strict proofs and the two-run, explicit replacement ledger."""
    if requested not in ('joint', 'jointproof'):
        raise ValueError('unknown joint renderer mode')
    publish = requested == 'joint'
    errors, runs, proof_views = [], {}, set()
    isolated = _Isolated()
    ledger = False
    for line in text.splitlines():
        if 'MESHCOLOR12 ' not in line:
            continue
        body = line.split('MESHCOLOR12 ', 1)[1]
        event = body.partition(' ')[0]
        pairs = re.findall(r'\b(\w+)=([^\s]+)', body)
        v = dict(pairs)
        try:
            _require(len(v) == len(pairs), 'duplicate ledger field')
            if body.startswith('inspect='):
                _require(not runs and v['inspect'] == '0' and v['proof'] == '1' and
                         v['joint'] == '1' and v['publish'] == str(int(publish)),
                         'missing verified joint installation')
                ledger = 'ledger' in v
                count = int(v['lanes']) if ledger else 1
                _require(not ledger or (v['ledger'] == '2' and 1 <= count <= (2 if publish else 1)),
                         'invalid model ledger version or lane count')
                runs = {i:_Run(i, ledger, publish) for i in range(count)}
                continue
            lane = int(v['lane']) if ledger else 0
            _require(lane in runs and (ledger or 'lane' not in v), 'undeclared model lane')
            if lane:
                _require(runs[0].reports, 'secondary run precedes primary publication')
            if event in ('proof','singleProof'):
                view = int(v['view'])
                _require(view not in proof_views, 'multiple full comparisons in one view')
                proof_views.add(view)
            if event.startswith('single'):
                isolated.consume(event, v, runs[lane], runs.get(1-lane))
                runs[lane].view = max(runs[lane].view, int(v['view']))
                continue
            if isolated.key and lane == isolated.key[0]:
                _require(event in ('coverage','scan','discover'), 'overlapping ownership of a retired slot')
            runs[lane].consume(event, body, v, runs.get(1-lane))
        except (ValueError, KeyError) as exc:
            errors.append(f'{event}: {exc}')
            break
    records = list(runs.values())
    if isolated.key and not isolated.published:
        errors.append('unresolved isolated model trial')
    gather = lambda key: [item for run in records for item in getattr(run, key)]
    proofs, rebinds = gather('proofs'), gather('rebinds')
    if not records or not records[0].proofs or (publish and not records[0].reports):
        errors.append('no verified cross-model batch')
    for run in records:
        if run.replacement or run.resolved != len(run.rebinds) or (publish and run.group and not run.published):
            errors.append(f'lane {run.lane} has a material change without fresh proof and resumption')
    stats = dict(records[0].stats) if records else {}
    if ledger:
        # Every lane sees its own eligible subset. Only the primary sees
        # the entire draw stream, including rows delegated to lane 1.
        for key in ('native', 'nativeIndices', 'batches', 'merged', 'submittedModels', 'replayed',
                    'proof', 'approved', 'renewed', 'rebinds', 'superseded', 'resolved',
                    'emptyProofs', 'partialProofs', 'discarded', 'reusedLists', 'failed', 'departed', 'retiredMissing'):
            stats[key] = sum(run.stats.get(key, 0) for run in records)
        stats.pop('lane', None)
        for key, source in (('draws', 'streamDraws'), ('indices', 'streamIndices')):
            stats[key] = stats[source] = max((run.stats.get(source, 0) for run in records), default=0)
        stats['waiting'] = int(any(run.stats.get('waiting', 0) for run in records))
        stats['views'] = max((run.stats.get('views', 0) for run in records), default=0)
        if stats['native'] > stats.get('draws', 0) or stats['nativeIndices'] > stats.get('indices', 0):
            errors.append('combined model runs exceed the original stream')
        if (stats['native'] + isolated.totals[1] > max(stats['draws'], isolated.observed[0]) or
                stats['nativeIndices'] + isolated.totals[2] > max(stats['indices'], isolated.observed[1])):
            errors.append('isolated model counted twice')
    reports = sum(run.reports for run in records)
    return dict(verified=not errors, mode=requested, problems=['MESHCOLOR12 '+e for e in errors],
                proofs=proofs, attempts=sum(run.attempts for run in records), reports=reports,
                last=sum(run.last_submit for run in records), stats=stats, rebinds=rebinds,
                renewed=sum(run.renewed for run in records), superseded=gather('superseded'),
                merged_proofs=len(proofs), merged_reports=reports, excluded=gather('excluded'),
                retired_missing=gather('retired_missing'), isolated=isolated.summary(),
                availability=[run.availability() for run in records],
                lanes=[run.stats for run in records if run.stats])
