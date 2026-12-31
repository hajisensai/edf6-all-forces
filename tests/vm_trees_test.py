"""Build VM journal, lease handling and recovery with local Git worktrees."""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import build_vm
import vm_trees as vm

DAY, NOW = 86400, 2_000_000_000
CFG = dict(ssh='vm', host_ssh='host', lease_cmd='lease')
LABELS = ('tests/test_labels.json', 'cmake/test_labels.cmake')


def git(at, *args):
    return subprocess.run(['git', '-C', at, '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                          capture_output=True, check=True, encoding='utf-8').stdout.strip()


def junction(path, target):
    if os.name == 'nt':
        subprocess.run(['cmd', '/d', '/c', 'mklink', '/J', path, target], check=True, capture_output=True)
    else:
        path.symlink_to(target, target_is_directory=True)


class Trees(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name).resolve()
        self.repo, self.root = self.base / 'vm.git', self.base / 'auto'
        self.registry = self.repo / 'edf6-auto'
        git(self.base, 'init', '-q', 'seed')
        seed = self.base / 'seed'
        for rel in ('a.txt', *LABELS):
            (seed / rel).parent.mkdir(exist_ok=True)
            (seed / rel).write_text('x\n')
        (seed / '.gitignore').write_text('build/\ntmp/\n__pycache__/\n*.pyc\n')
        git(seed, 'add', '-A')
        git(seed, 'commit', '-qm', 'seed')
        self.snap = git(seed, 'rev-parse', 'HEAD')
        git(seed, 'clone', '-q', '--bare', '--no-hardlinks', '.', self.repo)
        self.enterContext(patch.object(vm.time, 'time', return_value=NOW))
        self.space = self.enterContext(patch.object(vm.shutil, 'disk_usage', return_value=SimpleNamespace(free=40 << 30)))

    def file(self, name):
        return self.registry / (name + '.json')

    def run_prepare(self, name='mine', *peers):
        return vm.prepare(name, self.snap, self.repo, name + '-1', *peers)

    def tree(self, name, age=4 * DAY):
        self.assertEqual(self.run_prepare(name, 'peer-1'), name)
        file = self.file(name)
        vm.save(file, dict(vm.read(file), used=NOW - age))
        return self.root / name

    def test_first_use(self):
        self.assertFalse(self.root.exists())
        self.assertEqual(self.run_prepare(), 'mine')
        tree = self.root / 'mine'
        self.assertIn('build/', (self.root / 'README.txt').read_text('utf-8'))
        self.assertEqual(json.loads(self.file('mine').read_text()),
                         dict(path=str(tree), gitdir=str(self.repo / 'worktrees/mine'), snap=self.snap,
                              state='ready', used=NOW))
        (tree / 'build').mkdir()
        (tree / 'build/cache').touch()
        seed = self.base / 'seed'
        (seed / 'a.txt').write_text('next')
        git(seed, 'commit', '-qam', 'next')
        git(self.repo, 'fetch', '-q', seed, 'HEAD')
        self.snap = git(seed, 'rev-parse', 'HEAD')
        self.assertEqual(self.run_prepare(), 'mine')
        self.assertEqual((tree / 'a.txt').read_text(), 'next')
        self.assertEqual(vm.read(self.file('mine'))['snap'], self.snap)
        self.assertTrue((tree / 'build/cache').is_file())

    def test_manual(self):
        manual = self.root / 'manual'
        git(self.repo, 'worktree', 'add', '--detach', manual, self.snap)
        self.tree('old')
        self.assertEqual(self.run_prepare('manual'), 'manual-2')
        self.assertFalse((self.root / 'old').exists())
        self.assertEqual(git(manual, 'rev-parse', 'HEAD'), self.snap)
        self.assertFalse(self.file('manual').exists())

    def test_new_commit(self):
        tree = self.tree('ahead')
        git(tree, 'commit', '--allow-empty', '-qm', 'local only')
        head = git(tree, 'rev-parse', 'HEAD')
        self.run_prepare()
        self.assertEqual(git(tree, 'rev-parse', 'HEAD'), head)

    def test_labels(self):
        for i, label in enumerate(LABELS):
            (self.tree(f'labels{i}') / label).write_text('unique')
        self.run_prepare()
        for i, label in enumerate(LABELS):
            self.assertEqual((self.root / f'labels{i}' / label).read_text(), 'unique')

    def test_hidden_index(self):
        for flag in ('assume-unchanged', 'skip-worktree'):
            tree = self.tree(flag)
            git(tree, 'update-index', '--' + flag, 'a.txt')
            (tree / 'a.txt').write_text('unique')
            self.assertFalse(git(tree, 'status', '--porcelain'))
        self.run_prepare()
        for flag in ('assume-unchanged', 'skip-worktree'):
            self.assertEqual((self.root / flag / 'a.txt').read_text(), 'unique')

    def test_suffix(self):
        tree = self.tree('mine')
        (tree / 'a.txt').write_text('working')
        git(tree, 'add', 'a.txt')
        (tree / 'a.txt').write_text('again')
        self.assertEqual(self.run_prepare(), 'mine-2')
        self.assertEqual(git(tree, 'show', ':a.txt'), 'working')
        self.assertEqual((tree / 'a.txt').read_text(), 'again')
        (self.root / 'mine-2/untracked').touch()
        self.assertEqual(self.run_prepare(), 'mine-3')

    def test_ignored_and_locked(self):
        for name, rel in [('cache', 'tests/__pycache__/x'), ('build', 'build/b.obj'),
                          ('pyc', 'file.pyc'), ('other', 'tmp/unique')]:
            path = self.tree(name) / rel
            path.parent.mkdir(exist_ok=True)
            path.touch()
            path.chmod(0o444)
        git(self.repo, 'worktree', 'lock', '--reason', 'in use', self.tree('locked'))
        self.run_prepare()
        self.assertEqual({p.name for p in self.root.iterdir() if p.is_dir()}, {'pyc', 'other', 'locked', 'mine'})

    def test_thresholds(self):
        for name, age in [('young', 6 * 3600), ('newer', DAY), ('oldest', 3 * DAY), ('expired', 3 * DAY + 1)]:
            self.tree(name, age)
        self.run_prepare()
        self.assertFalse(self.file('expired').exists())
        self.assertTrue(self.file('oldest').exists())
        self.space.side_effect = [SimpleNamespace(free=1), SimpleNamespace(free=40 << 30)]
        self.run_prepare()
        self.assertFalse(self.file('oldest').exists())
        self.assertTrue(self.file('newer').exists())
        self.assertTrue(self.file('young').exists())

    def test_resume(self):
        tree = self.tree('old')
        def interrupted(path):
            self.assertEqual(vm.read(self.file('old'))['state'], 'removing')
            (path / '.git').unlink()
            raise InterruptedError('power loss')

        with patch.object(vm, 'delete', interrupted):
            self.run_prepare()
        self.assertTrue(tree.exists())
        self.run_prepare()
        for path in (tree, self.file('old'), self.repo / 'worktrees/old'):
            self.assertFalse(path.exists())

    def test_offline_outside(self):
        outside = self.base / 'offline'
        git(self.repo, 'worktree', 'add', '--detach', outside, self.snap)
        outside.rename(self.base / 'away')
        self.tree('old')
        self.run_prepare()
        self.assertFalse(self.file('old').exists())
        self.assertTrue((self.repo / 'worktrees/offline/gitdir').is_file())

    def test_ownership(self):
        for name in ('path', 'gitdir', 'back', 'common', 'broken'):
            self.tree(name)
        for key in ('path', 'gitdir'):
            file = self.file(key)
            vm.save(file, dict(vm.read(file), **{key: str(self.base)}))
        (self.repo / 'worktrees/back/gitdir').write_text(str(self.base / '.git'))
        (self.repo / 'worktrees/common/commondir').write_text(str(self.base))
        self.file('broken').write_text('{')
        self.run_prepare()
        for name in ('path', 'gitdir', 'back', 'common', 'broken'):
            self.assertTrue((self.root / name / 'a.txt').is_file())

    def test_replaced_during_removal(self):
        tree = self.tree('old')
        file = self.file('old')
        vm.save(file, dict(vm.read(file), state='removing'))
        (tree / '.git').unlink()
        (self.repo / 'worktrees/old/gitdir').write_text(str(self.base / 'seed/.git'))
        self.run_prepare()
        self.assertTrue(file.exists())
        self.assertTrue((tree / 'a.txt').is_file())

    def test_unreadable_status(self):
        tree = self.tree('old')
        real = vm.git

        def unreadable(at, command, *args):
            if at == tree and command == 'status':
                raise PermissionError('unreadable')
            return real(at, command, *args)

        with patch.object(vm, 'git', unreadable):
            self.run_prepare()
            self.assertEqual(self.run_prepare('old'), 'old-2')
        self.assertTrue((tree / 'a.txt').is_file())

    def test_junctions(self):
        target = self.base / 'seed'
        junction(self.root, target)
        with self.assertRaises(ValueError):
            self.run_prepare()
        self.root.rmdir() if os.name == 'nt' else self.root.unlink()
        tree = self.tree('old')
        (tree / 'build').mkdir()
        junction(tree / 'build/link', target)
        self.run_prepare()
        self.assertFalse(tree.exists())
        self.assertTrue((target / 'a.txt').is_file())

    def test_lock(self):
        # Start a real second prepare during the first one's journal write. Zero wait instead of a wall-clock race.
        save = vm.save

        def overlap(file, row):
            child = ('import sys, vm_trees as vm; lock = vm.lock; vm.lock = lambda fd: lock(fd, 0); '
                     'vm.prepare("second", sys.argv[1], sys.argv[2], "second-2")')
            attempt = subprocess.run([sys.executable, '-c', child, self.snap, self.repo], capture_output=True)
            self.assertEqual(attempt.returncode, 3, attempt.stderr)
            self.assertFalse((self.root / 'second').exists())
            save(file, row)

        with patch.object(vm, 'save', overlap):
            self.run_prepare()
        self.assertEqual(self.run_prepare('second'), 'second')

    def host(self, extra='', rc=0, expected='mine'):
        commands = []
        own = f'mine-{os.getpid()}'
        line = '-rw-r--r-- 1 root root 0 Dec 31 09:00 '
        status = f'VM running\ntotal 0\n{line}{own}\n' + (line + extra if extra else '')

        def local(target, command, **kw):
            commands.append(command)
            if target == 'host':
                return subprocess.CompletedProcess(command, rc if command == 'lease status' else 0, stdout=status)
            if 'stdin' in kw:
                return subprocess.run(['bash', '-c', command], **kw)
            return subprocess.CompletedProcess(command, 0)

        with patch.object(build_vm, 'ssh', local), patch.object(build_vm, '_git'):
            with build_vm.leased(CFG, 'mine') as leases:
                path = build_vm.prepare(dict(CFG, repo=self.repo.as_posix()), 'mine', self.snap, leases)
                self.assertEqual(Path(path), self.root / expected)
        self.assertEqual(commands.count('lease status'), 1)
        self.assertEqual(commands[-1], 'lease release ' + own)

    def test_peer(self):
        old = self.tree('old', NOW)  # used=0 is stale in the stdin subprocess too
        self.host('mine-other-2')
        self.assertTrue(old.exists())
        (self.root / 'mine/local').touch()
        self.host(expected='mine-2')
        self.assertFalse(old.exists())

    def test_unknown_status(self):
        old = self.tree('old', NOW)
        self.host('bad row')
        self.assertTrue(old.exists())
        self.host(rc=1, expected='mine-2')
        self.assertTrue(old.exists())

    def test_peer_suffix(self):
        (self.tree('mine') / 'edit').touch()
        self.assertEqual(self.run_prepare('mine', 'mine-2-123'), 'mine-3')
        self.assertEqual(self.run_prepare('mine-3', 'mine-123'), 'mine-3-2')

    def test_same_name(self):
        self.tree('old')
        with patch.object(build_vm, 'ssh') as ssh:
            own = f'mine-{os.getpid()}'
            listing = ''.join(f'-rw-r--r-- 1 root root 0 Dec 31 09:00 {id}\n' for id in (own, 'mine-999999'))
            ssh.return_value = subprocess.CompletedProcess([], 0, stdout=listing)
            with self.assertRaises(SystemExit) as caught:
                with build_vm.leased(CFG, 'mine'):
                    self.fail('same name admitted')
            self.assertEqual(caught.exception.code, 3)
            ssh.assert_called_with('host', 'lease release ' + own, check=True)


if __name__ == '__main__':
    unittest.main()
