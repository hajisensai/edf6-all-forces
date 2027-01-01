"""The installer's own window (tools/installer_ui.py, pywebview in a native window) and its anonymous feedback
(tools/testhub.py feedback_request / send_feedback, the site's POST /api/exe-feedback), offline: no window is shown,
nothing is sent, no game folder is touched.

- the machine id: a salted SHA-256 of MachineGuid, the GUID itself never in it; EDF_STAMP kept equal to pylib's;
- feedback_request: no Authorization / Origin, the id in X-EDF6-Machine, the multipart fields the worker reads, the
  site's limits (five files, 25 MiB) refused before sending; check_screenshots' count / kind / size;
- state / pull print a report's source, machine id and client line, the player's text cleaned of control characters;
- the WebView2 check (registry injected), the page inlined into one string, the menu items' child command;
- Task / Api: a child's output streamed (a progress line's carriage return kept), answers echoed (a password as
  stars), end of input, one task at a time, the window's close refused while it runs, EDF6_DIR for a picked folder;
- Api feedback: what prepare shows, how send routes (tester account or anonymous);
- installer.run: --console / --ui-child / a mode / a piped stdin never open the window;
- build_release: pywebview / pythonnet / clr_loader required, and build_exe passes their hidden imports, collected
  data and DLLs, the page files and installer_ui itself to PyInstaller.

  python tests/test_installer_ui.py
"""
from __future__ import annotations

import contextlib
import hashlib
import http.server
import io
import json
import os
import random
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
for _d in ('pylib', 'tools'):
    if str(ROOT / _d) not in sys.path:
        sys.path.insert(0, str(ROOT / _d))

import build_release  # noqa: E402
import gamedir  # noqa: E402
import installer  # noqa: E402
import installer_ui  # noqa: E402
import installer_update  # noqa: E402
import release_index  # noqa: E402
import testhub  # noqa: E402

GUID = '3F2504E0-4F89-11D3-9A0C-0305E82C3301'
MACHINE = testhub.machine_hash(GUID)


def zip_bytes(files: dict[str, bytes]) -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as z:
        for name, data in files.items():
            z.writestr(name, data)
    return buf.getvalue()


def multipart_parts(req: urllib.request.Request) -> dict[str, list[tuple[str | None, bytes]]]:
    """The request's multipart body as {field: [(filename, data)]}."""
    ctype = req.get_header('Content-type')
    boundary = ctype.split('boundary=')[1].encode()
    out: dict[str, list[tuple[str | None, bytes]]] = {}
    for part in req.data.split(b'--' + boundary)[1:]:
        if part.startswith(b'--'):
            break
        head, _, body = part.lstrip(b'\r\n').partition(b'\r\n\r\n')
        disp = head.decode('utf-8').split('\r\n')[0]
        name = disp.split('name="')[1].split('"')[0]
        fname = disp.split('filename="')[1].split('"')[0] if 'filename="' in disp else None
        out.setdefault(name, []).append((fname, body[:-2] if body.endswith(b'\r\n') else body))
    return out


def stored_zip(files: dict[str, bytes]) -> bytes:
    """A release ZIP as tools/build_release.py writes it: stored members, the file index last."""
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder, 'release.zip')
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_STORED) as z:
            for name, data in files.items():
                z.writestr(name, data)
        release_index.append(path)
        return path.read_bytes()


class Reply(io.BytesIO):
    def __init__(self, body: bytes, status: int = 200, headers: dict | None = None):
        super().__init__(body)
        self.status, self.headers = status, headers or {}


class Feed:
    """The public update feed: a manifest per channel, every published ZIP served as byte ranges (CF or GitHub)."""

    def __init__(self):
        self.zips: dict[str, bytes] = {}
        self.manifest: dict = {}
        self.fetched = 0
        self.ranges: list[tuple[str, int, int]] = []
        self.tamper = None  # (source, body) -> body

    def publish(self, version: str, files: dict[str, bytes], channel: str = 'stable', span: int | None = None):
        payload = stored_zip(files)
        self.zips[version] = payload
        span = span or len(payload)
        slot = 'installer-debug' if channel == 'debug' else 'installer'
        with tempfile.TemporaryDirectory() as folder:
            Path(folder, 'z.zip').write_bytes(payload)
            index = release_index.locate(Path(folder, 'z.zip'))
        self.manifest = {'slot': slot, 'version': version, 'index': index, 'files': [{
            'name': f'EDF6VehicleCrew-{version}.zip', 'url': f'/share/{slot}/{version}/0/file',
            'size_bytes': len(payload), 'sha256': hashlib.sha256(payload).hexdigest(),
            'parts': [{'name': f'part-{n:03d}', 'offset': at, 'length': len(payload[at:at + span]),
                       'sha256': hashlib.sha256(payload[at:at + span]).hexdigest()}
                      for n, at in enumerate(range(0, len(payload), span))]},
            {'name': 'EDF6AllForces-Setup.exe'}]}
        return installer_update._release(self.manifest, channel)

    def get(self, path, timeout, *, byte_range=None):
        if path.endswith('manifest.json'):
            return Reply(json.dumps(self.manifest).encode())
        cf = re.fullmatch(r'/share/installer(?:-debug)?/([^/]+)/0/file', path)
        github = re.fullmatch(re.escape(installer_update.GITHUB) + r'/download/[^/]+/EDF6VehicleCrew-(.+)\.zip', path)
        match = cf or github
        if not match or not byte_range:
            raise OSError(f'no such feed path {path}')
        data = self.zips[match[1]]
        lo, hi = map(int, byte_range.removeprefix('bytes=').split('-'))
        body = data[lo:hi + 1]
        source = 'cf' if cf else 'github'
        if self.tamper:
            body = self.tamper(source, body)
        self.fetched += len(body)
        self.ranges.append((source, lo, hi))
        return Reply(body, 206, {'Content-Range': f'bytes {lo}-{hi}/{len(data)}'})


class PublicInstallerUpdateTests(unittest.TestCase):
    old_build = 'EDF6VehicleCrew-2.9.8'

    def setUp(self):
        self.files = {installer_update.INSTALLER: b'MZ verified installer', 'README.txt': b'notes',
                      'models/fighter/body.obj': b'new hull', 'models/fighter/paint.png': b'new colour',
                      # Fixed seed: random bytes sometimes hold no CDC cut in 3 MiB and become one chunk.
                      'models/big.bin': random.Random(1).randbytes(3 << 20)}
        big = self.files['models/big.bin']
        self.assertGreater(len(release_index.chunk_lengths(io.BytesIO(big), len(big))), 1)
        self.feed = Feed()
        self.release = self.feed.publish('2.10.0', self.files)
        self.manifest = self.feed.manifest
        self.real_get = installer_update._get
        self.enterContext(patch.object(installer_update, '_get', side_effect=self.feed.get))

    def offer(self, current):
        return installer_update.newest(current)

    def test_managed_setup_handoff_and_legacy_desktop(self):
        old, new = b'MZ-old-setup', b'MZ-verified-setup'
        digest = lambda b: hashlib.sha256(b).hexdigest()
        url = '/share/installer/2.10.0/1/file'
        row = {'name': installer_update.SETUP, 'size_bytes': len(new), 'sha256': digest(new), 'url': url}
        self.manifest['files'][1] = row
        with tempfile.TemporaryDirectory() as folder, patch.object(installer_update, '_desktop', return_value=Path(folder)):
            exe = Path(folder) / installer_update.SETUP
            exe.write_bytes(old)
            env = {'EDF6_SETUP_MANAGED': '1'}
            with patch.object(installer_update, '_get') as get:
                self.assertFalse(installer_update.refresh_setup(self.release, self.manifest, env))
                get.assert_not_called()
            with patch.object(installer_update, 'LEGACY_SETUP_HASHES', {digest(old)}), patch.object(
                    installer_update, '_get', side_effect=[io.BytesIO(json.dumps(self.manifest).encode()), io.BytesIO(new)]) as get:
                self.assertIsNone(installer_update.newest(self.release.build, managed_env=env))
                self.assertEqual(get.call_args.args[0], '/download/installer.exe')
            self.assertEqual(exe.read_bytes(), new)
            env.update(EDF6_SETUP_PATH=str(exe), EDF6_SETUP_HASH=digest(old))
            exe.write_bytes(old)
            with patch.object(installer_update, '_get', return_value=io.BytesIO(b'MZ-wrong')):
                with self.assertRaises(ValueError):
                    installer_update.refresh_setup(self.release, self.manifest, env)
            self.assertEqual(exe.read_bytes(), old)
            with patch.object(installer_update, '_get', return_value=io.BytesIO(new)):
                self.assertTrue(installer_update.refresh_setup(self.release, self.manifest, env))
                self.assertFalse(installer_update.refresh_setup(self.release, self.manifest, env))
            self.assertEqual(exe.read_bytes(), new)
            self.assertEqual(list(Path(folder).iterdir()), [exe])

    def test_setup_ignores_wrong_target_and_changed_file(self):
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / installer_update.SETUP
            exe.write_bytes(b'MZ-original')
            digest = hashlib.sha256(b'MZ-original').hexdigest()
            env = dict(EDF6_SETUP_MANAGED='1', EDF6_SETUP_PATH=str(exe), EDF6_SETUP_HASH=digest)
            blob = b'MZ-new'
            row = {'name': installer_update.SETUP, 'url': '/share/installer/2.10.0/1/file',
                   'size_bytes': len(blob), 'sha256': hashlib.sha256(blob).hexdigest()}
            self.manifest['files'][1] = row
            for bad in ({'url': 'https://invalid.example/other'}, {'size_bytes': -1}, {'name': 'other.exe'}, {'sha256': 'bad'}):
                self.manifest['files'][1] = {**row, **bad}
                self.assertFalse(installer_update.refresh_setup(self.release, self.manifest, env))
            self.manifest['files'][1] = row
            def changed(*args):
                exe.write_bytes(b'MZ-different')
                return io.BytesIO(blob)
            with patch.object(installer_update, '_get', side_effect=changed):
                self.assertFalse(installer_update.refresh_setup(self.release, self.manifest, env))
            self.assertEqual(exe.read_bytes(), b'MZ-different')

    def test_index_name_matches_the_publisher(self):
        self.assertEqual(installer_update.INDEX, release_index.INDEX_NAME)

    def test_only_newer_stable_version_exact_public_path(self):
        self.assertEqual(self.offer('EDF6VehicleCrew-2.9.8'), self.release)
        self.assertEqual(self.offer('EDF6VehicleCrew-2.9.8-build.abcdef0'), self.release)
        for current in ('EDF6VehicleCrew-2.10.0', 'EDF6VehicleCrew-2.10.0-build.abcdef0', 'EDF6VehicleCrew-3.0.0', ''):
            self.assertIsNone(self.offer(current))
        index = self.manifest.pop('index')
        self.assertIsNone(self.offer('EDF6VehicleCrew-2.9.8'))
        self.manifest['index'] = {**index, 'offset': self.release.size}
        self.assertIsNone(self.offer('EDF6VehicleCrew-2.9.8'))
        self.manifest['index'] = index
        self.manifest['files'][0]['url'] = '/share/main/2.10.0/0/file'
        self.assertIsNone(self.offer('EDF6VehicleCrew-2.9.8'))

    def test_offline_window(self):
        api = installer_ui.Api('EDF6VehicleCrew-2.9.8')
        with patch.object(sys, 'frozen', True, create=True), patch.object(installer_update, '_get', side_effect=OSError('offline')):
            self.assertEqual(api.installer_update_check(), {'available': False})
            self.assertTrue(api._on_closing())

    def test_split_package_install_gets_no_update_offer(self):
        api = installer_ui.Api(self.old_build)
        with tempfile.TemporaryDirectory() as folder:
            app = Path(folder, '全军出击')
            app.mkdir()
            (app / 'models-required.json').write_text('{"models_version":"local-456"}', encoding='utf-8')
            with patch.object(sys, 'frozen', True, create=True), patch.object(sys, 'executable', str(app / installer_update.INSTALLER)), \
                    patch.object(installer_update, '_get', side_effect=AssertionError('split install fetched a feed')):
                self.assertEqual(api.installer_update_check(), {'available': False})

    def test_download_then_launch_new_frozen_process(self):
        import edf41src
        api = installer_ui.Api(self.old_build, {})
        with tempfile.TemporaryDirectory() as folder:
            original = Path(folder, installer_update.INSTALLER)
            original.write_bytes(b'old installer')
            old_model = Path(folder, 'models', 'fighter')
            old_model.mkdir(parents=True)
            (old_model / 'body.obj').write_bytes(b'old hull')
            (old_model / 'old-texture.png').write_bytes(b'old texture')
            edf41 = Path(folder, 'edf41')
            edf41.mkdir()
            (edf41 / edf41src.MANIFEST).write_text('{}', encoding='utf-8')
            with patch.object(sys, 'frozen', True, create=True), patch.object(sys, 'executable', str(original)), \
                    patch.object(installer_ui.subprocess, 'CREATE_NEW_CONSOLE', 16, create=True), \
                    patch.object(installer_ui.subprocess, 'Popen') as launch:
                self.assertEqual(api.installer_update_check()['build'], self.release.build)
                exe = Path(api.installer_update_download()['path'])
                for name, data in self.files.items():
                    self.assertEqual((exe.parent / name).read_bytes(), data)
                self.assertFalse((exe.parent / 'models/fighter/old-texture.png').exists())
                self.assertEqual((old_model / 'body.obj').read_bytes(), b'old hull')
                self.assertEqual(original.read_bytes(), b'old installer')
                self.assertTrue(exe.parent.parent.samefile(original.parent))
                self.assertTrue(installer_update.root_of(exe.parent).samefile(original.parent))
                self.assertTrue(installer_update.installed(self.old_build, original.parent).samefile(exe))
                self.assertIsNone(installer_update.installed(self.release.build, exe.parent))
                self.assertEqual(launch.call_args.args[0][0], str(exe))
                self.assertEqual(launch.call_args.kwargs['env']['PYINSTALLER_RESET_ENVIRONMENT'], '1')
                with patch.object(sys, 'executable', str(exe)):
                    self.assertTrue(Path(edf41src.beside_installer()).samefile(edf41))
                self.assertIn('error', api.installer_update_download())

    def test_startup_scans_debug_update_by_numeric_version(self):
        release = self.feed.publish('0.9.0-build.596296b', self.files, channel='debug')
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            exe = installer_update.download(release, root)
            older = 'EDF6VehicleCrew-0.8.9'
            self.assertIsNone(installer_update.installed(older, root))
            installer_update.activate(exe)
            self.assertEqual(installer_update.installed(older, root), exe)
            self.assertIsNone(installer_update.installed(release.build, exe.parent))
            self.assertIsNone(installer_update.installed('EDF6VehicleCrew-0.9.0-build.aaaaaaa', root))

    def test_launch_error_does_not_activate_download(self):
        api = installer_ui.Api(self.old_build, {})
        with tempfile.TemporaryDirectory() as folder:
            original = Path(folder, installer_update.INSTALLER)
            original.write_bytes(b'old installer')
            with patch.object(sys, 'frozen', True, create=True), patch.object(sys, 'executable', str(original)), \
                    patch.object(installer_ui, '_launch_update', side_effect=OSError('cannot start')) as launch:
                self.assertTrue(api.installer_update_check()['available'])
                self.assertIn('error', api.installer_update_download())
                self.assertIsNone(installer_update.installed(self.old_build, original.parent))
                self.assertEqual(original.read_bytes(), b'old installer')
                self.assertFalse(launch.call_args.args[0].parent.exists())
                self.assertTrue(api._on_closing())

    def test_original_gui_opens_accepted_release_offline(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            old_exe = root / installer_update.INSTALLER
            old_exe.write_bytes(b'MZ original')
            exe = installer_update.download(self.release, root)
            self.assertIsNone(installer_update.installed(self.old_build, root))
            installer_update.activate(exe)
            with patch.object(sys, 'frozen', True, create=True), patch.object(sys, 'executable', str(old_exe)), \
                    patch.object(installer_ui, '_launch_update') as launch, \
                    patch.object(installer_update, '_get', side_effect=AssertionError('offline relaunch fetched a release')), \
                    patch.object(installer_ui, 'webview2_version', side_effect=AssertionError('old window was opened')):
                self.assertEqual(installer_ui.run_window([], self.old_build), 0)
                self.assertTrue(launch.call_args.args[0].samefile(exe))

    def test_second_update_downloads_only_changed_files_and_drops_the_first(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            first = installer_update.download(self.release, root)
            self.assertGreater(self.feed.fetched, len(self.files['models/big.bin']))
            installer_update.activate(first)
            files = {**self.files, installer_update.INSTALLER: b'MZ next installer', 'models/fighter/body.obj': b'replacement'}
            del files['models/fighter/paint.png']
            release = self.feed.publish('2.11.0', files)
            self.feed.fetched = 0
            second = installer_update.download(release, first.parent)
            # The unchanged 3 MiB file comes from the first version (linked, not downloaded); only the index and the
            # two changed files cross the network.
            self.assertLess(self.feed.fetched, 64 << 10)
            self.assertTrue((second.parent / 'models/big.bin').samefile(first.parent / 'models/big.bin'))
            self.assertEqual(first.parent.parent, second.parent.parent)
            self.assertFalse((second.parent / 'models/fighter/paint.png').exists())
            self.assertEqual((second.parent / 'models/fighter/body.obj').read_bytes(), b'replacement')
            self.assertEqual(installer_update.installed(self.old_build, root), first)
            installer_update.activate(second)
            self.assertEqual(installer_update.installed(self.old_build, root), second)
            self.assertFalse(first.parent.exists())
            self.assertEqual((second.parent / 'models/big.bin').read_bytes(), self.files['models/big.bin'])
            self.assertEqual([p.name for p in (root / '.edf6-downloads').iterdir()], ['lock'])
            second.write_bytes(b'invalidated after extraction')
            self.assertIsNone(installer_update.installed(self.old_build, root))

    def test_changed_local_bytes_are_downloaded_not_reused(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            first = installer_update.download(self.release, root)
            installer_update.activate(first)
            big = first.parent / 'models/big.bin'
            big.write_bytes(b'x' + self.files['models/big.bin'][1:])
            release = self.feed.publish('2.11.0', {**self.files, installer_update.INSTALLER: b'MZ next'})
            self.feed.fetched = 0
            second = installer_update.download(release, root)
            self.assertEqual((second.parent / 'models/big.bin').read_bytes(), self.files['models/big.bin'])
            self.assertFalse((second.parent / 'models/big.bin').samefile(big))
            self.assertGreater(self.feed.fetched, 0)
            self.assertLess(self.feed.fetched, len(self.files['models/big.bin']))  # only the edited chunk

    def test_unsafe_zip_entries_leave_original_package_intact(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder, 'original')
            root.mkdir()
            for name in ('../outside.txt', 'models/../../outside.txt', r'models\..\..\outside.txt', 'README.txt:meta',
                         'models/NUL', 'readme.TXT', '.edf6-index.json/x'):
                with self.subTest(name=name):
                    release = self.feed.publish('2.10.0', {**self.files, name: b'untrusted'})
                    with self.assertRaises(ValueError):
                        installer_update.download(release, root)
                    self.assertFalse(Path(folder, 'outside.txt').exists())
                    self.assertIsNone(installer_update.installed(self.old_build, root))

    def test_failed_transfers_leave_existing_files_intact(self):
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder, self.release.build + '.exe')
            target.write_bytes(b'previous')
            for tamper in (lambda s, b: b[:-1], lambda s, b: b + b'.', lambda s, b: bytes(len(b))):
                with self.subTest(tamper=tamper):
                    self.feed.tamper = tamper
                    with self.assertRaises(ValueError):
                        installer_update.download(self.release, Path(folder))
                    self.assertFalse([p for p in Path(folder).iterdir() if p.name.startswith(self.release.build + '.updated')])
                    self.assertIsNone(installer_update.installed(self.old_build, Path(folder)))
                    self.assertEqual(target.read_bytes(), b'previous')

    def test_github_manifest_fallback_and_launcher_managed_window(self):
        with patch.object(installer_update, '_get', side_effect=[OSError('CF unavailable'),
                          io.BytesIO(json.dumps(self.manifest).encode())]) as get:
            self.assertEqual(installer_update.newest(self.old_build), self.release)
            self.assertEqual(get.call_args.args[0], installer_update.GITHUB + installer_update.GITHUB_MANIFEST)
        # Launcher-managed windows skip startup handoff (Setup EXE already chose the active build)
        # while still allowing in-app update checks on both stable and debug channels.
        with patch.dict(os.environ, {'EDF6_SETUP_MANAGED': '1'}), patch.object(sys, 'frozen', True, create=True), \
                patch.object(installer_update, 'installed', side_effect=AssertionError('double handoff')), \
                patch.object(installer_ui, 'webview2_version', return_value=None), patch.object(installer_ui, 'refuse'):
            offer = installer_ui.Api(self.old_build).installer_update_check()
            self.assertEqual(offer, {'available': True, 'build': self.release.build, 'size': self.release.size, 'channel': 'stable'})
            self.assertIsNone(installer_ui.run_window([], self.old_build))

    def test_launcher_store_reuses_versions_and_prunes_unused_folders(self):
        with tempfile.TemporaryDirectory() as folder:
            store = Path(folder, 'Launcher')
            beside = Path(folder, 'elsewhere')
            beside.mkdir()
            first_release = self.feed.publish('0.9.0-build.aaaa111', self.files, channel='debug')
            first = installer_update.download(first_release, beside, launcher_root=store)
            installer_update.activate_launcher_store(store, first_release, first)
            self.assertTrue(installer_update.LAUNCHER_DIR.fullmatch(first.parent.name))
            active = json.loads((store / 'active-debug.json').read_text(encoding='utf-8'))
            self.assertIn(installer_update.INDEX, active['Files'])
            stale = store / ('0.9.0-build.0000000-' + 'f' * 32)
            stale.mkdir()
            (store / 'downloads' / 'old-hash').mkdir()
            # A failed check does not activate: the store still points at the first version.
            second_release = self.feed.publish('0.9.0-build.bbbb222', {**self.files, 'README.txt': b'v2'}, channel='debug')
            self.feed.tamper = lambda s, b: bytes(len(b))
            with self.assertRaises(ValueError):
                installer_update.download(second_release, first.parent, launcher_root=store)
            self.feed.tamper = None
            self.assertEqual(json.loads((store / 'active-debug.json').read_text(encoding='utf-8')), active)
            self.assertEqual(sorted(p.name for p in store.iterdir() if installer_update.LAUNCHER_DIR.fullmatch(p.name)),
                             sorted([first.parent.name, stale.name]))
            self.feed.fetched = 0
            second = installer_update.download(second_release, first.parent, launcher_root=store)
            self.assertLess(self.feed.fetched, 64 << 10)
            # The stable channel still points at the first version: it stays, everything else unused goes.
            (store / 'active.json').write_text(json.dumps({'Folder': first.parent.name}), encoding='utf-8')
            installer_update.activate_launcher_store(store, second_release, second)
            self.assertTrue(first.parent.is_dir())
            self.assertFalse(stale.exists())
            self.assertEqual([p.name for p in (store / 'downloads').iterdir()], ['lock'])
            (store / 'active.json').unlink()
            if os.name == 'nt':
                # A folder whose installer still runs keeps every file and is deleted on a later update.
                tool = first.parent / 'tool.exe'
                shutil.copyfile(Path(os.environ['WINDIR'], 'System32', 'PING.EXE'), tool)
                child = subprocess.Popen([str(tool), '-n', '30', '127.0.0.1'], stdout=subprocess.DEVNULL)
                try:
                    installer_update.activate_launcher_store(store, second_release, second)
                    self.assertEqual((first.parent / 'models/big.bin').read_bytes(), self.files['models/big.bin'])
                    self.assertIn(first.parent.name, (store / installer_update.LOG).read_text(encoding='utf-8'))
                finally:
                    child.kill()
                    child.wait()
            installer_update.activate_launcher_store(store, second_release, second)
            self.assertFalse(first.parent.exists())
            self.assertEqual((second.parent / 'models/big.bin').read_bytes(), self.files['models/big.bin'])

    def test_players_folder_is_copied_not_linked_and_its_staging_survives(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            payload = self.feed.zips['2.10.0']
            with tempfile.TemporaryDirectory() as unzip:
                Path(unzip, 'z.zip').write_bytes(payload)
                with zipfile.ZipFile(Path(unzip, 'z.zip')) as z:
                    z.extractall(root)  # the player unzipped the release here
            (root / 'staging').mkdir()
            (root / 'staging' / 'mine.txt').write_bytes(b'player data')
            release = self.feed.publish('2.11.0', {**self.files, installer_update.INSTALLER: b'MZ next'})
            self.feed.fetched = 0
            with patch.object(installer_update.os, 'link', side_effect=AssertionError('linked a player file')):
                exe = installer_update.download(release, root)
            self.assertLess(self.feed.fetched, 64 << 10)
            self.assertEqual((exe.parent / 'models/big.bin').read_bytes(), self.files['models/big.bin'])
            self.assertFalse((exe.parent / 'models/big.bin').samefile(root / 'models/big.bin'))
            installer_update.activate(exe)
            self.assertEqual((root / 'staging' / 'mine.txt').read_bytes(), b'player data')

    def test_copy_fallback_and_lock_held_elsewhere(self):
        with tempfile.TemporaryDirectory() as folder:
            store = Path(folder, 'Launcher')
            first_release = self.feed.publish('0.9.0-build.aaaa111', self.files, channel='debug')
            first = installer_update.download(first_release, Path(folder), launcher_root=store)
            installer_update.activate_launcher_store(store, first_release, first)
            second_release = self.feed.publish('0.9.0-build.bbbb222', {**self.files, 'README.txt': b'v2'}, channel='debug')
            # A volume without hard links: unchanged files are copied, still checked.
            with patch.object(installer_update.os, 'link', side_effect=OSError('no hard links')):
                second = installer_update.download(second_release, first.parent, launcher_root=store)
            self.assertEqual((second.parent / 'models/big.bin').read_bytes(), self.files['models/big.bin'])
            self.assertFalse((second.parent / 'models/big.bin').samefile(first.parent / 'models/big.bin'))
            # Another updater (here: another handle, as another process would) holds downloads/lock: this one neither
            # downloads nor cleans up, so the other's new, not yet active folder is safe.
            with (store / 'downloads' / 'lock').open('a+b') as other:
                installer_update._lock_cache(other)
                with self.assertRaisesRegex(ValueError, installer_update.tr('另一个安装器', 'Another installer')):
                    installer_update.download(second_release, first.parent, launcher_root=store)
                installer_update.activate_launcher_store(store, second_release, second)
                self.assertTrue(first.parent.is_dir())
            # An active file that cannot be read: no folder is known to be unused, so nothing is deleted.
            (store / 'active.json').write_text('{broken', encoding='utf-8')
            installer_update.activate_launcher_store(store, second_release, second)
            self.assertTrue(first.parent.is_dir())
            self.assertIn('unreadable', (store / installer_update.LOG).read_text(encoding='utf-8'))
            (store / 'active.json').unlink()
            installer_update.activate_launcher_store(store, second_release, second)
            self.assertFalse(first.parent.exists())

    def test_restart_rechecks_cached_chunks_and_retries_one_github_range(self):
        release = self.feed.publish('2.10.1', self.files)
        payload = self.feed.zips['2.10.1']
        calls = []
        online = False

        class Server(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                lo, hi = map(int, self.headers['Range'][6:].split('-'))
                body = payload[lo:hi + 1]
                if self.path == '/github/download/v2.10.1/EDF6VehicleCrew-2.10.1.zip':
                    calls.append(('github', lo))
                    self.send_response(206)
                    self.send_header('Content-Range', f'bytes {lo}-{hi}/{len(payload)}' if online else 'bytes 0-0/1')
                elif self.path == '/share/installer/2.10.1/0/file':
                    calls.append(('cf', lo))
                    if body.startswith(b'MZ'):
                        body = b'X' + body[1:]  # Cloudflare corrupts the installer chunk; GitHub has to serve it
                    self.send_response(206)
                    self.send_header('Content-Range', f'bytes {lo}-{hi}/{len(payload)}')
                else:
                    self.send_error(404)
                    return
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        with tempfile.TemporaryDirectory() as folder, http.server.ThreadingHTTPServer(('127.0.0.1', 0), Server) as srv, \
                contextlib.ExitStack() as stack:
            thread = threading.Thread(target=srv.serve_forever)
            thread.start()
            stack.callback(thread.join)
            stack.callback(srv.shutdown)
            site = f'http://127.0.0.1:{srv.server_port}'
            stack.enter_context(patch.multiple(installer_update, SITE=site, GITHUB=site + '/github', SPAN=1,
                                               _get=self.real_get))
            root = Path(folder)
            with self.assertRaises(ValueError):
                installer_update.download(release, root)
            cache = root / '.edf6-downloads' / 'chunks'
            kept = {p.name for p in cache.iterdir()}
            self.assertTrue(kept)
            # Verify contents again on restart, including one surviving chunk corrupted on disk.
            spoiled = sorted(kept)[0]
            (cache / spoiled).write_bytes(b'bad')
            calls.clear()
            online = True
            exe = installer_update.download(release, root)
            self.assertEqual(exe.read_bytes(), self.files[installer_update.INSTALLER])
            exe_offset = next(m['offset'] for m in json.loads((exe.parent / installer_update.INDEX).read_bytes())['members']
                              if m['name'] == installer_update.INSTALLER)
            self.assertIn(('cf', exe_offset), calls)
            self.assertIn(('github', exe_offset), calls)
            # Chunks verified by the failed run are not fetched again; only the spoiled one and the installer.
            self.assertEqual(len([c for c in calls if c[0] == 'cf']), 2)

    def test_large_release_uses_individual_github_part_assets(self):
        small = self.feed.publish('2.10.0', self.files, span=1 << 20)
        release = installer_update.Release(small.version, 2 << 30, small.sha256, small.parts, small.index)
        pieces = installer_update._pieces(release, (1 << 20) - 10, 30, github=True)
        base = installer_update.GITHUB + '/download/v2.10.0/EDF6VehicleCrew-2.10.0.zip'
        self.assertEqual(pieces, [(base + '.part-000', (1 << 20) - 10, 10, 1 << 20), (base + '.part-001', 0, 20, 1 << 20)])
        self.assertEqual(installer_update._pieces(release, 5, 30, github=False), [(release.url, 5, 30, 2 << 30)])


class MachineIdTests(unittest.TestCase):
    def test_hash_is_salted_sha256_of_the_normalized_guid(self) -> None:
        self.assertRegex(MACHINE, r'^[0-9a-f]{64}$')
        self.assertEqual(MACHINE, testhub.machine_hash('  ' + GUID.lower() + '\n'))
        want = hashlib.sha256((testhub.MACHINE_SALT + GUID.lower()).encode()).hexdigest()
        self.assertEqual(MACHINE, want)
        self.assertNotEqual(MACHINE, hashlib.sha256(GUID.lower().encode()).hexdigest(), 'unsalted')
        self.assertNotIn(GUID.lower().replace('-', ''), MACHINE)
        self.assertNotEqual(MACHINE, testhub.machine_hash('00000000-0000-0000-0000-000000000000'))

    def test_machine_id_reads_this_machine(self) -> None:
        if os.name != 'nt':
            self.skipTest('Windows only')
        mid = testhub.machine_id()
        self.assertRegex(mid, r'^[0-9a-f]{64}$')
        self.assertEqual(mid, testhub.machine_id())

    def test_edf_stamp_matches_pylib(self) -> None:
        self.assertEqual(testhub.EDF_STAMP, gamedir.EDF_STAMP)


class FeedbackRequestTests(unittest.TestCase):
    LOGS = ('logs-1.zip', zip_bytes({'versions.txt': b'v'}))

    def test_request_shape(self) -> None:
        req = testhub.feedback_request(MACHINE, 'edf6-1.2.3', 'installer x; Windows 10', '坏了\n第二行', self.LOGS,
                                       [('a"b\r\n.png', b'\x89PNG..'), ('dir/c.jpg', b'jpg')], site='https://hub.test')
        self.assertEqual(req.full_url, 'https://hub.test/api/exe-feedback')
        self.assertEqual(req.get_method(), 'POST')
        heads = {k.lower(): v for k, v in req.header_items()}
        self.assertNotIn('authorization', heads)
        self.assertNotIn('origin', heads)
        self.assertNotIn('cookie', heads)
        self.assertEqual(heads['x-edf6-machine'], MACHINE)
        self.assertEqual(heads['user-agent'], 'edf6-installer')
        parts = multipart_parts(req)
        self.assertEqual(parts['version'], [(None, b'edf6-1.2.3')])
        self.assertEqual(parts['client'], [(None, b'installer x; Windows 10')])
        self.assertEqual(parts['note'], [(None, '坏了\n第二行'.encode())])
        self.assertEqual(parts['logs'], [('logs-1.zip', self.LOGS[1])])
        self.assertEqual([n for n, _ in parts['file']], ['a_b__.png', 'c.jpg'])
        self.assertEqual(parts['file'][1][1], b'jpg')

    def test_refusals(self) -> None:
        bad = [
            dict(machine=GUID),                                  # the raw GUID never goes
            dict(machine=MACHINE.upper()),
            dict(machine=MACHINE[:-1]),
            dict(version=''),
            dict(logs=('logs.zip', b'not a zip')),
            dict(shots=[(f'{i}.png', b'x') for i in range(testhub.FEEDBACK_FILES)]),
            dict(note='x' * (testhub.FEEDBACK_UPLOAD + 1)),
        ]
        for kw in bad:
            args = dict(machine=MACHINE, version='v', client='c', note='n', logs=self.LOGS, shots=[])
            args.update(kw)
            with self.subTest(kw=list(kw)), self.assertRaises(testhub.HubError):
                testhub.feedback_request(**args)
        ok = testhub.feedback_request(MACHINE, 'v', 'c', 'n', self.LOGS,
                                      [(f'{i}.png', b'x') for i in range(testhub.FEEDBACK_FILES - 1)])
        self.assertEqual(len(multipart_parts(ok)['file']), testhub.FEEDBACK_FILES - 1)

    def test_limits_match_the_worker(self) -> None:
        js = (ROOT / 'testhub' / 'src' / 'worker.js').read_text(encoding='utf-8')
        self.assertIn('/api/exe-feedback', js)
        self.assertIn('const PUBLIC_UPLOAD = 25 * 1024 * 1024;', js)
        self.assertEqual(testhub.FEEDBACK_UPLOAD, 25 * 1024 * 1024)
        self.assertIn(f'const PUBLIC_FILES = {testhub.FEEDBACK_FILES};', js)
        self.assertIn('x-edf6-machine', js.lower())
        self.assertLess(testhub.FEEDBACK_LOGS + testhub.FEEDBACK_SHOTS, testhub.FEEDBACK_UPLOAD)

    def test_check_screenshots(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            paths = []
            for i in range(testhub.FEEDBACK_FILES):
                p = os.path.join(d, f'{i}.PNG')
                with open(p, 'wb') as f:
                    f.write(b'x' * (i + 1))
                paths.append(p)
            self.assertEqual(testhub.check_screenshots(paths[:2]), [(paths[0], 1), (paths[1], 2)])
            with self.assertRaises(testhub.HubError):
                testhub.check_screenshots(paths)                       # five: the logs take one of the five files
            txt = os.path.join(d, 'notes.txt')
            open(txt, 'wb').close()
            with self.assertRaises(testhub.HubError):
                testhub.check_screenshots([txt])
            with self.assertRaises(testhub.HubError):
                testhub.check_screenshots([os.path.join(d, 'gone.png')])
            big = os.path.join(d, 'big.png')
            with open(big, 'wb') as f:
                f.truncate(testhub.FEEDBACK_SHOTS + 1)
            with self.assertRaises(testhub.HubError):
                testhub.check_screenshots([big])

    def test_send_feedback_routes(self) -> None:
        fb = testhub.Feedback(MACHINE, 'v1', 'sys line', 'logs.zip', self.LOGS[1], [('versions.txt', 1)])
        with patch.object(testhub, 'post_feedback', return_value=41) as post, \
                patch.object(testhub, 'post_report', side_effect=AssertionError('tester route')):
            self.assertEqual(testhub.send_feedback(fb, 'note', []), 41)
        req = post.call_args.args[0]
        self.assertEqual(req.get_header('X-edf6-machine'), MACHINE)
        hub = object()
        with patch.object(testhub, 'post_report', return_value=42) as rep, \
                patch.object(testhub, 'post_feedback', side_effect=AssertionError('anonymous route')):
            self.assertEqual(testhub.send_feedback(fb, 'note', [], hub, 7, 'fail'), 42)
        h, case, result, text, version, files = rep.call_args.args
        self.assertEqual((h, case, result, version), (hub, 7, 'fail', 'v1'))
        self.assertIn('note', text)
        self.assertIn('[sys line]', text)
        self.assertEqual(files, [('logs.zip', self.LOGS[1])])


class DeveloperViewTests(unittest.TestCase):
    def test_origin_and_state_show_machine_and_client_cleaned(self) -> None:
        r = {'id': 9, 'status': None, 'case_id': None, 'result': 'new', 'author': '@player', 'version': 'v9',
             'reply': '', 'note': 'n', 'files': [{'name': 'logs.zip'}], 'source': 'exe',
             'machine_id': MACHINE, 'client': 'Windows\x1b[31m 10\u202e\r\nfake line'}
        origin = testhub._origin(r)
        self.assertIn('source=exe', origin)
        self.assertIn(f'machine={MACHINE[:16]}', origin)
        self.assertNotIn(MACHINE, origin)
        for ch in ('\x1b', '\u202e', '\r', '\n'):
            self.assertNotIn(ch, origin)
        self.assertEqual(testhub._origin({'source': None}), '  source=-')
        with contextlib.redirect_stdout(io.StringIO()) as out:
            testhub._print_state({'builds': [], 'cases': [], 'reports': [r]})
        line = out.getvalue()
        self.assertEqual(line.count('\n'), 1, line)
        self.assertIn('by @player v9', line)
        self.assertIn('machine=', line)
        self.assertIn('client=', line)


class WorkshopMapTests(unittest.TestCase):
    @staticmethod
    def plan() -> dict:
        group = dict(side='npc', unit='AiArmySoldier_AF', pos=[20, 0, 0], at=6, count=5,
                     radius=10, speed=1, gap=6, repeat=2, route=[[30, 0, 20], [30, 0, 70]])
        enemy = dict(group, side='enemy', unit='giantant01', at=3, repeat=1, pos=[40, 0, 0])
        return dict(v=1, title='Local', site='M045', player=[0, 0, 0], waves=[group, enemy])

    def test_generated_timeline_and_independent_paths(self):
        import mission_editor as editor
        tree = {name: {'list': []} for name in ('routes', 'shapes', 'cameras', 'points')}
        original = editor.codec.encode6(dict(tree, version=1))
        script, data = editor.compile_plan(editor.gen.SITES[0], original, self.plan())
        self.assertEqual(script.count('CreateFriendSquad('), 2)
        self.assertEqual(script.count('CreateEnemyGroup('), 1)
        self.assertEqual(script.count('Wait(3.0);'), 2)
        self.assertLess(script.index('CreateEnemyGroup('), script.index('CreateFriendSquad('))
        self.assertIn('SetAiRoute("AF_1_W0")', script)
        self.assertIn('SetAiRoute("AF_0_W0")', script)
        decoded, _ = editor.codec.decode6(data)
        nodes = decoded['routes']['list'][0]['wps']
        self.assertEqual([n['links'] for n in nodes], [[1], [0, 2], [1], [4], [3, 5], [4]])

    def test_untrusted_plans_are_data_only(self):
        import mission_editor as editor
        for change in (dict(script='return'), dict(unit='../other'), dict(count=True),
                       dict(pos=[float('nan'), 0, 0]), dict(repeat=5000)):
            p = self.plan()
            p['waves'][0].update(change)
            with self.assertRaises(ValueError):
                editor.validate(p)

    def test_restore_interrupted_apply(self):
        import mission_editor as editor
        with tempfile.TemporaryDirectory() as folder:
            live, backup = editor._destinations(folder)
            live.mkdir(parents=True)
            (live / editor.gen.MARKER).touch()
            saved = dict.fromkeys(editor.FILES, b'original')
            for name, data in saved.items():
                (live / name).write_bytes(data)
            target = dict(saved, **{'MISSION.AC': b'new'})
            record = {'active': editor._hashes(saved),
                      'pending': {'previous': editor._snapshot(saved), 'target': editor._hashes(target), 'first': True}}
            editor.modfiles.save_json(str(backup), record)
            (live / 'MISSION.AC').write_bytes(b'new')
            (live / 'MISSION.JSON').write_bytes(b'external')
            with self.assertRaises(ValueError):
                editor.recover(folder)
            self.assertEqual((live / 'MISSION.JSON').read_bytes(), b'external')
            (live / 'MISSION.JSON').write_bytes(b'original')
            editor.recover(folder)
            self.assertEqual(editor._range(live), saved)
            self.assertFalse(backup.exists())


class WorkshopConfigTests(unittest.TestCase):
    def setUp(self):
        import launcher_config
        self.editor = launcher_config
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.game = temp.name
        self.plugins = Path(temp.name, 'Mods-AllForces', 'Plugins')
        self.plugins.mkdir(parents=True)
        self.ini = self.plugins / 'EDF6VehicleCrew.ini'
        self.ini.write_bytes(b'[VehicleCrew]\r\nDebug=1\r\n')

    def read(self):
        return self.editor.edit(self.game, 'VehicleCrew', {}, '')

    def save(self, before, changes):
        return self.editor.edit(self.game, 'VehicleCrew', changes, before['revision'])

    def test_preserves_legacy_bytes_sections_bom_and_inline_comments(self):
        other = Path(self.game, 'Mods', 'Plugins', self.ini.name)
        other.parent.mkdir(parents=True)
        other.write_bytes(b'vanilla')
        initial = (b'\xef\xbb\xbf; \x98\xfc\r\n[VEHICLECrew]\r\n dEbug = 1   ; detail\r\n'
                   b'SupportDisabled=HELI ; FIGHTER\r\nSupportPlatoonWeapons=rifle;rocket;sniper\r\n'
                   b'[Other]\r\nDebug=1')
        self.ini.write_bytes(initial)
        before = self.read()
        entries = {item['name']: item for item in before['items']}
        self.assertIn('2', entries['Debug']['choices'])
        self.assertEqual(entries['SupportDisabled']['value'], 'HELI ; FIGHTER')
        self.assertEqual(entries['SupportPlatoonWeapons']['value'], 'rifle;rocket;sniper')
        self.save(before, {'Debug': '2', 'SupportDisabled': 'SQUAD', 'SupportAircraftCount_FIGHTER': '4'})
        expected = initial.replace(b'1   ; detail', b'2   ; detail').replace(b'HELI ; FIGHTER', b'SQUAD')
        self.assertEqual(self.ini.read_bytes(), expected.replace(b'[Other]', b'SupportAircraftCount_FIGHTER=4\r\n[Other]'))
        self.assertEqual(Path(str(self.ini) + '.bak').read_bytes(), initial)
        self.assertEqual(other.read_bytes(), b'vanilla')

    def test_validates_before_write_and_rejects_external_changes(self):
        old = self.read()
        raw = self.ini.read_bytes()
        for key, value in [('Debug', '3'), ('SupportPtStart', '1\nDebug=2'), ('FrameRateCap', '2'),
                           ('ViewDistance', '50'), ('TestRangeContent', '96'), ('SupportPtScale', 'nan'),
                           ('SupportAircraftCount_HELI', '0x5'), ('SupportAircraftCount_HELI', '9'),
                           ('SupportCrewColour', 'ABC'), ('SupportPreset_SQUAD', 'rifle*13'),
                           ('SupportVehicle_FIGHTER', 'invalid'), ('Unknown', '1')]:
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                self.save(old, {'CommanderMode': '1', key: value})
            self.assertEqual(self.ini.read_bytes(), raw)
        self.assertFalse(Path(str(self.ini) + '.bak').exists())
        self.ini.write_bytes(raw + b'; changed externally\n')
        with self.assertRaises(ValueError):
            self.save(old, {'Debug': '0'})
        self.assertEqual(self.ini.read_bytes(), raw + b'; changed externally\n')

    def test_dynamic_rows_alias_and_utf16(self):
        self.ini.write_bytes('[VehicleCrew]\r\nSazabiSwitchKey=0x30\r\nSupportPreset_SQUAD=rifle;sniper'.encode('utf-16'))
        before = self.read()
        alias = next(k.name for k in self.editor.ck.KEYS if k.old == 'SazabiSwitchKey')
        items = {k['name']: k for k in before['items']}
        self.assertEqual(items[alias]['value'], '0x30')
        self.assertEqual(items['SupportPreset_SQUAD']['value'], 'rifle;sniper')
        result = self.save(before, {'SupportPreset_SQUAD': 'rifle*4', 'SupportCrewColour_FIGHTER': 'ff9900:X'})
        changed = {k['name']: k['value'] for k in result['items']}
        self.assertEqual(changed['SupportCrewColour_FIGHTER'].upper(), 'FF9900')
        self.assertNotIn(';sniper', self.ini.read_bytes().decode('utf-16'))
        self.assertNotEqual(result['revision'], before['revision'])

    def test_frozen_turret_schema_and_defaults(self):
        shipped = Path(self.game, 'plugin', 'EDF6AutoTurret.ini')
        shipped.parent.mkdir()
        shipped.write_text('[AutoTurret]\nDebug=0\nTrackRange=0.75\n', encoding='utf-8')
        ini = self.plugins / shipped.name
        ini.write_bytes(b'[AutoTurret]\nDebug=1\n')
        with patch.object(sys, '_MEIPASS', self.game, create=True):
            current = self.editor.edit(self.game, 'AutoTurret', {}, '')
            self.assertEqual([e['value'] for e in current['items']], ['1', '0.75'])
            with self.assertRaises(ValueError):
                self.editor.edit(self.game, 'AutoTurret', {'Debug': '2'}, current['revision'])
            self.editor.edit(self.game, 'AutoTurret', {'TrackRange': '0.5'}, current['revision'])
        self.assertEqual(ini.read_bytes(), b'[AutoTurret]\nDebug=1\nTrackRange=0.5\n')


class WindowPieceTests(unittest.TestCase):
    def test_webview2_version(self) -> None:
        self.assertIsNone(installer_ui.webview2_version(lambda hive, path: None))
        self.assertIsNone(installer_ui.webview2_version(lambda hive, path: '0.0.0.0'))       # uninstalled leaves this
        self.assertIsNone(installer_ui.webview2_version(lambda hive, path: '86.0.621.99'))
        self.assertIsNone(installer_ui.webview2_version(lambda hive, path: 'garbage'))
        seen = []

        def read(hive: str, path: str) -> str | None:
            seen.append((hive, path))
            return '120.0.1.2' if hive == 'HKCU' and installer_ui.WEBVIEW2_CLIENTS[2] in path else None
        self.assertEqual(installer_ui.webview2_version(read), '120.0.1.2')
        self.assertTrue(any('WOW6432Node' in p for _, p in seen))
        self.assertEqual(installer_ui.webview2_version(lambda h, p: '86.0.622.0'), '86.0.622.0')

    def test_page_inlined(self) -> None:
        html = installer_ui.page_html()
        self.assertNotIn('/*STYLE*/', html)
        self.assertNotIn('/*SCRIPT*/', html)
        self.assertIn('Content-Security-Policy', html)
        self.assertIn('window.pywebview', html)
        self.assertIn('id="fb-retry"', html.partition('id="fb"')[0],
                      'recollection must also be available when the unapproved preview is hidden')
        self.assertNotIn('innerHTML', html, 'the page shows every text with textContent')
        self.assertNotRegex(html, r'(?i)<script[^>]+src=|<link[^>]+href=|https?://', 'nothing loaded from outside')
        with tempfile.TemporaryDirectory() as d:
            for name, text in zip(installer_ui.PAGE_FILES, ('<style>/*STYLE*/</style><script>/*SCRIPT*/</script>',
                                                             'b{}', 'x = "</script>"')):
                Path(d, name).write_text(text, encoding='utf-8')
            with self.assertRaises(ValueError):
                installer_ui.page_html(d)
            Path(d, 'app.js').write_text('x=1', encoding='utf-8')
            self.assertEqual(installer_ui.page_html(d), '<style>b{}</style><script>x=1</script>')
            Path(d, 'index.html').write_text('/*SCRIPT*/ /*SCRIPT*/ /*STYLE*/', encoding='utf-8')
            with self.assertRaises(ValueError):
                installer_ui.page_html(d)

    def test_page_dir_is_the_bundle(self) -> None:
        self.assertEqual(installer_ui.page_dir(), str(ROOT / 'tools' / 'installer_page'))
        with patch.object(sys, '_MEIPASS', 'X:/bundle', create=True):
            self.assertEqual(installer_ui.page_dir(), os.path.join('X:/bundle', installer_ui.PAGE_DIR))

    def test_child_command(self) -> None:
        cmd = installer_ui.child_command('install', 'en')
        self.assertEqual(cmd[0], sys.executable)
        self.assertEqual(os.path.normcase(cmd[1]), os.path.normcase(str(ROOT / 'tools' / 'installer.py')))
        self.assertEqual(cmd[2:], ['--ui-child', '--lang', 'en', 'install'])
        with patch.object(sys, 'frozen', True, create=True):
            self.assertEqual(installer_ui.child_command('check', 'zh'),
                             [sys.executable, '--ui-child', '--lang', 'zh', 'check'])
        with self.assertRaises(ValueError):
            installer_ui.child_command('loadout', 'zh')
        with self.assertRaises(ValueError):
            installer_ui.child_command('loadout-generate', 'zh')

    def test_modes_are_subset_of_console_menu(self) -> None:
        import re
        src = (ROOT / 'tools' / 'installer.py').read_text(encoding='utf-8')
        menu = re.search(r"if mode not in \(([^)]*)\):", src)
        self.assertTrue(menu, 'installer.main: its modes')
        console = set(re.findall(r"'([a-z]+)'", menu.group(1)))
        self.assertEqual(installer_ui.MODES, ('install', 'uninstall', 'check'))
        self.assertTrue(set(installer_ui.MODES).issubset(console))


CHILD = r'''
import os, sys
out = sys.stdout.buffer
out.write("开始 hello\n".encode()); out.flush()
out.write(b"progress 50%\r"); out.flush()
out.write(("dir=" + os.environ.get("EDF6_DIR", "-") + "\n").encode()); out.flush()
line = sys.stdin.buffer.readline().decode("utf-8")
out.write(("got:" + line).encode()); out.flush()
rest = sys.stdin.buffer.readline()
out.write(b"eof\n" if not rest else b"more\n"); out.flush()
sys.exit(3)
'''


class TaskTests(unittest.TestCase):
    def wait_for(self, task: installer_ui.Task, text: str) -> str:
        import time
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            got = task.output(0)['text']
            if text in got:
                return got
            time.sleep(0.02)
        self.fail(f'{text!r} not in {task.output(0)!r}')

    def test_task_streams_and_answers(self) -> None:
        task = installer_ui.Task('install', [sys.executable, '-c', CHILD], dict(os.environ))
        got = self.wait_for(task, 'dir=')
        self.assertIn('开始 hello\nprogress 50%\r', got)
        self.assertTrue(task.running)
        task.send('密码 x\ny', secret=True)
        self.wait_for(task, 'got:')
        task.end_input()
        self.assertEqual(task.wait(30), 3)
        out = task.output(0)
        self.assertEqual((out['running'], out['code'], out['mode']), (False, 3, 'install'))
        self.assertIn('*' * len('密码 x y') + '\n', out['text'])
        self.assertNotIn('密码 x y\n*', out['text'])
        self.assertIn('got:密码 x y\n', out['text'])       # the line break inside the answer did not split it
        self.assertTrue(out['text'].endswith('eof\n'))
        tail = task.output(out['next'])
        self.assertEqual(tail['text'], '')
        with self.assertRaises(testhub.HubError):
            task.send('late')

    def test_output_keeps_the_newest(self) -> None:
        task = installer_ui.Task('check', [sys.executable, '-c', 'pass'], dict(os.environ))
        task.wait(30)
        with patch.object(installer_ui, 'OUTPUT_KEEP', 10):
            for piece in ('aaaa', 'bbbb', 'cccc', 'dddd'):
                task._append(piece)
        out = task.output(0)
        self.assertEqual(out['text'], 'ccccdddd')
        self.assertEqual(out['next'], 4)
        self.assertEqual(task.output(3)['text'], 'dddd')


class ApiTests(unittest.TestCase):
    def test_task_flow_and_close(self) -> None:
        api = installer_ui.Api('build-x', env=dict(os.environ))
        self.assertTrue(api._on_closing())
        self.assertEqual(api.task_output()['running'], False)
        self.assertIn('error', api.task_input('x'))
        self.assertIn('error', api.start_task('format-disk'))
        with tempfile.TemporaryDirectory() as game:
            api._game = game
            with patch.object(installer_ui, 'child_command', return_value=[sys.executable, '-c', CHILD]) as cc:
                self.assertEqual(api.start_task('check'), {'mode': 'check', 'next': 0})
                cc.assert_called_once_with('check', installer_ui.lang())
                self.assertIn('error', api.start_task('install'))           # one at a time
            self.assertFalse(api._on_closing())                             # the window stays while it runs
            self.assertTrue(api.task_output(0)['close_blocked'])
            import time
            deadline = time.monotonic() + 30
            while 'dir=' not in api.task_output(0)['text'] and time.monotonic() < deadline:
                time.sleep(0.02)
            self.assertIn(f'dir={game}\n', api.task_output(0)['text'])
            self.assertEqual(api.task_input('hi'), {'ok': True})
            self.assertEqual(api.task_end_input(), {'ok': True})
            api._task.wait(30)
        out = api.task_output(0)
        self.assertEqual((out['running'], out['code']), (False, 3))
        self.assertTrue(api._on_closing())

    def test_optimization_only_on_explicit_toggle(self):
        with tempfile.TemporaryDirectory() as game:
            api = installer_ui.Api()
            api._game = game
            start = threading.Event()
            finish = threading.Event()

            def optimize(folder, enabled, idle, progress):
                progress(1, 3, 'Root.cpk', False)
                start.set()
                finish.wait(5)

            with patch.object(installer_ui.compact_cpk, 'optimize', side_effect=optimize) as run, \
                    patch.object(installer_ui.allforces_launch, 'is_installed', return_value=True):
                api.info()
                run.assert_not_called()
                self.assertIn('error', api.optimize_archives(True, game + '-other'))
                run.assert_not_called()
                try:
                    self.assertEqual(api.optimize_archives(True, game), {'state': 'packing'})
                    self.assertTrue(start.wait(2))
                    self.assertIn('Root.cpk', api.launch_status()['progress'])
                    self.assertFalse(api._on_closing())
                    self.assertIn('error', api.optimize_archives(False, game))
                    self.assertIn('error', api.start_task('install'))
                    run.assert_called_once()
                finally:
                    finish.set()
                for _ in range(100):
                    if api.launch_status()['state'] == 'idle':
                        break
                    time.sleep(0.01)
                self.assertTrue(api._on_closing())
                self.assertFalse(api.launch_status()['error'])

    def test_exposed_names(self) -> None:
        public = {n for n in dir(installer_ui.Api) if not n.startswith('_')}
        self.assertEqual(public, {'info', 'set_language', 'workshop', 'pick_game', 'start_task', 'task_output', 'task_input',
                                  'task_end_input', 'task_cancel', 'feedback_prepare', 'feedback_add_screenshots',
                              'feedback_check_screenshots', 'feedback_show_logs', 'feedback_send', 'account_login',
                              'installer_update_check', 'installer_update_download', 'dismiss_crash',
                              'launch_allforces', 'launch_status', 'optimize_archives',
                              'window_minimize', 'window_toggle_maximize', 'window_close'})
        api = installer_ui.Api(env={})
        self.assertFalse([n for n in vars(api) if not n.startswith('_')], 'state stays out of the page')

    def test_compress_screenshots_shrinks_oversized_png(self) -> None:
        from PIL import Image
        with tempfile.TemporaryDirectory() as d:
            big = Path(d) / 'lossless4k.png'
            out_dir = Path(d) / 'out'
            # Generate a high-entropy PNG larger than a small budget to verify local compression
            raw = os.urandom(900 * 600 * 3)
            Image.frombytes('RGB', (900, 600), raw).save(big, format='PNG', compress_level=0)
            orig_size = big.stat().st_size
            self.assertGreater(orig_size, 512 << 10)
            with patch.object(testhub, 'FEEDBACK_SHOTS', 512 << 10):
                compressed = testhub.compress_screenshots([str(big)], str(out_dir))
            self.assertEqual(len(compressed), 1)
            dest, new_size = compressed[0]
            self.assertTrue(dest.endswith('.jpg'))
            self.assertLessEqual(new_size, 512 << 10)
            self.assertLess(new_size, orig_size)

    def test_sync_edf6_coop_downloads_verifies_and_skips_when_current(self) -> None:
        dll = b'MZ' + b'\x00' * 128 + b'EDF6Coop-test'
        digest = hashlib.sha256(dll).hexdigest()
        sha_body = f'{digest}  EDF6Coop.dll\n'.encode('utf-8')
        calls: list[str] = []

        def fake_fetch(url: str, timeout: int, max_bytes: int) -> bytes:
            calls.append(url)
            if url.endswith('.sha256'):
                return sha_body
            return dll

        with tempfile.TemporaryDirectory() as game:
            with patch.object(installer, '_coop_fetch', side_effect=fake_fetch):
                self.assertTrue(installer.sync_edf6_coop(game))
                dst = Path(game, 'Mods', 'Plugins', 'EDF6Coop.dll')
                self.assertEqual(dst.read_bytes(), dll)
                self.assertEqual(len(calls), 2)
                # Second call sees matching SHA-256 and skips downloading the DLL
                self.assertTrue(installer.sync_edf6_coop(game))
                self.assertEqual(len(calls), 3)
            # Offline / error returns False gracefully without raising
            with patch.object(installer, '_coop_fetch', side_effect=OSError('offline')):
                self.assertFalse(installer.sync_edf6_coop(game))
            # Corrupted DLL fails SHA-256 check and does not overwrite existing good DLL
            with patch.object(installer, '_coop_fetch', side_effect=[f'{"a"*64}  EDF6Coop.dll\n'.encode(), b'MZbad']):
                self.assertFalse(installer.sync_edf6_coop(game))
                self.assertEqual(dst.read_bytes(), dll)

    def test_allforces_ini_changed_during_mount(self) -> None:
        import allforces_launch as af
        for original in (None, b'original'):
            with self.subTest(original=original), tempfile.TemporaryDirectory() as game:
                ini = Path(game, 'ModLoader.ini')
                saved = ini.with_name(ini.name + '.before-allforces')
                saved.write_bytes(b'earlier')
                if original is not None:
                    ini.write_bytes(original)
                af.mount(game, for_game=True)
                state = json.loads(Path(game, af.STATE_FILE).read_bytes())
                self.assertEqual(state.get('ini_written_sha256'), hashlib.sha256(ini.read_bytes()).hexdigest())
                ini.write_bytes(b'edited')
                with contextlib.redirect_stdout(io.StringIO()) as out:
                    self.assertTrue(af.unmount(game))
                self.assertIn(str(ini), out.getvalue())
                self.assertFalse(af.is_mounted(game))
                self.assertEqual(ini.read_bytes(), b'edited')
                self.assertEqual(saved.read_bytes(), b'earlier')
                numbered = Path(str(saved) + '.1')
                if original is None:
                    self.assertFalse(numbered.exists())
                else:
                    self.assertEqual(numbered.read_bytes(), original)

    def test_allforces_ini_legacy_and_deleted(self) -> None:
        import allforces_launch as af
        with tempfile.TemporaryDirectory() as game:
            ini = Path(game, 'ModLoader.ini')
            ini.write_bytes(b'original')
            af.mount(game, for_game=True)
            ini.unlink()
            self.assertTrue(af.unmount(game))
            self.assertFalse(ini.exists())
            self.assertEqual(Path(str(ini) + '.before-allforces').read_bytes(), b'original')
            ini.write_bytes(b'legacy')
            af.mount(game, for_game=True)
            state = Path(game, af.STATE_FILE)
            data = json.loads(state.read_bytes())
            del data['ini_written_sha256']
            state.write_text(json.dumps(data), encoding='utf-8')
            ini.write_bytes(b'newer')
            self.assertTrue(af.unmount(game))
            self.assertEqual(ini.read_bytes(), b'legacy')

    def test_allforces_isolated_mount_launch_and_recovery(self) -> None:
        import allforces_launch
        with tempfile.TemporaryDirectory() as game:
            g = Path(game)
            # 1. Player has their own vanilla/other mod in Mods/ and a custom ModLoader.ini
            (g / 'Mods' / 'OtherMod').mkdir(parents=True)
            (g / 'Mods' / 'OtherMod' / 'custom.txt').write_text('vanilla-mod', encoding='utf-8')
            (g / 'ModLoader.ini').write_text('[ModLoader]\nLoadPlugins=False\nRedirect=False\n', encoding='utf-8')
            self.assertFalse(allforces_launch.is_installed(game))

            # 2. Isolated install mounts Mods/, writes All Forces, then unmounts into Mods-AllForces/
            with allforces_launch.mounted(game):
                (g / 'Mods' / 'Plugins').mkdir(parents=True, exist_ok=True)
                (g / 'Mods' / 'Plugins' / 'EDF6VehicleCrew.dll').write_bytes(b'MZaf')
                self.assertFalse((g / 'Mods' / 'OtherMod').exists())
            self.assertTrue(allforces_launch.is_installed(game))
            self.assertTrue((g / 'Mods-AllForces' / 'Plugins' / 'EDF6VehicleCrew.dll').is_file())
            self.assertEqual((g / 'Mods' / 'OtherMod' / 'custom.txt').read_text(encoding='utf-8'), 'vanilla-mod')

            # 3. launch_and_wait mounts All Forces + enables ModLoader.ini during gameplay, then restores both on exit
            states: list[str] = []
            checks = iter([False, True, True, False])

            def fake_running() -> bool:
                return next(checks, False)

            def fake_start() -> None:
                self.assertTrue((g / 'Mods' / 'Plugins' / 'EDF6VehicleCrew.dll').is_file())
                ini = (g / 'ModLoader.ini').read_text(encoding='utf-8')
                self.assertIn('LoadPlugins=True', ini)
                self.assertIn('Redirect=True', ini)

            # an installer whose plugins are another build: refused before anything is mounted or started
            with self.assertRaisesRegex(RuntimeError, 'EDF6VehicleCrew.dll'):
                allforces_launch.launch_and_wait(
                    game, on_state=states.append, start_fn=self.fail, running_fn=lambda: False,
                    shipped={'EDF6VehicleCrew.dll': b'MZnew'},
                )
            self.assertEqual(states, [])
            self.assertFalse(allforces_launch.is_mounted(game))

            allforces_launch.launch_and_wait(
                game, on_state=states.append, start_fn=fake_start, running_fn=fake_running,
                start_timeout=5.0, poll_interval=0.001, shipped={'EDF6VehicleCrew.dll': b'MZaf'},
            )
            self.assertEqual(states, ['mounting', 'starting', 'running', 'restoring'])
            self.assertEqual((g / 'Mods' / 'OtherMod' / 'custom.txt').read_text(encoding='utf-8'), 'vanilla-mod')
            self.assertIn('LoadPlugins=False', (g / 'ModLoader.ini').read_text(encoding='utf-8'))

            # A question that failed is no "it has exited": All Forces stays mounted until a clear answer.
            answers = iter([False, OSError(5, 'snapshot'), True, OSError(5, 'snapshot'), True, False])
            seen_mounted: list[bool] = []

            def failing_running() -> bool:
                seen_mounted.append(allforces_launch.is_mounted(game))
                answer = next(answers)
                if isinstance(answer, OSError):
                    raise answer
                return answer

            allforces_launch.launch_and_wait(
                game, start_fn=fake_start, running_fn=failing_running,
                start_timeout=5.0, poll_interval=0.001, shipped={'EDF6VehicleCrew.dll': b'MZaf'},
            )
            self.assertEqual(seen_mounted, [False, True, True, True, True, True])
            self.assertFalse(allforces_launch.is_mounted(game))

            # 4. Crash recovery: if process dies while mounted, recover() restores vanilla Mods & ModLoader.ini
            allforces_launch.mount(game, for_game=True)
            self.assertTrue(allforces_launch.is_mounted(game))
            with patch.object(allforces_launch, 'edf6_running', return_value=False):
                self.assertTrue(allforces_launch.recover(game))
            self.assertFalse(allforces_launch.is_mounted(game))
            self.assertEqual((g / 'Mods' / 'OtherMod' / 'custom.txt').read_text(encoding='utf-8'), 'vanilla-mod')
            self.assertIn('LoadPlugins=False', (g / 'ModLoader.ini').read_text(encoding='utf-8'))

    def test_launch_verifies_one_profile_as_a_whole(self) -> None:
        import allforces_launch
        with tempfile.TemporaryDirectory() as game:
            legacy = Path(game) / 'Mods' / 'Plugins'
            isolated = Path(game) / 'Mods-AllForces' / 'Plugins'
            legacy.mkdir(parents=True)
            shipped = {'EDF6VehicleCrew.dll': b'MZcrew', 'EDF6AutoTurret.dll': b'MZturret'}
            for name, data in shipped.items():
                (legacy / name).write_bytes(data)
            self.assertTrue(allforces_launch.is_installed(game))
            self.assertEqual(allforces_launch.stale_plugins(game, shipped), [])
            isolated.mkdir(parents=True)
            self.assertFalse(allforces_launch.is_installed(game))
            self.assertEqual(allforces_launch.stale_plugins(game, shipped), list(shipped))
            (isolated / 'EDF6VehicleCrew.dll').write_bytes(b'MZcrew')
            self.assertTrue(allforces_launch.is_installed(game))
            self.assertEqual(allforces_launch.stale_plugins(game, shipped), ['EDF6AutoTurret.dll'])
            with self.assertRaisesRegex(RuntimeError, 'EDF6AutoTurret.dll'):
                allforces_launch.launch_and_wait(game, start_fn=self.fail, running_fn=lambda: False, shipped=shipped)
            self.assertFalse(allforces_launch.is_mounted(game))

    def test_launch_refuses_an_install_of_another_build(self) -> None:
        """The launcher downloaded a new installer but nobody installed it: the window says so (af_stale) and its
        launch is refused, instead of mounting the old build as if it were this one (2026-12-10)."""
        import allforces_launch
        with tempfile.TemporaryDirectory() as game:
            g = Path(game)
            (g / 'Mods-AllForces' / 'Plugins').mkdir(parents=True)
            (g / 'Mods-AllForces' / 'Plugins' / 'EDF6VehicleCrew.dll').write_bytes(b'MZold')
            (g / 'Mods-AllForces' / 'Plugins' / 'EDF6AutoTurret.dll').write_bytes(b'MZturret')
            shipped = {'EDF6VehicleCrew.dll': b'MZnew', 'EDF6AutoTurret.dll': b'MZturret'}
            self.assertEqual(allforces_launch.stale_plugins(game, shipped), ['EDF6VehicleCrew.dll'])
            api = installer_ui.Api('v2', env={}, shipped=lambda: shipped)
            api._game = game
            with patch.object(allforces_launch, 'recover', return_value=False):
                self.assertTrue(api.info()['af_stale'])
                with patch.object(allforces_launch, 'launch_and_wait') as launch:
                    r = api.launch_allforces()
                    for _ in range(200):
                        if api.launch_status()['state'] == 'idle':
                            break
                        time.sleep(0.01)
                self.assertEqual(launch.call_args.kwargs['shipped'], shipped)
                self.assertEqual(r, {'state': 'mounting'})
                # the installed copy brought up to this build: no longer stale
                (g / 'Mods-AllForces' / 'Plugins' / 'EDF6VehicleCrew.dll').write_bytes(b'MZnew')
                self.assertFalse(api.info()['af_stale'])
            # nothing installed: not "stale" (the page offers the first install instead)
            with tempfile.TemporaryDirectory() as empty:
                api._game = empty
                self.assertFalse(api.info()['af_stale'])

    def _feedback_game(self):
        game = tempfile.TemporaryDirectory()
        self.addCleanup(game.cleanup)
        return game.name

    def test_feedback_prepare_and_send(self) -> None:
        fb = testhub.Feedback(MACHINE, 'v2', 'sys', 'logs.zip', b'PK..', [('a.log', 10), ('versions.txt', 3)])

        class Hub:
            user = 'tester1'

            def get_json(self, path: str) -> dict:
                assert path == '/api/state'
                return {'cases': [{'id': 5, 'title': '<b>x</b>', 'status': 'open'},
                                  {'id': 6, 'title': 'old', 'status': 'closed'}]}
        api = installer_ui.Api('v2', env={})
        with patch.object(installer_ui.gamedir, 'find', return_value=None):
            self.assertIn('error', api.feedback_prepare())
        self.assertIn('error', api.feedback_send('n'))                     # nothing gathered yet
        api._game = self._feedback_game()
        with patch.object(testhub, 'prepare_feedback', return_value=fb) as prep, \
                patch.object(testhub, 'saved_hub', return_value=Hub()):
            got = api.feedback_prepare()
        prep.assert_called_once_with(api._game, 'v2')
        self.assertEqual(got['machine'], MACHINE)
        self.assertEqual(got['logs_size'], 4)
        self.assertEqual(got['entries'], [['a.log', 10], ['versions.txt', 3]])
        self.assertEqual(got['account'], {'user': 'tester1', 'cases': [{'id': 5, 'title': '<b>x</b>'}], 'error': ''})
        self.assertEqual(got['limits']['shots'], testhub.FEEDBACK_FILES - 1)

        with patch.object(testhub, 'saved_hub', return_value=None):
            self.assertIn('error', api.feedback_send('n', as_tester=True, preview=got['preview']))
        with patch.object(testhub, 'saved_hub', side_effect=AssertionError('anonymous needs no account')), \
                patch.object(testhub, 'send_feedback', return_value=77) as send:
            self.assertEqual(api.feedback_send('说明', ['a.png'], False, '5', 'pass', got['preview']), {'id': 77})
        self.assertEqual(send.call_args.args, (fb, '说明', ['a.png'], None, 5, 'pass'))
        self.assertIn('error', api.feedback_send('again'))                 # sent: the next one gathers fresh logs

        hub = Hub()
        with patch.object(testhub, 'prepare_feedback', return_value=fb), patch.object(testhub, 'saved_hub', return_value=hub):
            another = api.feedback_prepare()
        changed = Hub()
        changed.user = 'someone-else'
        with patch.object(testhub, 'saved_hub', return_value=changed), patch.object(testhub, 'send_feedback') as send:
            self.assertIn('error', api.feedback_send('n', as_tester=True, preview=another['preview']))
            send.assert_not_called()
        with patch.object(testhub, 'saved_hub', return_value=hub), \
                patch.object(testhub, 'send_feedback', return_value=78) as send:
            self.assertEqual(api.feedback_send('n', [], True, 'x; drop', 'rm -rf', another['preview']), {'id': 78})
        self.assertEqual(send.call_args.args, (fb, 'n', [], hub, None, 'new'))

    def test_later_crash_not_acknowledged_by_an_old_report(self) -> None:
        api = installer_ui.Api('v2', env={})
        api._game = self._feedback_game()
        old = testhub.Feedback(MACHINE, 'v2', 'sys', 'logs-1750.zip', b'old', [('crew.log', 3)])
        current = {'key': 'EDF6.exe.7.dmp:123', 'file': 'EDF6.exe.7.dmp'}
        with patch.object(testhub, 'prepare_feedback', return_value=old), \
                patch.object(testhub, 'saved_hub', return_value=None), \
                patch.object(testhub, 'recent_crash', return_value=current), \
                patch.object(testhub, 'acknowledge_crash') as ack, \
                patch.object(testhub, 'send_feedback', return_value=191) as send:
            preview = api.feedback_prepare()
            self.assertEqual(api.feedback_send('vehicle', preview=preview['preview']), {'id': 191})
            self.assertIs(send.call_args.args[0], old)
            ack.assert_not_called()

    def test_feedback_crash_replaces_old_bundle_and_only_sends_reviewed_bytes(self) -> None:
        api = installer_ui.Api('v2', env={})
        api._game = self._feedback_game()
        old = testhub.Feedback(MACHINE, 'v2', 'sys', 'logs.zip', b'old', [('crew.log', 3)])
        crash = {'key': 'EDF6.exe.7.plugin.dmp:123', 'file': 'EDF6.exe.7.plugin.dmp'}
        dump_name = 'crash/' + crash['file']
        new = old._replace(logs=zip_bytes({dump_name: b'new'}), entries=[(dump_name, 3)])
        with patch.object(testhub, 'prepare_feedback', side_effect=[old, new]) as collect, \
                patch.object(testhub, 'saved_hub', return_value=None), \
                patch.object(testhub, 'recent_crash', return_value=crash), \
                patch.object(testhub, 'acknowledge_crash') as ack, \
                patch.object(testhub, 'send_feedback', return_value=191) as send:
            previous = api.feedback_prepare()
            preview = api.feedback_prepare(crash['key'])
            self.assertNotEqual(previous['preview'], preview['preview'])
            self.assertEqual(preview['included_crash'], crash['key'])
            self.assertIn('error', api.feedback_show_logs(previous['preview']))
            self.assertIn('error', api.feedback_send('old tab', preview=previous['preview']))
            self.assertIn('error', api.feedback_send('no preview'))
            self.assertIn('error', api.feedback_send('failed', preview=-1))
            send.assert_not_called()
            ack.assert_not_called()
            with tempfile.TemporaryDirectory() as folder, patch.object(installer_ui.tempfile, 'mkdtemp', return_value=folder), \
                    patch.object(installer_ui.os, 'startfile', create=True):
                displayed = api.feedback_show_logs(preview['preview'])
                self.assertEqual(Path(displayed['path']).read_bytes(), new.logs)
            self.assertEqual(api.feedback_send('vehicle', preview=preview['preview']), {'id': 191})
            self.assertIs(send.call_args.args[0], new)
            self.assertEqual(collect.call_count, 2)
            ack.assert_called_once_with(crash['key'])

    def test_crash_notice_survives_omitted_dump_or_changed_crash(self) -> None:
        crash = {'key': 'EDF6.exe.7.dmp:111', 'file': 'EDF6.exe.7.dmp'}
        newer = dict(crash, key='EDF6.exe.7.dmp:222')  # name reused
        plain = testhub.Feedback(MACHINE, 'v2', 'sys', 'logs.zip', b'zip', [('crash/dumps.txt', 33)])
        dump = plain._replace(entries=[('crash/' + crash['file'], 14)])
        big = plain._replace(entries=[('crash/' + crash['file'] + '.too-big.txt', 40)])
        for bundle, before, after, included in ((plain, crash, crash, False), (big, crash, crash, False),
                                                 (dump, newer, newer, False), (dump, crash, newer, True),
                                                 (dump, crash, OSError('gone after sending'), True)):
            with self.subTest(before=before, after=after), patch.object(testhub, 'prepare_feedback', return_value=bundle), \
                    patch.object(testhub, 'saved_hub', return_value=None), \
                    patch.object(testhub, 'recent_crash', side_effect=[before, after]), \
                    patch.object(testhub, 'acknowledge_crash') as ack, contextlib.redirect_stderr(io.StringIO()), \
                    patch.object(testhub, 'send_feedback', return_value=191):
                api = installer_ui.Api('v2', env={})
                api._game = self._feedback_game()
                prepared = api.feedback_prepare(crash['key'])
                self.assertEqual(bool(prepared['included_crash']), included)
                self.assertEqual(api.feedback_send('report', preview=prepared['preview']), {'id': 191})
                ack.assert_not_called()

    def test_failed_feedback_refresh_forgets_old_archive_and_failed_send_does_not_ack(self) -> None:
        api = installer_ui.Api('v2', env={})
        api._game = self._feedback_game()
        crash = {'key': 'EDF6.exe.7.dmp:123', 'file': 'EDF6.exe.7.dmp'}
        fb = testhub.Feedback(MACHINE, 'v2', 'sys', 'logs.zip', b'zip', [('crash/' + crash['file'], 14)])
        with patch.object(testhub, 'prepare_feedback', side_effect=[fb, testhub.HubError('unreadable')]), \
                patch.object(testhub, 'saved_hub', return_value=None), \
                patch.object(testhub, 'recent_crash', return_value=crash), \
                patch.object(testhub, 'acknowledge_crash') as ack, \
                patch.object(testhub, 'send_feedback', side_effect=testhub.HubError('offline')) as send:
            preview = api.feedback_prepare(crash['key'])['preview']
            self.assertEqual(api.feedback_send('retry', preview=preview), {'error': 'offline'})
            self.assertIn('error', api.feedback_prepare(crash['key']))
            self.assertIn('error', api.feedback_send('stale', preview=preview))
            send.assert_called_once()
            ack.assert_not_called()

    def test_guard_turns_failures_into_errors(self) -> None:
        api = installer_ui.Api(env={})
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(api._guard(lambda: 1 / 0), {'error': 'ZeroDivisionError: division by zero'})
        self.assertIn('error', api.account_login('', ''))
        self.assertIn('error', api.feedback_check_screenshots(['x.exe']))


class FeedbackProfileTests(unittest.TestCase):
    """Use the actual ZIP collector and separate fixture trees. No uploader or real game is used."""

    def setUp(self):
        import allforces_launch as af
        self.af = af
        self.ctx = contextlib.ExitStack()
        self.addCleanup(self.ctx.close)
        self.game = self.ctx.enter_context(tempfile.TemporaryDirectory())
        self.root = Path(self.game)
        self.mods = self.root / 'Mods'
        self.afdir = self.root / af.AF_DIR
        self.plugins = self.afdir / 'Plugins'
        self.loader = self.root / af.INI_FILE
        self.loader.write_bytes(b'[ModLoader]\r\nLoadPlugins=False\r\n')
        (self.mods / 'Plugins').mkdir(parents=True)
        (self.mods / 'Plugins/other.ini').write_bytes(b'private')
        self.plugins.mkdir(parents=True)
        (self.plugins / 'EDF6VehicleCrew.dll').write_bytes(b'plugin')
        (self.plugins / 'EDF6VehicleCrew.log').write_bytes(b'our log')
        self.config = self.plugins / 'EDF6VehicleCrew.ini'
        self.config.write_bytes(b'normal config')
        self.ctx.enter_context(patch.dict(os.environ, LOCALAPPDATA=self.game, APPDATA=self.game))
        self.ctx.enter_context(patch.object(af, 'edf6_running', return_value=False))
        self.ctx.enter_context(patch.object(testhub, 'saved_hub', return_value=None))
        self.ctx.enter_context(patch.object(testhub, 'machine_id', return_value=MACHINE))
        self.ctx.enter_context(patch.object(testhub, 'system_summary', return_value='test system'))
        self.ctx.enter_context(patch.object(testhub, 'wer_report', return_value=(None, 'none')))
        self.ctx.enter_context(patch.object(testhub, 'local_dumps_state', return_value='none'))
        self.send = self.ctx.enter_context(patch.object(testhub, 'send_feedback', return_value=191))
        self.ack = self.ctx.enter_context(patch.object(testhub, 'acknowledge_crash'))
        self.api = installer_ui.Api('build-unchanged', env={})
        self.api._game = self.game

    def check_originals(self):
        self.assertEqual((self.mods / 'Plugins/other.ini').read_bytes(), b'private')
        self.assertEqual(self.config.read_bytes(), b'normal config')
        self.assertEqual(self.loader.read_bytes(), b'[ModLoader]\r\nLoadPlugins=False\r\n')
        self.assertFalse(self.af.is_mounted(self.game))

    def test_mounted_exit_between_log_and_ini_never_produces_a_mixed_zip(self):
        self.af.mount(self.game, for_game=True)
        self.api._launch_state = 'running'
        previous = self.api.feedback_prepare()
        self.assertIn('preview', previous)
        old_slice = testhub._crew_slice    # what reads EDF6VehicleCrew.log
        moved = []

        def switch(path, length):
            b = old_slice(path, length)
            if not moved and Path(path).name == 'EDF6VehicleCrew.log':
                moved.append(self.af.unmount(self.game))
            return b

        with patch.object(testhub, '_crew_slice', side_effect=switch):
            broken = self.api.feedback_prepare()
        self.assertEqual(moved, [True])
        self.assertIn('error', broken)
        self.assertNotIn('entries', broken)
        self.assertIn('error', self.api.feedback_send('old', preview=previous['preview']))
        self.assertIsNone(self.api._feedback)
        self.send.assert_not_called()
        self.ack.assert_not_called()
        self.check_originals()

    def test_active_install_or_restore_revokes_an_earlier_preview(self):
        for phase in ('mounting', 'starting', 'restoring', 'task'):
            with self.subTest(phase=phase):
                old = self.api.feedback_prepare()['preview']
                if phase == 'task':
                    class Busy:
                        running = True
                    self.api._task = Busy()
                else:
                    self.api._launch_state = phase
                with patch.object(testhub, 'prepare_feedback') as collect:
                    self.assertIn('error', self.api.feedback_prepare())
                    collect.assert_not_called()
                self.api._task = None
                self.api._launch_state = 'idle'
                self.assertIn('error', self.api.feedback_send('old', preview=old))
        self.send.assert_not_called()
        # An installer in another process also owns a recovery record.
        with self.af.mounted(self.game):
            with self.assertRaises(testhub.HubError):
                testhub.collect(self.game)
        self.check_originals()

    def test_same_version_reactivation_is_a_new_session(self):
        self.af.mount(self.game, for_game=True)
        self.api._launch_state = 'running'
        original = self.api.feedback_prepare()
        self.assertEqual(original['version'], 'build-unchanged')
        self.assertTrue(self.af.unmount(self.game))
        self.af.mount(self.game, for_game=True)
        # The directory and config contents match again, but the
        # session that owned the first preview has ended.
        self.assertIn('error', self.api.feedback_send('stale', preview=original['preview']))
        self.send.assert_not_called()
        self.assertTrue(self.af.unmount(self.game))
        self.check_originals()

    def test_live_loader_must_match_the_record_and_collection_stays_read_only(self):
        self.af.mount(self.game, for_game=True)
        self.api._launch_state = 'running'
        enabled = self.loader.read_bytes()
        self.loader.write_bytes(b'switch in progress')
        with self.assertRaises(testhub.HubError):
            testhub.collect(self.game)
        self.loader.write_bytes(enabled)
        journal = self.root / self.af.STATE_FILE
        before = journal.read_bytes()
        config = self.mods / 'Plugins/EDF6VehicleCrew.ini'
        mode = config.stat().st_mode
        config.chmod(0o444)
        try:
            expected = config.stat().st_mode
            clean = self.api.feedback_prepare()
            self.assertIn('preview', clean)
            self.assertEqual(config.stat().st_mode, expected)
            self.assertEqual(journal.read_bytes(), before)
            self.assertEqual(self.loader.read_bytes(), enabled)
            self.assertNotIn(self.af.STATE_FILE, str(clean['entries']))
            self.assertNotIn(self.af.BACKUP_DIR, str(clean['entries']))
        finally:
            config.chmod(mode)
        self.assertTrue(self.af.unmount(self.game))
        self.check_originals()

    def test_config_replaced_after_preview_must_be_recollected(self):
        for path in (self.loader, self.config):
            with self.subTest(path=path):
                data, stat = path.read_bytes(), path.stat()
                old = self.api.feedback_prepare()['preview']
                path.write_bytes(b't' * len(data))
                os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns))
                with patch.object(installer_ui.os, 'startfile', create=True), \
                        patch.object(installer_ui.tempfile, 'mkdtemp', return_value=self.game):
                    self.assertIn('error', self.api.feedback_show_logs(old))
                path.write_bytes(data)
                self.assertIn('error', self.api.feedback_send('old', preview=old))
        self.send.assert_not_called()
        self.check_originals()

    def test_transient_ini_bytes_cannot_end_up_in_the_zip(self):
        before = self.config.stat()
        tail = testhub._tail
        original = self.config.read_bytes()
        seen = []

        def edited(path, limit):
            if Path(path) == self.config:
                seen.append(path)
                self.config.write_bytes(b't' * len(original))
                try:
                    return tail(path, limit)
                finally:
                    self.config.write_bytes(original)
                    os.utime(self.config, ns=(before.st_atime_ns, before.st_mtime_ns))
            return tail(path, limit)

        with patch.object(testhub, '_tail', side_effect=edited):
            with self.assertRaises(testhub.HubError):
                testhub.collect(self.game)
        self.assertTrue(seen)
        self.check_originals()

    def test_older_collection_cannot_override_failed_refresh(self):
        api = self.api
        original = testhub.prepare_feedback
        busy = threading.Event()
        resume = threading.Event()
        outputs = []

        def pause_after_collection(*args):
            fb = original(*args)
            busy.set()
            if not resume.wait(20):
                raise RuntimeError('feedback preparation did not resume')
            return fb

        with patch.object(testhub, 'prepare_feedback', side_effect=pause_after_collection):
            thread = threading.Thread(target=lambda: outputs.append(api.feedback_prepare()), daemon=True)
            thread.start()
            try:
                self.assertTrue(busy.wait(10))
                with patch.object(testhub, 'prepare_feedback', side_effect=testhub.HubError('bad')):
                    self.assertEqual(api.feedback_prepare(), {'error': 'bad'})
            finally:
                resume.set()
                thread.join(10)
        self.assertFalse(thread.is_alive())
        self.assertIn('error', outputs[0])
        self.assertIsNone(api._feedback)
        self.send.assert_not_called()
        self.check_originals()

    def test_nested_send_is_refused_and_new_preview_survives(self):
        first = self.api.feedback_prepare()['preview']
        later = []

        def sent(*args):
            self.assertIn('error', self.api.feedback_send('repeat', preview=first))
            later.append(self.api.feedback_prepare()['preview'])
            return 191

        self.send.side_effect = sent
        self.assertEqual(self.api.feedback_send('first', preview=first), {'id': 191})
        self.send.assert_called_once()
        self.assertEqual(self.api._feedback.number, later[0])
        self.assertNotEqual(first, later[0])
        self.check_originals()

    def test_feedback_paths_are_literal(self):
        game = self.root / 'folder [1]'
        other = self.root / 'folder 1'
        for folder, data in ((game, b'our config'), (other, b'unrelated')):
            plugins = folder / 'Mods' / 'Plugins'
            plugins.mkdir(parents=True)
            (plugins / 'EDF6VehicleCrew.ini').write_bytes(data)
        data, _ = testhub.collect(str(game))
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            self.assertEqual(z.read('Plugins/EDF6VehicleCrew.ini'), b'our config')

    def test_console_does_not_send_after_configuration_change(self):
        answers = iter(['description', 'y'])
        def answer(_prompt):
            self.config.write_bytes(b'changed between review and upload')
            return next(answers)
        with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(testhub.HubError):
            testhub.feedback_console(self.game, answer)
        self.send.assert_not_called()

    def test_same_path_different_plugin_directory_is_not_the_preview(self):
        old = self.api.feedback_prepare()['preview']
        saved = self.plugins.with_name('saved')
        self.plugins.rename(saved)
        shutil.copytree(saved, self.plugins)
        self.assertIn('error', self.api.feedback_send('stale', preview=old))
        self.send.assert_not_called()
        valid = self.api.feedback_prepare()
        self.assertEqual(valid['version'], 'build-unchanged')
        self.assertEqual(self.api.feedback_send('new', preview=valid['preview']), {'id': 191})
        with zipfile.ZipFile(io.BytesIO(self.send.call_args.args[0].logs)) as z:
            self.assertEqual(z.read('Plugins/EDF6VehicleCrew.ini'), b'normal config')
            self.assertNotIn('Plugins/other.ini', z.namelist())
        self.check_originals()

    def test_network_lookup_cannot_publish_an_old_preview_after_install(self):
        api = self.api
        started = []

        class Hub:
            user = 'offline'

            def get_json(self, _path):
                if api._lock.acquire(blocking=False):
                    api._lock.release()
                    with patch.object(installer_ui, 'Task') as task:
                        task.return_value.running = False
                        started.append(api.start_task('install')['mode'])
                return {'cases': []}

        with patch.object(testhub, 'saved_hub', return_value=Hub()):
            result = api.feedback_prepare()
        self.assertEqual(started, ['install'])
        self.assertIn('error', result)
        self.assertIsNone(api._feedback)
        self.send.assert_not_called()
        self.check_originals()

    def test_exit_during_upload_does_not_acknowledge_the_restored_profile(self):
        crash = {'key': 'same.hang.dmp:111', 'file': 'same.hang.dmp'}
        self.af.mount(self.game, for_game=True)
        self.api._launch_state = 'running'
        original = testhub.prepare_feedback

        def bundle(*args):
            fb = original(*args)
            return fb._replace(entries=[*fb.entries, ('crash/same.hang.dmp', 6)])

        def sent(*args):
            self.assertTrue(self.api._lock.acquire(blocking=False))
            self.api._lock.release()
            self.assertTrue(self.af.unmount(self.game))
            return 191

        with patch.object(testhub, 'recent_crash', return_value=crash), \
                patch.object(testhub, 'prepare_feedback', side_effect=bundle):
            shown = self.api.feedback_prepare(crash['key'])
            self.assertEqual(shown['included_crash'], crash['key'])
            self.send.side_effect = sent
            self.assertEqual(self.api.feedback_send('report', preview=shown['preview']), {'id': 191})
        self.send.assert_called_once()
        self.ack.assert_not_called()
        self.assertIsNone(self.api._feedback)
        self.check_originals()


class ProfileRecoveryTests(unittest.TestCase):
    """Run the installer's UI-child entry against two temporary, distinct Mods trees."""

    def setUp(self) -> None:
        import allforces_launch as af
        import i18n
        self.af = af
        self.ctx = contextlib.ExitStack()
        self.addCleanup(self.ctx.close)
        self.game = self.ctx.enter_context(tempfile.TemporaryDirectory())
        self.root = Path(self.game)
        self.vanilla = self.root / 'Mods'
        self.profile = self.root / af.AF_DIR
        self.backup = self.root / af.BACKUP_DIR
        self.journal = self.root / af.STATE_FILE
        self.ini = self.root / af.INI_FILE
        self.vanilla.mkdir()
        (self.vanilla / 'personal').write_bytes(b'keep me')
        self.saved = b'[ModLoader]\r\nLoadPlugins=False\r\n'
        self.ini.write_bytes(self.saved)
        self.installed = []
        self.ctx.enter_context(patch.dict(os.environ, EDF6_ISOLATED_PROFILE='1'))
        self.ctx.enter_context(patch.object(i18n, '_lang', 'en'))
        self.ctx.enter_context(patch.object(installer.modfiles, 'game_running', return_value=False))
        self.ctx.enter_context(patch.object(af, 'edf6_running', return_value=False))
        self.ctx.enter_context(patch.object(installer.vanilla_launch, 'exclusive', lambda: contextlib.nullcontext(True)))
        self.ctx.enter_context(patch.object(installer.vanilla_launch, 'restore_all', return_value=[]))
        self.ctx.enter_context(patch.object(installer, 'pick_game', return_value=self.game))
        self.ctx.enter_context(patch.object(installer, 'build_name', return_value='test'))
        self.ctx.enter_context(patch.object(installer, 'child_streams'))
        self.ctx.enter_context(patch.object(installer, 'lost_bundle', return_value=None))
        self.ctx.enter_context(patch.object(installer, 'install', self.install))
        self.reports = self.ctx.enter_context(patch.object(installer, 'offer_error_report'))
        self.ctx.enter_context(patch.object(sys, 'argv', ['installer.py', '--ui-child', 'install']))
        self.ctx.enter_context(patch.object(sys, '_MEIPASS', str(ROOT), create=True))
        self.ctx.enter_context(patch.object(sys, 'frozen', True, create=True))

    def leave_mount(self):
        (self.profile / 'Plugins').mkdir(parents=True)
        (self.profile / 'Plugins/EDF6VehicleCrew.dll').write_bytes(b'old')
        self.af.mount(self.game, for_game=True)

    def install(self, game):
        self.installed.append(game)
        self.assertEqual(self.ini.read_bytes(), self.saved)
        self.assertEqual((self.backup / 'personal').read_bytes(), b'keep me')
        (Path(game) / 'Mods/Plugins/EDF6VehicleCrew.dll').write_bytes(b'new')

    def execute(self, expected):
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            self.assertEqual(installer.run(), expected, output.getvalue())
        self.assertNotIn('Traceback', output.getvalue())
        self.reports.assert_not_called()
        return output.getvalue()

    def check_restored(self):
        self.assertEqual(self.installed, [self.game])
        self.assertEqual((self.profile / 'Plugins/EDF6VehicleCrew.dll').read_bytes(), b'new')
        self.assertEqual((self.vanilla / 'personal').read_bytes(), b'keep me')
        self.assertEqual(self.ini.read_bytes(), self.saved)
        self.assertFalse(self.backup.exists() or self.journal.exists())

    @unittest.skipUnless(os.name == 'nt', 'Windows directory sharing')
    def test_install_with_live_generator_after_game_exit(self):
        import loadout_generator as generator
        self.leave_mount()
        parked = self.ctx.enter_context(contextlib.ExitStack())
        self.assertTrue(parked.enter_context(generator.generate_lock(self.game)))
        original = os.rename
        busy = True

        def move(src, dst):
            self.assertFalse(busy, 'no rename until the generator releases its lock')
            return original(src, dst)

        def finish(_seconds):
            nonlocal busy
            parked.close()
            busy = False

        with patch.object(os, 'rename', move), patch.object(time, 'sleep', finish):
            self.execute(0)
        self.assertFalse(busy)
        self.check_restored()

    @unittest.skipUnless(os.name == 'nt', 'Windows directory sharing')
    def test_locked_profile_keeps_journal_then_recovers(self):
        self.leave_mount()
        # The reporting installer left a journal predating the owner,
        # folder identities and hash of the temporary ModLoader.ini.
        state = json.loads(self.journal.read_bytes())
        for field in ('pid', 'vanilla_id', 'profile_id', 'ini_written_sha256'):
            del state[field]
        self.journal.write_text(json.dumps(state), encoding='utf-8')
        journal, mounted_ini = self.journal.read_bytes(), self.ini.read_bytes()
        dll = self.vanilla / 'Plugins/EDF6VehicleCrew.dll'
        with dll.open('rb'), patch.object(time, 'sleep'):
            text = self.execute(1)
        self.assertIn('Mods-AllForces', text)
        self.assertRegex(text, r'WinError (5|32|33)\b')
        self.assertIn(self.af.BACKUP_DIR, text)
        self.assertFalse(self.installed or self.profile.exists())
        self.assertEqual(self.journal.read_bytes(), journal)
        self.assertEqual(self.ini.read_bytes(), mounted_ini)
        self.assertEqual(dll.read_bytes(), b'old')
        self.assertEqual((self.backup / 'personal').read_bytes(), b'keep me')
        self.execute(0)
        self.check_restored()

    def test_first_stash_failed_never_moves_vanilla_to_profile(self):
        original = os.rename

        def locked(src, dst):
            if Path(dst) == self.backup:
                exc = PermissionError('denied')
                exc.winerror = 5
                raise exc
            return original(src, dst)

        with patch.object(os, 'rename', locked), patch.object(time, 'sleep'):
            self.assertIn('WinError 5', self.execute(1))
        self.assertFalse(self.profile.exists() or self.backup.exists() or self.journal.exists())
        self.assertEqual((self.vanilla / 'personal').read_bytes(), b'keep me')
        self.assertFalse(self.installed)
        self.execute(0)
        self.check_restored()

    @unittest.skipUnless(os.name == 'nt', 'Windows directory sharing')
    def test_refresh_during_launch_or_busy_generation_does_not_move_live_mods(self):
        self.leave_mount()
        api = installer_ui.Api(shipped=lambda: {'EDF6VehicleCrew.dll': b'old'})
        api._game = self.game
        with patch.object(installer_ui.testhub, 'recent_crash', return_value=None), \
                patch.object(installer_ui.compact_cpk, 'status', return_value={}), \
                patch.object(time, 'sleep', side_effect=AssertionError('a refresh must not wait for generation')):
            api._launch_state = 'starting'
            self.assertEqual(api.info()['launch_state'], 'starting')
            self.assertTrue(self.journal.is_file())
            api._launch_state = 'idle'
            with installer.generate_lock(self.game) as held:
                self.assertTrue(held)
                self.assertTrue(api.info()['af_installed'])
                self.assertTrue(self.journal.is_file())
            self.assertTrue(api.info()['af_installed'])
            self.assertFalse(self.journal.exists())
            self.assertEqual(self.ini.read_bytes(), self.saved)

    @unittest.skipUnless(os.name == 'nt', 'Windows directory sharing')
    def test_changed_folder_during_generation_is_not_modified(self):
        self.leave_mount()
        journal = self.journal.read_bytes()
        parked = self.ctx.enter_context(contextlib.ExitStack())
        self.assertTrue(parked.enter_context(installer.generate_lock(self.game)))

        def replace(_seconds):
            parked.close()
            self.vanilla.rename(self.root / 'previous')
            self.vanilla.mkdir()
            (self.vanilla / 'someone-else').write_bytes(b'other')

        with patch.object(time, 'sleep', replace):
            self.execute(1)
        # The next installer must not adopt the new folder as All Forces, either.
        self.execute(1)
        self.assertEqual(list(self.vanilla.iterdir()), [self.vanilla / 'someone-else'])
        self.assertEqual(self.journal.read_bytes(), journal)
        self.assertEqual((self.backup / 'personal').read_bytes(), b'keep me')
        self.assertFalse(self.installed)

    def test_missing_vanilla_backup_does_not_discard_its_recovery_record(self):
        self.leave_mount()
        displaced = self.root / 'displaced'
        self.backup.rename(displaced)
        journal = self.journal.read_bytes()
        self.execute(1)
        self.assertEqual(self.journal.read_bytes(), journal)
        self.assertFalse(self.installed)
        displaced.rename(self.backup)
        self.execute(0)
        self.check_restored()

    def test_empty_tree_cannot_discard_inaccessible_content(self):
        self.leave_mount()
        journal = self.journal.read_bytes()
        real = os.scandir

        def denied(path):
            if Path(path) == self.vanilla / 'Plugins':
                raise PermissionError('directory unavailable')
            return real(path)

        with patch.object(os, 'scandir', denied), self.assertRaises(PermissionError):
            self.af.recover(self.game)
        self.assertEqual(self.journal.read_bytes(), journal)
        self.assertEqual((self.vanilla / 'Plugins/EDF6VehicleCrew.dll').read_bytes(), b'old')
        self.assertEqual((self.backup / 'personal').read_bytes(), b'keep me')
        self.execute(0)
        self.check_restored()

    def test_other_live_installers_are_not_crash_recovery(self):
        self.leave_mount()
        state = json.loads(self.journal.read_bytes())
        state['pid'] = os.getpid() + 1
        self.journal.write_text(json.dumps(state))
        with patch.object(self.af, 'processes', return_value=[(state['pid'], 0, 'installer.exe')]):
            self.assertFalse(self.af.recover(self.game))
            self.assertFalse(self.af.unmount(self.game))
            self.execute(1)
        self.assertTrue(self.backup.is_dir() and self.journal.is_file())
        self.assertFalse(self.installed)
        with patch.object(self.af, 'processes', return_value=[]):
            self.execute(0)
        self.check_restored()


class RunTests(unittest.TestCase):
    def run_installer(self, argv: list[str], tty: bool) -> list:
        calls = []

        class Stdin(io.StringIO):
            def isatty(self) -> bool:
                return tty
        with patch.object(sys, 'argv', ['installer.py'] + argv), patch.object(sys, 'stdin', Stdin()), \
                patch.object(installer, 'main', side_effect=lambda a: calls.append(('main', a)) or 0), \
                patch.object(installer, 'child_streams', side_effect=lambda: calls.append(('child',))), \
                patch.object(installer_ui, 'run_window', side_effect=lambda a, b, shipped: calls.append(('window', a)) or 0):
            self.assertEqual(installer.run(), 0)
        return calls

    def test_window_only_when_bare_on_a_console(self) -> None:
        self.assertEqual(self.run_installer([], True), [('window', [])])
        self.assertEqual(self.run_installer(['--lang', 'en'], True), [('window', ['--lang', 'en'])])
        self.assertEqual(self.run_installer([], False), [('main', [])])
        self.assertEqual(self.run_installer(['--console'], True), [('main', [])])
        self.assertEqual(self.run_installer(['install'], True), [('main', ['install'])])
        self.assertEqual(self.run_installer(['--ui-child', '--lang', 'en', 'check'], True),
                         [('child',), ('main', ['--lang', 'en', 'check'])])

    def test_no_webview2_falls_back_to_the_console(self) -> None:
        with patch.object(installer_ui, 'webview2_version', return_value=None), \
                patch.object(installer_ui, '_message_box') as box, \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertIsNone(installer_ui.run_window([], 'b'))
        box.assert_called_once()
        self.assertIn('WebView2', out.getvalue())
        self.assertIn('WebView2', box.call_args.args[0])


class PackagingTests(unittest.TestCase):
    def test_bundled_and_ci(self) -> None:
        mods = {m for m, _ in build_release.BUNDLED}
        self.assertTrue({'webview', 'pythonnet', 'clr_loader'} <= mods)
        yml = (ROOT / '.github' / 'workflows' / 'build.yml').read_text(encoding='utf-8')
        self.assertIn('pywebview', yml)

    def test_build_exe_passes_the_window(self) -> None:
        runs = []

        def fake_run(cmd, **kw):  # noqa: ANN001, ANN003
            runs.append(cmd)
            raise RuntimeError('stop after PyInstaller')
        with tempfile.TemporaryDirectory() as work, \
                patch.object(build_release, 'WORK', work), \
                patch.object(build_release, 'check_bundled'), \
                patch.object(build_release, 'cmpl_binary', return_value=[]), \
                patch.object(build_release, 'plugin_data', return_value=[]), \
                patch.object(build_release.subprocess, 'run', side_effect=fake_run):
            with self.assertRaises(RuntimeError):
                build_release.build_exe('edf6-test')
        cmd = runs[0]
        self.assertIn('PyInstaller', cmd)
        pairs = list(zip(cmd, cmd[1:]))
        for mod in build_release.WINDOW_IMPORTS + ('installer_ui', 'testhub'):
            self.assertIn(('--hidden-import', mod), pairs)
        for need in ('webview', 'webview.platforms.edgechromium', 'webview.platforms.winforms', 'clr', 'clr_loader'):
            self.assertIn(need, build_release.WINDOW_IMPORTS)
        for flag_pkg in build_release.WINDOW_COLLECT:
            self.assertIn(flag_pkg, pairs)
        for flag_pkg in (('--collect-data', 'webview'), ('--collect-binaries', 'webview'),
                         ('--collect-binaries', 'pythonnet')):
            self.assertIn(flag_pkg, pairs)
        datas = [b for a, b in pairs if a == '--add-data']
        for name in installer_ui.PAGE_FILES:
            src = os.path.join(build_release.WINDOW_PAGE, name)
            self.assertTrue(os.path.isfile(src), src)
            self.assertIn(f'{src}{os.pathsep}{installer_ui.PAGE_DIR}', datas)
        self.assertEqual(cmd[-1], os.path.join(build_release.ROOT, 'tools', 'installer.py'))

    def test_check_package_loads_the_window(self) -> None:
        self.assertEqual(installer_ui.check_package(), 'window=1')


if __name__ == '__main__':
    unittest.main()
