"""Exercise the actual bootstrapper transfer code against two local HTTP sources."""
import concurrent.futures
import hashlib
import http.server
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import unittest


SOURCE = Path(__file__).resolve().parents[1] / 'tools/player_launcher/SegmentTransfer.cs'
HARNESS = """
using System;
using System.IO;
using System.Linq;
class TransferTest {
    static int Main(string[] a) {
        var parts = File.ReadAllLines(a[4]).Select(s => s.Split(' ')).Select(v =>
            new DownloadPart {Offset=long.Parse(v[0]), Length=long.Parse(v[1]), Sha256=v[2]}).ToList();
        try {
            if (a.Length == 6) {
                SegmentTransfer.GetPart(null, a[0]+"/split.zip", 6, parts[6], 2147483648L, a[2]);
                return 0;
            }
            SegmentTransfer.Fetch(a[0]+"/cf", a[0]+"/github", parts.Sum(p=>p.Length), a[3], parts,
                                  a[1], a[2], null);
            return 0;
        } catch (Exception e) { Console.Error.WriteLine(e.Message); return 1; }
    }
}
"""


@unittest.skipUnless(os.name == 'nt', 'Windows player bootstrapper')
class LauncherSegments(unittest.TestCase):
    def test_resume_bad_part_mirror_and_final_digest(self):
        chunks = [bytes([i]) * 65536 for i in range(7)]
        package = b''.join(chunks)
        digest = hashlib.sha256(package).hexdigest()
        unavailable = {3}
        corrupt_cf = {2}
        bad_range = set()
        requests = []
        split_requests = []
        lock = threading.Lock()

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                split = self.path == '/split.zip.part-006'
                github = self.path == '/github'
                interval = self.headers.get('Range')
                if split and interval:
                    self.send_error(416)
                    return
                if split:
                    split_requests.append(self.path)
                if github:
                    start, end = map(int, interval.removeprefix('bytes=').split('-'))
                    index = start // len(chunks[0])
                else:
                    index = int(self.path.split('-')[-1])
                with lock:
                    requests.append((index, github))
                if index in unavailable:
                    self.send_error(503)
                    return
                body = chunks[index]
                self.send_response(206 if github else 200)
                if github:
                    span = f'{start}-{end}/{len(package)}' if index not in bad_range else '0-0/1'
                    self.send_header('Content-Range', 'bytes ' + span)
                elif index in corrupt_cf:
                    body = b'x' * len(body)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        with tempfile.TemporaryDirectory() as scratch, http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
            root = Path(scratch)
            target = root / 'install.zip'
            target.write_bytes(b'previous verified release')
            manifest = root / 'parts'
            manifest.write_text(''.join(f'{i * len(c)} {len(c)} {hashlib.sha256(c).hexdigest()}\n'
                                        for i, c in enumerate(chunks)), encoding='ascii')
            main = root / 'Harness.cs'
            main.write_text(HARNESS, encoding='ascii')
            compiler = Path(os.environ['WINDIR']) / 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
            exe = root / 'test.exe'
            subprocess.run([compiler, '/nologo', '/warnaserror+', f'/out:{exe}', SOURCE, main], check=True)
            cmd = [str(exe), f'http://127.0.0.1:{server.server_port}', str(root / 'cache'), str(target), digest, str(manifest)]
            with concurrent.futures.ThreadPoolExecutor(1) as pool:
                service = pool.submit(server.serve_forever)
                try:
                    self.assertNotEqual(subprocess.run(cmd).returncode, 0)
                    self.assertEqual(target.read_bytes(), b'previous verified release')
                    kept = {int(p.stem) for p in (root / 'cache' / digest).glob('*.part')}
                    self.assertTrue(kept)
                    unavailable.clear()
                    # Simulate damaged local storage, then a mirror returning the wrong range.
                    victim = min(kept)
                    (root / 'cache' / digest / f'{victim:03d}.part').write_bytes(b'broken')
                    corrupt_cf.add(victim)
                    bad_range.add(victim)
                    requests.clear()
                    self.assertNotEqual(subprocess.run(cmd).returncode, 0)
                    self.assertEqual(target.read_bytes(), b'previous verified release')
                    self.assertFalse({i for i, _ in requests} & (kept - {victim}))
                    bad_range.clear()
                    self.assertEqual(subprocess.run(cmd).returncode, 0)
                    self.assertIn((victim, True), requests)
                    self.assertEqual(target.read_bytes(), package)
                    requests.clear()
                    self.assertEqual(subprocess.run(cmd).returncode, 0)
                    self.assertEqual(requests, [])
                    cmd[4] = 'a' * 64
                    self.assertNotEqual(subprocess.run(cmd).returncode, 0)
                    self.assertEqual(target.read_bytes(), package)
                    single = root / 'split.part'
                    split_cmd = cmd.copy()
                    split_cmd[3] = str(single)
                    self.assertEqual(subprocess.run(split_cmd + ['split']).returncode, 0)
                    self.assertEqual(single.read_bytes(), chunks[6])
                    self.assertEqual(split_requests, ['/split.zip.part-006'])
                finally:
                    server.shutdown()
                    service.result()


if __name__ == '__main__':
    unittest.main()
