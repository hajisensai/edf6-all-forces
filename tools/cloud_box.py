"""Runs a command for this worktree on a Claude cloud machine (Linux x64, 4 cores, 16 GB), to keep work off this PC.

    python tools/cloud_box.py run [--minutes N] -- CMD...     the command in a checkout of this worktree's snapshot
    python tools/cloud_box.py status                          whether a machine is up

The machines and the mailbox are Fushi's (its docs/agent/cloud-units.md): a private git repository, three branches a
machine; the machine runs each call listed on its `-in` branch with bash and puts the output and the exit code on its `-out`
branch. This side takes one machine number of its own (`machine`), which Fushi's scheduler does not reach (it counts up
from 1), and leaves every other branch alone.

Configured in %APPDATA%/EDF6AllForces/cloud-box.json, never in the repository (it is public):
    {"config": "<Fushi's cloud.local.json: box, fireUrl, tokenFile>", "machine": 16}
Without it nothing here runs. The token is read for the wake request only and never printed.

The snapshot: the merge-base with origin/main, cloned there from GitHub, and this worktree's difference from it (uncommitted
and untracked files included) as a patch in the call. No game file goes: only what git would track.
"""
from __future__ import annotations

import base64
import contextlib
import gzip
import json
import msvcrt
import os
import secrets
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA', ''), 'EDF6AllForces', 'cloud-box.json')
HOME = os.path.join(os.environ.get('LOCALAPPDATA', ''), 'edf6-all-forces', 'cloud-box')
PROTOCOL = 1
GONE = 240          # seconds without a push of its: the machine is gone (Fushi's kCloudGone is 210)
ARRIVES = 330       # seconds a machine asked for takes at most (3.5 min as a rule); then another is asked for
ASKS = 3            # times: Fushi asks for machines too, and one that comes takes the lowest number still waiting
COMING = ARRIVES * ASKS
POLL = 5
NAMES = {'GIT_TERMINAL_PROMPT': '0', 'GCM_INTERACTIVE': 'never', 'GIT_AUTHOR_NAME': 'edf6-cloud',
         'GIT_AUTHOR_EMAIL': 'edf6-cloud@localhost', 'GIT_COMMITTER_NAME': 'edf6-cloud',
         'GIT_COMMITTER_EMAIL': 'edf6-cloud@localhost'}

# What a call runs: the checkout (one a machine, a call at a time), the patch, then the command. stdin: a line of the patch.
PRELUDE = r'''set -e
exec 9> "$HOME/edf6.lock"; flock 9
[ -d "$HOME/edf6/.git" ] || git init -q "$HOME/edf6"
cd "$HOME/edf6"
if ! git cat-file -e BASE^{commit} 2> /dev/null; then
  git fetch -q --depth 1 https://github.com/hajisensai/edf6-all-forces.git BASE
fi
git -c advice.detachedHead=false checkout -q -f BASE
git clean -fdq
IFS= read -r patch
printf %s "$patch" | base64 -d | gzip -d > "$HOME/edf6.patch"
[ ! -s "$HOME/edf6.patch" ] || git apply --index --binary --whitespace=nowarn "$HOME/edf6.patch"
if ! python3 -c 'import numpy, PIL, scipy, shapely, packaging' 2> /dev/null; then
  python3 -m pip install -q --break-system-packages numpy pillow scipy 'shapely>=2.1,<3' packaging 1>&2
fi
export PYTHONIOENCODING=utf-8 PYTHONPATH="$PWD/pylib:$PWD/tools:$PWD/testrange:$PWD/tests:$PWD/tests/autopilot:$PWD/autoturret/tools"
exec bash -c "$COMMAND"   # holds fd 9, so the lock, until it ends
'''


class CloudError(Exception):
    pass


def load() -> dict | None:
    """The configuration, or None on a PC without one."""
    try:
        with open(CONFIG, encoding='utf-8') as f:
            mine = json.load(f)
        with open(mine['config'], encoding='utf-8') as f:
            return {**json.load(f), 'machine': int(mine['machine'])}
    except FileNotFoundError:
        return None


def git(*args: str, cwd: str | None = None, data: bytes | None = None, env: dict | None = None) -> bytes:
    r = subprocess.run(['git', '-c', 'http.sslBackend=schannel', *args], cwd=cwd or HOME, input=data, capture_output=True,
                       env={**os.environ, **NAMES, **(env or {})}, timeout=300)
    if r.returncode:
        raise CloudError(f'git {args[0]}: {r.stderr.decode("utf-8", "replace").strip()[-300:]}')
    return r.stdout


def snapshot() -> tuple[str, bytes]:
    """(the commit on GitHub this worktree is based on, the worktree's difference from it as a binary patch)."""
    base = git('merge-base', 'HEAD', 'origin/main', cwd=ROOT).decode().strip()
    with tempfile.TemporaryDirectory(prefix='edf6-cloud-') as d:   # an index of our own: the worktree's stays as it is
        env = {'GIT_INDEX_FILE': os.path.join(d, 'index')}
        git('read-tree', 'HEAD', cwd=ROOT, env=env)
        git('add', '-A', cwd=ROOT, env=env)
        tree = git('write-tree', cwd=ROOT, env=env).decode().strip()
    return base, git('diff', '--binary', '--no-renames', base, tree, cwd=ROOT)


class Box:
    """This PC's end: one machine number, shared by every process here through state.json under a file lock."""

    def __init__(self, config: dict):
        self.remote, self.k = config['box'], config['machine']
        self.config = config
        self.state = os.path.join(HOME, f'state-{self.k}.json')
        if not os.path.isdir(os.path.join(HOME, 'objects')):
            os.makedirs(HOME, exist_ok=True)
            git('init', '-q', '--bare', '.')

    def branch(self, leg: str) -> str:
        return f'claude/cloud-{self.k}-{leg}'

    @contextlib.contextmanager
    def shared(self):
        """The calls of every process here and the wake, read and written by one of them at a time."""
        with open(self.state + '.lock', 'a+b') as lock:
            while True:
                try:
                    lock.seek(0)
                    msvcrt.locking(lock.fileno(), msvcrt.LK_LOCK, 1)   # tries for 10 s
                    break
                except OSError:
                    continue
            try:
                try:
                    with open(self.state, encoding='utf-8') as f:
                        state = json.load(f)
                except (OSError, ValueError):
                    state = {'wake': None, 'wokenAt': 0, 'asked': 0, 'calls': {}}
                yield state
                with open(self.state + '.new', 'w', encoding='utf-8') as f:
                    json.dump(state, f)
                os.replace(self.state + '.new', self.state)
            finally:
                lock.seek(0)
                msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)

    def fetch(self, leg: str) -> str | None:
        """The branch's tip, its objects here; None when there is none."""
        out = git('ls-remote', self.remote, f'refs/heads/{self.branch(leg)}').decode().split()
        if not out:
            return None
        if subprocess.run(['git', 'cat-file', '-e', out[0]], cwd=HOME, capture_output=True).returncode:
            git('fetch', '-q', '--depth', '1', '--no-tags', self.remote, out[0])
        return out[0]

    def read(self, tip: str, path: str) -> bytes | None:
        r = subprocess.run(['git', 'cat-file', 'blob', f'{tip}:{path}'], cwd=HOME, capture_output=True)
        return None if r.returncode else r.stdout

    def out(self) -> tuple[str | None, dict]:
        tip = self.fetch('out')
        return tip, json.loads(self.read(tip, 'state.json') or b'{}') if tip else {}

    def push(self, state: dict) -> None:
        """The `-in` branch, replaced whole by what `state` holds."""
        blobs = {'state.json': json.dumps({'protocol': PROTOCOL, 'wake': state['wake'], 'calls': list(state['calls'])}).encode()}
        entries = [f'100644 blob {self.store(blobs["state.json"])}\tstate.json']
        for call, ids in state['calls'].items():
            sub = git('mktree', data=''.join(f'100644 blob {ids[n]}\t{n}\n' for n in ('cmd', 'stdin')).encode()).decode().strip()
            entries.append(f'040000 tree {sub}\t{call}')
        tree = git('mktree', data=('\n'.join(entries) + '\n').encode()).decode().strip()
        commit = git('commit-tree', tree, '-m', 'edf6').decode().strip()
        git('push', '-q', '--force', self.remote, f'{commit}:refs/heads/{self.branch("in")}')   # our own mailbox branch

    @staticmethod
    def store(data: bytes) -> str:
        return git('hash-object', '-w', '--stdin', data=data).decode().strip()

    @staticmethod
    def alive(state: dict, out: dict) -> bool:
        return (bool(state['wake']) and out.get('wake') == state['wake'] and not out.get('closed')
                and time.time() - out.get('atMs', 0) / 1000 < GONE)

    def fire(self) -> None:
        with open(self.config['tokenFile'], encoding='utf-8') as f:
            token = f.read().strip()
        q = urllib.request.Request(self.config['fireUrl'], data=b'{}', method='POST', headers={
            'Authorization': f'Bearer {token}', 'Content-Type': 'application/json', 'anthropic-version': '2023-06-01',
            'anthropic-beta': 'experimental-cc-routine-2026-04-01'})
        try:
            urllib.request.urlopen(q, timeout=60).close()
        except urllib.error.HTTPError as e:
            raise CloudError(f'the wake request: HTTP {e.code}') from None
        except urllib.error.URLError as e:
            raise CloudError(f'the wake request: {e.reason}') from None

    def wake(self, state: dict, out: dict) -> bool:
        """Asks for a machine unless one is up or on its way; True when it asked. Under shared()."""
        waiting = state['wake'] and out.get('wake') != state['wake'] and time.time() - state['wokenAt'] < COMING
        if self.alive(state, out) or waiting:
            return False
        state['wake'], state['wokenAt'], state['asked'] = secrets.token_hex(8), time.time(), 1
        self.push(state)
        self.fire()
        return True

    def call(self, command: str, stdin: bytes) -> str:
        call = secrets.token_hex(8)
        with self.shared() as state:
            now = time.time()
            state['calls'] = {c: v for c, v in state['calls'].items() if now - v['at'] < 3 * 3600}
            state['calls'][call] = {'cmd': self.store(command.encode()), 'stdin': self.store(stdin), 'at': now}
            _, out = self.out()
            if not self.wake(state, out):
                self.push(state)
        return call

    def end(self, call: str) -> None:
        with self.shared() as state:
            if state['calls'].pop(call, None):
                self.push(state)

    def follow(self, call: str, minutes: float, say, note, stop: threading.Event, up: threading.Event) -> int:
        """Hands the call's output to `say` as it comes (bytes, stdout and stderr together); its exit code. `up` is
        set once the machine is there; `stop` ends the wait."""
        started, seen, tip = time.time(), 0, None
        while not stop.wait(POLL):
            try:
                now, out = self.out()
            except (CloudError, subprocess.TimeoutExpired) as e:   # the next look asks again; `minutes` ends it
                note(f'cloud: {e}')
                now, out = tip, {}
            with self.shared() as state:
                here = self.alive(state, out)
                if not here and not up.is_set() and out.get('wake') != state['wake'] and state['asked'] < ASKS and \
                        time.time() - state['wokenAt'] > ARRIVES * state['asked']:
                    state['asked'] += 1
                    note(f'cloud: no answer yet, asking again ({state["asked"]})')
                    self.fire()
            if here and not up.is_set():
                up.set()
                note(f'cloud: machine {self.k} is up after {time.time() - started:.0f} s')
            if now and now != tip:
                tip = now
                parts = git('ls-tree', '--name-only', f'{tip}:{call}').decode().split() if call in out.get('exits', {}) and \
                    self.read_tree(tip, call) else []
                for p in parts[seen:]:
                    say(self.read(tip, f'{call}/{p}') or b'')
                seen = max(seen, len(parts))
                code = out.get('exits', {}).get(call)
                if here and code is not None:
                    return code
            if up.is_set() and out and not here:
                raise CloudError(f'machine {self.k} went away')
            if time.time() - started > (minutes * 60 if up.is_set() else COMING):
                raise CloudError('no machine came' if not up.is_set() else f'nothing back in {minutes:.0f} min')
        raise CloudError('stopped')

    def read_tree(self, tip: str, call: str) -> bool:
        return not subprocess.run(['git', 'cat-file', '-e', f'{tip}:{call}'], cwd=HOME, capture_output=True).returncode


def run(command: str, minutes: float, say, note, extra: bytes = b'', stop: threading.Event | None = None,
        up: threading.Event | None = None) -> int:
    """`command` (bash) in a checkout of this worktree there; `extra` is its stdin, `stop` and `up` as in Box.follow."""
    config = load()
    if config is None:
        raise CloudError(f'not configured ({CONFIG})')
    base, patch = snapshot()
    box = Box(config)
    script = 'export COMMAND=' + "'" + command.replace("'", "'\\''") + "'\n" + PRELUDE.replace('BASE', base)
    call = box.call(script, base64.b64encode(gzip.compress(patch, mtime=0)) + b'\n' + extra)
    try:
        return box.follow(call, minutes, say, note, stop or threading.Event(), up or threading.Event())
    finally:
        box.end(call)


def main(argv: list[str]) -> int:
    def say(data: bytes) -> None:
        sys.stdout.buffer.write(data)
        sys.stdout.buffer.flush()

    def note(text: str) -> None:
        print(text, file=sys.stderr, flush=True)

    try:
        if argv[:1] == ['status']:
            config = load()
            if config is None:
                print(f'not configured ({CONFIG})')
                return 1
            box = Box(config)
            _, out = box.out()
            with box.shared() as state:
                up = box.alive(state, out)
            print(f'machine {box.k}: {"up" if up else "not up"}, {len(state["calls"])} calls; {json.dumps(out.get("hello", {}))}')
            return 0
        if argv[:1] == ['run'] and '--' in argv:
            at = argv.index('--')
            minutes = float(argv[argv.index('--minutes') + 1]) if '--minutes' in argv[:at] else 60
            return run(' '.join(argv[at + 1:]), minutes, say, note)
    except CloudError as e:
        note(f'cloud: {e}')
        return 3
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
