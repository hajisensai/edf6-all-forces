// The public download of the share packages (/download): the one place on the site that needs no login.
// Slots: `installer` (the stable full ZIP and its online setup EXE), `installer-debug` (the same, built on every push to
// main) and `models` (the old split model pack: no longer on the page, kept only because stable release CI pins its
// parts, tools/hydrate_release_models.py). A version holds one or more files (the model pack: ...-1of2.zip, ...-2of2.zip). Each file is kept the way fushi.moe
// keeps its recommended pack: cut into fixed-size parts, each with its SHA-256, listed in the manifest. The page
// (public/download.js, with fushi.moe's chunked-download.mjs / pack-download.mjs copied as they are) fetches every part
// over several Range connections, checks it, then writes it into the file the visitor chose. R2 keys:
//
//   share/<slot>/latest.json              the slot's newest manifest (written last: publishing is this one put)
//   share/<slot>/<version>/manifest.json  that version's manifest: {slot, version, notes, published_at, files: [...]}
//   share/<slot>/<version>/<k>/part-NNN   the parts of its file k (0, 1, ...: the order of `files`)
//
// Public paths: /share/<slot>/manifest.json (rolling, no-store), /share/<slot>/<version>/<k>/part-NNN (Range,
// immutable) and /share/<slot>/<version>/<k>/file (file k's parts as one stream, for download managers and browsers
// without the save dialog). Models keeps one release. Installer also keeps the preceding published release
// so that an update offered shortly before a release can still finish downloading.
import { HttpError, body } from './http.js';

export const SLOTS = ['models', 'installer', 'installer-debug'];
const SAFE = /^[A-Za-z0-9._-]{1,120}$/;
const RELEASE = /^(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)$/;
const DEBUG_RELEASE = /^(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)-build\.[0-9a-f]{7,40}$/;
const PART = /^part-\d{3}$/;
const HEX64 = /^[0-9a-f]{64}$/;
const FILE = /^(0|[1-9]\d?)$/;                // a version's file index, as in the keys and paths
const MAX_FILES = 20;
const SETUP = 'EDF6AllForces-Setup.exe';

function safe(seg) {
  return SAFE.test(seg) && seg !== '.' && seg !== '..';
}

function compareRelease(a, b) {
  const left = a.split('.').map(BigInt), right = b.split('.').map(BigInt);
  for (let i = 0; i < 3; i++) {
    if (left[i] !== right[i]) return left[i] < right[i] ? -1 : 1;
  }
  return 0;
}

function hex(buf) {
  return [...new Uint8Array(buf)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

// ---------------------------------------------------------------- public reads

async function readLatestSetup(env, slot) {
  const obj = await env.FILES.get(`share/${slot}/latest.json`);
  if (!obj) return null;
  const latest = await new Response(obj.body).json();
  if (latest.files?.[1]?.name !== SETUP) return null;
  return { slot, latest };
}

export async function shareRoute(request, env, path) {
  const method = request.method;
  if (method !== 'GET' && method !== 'HEAD') return null;
  if (path === '/download/launcher.exe' || path === '/download/installer.exe') {
    // The launcher EXE is channel-agnostic (it lets the user pick Stable or Debug inside the launcher),
    // so both unified launcher URLs always serve the newest published launcher across stable and debug slots.
    const [stable, debug] = await Promise.all([readLatestSetup(env, 'installer'), readLatestSetup(env, 'installer-debug')]);
    let picked = stable;
    if (debug && (!picked || (Number(debug.latest.published_at) || 0) >= (Number(picked.latest.published_at) || 0))) {
      picked = debug;
    }
    if (!picked) throw new HttpError(404, 'online installer not published for this release');
    return streamFile(request, env, `share/${picked.slot}/${picked.latest.version}/1`, picked.latest.files[1]);
  }
  if (path === '/download/installer-debug.exe') {
    const picked = await readLatestSetup(env, 'installer-debug');
    if (!picked) throw new HttpError(404, 'nothing published yet');
    return streamFile(request, env, `share/${picked.slot}/${picked.latest.version}/1`, picked.latest.files[1]);
  }
  const seg = path.split('/').filter(Boolean);
  if (seg[0] !== 'share' || !SLOTS.includes(seg[1])) return null;
  const slot = seg[1];
  if (seg.length === 3 && seg[2] === 'manifest.json') {
    const obj = await env.FILES.get(`share/${slot}/latest.json`);
    if (!obj) throw new HttpError(404, 'nothing published yet');
    return new Response(method === 'HEAD' ? null : obj.body, {
      headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' },
    });
  }
  if (seg.length !== 5 || !safe(seg[2]) || !FILE.test(seg[3])) return null;
  const [, , version, k, name] = seg;
  if (PART.test(name)) return servePart(request, env, `share/${slot}/${version}/${k}/${name}`);
  if (name === 'file') return serveWhole(request, env, `share/${slot}/${version}`, Number(k));
  return null;
}

// One part, whole or one byte range: the page asks for `bytes=a-b` and insists on 206 with a matching Content-Range.
async function servePart(request, env, key) {
  const head = await env.FILES.head(key);
  if (!head) throw new HttpError(404, 'not found');
  const size = head.size;
  const headers = {
    'content-type': 'application/octet-stream',
    'accept-ranges': 'bytes',
    'cache-control': 'public, max-age=31536000, immutable',
    etag: head.httpEtag,
  };
  const range = parseRange(request.headers.get('range'), size);
  if (range === 'bad') {
    return new Response(null, { status: 416, headers: { ...headers, 'content-range': `bytes */${size}` } });
  }
  const { offset, length } = range || { offset: 0, length: size };
  const obj = request.method === 'HEAD' ? null : await env.FILES.get(key, range ? { range: { offset, length } } : {});
  if (request.method !== 'HEAD' && !obj) throw new HttpError(404, 'not found');
  headers['content-length'] = String(length);
  if (range) headers['content-range'] = `bytes ${offset}-${offset + length - 1}/${size}`;
  return new Response(obj ? obj.body : null, { status: range ? 206 : 200, headers });
}

// `bytes=a-b`, `bytes=a-`, `bytes=-n` (one range); null = no Range header (the whole part); 'bad' = unsatisfiable.
export function parseRange(header, size) {
  if (!header) return null;
  const m = /^bytes=(\d*)-(\d*)$/.exec(header.trim());
  if (!m || (m[1] === '' && m[2] === '')) return 'bad';
  let start;
  let end;
  if (m[1] === '') {
    const n = Number(m[2]);
    if (n === 0) return 'bad';
    start = Math.max(0, size - n);
    end = size - 1;
  } else {
    start = Number(m[1]);
    end = m[2] === '' ? size - 1 : Math.min(Number(m[2]), size - 1);
  }
  if (start >= size || end < start) return 'bad';
  return { offset: start, length: end - start + 1 };
}

// File k's parts in order as one download (Range-capable for download managers and resume; the page fetches parts directly).
async function serveWhole(request, env, dir, k) {
  const obj = await env.FILES.get(`${dir}/manifest.json`);
  if (!obj) throw new HttpError(404, 'not found');
  const m = (JSON.parse(await new Response(obj.body).text()).files || [])[k];
  if (!m) throw new HttpError(404, 'not found');
  return streamFile(request, env, `${dir}/${k}`, m);
}

async function streamFile(request, env, prefix, m) {
  const size = m.size_bytes;
  const etag = m.sha256 ? '"' + m.sha256 + '"' : '';
  const headers = {
    'content-type': m.name === SETUP ? 'application/octet-stream' : 'application/zip',
    'accept-ranges': 'bytes',
    'content-disposition': `attachment; filename*=UTF-8''${encodeURIComponent(m.name)}`,
    'cache-control': 'no-store',
    ...(etag ? { etag } : {}),
  };
  const ifRange = request.headers.get('if-range');
  const rangeAllowed = !ifRange || (etag && ifRange.trim() === etag);
  const range = rangeAllowed ? parseRange(request.headers.get('range'), size) : null;
  if (range === 'bad') {
    return new Response(null, { status: 416, headers: { ...headers, 'content-range': `bytes */${size}` } });
  }
  const { offset, length } = range || { offset: 0, length: size };
  const end = offset + length;
  const status = range ? 206 : 200;
  headers['content-length'] = String(length);
  if (range) headers['content-range'] = `bytes ${offset}-${end - 1}/${size}`;
  if (request.method === 'HEAD') return new Response(null, { status, headers });

  const slices = [];
  for (const p of m.parts) {
    const pStart = p.offset;
    const pEnd = pStart + p.length;
    if (pEnd <= offset || pStart >= end) continue;
    const lo = Math.max(offset, pStart);
    const hi = Math.min(end, pEnd);
    const partOffset = lo - pStart;
    const partLength = hi - lo;
    const partial = partOffset !== 0 || partLength !== p.length;
    slices.push({ key: `${prefix}/${p.name}`, range: partial ? { offset: partOffset, length: partLength } : null });
  }
  if (!slices.length) return new Response(new Uint8Array(0), { status, headers });
  if (slices.length === 1) {
    const s = slices[0];
    const part = await env.FILES.get(s.key, s.range ? { range: s.range } : {});
    if (!part) throw new HttpError(404, 'not found');
    return new Response(part.body, { status, headers });
  }
  // FixedLengthStream (Workers) keeps the Content-Length on the streamed response, so the browser shows progress.
  const { readable, writable } = typeof FixedLengthStream === 'function' ? new FixedLengthStream(length) : new TransformStream();
  (async () => {
    for (const s of slices) {
      const part = await env.FILES.get(s.key, s.range ? { range: s.range } : {});
      if (!part) throw new Error('missing ' + s.key);
      await part.body.pipeTo(writable, { preventClose: true });
    }
    await writable.close();
  })().catch((e) => writable.abort(e).catch(() => {}));
  return new Response(readable, { status, headers });
}

// ---------------------------------------------------------------- developer writes (behind the login)

function slotOf(value) {
  if (!SLOTS.includes(value)) throw new HttpError(400, 'slot=' + SLOTS.join('|') + ' required');
  return value;
}

function partParams(url) {
  const q = url.searchParams;
  const slot = slotOf(q.get('slot'));
  const version = q.get('version') || '';
  const file = q.get('file') || '';
  const name = q.get('name') || '';
  const sha256 = (q.get('sha256') || '').toLowerCase();
  if (!safe(version) || !FILE.test(file) || Number(file) >= MAX_FILES || !PART.test(name) || !HEX64.test(sha256)) {
    throw new HttpError(400, `version=[A-Za-z0-9._-], file=0..${MAX_FILES - 1}, name=part-NNN and sha256= required`);
  }
  if (slot === 'installer' && (!RELEASE.test(version) || Number(file) > 1)) {
    throw new HttpError(400, 'installer requires version=X.Y.Z and file=0 (ZIP) or 1 (EXE)');
  }
  if (slot === 'installer-debug' && (!DEBUG_RELEASE.test(version) || Number(file) > 1)) {
    throw new HttpError(400, 'installer-debug requires version=X.Y.Z-build.<hex> and file=0 (ZIP) or 1 (EXE)');
  }
  return { slot, version, file, name, sha256 };
}

// GET /api/share/part?(same query as the PUT): does R2 already hold this part with this hash? The client asks before
// sending the bytes, so a resumed upload over a slow link does not send the parts already there again.
export async function headSharePart(request, env, url) {
  const { slot, version, file, name, sha256 } = partParams(url);
  const key = `share/${slot}/${version}/${file}/${name}`;
  const old = await env.FILES.head(key);
  if (!old) return { name, existed: false };
  const had = old.checksums?.sha256 ? hex(old.checksums.sha256) : '';
  if (had !== sha256) throw new HttpError(409, `${key} already holds other bytes; publish under a new version`);
  return { name, existed: true, size: old.size };
}

// PUT /api/share/part?slot=&version=&file=k&name=part-NNN&sha256=: one part of the version's file k, streamed into R2,
// which checks it against the SHA-256. A part already there with the same hash answers ok, so a publish cut off half
// way is simply run again.
export async function putSharePart(request, env, url) {
  const { slot, version, file, name, sha256 } = partParams(url);
  const length = Number(request.headers.get('content-length') || 0);
  if (!length) throw new HttpError(400, 'content-length required');
  const key = `share/${slot}/${version}/${file}/${name}`;
  const old = await env.FILES.head(key);
  if (old) {
    const had = old.checksums?.sha256 ? hex(old.checksums.sha256) : '';
    if (had === sha256 && old.size === length) { await request.body?.cancel(); return { name, size: old.size, existed: true }; }
    throw new HttpError(409, `${key} already holds other bytes; publish under a new version`);
  }
  const obj = await env.FILES.put(key, request.body, {
    sha256, httpMetadata: { contentType: 'application/octet-stream' }, onlyIf: new Headers({ 'If-None-Match': '*' }),
  });
  if (!obj) throw new HttpError(409, `${key} was written by another upload`);
  if (obj.size !== length) {
    await env.FILES.delete(key);
    throw new HttpError(400, `${key}: got ${obj.size} bytes, not ${length}: discarded`);
  }
  return { name, size: obj.size };
}

// POST /api/share/publish {slot, version, notes, files: [{name, size_bytes, sha256, parts: [{name, offset, length, sha256}]}]}:
// (installer slots also index: {offset, size, sha256}, the file index inside files[0], copied into the manifest)
// checks each file's parts end to end and against what R2 holds (files[k] under <version>/<k>/), then switches the
// slot's latest.json to the version, all its files at once.
export async function publishShare(request, env) {
  const m = await body(request);
  const slot = slotOf(m.slot);
  const dir = `share/${slot}`;
  const version = String(m.version || '');
  if (!safe(version)) throw new HttpError(400, 'version=[A-Za-z0-9._-] required');
  if (!Array.isArray(m.files) || !m.files.length || m.files.length > MAX_FILES) {
    throw new HttpError(400, `files (1..${MAX_FILES}) required`);
  }
  if (slot === 'installer' && (!RELEASE.test(version) || m.files.length !== 2 ||
      m.files[0]?.name !== `EDF6VehicleCrew-${version}.zip` || m.files[1]?.name !== SETUP)) {
    throw new HttpError(400, `installer requires EDF6VehicleCrew-X.Y.Z.zip and ${SETUP} in that order`);
  }
  if (slot === 'installer-debug' && (!DEBUG_RELEASE.test(version) || m.files.length !== 2 ||
      m.files[0]?.name !== `EDF6VehicleCrew-${version}.zip` || m.files[1]?.name !== SETUP)) {
    throw new HttpError(400, `installer-debug requires EDF6VehicleCrew-X.Y.Z-build.<hex>.zip and ${SETUP} in that order`);
  }
  // What R2 holds for this version, from one listing (1000 keys a page): a head per part would be one subrequest each,
  // and a model pack in 4 MB parts (over a thousand) runs past the Worker's subrequest limit, so the publish failed.
  const held = new Map();
  let cursor;
  do {
    const page = await env.FILES.list({ prefix: `${dir}/${version}/`, cursor });
    for (const o of page.objects) held.set(o.key, o);
    cursor = page.truncated ? page.cursor : undefined;
  } while (cursor);
  const files = [];
  const names = new Set();
  for (const [k, f] of m.files.entries()) {
    const file = checkFile(held, `${dir}/${version}/${k}`, f, `files[${k}]`, (slot === 'installer' || slot === 'installer-debug') && k === 1);
    if (names.has(file.name.toLowerCase())) throw new HttpError(400, `files[${k}]: ${file.name} listed twice`);
    names.add(file.name.toLowerCase());
    files.push({ ...file, part_base_urls: [`/${dir}/${version}/${k}`], url: `/${dir}/${version}/${k}/file` });
  }

  const installer = slot === 'installer' || slot === 'installer-debug';
  const index = installer ? checkIndex(m.index, files[0].size_bytes) : undefined;
  const manifest = { slot, version, notes: String(m.notes || '').slice(0, 20000), published_at: Date.now(), ...(index ? { index } : {}), files };
  let removed;
  if (slot === 'installer') {
    removed = await publishInstaller(env, dir, manifest);
  } else if (slot === 'installer-debug') {
    removed = await publishInstallerDebug(env, dir, manifest);
  } else {
    const text = JSON.stringify(manifest);
    await env.FILES.put(`${dir}/${version}/manifest.json`, text, { httpMetadata: { contentType: 'application/json' } });
    await env.FILES.put(`${dir}/latest.json`, text, { httpMetadata: { contentType: 'application/json' } });
    removed = await pruneShare(env, dir, (v) => v !== version);
  }
  return {
    slot, version, removed,
    files: files.map((f) => ({ name: f.name, size_bytes: f.size_bytes, sha256: f.sha256, parts: f.parts.length })),
  };
}

// The versioned download never changes bytes, including on a retry after a lost response. Competing publishers
// replace the rolling manifest only if its ETag still matches the version they compared against.
async function publishInstaller(env, dir, manifest) {
  const latestKey = `${dir}/latest.json`;
  const versionKey = `${dir}/${manifest.version}/manifest.json`;
  const httpMetadata = { contentType: 'application/json' };
  let latest = await env.FILES.get(latestKey);
  let stable = manifest;
  for (let attempt = 0; attempt < 5; attempt++) {
    const current = latest && await new Response(latest.body).json();
    if (current && compareRelease(current.version, manifest.version) > 0) {
      throw new HttpError(409, `latest installer is already ${current.version}`);
    }
    if (attempt === 0) {
      const created = await env.FILES.put(versionKey, JSON.stringify(manifest), {
        httpMetadata, onlyIf: new Headers({ 'If-None-Match': '*' }),
      });
      if (!created) {
        const saved = await env.FILES.get(versionKey);
        if (!saved) throw new HttpError(409, 'installer release was superseded');
        stable = await new Response(saved.body).json();
        if (JSON.stringify(stable.files) !== JSON.stringify(manifest.files) ||
            JSON.stringify(stable.index) !== JSON.stringify(manifest.index)) {
          throw new HttpError(409, 'this installer version already has different release files');
        }
      }
    }
    const same = current?.version === stable.version;
    const previous = same ? current.previous_version : current?.version;
    if (!same) {
      const onlyIf = new Headers(latest ? { 'If-Match': latest.httpEtag } : { 'If-None-Match': '*' });
      const saved = await env.FILES.put(latestKey, JSON.stringify({ ...stable, previous_version: previous }), { httpMetadata, onlyIf });
      if (!saved) {
        latest = await env.FILES.get(latestKey);
        continue;
      }
    }
    // The cutoff can only move forward. Even cleanup racing a newer publish cannot remove that release or its parts.
    return previous ? pruneShare(env, dir, (v) => RELEASE.test(v) && compareRelease(v, previous) < 0) : [];
  }
  throw new HttpError(409, 'another installer release was published concurrently; retry');
}

// Rolling debug builds (pushed from main): keep the latest and previous build so an in-flight download finishes.
async function publishInstallerDebug(env, dir, manifest) {
  const latestKey = `${dir}/latest.json`;
  const versionKey = `${dir}/${manifest.version}/manifest.json`;
  const httpMetadata = { contentType: 'application/json' };
  const text = JSON.stringify(manifest);
  await env.FILES.put(versionKey, text, { httpMetadata });
  let latest = await env.FILES.get(latestKey);
  for (let attempt = 0; attempt < 5; attempt++) {
    const current = latest && await new Response(latest.body).json();
    const same = current?.version === manifest.version;
    const previous = same ? current.previous_version : current?.version;
    const onlyIf = new Headers(latest ? { 'If-Match': latest.httpEtag } : { 'If-None-Match': '*' });
    const saved = await env.FILES.put(latestKey, JSON.stringify({ ...manifest, previous_version: previous }), { httpMetadata, onlyIf });
    if (!saved) {
      latest = await env.FILES.get(latestKey);
      continue;
    }
    const keep = new Set([manifest.version, previous].filter(Boolean));
    return pruneShare(env, dir, (v) => DEBUG_RELEASE.test(v) && !keep.has(v));
  }
  throw new HttpError(409, 'another debug build was published concurrently; retry');
}

// The installer ZIP's file index (pylib/release_index.py): where its last, stored member `.edf6-index.json` lies in
// files[0]. Launchers fetch it as a byte range first and then download only the chunks they do not already hold.
const INDEX_MAX = 4 << 20;
function checkIndex(index, zipSize) {
  const { offset, size, sha256 } = index && typeof index === 'object' ? index : {};
  if (!Number.isSafeInteger(offset) || offset < 0 || !Number.isSafeInteger(size) || size <= 0 || size > INDEX_MAX ||
      offset + size > zipSize || !HEX64.test(String(sha256))) {
    throw new HttpError(400, 'installer publish requires index {offset, size, sha256} inside files[0]');
  }
  return { offset, size, sha256 };
}

// One file of a publish: its name, size, whole SHA-256 (the uploader's: the Worker's CPU budget cannot hash GBs) and
// its parts, contiguous from 0 to size_bytes, each held in R2 under `prefix` with that length and hash (`held`: the
// version's objects by key, from the listing; the hash is compared where R2 reports one, the upload already checked it).
function checkFile(held, prefix, f, what, setup) {
  if (!f || typeof f !== 'object') throw new HttpError(400, `${what}: not an object`);
  const name = String(f.name || '').split(/[\\/]/).pop().slice(0, 200);
  if (!setup && !/\.zip$/i.test(name)) throw new HttpError(400, `${what}: name=<file>.zip required`);
  const sizeBytes = Number(f.size_bytes);
  const sha256 = String(f.sha256 || '');
  if (!Number.isSafeInteger(sizeBytes) || sizeBytes <= 0 || !HEX64.test(sha256)) {
    throw new HttpError(400, `${what}: size_bytes and sha256 required`);
  }
  if (!Array.isArray(f.parts) || !f.parts.length || f.parts.length > 999) throw new HttpError(400, `${what}: parts required`);
  const parts = [];
  let at = 0;
  for (const [i, p] of f.parts.entries()) {
    const part = { name: String(p.name), offset: Number(p.offset), length: Number(p.length), sha256: String(p.sha256) };
    if (part.name !== `part-${String(i).padStart(3, '0')}` || part.offset !== at || !(part.length > 0) || !HEX64.test(part.sha256)) {
      throw new HttpError(400, `${what}.parts[${i}] out of order, not contiguous or without sha256`);
    }
    const obj = held.get(`${prefix}/${part.name}`);
    if (!obj || obj.size !== part.length) throw new HttpError(409, `${prefix}/${part.name} missing or not ${part.length} bytes`);
    if (obj.checksums?.sha256 && hex(obj.checksums.sha256) !== part.sha256) {
      throw new HttpError(409, `${prefix}/${part.name}: sha256 differs from the upload`);
    }
    parts.push(part);
    at += part.length;
  }
  if (at !== sizeBytes) throw new HttpError(400, `${what}: parts cover ${at} bytes, not ${sizeBytes}`);
  return { name, size_bytes: sizeBytes, sha256, parts };
}

async function pruneShare(env, dir, shouldRemove) {
  const removed = [];
  const retained = new Map();
  let cursor;
  const keys = [];
  do {
    const page = await env.FILES.list({ prefix: dir + '/', cursor });
    for (const o of page.objects) {
      const v = o.key.slice(dir.length + 1).split('/')[0];
      if (o.key !== `${dir}/latest.json` && shouldRemove(v)) {
        // Stable builds can pin the immutable parts of an earlier public model pack.
        if (dir === 'share/models') {
          if (!retained.has(v)) retained.set(v, !!(await env.FILES.head('ci/release-models/pins/' + v)));
          if (retained.get(v)) continue;
        }
        keys.push(o.key);
        if (!removed.includes(v)) removed.push(v);
      }
    }
    cursor = page.truncated ? page.cursor : undefined;
  } while (cursor);
  for (let i = 0; i < keys.length; i += 1000) await env.FILES.delete(keys.slice(i, i + 1000));
  return removed;
}
