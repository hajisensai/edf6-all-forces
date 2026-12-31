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
  const uploaded = new Map();   // key -> Date, for list(); a test ages an object by setting it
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
      uploaded.set(key, new Date());
      return { key, size: all.length };
    },
    async abort() { uploads.delete(uploadId); },
  });
  return {
    objects, uploads, uploaded,
    async put(key, data, options = {}) {
      const bytes = new Uint8Array(data instanceof ArrayBuffer ? data : await new Response(data).arrayBuffer());
      if (options.onlyIf?.get('If-None-Match') === '*' && objects.has(key)) return null;
      objects.set(key, bytes);
      uploaded.set(key, new Date());
      return { key, size: bytes.length };
    },
    async head(key) {
      const v = objects.get(key);
      return v ? { key, size: v.length, httpMetadata: {}, httpEtag: `"etag-${key}-${v.length}"` } : null;
    },
    async get(key, opts = {}) {
      const v = objects.get(key);
      if (!v) return null;
      const r = opts.range;
      const body = r ? v.slice(r.offset, r.offset + r.length) : v;
      return { body, size: v.length, httpMetadata: {}, httpEtag: `"etag-${key}-${v.length}"` };
    },
    async delete(keys) { for (const k of [].concat(keys)) objects.delete(k); },
    async list({ prefix = '', cursor } = {}) {   // two keys a page: callers must follow the cursor
      const keys = [...objects.keys()].filter((k) => k.startsWith(prefix) && (!cursor || k > cursor)).sort();
      const page = keys.slice(0, 2);
      return { objects: page.map((key) => ({ key, uploaded: uploaded.get(key) })), truncated: keys.length > 2, cursor: page.at(-1) };
    },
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

const MACHINE = 'ab'.repeat(32);
const zip = (text = 'sample log') => new File([new Uint8Array([0x50, 0x4b, 0x03, 0x04]), text], 'logs-20261130.zip');
const exeFeedback = (e, { machine = MACHINE, ip = '192.0.2.10', headers = {}, fields = {}, logs = [zip()], shots = [] } = {}) => {
  const form = new FormData();
  form.set('note', '复现步骤' + String.fromCharCode(0x202e));   // a direction override: cleaned away
  form.set('version', 'EDF6VehicleCrew-2.0.0-build.abc1234');
  form.set('client', 'Windows 10.0.26200\n EDF.dll 0x678CCB46 (Steam)');
  form.set('case_id', '1');
  for (const [k, v] of Object.entries(fields)) { if (v === null) form.delete(k); else form.set(k, v); }
  for (const f of logs) form.append('logs', f);
  for (const f of shots) form.append('file', f);
  return worker.fetch(new Request('https://edf6.test/api/exe-feedback', {
    method: 'POST', body: form,
    headers: { 'cf-connecting-ip': ip, ...(machine ? { 'x-edf6-machine': machine } : {}), ...headers },
  }), e);
};

test('exe feedback: logs, version and machine id required; only developers read it', async () => {
  const e = env();
  // A page (any origin, this site's own too) cannot post it: feedback comes from the installer exe.
  assert.equal((await exeFeedback(e, { headers: { origin: 'https://edf6.test' } })).status, 403);
  assert.equal((await exeFeedback(e, { headers: { origin: 'https://offsite.test' } })).status, 403);
  assert.equal((await exeFeedback(e, { machine: '' })).status, 400);
  assert.equal((await exeFeedback(e, { machine: 'not-a-hash' })).status, 400);
  assert.equal((await exeFeedback(e, { headers: { 'content-length': String(26 * 1024 * 1024) } })).status, 413);
  assert.equal((await exeFeedback(e, { logs: [] })).status, 400);
  assert.equal((await exeFeedback(e, { logs: [new File(['plain text'], 'logs.zip')] })).status, 400);
  assert.equal((await exeFeedback(e, { fields: { version: null } })).status, 400);
  assert.equal((await exeFeedback(e, { shots: [new File(['x'], 'run.exe')] })).status, 400);
  const five = Array.from({ length: 5 }, (_, i) => new File(['img'], `shot${i}.png`));
  assert.equal((await exeFeedback(e, { shots: five })).status, 400);
  const response = await exeFeedback(e, { shots: [new File(['png bytes'], 'shot.png')] });
  assert.equal(response.status, 201);
  const { id, files } = await response.json();
  assert.equal(files, 2);
  const state = await (await call(e, '/api/state')).json();
  const record = state.reports.find((row) => row.id === id);
  assert.equal(record.author, '@player');
  assert.equal(record.source, 'exe');
  assert.equal(record.note, '复现步骤');
  assert.equal(record.case_id, null);
  assert.equal(record.machine_id, MACHINE);
  assert.equal(record.client, 'Windows 10.0.26200 EDF.dll 0x678CCB46 (Steam)');
  assert.deepEqual(record.files.map((f) => f.name), ['logs-20261130.zip', 'shot.png']);
  // the developer console lists it with its machine id, and finds it by that id
  const list = await (await call(e, '/api/dev/reports?status=all&q=' + MACHINE.slice(0, 10))).json();
  assert.deepEqual(list.reports.map((r) => [r.id, r.machine_id, r.source]), [[id, MACHINE, 'exe']]);
  assert.equal((await (await call(e, `/api/dev/reports/${id}`)).json()).report.client, record.client);
  assert.equal((await (await call(e, '/api/reports?since=0')).json()).reports[0].machine_id, MACHINE);
  // a tester sees none of it
  assert.deepEqual((await (await call(e, '/api/state', { user: 'alice' })).json()).reports, []);
  const filePath = `/file/${record.files[0].id}`;
  assert.equal((await call(e, filePath, { user: 'alice' })).status, 404);
  assert.equal((await worker.fetch(new Request('https://edf6.test' + filePath), e)).status, 401);
  assert.equal((await call(e, filePath)).status, 200);
  assert.equal((await (await call(e, '/api/report/mine?ids=' + id, { user: 'alice' })).json()).reports.length, 0);
});

test('exe feedback: 20 an hour per source IP and per machine id', async () => {
  const e = env();
  for (let i = 0; i < 20; i++) assert.equal((await exeFeedback(e, { machine: (i % 2 ? 'cd' : 'ef').repeat(32) })).status, 201, `#${i}`);
  assert.equal((await exeFeedback(e, { machine: '12'.repeat(32) })).status, 429);        // the IP is spent
  for (let i = 0; i < 10; i++) {
    assert.equal((await exeFeedback(e, { machine: 'cd'.repeat(32), ip: '192.0.2.' + (20 + i) })).status, 201);
  }
  assert.equal((await exeFeedback(e, { machine: 'cd'.repeat(32), ip: '192.0.2.99' })).status, 429);   // the machine is spent
  assert.equal((await exeFeedback(e, { machine: '34'.repeat(32), ip: '192.0.2.99' })).status, 201);   // the refusal charged neither
  // an hour later both have room again
  e.DB.raw.exec('UPDATE write_log SET at = at - 3600001');
  assert.equal((await exeFeedback(e, { machine: 'cd'.repeat(32) })).status, 201);
});

test('the download page has no feedback form any more', async () => {
  const e = env();
  const form = new FormData();
  form.set('note', 'x');
  const r = await worker.fetch(new Request('https://edf6.test/api/download-feedback', {
    method: 'POST', body: form, headers: { origin: 'https://edf6.test' },
  }), e);
  assert.equal(r.status, 401);
  const page = readFileSync(new URL('../public/download.html', import.meta.url), 'utf8');
  assert.doesNotMatch(page, /<form|download-feedback/);
  assert.doesNotMatch(readFileSync(new URL('../public/download.js', import.meta.url), 'utf8'), /feedback/);
});

test('migration 0012 adds the machine id and system columns; the download form reports become @player', async () => {
  const schema = readFileSync(new URL('../schema.sql', import.meta.url), 'utf8');
  const before = before0016().replace(/,\r?\n\s*machine_id TEXT[^\n]*\n\s*client TEXT[^\n]*\n/, '\n');
  assert.notEqual(before, schema);
  const e = env();
  e.DB.raw.exec('DROP TABLE reports; DROP TABLE write_log;');
  e.DB.raw.exec(before);
  e.DB.raw.exec("INSERT INTO reports (author, result, note, at) VALUES ('@download', 'new', 'old guest report', 1)");
  e.DB.raw.exec("INSERT INTO write_log (author, at) VALUES ('download-feedback:abc', 1), ('alice', 1)");
  e.DB.raw.exec(readFileSync(new URL('../migrations/0012-exe-feedback.sql', import.meta.url), 'utf8'));
  e.DB.raw.exec(migration0016());
  const r = e.DB.raw.prepare('SELECT * FROM reports').get();
  assert.deepEqual([r.author, r.machine_id, r.client], ['@player', '', '']);
  assert.deepEqual(e.DB.raw.prepare('SELECT author FROM write_log').all().map((x) => x.author), ['alice']);
  assert.equal((await (await call(e, '/api/state')).json()).reports.length, 1);
  assert.deepEqual((await (await call(e, '/api/state', { user: 'alice' })).json()).reports, []);
});

test('a failed feedback upload removes the report and any files already saved', async (t) => {
  const e = env();
  const put = e.FILES.put.bind(e.FILES);
  e.FILES.put = (key, ...args) => {
    if (key.endsWith('-failed.png')) throw new Error('simulated R2 failure');
    return put(key, ...args);
  };
  t.mock.method(console, 'error', () => {});
  const result = await exeFeedback(e, { shots: [new File(['write fails'], 'failed.png')] });
  assert.equal(result.status, 500);
  assert.equal(e.FILES.objects.size, 0);
  assert.deepEqual((await (await call(e, '/api/state')).json()).reports, []);
});

const callsTitle = '[d3d-calls] D3D11 调用记录 2026-12';

test('call reports: the state list, downloads and supplements share developer visibility', async () => {
  const e = env();
  const post = async (user, note, flag) => {
    const form = new FormData();
    form.set('result', 'info');
    form.set('note', note);
    form.set('dev_only', flag);  // never trust a client to set the policy
    form.append('file', zip());
    const res = await call(e, '/api/report', { user, method: 'POST', raw: form });
    assert.equal(res.status, 200);
    return (await res.json()).id;
  };
  const id = await post('dev', callsTitle + '\nfirst session', '0');
  const regular = await post('alice', 'ordinary feedback', '1');
  const duplicateTitle = await post('alice', callsTitle, '1');
  const list = async (user) => (await (await call(e, '/api/state', { user })).json()).reports;
  const all = await list('dev');
  assert.deepEqual(all.map((r) => r.id), [duplicateTitle, regular, id]);
  assert.deepEqual((await list('alice')).map((r) => r.id), [duplicateTitle, regular]);
  const download = (file, user, method = 'GET', headers = {}) => call(e, '/file/' + file.id, { user, method, headers });
  const first = all[2].files[0];
  for (const method of ['GET', 'HEAD']) {
    assert.equal((await download(first, 'alice', method)).status, 404);
    assert.equal((await download(first, 'dev', method)).status, 200);
    assert.equal((await download(all[1].files[0], 'alice', method)).status, 200);
  }
  const range = { range: 'bytes=0-1' };
  assert.equal((await download(first, 'alice', 'GET', range)).status, 404);
  assert.equal((await download(first, 'dev', 'GET', range)).status, 206);
  const append = new FormData();
  append.set('report_id', String(id));
  append.append('file', zip('next session'));
  const add = (user) => call(e, '/api/report/append', { method: 'POST', raw: append, user });
  assert.equal((await add('alice')).status, 404);
  // The CLI closes a monthly record before uploading the first ZIP.
  assert.equal((await call(e, '/api/report_status', { method: 'POST', data: { report_id: id, status: 'closed' } })).status, 200);
  assert.equal((await add('dev')).status, 200);
  const pulled = (await (await call(e, '/api/reports?since=0')).json()).reports.find((r) => r.id === id);
  assert.equal(pulled.files.length, 2);
  const next = pulled.files.find((file) => file.id !== first.id);
  assert.equal((await download(next, 'dev')).status, 200);
  assert.equal((await download(next, 'alice')).status, 404);
  assert.deepEqual((await list('alice')).map((r) => r.id), [duplicateTitle, regular]);
});

test('call reports: retaining the author name does not keep developer access', async () => {
  const e = env();
  const ordinary = await addReport(e);
  e.ACCOUNTS = 'alice:pw:dev,dev:pw:dev';
  const id = await addReport(e, callsTitle);
  const append = new FormData();
  append.set('report_id', String(id));
  append.set('note', 'internal');
  const add = (user) => call(e, '/api/report/append', { method: 'POST', raw: append, user });
  assert.equal((await add('dev')).status, 200);
  // A corrected title cannot change the access level of an existing report.
  e.DB.raw.prepare("UPDATE reports SET note=replace(note, ?, 'corrected') WHERE id=?").run(callsTitle, id);
  e.ACCOUNTS = 'alice:pw:tester,dev:pw:dev';
  const mine = async (user) => (await (await call(e, `/api/report/mine?ids=${ordinary},${id}`, { user })).json()).reports;
  assert.deepEqual((await mine('alice')).map((r) => r.id), [ordinary]);
  assert.equal((await mine('dev')).length, 2);
  assert.equal((await add('alice')).status, 404);
  for (const action of ['retract', 'withdraw']) {
    const res = await call(e, '/api/report/' + action, { user: 'alice', method: 'POST', data: { report_id: id } });
    assert.equal(res.status, 404);
  }
  const detail = (await (await call(e, '/api/dev/reports/' + id)).json()).report;
  assert.equal(detail.status, 'open');
  assert.match(detail.note, /internal$/);
});

test('call reports: promotion never sends an older client ZIP to a public report', async () => {
  const e = env();
  const id = await addReport(e, callsTitle);
  const state = async (user) => (await call(e, '/api/state', { user })).json();
  assert.equal((await state('alice')).me.private_calls, false);
  e.ACCOUNTS = 'alice:pw:dev,bob:pw:tester';
  assert.equal((await state('alice')).me.private_calls, true);
  const form = new FormData();
  form.set('report_id', String(id));
  form.append('file', zip(), 'd3d-calls-aaaabbbbccccdddd-111122223333.zip');
  const res = await call(e, '/api/report/append', { user: 'alice', method: 'POST', raw: form });
  assert.equal(res.status, 409);
  assert.equal(e.FILES.objects.size, 0);
  const fresh = new FormData();
  fresh.set('result', 'info');
  fresh.set('note', callsTitle);
  const receipt = await (await call(e, '/api/report', { user: 'alice', method: 'POST', raw: fresh })).json();
  assert.equal(receipt.dev_only, 1);
  form.set('report_id', String(receipt.id));
  assert.equal((await call(e, '/api/report/append', { user: 'alice', method: 'POST', raw: form })).status, 200);
  const rows = (await state('bob')).reports;
  assert.deepEqual(rows.map((r) => r.id), [id]);
  assert.deepEqual(rows[0].files, []);
});

test('call reports: hidden records do not consume the most recent 200 tester entries', async () => {
  const e = env();
  const id = await addReport(e);
  const create = e.DB.raw.prepare("INSERT INTO reports (author, result, at, dev_only) VALUES ('dev', 'info', 1, 1)");
  for (let i = 0; i < 200; i++) create.run();
  const reports = async (user) => (await (await call(e, '/api/state', { user })).json()).reports;
  assert.deepEqual((await reports('alice')).map((r) => r.id), [id]);
  assert.equal((await reports('dev')).length, 200);
});

function before0016() {
  const schema = readFileSync(new URL('../schema.sql', import.meta.url), 'utf8');
  const old = schema.replace(/^ *dev_only INTEGER [^\n]*\n/m, '');
  assert.notEqual(old, schema);
  return old;
}
const migration0016 = () => readFileSync(new URL('../migrations/0016-dev-only-reports.sql', import.meta.url), 'utf8');

test('migration 0016 protects existing monthly call records and leaves ordinary reports alone', async () => {
  const e = env();
  const db = e.DB.raw;
  db.exec('DROP TABLE reports;');
  db.exec(before0016());
  const create = db.prepare("INSERT INTO reports (author, result, note, machine_id, at) VALUES (?, 'info', ?, ?, 1)");
  create.run('dev', callsTitle + '\n每个附件是一局自动测试的调用记录。', '');
  create.run('dev', 'example: ' + callsTitle, '');
  create.run('@player', callsTitle, MACHINE);
  create.run('alice', callsTitle + ' extra', '');
  create.run('alice', '[d3d-calls] D3D11 调用记录 2026-13', '');
  db.prepare("INSERT INTO reports (author, result, note, at) VALUES ('alice','new',?,1)").run(callsTitle);
  db.prepare("INSERT INTO reports (author, result, note, at) VALUES ('old','new',?,1)").run(callsTitle + '\r\nnotes');
  create.run('alice', callsTitle + '\nThis ordinary report quotes the heading.', '');
  create.run('dev', callsTitle, '');
  db.prepare("INSERT INTO files (report_id, name, size, r2_key) VALUES (7,'d3d-calls-1111222233334444.zip',3,'legacy')").run();
  db.prepare("INSERT INTO files (report_id, name, size, r2_key) VALUES (1,'old.zip',3,'old')").run();
  await e.FILES.put('legacy', 'zip');
  await e.FILES.put('old', 'old');
  db.exec(migration0016());
  assert.deepEqual(db.prepare('SELECT dev_only FROM reports ORDER BY id').all().map((r) => r.dev_only), [1, 0, 0, 0, 0, 0, 1, 0, 1]);
  const visible = (await (await call(e, '/api/state', { user: 'alice' })).json()).reports;
  assert.deepEqual(visible.map((r) => r.id), [8, 6, 5, 4, 2]);
  for (const [path, contents] of [['/file/1', 'zip'], ['/file/2', 'old']]) {
    assert.equal((await call(e, path, { user: 'alice' })).status, 404);
    assert.equal(await (await call(e, path)).text(), contents);
  }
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
  assert.equal(dl.headers.get('accept-ranges'), 'bytes');
  assert.ok(dl.headers.get('etag'));
  assert.equal(await sha256(new Uint8Array(await dl.arrayBuffer())), sha);

  // HEAD and Range requests (multi-threaded download managers like IDM).
  const head = await call(e, '/dl/' + name, { user: 'alice', method: 'HEAD' });
  assert.equal(head.status, 200);
  assert.equal(head.headers.get('accept-ranges'), 'bytes');
  assert.equal(head.headers.get('content-length'), String(zip.length));
  assert.equal((await head.arrayBuffer()).byteLength, 0);
  const etag = head.headers.get('etag');

  const part1 = await call(e, '/dl/' + name, { user: 'alice', headers: { range: 'bytes=0-99' } });
  assert.equal(part1.status, 206);
  assert.equal(part1.headers.get('content-range'), `bytes 0-99/${zip.length}`);
  assert.equal(part1.headers.get('content-length'), '100');
  assert.deepEqual(new Uint8Array(await part1.arrayBuffer()), zip.slice(0, 100));

  const tail = await call(e, '/dl/' + name, { user: 'alice', headers: { range: 'bytes=-50', 'if-range': etag } });
  assert.equal(tail.status, 206);
  assert.equal(tail.headers.get('content-range'), `bytes ${zip.length - 50}-${zip.length - 1}/${zip.length}`);
  assert.deepEqual(new Uint8Array(await tail.arrayBuffer()), zip.slice(zip.length - 50));

  const stale = await call(e, '/dl/' + name, { user: 'alice', headers: { range: 'bytes=0-9', 'if-range': '"wrong"' } });
  assert.equal(stale.status, 200);
  assert.equal(stale.headers.get('content-length'), String(zip.length));
  assert.deepEqual(new Uint8Array(await stale.arrayBuffer()), zip);

  const oob = await call(e, '/dl/' + name, { user: 'alice', headers: { range: `bytes=${zip.length}-` } });
  assert.equal(oob.status, 416);
  assert.equal(oob.headers.get('content-range'), `bytes */${zip.length}`);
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
  const without0012 = before0016().replace(/,\r?\n\s*machine_id TEXT[^\n]*\n\s*client TEXT[^\n]*\n/, '\n');
  const before = without0012.replace(/,\r?\n\s*status TEXT NOT NULL DEFAULT 'open'[^\n]*\n\s*status_at INTEGER\r?\n/, '\n');
  assert.notEqual(before, schema);
  db.exec(before);
  db.prepare("INSERT INTO reports (author, result, note, at) VALUES ('t', 'fail', 'old', 1)").run();
  db.exec(readFileSync(new URL('../migrations/0001-report-status.sql', import.meta.url), 'utf8'));
  const r = db.prepare('SELECT * FROM reports').get();
  assert.equal(r.note, 'old');
  assert.equal(r.status, 'open');
  assert.equal(r.status_at, null);
  db.exec(readFileSync(new URL('../migrations/0012-exe-feedback.sql', import.meta.url), 'utf8'));
  db.exec(migration0016());
  const cols =(sql) => sql.prepare("SELECT name FROM pragma_table_info('reports') ORDER BY name").all().map((c) => c.name);
  const fresh = new DatabaseSync(':memory:');
  fresh.exec(schema);
  assert.deepEqual(cols(db), cols(fresh));
});

test('the installer store: anyone reads, a developer writes once', async () => {
  const e = env();
  const k = 'ab'.repeat(32);
  const blob = `/prebuilt/blob/${'cd'.repeat(32)}`;
  const anon = (path, init = {}) => worker.fetch(new Request('https://edf6.test' + path, init), e);
  assert.equal((await anon(`/prebuilt/${k}.json`)).status, 404);
  const body = new TextEncoder().encode('{"version":1}');
  const len = (b) => ({ 'content-length': String(b.length) });
  assert.equal((await call(e, `/api/prebuilt/${k}.json`, { user: 'alice', method: 'PUT', raw: body, headers: len(body) })).status, 403);
  assert.equal((await anon(`/api/prebuilt/${k}.json`, { method: 'PUT', body, headers: len(body) })).status, 401);
  assert.equal((await call(e, `/api/prebuilt/${k}.json`, { method: 'PUT', raw: body, headers: len(body) })).status, 200);
  const got = await anon(`/prebuilt/${k}.json`);
  assert.equal(got.status, 200);
  assert.equal(await got.text(), '{"version":1}');
  assert.match(got.headers.get('cache-control'), /immutable/);
  // write-once: other bytes under the same key change nothing
  const again = await call(e, `/api/prebuilt/${k}.json`, { method: 'PUT', raw: new TextEncoder().encode('{"other":1}'), headers: { 'content-length': '11' } });
  assert.equal((await again.json()).existed, true);
  assert.equal(await (await anon(`/prebuilt/${k}.json`)).text(), '{"version":1}');
  assert.equal((await call(e, '/api/' + blob.slice(1), { method: 'PUT', raw: new Uint8Array([1, 2, 3]), headers: { 'content-length': '3' } })).status, 200);
  assert.equal((await anon(blob, { method: 'HEAD' })).status, 200);
  assert.notEqual((await anon('/prebuilt/not-a-key.json')).status, 200);
  assert.equal((await call(e, `/api/prebuilt/${k}.json`, { user: 'alice', method: 'DELETE' })).status, 403);
  assert.equal((await call(e, `/api/prebuilt/${k}.json`, { method: 'DELETE' })).status, 200);
  assert.equal((await anon(`/prebuilt/${k}.json`)).status, 404);
});

test('build receipt survives failed retention, metadata errors still fail and the next run prunes', async () => {
  const e = env();
  e.KEEP_BUILDS = 1;
  const put = name => call(e, '/api/build?name=' + name + '.zip&version=test', {
    method: 'PUT', raw: new Uint8Array([4, 5, 6]),
  });
  const prepare = e.DB.prepare;
  let blocked = /^SELECT id, name FROM builds/;
  e.DB.prepare = sql => {
    if (blocked.test(sql)) throw new Error("D1_ERROR: Your account has exceeded D1's free tier daily row read limit.");
    return prepare(sql);
  };
  const first = await put('first');
  assert.equal(first.status, 200);
  const receipt = await first.json();
  assert.match(receipt.warning, /cleanup deferred/);
  assert.equal(receipt.size, 3);
  assert.equal(receipt.sha256, e.DB.raw.prepare('SELECT sha256 FROM builds').get().sha256);
  assert.ok(e.FILES.objects.has('builds/first.zip'));
  blocked = /^INSERT INTO builds/;
  const rejected = await put('failed');
  assert.equal(rejected.status, 503);
  assert.ok(+rejected.headers.get('retry-after') > 0);
  assert.equal(e.DB.raw.prepare('SELECT COUNT(*) n FROM builds').get().n, 1);
  e.DB.prepare = prepare;
  assert.equal((await put('last')).status, 200);
  assert.equal(e.DB.raw.prepare('SELECT name FROM builds').get().name, 'last.zip');
  assert.equal(e.FILES.objects.has('builds/first.zip'), false);
});

test('retention keeps the newest builds of each channel, and never empties one', async () => {
  const put = async (e, name, channel) => assert.equal((await call(e, `/api/build?name=${name}.zip&version=v&channel=${channel}`, {
    method: 'PUT', raw: new Uint8Array([1]),
  })).status, 200);
  const kept = (e) => [...e.FILES.objects.keys()].sort();
  for (const [keep, nightlies] of [['3', ['n3', 'n4', 'n5']], ['-1', ['n5']], [undefined, ['n4', 'n5']]]) {
    const e = env();
    e.KEEP_BUILDS = keep;
    await put(e, 'fix', 'test');
    for (const n of ['n1', 'n2', 'n3', 'n4', 'n5']) await put(e, n, 'nightly');
    const want = ['fix', ...nightlies].map((n) => `builds/${n}.zip`);
    assert.deepEqual(kept(e), want, `KEEP_BUILDS=${keep}`);
    assert.deepEqual(e.DB.raw.prepare('SELECT name FROM builds ORDER BY name').all().map((r) => 'builds/' + r.name), want);
    assert.equal((await (await call(e, '/api/latest?channel=test')).json()).name, 'fix.zip');
  }
});

test('retention sweeps day-old leftovers of failed publishes, and touches nothing else', async () => {
  const e = env();
  const old = new Date(Date.now() - 25 * 3600 * 1000);
  const publish = (name) => call(e, `/api/build?name=${name}&version=v`, { method: 'PUT', raw: new Uint8Array([1]) });
  await publish('live.zip');
  e.FILES.uploaded.set('builds/live.zip', old);
  const aged = ['builds/lost1.zip', 'builds/lost2.zip', 'builds/lost3.zip', 'build-uploads/t/x.zip'];
  const others = ['prebuilt/blob/a', 'ci/release-models/a.zip', 'ci/coop-assets/a.zip', 'share/models/v1/0/part-000', 'reports/1/log.zip'];
  for (const key of [...aged, ...others]) { await e.FILES.put(key, new Uint8Array([1]).buffer); e.FILES.uploaded.set(key, old); }
  const fresh = ['builds/publishing.zip', 'build-uploads/u/y.zip'];
  for (const key of fresh) await e.FILES.put(key, new Uint8Array([1]).buffer);
  assert.equal((await publish('next.zip')).status, 200);
  assert.deepEqual([...e.FILES.objects.keys()].sort(), ['builds/live.zip', 'builds/next.zip', ...others, ...fresh].sort());
});
