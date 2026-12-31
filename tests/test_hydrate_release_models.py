"""Clean-runner stable model hydration, public ZIP parts, private overlays, their packer and package verification."""
from __future__ import annotations

import contextlib
import copy
import errno
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
from unittest.mock import patch
import zipfile

import hydrate_release_models as hydrate
import pack_release_overlays as packer


class ReleaseInventory(unittest.TestCase):
    def test_pinned_inputs_cover_the_packager_and_checkout(self):
        import build_release
        spec = json.loads(hydrate.SPEC.read_bytes())
        hydrate.validate(spec)
        self.assertEqual({r['path'].split('/')[1] for r in spec['files']}, set(build_release.RELEASE_MODELS))
        for row in spec['files']:
            if row['source'] == 'repo':
                with self.subTest(path=row['path']), (hydrate.ROOT / row['path']).open('rb') as src:
                    hydrate.check_file(src, row['size_bytes'], row['sha256'])

    def test_overlays_are_the_packers(self):
        spec = json.loads(hydrate.SPEC.read_bytes())
        self.assertEqual(hydrate.SPEC.read_bytes().replace(b'\r\n', b'\n'), packer.dump(spec).encode())
        self.assertLessEqual(set(packer.PACKS), {o['name'] for o in spec['overlays']})
        for row in spec['files']:
            name = row.get('overlay')
            self.assertEqual(packer.pack_of(row['path']), name if name in packer.PACKS else None, row['path'])


def archive(rows):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as z:
        for key, value in rows.items():
            z.writestr(key, value)
    return buf.getvalue()


def fingerprint(data):
    return {'size_bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


class Site(http.server.BaseHTTPRequestHandler):
    """The test site's /share/ route (Range: 206) over one file, on a line that drops: each request is cut after the
    next of `cuts` bytes (None: sent whole; the last one holds for the rest)."""
    data = b''
    cuts: list[int | None] = [None]
    ranges = True
    asked: list[str | None] = []

    def log_message(self, *args):
        pass

    def do_GET(self):
        asked = self.headers.get('Range')
        self.asked.append(asked)
        start = int(asked.removeprefix('bytes=').split('-')[0]) if asked and self.ranges else 0
        body = self.data[start:]
        cut = self.cuts.pop(0) if len(self.cuts) > 1 else self.cuts[0]
        self.send_response(206 if start else 200)
        if start:
            self.send_header('Content-Range', f'bytes {start}-{len(self.data) - 1}/{len(self.data)}')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body[:cut])   # HTTP/1.0: the connection closes here, short of Content-Length when cut


class Fetch(unittest.TestCase):
    DATA = bytes(range(256)) * 40
    URL = '/share/models/abcd/0/part-007'

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.target = Path(scratch.name) / 'part-007.partial'
        Site.data, Site.cuts, Site.ranges, Site.asked = self.DATA, [None], True, []
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Site)
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        self.addCleanup(server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(server.shutdown)
        for patched in (patch.object(hydrate, 'SITE', f'http://127.0.0.1:{server.server_port}'),
                        patch.object(hydrate.time, 'sleep')):
            patched.start()
            self.addCleanup(patched.stop)

    def fetch(self, digest=None):
        hydrate.fetch(self.URL, self.target, len(self.DATA), digest or hashlib.sha256(self.DATA).hexdigest())

    def test_cut_download_goes_on_where_it_stopped(self):
        Site.cuts = [3000, 2000, None]
        self.fetch()
        self.assertEqual(self.target.read_bytes(), self.DATA)
        self.assertEqual(Site.asked, [None, 'bytes=3000-', 'bytes=5000-'])

    def test_line_that_keeps_dropping_says_which_file_and_where(self):
        Site.cuts = [3000, 0]
        with self.assertRaisesRegex(OSError, r'part-007.*3,000.*10,240') as caught:
            self.fetch()
        self.assertIn(f'{hydrate.TRIES}', str(caught.exception))
        self.assertEqual(len(Site.asked), hydrate.TRIES)

    def test_opening_the_archive_reports_the_dropped_line(self):
        """The ZIP's end is read first, and zipfile turns an OSError there into 'File is not a zip file'."""
        Site.data = data = archive({'a.bin': bytes(range(256)) * 4})
        Site.cuts = [300, 0]
        base = '/share/models/abcd/0'
        spec = {**fingerprint(data), 'part_base_urls': [base], 'parts': [
            {'name': 'part-000', 'offset': 0, 'length': len(data), 'sha256': fingerprint(data)['sha256']}]}
        with hydrate.PinnedZip(spec, base, self.target.parent / 'parts') as stream:
            with self.assertRaisesRegex(OSError, 'part-000: download stopped at byte 300 of'):
                stream.open_zip()
            Site.cuts = [None]
            with stream.open_zip() as z:
                self.assertEqual(z.read('a.bin'), bytes(range(256)) * 4)

    def test_full_disk_is_not_a_dropped_line(self):
        full = OSError(errno.ENOSPC, 'No space left on device')
        with patch.object(hydrate.urllib.request.OpenerDirector, 'open', side_effect=full) as opened:
            with self.assertRaises(OSError) as caught:
                self.fetch()
        self.assertEqual((caught.exception.errno, opened.call_count), (errno.ENOSPC, 1))

    def test_next_run_goes_on_from_the_bytes_left(self):
        self.target.write_bytes(self.DATA[:4000])
        self.fetch()
        self.assertEqual(self.target.read_bytes(), self.DATA)
        self.assertEqual(Site.asked, ['bytes=4000-'])

    def test_damaged_bytes_left_are_downloaded_again(self):
        for left in (b'?' * 4000, b'?' * len(self.DATA), b'?' * (len(self.DATA) + 1)):
            with self.subTest(left=len(left)):
                self.target.write_bytes(left)
                self.fetch()
                self.assertEqual(self.target.read_bytes(), self.DATA)

    def test_whole_answer_to_a_range_replaces_the_bytes_left(self):
        Site.cuts, Site.ranges = [3000, None], False
        self.fetch()
        self.assertEqual(self.target.read_bytes(), self.DATA)

    def test_wrong_bytes_are_refused(self):
        with self.assertRaisesRegex(ValueError, 'part-007.*SHA-256'):
            self.fetch('0' * 64)
        self.assertEqual(len(Site.asked), 1)
        Site.data = self.DATA + b'extra'
        with self.assertRaisesRegex(ValueError, 'part-007'):
            self.fetch()


class Models(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.rows = {'models/a/repo': b'checked in', 'models/b/base': b'shared', 'models/c/extra': b'last', 'models/d/more': b'second overlay'}
        self.base = archive({'unused.bin': b'x' * 32768, 'bundle/models/b/base': self.rows['models/b/base']})
        self.overlays = {name: archive({path: self.rows[path]})
                         for name, path in (('one', 'models/c/extra'), ('two', 'models/d/more'))}
        self.chunk = 1024
        chunks = [self.base[i:i+self.chunk] for i in range(0, len(self.base), self.chunk)]
        self.base_url = '/share/models/abcd/0'
        self.private = {hydrate.overlay_url(fingerprint(data)['sha256']): data for data in self.overlays.values()}
        self.parts = {self.base_url + f'/part-{i:03d}': data for i, data in enumerate(chunks)}
        parts = [{'name': f'part-{i:03d}', 'offset': i*self.chunk, 'length': len(data),
                  'sha256': fingerprint(data)['sha256']} for i, data in enumerate(chunks)]
        src = [{'source': 'repo'}, {'source': 'shared', 'archive': 0, 'entry': 'bundle/models/b/base'}, 
               {'source': 'overlay', 'overlay': 'one'}, {'source': 'overlay', 'overlay': 'two'}]
        self.spec = {'schema': 2, 'base_version': 'abcd',
                     'archives': [{'name': 'base.zip', 'parts': parts, 'part_base_urls': [self.base_url],
                                   **fingerprint(self.base)}],
                     'overlays': [self.listed(name, data) for name, data in self.overlays.items()],
                     'files': [{'path': key, **fingerprint(value), **source} for (key,value),source in zip(self.rows.items(),src)]}
        repo = self.root / 'models/a/repo'
        repo.parent.mkdir(parents=True)
        repo.write_bytes(self.rows['models/a/repo'])
        (self.root / 'base.zip').write_bytes(self.base)
        self.local_overlays = self.root / 'overlays'
        self.local_overlays.mkdir()
        for name in self.overlays:
            self.local(name).write_bytes(self.overlays[name])
        self.output = self.root / 'build/models'

    @staticmethod
    def listed(name, data):
        return {'name': name, 'url': hydrate.overlay_url(fingerprint(data)['sha256']), **fingerprint(data)}

    def local(self, name):
        return self.local_overlays / (fingerprint(self.overlays[name])['sha256'] + '.zip')

    def test_edf41_fresh_install_resumes_and_publishes_verified_sources(self):
        import edf41src
        import export_edf41_assets
        import installer_edf41 as assets
        files = {name: b'asset-' + name.encode() for name in export_edf41_assets.wanted()}
        records = {name: {'size': len(data), 'sha256': fingerprint(data)['sha256'], 'source': [1, 2]}
                   for name, data in files.items()}
        manifest = json.dumps({'kind': edf41src.KIND, 'format': edf41src.FORMAT, 'files': records}).encode()
        packed = archive({'edf41/' + edf41src.MANIFEST: manifest,
                          **{'edf41/' + name: data for name, data in files.items()}})
        chunks = [packed[i:i+1024] for i in range(0, len(packed), 1024)]
        parts = [{'name': f'part-{i:03d}', 'offset': i*1024, 'length': len(chunk), 'sha256': fingerprint(chunk)['sha256']}
                 for i, chunk in enumerate(chunks)]
        spec = {**fingerprint(packed), 'parts': parts, 'part_base_urls': [self.base_url]}
        requests = []

        def fetch(url, path, length, digest):
            i = int(url.rsplit('-', 1)[-1])
            requests.append(i)
            block = chunks[i]
            if i == 0 and requests.count(i) == 1:
                block = bytes(len(block))
            with io.BytesIO(block) as src, path.open('wb') as dst:
                hydrate.check_file(src, length, digest, dst)

        with patch.object(assets, 'folder', return_value=self.root / 'assets'), \
                patch.object(assets, 'MANIFEST_SHA', fingerprint(manifest)['sha256']), \
                patch.object(assets, 'source', return_value=(spec, self.base_url)), \
                patch.object(hydrate, 'fetch', side_effect=fetch):
            self.assertIsNone(assets.cached())
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                assets.download('bundle')
            self.assertIsNone(assets.cached())
            # Preserve the verified central directory part but damage another saved part.
            damaged = self.root / 'assets/parts' / parts[-2]['name']
            damaged.write_bytes(bytes(parts[-2]['length']))
            dest = assets.download('bundle')
            self.assertEqual(requests.count(0), 2)
            self.assertEqual(requests.count(len(parts) - 1), 1)
            self.assertEqual(requests.count(len(parts) - 2), 2)
            self.assertEqual(export_edf41_assets.check(dest, full=True), [])
            before = list(requests)
            self.assertEqual(assets.cached(), dest)
            self.assertEqual(assets.download('bundle'), dest)
            self.assertEqual(requests, before)
            # A supplied pack missing a required map must not block automatic acquisition.
            partial = self.root / 'supplied'
            partial.mkdir()
            (partial / edf41src.MANIFEST).write_bytes(manifest)
            self.assertIsNone(assets.supplied(str(partial)))
            self.assertEqual((partial / edf41src.MANIFEST).read_bytes(), manifest)
            self.assertEqual(assets.supplied(dest), dest)
            # Replacing a file with different bytes of the same length invalidates prior
            # in-process verification, even if the original mtime is restored.
            for prefix in ('MAP/', 'SOUND/'):
                rel = next(name for name in files if name.startswith(prefix))
                path = Path(dest) / rel
                original = path.stat()
                replacement = path.with_suffix('.bad')
                replacement.write_bytes(bytes(len(files[rel])))
                os.utime(replacement, ns=(original.st_atime_ns, original.st_mtime_ns))
                replacement.replace(path)
                self.assertIsNone(assets.cached())
                self.assertEqual(assets.download('bundle'), dest)
                self.assertEqual(path.read_bytes(), files[rel])
                self.assertEqual(assets.cached(), dest)
            before = list(requests)
            with patch.object(assets.sys, '_MEIPASS', 'bundle', create=True):
                self.addCleanup(assets.subtitles.cache_clear)
                captions = {Path(k).name: v for k, v in files.items() if k.startswith('mods/Plugins/')}
                self.assertEqual(assets.subtitles(), captions)
                self.assertEqual(requests, before)
                assets.subtitles.cache_clear()
                (Path(dest) / edf41src.MANIFEST).unlink()
                self.assertEqual(assets.subtitles(), captions)
                self.assertGreater(len(requests), len(before))
                assets.subtitles.cache_clear()
                before = list(requests)
                self.assertEqual(assets.subtitles(), captions)
                self.assertEqual(requests, before)

    def test_edf41_pack_zip_is_what_the_installer_reads(self):
        """export_edf41_assets --zip: the same bytes each time, an index PinnedZip and the pins' path take; and the committed
        index is the one installer_edf41 pins."""
        import edf41src
        import export_edf41_assets
        import installer_edf41 as assets
        pack = self.root / 'pack'
        files = {name: b'asset-' + name.encode() for name in export_edf41_assets.wanted()}
        for name, data in files.items():
            (pack / name).parent.mkdir(parents=True, exist_ok=True)
            (pack / name).write_bytes(data)
        (pack / export_edf41_assets.README).write_text('x')
        manifest = json.dumps({'kind': edf41src.KIND, 'format': edf41src.FORMAT, 'files': {
            name: {'size': len(data), 'sha256': fingerprint(data)['sha256'], 'source': [1, 2]}
            for name, data in files.items()}}).encode()
        (pack / edf41src.MANIFEST).write_bytes(manifest)
        with patch.object(export_edf41_assets, 'PART', 1024):
            index, digest = export_edf41_assets.pack_zip(str(pack), str(self.root / 'one.zip'))
            again, _ = export_edf41_assets.pack_zip(str(pack), str(self.root / 'two.zip'))
        self.assertEqual((again['sha256'], again['parts']), (index['sha256'], index['parts']))
        self.assertEqual(digest, fingerprint(manifest)['sha256'])
        packed = (self.root / 'one.zip').read_bytes()
        (self.root / assets.INDEX).write_text(json.dumps(index), encoding='utf-8')
        with patch.object(assets, 'MANIFEST_SHA', digest), patch.object(assets, 'ARCHIVE_SHA', index['sha256']):
            read, base = assets.source(str(self.root))

            def fetch(url, path, length, sha):
                at = index['parts'][int(url.rsplit('-', 1)[-1])]['offset']
                with io.BytesIO(packed[at:at + length]) as src, path.open('wb') as dst:
                    hydrate.check_file(src, length, sha, dst)

            with patch.object(hydrate, 'fetch', side_effect=fetch), \
                    hydrate.PinnedZip(read, base, self.root / 'fetched') as stream, zipfile.ZipFile(stream) as z:
                self.assertEqual(assets._manifest(z), manifest)
                self.assertEqual({n[len('edf41/'):]: z.read(n) for n in z.namelist()[2:]}, files)
        (self.root / assets.INDEX).write_bytes((hydrate.ROOT / 'data/edf41-asset-pack.json').read_bytes())
        committed, base = assets.source(str(self.root))
        hydrate.PinnedZip(committed, base, self.root / 'committed')

    def test_public_parts_and_private_scope(self):
        calls = []
        routes = {**self.parts, **self.private}
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(req):
                calls.append((req.path, req.headers.get('Authorization')))
                if req.path not in routes:
                    req.send_error(404)
                    return
                payload = routes[req.path]
                req.send_response(200)
                req.send_header('Content-Length', str(len(payload)))
                req.end_headers()
                req.wfile.write(payload)

            def log_message(self, *args):
                pass
        with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server, contextlib.ExitStack() as stack:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            stack.callback(thread.join)
            stack.callback(server.shutdown)
            stack.enter_context(patch.dict(os.environ, EDF6_MODEL_INPUT_TOKEN='fixture'))
            stack.enter_context(patch.object(hydrate, 'SITE', f'http://127.0.0.1:{server.server_port}'))
            hydrate.hydrate(self.spec, self.root, self.output)
        for name, data in self.rows.items():
            self.assertEqual((self.output.parent / name).read_bytes(), data)
        self.assertEqual([(p, auth) for p, auth in calls if auth], [(p, 'Bearer fixture') for p in self.private])
        self.assertGreater(len(calls), 1)
        self.assertLess(len(calls), len(self.parts))

    def test_tampered_input_leaves_no_partial_tree(self):
        def restore():
            hydrate.hydrate(self.spec, self.root, self.output, self.root, self.local_overlays)
        for name in self.overlays:
            self.local(name).write_bytes(self.overlays[name] + b'corrupt')
            with self.subTest(name), self.assertRaisesRegex(ValueError, 'SHA-256'):
                restore()
            self.local(name).unlink()
            with self.subTest(name), self.assertRaises(FileNotFoundError):
                restore()
            self.local(name).write_bytes(self.overlays[name])
            self.assertEqual(os.listdir(self.output.parent), [])
        restore()
        self.assertEqual({p.relative_to(self.output.parent).as_posix(): p.read_bytes()
                          for p in self.output.rglob('*') if p.is_file()}, self.rows)

    def test_a_path_is_in_one_private_zip(self):
        # The second ZIP also carries the first one's file; its own hash is the pinned one.
        self.overlays['two'] = archive({p: self.rows[p] for p in ('models/c/extra', 'models/d/more')})
        self.local('two').write_bytes(self.overlays['two'])
        self.spec['overlays'][1] = self.listed('two', self.overlays['two'])
        with self.assertRaisesRegex(ValueError, 'two does not hold exactly'):
            hydrate.hydrate(self.spec, self.root, self.output, self.root, self.local_overlays)
        self.assertFalse(self.output.exists())
        self.spec['files'].append({**self.spec['files'][2], 'overlay': 'two'})
        with self.assertRaisesRegex(ValueError, 'duplicate release model'):
            hydrate.validate(self.spec)

    def test_packer_repeats_its_bytes_and_check_sees_changes(self):
        models, out, manifest = self.root / 'src', self.root / 'out', self.root / 'manifest.json'
        new = {'models/w/big.bin': b'terrain', 'models/w/sub/a.txt': b'tree'}
        for path, data in new.items():
            file = models / path.removeprefix('models/')
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(data)
        manifest.write_text(packer.dump(self.spec), encoding='utf-8')

        def run(*args):
            with contextlib.redirect_stdout(io.StringIO()):
                return packer.main([*args, '--out', str(out), '--models', str(models)])

        with patch.object(hydrate, 'SPEC', manifest), \
                patch.object(packer, 'PACKS', {'terrain': ('models/w/*.bin',), 'trees': ('models/w/sub/*',)}):
            self.assertEqual(run('--check'), 1)
            self.assertEqual(list(out.iterdir()), [])
            self.assertEqual(run(), 0)
            first, zips = manifest.read_bytes(), {p.name: p.read_bytes() for p in out.iterdir()}
            self.assertEqual(len(zips), 2)
            os.utime(models / 'w/big.bin', (1, 1))
            self.assertEqual((run(), run('--check')), (0, 0))
            self.assertEqual(manifest.read_bytes(), first)
            self.assertEqual({p.name: p.read_bytes() for p in out.iterdir()}, zips)
            spec = json.loads(first)
            self.assertEqual(spec['overlays'][:2], self.spec['overlays'])
            for name in self.overlays:
                (out / self.local(name).name).write_bytes(self.overlays[name])
            hydrate.hydrate(spec, self.root, self.output, self.root, out)
            for path, data in {**self.rows, **new}.items():
                self.assertEqual((self.output.parent / path).read_bytes(), data)
            (models / 'w/sub/a.txt').write_bytes(b'moved')
            self.assertEqual(run('--check'), 1)
            self.assertEqual(manifest.read_bytes(), first)
            self.assertEqual(run(), 0)
            changed = json.loads(manifest.read_bytes())['overlays']
            self.assertEqual([a == b for a, b in zip(changed, spec['overlays'])], [True, True, True, False])
            with patch.object(hydrate, 'OVERLAY_LIMIT', 50), self.assertRaisesRegex(ValueError, 'over 50:'):
                run()
            (models / 'w/stray').write_bytes(b'')
            with self.assertRaisesRegex(ValueError, 'in no overlay'):
                run()

    def test_public_part_corruption_is_detected_before_zip_parsing(self):
        local = self.root / 'parts'
        last = dict(self.spec['archives'][0]['parts'][-1])
        def broken(url, path, length, digest):
            self.assertEqual(digest, last['sha256'])
            with io.BytesIO(b'?' * length) as value, path.open('wb') as target:
                hydrate.check_file(value, length, digest, target)
        with hydrate.PinnedZip(self.spec['archives'][0], self.base_url, local) as stream, \
                patch.object(hydrate, 'fetch', side_effect=broken):
            stream.seek(-22, 2)
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                stream.read()
            self.assertFalse((local / last['name']).exists())

    def test_rejects_unexpected_source_paths(self):
        for field in ('path', 'entry'):
            bad = copy.deepcopy(self.spec)
            bad['files'][1][field] = '../outside'
            with self.assertRaises(ValueError):
                hydrate.validate(bad)
        bad = copy.deepcopy(self.spec)
        bad['overlays'][1]['url'] = 'https://other.invalid/private'
        with self.assertRaises(ValueError):
            hydrate.validate(bad)

    def test_rejects_inconsistent_private_zips(self):
        first = self.spec['overlays'][0]
        for change in (lambda s: s['overlays'].append(dict(first)),                       # same name
                       lambda s: s['overlays'].append({**first, 'name': 'again'}),        # same ZIP
                       lambda s: s['overlays'].pop(),                                     # a file's ZIP is not listed
                       lambda s: s['files'].pop(),                                        # a ZIP without files
                       lambda s: s['files'][2].pop('overlay'),
                       lambda s: s['overlays'][0].update(size_bytes=hydrate.OVERLAY_LIMIT + 1)):
            bad = copy.deepcopy(self.spec)
            change(bad)
            with self.assertRaises(ValueError):
                hydrate.validate(bad)

    def test_packed_folders_use_the_original_pinned_hashes(self):
        release = self.root / 'packed.zip'
        rows = dict(self.rows)
        data = rows.pop('models/a/repo')
        rows['models/a.afmodels'] = archive({'repo': data})
        release.write_bytes(archive(rows))
        hydrate.check_zip(self.spec, release)
        for bad in ({'repo': b'changed'}, {'../repo': data}, {'repo': data, 'extra': b''}):
            rows['models/a.afmodels'] = archive(bad)
            release.write_bytes(archive(rows))
            with self.assertRaises(ValueError):
                hydrate.check_zip(self.spec, release)

    def test_final_package_requires_exact_names_and_bytes(self):
        release = self.root / 'release.zip'
        release.write_bytes(archive({'setup.exe': b'exe', **self.rows}))
        hydrate.check_zip(self.spec, release)
        for modified in ({**self.rows, 'models/z/bad': b''}, {**self.rows, 'models/a/repo': b'bad'},
                         {'models/c/extra': self.rows['models/c/extra']}):
            release.write_bytes(archive(modified))
            with self.assertRaises(ValueError):
                hydrate.check_zip(self.spec, release)


if __name__ == '__main__':
    unittest.main()
