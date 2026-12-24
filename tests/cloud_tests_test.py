"""check.py's Python tests on a cloud machine (tools/cloud_tests.py, tools/cloud_box.py): which tests go, which ends there
count, and the mailbox itself against a repository on this disk with a stand-in for the machine. Nothing goes out."""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest

import cloud_box
import cloud_tests

ROOT = cloud_box.ROOT.replace('\\', '/')


def ctest(script: str = 'tests/doc_links_test.py', *args: str, **props) -> dict:
    return {'name': 't', 'command': ['C:/Python/python.exe', f'{ROOT}/{script}', *args],
            'props': {'ENVIRONMENT': [f'PYTHONPATH={ROOT}/pylib', 'EDF6_LANG=zh'], 'LABELS': ['x'], **props}}


class WhatGoes(unittest.TestCase):
    def setUp(self):
        self.script = os.path.relpath(__file__, cloud_box.ROOT).replace('\\', '/')
        self.plain = 'tests/testpool_test.py'

    def test_a_plain_python_test_goes_with_paths_of_the_checkout(self):
        got = cloud_tests.spec(ctest(self.plain, '--shard', '0/4', SKIP_RETURN_CODE=77))
        self.assertEqual((got['args'], got['env'], got['skip']), ([self.plain, '--shard', '0/4'], {'EDF6_LANG': 'zh'}, 77))

    def test_what_stays(self):
        for t in (ctest(self.plain, f'{ROOT}/build/x.exe'), ctest(self.plain, 'D:/steam/x'), ctest(self.plain, 'x.dll'),
                  ctest(self.plain, FIXTURES_REQUIRED=['f']), ctest(self.script),   # this file names a platform check
                  {'name': 'c', 'command': [f'{ROOT}/build/a.exe'], 'props': {}}):
            self.assertIsNone(cloud_tests.spec(t), t)
        self.assertIsNotNone(cloud_tests.PLATFORM.search('if os.name == "nt"'))

    def test_only_a_full_green_counts(self):
        ok = {'code': 0, 'looked': [], 'out': 'Ran 3 tests\nOK\n'}
        self.assertIsNone(cloud_tests.why_not(ok, 77))
        for change in ({'code': 1}, {'code': 77}, {'code': -1}, {'looked': ['D:/steam/Root.cpk']}, {'out': 'OK (skipped=1)'},
                       {'out': '没有游戏，跳过'}):
            self.assertIsNotNone(cloud_tests.why_not({**ok, **change}, 77), change)


class Mailbox(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix='cloud-box-test-', ignore_cleanup_errors=True)
        self.addCleanup(d.cleanup)
        self.home, cloud_box.HOME = cloud_box.HOME, os.path.join(d.name, 'home')
        self.poll, cloud_box.POLL = cloud_box.POLL, 0.05
        self.addCleanup(lambda: (setattr(cloud_box, 'HOME', self.home), setattr(cloud_box, 'POLL', self.poll)))
        self.remote = os.path.join(d.name, 'mail.git')
        subprocess.run(['git', 'init', '-q', '--bare', self.remote], check=True)
        self.box = cloud_box.Box({'box': self.remote, 'machine': 16})
        self.fired = 0
        self.box.fire = self.count

    def count(self):
        self.fired += 1

    def answer(self, call: str | None, parts: list[bytes], code: int | None, **more) -> None:
        """The machine's push: its state and what `call` has said so far."""
        with self.box.shared() as state:
            wake = state['wake']
        said = {'protocol': 1, 'atMs': time.time() * 1000, 'wake': wake, 'closed': False,
                'exits': {call: code} if call else {}, **more}
        lines = [f'100644 blob {self.box.store(json.dumps(said).encode())}\tstate.json']
        if parts:
            sub = ''.join(f'100644 blob {self.box.store(p)}\t{i:06}.o\n' for i, p in enumerate(parts, 1))
            lines.append(f'040000 tree {cloud_box.git("mktree", data=sub.encode()).decode().strip()}\t{call}')
        tree = cloud_box.git('mktree', data=('\n'.join(lines) + '\n').encode()).decode().strip()
        commit = cloud_box.git('commit-tree', tree, '-m', 'out').decode().strip()
        cloud_box.git('push', '-q', '--force', self.remote, f'{commit}:refs/heads/claude/cloud-16-out')

    def follow(self, call: str, stop=None):
        got: list[bytes] = []
        code = self.box.follow(call, 1, got.append, lambda _: None, stop or threading.Event(), threading.Event())
        return code, b''.join(got)

    def test_a_call_wakes_one_machine_and_brings_back_output_and_code(self):
        call = self.box.call('echo hi', b'in')
        self.assertEqual(self.fired, 1)
        tip = self.box.fetch('in')
        self.assertEqual((self.box.read(tip, f'{call}/cmd'), self.box.read(tip, f'{call}/stdin')), (b'echo hi', b'in'))
        other = self.box.call('true', b'')   # one is on its way
        self.assertEqual(self.fired, 1)
        self.assertEqual(set(json.loads(self.box.read(self.box.fetch('in'), 'state.json'))['calls']), {call, other})
        self.answer(call, [b'a\n', b'b\n'], 7)
        self.assertEqual(self.follow(call), (7, b'a\nb\n'))
        self.box.call('true', b'')           # one is up
        self.assertEqual(self.fired, 1)
        self.box.end(call)
        self.assertNotIn(call, json.loads(self.box.read(self.box.fetch('in'), 'state.json'))['calls'])

    def test_a_machine_that_ends_is_an_error_and_the_next_call_wakes_another(self):
        call = self.box.call('true', b'')
        self.answer(call, [b'a\n'], None)
        threading.Timer(1.0, lambda: self.answer(call, [b'a\n'], None, closed=True)).start()
        with self.assertRaisesRegex(cloud_box.CloudError, 'went away'):
            self.follow(call)
        self.box.call('true', b'')
        self.assertEqual(self.fired, 2)

    def test_a_machine_another_took_is_asked_for_again(self):
        arrives, cloud_box.ARRIVES = cloud_box.ARRIVES, 0.5
        coming, cloud_box.COMING = cloud_box.COMING, 6.0
        self.addCleanup(lambda: (setattr(cloud_box, 'ARRIVES', arrives), setattr(cloud_box, 'COMING', coming)))
        with self.assertRaisesRegex(cloud_box.CloudError, 'no machine came'):
            self.follow(self.box.call('true', b''))
        self.assertEqual(self.fired, cloud_box.ASKS)

    def test_stop_ends_the_wait(self):
        stop = threading.Event()
        stop.set()
        with self.assertRaisesRegex(cloud_box.CloudError, 'stopped'):
            self.follow(self.box.call('true', b''), stop)


if __name__ == '__main__':
    sys.exit(unittest.main())
