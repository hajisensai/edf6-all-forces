"""pylib/vm_prune.py: which of the build VM's worktrees go, on real git worktrees in a temporary folder."""
from __future__ import annotations

import contextlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import build_vm
import vm_prune

DAY, NOW = 86400.0, 2_000_000_000.0
PLENTY, SHORT = 100 * 2**30, 1 * 2**30


def git(at: Path, *args: str) -> str:
    return subprocess.run(['git', '-C', str(at), '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                          check=True, capture_output=True, encoding='utf-8').stdout.strip()


class Prune(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.repo, self.root = Path(temp.name, 'repo'), Path(temp.name, 'wt')
        self.root.mkdir()
        subprocess.run(['git', 'init', '-q', str(self.repo)], check=True)
        for rel in ('a.txt', *vm_prune.GENERATED, '.gitignore'):
            (self.repo / rel).parent.mkdir(exist_ok=True)
            (self.repo / rel).write_text('build/\ntmp/\n__pycache__/\n*.pyc\n' if rel == '.gitignore' else 'build/\n')
        git(self.repo, 'add', '-A')
        git(self.repo, 'commit', '-qm', 'x')

    def tree(self, name: str, days: float) -> Path:
        at = self.root / name
        git(self.repo, 'worktree', 'add', '-q', '--detach', str(at))
        (at / 'build').mkdir()
        (at / 'build' / 'x.obj').write_bytes(b'0' * 100)
        os.chmod(at / 'build' / 'x.obj', 0o444)
        self.age(at, days)
        return at

    def age(self, at: Path, days: float) -> None:
        when = NOW - days * DAY
        for p in (at / 'build', at, self.repo / '.git' / 'worktrees' / at.name / 'index'):
            os.utime(p, (when, when))

    def left(self, free: float, keep: str = 'mine') -> set[str]:
        vm_prune.prune(str(self.root), keep, str(self.repo), NOW, free)
        return {p.name for p in self.root.iterdir()}

    def test_stale_goes_recent_stays(self):
        self.tree('old', 4)
        self.tree('new', 2)
        self.assertEqual(self.left(PLENTY), {'new'})
        self.assertNotIn('old', subprocess.run(['git', '-C', str(self.repo), 'worktree', 'list'], capture_output=True,
                                               text=True).stdout)

    def test_short_of_space_takes_recent_but_not_in_use(self):
        self.tree('new', 2)
        self.tree('running', 0.1)
        self.assertEqual(self.left(SHORT), {'running'})

    def test_own_tree_and_locked_tree_stay(self):
        self.tree('mine', 9)
        self.tree('combat', 9)
        (self.root / 'combat.busy').mkdir()
        os.utime(self.root / 'combat.busy', (NOW, NOW))
        self.assertEqual(self.left(SHORT), {'mine', 'combat', 'combat.busy'})

    def test_edits_stay_labels_do_not(self):
        for name, rel in (('edited', 'a.txt'), ('added', 'log.txt'), ('labels', 'tests/test_labels.json')):
            at = self.tree(name, 9)
            (at / rel).write_text('changed by hand')
            self.age(at, 9)
        self.assertEqual(self.left(SHORT), {'edited', 'added'})

    def test_not_a_worktree_stays(self):
        (self.root / 'stuff').mkdir()
        (self.root / 'stuff' / 'f').write_text('x')
        self.assertEqual(self.left(SHORT), {'stuff'})

    def reject_root(self, root: str) -> None:
        with patch.object(vm_prune.os, 'scandir', side_effect=AssertionError('scanned unsafe root')):
            with self.assertRaises((ValueError, OSError)):
                vm_prune.prune(root, 'mine', str(self.repo), NOW, SHORT)

    def test_bad_roots(self):
        for root in ('', 'wt', self.root.anchor, str(self.root / 'missing'), str(self.repo / 'a.txt')):
            with self.subTest(root=root):
                self.reject_root(root)
        if os.name == 'nt':
            with patch.object(vm_prune.os, 'lstat', side_effect=AssertionError('touched volume root')):
                for root in ('C:', 'C:/', '//invalid/share/', '//invalid/share', '/relative-to-drive'):
                    self.reject_root(root)
        result = subprocess.run([sys.executable, vm_prune.__file__, 'mine', '', str(self.repo)],
                                cwd=self.root, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('absolute', result.stderr)

    def test_junction_root(self):
        self.tree('old', 9)
        link = self.root.parent / 'link'
        if os.name == 'nt':
            subprocess.run(['cmd', '/d', '/c', 'mklink', '/J', str(link), str(self.root)],
                           check=True, capture_output=True)
        else:
            link.symlink_to(self.root, target_is_directory=True)
        self.reject_root(str(link) + os.sep)
        self.assertTrue((self.root / 'old').is_dir())

    def test_other_repo_locked_and_unregistered(self):
        other = self.root.parent / 'other.git'
        git(self.repo, 'clone', '--bare', '--local', str(self.repo), str(other))
        git(other, 'worktree', 'add', '-q', '--detach', str(self.root / 'other'))
        locked = self.tree('locked', 9)
        git(self.repo, 'worktree', 'lock', '--reason', 'in use', str(locked))
        shutil.copytree(locked, self.root / 'copy')
        self.tree('old', 9)
        with contextlib.redirect_stdout(io.StringIO()) as log:
            self.assertEqual(self.left(SHORT), {'locked', 'copy', 'other'})
        self.assertIn('kept other: different or unreadable repository', log.getvalue())
        self.assertIn('kept copy: gitdir points to another worktree', log.getvalue())

    def test_registration_required(self):
        self.tree('old', 9)
        real_git = vm_prune._git

        def missing(at, *args):
            return '' if args[:2] == ('worktree', 'list') else real_git(at, *args)

        with patch.object(vm_prune, '_git', missing):
            self.assertEqual(self.left(SHORT), {'old'})

    def test_second_cleaner_cannot_take_live_rename(self):
        self.tree('old', 9)
        rename = os.rename

        def overlap(src, dst):
            rename(src, dst)
            self.assertEqual(vm_prune.prune(str(self.root), 'mine', str(self.repo), NOW, SHORT), [])
            self.assertTrue(Path(dst).is_dir())

        with patch.object(vm_prune.os, 'rename', overlap):
            self.assertEqual(self.left(SHORT), set())

    def test_ignored_files(self):
        at = self.tree('unique', 9)
        (at / 'tmp').mkdir()
        (at / 'tmp' / 'mine 1').write_bytes(b'first')
        (at / 'tmp' / 'mine 2').write_bytes(b'second')
        cache = self.tree('cache', 9)
        (cache / 'tests' / '__pycache__').mkdir()
        (cache / 'tests' / '__pycache__' / 'file').touch()
        (cache / 'file.pyc').touch()
        self.age(at, 9)
        self.age(cache, 9)
        with contextlib.redirect_stdout(io.StringIO()) as log:
            self.assertEqual(self.left(PLENTY), {'unique'})
        self.assertIn('2 ignored files (11 bytes), e.g. tmp/mine ', log.getvalue())

    def test_changes_after_rename(self):
        rename = os.rename
        for name in ('busy', 'edit', 'used', 'lock', 'failed'):
            self.tree(name, 9)

        def race(src, dst):
            before, after = Path(src), Path(dst)
            if before.name == 'failed':
                raise PermissionError('in use')
            rename(src, dst)
            if before.name == 'busy':
                marker = self.root / 'busy.busy'
                marker.mkdir()
                os.utime(marker, (NOW, NOW))
            if before.name == 'edit':
                (after / 'a.txt').write_text('new contents')
            if before.name == 'used':
                os.utime(after / 'build', (NOW, NOW))
            if before.name == 'lock':
                (self.repo / '.git/worktrees/lock/locked').write_text('other job')

        with patch.object(vm_prune.os, 'rename', race):
            self.assertEqual(self.left(SHORT), {'busy', 'busy.busy', 'edit', 'used', 'lock', 'failed'})
        self.assertEqual((self.root / 'edit/a.txt').read_text(), 'new contents')

    def test_interrupted_prune(self):
        self.tree('old', 0).rename(self.root / 'old.pruning-123')
        dirty = self.tree('dirty', 9)
        (dirty / 'a.txt').write_text('preserve')
        # The edit follows the aged index, even for equal-size writes in the same second on Windows.
        os.utime(dirty / 'a.txt', (NOW, NOW))
        dirty.rename(self.root / 'dirty.pruning-456')
        self.assertEqual(self.left(PLENTY), {'dirty.pruning-456'})
        self.assertIn('dirty', git(self.repo, 'worktree', 'list'))

    def test_stale_busy(self):
        self.tree('stale', 9)
        marker = self.root / 'stale.busy'
        marker.mkdir()
        os.utime(marker, (NOW - DAY, NOW - DAY))
        self.assertEqual(self.left(SHORT), {'stale.busy'})

    def test_owner_change(self):
        path = str(self.root / 'reused')
        marker = self.root / 'reused.busy'
        old, new = 'a' * 32, 'b' * 32
        vm_prune.acquire(path, old, str(self.repo))
        with patch.object(vm_prune.time, 'time', return_value=marker.stat().st_mtime + DAY - 1):
            with self.assertRaises(SystemExit) as ex:
                vm_prune.acquire(path, new, str(self.repo))
            self.assertEqual(ex.exception.code, 3)
        with patch.object(vm_prune.time, 'time', return_value=marker.stat().st_mtime + DAY):
            vm_prune.acquire(path, new, str(self.repo))
        with self.assertRaises(FileNotFoundError):
            vm_prune.release(path, old)
        self.assertTrue(marker.is_dir())
        vm_prune.release(path, new)

    def test_shared_lease(self):
        def local(vm, command, stdin):
            self.assertEqual(vm, 'offline')
            return subprocess.run(['bash', '-c', command], stdin=stdin, capture_output=True)

        marker = self.root / 'mine.busy'
        marker.mkdir()
        os.utime(marker, (1, 1))
        args = 'offline', self.root.as_posix(), 'mine', self.repo.as_posix()
        with patch.object(build_vm, 'ssh', local):
            with self.assertRaisesRegex(RuntimeError, 'transfer'):
                with build_vm.prune(*args):
                    self.assertTrue(marker.is_dir())
                    with contextlib.redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit) as ex:
                        with build_vm.prune(*args):
                            self.fail('concurrent checkout')
                    self.assertEqual(ex.exception.code, 3)
                    self.assertIn('正在被另一次运行使用', err.getvalue())
                    self.assertTrue(marker.is_dir())
                    raise RuntimeError('transfer failed')
        self.assertFalse(marker.exists())

    def checkout(self, at: Path):
        command = build_vm.checkout_command(self.repo.as_posix(), at.as_posix(), at.name, git(self.repo, 'rev-parse', 'HEAD'))
        return subprocess.run(['bash', '-c', command], capture_output=True, text=True)

    def test_save_before_checkout(self):
        at = self.tree('save', 9)
        (at / 'a.txt').write_text('staged')
        git(at, 'add', 'a.txt')
        (at / 'a.txt').write_text('working')
        (at / 'new file').write_text('untracked')
        (at / 'cmake/test_labels.cmake').unlink()
        result = self.checkout(at)
        self.assertEqual(result.returncode, 0, result.stderr)
        ref = result.stdout.strip()
        self.assertRegex(ref, r'^refs/heads/rc-saved/save-\d{8}T\d+Z$')
        self.assertEqual(git(at, 'show', ref + '^:a.txt'), 'staged')
        self.assertEqual(git(at, 'show', ref + ':a.txt'), 'working')
        self.assertEqual(git(at, 'show', ref + ':new file'), 'untracked')
        self.assertNotIn('cmake/test_labels.cmake', git(at, 'ls-tree', '-r', '--name-only', ref))
        self.assertEqual(git(at, 'status', '--porcelain'), '')

    def test_untracked_only_in_bare_checkout(self):
        bare = self.root.parent / 'bare.git'
        git(self.repo, 'clone', '--bare', '--local', str(self.repo), str(bare))
        self.repo = bare
        at = self.root / 'first'
        result = self.checkout(at)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIsNone(vm_prune.ownership(str(at), str(at), str(bare)))
        (at / 'new').write_text('only copy')
        result = self.checkout(at)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout.strip(), r'^refs/heads/rc-saved/first-\d{8}T\d+Z$')
        self.assertEqual(git(bare, 'show', result.stdout.strip() + ':new'), 'only copy')
        self.assertEqual(self.left(SHORT), set())

    def test_recreate_missing_checkout(self):
        at = self.root / 'mine'
        git(self.repo, 'worktree', 'add', '--detach', str(at))
        shutil.rmtree(at)
        self.assertEqual(self.left(PLENTY), set())
        result = self.checkout(at)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(git(at, 'status', '--porcelain'), '')

    def test_save_failure(self):
        at = self.tree('blocked', 9)
        git(self.repo, 'branch', 'rc-saved')
        (at / 'a.txt').write_text('staged')
        git(at, 'add', 'a.txt')
        (at / 'local').write_text('not saved')
        index = self.repo / '.git/worktrees/blocked/index'
        before = index.read_bytes()
        result = self.checkout(at)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('refs/heads/rc-saved/', result.stderr)
        self.assertEqual(index.read_bytes(), before)
        self.assertEqual((at / 'a.txt').read_text(), 'staged')
        self.assertEqual((at / 'local').read_text(), 'not saved')

    def test_only_labels_need_no_save(self):
        at = self.tree('labels', 9)
        for label in vm_prune.GENERATED:
            (at / label).write_text('generated')
        result = self.checkout(at)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(git(at, 'for-each-ref', 'refs/heads/rc-saved/'), '')
        self.assertEqual(git(at, 'status', '--porcelain'), '')

    def test_stops_once_enough_is_free(self):
        asked = []
        trees = [('b', NOW - 1 * DAY), ('a', NOW - 2 * DAY)]
        got = vm_prune.choose(trees, NOW, SHORT, lambda p: asked.append(p) or 50 * 2**30, lambda p: None)
        self.assertEqual((got, asked), (['a'], ['a']))


if __name__ == '__main__':
    unittest.main()
