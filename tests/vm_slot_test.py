"""Exercise VM checkout ownership with local Git and real processes, without a VM."""
from __future__ import annotations

from concurrent.futures import Future
import contextlib
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

import build_vm
import remote_check as rc
import vm_slot as vm

PYTHON = [sys.executable, '-B', '-X', 'utf8']
LIB = Path(vm.__file__).parent


def git(path, *args):
    return subprocess.run(['git', '-C', path, *args], capture_output=True, check=True,
                          encoding='utf-8').stdout.strip()


def junction(path, target):
    if os.name == 'nt':
        subprocess.run(['cmd', '/d', '/c', 'mklink', '/J', path, target], capture_output=True, check=True)
    else:
        path.symlink_to(target, target_is_directory=True)


class Slots(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        stack = contextlib.ExitStack()
        cls.addClassCleanup(stack.close)
        stack.enter_context(patch.dict(os.environ, GIT_AUTHOR_NAME='fixture', GIT_AUTHOR_EMAIL='t@example.org',
                                       GIT_COMMITTER_NAME='fixture', GIT_COMMITTER_EMAIL='t@example.org',
                                       GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull))
        cls.seed = Path(stack.enter_context(tempfile.TemporaryDirectory())).resolve()
        git(cls.seed, 'init', '-q')
        (cls.seed / 'pylib').mkdir()
        for file in ('vm_slot.py', 'checklock.py', 'heartbeat.py', 'procpriority.py'):
            shutil.copyfile(LIB / file, cls.seed / 'pylib' / file)
        (cls.seed / '.gitignore').write_text('build/\n__pycache__/\nreserved\n')
        (cls.seed / 'a').write_text('one')
        git(cls.seed, 'add', '-A')
        git(cls.seed, 'commit', '-qm', 'first')
        cls.first = git(cls.seed, 'rev-parse', 'HEAD')
        (cls.seed / 'a').write_text('two')
        (cls.seed / '.gitignore').write_text('build/\n__pycache__/\n')
        (cls.seed / 'reserved').write_text('tracked')
        git(cls.seed, 'add', 'reserved')
        git(cls.seed, 'commit', '-qam', 'second')
        cls.snap = git(cls.seed, 'rev-parse', 'HEAD')

    def setUp(self):
        self.stack = contextlib.ExitStack()
        self.addCleanup(self.stack.close)
        self.base = Path(self.stack.enter_context(tempfile.TemporaryDirectory())).resolve()
        self.repo, self.root = self.base / 'test.git', self.base / 'slots'
        git(self.base, 'clone', '-q', '--bare', '--no-hardlinks', self.seed, self.repo)

    def start(self, args):
        proc = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                encoding='utf-8')
        self.stack.callback(proc.communicate, timeout=30)
        return proc

    def request(self, name='job', snap=None):
        return self.start([*PYTHON, vm.__file__, 'hold', name, snap or self.snap, self.repo, 'false'])

    def hold(self, *args):
        proc = self.request(*args)
        line = proc.stdout.readline()
        if not line:
            self.fail(proc.communicate()[1])
        info = json.loads(line)
        return proc, Path(info['path']), info['token']

    def release(self, proc):
        out, err = proc.communicate(timeout=30)
        self.assertEqual((proc.returncode, out), (0, ''), err)
        return err

    def command(self, path, token, command):
        return self.start([*PYTHON, path / 'pylib/vm_slot.py', 'run', path, token, '--', command])

    def test_reuse(self):
        proc, path, token = self.hold('job', self.first)
        self.assertEqual(path, self.root / 's1')
        self.assertEqual((self.root / 'README.txt').read_text('utf-8'), vm.README)
        self.assertEqual(git(path, 'rev-parse', '--abbrev-ref', 'HEAD'), 'HEAD')
        self.assertRegex(token, '^[a-f0-9]{32}$')
        (path / 'build').mkdir()
        marker = path / 'build/cache'
        marker.write_text('cached')
        self.release(proc)
        proc, again, new = self.hold()
        self.assertEqual(again, path)
        self.assertNotEqual(new, token)
        self.assertEqual((path / 'a').read_text(), 'two')
        self.assertEqual(marker.read_text(), 'cached')
        self.release(proc)

    def test_capacity(self):
        leases = [self.hold() for _ in range(4)]
        self.assertEqual({path.name for _, path, _ in leases}, {'s1', 's2', 's3', 's4'})
        fifth = self.request()
        self.assertEqual(fifth.communicate(timeout=30)[0], '')
        self.assertEqual(fifth.returncode, 3)
        for i, (proc, path, _) in enumerate(leases):
            self.release(proc)
            data = vm.metadata(path)
            data['used'] = [4, 3, 1, 2][i]
            path.with_suffix('.json').write_text(json.dumps(data))
        self.assertEqual(self.hold('other')[1], leases[2][1])

    def test_ignored_collision(self):
        proc, path, _ = self.hold('job', self.first)
        (path / 'reserved').write_text('keep')
        self.release(proc)
        proc, alternate, _ = self.hold()
        self.assertNotEqual(alternate, path)
        self.assertEqual((path / 'reserved').read_text(), 'keep')
        self.assertEqual((alternate / 'reserved').read_text(), 'tracked')
        self.release(proc)

    def test_orphan_run(self):
        proc, path, token = self.hold()
        running = self.command(path, token, 'echo ready; read -r finish; exit 17')
        self.assertEqual(running.stdout.readline(), 'ready\n')
        proc.kill()
        proc.wait(timeout=30)
        other, alternate, _ = self.hold()
        self.assertNotEqual(alternate, path)
        running.communicate('done\n', timeout=30)
        self.assertEqual(running.returncode, 17)
        self.assertEqual(self.hold()[1], path)
        self.release(other)

    def test_local_shell(self):
        # Exercise both SSH command strings with the actual shell and snapshot. No transport or push.
        popen = subprocess.Popen
        cfg = dict(ssh='fixture', repo=self.repo.as_posix())

        def local(args, **kw):
            if args[0] == 'ssh':
                self.assertEqual(args[-2], 'fixture')
                args = [vm.bash_executable(), '-c', args[-1]]
            return popen(args, **kw)

        with patch.object(build_vm, '_git') as push, patch.object(subprocess, 'Popen', local):
            with build_vm.slot(cfg, "two'jobs", self.snap, base=self.first) as current:
                result = current.run('printf "%s" "$TEST_ARG"; git rev-parse HEAD',
                                     {'TEST_ARG': "quoted ' $x "}, capture_output=True, encoding='utf-8')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.strip(), "quoted ' $x " + self.snap)
            self.assertEqual(current.process.returncode, 0)
            push.assert_called_once_with('push', '-q', f'fixture:{self.repo.as_posix()}',
                                         f"{self.snap}:refs/heads/slot/two'jobs/{self.snap}",
                                         f"{self.first}:refs/heads/slot/two'jobs/{self.first}")

    def test_source_failure(self):
        popen = subprocess.Popen
        for failure in ('return 0', 'echo "raise SystemExit(17)"; return 1'):
            def local(args, **kw):
                if args[0] == 'ssh':
                    args = [vm.bash_executable(), '-c', 'git() { ' + failure + '; }; ' + args[-1]]
                return popen(args, **kw)

            with patch.object(build_vm, '_git'), patch.object(build_vm, 'ssh'), \
                    patch.object(subprocess, 'Popen', local), self.assertRaises(SystemExit) as cm:
                with build_vm.slot(dict(ssh='fixture', repo='repo'), 'job', self.snap, base=self.snap):
                    self.fail('unexpected handshake')
            self.assertEqual(cm.exception.code, 4)

    def test_unusable(self):
        self.root.mkdir()
        for i in range(1, 5):
            path = self.root / f's{i}'
            path.mkdir()
            (path / '.git').write_text('invalid')
        proc = self.request()
        out, err = proc.communicate(timeout=30)
        self.assertEqual((proc.returncode, out), (4, ''), err)

    def test_interrupted_checkout(self):
        path = self.root / 's1'
        path.mkdir(parents=True)
        (path / 'extra').write_text('keep')
        proc, selected, _ = self.hold('job', self.first)
        self.assertEqual(selected, path)
        broken, = self.root.glob('s1.broken-*')
        self.assertRegex(broken.name, r'^s1\.broken-\d+$')
        self.assertEqual((broken / 'extra').read_text(), 'keep')
        self.assertIn(broken.name, self.release(proc))
        lock = path / git(path, 'rev-parse', '--git-path', 'index.lock')
        lock.write_text('interrupted')
        proc, selected, _ = self.hold()
        self.assertEqual(selected, path)
        self.assertEqual(git(path, 'rev-parse', 'HEAD'), self.snap)
        self.assertFalse(lock.exists())
        stale, = lock.parent.glob('index.lock.stale-*')
        self.assertRegex(stale.name, r'^index\.lock\.stale-\d+$')
        self.assertEqual(stale.read_text(), 'interrupted')
        self.assertIn(stale.name, self.release(proc))

    def test_interrupted_registration(self):
        # An unrelated worktree already owns the basename. Only the gitdir pointing at s1 may move.
        other = self.base / 's1'
        git(self.repo, 'worktree', 'add', '--detach', other, self.first)
        proc, path, _ = self.hold('job', self.first)
        self.release(proc)
        original = Path(git(path, 'rev-parse', '--absolute-git-dir')) / 'gitdir'
        pointer = original.read_bytes()
        (path / '.git').rename(path / 'incomplete')
        proc, selected, _ = self.hold()
        self.assertEqual(selected, path)
        saved, = self.root.glob('s1.gitdir-*')
        self.assertIn(saved.name, self.release(proc))
        self.assertEqual((saved / 'gitdir').read_bytes(), pointer)
        self.assertEqual(git(path, 'rev-parse', 'HEAD'), self.snap)
        self.assertEqual(git(other, 'rev-parse', 'HEAD'), self.first)

    def test_head_lock(self):
        proc, path, _ = self.hold('job', self.first)
        self.release(proc)
        lock = path / git(path, 'rev-parse', '--git-path', 'HEAD.lock')
        lock.write_text('interrupted')
        proc, selected, _ = self.hold()
        self.assertEqual(selected, path)
        self.assertEqual(git(path, 'rev-parse', 'HEAD'), self.snap)
        stale, = lock.parent.glob('HEAD.lock.stale-*')
        self.assertEqual(stale.read_text(), 'interrupted')
        self.assertIn(stale.name, self.release(proc))

    @unittest.skipUnless(os.name == 'nt', 'Windows Job Object')
    def test_job(self):
        _, path, token = self.hold()
        running = self.command(path, token, 'echo ready; read -r finish; echo survived')
        self.assert_job_ends_children(running)

    @unittest.skipUnless(os.name == 'nt', 'Windows Job Object')
    def test_hold_job(self):
        # Block at the very first git, with an open child pipe just like a long checkout.
        code = """import vm_slot, subprocess, sys
def blocked(*args):
    assert vm_slot._JOB
    subprocess.run([sys.argv[3], '-c', 'echo ready; read -r finish; echo survived'])
    sys.exit(1)
vm_slot.git = blocked
sys.exit(vm_slot.hold('job', sys.argv[1], sys.argv[2], 'false'))
"""
        self.assert_job_ends_children(self.start([*PYTHON, '-c', code, self.snap, self.repo, vm.bash_executable()]))

    @unittest.skipUnless(os.name == 'nt', 'Windows Job Object')
    def test_nested_job(self):
        _, path, token = self.hold()
        command = ("PYTHONPATH=pylib python -B -c "
                   "'import checklock; checklock.children_die_with_me(); assert checklock._JOB'")
        running = self.command(path, token, command)
        _, err = running.communicate(timeout=30)
        self.assertEqual(running.returncode, 0, err)

    def assert_job_ends_children(self, running):
        self.assertEqual(running.stdout.readline(), 'ready\n')
        running.kill()
        running.wait(timeout=30)
        # Keep stdin open. Only the death of the command closes its end of stdout.
        writer = os.dup(running.stdin.fileno())
        try:
            self.assertEqual(running.communicate(timeout=30)[0], '')
        finally:
            os.close(writer)

    def test_identity(self):
        proc, path, token = self.hold()

        def rejected(value):
            run = self.command(path, value, 'echo unsafe > ran')
            _, err = run.communicate(timeout=30)
            self.assertEqual(run.returncode, 5, err)
            self.assertFalse((path / 'ran').exists())

        rejected('wrong')
        git(path, 'checkout', '-q', '--detach', self.first)
        rejected(token)
        self.release(proc)

    def test_stash(self):
        proc, path, _ = self.hold()
        self.release(proc)
        (path / 'a').write_text('changed')
        (path / 'extra').write_text('extra')
        proc, again, _ = self.hold()
        self.assertEqual(again, path)
        self.assertIn(git(path, 'rev-parse', 'refs/stash'), self.release(proc))
        self.assertEqual(git(path, 'show', 'stash:a'), 'changed')
        self.assertEqual(git(path, 'show', 'stash^3:extra'), 'extra')
        self.assertEqual(git(path, 'status', '--porcelain'), '')

    def test_stash_lock(self):
        proc, path, _ = self.hold()
        self.release(proc)
        (path / 'a').write_text('unsaved')
        guard = self.root / 'stash.lock'
        guard.write_text('persistent')
        with guard.open('a+b') as owner:
            self.assertTrue(vm.lock(owner.fileno()))
            with patch.object(vm, 'die_together'), patch.object(vm.time, 'monotonic', side_effect=[0, 59, 60]), \
                    patch.object(vm.time, 'sleep') as sleep, \
                    patch.object(sys, 'stdin', io.TextIOWrapper(io.BytesIO())), \
                    contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(vm.hold('job', self.snap, self.repo, 'false'), 0)
            sleep.assert_called_once()
            self.assertEqual(Path(json.loads(out.getvalue())['path']), self.root / 's2')
            self.assertIn('stash.lock', err.getvalue())
            self.assertEqual((path / 'a').read_text(), 'unsaved')

        seen = []

        def guarded_git(folder, *args):
            with guard.open('a+b') as probe:
                self.assertFalse(vm.lock(probe.fileno()))
            seen.append(args[0])
            return git(folder, *args)

        with patch.object(vm, 'git', guarded_git):
            vm.stash(path, 'job')
        self.assertEqual(seen, ['stash', 'reflog', 'rev-parse'])
        self.assertEqual(guard.read_text(), 'persistent')
        with patch.object(vm, 'git', side_effect=['', self.snap, self.first]), self.assertRaises(ValueError):
            vm.stash(path, 'job')

    def test_foreign(self):
        self.root.mkdir()
        plain, foreign, link = [self.root / f's{i}' for i in range(1, 4)]
        plain.mkdir()
        (plain / '.git').write_text('invalid')
        git(self.seed, 'clone', '-q', '--bare', '--no-hardlinks', '.', self.base / 'other.git')
        git(self.base / 'other.git', 'worktree', 'add', '--detach', foreign, self.first)
        foreign_lock = foreign / git(foreign, 'rev-parse', '--git-path', 'index.lock')
        foreign_lock.write_text('keep')
        target = self.base / 'target'
        git(self.repo, 'worktree', 'add', '--detach', target, self.first)
        junction(link, target)
        for path in (plain, foreign, target):
            (path / 'a').write_text('keep')
        proc, selected, _ = self.hold()
        self.assertEqual(selected.name, 's4')
        err = self.release(proc)
        for path in (plain, foreign, link):
            self.assertIn(path.name, err)
            self.assertEqual((path / 'a').read_text(), 'keep')
        self.assertTrue(link.samefile(target))
        self.assertEqual((plain / '.git').read_text(), 'invalid')
        self.assertEqual(foreign_lock.read_text(), 'keep')
        self.assertEqual(git(foreign, 'rev-parse', 'HEAD'), self.first)

    def test_git_junction(self):
        self.root.mkdir()
        path, target = self.root / 's1', self.base / 'target'
        path.mkdir()
        git(self.repo, 'worktree', 'add', '--detach', target, self.first)
        junction(path / '.git', Path(git(target, 'rev-parse', '--absolute-git-dir')))
        proc, selected, _ = self.hold()
        self.assertEqual(selected.name, 's2')
        self.assertIn('重解析点', self.release(proc))
        self.assertEqual(git(target, 'rev-parse', 'HEAD'), self.first)

    def test_space(self):
        with patch.object(vm, 'die_together'), patch.object(vm.shutil, 'disk_usage', return_value=Mock(free=15 * 1024**3 - 1)), \
                contextlib.redirect_stderr(io.StringIO()) as err, patch.object(sys, 'stdin', io.TextIOWrapper(io.BytesIO())):
            self.assertEqual(vm.hold('job', self.snap, self.repo, 'false'), 4)
        self.assertIn('GiB', err.getvalue())
        self.assertFalse(self.root.exists())

    def test_eof(self):
        proc, path, _ = self.hold()
        with path.with_suffix('.session').open('a+b') as lock:
            self.assertFalse(vm.lock(lock.fileno()))
            self.release(proc)
            self.assertTrue(vm.lock(lock.fileno()))

    def test_wait_limit(self):
        with (self.base / 'busy').open('a+b') as owner, (self.base / 'busy').open('a+b') as waiter:
            self.assertTrue(vm.lock(owner.fileno()))
            with patch.object(vm.time, 'monotonic', side_effect=[0, 60]), patch.object(vm.time, 'sleep') as sleep:
                self.assertFalse(vm.wait_lock(waiter.fileno()))
                sleep.assert_not_called()

    def test_snapshot(self):
        local = self.base / 'local'
        git(self.base, 'clone', '-q', '--no-hardlinks', self.seed, local)
        with patch.object(build_vm, 'ROOT', str(local)), patch.object(rc, 'ROOT', str(local)):
            self.assertEqual(rc.snapshot(), self.snap)

            def refused(file):
                with contextlib.redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit) as cm:
                    rc.snapshot()
                self.assertEqual(cm.exception.code, 2)
                self.assertIn(file, err.getvalue().splitlines())

            for flag in ('assume-unchanged', 'skip-worktree'):
                git(local, 'update-index', '--' + flag, 'a')
                refused('a')
                git(local, 'update-index', '--no-' + flag, 'a')
            git(local, 'clone', '-q', '--no-hardlinks', self.seed, 'nested')
            refused('nested')
            self.assertEqual(git(local, 'write-tree'), git(local, 'rev-parse', 'HEAD^{tree}'))

    def test_moving_head(self):
        local = self.base / 'local'
        git(self.base, 'clone', '-q', '--no-hardlinks', self.seed, local)
        written = False

        def moving(*args, **kwargs):
            nonlocal written
            value = build_vm._git(*args, **kwargs)
            if args == ('write-tree',):
                written = True
            if written and args == ('rev-parse', 'HEAD'):
                git(local, 'update-ref', 'HEAD', self.first, self.snap)
            return value

        with patch.object(build_vm, 'ROOT', str(local)), patch.object(rc, '_git', moving):
            self.assertEqual(rc.snapshot(), self.snap)
            self.assertEqual(git(local, 'rev-parse', 'HEAD'), self.first)

    def test_snapshot_race(self):
        local = self.base / 'local'
        git(self.repo, 'worktree', 'add', '--detach', local, self.snap)
        lock = local / git(local, 'rev-parse', '--git-path', 'index.lock')

        def change(*args, **kw):
            value = build_vm._git(*args, **kw)
            if args == ('write-tree',):
                if when == 'head':
                    git(local, 'update-ref', 'HEAD', self.first, self.snap)
                else:
                    lock.touch()
            return value

        for when in ('before', 'after', 'head'):
            if when == 'before':
                lock.touch()
            with self.subTest(when=when), patch.object(build_vm, 'ROOT', str(local)), \
                    patch.object(rc, '_git', side_effect=change) as calls, contextlib.redirect_stderr(io.StringIO()) as err:
                with self.assertRaises(SystemExit) as cm:
                    rc.snapshot()
                self.assertEqual(cm.exception.code, 5)
                self.assertIn('git', err.getvalue())
                self.assertEqual(any(c.args[0] == 'write-tree' for c in calls.call_args_list), when != 'before')
            if when != 'head':
                lock.rename(self.base / when)

    def test_base(self):
        config = self.base / 'config.json'
        config.write_text('{}')
        with patch.object(build_vm, 'ROOT', str(self.seed)), patch.object(rc, 'CONFIG', config), \
                patch.object(rc, 'leased', return_value=contextlib.nullcontext(None)), \
                patch.object(rc, 'run_here', return_value=0) as local:
            expected = ['--base', self.first]
            self.assertEqual(rc.check_args(['--base', 'HEAD~1']), expected)
            self.assertEqual(rc.check_args(['--base=HEAD~1']), expected)
            self.assertEqual(rc.main(['--base=HEAD~1']), 0)
            local.assert_called_once_with(False, expected)

    def test_remote_base(self):
        config = self.base / 'config.json'
        config.write_text('{}')
        local = self.base / 'local'
        git(self.base, 'clone', '-q', '--no-hardlinks', self.seed, local)
        unrelated = git(local, 'commit-tree', 'HEAD^{tree}', '-m', 'unrelated')
        with patch.object(build_vm, 'ROOT', str(local)), patch.object(rc, 'ROOT', str(local)), \
                patch.object(rc, 'CONFIG', config), patch.object(rc, 'leased', return_value=contextlib.nullcontext(True)), \
                patch.object(rc, 'snapshot', return_value=self.first), patch.object(rc, 'slot') as slot, \
                patch.object(rc, 'check', return_value=0) as check:
            for main, argv, expected, base in [
                    (self.snap, ['-j', '2'], ['-j', '2', '--base', self.first], self.first),
                    (unrelated, [], ['--full'], None),
                    (unrelated, ['--base=HEAD'], ['--base', self.snap], self.snap),
                    (self.snap, ['--full'], ['--full'], None)]:
                git(local, 'update-ref', 'refs/remotes/origin/main', main)
                self.assertEqual(rc.main(argv), 0)
                slot.assert_called_with({}, 'local', self.first, base=base)
                self.assertEqual(check.call_args.args[2:], (expected, self.first))
            with patch.object(rc, 'write_labels', return_value=5) as write:
                self.assertEqual(rc.main(['--write-labels']), 5)
                slot.assert_called_with({}, 'local', self.first, base=None)
                self.assertEqual(write.call_args.args[-1], self.first)

    def test_no_build(self):
        config = self.base / 'config.json'
        config.write_text('{}')
        with patch.object(rc, 'CONFIG', config), patch.object(rc, 'leased') as lease, \
                patch.object(rc, 'snapshot') as snapshot, patch.object(rc, 'run_here', return_value=7) as local:
            lease.return_value = contextlib.nullcontext(True)
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(rc.main(['--no-build']), 2)
            self.assertIn('--no-build', err.getvalue())
            snapshot.assert_not_called()
            local.assert_not_called()
            lease.return_value = contextlib.nullcontext(None)
            self.assertEqual(rc.main(['--no-build']), 7)
            local.assert_called_once_with(False, ['--no-build'])

    def test_logs(self):
        current = Mock()
        with patch.object(rc, 'ROOT', str(self.base)), \
                patch.object(rc.secrets, 'token_hex', side_effect=['ab01', 'ab02', 'ab03']):
            for code in (0, 9):
                current.run.side_effect = [Mock(returncode=code), Mock(returncode=0, stdout='build/check-test.log\n')]
                current.fetch.side_effect = SystemExit(1)
                with contextlib.redirect_stderr(io.StringIO()) as err:
                    self.assertEqual(rc.check(current, {}, [], self.snap), code or 6)
                self.assertIn('日志没取回', err.getvalue())
                self.assertIn(str(code), err.getvalue())
                self.assertEqual(current.fetch.call_args.args[0], ['build/check-test.log'])
                self.assertRegex(Path(current.fetch.call_args.args[1]).name, self.snap[:10] + r'-\d{8}-\d{6}-[0-9a-f]{4}$')
            current.fetch.reset_mock()
            current.run.side_effect = [Mock(returncode=0), Mock(returncode=2, stdout='', stderr='missing')]
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(rc.check(current, {}, [], self.snap), 6)
            current.fetch.assert_not_called()
            self.assertIn('日志没取回', err.getvalue())

    def test_log_collision(self):
        current = Mock()
        current.run.side_effect = [Mock(returncode=0), Mock(returncode=0, stdout='build/check-test.log\n')] * 2
        with patch.object(rc, 'ROOT', str(self.base)), patch.object(rc.time, 'strftime', return_value='20261231-235959'), \
                patch.object(rc.secrets, 'token_hex', return_value='abcd') as suffix:
            self.assertEqual(rc.check(current, {}, [], self.snap), 0)
            suffix.assert_called_once_with(2)
            self.assertEqual(Path(current.fetch.call_args.args[1]).name, self.snap[:10] + '-20261231-235959-abcd')
            self.assertEqual(rc.check(current, {}, [], self.snap), 6)
            current.fetch.assert_called_once()

    def test_isolate_logs(self):
        proc, path, token = self.hold()
        build = path / 'build'
        build.mkdir()
        old = build / 'check-old.log'
        old.write_text('old')
        current = Mock(token=token)

        def run(command, env, **kw):
            return subprocess.run([*PYTHON, vm.__file__, 'run', path, token, '--', prefix + command], **kw)

        prefix = ''
        current.run.side_effect = run
        with patch.object(rc, 'ROOT', str(self.base)), patch.object(rc, 'CHECK', 'exit 2'):
            self.assertEqual(rc.check(current, {}, [], self.snap), 2)
            current.fetch.assert_not_called()
            saved, = (build / 'old-logs').glob(f'*-{token}/check-old.log')
            self.assertEqual(saved.read_text(), 'old')
            self.assertFalse(old.exists())
            self.assertEqual(current.run.call_count, 2)
            saved.parent.rename(build / 'saved')
            prefix = 'mv() { return 1; }; '
            old.write_text('keep')
            with patch.object(rc, 'CHECK', 'echo ran > build/check-new.log'):
                self.assertNotEqual(rc.check(current, {}, [], self.snap), 0)
            self.assertEqual(old.read_text(), 'keep')
            self.assertFalse((build / 'check-new.log').exists())
            current.fetch.assert_not_called()
        self.release(proc)

    def test_no_logs(self):
        for option in ('--dry-run', '-h', '--help'):
            for code in (0, 9):
                current = Mock()
                current.run.side_effect = [Mock(returncode=code), AssertionError('unexpected log listing')]
                self.assertEqual(rc.check(current, {}, [option], self.snap), code)
                current.run.assert_called_once()
                current.fetch.assert_not_called()

    def test_label_publish(self):
        local = self.base / 'local'
        git(self.base, 'clone', '-q', '--no-hardlinks', self.seed, local)
        labels = [local / rel for rel in rc.LABELS]
        for dest in labels:
            dest.parent.mkdir()
            dest.write_text('old')
        git(local, 'add', *rc.LABELS)
        git(local, 'commit', '-qm', 'labels')
        snap = git(local, 'rev-parse', 'HEAD')
        current = Mock()
        current.run.return_value.returncode = 0

        def fetch(rels, folder):
            for i, rel in enumerate(rels):
                (Path(folder) / Path(rel).name).write_text(f'new{i}')
                if i == 0 and partial:
                    raise SystemExit(1)
            if edit:
                labels[1].write_text('own')

        current.fetch.side_effect = fetch
        with patch.object(rc, 'ROOT', str(local)), patch.object(build_vm, 'ROOT', str(local)):
            partial, edit = True, False
            with self.assertRaises(SystemExit):
                rc.write_labels(current, {}, snap)
            self.assertEqual([f.read_text() for f in labels], ['old', 'old'])
            partial, edit = False, True
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(rc.write_labels(current, {}, snap), 5)
            self.assertEqual([f.read_text() for f in labels], ['old', 'own'])
            staging = Path(current.fetch.call_args.args[1])
            self.assertIn(str(staging), err.getvalue())
            self.assertEqual([(staging / f.name).read_text() for f in labels], ['new0', 'new1'])
            labels[1].write_text('old')
            edit = False
            with patch.object(rc.os, 'replace', wraps=os.replace) as replace:
                self.assertEqual(rc.write_labels(current, {}, snap), 0)
                self.assertEqual([call.args[1] for call in replace.call_args_list], labels)
            self.assertEqual([f.read_text() for f in labels], ['new0', 'new1'])


class Contract(unittest.TestCase):
    def test_transport_timeout(self):
        popen = subprocess.Popen
        future_result = Future.result
        for stage, seconds in [('push', 900), ('hold', 300)]:
            def local(args, **kw):
                if args[0] == 'taskkill':
                    self.assertIn('/T', args)
                    self.assertEqual(args[-1], str(children[0].pid))
                    return popen(args, **kw)
                if args[0] == 'git' and 'config' in args:
                    return popen(args, **kw)
                if args[0] == 'git':
                    self.assertEqual(shlex.split(kw['env']['GIT_SSH_COMMAND']), ['ssh', *build_vm.SSH_OPTS])
                    if stage == 'hold':
                        return popen([*PYTHON, '-c', 'pass'], **kw)
                else:
                    self.assertEqual(args[:-2], ['ssh', *build_vm.SSH_OPTS])
                proc = popen([*PYTHON, '-c', 'import threading; threading.Event().wait(30)'], **kw)
                children.append(proc)
                return proc

            def expire(future, timeout):
                if not children:
                    return future_result(future, timeout)
                self.assertEqual(timeout, seconds)
                raise TimeoutError

            children = []
            with self.subTest(stage=stage), patch.object(build_vm, 'ssh'), patch.object(subprocess, 'Popen', local), \
                    patch.object(Future, 'result', expire):
                with self.assertRaisesRegex(SystemExit, '超时'):
                    with build_vm.slot(dict(ssh='fixture', repo='repo'), 'job', 'snap'):
                        self.fail('unexpected handshake')
                child, = children
                self.assertIsNotNone(child.returncode)
                self.assertNotEqual(child.returncode, 0)
                self.assertTrue(child.stdout.closed)

    def test_push_race(self):
        cfg = dict(ssh='fixture', repo='repo')
        refs = ['refs/heads/slot/job/' + rev for rev in ('snap', 'base')]
        both = f'snap\t{refs[0]}\nbase\t{refs[1]}'
        base = f'base\t{refs[1]}'
        failed = subprocess.CalledProcessError(1, 'push')
        for responses, success in [([failed, both], True), ([failed, base, '', both], True),
                                   ([failed, base, failed, both], True), ([failed, base, '', base], False),
                                   ([failed, both.replace('base\t', 'wrong\t')], False)]:
            proc = Mock(stdin=io.StringIO(), stdout=io.StringIO('{"path":"s1","token":"ok"}\n'))
            proc.poll.return_value = None
            with self.subTest(responses=responses), patch.object(build_vm, '_git', side_effect=responses) as calls, \
                    patch.object(build_vm, 'ssh'), patch.object(subprocess, 'Popen', return_value=proc), \
                    patch.object(subprocess, 'run', return_value=Mock(returncode=1, stdout='')):
                with contextlib.nullcontext() if success else self.assertRaises(subprocess.CalledProcessError):
                    with build_vm.slot(cfg, 'job', 'snap', base='base'):
                        self.assertTrue(success)
                self.assertEqual(calls.call_count, len(responses))
                for call in calls.call_args_list[1::2]:
                    self.assertEqual(call.args, ('ls-remote', 'fixture:repo', *refs))
                if len(responses) > 2:
                    self.assertEqual(calls.call_args_list[2].args, ('push', '-q', 'fixture:repo', 'snap:' + refs[0]))

    @unittest.skipUnless(os.name == 'nt', 'Windows Job Object')
    def test_job_failure(self):
        for api in ('CreateJobObjectW', 'SetInformationJobObject', 'AssignProcessToJobObject'):
            kernel = Mock()
            getattr(kernel, api).return_value = 0
            with patch('ctypes.WinDLL', return_value=kernel), patch.object(vm, '_JOB', None), \
                    patch.object(vm, 'Path', side_effect=AssertionError('run continued after job failure')), \
                    self.assertRaises(OSError):
                vm.run('s1', 'token', 'true')
            getattr(kernel, api).assert_called_once()

    def test_hold_exit(self):
        for code in (3, 0):
            proc = Mock(stdin=io.StringIO(), stdout=io.StringIO())
            proc.wait.return_value = code
            with patch.object(build_vm, '_git') as push, patch.object(build_vm, 'ssh'), \
                    patch.object(subprocess, 'run', return_value=Mock(returncode=1, stdout='')), \
                    patch.object(subprocess, 'Popen', return_value=proc) as start, self.assertRaises(SystemExit) as cm:
                with build_vm.slot(dict(ssh='fixture', repo='repo'), 'job', 'snap', base='snap'):
                    self.fail('unexpected slot')
            self.assertEqual(cm.exception.code, code or 4)
            push.assert_called_once_with('push', '-q', 'fixture:repo', 'snap:refs/heads/slot/job/snap')
            self.assertEqual(start.call_args.args[0][-1],
                             'src=$(git -C repo show snap:pylib/vm_slot.py) && test -n "$src" || exit 4; '
                             'exec python -X utf8 -c "$src" hold job snap repo false')
            self.assertTrue(proc.stdin.closed)

    def test_source(self):
        for module in (vm, build_vm):
            source = Path(module.__file__).read_text('utf-8')
            self.assertNotRegex(source, r'rmtree|rmdir|unlink|worktree[\s,\x22\x27]+remove|prune|reset|clean |--force|-f ')
            self.assertNotRegex(source, r'''['"](?:clean|-f)['"]''')

    def test_disconnect(self):
        for op, args in [('run', ('true', {})), ('fetch', (['log'], '.')), ('send', (['log'], 'build'))]:
            proc = Mock()
            proc.poll.side_effect = [None, 255]
            current = build_vm.Slot('fixture', proc, 's1', 'token')
            with patch.object(subprocess, 'run', return_value=Mock(returncode=0)), \
                    self.assertRaisesRegex(SystemExit, '构建机槽位连接已断，本次结果作废'):
                getattr(current, op)(*args)

    def test_label_restore(self):
        current = Mock()
        current.run.return_value.returncode = 0
        current.fetch.side_effect = SystemExit(1)
        with tempfile.TemporaryDirectory() as root, patch.object(rc, 'ROOT', root), self.assertRaises(SystemExit):
            rc.write_labels(current, {}, 'snap')
        current.run.assert_called_with('git checkout -- tests/test_labels.json cmake/test_labels.cmake', {}, check=True)


if __name__ == '__main__':
    unittest.main()
