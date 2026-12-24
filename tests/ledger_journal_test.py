"""The ledger's snapshot + append-only journal (pylib/ledger.py): an install no longer rewrites the whole ledger file
once per file it puts, and a crash at any point still leaves a ledger that names every file a finished put wrote.
A fake game directory; nothing of the real game is read or written."""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import ledger  # noqa: E402
import modfiles  # noqa: E402

checks = 0


def check(cond: bool, what: str) -> None:
    global checks
    checks += 1
    if not cond:
        raise SystemExit(f'FAIL: {what}')


def make_game(temp: str, name: str = 'game') -> str:
    game = os.path.join(temp, name, 'game')
    os.makedirs(os.path.join(game, 'Mods', 'OBJECT'))
    return game


def fresh(game: str) -> dict:
    """The ledger as another process starting now would read it."""
    ledger._SNAPSHOTS.clear()
    return ledger.Ledger(game).files


def jpath(game: str, gen: int) -> str:
    return os.path.join(game, 'Mods', f'{ledger.JOURNAL_PREFIX}{gen}{ledger.JOURNAL_SUFFIX}')


def ledger_tail(path: str) -> bytes:
    with open(path, 'rb') as f:
        return f.read()[-1:]


CHILD = r'''
import os, sys
sys.path[:0] = sys.argv[1:2]
import ledger
game, count, mode = sys.argv[2], int(sys.argv[3]), sys.argv[4]
led = ledger.Ledger(game)
for i in range(count):
    led.put('jets', f'OBJECT/F{i}.SGO', b'x%d' % i)
    print(i, flush=True)                      # printed only after put returned: a finished put
if mode == 'file-then-die':                   # the file is written, its ledger line is not (the one-file window)
    from modfiles import atomic_write
    atomic_write(led.disk('OBJECT/LAST.SGO'), b'last')
os._exit(1)                                   # no cleanup of any kind
'''

with tempfile.TemporaryDirectory(prefix='edf6vc-journal-') as temp:
    # ------------------------------------------------------------ the snapshot is rewritten rarely, not per put
    game = make_game(temp)
    snapshot = os.path.join(game, 'Mods', ledger.MANIFEST)
    rewrites = []
    real_write = modfiles.atomic_write

    def counting(path: str, data: bytes) -> None:
        if path == snapshot:
            rewrites.append(len(data))
        real_write(path, data)

    ledger.atomic_write = counting
    old_limit = ledger.JOURNAL_LIMIT
    ledger.JOURNAL_LIMIT = 20000
    try:
        led = ledger.Ledger(game)
        for i in range(300):
            led.put('jets', f'OBJECT/F{i}.SGO', b'data%d' % i)
        check(len(rewrites) < 300 // 10, f'300 puts rewrote the snapshot {len(rewrites)} times')
        check(len(rewrites) >= 2, 'the journal limit did compact the snapshot')
        files = fresh(game)
        check(set(files) == {f'OBJECT/F{i}.SGO' for i in range(300)}, 'a fresh reader sees every put (snapshot + journal)')
        check(all(e['owners'] == ['jets'] and e['sha'] == hashlib.sha256(b'data%d' % int(k[8:-4])).hexdigest()
                  for k, e in files.items()), 'owners and hashes intact')
        check(files == led.files, 'the live object and a fresh read agree')
        gens = sorted(led._journals())
        check(len(gens) <= 2, f'stale journals are cleaned up (left: {gens})')

        # ---------------------------------------------------- a stale generation's journal is never replayed
        stale = jpath(game, 0)
        with open(stale, 'wb') as f:
            f.write(json.dumps({'set': {'OBJECT/GHOST.SGO': {'owners': ['jets'], 'sha': 'x'}}}).encode() + b'\n')
        check('OBJECT/GHOST.SGO' not in fresh(game), 'a journal of an older generation is ignored (compaction died before deleting it)')
        os.remove(stale)
    finally:
        ledger.atomic_write = real_write
        ledger.JOURNAL_LIMIT = old_limit

    # ------------------------------------------------------------ release goes through the journal too, one line
    led = ledger.Ledger(game)
    deleted, _ = led.release('jets', [f'OBJECT/F{i}.SGO' for i in range(100)])
    check(len(deleted) == 100 and len(fresh(game)) == 200, 'release of 100 files recorded')
    check(len(ledger.Ledger(game).owned_by('jets')) == 200, 'and the rest still owned')

    # ------------------------------------------------------------ a torn last line is a save that never returned
    game2 = make_game(temp, 'torn')
    led = ledger.Ledger(game2)
    led.put('jets', 'OBJECT/A.SGO', b'a')
    led.put('jets', 'OBJECT/B.SGO', b'b')
    journal = jpath(game2, 0)
    with open(journal, 'ab') as f:
        f.write(b'{"set": {"OBJECT/C.SGO": {"owne')   # power cut in the middle of the third save
    check(set(fresh(game2)) == {'OBJECT/A.SGO', 'OBJECT/B.SGO'}, 'the unfinished line is ignored, the finished ones kept')
    led = ledger.Ledger(game2)
    led.put('jets', 'OBJECT/D.SGO', b'd')
    check(set(fresh(game2)) == {'OBJECT/A.SGO', 'OBJECT/B.SGO', 'OBJECT/D.SGO'}, 'the next save works over the torn tail')
    current = led._snapshot().gen
    check(current == 1, 'the torn journal was left behind by a snapshot rewrite (generation 1)')
    check(not os.path.isfile(jpath(game2, current)) or ledger_tail(jpath(game2, current)) == b'\n',
          'no torn bytes are appended to: the new generation starts clean')
    led.put('jets', 'OBJECT/E.SGO', b'e')
    check(set(fresh(game2)) == {'OBJECT/A.SGO', 'OBJECT/B.SGO', 'OBJECT/D.SGO', 'OBJECT/E.SGO'}, 'and appends go on')

    # ------------------------------------------------------------ a damaged middle line is an error, not skipped
    game3 = make_game(temp, 'bad')
    led = ledger.Ledger(game3)
    led.put('jets', 'OBJECT/A.SGO', b'a')
    led.put('jets', 'OBJECT/B.SGO', b'b')
    with open(jpath(game3, 0), 'r+b') as f:
        f.seek(2)
        f.write(b'\x00\x00\x00')
    ledger._SNAPSHOTS.clear()
    try:
        ledger.Ledger(game3)
    except ValueError:
        check(True, 'corruption in a finished line raises')
    else:
        check(False, 'corruption in a finished line must raise')

    # ------------------------------------------------------------ a killed process: every finished put is in the ledger
    for mode in ('die', 'file-then-die'):
        game4 = make_game(temp, mode)
        proc = subprocess.run([sys.executable, '-c', CHILD, os.path.join(ROOT, 'pylib'), game4, '40', mode],
                              capture_output=True, text=True)
        check(proc.returncode == 1, f'{mode}: the child died by os._exit ({proc.returncode}: {proc.stderr[-300:]})')
        finished = [int(x) for x in proc.stdout.split()]
        files = fresh(game4)
        check(finished == list(range(40)) and set(files) == {f'OBJECT/F{i}.SGO' for i in range(40)},
              f'{mode}: all 40 finished puts are in the ledger of the killed process')
        deleted, kept = ledger.Ledger(game4).release('jets')
        check(len(deleted) == 40 and not kept, f'{mode}: uninstall removes every finished put')
        left = os.listdir(os.path.join(game4, 'Mods', 'OBJECT'))
        check(left == (['LAST.SGO'] if mode == 'file-then-die' else []),
              f'{mode}: only the file whose put had not returned can be left over ({left})')
        check(not [n for n in os.listdir(os.path.join(game4, 'Mods')) if n.startswith('.edf6vc_files')],
              f'{mode}: nothing left of the ledger once empty (snapshot and journals)')

    # ------------------------------------------------------------ compact() folds the journal into the snapshot
    game5 = make_game(temp, 'c')
    led = ledger.Ledger(game5)
    for i in range(5):
        led.put('sub', f'OBJECT/S{i}.SGO', b's%d' % i)
    led.compact()
    with open(os.path.join(game5, 'Mods', ledger.MANIFEST), encoding='utf-8') as f:
        check(len(json.load(f)['files']) == 5, 'compact: the snapshot file alone holds all five')

    # ------------------------------------------------------------ nothing written since: no re-read, no whole merge
    # (2026-12-02: a reinstall's edf41 objects step spent ~40 s copying and merging the whole ledger once per need)
    game6 = make_game(temp, 's')
    led = ledger.Ledger(game6)
    for i in range(50):
        led.put('jets', f'OBJECT/N{i}.SGO', b'n%d' % i)
    merges = []
    real_merge = ledger.merge_files
    ledger.merge_files = lambda *a: merges.append(1) or real_merge(*a)
    try:
        for i in range(50):
            led.need('sub', f'OBJECT/N{i}.SGO')       # each saves a change: this object's line alone
        for i in range(50):
            led.need('sub', f'OBJECT/N{i}.SGO')       # each a no-op
        check(not merges, f'own changes and no-ops merge nothing whole ({len(merges)} merges)')
        check(all(fresh(game6)[f'OBJECT/N{i}.SGO']['owners'] == ['jets', 'sub'] for i in range(50)),
              'and every change is in the ledger')
        led = ledger.Ledger(game6)
        other = ledger.Ledger(game6)
        other.put('sub', 'OBJECT/OTHER.SGO', b'o')     # another writer: the next change merges onto it
        led.need('jets', 'OBJECT/OTHER.SGO')
        check(len(merges) >= 1 and 'OBJECT/OTHER.SGO' in led.files, 'another writer\'s line: re-read and merged')
        led.put('jets', 'OBJECT/MINE.SGO', b'm')
        other.release('sub', ['OBJECT/N0.SGO'])
        files = fresh(game6)
        check(files['OBJECT/OTHER.SGO']['owners'] == ['sub', 'jets'] and 'OBJECT/MINE.SGO' in files
              and files['OBJECT/N0.SGO']['owners'] == ['jets'], 'both writers\' changes kept')
        led._refresh()
        check(led.files == files, 'the object reads the other writer\'s change before its next operation')
    finally:
        ledger.merge_files = real_merge

    # ------------------------------------------------------------ a save does not read its own line back; many closures, one line
    game7 = make_game(temp, 'o')
    led = ledger.Ledger(game7)
    flushed, opened = [], []
    real_fsync, real_open = os.fsync, open
    os.fsync = lambda fd: flushed.append(1) or real_fsync(fd)
    ledger.open = lambda path, *a, **k: opened.append(str(path)) or real_open(path, *a, **k)
    try:
        for i in range(10):
            led.put('jets', f'OBJECT/R{i}.SGO', b'r%d' % i)
        check(len(flushed) == 20, f'each put flushes its file and its ledger line ({len(flushed)} for 10 puts)')
        check(not any(path.endswith(ledger.JOURNAL_SUFFIX) for path in opened), 'its own line is not read back')
        other = ledger.Ledger(game7)
        other.put('sub', 'OBJECT/THEIRS.SGO', b't')
        opened.clear()
        led.put('jets', 'OBJECT/R10.SGO', b'r10')
        check(led.files == fresh(game7) and 'OBJECT/THEIRS.SGO' in led.files, 'another writer\'s line before ours is replayed')
        flushed.clear()
        led.remember_all_dependencies('jets', {f'OBJECT/R{i}.SGO': [f'OBJECT/R{i}.SGO', 'OBJECT/R0.SGO'] for i in range(10)})
        check(len(flushed) == 1, f'ten closures are one flushed line ({len(flushed)})')
    finally:
        os.fsync = real_fsync
        del ledger.open
    one = ledger.Ledger(make_game(temp, 'p'))
    for i in range(10):
        one.put('jets', f'OBJECT/R{i}.SGO', b'r%d' % i)
        one.remember_dependencies('jets', f'OBJECT/R{i}.SGO', [f'OBJECT/R{i}.SGO', 'OBJECT/R0.SGO'])
    files = fresh(game7)
    check(all(files[k] == entry for k, entry in one.files.items()), 'and record what one call each does')
    led = ledger.Ledger(game7)
    try:
        led.remember_all_dependencies('jets', {'OBJECT/R1.SGO': [], 'OBJECT/THEIRS.SGO': [], 'OBJECT/R2.SGO': []})
        check(False, 'a root another tool wrote is refused')
    except ValueError:
        pass
    files = fresh(game7)
    check(files['OBJECT/R1.SGO']['dependencies']['jets']['files'] == [] and files['OBJECT/R2.SGO'] == one.files['OBJECT/R2.SGO'],
          'the closures before the refused one are saved, none after it')

print(f'ledger_journal_test: {checks} checks passed')
