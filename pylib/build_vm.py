"""Shared SSH and Git helpers for the leased Windows build VM."""
from __future__ import annotations

from contextlib import contextmanager
import os
import shlex
import subprocess
import sys
import uuid

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-check.json')
RENEW_S = 240
SSH_OPTS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=30']
BUSY = 3   # the host's acquire: the build machine may not start now (it does not queue)


def _git(*args: str, env: dict | None = None) -> str:
    return subprocess.run(['git', '-C', ROOT, *args], check=True, capture_output=True, text=True,
                          env=env).stdout.strip()


def _worktrees(vm: str, *args: str) -> None:
    with open(os.path.join(ROOT, 'pylib', 'vm_prune.py'), 'rb') as f:
        rc = ssh(vm, shlex.join(['python', '-X', 'utf8', '-', *args]), stdin=f).returncode
    if rc == BUSY:
        print(f'{args[0]} 正在被另一次运行使用', file=sys.stderr)
    if rc:
        raise SystemExit(rc)


@contextmanager
def prune(vm: str, worktrees: str, keep: str, repo: str):
    """Validate and clean before checkout. Hold the same lock for either job through its last transfer."""
    args = vm, keep, worktrees, repo
    _worktrees(*args)
    token = uuid.uuid4().hex
    _worktrees(*args, 'acquire', token)
    try:
        yield
    finally:
        _worktrees(*args, 'release', token)


def ssh(target: str, command: str, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(['ssh', *SSH_OPTS, target, command], **kw)


def checkout_command(repo: str, wt: str, name: str, snap: str) -> str:
    """Bash on the VM. Publish the backup ref before allowing either destructive git command."""
    return 'set -e\n' + shlex.join(['set', '--', repo, wt, name, snap]) + r'''
if [ ! -e "$2" ]; then
    git -C "$1" worktree add -q --detach "$2" "$4"
    exit
fi
test -f "$2/.git"
cd "$2"
status=$(git --no-optional-locks status --porcelain --no-renames --untracked-files=all)
while IFS= read -r row; do
    case "$row" in
        ""|??" tests/test_labels.json"|??" cmake/test_labels.cmake") continue ;;
    esac
    (
        index=$(git rev-parse --git-path index)
        tmp=$(mktemp -d "$index.save.XXXXXXXX")
        trap 'rm -f "$tmp/index" "$tmp/index.lock"; rmdir "$tmp"' EXIT
        cp "$index" "$tmp/index"
        export GIT_INDEX_FILE="$tmp/index"
        commit() {
            git -c user.name=remote-check -c user.email=remote-check@localhost commit-tree "$1" -p "$2" -m "$3"
        }
        parent=$(git rev-parse HEAD)
        base=$(git rev-parse 'HEAD^{tree}')
        staged=$(git write-tree)
        # Keep even the index-only version of a file edited again after staging.
        if [ "$staged" != "$base" ]; then
            parent=$(commit "$staged" "$parent" 'remote-check saved index')
        fi
        git add -A
        tree=$(git write-tree)
        saved=$(commit "$tree" "$parent" 'remote-check saved worktree')
        stamp=$(date -u +%Y%m%dT%H%M%S%NZ)
        ref="refs/heads/rc-saved/$3-$stamp"
        git update-ref "$ref" "$saved" ""
        echo "$ref"
    )
    break
done <<< "$status"
git checkout -q --force --detach --no-overwrite-ignore "$4"
git clean -fdq
'''
