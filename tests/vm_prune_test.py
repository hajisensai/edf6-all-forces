"""pylib/vm_prune.py: which of the build VM's worktrees go, on real git worktrees in a temporary folder."""
from __future__ import annotations

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

import vm_prune

DAY, NOW = 86400.0, 2_000_000_000.0
PLENTY, SHORT = 100 * 2**30, 1 * 2**30


def git(at: Path, *args: str) -> None:
    subprocess.run(['git', '-C', str(at), '-c', 'user.name=t', '-c', 'user.email=t@t', *args], check=True, capture_output=True)


class Prune(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.repo, self.root = Path(temp.name, 'repo'), Path(temp.name, 'wt')
        self.root.mkdir()
        subprocess.run(['git', 'init', '-q', str(self.repo)], check=True)
        for rel in ('a.txt', 'tests/test_labels.json', '.gitignore'):
            (self.repo / rel).parent.mkdir(exist_ok=True)
            (self.repo / rel).write_text('build/\n')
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
        # git status may refresh the index: the ages are read before it runs, as on the VM
        vm_prune.prune(str(self.root), keep, NOW, free)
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

    def test_stops_once_enough_is_free(self):
        asked = []
        trees = [('b', NOW - 1 * DAY), ('a', NOW - 2 * DAY)]
        got = vm_prune.choose(trees, NOW, SHORT, lambda p: asked.append(p) or 50 * 2**30, lambda p: None)
        self.assertEqual((got, asked), (['a'], ['a']))


if __name__ == '__main__':
    unittest.main()
