"""Runs a command gently on this machine: it and everything it starts at idle priority, off the game's cores while the
game runs (pylib/checklock.py gentle), and ended with this process.

  python tools/gentle.py COMMAND [ARG ...]

build.cmd builds through it: a session's build.cmd ran every compiler at normal priority on every core, and a game
under test beside it (below normal, tests/autopilot/drive.py) took 12-38 s frames (2026-12-01, live run 3, the other
worktrees' build/.ninja_log against the long frames). Inside a check (its job holds this process already) it only runs
the command. Exit: the command's.
"""
from __future__ import annotations

import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'pylib'))
import checklock  # noqa: E402


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2
    checklock.gentle()
    return subprocess.call(argv)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
