"""Shared host lease, snapshot transfer and checkout for the Windows build VM."""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import json
import os
import shlex
import signal
import subprocess
import sys
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-check.json')
RENEW_S = 240
SSH_OPTS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=30']
BUSY = 3


def _timed(process, read, seconds):
    # Kill the transport tree before joining the reader: git's ssh inherits its pipes.
    with ThreadPoolExecutor(1) as pool:
        try:
            return pool.submit(read).result(timeout=seconds)
        except (TimeoutError, KeyboardInterrupt) as exc:
            if os.name == 'nt':
                subprocess.run(['taskkill', '/F', '/T', '/PID', str(process.pid)], capture_output=True)
                process.kill()
            else:
                os.killpg(process.pid, signal.SIGKILL)
            process.wait()
            if isinstance(exc, KeyboardInterrupt):
                raise
            raise SystemExit(f'构建机连接超时（{seconds} 秒）') from exc


def _git(*args: str, env: dict | None = None) -> str:
    cmd = ['git', '-C', ROOT, *args]
    if args[0] in ('push', 'ls-remote'):
        env = dict(os.environ if env is None else env, GIT_SSH_COMMAND=shlex.join(['ssh', *SSH_OPTS]))
        with subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              encoding='utf-8', start_new_session=os.name != 'nt') as process:
            out, err = _timed(process, process.communicate, 900)
            if process.returncode:
                raise subprocess.CalledProcessError(process.returncode, cmd, out, err)
            return out.strip()
    return subprocess.run(cmd, check=True, capture_output=True, encoding='utf-8', env=env).stdout.strip()


def _push(remote, name, snap, base):
    targets = {f'refs/heads/slot/{name}/{rev}': rev for rev in (snap, base) if rev}
    pending = targets
    for attempt in range(2):
        try:
            _git('push', '-q', remote, *(f'{rev}:{ref}' for ref, rev in pending.items()))
            if not attempt:
                return
        except subprocess.CalledProcessError as exc:
            failure = exc
        # Another push may have created the same base. Verify all refs even after a successful repair.
        lines = _git('ls-remote', remote, *targets).splitlines()
        actual = {ref: rev for rev, ref in (line.split('\t') for line in lines)}
        if any(ref in actual and actual[ref] != rev for ref, rev in targets.items()):
            raise failure
        pending = {ref: rev for ref, rev in targets.items() if ref not in actual}
        if not pending:
            return
    raise failure


def hidden_files():
    return [entry[2:] for entry in _git('ls-files', '-v', '-z').split('\0')
            if entry and (entry[0].islower() or entry[0] == 'S')]


def nested_repos(tree):
    return [entry.split('\t', 1)[1] for entry in _git('ls-tree', '-r', '-z', tree).split('\0')
            if entry.startswith('160000 ')]


def ssh(target: str, command: str, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(['ssh', *SSH_OPTS, target, command], **kw)


@contextmanager
def leased(cfg, name):
    lease = f'{name}-{os.getpid()}'
    stop = threading.Event()

    def call(action, **kw):
        cmd = f'{cfg["lease_cmd"]} {action}'
        return ssh(cfg['host_ssh'], f'{cmd} {shlex.quote(lease)}', **kw)

    def renew():
        while not stop.wait(RENEW_S):
            if call('renew', capture_output=True).returncode:
                print('PVE lease renewal failed', file=sys.stderr, flush=True)

    result = call('acquire').returncode
    if result == BUSY:
        yield None
        return
    try:
        if result:
            raise SystemExit('Cannot start PVE build VM')
        threading.Thread(target=renew, daemon=True).start()
        yield True
    finally:
        stop.set()
        call('release', check=True)


class Slot:
    def __init__(self, vm, process, path, token):
        self.vm, self.process = vm, process
        self.path, self.token = path, token

    def alive(self):
        if self.process.poll() is not None:
            raise SystemExit('构建机槽位连接已断，本次结果作废')
        return True

    def run(self, command, env, **kw):
        self.alive()
        if env:
            exports = shlex.join([f'{key}={value}' for key, value in env.items()])
            command = f'export {exports} && ( {command} )'
        args = ['python', '-X', 'utf8', f'{self.path}/pylib/vm_slot.py',
                'run', self.path, self.token, '--', command]
        try:
            return ssh(self.vm, shlex.join(args), **kw)
        finally:
            self.alive()

    def _transfer(self, *args):
        # scp runs outside the slot's busy lock. If hold dies mid-transfer, the slot can be
        # reused before scp finishes. The second check discards the result, not any writes.
        self.alive()
        try:
            result = subprocess.run(['scp', '-q', *SSH_OPTS, *args])
        finally:
            self.alive()
        if result.returncode:
            raise SystemExit(result.returncode)

    def fetch(self, remote_rel_list, local_dir):
        self._transfer('-r', *(f'{self.vm}:{self.path}/{rel}' for rel in remote_rel_list), local_dir)

    def send(self, local_list, remote_rel_dir):
        self._transfer(*local_list, f'{self.vm}:{self.path}/{remote_rel_dir}/')


@contextmanager
def slot(cfg, name, snap, *, base=None):
    vm, repo = cfg['ssh'], cfg['repo']
    q = shlex.quote(repo)
    ssh(vm, f'test -d {q} || git init -q --bare {q}', check=True, timeout=300)
    _push(f'{vm}:{repo}', name, snap, base)
    config = subprocess.run(['git', '-C', ROOT, 'config', '--get', 'core.autocrlf'],
                            stdout=subprocess.PIPE, text=True)
    if config.returncode not in (0, 1):
        raise SystemExit(config.returncode)
    args = shlex.join(['hold', name, snap, repo, config.stdout.strip() or 'false'])
    source = shlex.join(['git', '-C', repo, 'show', f'{snap}:pylib/vm_slot.py'])
    command = f'src=$({source}) && test -n "$src" || exit 4; exec python -X utf8 -c "$src" {args}'
    process = subprocess.Popen(['ssh', *SSH_OPTS, vm, command], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, encoding='utf-8', start_new_session=os.name != 'nt')

    def handshake():
        line = process.stdout.readline()
        if not line:
            raise SystemExit(process.wait() or 4)
        return line

    try:
        line = _timed(process, handshake, 300)
        current = Slot(vm, process, **json.loads(line))
        current.alive()
        yield current
    finally:
        process.stdin.close()
        process.stdout.close()
        try:
            process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
