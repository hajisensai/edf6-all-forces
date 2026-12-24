"""check.py's Python tests on a Claude cloud machine (tools/cloud_box.py), so they do not load this PC.

Only a green there counts, and only one that checked what it would have checked here. Not counted, and run here after all: a
failure, a skip (its exit code or the word in its output), a test that looked for the game or for any other file by a Windows
path (tools/cloud/sitecustomize.py), one no machine came for. Not sent at all: a test given something of the build (an exe,
a DLL), one with a fixture, one whose script branches on the platform, and what is short: sending costs a minute.
"""
from __future__ import annotations

import json
import os
import re
import threading

import cloud_box
import testpool

ROOT = cloud_box.ROOT
WORTH = 120.0    # seconds of this PC's work below which no machine is asked for
PATIENCE = 180.0  # seconds this PC, idle, still waits for a machine to come
MINUTES = 40     # the longest a sent run may take
PLATFORM = re.compile(r'\bsys\.platform\b|\bos\.name\b|\bplatform\.system\b|\bmsvcrt\b|\bwinreg\b|\bctypes\b|WinDLL|windll')
SKIP = re.compile(r'\bskip|跳过|\bno game\b|not found, not', re.I)
OURS = ('PYTHONPATH', 'EDF6_DERIVED_CACHE', 'EDF6_INSTALL_CACHE')   # set there by tools/cloud/run_tests.py


def spec(test: dict) -> dict | None:
    """What a cloud machine is told of a ctest test (testpool.ctest_tests), or None when it must run here."""
    cmd, props = test.get('command') or [], test['props']
    if not cmd or not os.path.basename(cmd[0]).lower().startswith('python') or \
            set(props) - {'ENVIRONMENT', 'LABELS', 'SKIP_RETURN_CODE', 'TIMEOUT'} - \
            ({'WORKING_DIRECTORY'} if not props.get('WORKING_DIRECTORY') or _inside(props['WORKING_DIRECTORY']) in ('', 'build') else set()):
        return None
    args = [_inside(a) for a in cmd[1:]]
    env = {}
    for kv in props.get('ENVIRONMENT') or []:
        k, _, v = kv.partition('=')
        if k not in OURS:
            env[k] = _inside(v)
    given = [*args, *env.values()]
    if any(re.search(r'[A-Za-z]:[/\\]|(^|/)build(/|$)|\.(exe|dll)$', a, re.I) for a in given):
        return None
    script = next((a for a in args if a.endswith('.py')), None)
    if script is None:
        return None
    with open(os.path.join(ROOT, script), encoding='utf-8') as f:
        if PLATFORM.search(f.read()):
            return None
    skip = props.get('SKIP_RETURN_CODE')
    return {'name': test['name'], 'args': args, 'env': env, 'skip': None if skip is None else int(skip),
            'timeout': float(props.get('TIMEOUT') or testpool.DEFAULT_TIMEOUT)}


def _inside(path: str) -> str:
    """A path in this worktree relative to it, '/' between; anything else as it is."""
    p = path.replace('\\', '/')
    root = ROOT.replace('\\', '/')
    return p[len(root) + 1:] if p.lower().startswith(root.lower() + '/') else '' if p.lower() == root.lower() else path


def why_not(done: dict, skip: int | None) -> str | None:
    """Why a test's end there does not count here; None when it is a green one."""
    if skip is not None and done['code'] == skip:
        return 'skipped there'
    if done['code'] != 0:
        return f'exit code {done["code"]} there'
    if done['looked']:
        return f'looked for {done["looked"][0]}'
    if SKIP.search(done['out']):
        return 'says it skipped something'
    return None


class Sent:
    """The tests a cloud machine was given, running there beside this PC's."""

    def __init__(self, specs: list[dict], say=print):
        self.names = {s['name'] for s in specs}
        self.green: dict[str, dict] = {}
        self.refused: dict[str, str] = {}
        self.error: str | None = None
        self._specs = {s['name']: s for s in specs}
        self._say, self._rest = say, b''
        self._stop, self._up = threading.Event(), threading.Event()
        self._thread = threading.Thread(target=self._run, name='cloud-tests', daemon=True)
        self._thread.start()

    def _run(self) -> None:
        try:
            code = cloud_box.run('python3 tools/cloud/run_tests.py', MINUTES, self._take, self._say,
                                 json.dumps(list(self._specs.values())).encode(), self._stop, self._up)
            if code:
                self.error = f'the run there ended with {code}'
        except Exception as e:  # noqa: BLE001 - whatever stops the cloud, the tests run here
            self.error = f'{type(e).__name__}: {e}'

    def _take(self, data: bytes) -> None:
        *lines, self._rest = (self._rest + data).split(b'\n')
        for line in lines:
            try:
                done = json.loads(line)
                name = done['name']
            except (ValueError, KeyError, TypeError):
                continue   # git's and pip's own words
            if name in self._specs:
                why = why_not(done, self._specs[name]['skip'])
                if why:
                    self.refused[name] = why
                else:
                    self.green[name] = done

    def stop(self) -> None:
        self._stop.set()
        self._thread.join()

    def wait(self) -> None:
        """Until it is over; a machine that is still not there when this PC has nothing else to do gets PATIENCE more."""
        self._thread.join(0)
        if self._thread.is_alive() and not self._up.wait(PATIENCE):
            self.stop()
        self._thread.join()


def send(tests: list[dict], want: set[str], costs: dict[str, float], say=print) -> Sent | None:
    """Gives a cloud machine those of the `want` ctest tests it can run; None when there is no cloud, or too little for it."""
    if cloud_box.load() is None:
        return None
    needed = {n for t in tests for k in ('FIXTURES_SETUP',) if t['props'].get(k) for n in [t['name']]}
    specs = [s for t in tests if t['name'] in want and t['name'] not in needed and (s := spec(t))]
    seconds = sum(min(costs.get(s['name'], 5.0), 3600) for s in specs)
    if seconds < WORTH:
        return None
    specs.sort(key=lambda s: -costs.get(s['name'], 5.0))
    say(f'check.py: {len(specs)} Python tests (~{seconds:.0f} s of this PC) go to a cloud machine')
    return Sent(specs, say)
