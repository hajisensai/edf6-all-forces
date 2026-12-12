"""Exercise the packaged .NET executable, including verified offline cache and the installer it starts."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest
import zipfile

import release_index


ROOT = Path(__file__).resolve().parents[1]
INSTALLER = 'EDF6VehicleCrew安装器.exe'

# Reflection here means these tests exercise the same PE that is distributed, without test-only URL switches.
DRIVER = r'''
using System;
using System.IO;
using System.Net;
using System.Reflection;
class Driver {
    static int Main(string[] args) {
        var exe = Assembly.LoadFrom(args[0]);
        var release = exe.GetType("Release");
        var store = exe.GetType("InstallerStore");
        var stat = BindingFlags.Static | BindingFlags.NonPublic;
        var inst = BindingFlags.Instance | BindingFlags.NonPublic;
        var cache = Activator.CreateInstance(store, inst, null, new object[]{args[1]}, null);
        try {
            if(args[2]=="config-roundtrip") {
                var cfg = exe.GetType("LauncherConfig");
                string cfgDir = args[1];
                string customDir = args[3];
                string defRoot = (string)cfg.GetMethod("LoadRoot", stat).Invoke(null, new object[]{cfgDir});
                if(!defRoot.EndsWith("Launcher")) return 10;
                object[] canArgs = new object[]{customDir, null};
                bool ok = (bool)store.GetMethod("CanUseDirectory", stat).Invoke(null, canArgs);
                if(!ok) return 11;
                cfg.GetMethod("SaveRoot", stat).Invoke(null, new object[]{cfgDir, customDir});
                string loaded = (string)cfg.GetMethod("LoadRoot", stat).Invoke(null, new object[]{cfgDir});
                if(!String.Equals(loaded, Path.GetFullPath(customDir), StringComparison.OrdinalIgnoreCase)) return 12;
                long freeSpace = (long)store.GetMethod("AvailableFreeSpace", stat).Invoke(null, new object[]{customDir});
                if(freeSpace <= 0) return 13;
                return 0;
            }
            if(args[2]=="prune") {
                store.GetMethod("Prune", inst).Invoke(cache, null);
            } else if(args[2]=="open") {
                object saved = store.GetMethod("Current", inst).Invoke(cache,null);
                if(saved==null) return 2;
                store.GetMethod("Start",inst).Invoke(cache,new object[]{saved});
            } else if(args[2]=="install-debug" || args[2]=="open-debug") {
                var channelType = exe.GetType("ReleaseChannel");
                object debugCh = Enum.Parse(channelType, "Debug");
                if(args[2]=="open-debug") {
                    object saved = store.GetMethod("CurrentForChannel", inst).Invoke(cache, new object[]{debugCh});
                    if(saved==null) return 2;
                    store.GetMethod("StartForChannel", inst).Invoke(cache, new object[]{saved, debugCh});
                } else {
                    int requests = 0;
                    Func<string,string> read = delegate(string url) {
                        ++requests;
                        if(requests == 1 && url == "https://edf6.fushi.moe/share/installer-debug/manifest.json")
                            throw new WebException("offline debug fixture");
                        if(requests != 2 || !url.EndsWith("/download/nightly/EDF6AllForces-manifest.json"))
                            throw new Exception("unexpected debug fallback URL: " + url);
                        return File.ReadAllText(args[3]);
                    };
                    var rel = release.GetMethod("LatestForChannel", stat).Invoke(null, new object[]{read, debugCh});
                    var cur = store.GetMethod("CurrentForChannel", inst).Invoke(cache, new object[]{debugCh});
                    bool shouldUpdate = (bool)release.GetMethod("IsUpdateFor", inst).Invoke(rel, new object[]{cur});
                    if(!shouldUpdate) return 3;
                    var next = store.GetMethod("Install", inst).Invoke(cache, new object[]{rel, null, (Action)delegate{}});
                    store.GetMethod("StartForChannel", inst).Invoke(cache, new object[]{next, debugCh});
                    store.GetMethod("ActivateForChannel", inst).Invoke(cache, new object[]{next, debugCh});
                    store.GetMethod("Prune", inst).Invoke(cache, null);
                }
            } else {
                int requests = 0;
                Func<string,string> read = delegate(string url) {
                    ++requests;
                    if(requests == 1 && url == "https://edf6.fushi.moe/share/installer-debug/manifest.json")
                        throw new WebException("offline fixture");
                    if(requests != 2 || !url.EndsWith("/download/nightly/EDF6AllForces-manifest.json"))
                        throw new Exception("unexpected fallback URL: " + url);
                    return File.ReadAllText(args[3]);
                };
                var rel = release.GetMethod("Latest",stat).Invoke(null,new object[]{read});
                var next = store.GetMethod("Install",inst).Invoke(cache,new object[]{rel,null,(Action)delegate{}});
                store.GetMethod("Start",inst).Invoke(cache,new object[]{next});
                store.GetMethod("Activate",inst).Invoke(cache,new object[]{next});
                store.GetMethod("Prune",inst).Invoke(cache,null);
            }
            return 0;
        } catch(Exception ex) { Console.Error.WriteLine(ex.GetBaseException()); return 1; }
    }
}'''

CHILD = r'''
using System;
using System.IO;
using System.Threading;
class Child {
    static void Main() {
        if (Environment.GetEnvironmentVariable("EDF6_SETUP_MANAGED") != "1") Environment.Exit(5);
        string source = Environment.GetEnvironmentVariable("EDF6_SETUP_PATH");
        if (String.IsNullOrEmpty(source) || !File.Exists(source) ||
            !String.Equals(Path.GetFileName(source), "EDF6AllForces-Setup.exe", StringComparison.OrdinalIgnoreCase))
            Environment.Exit(6);
        using (var sha = System.Security.Cryptography.SHA256.Create()) {
            string actual = BitConverter.ToString(sha.ComputeHash(File.ReadAllBytes(source))).Replace("-", "").ToLowerInvariant();
            if (actual != Environment.GetEnvironmentVariable("EDF6_SETUP_HASH")) Environment.Exit(7);
        }
        string model = File.ReadAllText(Path.Combine("models","fighter.txt"));
        File.WriteAllText(Environment.GetEnvironmentVariable("EDF6_SETUP_TEST_MARK"), model);
        // Stays running (its folder in use) while the test's hold file exists.
        string hold = Environment.GetEnvironmentVariable("EDF6_SETUP_TEST_HOLD");
        while (!String.IsNullOrEmpty(hold) && File.Exists(hold)) Thread.Sleep(50);
    }
}'''


@unittest.skipUnless(os.name == 'nt', 'the shipping launcher targets Windows')
class OnlineLauncherTest(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self.scratch.cleanup)
        self.dir = Path(self.scratch.name)
        self.exe = self.dir / 'EDF6AllForces-Setup.exe'
        self.cache = self.dir / 'cache'
        self.marker = self.dir / 'started'
        self.hold = self.dir / 'hold'
        self.env = dict(os.environ, EDF6_SETUP_TEST_MARK=str(self.marker), EDF6_SETUP_TEST_HOLD=str(self.hold))
        self.addCleanup(self.hold.unlink, missing_ok=True)
        subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                        str(ROOT / 'tools/build_player_launcher.ps1'), '-OutputPath', str(self.exe)], check=True)
        compiler = next((p for p in (Path(os.environ['WINDIR']) / 'Microsoft.NET').glob(
            'Framework*/v4.0.30319/csc.exe') if p.is_file()), None)
        self.assertIsNotNone(compiler)
        for name, source in [('child', CHILD), ('driver', DRIVER)]:
            cs = self.dir / (name + '.cs')
            cs.write_text(source, encoding='utf-8-sig')
            subprocess.run([compiler, '/nologo', '/out:' + str(cs.with_suffix('.exe')), cs], check=True)

    def package(self, version, model, extra=None, slot='installer'):
        """A release ZIP in the published format; its chunks are pre-seeded in the cache so no download is needed."""
        bundle = self.dir / ('EDF6VehicleCrew-' + version + '.zip')
        with zipfile.ZipFile(bundle, 'w', zipfile.ZIP_STORED) as archive:
            # Trailing bytes keep each version's EXE distinct, like real builds.
            archive.writestr(INSTALLER, (self.dir / 'child.exe').read_bytes() + version.encode())
            archive.writestr('models/fighter.txt', model)
            if extra:
                archive.writestr(extra, b'additional content')
        pointer = release_index.append(bundle)
        raw = bundle.read_bytes()
        chunks = self.cache / 'downloads' / 'chunks'
        chunks.mkdir(parents=True, exist_ok=True)
        index = raw[pointer['offset']:pointer['offset'] + pointer['size']]
        (chunks / pointer['sha256']).write_bytes(index)
        for member in json.loads(index)['members']:
            at = member['offset']
            for chunk in member['chunks']:
                (chunks / chunk['sha256']).write_bytes(raw[at:at + chunk['length']])
                at += chunk['length']
        parts = []
        for offset in range(0, len(raw), 1024):
            part = raw[offset:offset+1024]
            name = f'{len(parts):03d}'
            parts.append(dict(name='part-' + name, offset=offset, length=len(part), sha256=hashlib.sha256(part).hexdigest()))
        manifest = self.dir / 'manifest.json'
        manifest.write_text(json.dumps(dict(slot=slot, version=version, index=pointer, files=[dict(
            name=bundle.name, size_bytes=len(raw), sha256=hashlib.sha256(raw).hexdigest(), parts=parts)]),
                            ensure_ascii=True), encoding='ascii')
        return manifest

    def active(self):
        return self.cache / json.loads((self.cache / 'active-debug.json').read_bytes())['Folder']

    def exited(self, folder):
        """Wait until no installer runs from the folder (Windows locks a running image)."""
        until = time.monotonic() + 10
        while True:
            try:
                with open(folder / INSTALLER, 'r+b'):
                    return
            except PermissionError:
                if time.monotonic() >= until:
                    raise
                time.sleep(.05)

    def assert_clean_downloads(self):
        self.assertEqual([p.name for p in (self.cache / 'downloads').iterdir()], ['lock'])
        self.assertFalse((self.cache / 'staging').exists())

    def drive(self, command, *args, result=0):
        # A file, not a pipe: the installer the driver starts inherits it and may outlive the driver.
        with tempfile.TemporaryFile(dir=self.dir) as err:
            run = subprocess.run([self.dir / 'driver.exe', self.exe, self.cache, command, *args],
                                 stdout=subprocess.DEVNULL, stderr=err, env=self.env)
            err.seek(0)
            self.assertEqual(run.returncode, result, err.read())

    def launched(self, expected):
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if self.marker.is_file() and self.marker.read_bytes() == expected:
                self.marker.unlink()
                return
            time.sleep(.05)
        self.fail('The installer child did not load its packaged model')

    def test_activation_full_package_offline_launch_and_recovery(self):
        self.drive('install', self.package('1.0.0-build.aaaa111', b'old', 'models/obsolete.txt', slot='installer-debug'))
        self.launched(b'old')
        self.drive('open')
        self.launched(b'old')
        first = self.active()
        self.assertTrue((first / '.edf6-index.json').is_file())
        self.exited(first)
        self.drive('install', self.package('1.1.0-build.bbbb222', b'new', slot='installer-debug'))
        self.launched(b'new')
        installed = self.active()
        self.assertFalse((installed / 'models/obsolete.txt').exists())
        # The new version is active, so the previous one (not in use) is gone along with the download cache.
        self.assertFalse(first.exists())
        self.assertFalse(first.with_name(first.name + '.delete').exists())
        self.assert_clean_downloads()
        self.drive('install', self.package('1.2.0-build.cccc333', b'bad', '../../escape', slot='installer-debug'), result=1)
        self.assertFalse((self.cache / 'escape').exists())
        self.assertEqual(self.active(), installed)
        self.drive('open')
        self.launched(b'new')
        # The child's marker precedes process teardown, during which Windows still locks its image.
        image = installed / INSTALLER
        until = time.monotonic() + 10
        while True:
            try:
                image.write_bytes(b'X' * image.stat().st_size)
                break
            except PermissionError:
                if time.monotonic() >= until:
                    raise
                time.sleep(.05)
        self.drive('open', result=2)

    def test_stable_and_debug_unified_and_update_on_new_push(self):
        m1 = self.package('1.0.0-build.aaaa111', b'debug-push1', slot='installer-debug')
        self.drive('install', m1)
        self.launched(b'debug-push1')
        self.assertTrue((self.cache / 'active-debug.json').is_file())
        # Debug channel sees the same installed build without redownloading (exit code 3 = already up to date)
        self.drive('install-debug', m1, result=3)
        self.drive('open-debug')
        self.launched(b'debug-push1')
        # New push commit triggers update even with the same base semver
        m2 = self.package('1.0.0-build.bbbb222', b'debug-push2', slot='installer-debug')
        self.drive('install-debug', m2)
        self.launched(b'debug-push2')
        self.drive('open-debug')
        self.launched(b'debug-push2')
        # Stable channel shares the updated build
        self.drive('open')
        self.launched(b'debug-push2')

    def test_prune_skips_folder_in_use_until_next_call(self):
        self.hold.write_bytes(b'')
        self.drive('install', self.package('1.0.0-build.aaaa111', b'one', slot='installer-debug'))
        self.launched(b'one')
        first = self.active()
        before = {p.relative_to(first): p.read_bytes() for p in first.rglob('*') if p.is_file()}
        self.drive('install', self.package('1.0.0-build.bbbb222', b'two', slot='installer-debug'))
        self.launched(b'two')
        second = self.active()
        self.assertNotEqual(first, second)
        # The first installer still runs: every file of its folder stays, and the skip is logged.
        after = {p.relative_to(first): p.read_bytes() for p in first.rglob('*') if p.is_file()}
        self.assertEqual(after, before)
        self.assertFalse(first.with_name(first.name + '.delete').exists())
        log = (self.cache / 'launcher.log').read_text(encoding='utf-8').splitlines()
        self.assertEqual(len([line for line in log if first.name in line]), 1, log)
        self.assert_clean_downloads()
        self.hold.unlink()
        self.exited(first)
        self.exited(second)
        self.drive('prune')
        self.assertFalse(first.exists())
        self.assertFalse(first.with_name(first.name + '.delete').exists())
        self.assertTrue((second / INSTALLER).is_file())
        self.drive('open')
        self.launched(b'two')

    def test_custom_storage_directory_persisted_and_validated(self):
        cfg_dir = self.dir / 'cfg'
        custom_dir = self.dir / 'custom-storage'
        run = subprocess.run([self.dir / 'driver.exe', self.exe, cfg_dir, 'config-roundtrip', custom_dir],
                             capture_output=True, env=self.env)
        self.assertEqual(run.returncode, 0, run.stderr)
        saved = json.loads((cfg_dir / 'launcher-settings.json').read_text(encoding='utf-8'))
        self.assertEqual(Path(saved['InstallRoot']).resolve(), custom_dir.resolve())


if __name__ == '__main__':
    unittest.main()
