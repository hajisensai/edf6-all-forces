// node --test test/*.test.mjs  (Node 22.5+: node:sqlite)
// The test page's side of the worker: reports' handling status, case states, and builds sent in parts.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { DatabaseSync } from 'node:sqlite';
import { readFileSync } from 'node:fs';
import { d1 } from './d1.mjs';
import worker, { REPORT_STATUSES } from '../src/worker.js';

// R2 as far as the worker uses it: put / get / delete and multipart (parts kept apart until complete()).
function r2() {
  const objects = new Map();
  const uploads = new Map();
  let next = 0;
  const handle = (key, uploadId) => ({
    uploadId,
    async uploadPart(partNumber, data) {
      const up = uploads.get(uploadId);
      if (!up || up.key !== key) throw new Error('no such upload');
      up.parts.set(partNumber, new Uint8Array(data));
      return { partNumber, etag: `etag-${uploadId}-${partNumber}` };
    },
    async complete(list) {
      const up = uploads.get(uploadId);
      if (!up || up.key !== key) throw new Error('no such upload');
      const chunks = list.map((p) => {
        if (p.etag !== `etag-${uploadId}-${p.partNumber}` || !up.parts.has(p.partNumber)) throw new Error('bad part');
        return up.parts.get(p.partNumber);
      });
      const all = new Uint8Array(chunks.reduce((n, c) => n + c.length, 0));
      let at = 0;
      for (const c of chunks) { all.set(c, at); at += c.length; }
      uploads.delete(uploadId);
      objects.set(key, all);
      return { key, size: all.length };
    },
    async abort() { uploads.delete(uploadId); },
  });
  return {
    objects, uploads,
    async put(key, data, options = {}) {
      const bytes = new Uint8Array(data instanceof ArrayBuffer ? data : await new Response(data).arrayBuffer());
      if (options.onlyIf?.get('If-None-Match') === '*' && objects.has(key)) return null;
      objects.set(key, bytes);
      return { key, size: bytes.length };
    },
    async get(key) {
      const v = objects.get(key);
      return v ? { body: v, size: v.length, httpMetadata: {} } : null;
    },
    async delete(key) { objects.delete(key); },
    async createMultipartUpload(key) {
      const id = 'u' + (++next);
      uploads.set(id, { key, parts: new Map() });
      return handle(key, id);
    },
    resumeMultipartUpload(key, id) { return handle(key, id); },
  };
}

const env = () => ({
  ACCOUNTS: 'alice:pw:tester,dev:pw:dev', SESSION_SECRET: 's', DB: d1(), FILES: r2(),
  ASSETS: { fetch: () => new Response('<p>page</p>', { headers: { 'content-type': 'text/html' } }) },
});
const call = (e, path, { user = 'dev', method = 'GET', data, raw, headers = {} } = {}) => worker.fetch(new Request('https://edf6.test' + path, {
  method,
  headers: { authorization: 'Basic ' + btoa(user + ':pw'), ...(data ? { 'content-type': 'application/json' } : {}), ...headers },
  body: data ? JSON.stringify(data) : raw,
}), e);
const addReport = async (e, note = '炸了') => {
  const form = new FormData();
  form.set('result', 'new');
  form.set('note', note);
  return (await (await call(e, '/api/report', { user: 'alice', method: 'POST', raw: form })).json()).id;
};
const sha256 = async (bytes) => [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))].map((b) => b.toString(16).padStart(2, '0')).join('');

test('download feedback accepts a guest attachment and only developers can read it', async () => {
  const e = env();
  const submit = (origin, fields = {}) => {
    const form = new FormData();
    form.set('note', '复现步骤\u202e');
    form.set('version', '9ae9ff0');
    form.set('case_id', '1');
    form.append('file', new File(['sample log'], 'game.log'));
    return worker.fetch(new Request('https://edf6.test/api/download-feedback', {
      method: 'POST', body: form, headers: { 'cf-connecting-ip': '192.0.2.10', ...(origin ? { origin } : {}), ...fields },
    }), e);
  };
  assert.equal((await submit()).status, 403);
  assert.equal((await submit('https://offsite.test')).status, 403);
  assert.equal((await submit('https://edf6.test', { 'content-length': String(26 * 1024 * 1024) })).status, 413);
  const response = await submit('https://edf6.test');
  assert.equal(response.status, 201);
  const { id, files } = await response.json();
  assert.equal(files, 1);
  const state = await (await call(e, '/api/state')).json();
  const record = state.reports.find((row) => row.id === id);
  assert.equal(record.note, '复现步骤');
  assert.equal(record.case_id, null);
  assert.equal(record.version, '9ae9ff0');
  assert.deepEqual((await (await call(e, '/api/state', { user: 'alice' })).json()).reports, []);
  const filePath = `/file/${record.files[0].id}`;
  assert.equal((await call(e, filePath, { user: 'alice' })).status, 404);
  assert.equal((await worker.fetch(new Request('https://edf6.test' + filePath), e)).status, 401);
  assert.equal(await (await call(e, filePath)).text(), 'sample log');
  for (let i = 0; i < 4; i++) assert.equal((await submit('https://edf6.test')).status, 201);
  assert.equal((await submit('https://edf6.test')).status, 429);
  assert.equal((await submit('https://edf6.test', { 'cf-connecting-ip': '192.0.2.11' })).status, 201);
});

test('a failed feedback upload removes the report and any files already saved', async (t) => {
  const e = env();
  const put = e.FILES.put.bind(e.FILES);
  e.FILES.put = (key, ...args) => {
    if (key.endsWith('-failed.log')) throw new Error('simulated R2 failure');
    return put(key, ...args);
  };
  t.mock.method(console, 'error', () => {});
  const form = new FormData();
  form.append('file', new File(['saved first'], 'first.log'));
  form.append('file', new File(['write fails'], 'failed.log'));
  const result = await worker.fetch(new Request('https://edf6.test/api/download-feedback', {
    method: 'POST', body: form, headers: { origin: 'https://edf6.test' },
  }), e);
  assert.equal(result.status, 500);
  assert.equal(e.FILES.objects.size, 0);
  assert.deepEqual((await (await call(e, '/api/state')).json()).reports, []);
});

test('reports: a new one is 待处理; developers set the handling status, testers cannot', async () => {
  const e = env();
  const id = await addReport(e);
  const st = async () => (await (await call(e, '/api/state', { user: 'alice' })).json()).reports.find((r) => r.id === id);
  assert.equal((await st()).status, 'open');
  assert.equal((await call(e, '/api/report_status', { user: 'alice', method: 'POST', data: { report_id: id, status: 'done' } })).status, 403);
  assert.equal((await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status: 'finished' } })).status, 400);
  assert.equal((await call(e, '/api/report_status', { method: 'POST', data: { report_id: 999, status: 'done' } })).status, 404);
  assert.equal((await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status: 'doing' } })).status, 200);
  assert.equal((await st()).status, 'doing');
  assert.ok((await st()).status_at > 0);
  for (const s of REPORT_STATUSES) {
    assert.equal((await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status: s } })).status, 200);
  }
});

test('reports: a reply can mark the report done in the same step; without a status it leaves it alone', async () => {
  const e = env();
  const id = await addReport(e);
  await call(e, '/api/reply', { method: 'POST', data: { report_id: id, text: '看一下' } });
  let r = (await (await call(e, '/api/state')).json()).reports[0];
  assert.equal(r.status, 'open');
  assert.equal(r.reply, '看一下');
  assert.equal((await call(e, '/api/reply', { method: 'POST', data: { report_id: id, text: '已修 abc1234', status: 'nope' } })).status, 400);
  await call(e, '/api/reply', { method: 'POST', data: { report_id: id, text: '已修 abc1234', status: 'done' } });
  r = (await (await call(e, '/api/state')).json()).reports[0];
  assert.equal(r.status, 'done');
  assert.equal(r.reply, '已修 abc1234');
});

test('reports: the reporter follows up its own: progress, more text and files, withdraw while unhandled', async () => {
  const e = { ...env(), ACCOUNTS: 'alice:pw:tester,bob:pw:tester,dev:pw:dev' };
  const id = await addReport(e);
  const other = await addReport(e, '别的');
  await call(e, '/api/reply', { method: 'POST', data: { report_id: id, text: '在看', status: 'doing' } });
  const mine = async (user = 'alice', ids = `${id},${other},x,999`) => (await (await call(e, '/api/report/mine?ids=' + ids, { user })).json()).reports;
  const r = (await mine()).find((x) => x.id === id);
  assert.equal(r.status, 'doing');
  assert.equal(r.reply, '在看');
  assert.ok(r.reply_at > 0);
  assert.equal((await mine()).length, 2);
  assert.deepEqual(await mine('bob'), []);   // not bob's
  assert.deepEqual(await mine('alice', ''), []);

  const append = (user, form) => call(e, '/api/report/append', { user, method: 'POST', raw: form });
  const form = new FormData();
  form.set('report_id', String(id));
  form.set('note', '换了存档还是一样');
  form.append('file', new File([new Uint8Array([1, 2, 3])], 'shot.png', { type: 'image/png' }));
  assert.deepEqual(await (await append('alice', form)).json(), { id, files: 1 });
  const state = (await (await call(e, '/api/state', { user: 'alice' })).json()).reports.find((x) => x.id === id);
  assert.match(state.note, /^炸了\n\n—— 补充 .* UTC ——\n换了存档还是一样$/);
  assert.equal(state.files.length, 1);
  assert.equal((await append('bob', form)).status, 404);
  const empty = new FormData();
  empty.set('report_id', String(id));
  assert.equal((await append('alice', empty)).status, 400);

  const withdraw = (user, rid) => call(e, '/api/report/withdraw', { user, method: 'POST', data: { report_id: rid } });
  assert.equal((await withdraw('bob', other)).status, 404);
  assert.equal((await withdraw('alice', other)).status, 200);
  assert.equal((await mine()).find((x) => x.id === other).status, 'closed');
  assert.equal((await withdraw('alice', other)).status, 409);   // already closed
  await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status: 'done' } });
  assert.equal((await withdraw('alice', id)).status, 409);      // the developer concluded it
});

test('reports: retract one supplement of your own', async () => {
  const e = { ...env(), ACCOUNTS: 'alice:pw:tester,bob:pw:tester,dev:pw:dev' };
  const id = await addReport(e);
  const retract = (user, rid, contains) => call(e, '/api/report/retract', { user, method: 'POST', data: { report_id: rid, contains } });
  const append = async (note) => {
    const f = new FormData();
    f.set('report_id', String(id));
    f.set('note', note);
    assert.equal((await call(e, '/api/report/append', { user: 'alice', method: 'POST', raw: f })).status, 200);
  };
  const note = async () => (await (await call(e, '/api/state', { user: 'alice' })).json()).reports.find((x) => x.id === id).note;
  assert.equal((await retract('alice', id)).status, 404);   // nothing appended yet
  await append('第一段');
  await append('第二段');
  await append('第三段');
  assert.equal((await retract('bob', id)).status, 404);     // not bob's
  const res = await retract('alice', id, '第一');
  assert.equal(res.status, 200);
  assert.deepEqual(await res.json(), { ok: true, removed: '第一段' });
  assert.doesNotMatch(await note(), /第一段/);
  assert.match(await note(), /第二段[\s\S]*第三段/);
  assert.equal((await retract('alice', id, '不存在')).status, 404);
  assert.deepEqual(await (await retract('alice', id)).json(), { ok: true, removed: '第三段' });
  assert.match(await note(), /^炸了\n\n—— 补充 .* UTC ——\n第二段$/);
  assert.deepEqual(await (await retract('alice', id)).json(), { ok: true, removed: '第二段' });
  assert.equal(await note(), '炸了');
  assert.equal((await retract('alice', id)).status, 404);
  for (const status of ['done', 'verify', 'closed']) {
    await append('x');
    await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status } });
    assert.equal((await retract('alice', id)).status, 409, status);
    await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status: 'open' } });
    assert.equal((await retract('alice', id)).status, 200);
  }
});

test('cases: done (已完成) is a state of its own', async () => {
  const e = env();
  const { id } = await (await call(e, '/api/case', { method: 'POST', data: { title: 't' } })).json();
  assert.equal((await call(e, '/api/case', { method: 'POST', data: { id, status: 'done' } })).status, 200);
  assert.equal((await (await call(e, '/api/state')).json()).cases[0].status, 'done');
  assert.equal((await call(e, '/api/case', { method: 'POST', data: { id, status: 'finished' } })).status, 400);
});

test('builds in parts: start, parts, finish record the uploader\'s size and hash; the download is the whole zip', async () => {
  const e = env();
  const zip = new Uint8Array(23 * 1024).map((_, i) => (i * 31) & 255);
  const sha = await sha256(zip);
  const name = 'EDF6VehicleCrew-0.8.0-build.abc1234.zip';
  assert.equal((await call(e, `/api/build/start?name=${name}`, { user: 'alice', method: 'POST', data: {} })).status, 403);
  const { upload_id: up } = await (await call(e, `/api/build/start?name=${name}`, { method: 'POST', data: {} })).json();
  const parts = [];
  for (let n = 1, at = 0; at < zip.length; n++, at += 10 * 1024) {
    const res = await call(e, `/api/build/part?name=${name}&upload_id=${up}&part=${n}`, { method: 'PUT', raw: zip.slice(at, at + 10 * 1024) });
    assert.equal(res.status, 200);
    parts.push(await res.json());
  }
  assert.equal(parts.length, 3);
  const fin = await call(e, `/api/build/finish?name=${name}&version=0.8.0-build.abc1234&channel=nightly&commit=abc1234&upload_id=${up}`, {
    method: 'POST', data: { parts, size: zip.length, sha256: sha }, headers: { 'x-notes': encodeURIComponent('main abc1234\n说明') },
  });
  assert.equal(fin.status, 200);
  assert.deepEqual(await fin.json(), { name, sha256: sha, size: zip.length });
  const latest = await (await call(e, '/api/latest?channel=nightly', { user: 'alice' })).json();
  assert.equal(latest.sha256, sha);
  assert.equal(latest.notes, 'main abc1234\n说明');
  const dl = await call(e, '/dl/' + name, { user: 'alice' });
  assert.equal(await sha256(new Uint8Array(await dl.arrayBuffer())), sha);
});

test('builds in parts: a size that does not add up is discarded; bad requests are refused', async () => {
  const e = env();
  const name = 'x.zip';
  const { upload_id: up } = await (await call(e, `/api/build/start?name=${name}`, { method: 'POST', data: {} })).json();
  const part = await (await call(e, `/api/build/part?name=${name}&upload_id=${up}&part=1`, { method: 'PUT', raw: new Uint8Array(100) })).json();
  const fin = await call(e, `/api/build/finish?name=${name}&version=v&upload_id=${up}`, {
    method: 'POST', data: { parts: [part], size: 101, sha256: 'a'.repeat(64) },
  });
  assert.equal(fin.status, 400);
  assert.equal(e.FILES.objects.has('builds/x.zip'), false);
  assert.equal((await (await call(e, '/api/state')).json()).builds.length, 0);
  assert.equal((await call(e, `/api/build/start?name=x.exe`, { method: 'POST', data: {} })).status, 400);
  assert.equal((await call(e, `/api/build/part?name=${name}&upload_id=${up}&part=0`, { method: 'PUT', raw: new Uint8Array(1) })).status, 400);
  assert.equal((await call(e, `/api/build/part?name=${name}&part=1`, { method: 'PUT', raw: new Uint8Array(1) })).status, 400);
  const bad = await call(e, `/api/build/finish?name=${name}&version=v&upload_id=${up}`, { method: 'POST', data: { parts: [part], size: 100, sha256: 'xyz' } });
  assert.equal(bad.status, 400);
  const { upload_id: up2 } = await (await call(e, `/api/build/start?name=${name}`, { method: 'POST', data: {} })).json();
  assert.equal((await call(e, `/api/build/abort?name=${name}&upload_id=${up2}`, { method: 'POST', data: {} })).status, 200);
  assert.equal(e.FILES.uploads.size, 0);
});

test('failed and competing multipart uploads preserve a published build and its metadata', async () => {
  const e = env();
  const name = 'protected.zip';
  const original = new Uint8Array([1, 2, 3]);
  assert.equal((await call(e, `/api/build?name=${name}&version=original`, { method: 'PUT', raw: original })).status, 200);
  const old = (await (await call(e, '/api/state')).json()).builds[0];
  const upload = async (size) => {
    const { upload_id: up } = await (await call(e, `/api/build/start?name=${name}`, { method: 'POST', data: {} })).json();
    const part = await (await call(e, `/api/build/part?name=${name}&upload_id=${up}&part=1`, {
      method: 'PUT', raw: new Uint8Array([9, 8]),
    })).json();
    return call(e, `/api/build/finish?name=${name}&version=replacement&upload_id=${up}`, {
      method: 'POST', data: { parts: [part], size, sha256: 'a'.repeat(64) },
    });
  };
  assert.equal((await upload(3)).status, 400);
  assert.equal((await upload(2)).status, 409);
  assert.equal((await call(e, `/api/build?name=${name}&version=replacement`, {
    method: 'PUT', raw: new Uint8Array([9]),
  })).status, 409);
  assert.deepEqual(new Uint8Array(await (await call(e, '/dl/' + name)).arrayBuffer()), original);
  assert.deepEqual((await (await call(e, '/api/state')).json()).builds[0], old);
  assert.deepEqual([...e.FILES.objects.keys()], ['builds/' + name]);
  assert.equal(e.FILES.uploads.size, 0);
});

test('uploads started together have isolated staging keys and only one publishes the name', async () => {
  const e = env();
  const name = 'race.zip';
  const starts = await Promise.all([1, 2].map(async (byte) => {
    const { upload_id: up } = await (await call(e, `/api/build/start?name=${name}`, { method: 'POST', data: {} })).json();
    const part = await (await call(e, `/api/build/part?name=${name}&upload_id=${up}&part=1`, {
      method: 'PUT', raw: new Uint8Array([byte]),
    })).json();
    return { up, part, byte };
  }));
  assert.notEqual(starts[0].up, starts[1].up);
  const finishes = await Promise.all(starts.map(({ up, part, byte }) => call(e,
    `/api/build/finish?name=${name}&version=v${byte}&upload_id=${up}`, {
      method: 'POST', data: { parts: [part], size: 1, sha256: String(byte).repeat(64) },
    })));
  assert.deepEqual(finishes.map((r) => r.status).sort(), [200, 409]);
  const winner = starts[finishes.findIndex((r) => r.status === 200)];
  assert.deepEqual(new Uint8Array(await (await call(e, '/dl/' + name)).arrayBuffer()), new Uint8Array([winner.byte]));
  assert.deepEqual([...e.FILES.objects.keys()], ['builds/' + name]);
});

test('migration 0001 adds the handling status to a database made before it, keeping the reports', () => {
  const db = new DatabaseSync(':memory:');
  const schema = readFileSync(new URL('../schema.sql', import.meta.url), 'utf8');
  const before = schema.replace(/,\r?\n\s*status TEXT NOT NULL DEFAULT 'open'[^\n]*\n\s*status_at INTEGER\r?\n/, '\n');
  assert.notEqual(before, schema);
  db.exec(before);
  db.prepare("INSERT INTO reports (author, result, note, at) VALUES ('t', 'fail', 'old', 1)").run();
  db.exec(readFileSync(new URL('../migrations/0001-report-status.sql', import.meta.url), 'utf8'));
  const r = db.prepare('SELECT * FROM reports').get();
  assert.equal(r.note, 'old');
  assert.equal(r.status, 'open');
  assert.equal(r.status_at, null);
  const cols = (sql) => sql.prepare("SELECT name FROM pragma_table_info('reports') ORDER BY name").all().map((c) => c.name);
  const fresh = new DatabaseSync(':memory:');
  fresh.exec(schema);
  assert.deepEqual(cols(db), cols(fresh));
});
