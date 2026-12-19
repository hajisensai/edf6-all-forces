"""The C++ compiler launcher (cmake/compiler_cache.cmake sets it when sccache is installed): runs each compile through
sccache, the compile cache every worktree on this machine shares, and puts the headers back in this worktree.

  python -I -S tools/cc_launcher.py EPOCH ROOT SCCACHE PREFIX COMPILER [ARG ...]

EPOCH: the cache's generation (EPOCH in cmake/compiler_cache.cmake, read here only to be dropped): it is in every
compile's command line, so raising it has ninja compile every object again in every build folder, objects a broken
cache handed out included. ROOT: this checkout. SCCACHE: sccache.exe. PREFIX: cl's /showIncludes line prefix (ninja's
msvc_deps_prefix).

The cache: sccache with SCCACHE_BASEDIRS=ROOT hashes the paths under ROOT relative to it, so a header-identical compile
in another worktree is a hit. On a hit sccache replays the compile's stdout as it was, and cl's /showIncludes lines in it
name the headers of the worktree that compiled it first (D:/APP/edf6-wt-A/src/x.h in worktree B's build): ninja would
keep them as B's dependencies and miss B's own edits. So each such line naming a file that exists under ROOT by the same
relative path is put back under ROOT; a line already under ROOT, or a header outside any checkout (the SDK's, MSVC's),
is passed as it is. (__FILE__ in a hit is the other worktree's too: no test locates files by it, CMakeLists.txt passes
paths.)

No preprocessor cache mode (SCCACHE_DIRECT=0, whatever the environment says): sccache 0.18 has it on by default, and
it takes a hit from the source and the header list a compile recorded without preprocessing again. With basedirs
shared across checkouts that list cannot tell one worktree's headers from another's (sccache:docs/Local.md: the second
checkout "can be handed the first one's object"): the build machine linked an EDF6VehicleCrew.dll whose playerjet.obj
still called the ImpactDamage of before a4c2060d (LNK2019). Off, the key is the preprocessed source itself (-EP, the
basedir stripped): a stale object would need the same preprocessed text. The entries the mode left are never read;
the objects it already put in build folders are compiled again by the epoch 2 that came with it.

The server: one per job (pylib/checklock.py children_die_with_me: every build runs in a kill-on-close job, and a server
started in another session's job would end with it under this one's compiles, as mspdbsrv did), on a port from ROOT and
that job; its cache directory is the machine's one (SCCACHE_DIR, default %LOCALAPPDATA%/edf6-sccache). An SCCACHE_*
variable already set is kept. The exit code and stderr are the compile's.
"""
from __future__ import annotations

import os
import subprocess
import sys
import zlib


def server_env(root: str) -> dict[str, str]:
    """The SCCACHE_* defaults for a compile under ROOT (the ones already set win, but for SCCACHE_DIRECT: always off)."""
    endpoint = os.environ.get('_MSPDBSRV_ENDPOINT_', '')   # checklock: one per job, unset outside one
    port = 40000 + zlib.crc32(f'{os.path.normcase(root)}|{endpoint}'.encode()) % 10000   # no excluded / dynamic port
    local = os.environ.get('LOCALAPPDATA') or os.path.expanduser('~')
    env = {'SCCACHE_BASEDIRS': root, 'SCCACHE_DIR': os.path.join(local, 'edf6-sccache'), 'SCCACHE_CACHE_SIZE': '10G',
           'SCCACHE_SERVER_PORT': str(port), 'SCCACHE_IDLE_TIMEOUT': '600'}
    return {**env, **{k: v for k, v in os.environ.items() if k.startswith('SCCACHE_')}, 'SCCACHE_DIRECT': '0'}


def rebase(path: str, root: str, tops: set[str]) -> str:
    """`path` (a /showIncludes header) under ROOT: itself when it is there already or no ROOT file matches it, else
    ROOT joined with its longest tail that starts with one of ROOT's top-level entries (`tops`, lower case) and is a
    file under ROOT."""
    norm = path.replace('/', '\\')
    low = norm.lower()
    base = root.lower().rstrip('\\') + '\\'
    if low.startswith(base):
        return path
    parts = norm.split('\\')
    for i in range(1, len(parts)):
        if parts[i].lower() in tops:
            candidate = os.path.join(root, *parts[i:])
            if os.path.isfile(candidate):
                return candidate
    return path


def fix_includes(out: bytes, root: str, prefix: str) -> bytes:
    """cl's stdout with every /showIncludes line's header rebased (bytes as latin-1: any code page round-trips)."""
    text = out.decode('latin-1')
    if prefix not in text:
        return out
    tops = {n.lower() for n in os.listdir(root)}
    lines = text.splitlines(keepends=True)
    for i, line in enumerate(lines):
        if not line.startswith(prefix):
            continue
        body = line[len(prefix):]
        end = len(body.rstrip('\r\n'))
        name = body[:end].lstrip(' ')
        moved = rebase(name, root, tops)
        if moved != name:
            lines[i] = prefix + body[:end - len(name)] + moved + body[end:]
    return ''.join(lines).encode('latin-1')


def main(argv: list[str]) -> int:
    if len(argv) < 5 or not argv[0].startswith('epoch='):
        print(__doc__, file=sys.stderr)
        return 2
    root, sccache, prefix, command = os.path.normpath(argv[1]), argv[2], argv[3], argv[4:]
    env = {**os.environ, **server_env(root)}
    done = subprocess.run([sccache, *command], stdout=subprocess.PIPE, env=env)
    sys.stdout.buffer.write(fix_includes(done.stdout, root, prefix))
    sys.stdout.buffer.flush()
    return done.returncode


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
