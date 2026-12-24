"""On a cloud machine, first in every test's PYTHONPATH (tools/cloud/run_tests.py): notes when a test looks for something only
the developer's PC has (the game, a file outside the checkout by a Windows path) or branches on Windows, which would let it
pass having checked less than it does there. Such a pass does not count (the PC runs the test itself)."""
import atexit
import builtins
import os
import re
import sys

_seen = set()
_GAME = re.compile(r'(^|[\\/])(EDF6?\.(exe|dll)|Root\.cpk|libraryfolders\.vdf)$|EARTH DEFENSE FORCE|^[A-Za-z]:[\\/]', re.I)


def _look(path):
    try:
        path = os.fspath(path)
    except TypeError:
        return
    if isinstance(path, str) and path not in _seen and _GAME.search(path):
        _seen.add(path)


def _wrap(module, name):
    real = getattr(module, name)

    def looked(path, *args, **kw):
        _look(path)
        return real(path, *args, **kw)
    looked.__name__ = name
    setattr(module, name, looked)


for _n in ('exists', 'isfile', 'isdir', 'getsize', 'getmtime'):
    _wrap(os.path, _n)
for _n in ('listdir', 'scandir', 'stat'):
    _wrap(os, _n)
_wrap(builtins, 'open')


def _tell():
    out = os.environ.get('EDF6_CLOUD_LOOKED')
    if out and _seen:
        fd = os.open(out, os.O_WRONLY | os.O_APPEND | os.O_CREAT)   # every process of the test's adds its own
        os.write(fd, ('\n'.join(sorted(_seen)) + '\n').encode('utf-8', 'replace'))
        os.close(fd)


atexit.register(_tell)
