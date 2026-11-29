"""The one list of the repository's Python module folders, for running an entry script directly.

An entry script (`python tools/x.py`, `python testrange/run_test.py`, ...) starts with `import _paths`, which puts the
folders on sys.path. ctest, tools/check.py and CI already set PYTHONPATH to the same folders, so there this does nothing.
A frozen EXE has none of these folders; the missing ones are skipped.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODULE_DIRS = ('pylib', 'tools', 'testrange', 'tests', 'tests/autopilot', 'autoturret/tools')

_have = {os.path.normcase(os.path.abspath(p or os.getcwd())) for p in sys.path}
for _d in reversed([os.path.join(ROOT, d) for d in MODULE_DIRS]):
    if os.path.isdir(_d) and os.path.normcase(_d) not in _have:
        sys.path.insert(0, _d)
