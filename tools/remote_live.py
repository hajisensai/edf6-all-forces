"""Real-game tests on other people's laptops, so this machine stays free (2026-12-31: 「直接丢笔记本上测试就行，主要是
我这台电脑平时要用」).

  python tools/remote_live.py kit                 the zip its owner unpacks and double-clicks once (build/remote-live/)
  python tools/remote_live.py connect NAME USER@ADDR   remember a laptop, put the portable Python there, check it
  python tools/remote_live.py check               what is missing on each (game, plugin, Steam, power)
  python tools/remote_live.py run [--on NAME] [--anyway] SCRIPT ARGS...    one test there, e.g.
      python tools/remote_live.py run tests/autopilot/drive.py run range 1 60 run.log --shots shots
      python tools/remote_live.py run tools/perfrun.py bench:2000 --flip "ObjectUpdateMT=0" --normal-priority
  python tools/remote_live.py fetch JOB           join a job again after a dropped connection, and get its results

The owner's own Windows account, Steam and EDF6 are used. Their part is the kit alone: it installs OpenSSH, adds this
machine's test key and opens the port to the local network and Tailscale. With TS_AUTHKEY set (a one-time key), `kit`
also packs Tailscale and that key, for a laptop on another network.

run: the laptops are tried in the order they were connected until one is free (--on: that one alone). This worktree's Python folders and built DLLs (build them first) go into a new folder there, and the script runs
in the logged-in desktop through tools/remote_live_agent.py; paths in ARGS are relative to that folder. For
`drive.py run` this build's plugins are placed for the run, unless ARGS place a VehicleCrew themselves. Whatever the
run wrote comes back into build/remote-live/<job>/. It refuses while the owner uses the laptop, plays, or is on battery
(--anyway: ask them first). The full mod must be installed there once with the normal installer.
Performance: compare only runs of the same laptop (--flip in one launch), never with this machine's numbers.

The laptops are kept in %APPDATA%/EDF6AllForces/remote-live.json, the key in ~/.ssh/edf6_remote_live.
"""
from __future__ import annotations

import base64
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
import zipfile

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-live.json')
KEY = os.path.join(os.path.expanduser('~'), '.ssh', 'edf6_remote_live')
OUT = os.path.join(ROOT, 'build', 'remote-live')
REFUSED = 76                # remote_live_agent.py's: the laptop is in use
BASE = 'EDF6RemoteTest'     # the folder in the owner's profile everything of ours is in
OPENSSH = ('https://github.com/PowerShell/Win32-OpenSSH/releases/download/10.0.0.0p2-Preview/OpenSSH-Win64-v10.0.0.0.msi',
           'ddec9c53864280759cf9f74791cefd387100e3946aa849a1c138a4ed1b96b7d9')
TAILSCALE = 'https://pkgs.tailscale.com/stable/tailscale-setup-latest-amd64.msi'
PYTHON = 'https://www.python.org/ftp/python/3.12.7/python-3.12.7-embed-amd64.zip'
PACKAGES = ('pillow==11.0.0', 'numpy==2.4.4')
SOURCES = ('pylib', 'tools', 'testrange', 'tests', 'autoturret/tools', 'data', 'i18n', 'edf5campaign', 'CMakeLists.txt',
           'edf5port/*.py', 'edf5port/*.json', 'edf41port/*.py', 'edf41port/*.json')
CREW = 'build/Mods/Plugins/EDF6VehicleCrew.dll'
TURRET = 'build/Mods/Plugins/EDF6AutoTurret.dll'
BUILT = (CREW, TURRET, 'build/tools/EDF6Autopilot.dll')
PERF_BUILT = ('build/rip_sampler.exe', 'build/Mods/Plugins/EDF6VehicleCrew.pdb')
# ASCII only: cmd.exe reads it in the machine's own code page.
STARTER = r'''@echo off
cd /d "%~dp0"
if not exist "%~dp0setup.ps1" goto unpack
set "KIT=%~dp0setup.ps1"
powershell -NoProfile -EncodedCommand @@
exit /b
:unpack
powershell -NoProfile -EncodedCommand ##
'''


def encoded(script: str) -> str:
    return base64.b64encode(script.encode('utf-16-le')).decode()


def starter() -> str:
    # The account is taken before the elevation: the administrator who says yes may be another one.
    elevate = ('$i = [Security.Principal.WindowsIdentity]::GetCurrent(); '
               '$a = \'-NoProfile -ExecutionPolicy Bypass -File "{0}" -User "{1}" -Sid {2}\' '
               '-f $env:KIT, $env:USERNAME, $i.User.Value; '
               'if ((& "$env:SystemRoot\\System32\\whoami.exe" /groups) -match "S-1-5-32-544") { $a += " -Admin" }; '
               'Start-Process powershell -Verb RunAs -ArgumentList $a')
    unpack = "Read-Host '请先把压缩包解压出来（右键 → 全部解压缩），再双击解压出来的这个文件。按回车关闭'"
    return STARTER.replace('@@', encoded(elevate)).replace('##', encoded(unpack)).replace('\n', '\r\n')


def download(url: str, sha256: str | None = None) -> str:
    path = os.path.join(OUT, 'cache', url.rsplit('/', 1)[1])
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not os.path.exists(path):
        print('downloading', url, flush=True)
        with urllib.request.urlopen(url, timeout=60) as r, open(path + '.tmp', 'wb') as f:
            shutil.copyfileobj(r, f)
        os.replace(path + '.tmp', path)
    if sha256 and digest(path) != sha256:
        os.remove(path)
        raise SystemExit(f'remote_live: {url} is not the file expected (sha256)')
    return path


def digest(path: str) -> str:
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def kit() -> int:
    if not os.path.exists(KEY):
        os.makedirs(os.path.dirname(KEY), exist_ok=True)
        subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'edf6-remote-test', '-f', KEY], check=True)
    out = os.path.join(OUT, 'EDF6远程测试准备.zip')
    openssh = download(*OPENSSH)
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('双击我.cmd', starter())
        with open(os.path.join(ROOT, 'tools', 'remote_live_setup.ps1'), encoding='utf-8-sig') as f:
            z.writestr('setup.ps1', f.read().encode('utf-8-sig'))    # Windows PowerShell reads UTF-8 only with a BOM
        z.write(KEY + '.pub', 'key.pub')
        z.write(openssh, 'openssh.msi')
        auth = os.environ.get('TS_AUTHKEY')
        if auth:
            z.write(download(TAILSCALE), 'tailscale.msi')
            z.writestr('tailscale.key', auth)
    print(out)
    print('with Tailscale: send it to the owner only, it holds your auth key' if auth else
          'without Tailscale: works only on the same local network')
    return 0


def options(cfg: dict) -> list[str]:
    return ['-i', KEY, '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15',
            '-o', 'ServerAliveInterval=30', '-o', 'StrictHostKeyChecking=accept-new', '-o', f'User="{cfg["user"]}"']


def config() -> dict:
    """Every laptop by name, in the order connected."""
    try:
        with open(CONFIG, encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def laptop(name: str) -> dict:
    known = config()
    if name not in known:
        raise SystemExit(f'remote_live: no laptop {name!r} (known: {", ".join(known) or "none: `kit`, then `connect`"})')
    return known[name]


def ssh(cfg: dict, command: str) -> int:
    return subprocess.run(['ssh', *options(cfg), cfg['host'], command]).returncode


def put(cfg: dict, path: str, dest: str) -> None:
    subprocess.run(['scp', '-q', *options(cfg), path, f'{cfg["host"]}:{dest}'], check=True)


def unpack(cfg: dict, archive: str, folder: str) -> None:
    """The local tar.gz `archive` unpacked into the new remote `folder` (under BASE)."""
    win = folder.replace('/', '\\')
    if ssh(cfg, f'cmd /c "mkdir {win}"'):
        raise SystemExit(f'remote_live: cannot make {folder} there')
    put(cfg, archive, f'{folder}/upload.tar.gz')
    if ssh(cfg, f'cmd /c "%SystemRoot%\\System32\\tar.exe -xf {folder}/upload.tar.gz -C {folder} && del {win}\\upload.tar.gz"'):
        raise SystemExit(f'remote_live: cannot unpack into {folder} there')


def portable_python() -> tuple[str, str]:
    """(tar.gz, name) of a Python with the tests' packages that needs no installing there."""
    name = 'python-' + hashlib.sha256(' '.join((PYTHON, *PACKAGES)).encode()).hexdigest()[:8]
    out = os.path.join(OUT, 'cache', name + '.tar.gz')
    if not os.path.exists(out):
        tree = os.path.join(OUT, 'cache', name)
        shutil.rmtree(tree, ignore_errors=True)
        with zipfile.ZipFile(download(PYTHON)) as z:
            z.extractall(tree)
        os.remove(os.path.join(tree, 'python312._pth'))    # with it, a script's own folder is not on sys.path
        subprocess.run([sys.executable, '-m', 'pip', 'install', '-q', '--only-binary', ':all:', '--python-version', '3.12',
                        '--platform', 'win_amd64', '--target', os.path.join(tree, 'Lib', 'site-packages'), *PACKAGES],
                       check=True)
        with tarfile.open(out + '.tmp', 'w:gz') as tar:
            tar.add(tree, '.')
        os.replace(out + '.tmp', out)
    return out, name


def job_files(perf: bool) -> list[str]:
    listed = subprocess.run(['git', '-C', ROOT, 'ls-files', '-z', '-co', '--exclude-standard', '--', *SOURCES],
                            check=True, capture_output=True).stdout.decode('utf-8').split('\0')
    built = BUILT + (PERF_BUILT if perf else ())
    missing = [f for f in built if not os.path.isfile(os.path.join(ROOT, f))]
    if missing:
        raise SystemExit(f'remote_live: build first, missing: {missing}')
    return [f for f in listed if f and os.path.isfile(os.path.join(ROOT, f))] + list(built)


def with_plugins(args: list[str]) -> list[str]:
    """`drive.py run` tests the installed plugins unless told: place this build's (perfrun.py does so itself)."""
    if args[0].replace('\\', '/') != 'tests/autopilot/drive.py' or args[1:2] != ['run'] or \
            any('EDF6VehicleCrew.dll' in a for a in args):
        return args
    return [*args, '--place', f'{CREW}=Plugins/EDF6VehicleCrew.dll', '--place', f'{TURRET}=Plugins/EDF6AutoTurret.dll']


def upload(cfg: dict, args: list[str], anyway: bool, built: bool = True) -> str:
    job = time.strftime('%Y%m%d-%H%M%S-') + secrets.token_hex(2)
    os.makedirs(OUT, exist_ok=True)
    archive, spec = (os.path.join(OUT, job + ext) for ext in ('.tar.gz', '.json'))
    files = job_files('perfrun' in args[0]) if built else ['tools/remote_live_agent.py', 'pylib/gamedir.py']
    try:
        with open(spec, 'w', encoding='utf-8') as f:
            json.dump({'args': args, 'anyway': anyway,
                       'sha256': {f: digest(os.path.join(ROOT, f)) for f in files if f.startswith('build/')}}, f)
        with tarfile.open(archive, 'w:gz', compresslevel=6) as tar:
            for f in files:
                tar.add(os.path.join(ROOT, f), f)
            tar.add(spec, 'job.json')
        print(f'remote_live: job {job}, {os.path.getsize(archive) / 1e6:.0f} MB', flush=True)
        unpack(cfg, archive, f'{BASE}/jobs/{job}')
    finally:
        for f in (archive, spec):
            if os.path.exists(f):
                os.remove(f)
    return job


def agent(cfg: dict, job: str, *args: str) -> int:
    folder = f'.\\{BASE}\\jobs\\{job}'
    return ssh(cfg, ' '.join([f'.\\{BASE}\\{cfg["python"]}\\python.exe', f'{folder}\\tools\\remote_live_agent.py', *args]))


def fetch(cfg: dict, job: str) -> int:
    rc = agent(cfg, job, 'start', f'.\\{BASE}\\jobs\\{job}')
    if rc == 255:
        print(f'remote_live: connection lost, the test goes on there: python tools/remote_live.py fetch {job}')
        return rc
    local = os.path.join(OUT, job)
    os.makedirs(local, exist_ok=True)
    archive = os.path.join(local, 'results.tar.gz')
    got = subprocess.run(['scp', '-q', *options(cfg), f'{cfg["host"]}:{BASE}/jobs/{job}/results.tar.gz', archive])
    if got.returncode:
        print('remote_live: no results came back')
        return rc or 1
    with tarfile.open(archive) as tar:
        tar.extractall(local, filter='data')
    os.remove(archive)
    print(f'remote_live: exited {rc}; results in {local}')
    return rc


def run(names: list[str], args: list[str], anyway: bool) -> int:
    if not names:
        raise SystemExit('remote_live: no laptop yet: `kit`, then `connect NAME USER@ADDR`')
    for name in names:
        cfg = laptop(name)
        if ssh(cfg, 'cmd /c "exit 0"'):
            print(f'remote_live: {name} cannot be reached', flush=True)
            continue
        print(f'remote_live: on {name}', flush=True)
        job = upload(cfg, args, anyway)
        os.makedirs(os.path.join(OUT, job))
        with open(os.path.join(OUT, job, 'laptop.txt'), 'w', encoding='utf-8') as f:
            f.write(name)
        rc = fetch(cfg, job)
        if rc != REFUSED:
            return rc
    print('remote_live: no laptop is free', flush=True)
    return REFUSED


def rejoin(job: str) -> int:
    if not re.fullmatch(r'\d{8}-\d{6}-[0-9a-f]{4}', job) or not os.path.isdir(os.path.join(OUT, job)):
        raise SystemExit(f'remote_live: {job!r} is not a job of this worktree')
    with open(os.path.join(OUT, job, 'laptop.txt'), encoding='utf-8') as f:
        return fetch(laptop(f.read()), job)


def connect(name: str, target: str) -> int:
    user, _, host = target.rpartition('@')
    if not user or not host:
        raise SystemExit('remote_live: connect NAME USER@ADDR')
    archive, python = portable_python()
    cfg = {'user': user, 'host': host, 'python': python}
    if ssh(cfg, 'cmd /c "ver"'):
        raise SystemExit(f'remote_live: cannot log in to {host}')
    if ssh(cfg, f'cmd /c "if not exist {BASE}\\{python}\\python.exe exit 1"'):
        ssh(cfg, f'cmd /c "if exist {BASE}\\{python} rmdir /s /q {BASE}\\{python}"')    # an upload cut short
        unpack(cfg, archive, f'{BASE}/{python}')
    known = config() | {name: cfg}
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    with open(CONFIG, 'w', encoding='utf-8') as f:
        json.dump(known, f, ensure_ascii=False, indent=1)
    return check(cfg)


def check(cfg: dict) -> int:
    return agent(cfg, upload(cfg, ['check'], False, built=False), 'check')


def main(argv: list[str]) -> int:
    cmd, rest = (argv[0], argv[1:]) if argv else ('', [])
    if cmd == 'kit' and not rest:
        return kit()
    if cmd == 'connect' and len(rest) == 2:
        return connect(*rest)
    if cmd == 'check' and not rest:
        worst = 0
        for name, cfg in config().items():
            print(f'== {name}', flush=True)
            worst = check(cfg) or worst
        return worst
    if cmd == 'fetch' and len(rest) == 1:
        return rejoin(rest[0])
    if cmd == 'run':
        names, anyway = list(config()), False
        while rest[:1] == ['--anyway'] or (rest[:1] == ['--on'] and len(rest) > 1):
            if rest[0] == '--on':
                names, rest = [rest[1]], rest[2:]
            else:
                anyway, rest = True, rest[1:]
        if rest and os.path.isfile(os.path.join(ROOT, rest[0])):
            return run(names, with_plugins(rest), anyway)
    print(__doc__)
    return 0 if cmd in ('-h', '--help') else 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
