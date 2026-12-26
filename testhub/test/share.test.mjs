// node --test test/share.test.mjs  (Node 22.5+: node:sqlite)
// The public download page's side of the worker (src/share.js): parts uploaded with their hash, the publish of a
// version with one or more files (the model pack's ...-1of2 / -2of2 zips), Range reads, the whole-file stream, pruning,
// and fushi.moe's page code (public/*.mjs) downloading through all of it.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { d1 } from './d1.mjs';
import worker from '../src/worker.js';
import { parseRange } from '../src/share.js';
import { createMemorySink } from '../public/chunked-download.mjs';
import { downloadPack, preferredPartBaseUrl, validatePackManifest } from '../public/pack-download.mjs';

const hexOf = (buf) => [...new Uint8Array(buf)].map((b) => b.toString(16).padStart(2, '0')).join('');
const sha256 = async (bytes) => hexOf(await crypto.subtle.digest('SHA-256', bytes));

// R2 as share.js uses it: head / get (with range) / put (sha256 checked, If-None-Match) / list / delete (one or many).
function r2() {
  const objects = new Map();
  const meta = (key, v) => ({ key, size: v.bytes.length, httpEtag: '"' + v.sha + '"', checksums: { sha256: Buffer.from(v.sha, 'hex') } });
  return {
    objects,
    async head(key) { const v = objects.get(key); return v ? meta(key, v) : null; },
    async get(key, opts = {}) {
      const v = objects.get(key);
      if (!v) return null;
      const r = opts.range;
      const bytes = r ? v.bytes.slice(r.offset, r.offset + r.length) : v.bytes;
      return { ...meta(key, v), body: new Response(bytes).body };
    },
    async put(key, data, options = {}) {
      const bytes = new Uint8Array(typeof data === 'string' ? new TextEncoder().encode(data) : await new Response(data).arrayBuffer());
      const sha = await sha256(bytes);
      if (options.sha256 && options.sha256 !== sha) throw new Error('put: sha256 mismatch');
      if (options.onlyIf?.get('If-None-Match') === '*' && objects.has(key)) return null;
      const match = options.onlyIf?.get('If-Match');
      if (match && (!objects.has(key) || meta(key, objects.get(key)).httpEtag !== match)) return null;
      objects.set(key, { bytes, sha });
      return meta(key, objects.get(key));
    },
    // Pages of `limit` (R2: 1000), so a listing longer than one page is followed by its cursor.
    async list({ prefix, cursor, limit = 1000 }) {
      const keys = [...objects.keys()].filter((k) => k.startsWith(prefix)).sort();
      const at = Number(cursor || 0);
      const page = keys.slice(at, at + limit);
      const truncated = at + limit < keys.length;
      return { objects: page.map((key) => meta(key, objects.get(key))), truncated, cursor: truncated ? String(at + limit) : undefined };
    },
    async delete(keys) { for (const k of [].concat(keys)) objects.delete(k); },
  };
}

const env = () => ({
  ACCOUNTS: 'alice:pw:tester,dev:pw:dev', SESSION_SECRET: 's', DB: d1(), FILES: r2(),
  ASSETS: { fetch: (req) => new Response('asset ' + new URL(req.url).pathname) },
});
const call = (e, path, { user, method = 'GET', data, raw, headers = {} } = {}) => worker.fetch(new Request('https://edf6.test' + path, {
  method,
  headers: {
    ...(user ? { authorization: 'Basic ' + btoa(user + ':pw') } : {}),
    ...(data ? { 'content-type': 'application/json' } : {}),
    ...(raw ? { 'content-length': String(raw.length) } : {}),
    ...headers,
  },
  body: data ? JSON.stringify(data) : raw,
  duplex: 'half',
}), e);

// What tools/testhub.py share does: cut each file, upload each part with its hash, then one publish for all of them.
// `zips`: one Uint8Array, or a list of [name, Uint8Array].
async function share(e, zips, version, partSize, name = 'EDF6-AllForces+CoopFix-test.zip', slot = 'models') {
  const files = [];
  const list = zips instanceof Uint8Array ? [[name, zips]] : zips;
  for (const [k, [fname, zip]] of list.entries()) {
    const parts = [];
    for (let n = 0, at = 0; at < zip.length; n++, at += partSize) {
      const data = zip.slice(at, at + partSize);
      const part = { name: `part-${String(n).padStart(3, '0')}`, offset: at, length: data.length, sha256: await sha256(data) };
      const res = await call(e, `/api/share/part?slot=${slot}&version=${version}&file=${k}&name=${part.name}&sha256=${part.sha256}`, { user: 'dev', method: 'PUT', raw: data });
      assert.equal(res.status, 200, await res.clone().text());
      parts.push(part);
    }
    files.push({ name: fname, size_bytes: zip.length, sha256: await sha256(zip), parts });
  }
  const data = { slot, version, notes: '说明', files };
  if (slot === 'installer' || slot === 'installer-debug') data.index = await indexOf(list[0][1]);
  return call(e, '/api/share/publish', { user: 'dev', method: 'POST', data });
}

// The installer ZIP's file index pointer (pylib/release_index.py): here simply its first bytes.
const indexOf = async (zip) => ({ offset: 0, size: Math.min(4, zip.length), sha256: await sha256(zip.slice(0, 4)) });

const zipOf = (n, seed = 31) => new Uint8Array(n).map((_, i) => (i * seed + (i >> 8)) & 255);
const setupBytes = zipOf(12, 47);
const releaseFiles = (v, zip) => [[`EDF6VehicleCrew-${v}.zip`, zip], ['EDF6AllForces-Setup.exe', setupBytes]];

test('CI-only inputs require their scoped reader token and pin only their immutable public base', async () => {
  const e = env(), zip = zipOf(16), sha = await sha256(zip);
  const path = `/api/ci/release-models/${sha}.zip`;
  await e.FILES.put(`ci/release-models/${sha}.zip`, zip);
  assert.equal((await call(e, path)).status, 401);
  assert.equal((await call(e, path, { user: 'alice' })).status, 401);
  const headers = { authorization: 'Bearer private-fixture' };
  assert.equal((await call(e, path, { headers })).status, 403);
  e.EDF6_MODEL_INPUT_TOKEN = 'private-fixture';
  assert.equal((await call(e, '/api/decisions', { headers })).status, 401);
  const good = await call(e, path, { headers });
  assert.equal(good.headers.get('cache-control'), 'private, no-store');
  assert.deepEqual(new Uint8Array(await good.arrayBuffer()), zip);
  assert.equal((await call(e, path, { method: 'HEAD', headers })).headers.get('content-length'), '16');
  const publish = (v) => share(e, zip, v, 32, 'models.zip', 'models');
  assert.equal((await publish('pinned')).status, 200);
  await e.FILES.put('ci/release-models/pins/pinned', 'needed for CI');
  assert.equal((await publish('old')).status, 200);
  assert.equal((await publish('new')).status, 200);
  assert.equal((await call(e, '/share/models/pinned/0/part-000')).status, 200);
  assert.equal((await call(e, '/share/models/old/0/part-000')).status, 404);
  assert.equal((await (await call(e, '/share/models/manifest.json')).json()).version, 'new');
});

test('CI-only coop assets require their own scoped reader token and stay isolated from release-models', async () => {
  const e = env(), zip = zipOf(24, 53), sha = await sha256(zip);
  const path = `/api/ci/coop-assets/${sha}.zip`;
  await e.FILES.put(`ci/coop-assets/${sha}.zip`, zip);
  e.EDF6_MODEL_INPUT_TOKEN = 'model-token';
  assert.equal((await call(e, path)).status, 401);
  assert.equal((await call(e, path, { headers: { authorization: 'Bearer model-token' } })).status, 403);
  e.EDF6COOP_ASSETS_TOKEN = 'coop-token';
  const headers = { authorization: 'Bearer coop-token' };
  assert.equal((await call(e, `/api/ci/release-models/${sha}.zip`, { headers })).status, 403);
  assert.equal((await call(e, '/api/decisions', { headers })).status, 401);
  const good = await call(e, path, { headers });
  assert.equal(good.status, 200);
  assert.equal(good.headers.get('cache-control'), 'private, no-store');
  assert.deepEqual(new Uint8Array(await good.arrayBuffer()), zip);
  assert.equal((await call(e, path, { method: 'HEAD', headers })).headers.get('content-length'), '24');
});

test('stable installer requires a matching release zip, repeats safely and preserves the previous download and staged parts', async () => {
  const e = env(), zip = zipOf(32), hash = await sha256(zip);
  const path = (version) => `/api/share/part?slot=installer&version=${version}&file=0&name=part-000&sha256=${hash}`;
  const publish = (v) => share(e, releaseFiles(v, zip), v, 64, '', 'installer');
  const latest = async () => (await call(e, '/share/installer/manifest.json')).json();
  assert.equal((await call(e, '/download/installer.exe')).status, 404);
  for (const v of ['nightly', 'v1.2.3', '1.02.3', '1.2', '1.2.3-rc.1']) {
    assert.equal((await call(e, path(v), { user: 'dev', method: 'PUT', raw: zip })).status, 400);
  }
  assert.equal((await call(e, path('1.2.3').replace('file=0', 'file=2'), { user: 'dev', method: 'PUT', raw: zip })).status, 400);
  assert.equal((await call(e, path('2.2.0'), { user: 'dev', method: 'PUT', raw: zip })).status, 200);
  assert.equal((await share(e, zip, '1.0.0', 64, 'tools.zip', 'installer')).status, 400);
  for (const v of ['1.0.0', '1.2.0', '1.10.0']) assert.equal((await publish(v)).status, 200);
  const m = await latest();
  assert.equal(m.version, '1.10.0');
  assert.equal(m.files[0].sha256, hash);
  const exe = await call(e, '/download/installer.exe');
  assert.equal(exe.status, 200);
  assert.equal(exe.headers.get('content-type'), 'application/octet-stream');
  assert.match(exe.headers.get('content-disposition'), /EDF6AllForces-Setup\.exe/);
  assert.deepEqual(new Uint8Array(await exe.arrayBuffer()), setupBytes);
  const head = await call(e, '/download/installer.exe', { method: 'HEAD' });
  assert.equal(head.headers.get('content-length'), String(setupBytes.length));
  assert.equal(await head.text(), '');
  const incomplete = { ...m.files[0], name: 'EDF6VehicleCrew-3.0.0.zip' };
  assert.equal((await call(e, '/api/share/publish', {
    method: 'POST', user: 'dev', data: { slot: 'installer', version: '3.0.0', index: m.index, files: [incomplete, m.files[1]] },
  })).status, 409);
  assert.deepEqual(await latest(), m);
  assert.equal((await publish('1.10.0')).status, 200);
  assert.deepEqual(await latest(), m);
  assert.equal((await publish('1.2.0')).status, 409);
  assert.deepEqual(await latest(), m);
  assert.equal((await call(e, '/share/installer/1.0.0/0/file')).status, 404);
  assert.deepEqual(new Uint8Array(await (await call(e, '/share/installer/1.2.0/0/file')).arrayBuffer()), zip);
  assert.deepEqual(new Uint8Array(await (await call(e, m.files[0].url)).arrayBuffer()), zip);
  assert.deepEqual(await (await call(e, path('2.2.0'), { user: 'dev' })).json(), { name: 'part-000', size: 32, existed: true });
  const file = { ...m.files[0], sha256: await sha256(zipOf(33)) };
  assert.equal((await call(e, '/api/share/publish', {
    method: 'POST', user: 'dev', data: { slot: 'installer', version: m.version, index: m.index, files: [file, m.files[1]] },
  })).status, 409);
  assert.deepEqual(await latest(), m);
});

test('concurrent installer publishers cannot roll back latest, including the first release', async () => {
  for (const seed of [false, true]) {
    for (const paused of ['1.2.0', '1.10.0']) {
      const e = env();
      const publish = (v) => share(e, releaseFiles(v, zipOf(16)), v, 64, '', 'installer');
      if (seed) assert.equal((await publish('1.0.0')).status, 200);
      const reached = Promise.withResolvers(), gate = Promise.withResolvers();
      const put = e.FILES.put;
      e.FILES.put = async (key, data, opts) => {
        if (key === 'share/installer/latest.json' && JSON.parse(data).version === paused) {
          reached.resolve();
          await gate.promise;
        }
        return put(key, data, opts);
      };
      const pending = publish(paused);
      await reached.promise;
      try {
        assert.equal((await publish(paused === '1.2.0' ? '1.10.0' : '1.2.0')).status, 200);
      } finally {
        gate.resolve();
      }
      assert.equal((await pending).status, paused === '1.2.0' ? 409 : 200);
      const latest = await (await call(e, '/share/installer/manifest.json')).json();
      assert.equal(latest.version, '1.10.0');
      assert.deepEqual(new Uint8Array(await (await call(e, latest.files[0].url)).arrayBuffer()), zipOf(16));
    }
  }
});

test('range parsing: the forms the page and download managers send', () => {
  assert.equal(parseRange(null, 100), null);
  assert.deepEqual(parseRange('bytes=0-9', 100), { offset: 0, length: 10 });
  assert.deepEqual(parseRange('bytes=90-', 100), { offset: 90, length: 10 });
  assert.deepEqual(parseRange('bytes=95-200', 100), { offset: 95, length: 5 });
  assert.deepEqual(parseRange('bytes=-10', 100), { offset: 90, length: 10 });
  for (const bad of ['bytes=100-', 'bytes=5-2', 'bytes=-0', 'bytes=-', 'items=0-1', 'bytes=0-1,4-5']) assert.equal(parseRange(bad, 100), 'bad', bad);
});

test('the page, its scripts, the manifest and the parts need no login; uploading does, and only for developers', async () => {
  const e = env();
  for (const p of ['/download', '/download.html', '/download.js', '/chunked-download.mjs', '/pack-download.mjs']) {
    assert.equal((await call(e, p)).status, 200, p);
  }
  assert.equal((await call(e, '/share/models/manifest.json')).status, 404);
  assert.equal((await call(e, '/share/other/manifest.json')).status, 404);
  assert.equal((await call(e, '/index.html')).status, 303);
  const data = zipOf(10);
  const q = `/api/share/part?slot=models&version=v1&file=0&name=part-000&sha256=${await sha256(data)}`;
  assert.equal((await call(e, q, { method: 'PUT', raw: data })).status, 401);
  assert.equal((await call(e, q, { user: 'alice', method: 'PUT', raw: data })).status, 403);
  assert.equal((await call(e, q, { user: 'dev', method: 'PUT', raw: data })).status, 200);
  assert.equal((await call(e, `/api/share/part?slot=models&version=../x&file=0&name=part-000&sha256=${await sha256(data)}`, { user: 'dev', method: 'PUT', raw: data })).status, 400);
  assert.equal((await call(e, `/api/share/part?slot=models&version=v1&file=0&name=manifest.json&sha256=${await sha256(data)}`, { user: 'dev', method: 'PUT', raw: data })).status, 400);
  for (const file of ['', '01', '-1', '20', '../0', 'x']) {
    assert.equal((await call(e, `/api/share/part?slot=models&version=v1&file=${file}&name=part-000&sha256=${await sha256(data)}`, { user: 'dev', method: 'PUT', raw: data })).status, 400, file);
  }
});

test('a part is accepted again only with the same bytes; the publish refuses gaps, missing parts and wrong totals', async () => {
  const e = env();
  const data = zipOf(1000);
  const sha = await sha256(data);
  const put = (bytes, h = sha, file = 0) => call(e, `/api/share/part?slot=models&version=v1&file=${file}&name=part-000&sha256=${h}`, { user: 'dev', method: 'PUT', raw: bytes });
  assert.equal((await put(data)).status, 200);
  assert.equal((await (await put(data)).json()).existed, true);
  const other = zipOf(1000, 7);
  assert.equal((await put(other, await sha256(other))).status, 409);
  // GET asks without sending: unknown part, held part, another hash, and developers only.
  const ask = (name, h = sha, user = 'dev') => call(e, `/api/share/part?slot=models&version=v1&file=0&name=${name}&sha256=${h}`, { user });
  assert.deepEqual(await (await ask('part-009')).json(), { name: 'part-009', existed: false });
  assert.deepEqual(await (await ask('part-000')).json(), { name: 'part-000', existed: true, size: 1000 });
  assert.equal((await ask('part-000', await sha256(other))).status, 409);
  assert.equal((await ask('part-000', sha, null)).status, 401);
  assert.equal((await ask('part-000', sha, 'alice')).status, 403);
  const publish = (parts, size = 1000, more = []) => call(e, '/api/share/publish', {
    user: 'dev', method: 'POST', data: { slot: 'models', version: 'v1', files: [{ name: 'a.zip', size_bytes: size, sha256: sha, parts }, ...more] },
  });
  const p0 = { name: 'part-000', offset: 0, length: 1000, sha256: sha };
  assert.equal((await publish([p0], 2000)).status, 400);
  assert.equal((await publish([p0, { ...p0, name: 'part-001', offset: 1000 }], 2000)).status, 409);   // not uploaded
  assert.equal((await publish([{ ...p0, offset: 5 }])).status, 400);
  assert.equal((await publish([{ ...p0, sha256: await sha256(other) }])).status, 409);
  // A second file is checked the same way, under its own index: file 1's part 0 is not file 0's.
  const f1 = { name: 'b.zip', size_bytes: 1000, sha256: sha, parts: [p0] };
  assert.equal((await publish([p0], 1000, [f1])).status, 409);
  assert.equal((await call(e, '/api/share/publish', { user: 'dev', method: 'POST', data: { slot: 'models', version: 'v1', files: [] } })).status, 400);
  assert.equal((await e.FILES.head('share/models/latest.json')), null);
  assert.equal((await put(data, sha, 1)).status, 200);
  assert.equal((await publish([p0], 1000, [{ ...f1, name: 'A.zip' }])).status, 400);   // the same name twice
  assert.equal((await publish([p0], 1000, [f1])).status, 200);
  assert.equal((await publish([p0])).status, 200);
});

test('published: manifest, Range reads of a part, and the whole file stream', async () => {
  const e = env();
  const zip = zipOf(25_000);
  const res = await share(e, zip, 'v1', 10_000);
  assert.equal(res.status, 200, await res.clone().text());
  const m = await (await call(e, '/share/models/manifest.json')).json();
  assert.equal(m.version, 'v1');
  assert.equal(m.notes, '说明');
  assert.equal(m.files.length, 1);
  assert.equal(m.files[0].parts.length, 3);
  assert.deepEqual(m.files[0].part_base_urls, ['/share/models/v1/0']);
  assert.equal(m.files[0].url, '/share/models/v1/0/file');

  const r = await call(e, '/share/models/v1/0/part-001', { headers: { range: 'bytes=100-199' } });
  assert.equal(r.status, 206);
  assert.equal(r.headers.get('content-range'), 'bytes 100-199/10000');
  assert.equal(r.headers.get('content-length'), '100');
  assert.deepEqual(new Uint8Array(await r.arrayBuffer()), zip.slice(10_100, 10_200));
  assert.equal((await call(e, '/share/models/v1/0/part-002', { headers: { range: 'bytes=5000-' } })).status, 416);
  const full = await call(e, '/share/models/v1/0/part-002');
  assert.equal(full.status, 200);
  assert.equal((await full.arrayBuffer()).byteLength, 5000);
  assert.equal((await call(e, '/share/models/v1/0/part-009')).status, 404);
  assert.equal((await call(e, '/share/models/v1/1/part-000')).status, 404);
  assert.equal((await call(e, '/share/models/v1/1/file')).status, 404);
  assert.equal((await call(e, '/share/models/v1/part-000')).status, 404);       // parts sit under their file's index
  assert.equal((await call(e, '/share/models/v1/manifest.json')).status, 404);   // only the rolling one is served

  const whole = await call(e, '/share/models/v1/0/file');
  assert.equal(whole.status, 200);
  assert.equal(whole.headers.get('accept-ranges'), 'bytes');
  assert.equal(whole.headers.get('etag'), `"${m.files[0].sha256}"`);
  assert.match(whole.headers.get('content-disposition'), /EDF6-AllForces%2BCoopFix-test\.zip/);
  assert.deepEqual(new Uint8Array(await whole.arrayBuffer()), zip);

  // Plain download (/file) supports HEAD and Range across part boundaries for IDM / multi-threaded downloads.
  const head = await call(e, '/share/models/v1/0/file', { method: 'HEAD' });
  assert.equal(head.status, 200);
  assert.equal(head.headers.get('accept-ranges'), 'bytes');
  assert.equal(head.headers.get('content-length'), String(zip.length));
  assert.equal((await head.arrayBuffer()).byteLength, 0);

  const singlePart = await call(e, '/share/models/v1/0/file', { headers: { range: 'bytes=100-299' } });
  assert.equal(singlePart.status, 206);
  assert.equal(singlePart.headers.get('content-range'), `bytes 100-299/${zip.length}`);
  assert.equal(singlePart.headers.get('content-length'), '200');
  assert.deepEqual(new Uint8Array(await singlePart.arrayBuffer()), zip.slice(100, 300));

  const crossParts = await call(e, '/share/models/v1/0/file', { headers: { range: 'bytes=9500-20499' } });
  assert.equal(crossParts.status, 206);
  assert.equal(crossParts.headers.get('content-range'), `bytes 9500-20499/${zip.length}`);
  assert.equal(crossParts.headers.get('content-length'), '11000');
  assert.deepEqual(new Uint8Array(await crossParts.arrayBuffer()), zip.slice(9500, 20500));

  const suffix = await call(e, '/share/models/v1/0/file', { headers: { range: 'bytes=-6000', 'if-range': `"${m.files[0].sha256}"` } });
  assert.equal(suffix.status, 206);
  assert.equal(suffix.headers.get('content-range'), `bytes 19000-24999/${zip.length}`);
  assert.deepEqual(new Uint8Array(await suffix.arrayBuffer()), zip.slice(19000));

  const stale = await call(e, '/share/models/v1/0/file', { headers: { range: 'bytes=0-99', 'if-range': '"other"' } });
  assert.equal(stale.status, 200);
  assert.equal(stale.headers.get('content-length'), String(zip.length));
  assert.deepEqual(new Uint8Array(await stale.arrayBuffer()), zip);

  const badRange = await call(e, '/share/models/v1/0/file', { headers: { range: 'bytes=25000-' } });
  assert.equal(badRange.status, 416);
  assert.equal(badRange.headers.get('content-range'), `bytes */${zip.length}`);
});

test('a version of several files (the model pack\'s 1of2 / 2of2): one manifest lists them in order, each read on its own', async () => {
  const e = env();
  const one = zipOf(25_000);
  const two = zipOf(7_000, 13);
  const res = await share(e, [['models-1of2.zip', one], ['models-2of2.zip', two]], 'm1', 10_000, '', 'models');
  assert.equal(res.status, 200, await res.clone().text());
  const out = await res.json();
  assert.deepEqual(out.files.map((f) => [f.name, f.size_bytes, f.parts]), [['models-1of2.zip', 25_000, 3], ['models-2of2.zip', 7_000, 1]]);
  const m = await (await call(e, '/share/models/manifest.json')).json();
  assert.equal(m.version, 'm1');
  assert.deepEqual(m.files.map((f) => f.name), ['models-1of2.zip', 'models-2of2.zip']);
  assert.equal(m.files[1].sha256, await sha256(two));
  assert.deepEqual(m.files[1].part_base_urls, ['/share/models/m1/1']);
  const r = await call(e, '/share/models/m1/1/part-000', { headers: { range: 'bytes=10-19' } });
  assert.equal(r.status, 206);
  assert.deepEqual(new Uint8Array(await r.arrayBuffer()), two.slice(10, 20));
  const whole = await call(e, '/share/models/m1/1/file');
  assert.match(whole.headers.get('content-disposition'), /models-2of2\.zip/);
  assert.deepEqual(new Uint8Array(await whole.arrayBuffer()), two);
  assert.deepEqual(new Uint8Array(await (await call(e, '/share/models/m1/0/file')).arrayBuffer()), one);
});

test('a new publish deletes the other versions of its slot', async () => {
  const e = env();
  assert.equal((await share(e, zipOf(2000), 'm1', 1000, 'models.zip', 'models')).status, 200);
  for (const v of ['v1', 'v2', 'v3']) assert.equal((await share(e, zipOf(3000), v, 1000)).status, 200);
  const versions = new Set([...e.FILES.objects.keys()].map((k) => k.split('/').slice(1, 3).join('/')));
  assert.deepEqual([...versions].sort(), ['models/latest.json', 'models/v3']);
  assert.equal((await (await call(e, '/share/models/manifest.json')).json()).version, 'v3');
  const data = zipOf(10);
  assert.equal((await call(e, `/api/share/part?slot=other&version=x&file=0&name=part-000&sha256=${await sha256(data)}`, { user: 'dev', method: 'PUT', raw: data })).status, 400);
});

test('fushi.moe\'s page code downloads each file through the worker, part by part, checked', async () => {
  const e = env();
  const zips = [['p-1of2.zip', zipOf(3 * 1024 * 1024 + 123)], ['p-2of2.zip', zipOf(1024 * 1024 + 5, 11)]];
  assert.equal((await share(e, zips, 'v1', 1024 * 1024, '', 'models')).status, 200);
  const realFetch = globalThis.fetch;
  globalThis.fetch = (url, init) => worker.fetch(new Request(new URL(url, 'https://edf6.test'), init), e);
  try {
    // What public/download.js does: the version's manifest, then each file as fushi.moe's pack manifest.
    const raw = await (await fetch('/share/models/manifest.json')).json();
    for (const [k, file] of raw.files.entries()) {
      const manifest = validatePackManifest({ ...file, version: raw.version });
      const sink = createMemorySink(manifest.sizeBytes);
      const out = await downloadPack({ manifest, sink, baseUrl: preferredPartBaseUrl(manifest, 'https://edf6.test') });
      assert.equal(out.parts, [4, 2][k]);
      assert.equal(await sha256(sink.bytes()), manifest.sha256);
      assert.equal(await sha256(sink.bytes()), await sha256(zips[k][1]));
    }
  } finally {
    globalThis.fetch = realFetch;
  }
});

test('a publish of over a thousand parts reads R2 by listing, not one head per part (the Worker subrequest limit)', async () => {
  const e = env();
  const one = zipOf(600 * 16, 5), two = zipOf(600 * 16, 7);   // 1200 keys under the version: two listing pages
  let heads = 0, lists = 0;
  const { head, list } = e.FILES;
  e.FILES.head = (...a) => { heads++; return head(...a); };
  e.FILES.list = (...a) => { lists++; return list(...a); };
  const res = await share(e, [['a.zip', one], ['b.zip', two]], 'big', 16);
  assert.equal(res.status, 200, await res.clone().text());
  assert.deepEqual((await res.json()).files.map((f) => f.parts), [600, 600]);
  const before = heads;
  const files = (await (await call(e, '/share/models/manifest.json')).json()).files;
  const again = await call(e, '/api/share/publish', { user: 'dev', method: 'POST', data: { slot: 'models', version: 'big', files } });
  assert.equal(again.status, 200, await again.clone().text());
  assert.equal(heads, before);
  assert.ok(lists >= 2);
});

test('debug installer slot accepts X.Y.Z-build.<hex>, serves /download/installer-debug.exe and keeps previous build', async () => {
  const e = env(), zip = zipOf(32), hash = await sha256(zip);
  const putPart = (v) => call(e, `/api/share/part?slot=installer-debug&version=${v}&file=0&name=part-000&sha256=${hash}`, {
    user: 'dev', method: 'PUT', raw: zip,
  });
  const publish = (v) => share(e, releaseFiles(v, zip), v, 64, '', 'installer-debug');
  assert.equal((await call(e, '/download/installer-debug.exe')).status, 404);
  for (const bad of ['1.0.0', 'nightly', '1.0.0-build.123', '1.0.0-build.GGGGGGG']) {
    assert.equal((await putPart(bad)).status, 400);
  }
  const v1 = '0.9.0-build.aaaa111', v2 = '0.9.0-build.bbbb222', v3 = '0.9.0-build.cccc333';
  for (const v of [v1, v2, v3]) assert.equal((await publish(v)).status, 200);
  const m = await (await call(e, '/share/installer-debug/manifest.json')).json();
  assert.equal(m.slot, 'installer-debug');
  assert.equal(m.version, v3);
  assert.equal(m.previous_version, v2);
  assert.deepEqual(m.index, await indexOf(zip));
  // Launchers need the file index to download only changed chunks: a publish without it, or pointing past the ZIP, fails.
  const v4 = '0.9.0-build.dddd444';
  const raw = async (index) => call(e, '/api/share/publish', {
    method: 'POST', user: 'dev', data: { slot: 'installer-debug', version: v4, index, files: m.files },
  });
  assert.equal((await raw(undefined)).status, 400);
  assert.equal((await raw({ ...m.index, offset: zip.length })).status, 400);
  assert.equal((await raw({ ...m.index, sha256: 'x' })).status, 400);
  const exe = await call(e, '/download/installer-debug.exe');
  assert.equal(exe.status, 200);
  assert.deepEqual(new Uint8Array(await exe.arrayBuffer()), setupBytes);
  assert.equal((await call(e, `/share/installer-debug/${v1}/0/file`)).status, 404);
  assert.equal((await call(e, `/share/installer-debug/${v2}/0/file`)).status, 200);
  assert.equal((await call(e, `/share/installer-debug/${v3}/0/file`)).status, 200);
});

test('unified /download/launcher.exe and /download/installer.exe always serve the newest setup EXE across slots', async () => {
  const e = env(), zip = zipOf(32);
  const oldSetup = zipOf(12, 11);
  const newSetup = zipOf(16, 73);
  assert.equal((await call(e, '/download/launcher.exe')).status, 404);
  assert.equal((await share(e, [[`EDF6VehicleCrew-0.9.0.zip`, zip], ['EDF6AllForces-Setup.exe', oldSetup]], '0.9.0', 64, '', 'installer')).status, 200);
  assert.deepEqual(new Uint8Array(await (await call(e, '/download/launcher.exe')).arrayBuffer()), oldSetup);
  // Publish a newer launcher in installer-debug (simulating launcher improvements pushed to main before the next stable tag)
  await new Promise((r) => setTimeout(r, 5));
  assert.equal((await share(e, [[`EDF6VehicleCrew-0.9.0-build.deadbeef.zip`, zip], ['EDF6AllForces-Setup.exe', newSetup]], '0.9.0-build.deadbeef', 64, '', 'installer-debug')).status, 200);
  assert.deepEqual(new Uint8Array(await (await call(e, '/download/launcher.exe')).arrayBuffer()), newSetup);
  assert.deepEqual(new Uint8Array(await (await call(e, '/download/installer.exe')).arrayBuffer()), newSetup);
});
