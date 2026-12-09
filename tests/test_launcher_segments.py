"""Exercise the bootstrapper's chunked, incremental update code (C# sources) against local HTTP mirrors."""
import concurrent.futures
import hashlib
import http.server
import json
import os
from pathlib import Path
import random
import subprocess
import tempfile
import threading
import unittest
import zipfile

import release_index


ROOT = Path(__file__).resolve().parents[1]
SOURCES = [ROOT / 'tools/player_launcher' / name for name in ('Release.cs', 'SegmentTransfer.cs', 'InstallerStore.cs')]
INSTALLER = 'EDF6VehicleCrew安装器.exe'
HARNESS = """
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
class TransferTest {
    static List<DownloadPart> Ranges(string path) {
        return File.ReadAllLines(path).Select(s => s.Split(' ')).Select(v =>
            new DownloadPart {Offset=long.Parse(v[0]), Length=long.Parse(v[1]), Sha256=v[2]}).ToList();
    }
    static int Main(string[] a) {
        try {
            if (a[0] == "install") {
                var release = Release.ParseForChannel(File.ReadAllText(a[2]), ReleaseChannel.Debug);
                var store = new InstallerStore(a[1]);
                long need = -1;
                var next = store.InstallFrom(release, a[3], a[4], (done, total) => { need = total; }, null);
                store.ActivateForChannel(next, ReleaseChannel.Debug);
                store.Prune();
                Console.WriteLine(need);
                return 0;
            }
            SegmentTransfer.Fetch(null, a[1], long.Parse(a[3]), Ranges(a[4]), Ranges(a[5]), a[2], null);
            return 0;
        } catch (Exception e) { Console.Error.WriteLine(e); return 1; }
    }
}
"""


def blob(seed, size):
    return random.Random(seed).randbytes(size)


def splice(data, at, size, seed):
    return data[:at] + blob(seed, size) + data[at + size:]


def synthetic(start, end):
    """Bytes [start, end] of the fake >2 GiB package."""
    return bytes((p * 131 + 7) & 0xFF for p in range(start, end + 1))


@unittest.skipUnless(os.name == 'nt', 'Windows player bootstrapper')
class LauncherSegments(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.dir = Path(scratch.name)
        self.packages = {}
        self.cf_down = False
        self.corrupt = {}       # chunk ZIP offset -> length, damaged by every mirror
        self.corrupt_cf = {}    # damaged by Cloudflare only
        self.requests = []      # (mirror, start, end, served)
        lock = threading.Lock()
        test = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                start, end = map(int, self.headers['Range'].removeprefix('bytes=').split('-'))
                mirror, name = self.path.strip('/').split('/', 1) if '/' in self.path.strip('/') else ('big', self.path)
                served = mirror != 'cf' or not test.cf_down
                with lock:
                    test.requests.append((mirror, start, end, served))
                if not served:
                    self.send_error(503)
                    return
                if mirror == 'big':
                    part = int(name.rsplit('-', 1)[1])
                    base, size = test.big_parts[part]
                    body, total = synthetic(base + start, base + end), size
                else:
                    raw = test.packages[name]
                    body, total = bytearray(raw[start:end + 1]), len(raw)
                    damaged = {**test.corrupt, **(test.corrupt_cf if mirror == 'cf' else {})}
                    for at, length in damaged.items():
                        for p in range(max(at, start), min(at + length, end + 1)):
                            body[p - start] ^= 0xFF
                self.send_response(206)
                self.send_header('Content-Range', f'bytes {start}-{end}/{total}')
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(bytes(body))

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        pool = concurrent.futures.ThreadPoolExecutor(1)
        service = pool.submit(self.server.serve_forever)

        def stop():
            self.server.shutdown()
            service.result()
            pool.shutdown()
            self.server.server_close()
        self.addCleanup(stop)
        self.base = f'http://127.0.0.1:{self.server.server_port}'
        main = self.dir / 'Harness.cs'
        main.write_text(HARNESS, encoding='ascii')
        framework = Path(os.environ['WINDIR']) / 'Microsoft.NET/Framework64/v4.0.30319'
        self.exe = self.dir / 'test.exe'
        subprocess.run([framework / 'csc.exe', '/nologo', '/warnaserror+', '/codepage:65001', f'/out:{self.exe}',
                        '/reference:' + str(framework / 'System.Web.Extensions.dll'), *SOURCES, main], check=True)
        self.root = self.dir / 'root'

    def package(self, version, files):
        zpath = self.dir / f'EDF6VehicleCrew-{version}.zip'
        with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_STORED) as z:
            for name, data in files.items():
                z.writestr(name, data)
        pointer = release_index.append(zpath)
        raw = zpath.read_bytes()
        self.packages[version] = raw
        index = json.loads(raw[pointer['offset']:pointer['offset'] + pointer['size']])
        parts = [dict(name=f'part-{i:03d}', offset=o, length=len(raw[o:o + 65536]),
                      sha256=hashlib.sha256(raw[o:o + 65536]).hexdigest())
                 for i, o in enumerate(range(0, len(raw), 65536))]
        manifest = self.dir / f'{version}.json'
        manifest.write_text(json.dumps(dict(slot='installer-debug', version=version, index=pointer, files=[dict(
            name=zpath.name, size_bytes=len(raw), sha256=hashlib.sha256(raw).hexdigest(), parts=parts)])),
                            encoding='ascii')
        return manifest, pointer, index

    @staticmethod
    def chunks(index):
        """{sha256: (ZIP offset, length)} of every chunk, first occurrence."""
        out = {}
        for member in index['members']:
            at = member['offset']
            for c in member['chunks']:
                out.setdefault(c['sha256'], (at, c['length']))
                at += c['length']
        return out

    def install(self, version, manifest):
        self.requests.clear()
        run = subprocess.run([self.exe, 'install', self.root, manifest, f'{self.base}/cf/{version}',
                              f'{self.base}/gh/{version}'], capture_output=True, text=True)
        return run

    def served(self, mirror=None):
        return sum(e - s + 1 for m, s, e, ok in self.requests if ok and (mirror is None or m == mirror))

    def active(self):
        return self.root / json.loads((self.root / 'active-debug.json').read_bytes())['Folder']

    def assert_installed(self, files, pointer, version):
        folder = self.active()
        self.assertTrue(folder.name.startswith(version + '-'))
        for name, data in files.items():
            self.assertEqual((folder / name).read_bytes(), data, name)
        raw = self.packages[version]
        self.assertEqual((folder / '.edf6-index.json').read_bytes(),
                         raw[pointer['offset']:pointer['offset'] + pointer['size']])
        self.assertEqual(sorted(p.name for p in self.root.iterdir() if p.is_dir()), sorted(['downloads', folder.name]))

    def test_incremental_update_resume_and_mirror_fallback(self):
        exe1 = blob(1, 3 << 20)
        v1 = {INSTALLER: exe1, 'models/a.bin': blob(2, 2 << 20), 'models/b.txt': b'b1' * 1000, 'docs/r.txt': b'r'}
        m1, p1, i1 = self.package('1.0.0-build.aaaaaaa', v1)
        # First install, Cloudflare down: everything (index + every chunk once) comes from GitHub.
        self.cf_down = True
        run = self.install('1.0.0-build.aaaaaaa', m1)
        self.assertEqual(run.returncode, 0, run.stderr)
        chunks1 = self.chunks(i1)
        whole = sum(n for _, n in chunks1.values())
        self.assertEqual(int(run.stdout), whole)
        self.assertEqual(self.served('gh'), p1['size'] + whole)
        self.assertTrue(any(m == 'cf' for m, *_ in self.requests))
        self.assert_installed(v1, p1, '1.0.0-build.aaaaaaa')
        self.cf_down = False

        # A small edit inside the EXE and a changed text file: only their new chunks are requested.
        v2 = dict(v1, **{INSTALLER: splice(exe1, 1536 << 10, 4096, 3), 'models/b.txt': b'b2' * 1000})
        m2, p2, i2 = self.package('1.0.0-build.bbbbbbb', v2)
        chunks2 = self.chunks(i2)
        need2 = {h: v for h, v in chunks2.items() if h not in chunks1}
        self.assertTrue(need2)
        run = self.install('1.0.0-build.bbbbbbb', m2)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(int(run.stdout), sum(n for _, n in need2.values()))
        self.assertLess(int(run.stdout), whole // 2)
        self.assertEqual(self.served(), p2['size'] + int(run.stdout))
        unchanged = next(m for m in i2['members'] if m['name'] == 'models/a.bin')
        for _, s, e, _ in self.requests:
            self.assertTrue(e < unchanged['offset'] or s >= unchanged['offset'] + unchanged['size'])
        self.assert_installed(v2, p2, '1.0.0-build.bbbbbbb')

        # One chunk arrives damaged from both mirrors: nothing is activated, every other verified chunk is kept.
        v3 = dict(v2, **{INSTALLER: splice(splice(v2[INSTALLER], 100 << 10, 4096, 4), (3 << 20) - 8192, 4096, 5),
                         'models/a.bin': splice(v2['models/a.bin'], 1 << 20, 4096, 6)})
        m3, p3, i3 = self.package('1.0.0-build.ccccccc', v3)
        exe3 = next(m for m in i3['members'] if m['name'] == INSTALLER)
        need3 = {h: v for h, v in self.chunks(i3).items() if h not in chunks2}
        bad = max((h for h, (at, _) in need3.items() if at < exe3['offset'] + exe3['size']), key=lambda h: need3[h][0])
        self.assertGreater(len(need3), 2)
        self.corrupt = {need3[bad][0]: need3[bad][1]}
        before = (self.root / 'active-debug.json').read_bytes()
        run = self.install('1.0.0-build.ccccccc', m3)
        self.assertNotEqual(run.returncode, 0)
        self.assertEqual((self.root / 'active-debug.json').read_bytes(), before)
        self.assertFalse(any(p.name.startswith('1.0.0-build.ccccccc') for p in self.root.iterdir()))
        self.assertFalse((self.root / 'staging').exists())
        cache = self.root / 'downloads' / 'chunks'
        self.assertEqual({p.name for p in cache.iterdir()}, (set(need3) - {bad}) | {p3['sha256']})
        self.assertEqual(sum(1 for m, s, e, _ in self.requests if s <= need3[bad][0] <= e), 4)

        # Resume: only the missing chunk; Cloudflare still damages it, so GitHub's copy is the one kept.
        self.corrupt, self.corrupt_cf = {}, {need3[bad][0]: need3[bad][1]}
        run = self.install('1.0.0-build.ccccccc', m3)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(int(run.stdout), need3[bad][1])
        self.assertEqual(self.served('gh'), need3[bad][1])
        self.assertEqual(self.served('cf'), need3[bad][1])
        self.assert_installed(v3, p3, '1.0.0-build.ccccccc')
        self.assertEqual([p.name for p in (self.root / 'downloads').iterdir()], ['lock'])

    def test_split_github_package_uses_part_local_ranges(self):
        split = (1 << 31) - 50
        total = (1 << 31) + 1000
        self.big_parts = [(0, split), (split, total - split)]
        parts = self.dir / 'parts'
        parts.write_text(''.join(f'{o} {n} {"0" * 64}\n' for o, n in self.big_parts), encoding='ascii')
        start, length = (1 << 31) - 100, 200
        data = synthetic(start, start + length - 1)
        digest = hashlib.sha256(data).hexdigest()
        chunks = self.dir / 'chunks'
        chunks.write_text(f'{start} {length} {digest}\n', encoding='ascii')
        cache = self.dir / 'cache'
        run = subprocess.run([self.exe, 'split', f'{self.base}/big.zip', cache, str(total), parts, chunks],
                             capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual((cache / digest).read_bytes(), data)
        self.assertEqual(sorted((s, e) for _, s, e, _ in self.requests), [(0, 149), (split - 50, split - 1)])


if __name__ == '__main__':
    unittest.main()
