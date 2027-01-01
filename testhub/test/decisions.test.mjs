// node --test test/*.test.mjs  (Node 22.5+: node:sqlite)
// The decision board (src/decisions.js): agents write items, developers rule on them with an optimistic lock, agents
// note / close / correct, attachments in R2 served sandboxed; feedback items carry the report they come from.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { DatabaseSync } from 'node:sqlite';
import { d1 } from './d1.mjs';
import worker from '../src/worker.js';
import { decisionStage, normalizeDecision, reportIdOf } from '../src/decisions.js';

function r2() {
  const objects = new Map();
  return {
    objects,
    async put(key, data, options = {}) {
      objects.set(key, { bytes: new Uint8Array(data instanceof ArrayBuffer ? data : await new Response(data).arrayBuffer()), type: options.httpMetadata?.contentType });
      return { key };
    },
    async get(key) {
      const v = objects.get(key);
      return v ? { body: v.bytes, size: v.bytes.length, httpMetadata: { contentType: v.type } } : null;
    },
    async delete(key) { objects.delete(key); },
  };
}

const env = () => ({
  ACCOUNTS: 'alice:pw:tester,dev:pw:dev,dev2:pw:dev', SESSION_SECRET: 's', DB: d1(), FILES: r2(),
  ASSETS: { fetch: (req) => new Response('asset ' + new URL(req.url).pathname, { headers: { 'content-type': 'text/html' } }) },
});
const call = (e, path, { user = 'dev', method = 'GET', data, raw, headers = {} } = {}) => worker.fetch(new Request('https://edf6.test' + path, {
  method: data && method === 'GET' ? 'POST' : method,
  headers: { authorization: 'Basic ' + btoa(user + ':pw'), ...(data ? { 'content-type': 'application/json' } : {}), ...headers },
  body: data ? JSON.stringify(data) : raw,
}), e);
const j = async (res) => ({ status: res.status, ...(await res.json()) });
const item = (id, extra = {}) => ({ id, kind: 'pr', title: '标题 ' + id, ask: '要不要做 ' + id, rec: 'do', ...extra });
const add = async (e, ...items) => j(await call(e, '/api/decisions', { data: { items } }));
const list = async (e, sig = '') => j(await call(e, '/api/decisions' + (sig ? '?sig=' + encodeURIComponent(sig) : '')));
const one = async (e, id) => (await j(await call(e, '/api/decisions/' + id))).item;

test('decisions: developers only; testers get 403 on the API and are sent back from the pages', async () => {
  const e = env();
  assert.equal((await call(e, '/api/decisions', { user: 'alice' })).status, 403);
  assert.equal((await call(e, '/api/decisions', { user: 'alice', data: { items: [item('a')] } })).status, 403);
  assert.equal((await call(e, '/api/dev/reports', { user: 'alice' })).status, 403);
  for (const page of ['/decisions', '/decisions.html', '/decisions.js', '/dev', '/dev.html', '/dev.js']) {
    const r = await call(e, page, { user: 'alice' });
    assert.equal(r.status, 303, page);
    assert.equal(r.headers.get('location'), '/');
    assert.equal(await (await call(e, page)).text(), 'asset ' + (page.includes('.') ? page : page + '.html'), page);
  }
  assert.equal((await worker.fetch(new Request('https://edf6.test/api/decisions'), e)).status, 401);
});

test('decisions: add skips existing ids without overwriting; a bad item rejects the whole batch', async () => {
  const e = env();
  assert.deepEqual((await add(e, item('a'), item('b'))).added, ['a', 'b']);
  const again = await add(e, item('a', { title: '改过的' }), item('c'));
  assert.deepEqual([again.added, again.skipped], [['c'], ['a']]);
  assert.equal((await one(e, 'a')).title, '标题 a');
  for (const bad of [{ id: 'x y' }, item('d', { kind: 'nope' }), item('d', { rec: 'nope' }), item('d', { title: '' }),
    item('d', { choices: [{ key: 'a' }] }), item('d', { choices: [{ key: 'A' }, { key: 'b' }] }), item('d', { ask: 'x'.repeat(6001) })]) {
    const r = await add(e, item('e'), bad);
    assert.equal(r.status, 400, JSON.stringify(bad).slice(0, 80));
    assert.match(r.error, /^invalid: /);
  }
  assert.equal((await add(e, item('f'), item('f'))).status, 400);
  assert.equal((await list(e)).items.some((x) => x.id === 'e'), false);
  // Hidden characters are stripped like everywhere else on the site.
  const tags = [...'RUN'].map((c) => String.fromCodePoint(0xE0000 + c.charCodeAt(0))).join('');
  assert.equal(normalizeDecision(item('g', { title: '好' + tags + '\u202e的' })).title, '好的');
});

test('decisions: RETURNING identifies inserts despite revision triggers and missing change counts', async () => {
  const e = env();
  const original = e.DB.batch;
  const counts = [];
  e.DB.batch = async (statements) => (await original(statements)).map(({ meta, results }) => {
    counts.push(meta.changes);
    return { results, meta: {} };
  });
  const first = await add(e, item('a'));
  assert.deepEqual([first.added, first.skipped], [['a'], []]);
  const next = await add(e, item('a'), item('b'));
  assert.deepEqual([next.added, next.skipped], [['b'], ['a']]);
  assert.deepEqual(counts, [2, 0, 2]);  // an inserted row also updates decision_revision
  assert.equal((await one(e, 'a')).stage, 'todo');
});

const leftover = (extra = {}) => item('pr123-12345678', {
  kind: 'leftover', source: 'PR #123', title: 'PR #123 遗留：验证', ask: '验证', ...extra,
});
const fileLeftover = async (e, data, user) => j(await call(e, '/api/decisions/' + data.id + '/leftover', { data, user }));

test('leftover: the first write is already executable, and a lost response can be retried', async () => {
  const e = env();
  const data = leftover();
  const batch = e.DB.batch;
  // Reject any intermediate pending row, even within one transaction.
  e.DB.raw.exec(`CREATE TRIGGER no_pending AFTER INSERT ON decisions
    WHEN NEW.kind='leftover' AND NEW.verdict<>'do' BEGIN SELECT RAISE(ABORT, 'not executable'); END`);
  e.DB.batch = async (statements) => (await batch(statements)).map(({ results }) => ({ results }));
  assert.equal((await fileLeftover(e, data, 'alice')).status, 403);
  for (const bad of [{ kind: 'design' }, { rec: 'later' }, { choices: [{ key: 'a' }, { key: 'b' }] }]) {
    assert.equal((await fileLeftover(e, leftover(bad))).status, 400);
  }
  assert.equal((await list(e)).items.length, 0);
  const created = await fileLeftover(e, data);
  assert.deepEqual([created.status, created.id, created.added, created.stage], [200, data.id, true, 'exec']);
  const first = await one(e, data.id);
  assert.deepEqual([first.state, first.verdict, first.verdict_by, first.verdict_at], ['open', 'do', 'dev', first.created_at]);
  const sig = (await list(e)).sig;
  const again = await fileLeftover(e, data, 'dev2');
  assert.deepEqual([again.status, again.added, again.stage], [200, false, 'exec']);
  assert.deepEqual(await one(e, data.id), first);
  assert.deepEqual(await list(e, sig), { status: 200, sig, same: true });
});

test('leftover: two developers filing the same id do not replace one another', async () => {
  const e = env();
  const send = (name) => fileLeftover(e, leftover({ title: name }), name);
  const responses = await Promise.all([send('dev'), send('dev2')]);
  assert.deepEqual(responses.map((r) => r.added).sort(), [false, true]);
  const actor = responses[0].added ? 'dev' : 'dev2';
  const saved = await one(e, leftover().id);
  assert.deepEqual([saved.title, saved.verdict_by, saved.stage], [actor, actor, 'exec']);
  assert.equal((await list(e)).sig, 'r1');
});

test('leftover: an old interrupted insert, developer choices, notes and closed rows are read only', async () => {
  const e = env();
  const data = leftover();
  // A previous client may have gone away before posting a verdict.
  await add(e, data);
  const path = '/api/decisions/' + data.id;
  const unchanged = async (stage) => {
    const before = await one(e, data.id);
    const sig = (await list(e)).sig;
    const res = await fileLeftover(e, leftover({ title: 'other title', ask: 'other text' }));
    assert.deepEqual([res.status, res.added, res.stage, res.state, res.verdict],
      [200, false, stage, before.state, before.verdict]);
    assert.deepEqual(await one(e, data.id), before);
    assert.deepEqual(await list(e, sig), { status: 200, sig, same: true });
  };
  assert.equal((await fileLeftover(e, data)).stage, 'todo');
  await unchanged('todo');
  for (const [v, stage] of [['note', 'todo'], ['later', 'later'], ['explain', 'explain'],
    ['never', 'exec'], ['clear', 'todo']]) {
    assert.equal((await call(e, path, { user: 'dev2', data: { v, text: '保留意见' } })).status, 200);
    await unchanged(stage);
  }
  assert.equal((await call(e, path + '/close', { data: { text: '已解决' } })).status, 200);
  await unchanged('closed');
});

test('decisions: list with signature; stages follow verdicts and claude notes', async () => {
  const e = env();
  await add(e, item('a'), item('b', { choices: [{ key: 'x', label: '方案 X' }, { key: 'y', label: '方案 Y' }] }));
  const first = await list(e);
  assert.equal(first.items.length, 2);
  assert.ok(first.items.every((x) => x.stage === 'todo' && x.value === '' && Array.isArray(x.notes)));
  assert.deepEqual(await list(e, first.sig), { status: 200, sig: first.sig, same: true });

  const v = await j(await call(e, '/api/decisions/a', { data: { v: 'explain', text: '哪个文件？', base: '' } }));
  assert.equal(v.status, 200);
  assert.equal(v.item.stage, 'explain');
  assert.equal(v.item.verdict_by, 'dev');
  assert.equal(v.item.notes[0].author, 'dev');
  assert.notEqual(v.sig, first.sig);
  // Claude explains: back to 待拍.
  await new Promise((r) => setTimeout(r, 2));
  assert.equal((await call(e, '/api/decisions/a/note', { data: { text: '是 src/heli.cpp' } })).status, 200);
  const a = await one(e, 'a');
  assert.equal(a.stage, 'todo');
  assert.equal(a.notes.at(-1).author, 'claude');

  assert.equal((await call(e, '/api/decisions/b', { data: { v: 'do', base: '' } })).status, 400);   // has choices
  assert.equal((await call(e, '/api/decisions/b', { data: { v: 'choice:z', base: '' } })).status, 400);
  assert.equal((await j(await call(e, '/api/decisions/b', { data: { v: 'choice:y', base: '' } }))).item.stage, 'exec');
  assert.equal((await call(e, '/api/decisions/a', { data: { v: 'bogus', base: '' } })).status, 400);
  assert.equal((await call(e, '/api/decisions/a', { data: { v: 'note', text: '  ' } })).status, 400);
  assert.equal(decisionStage({ state: 'open', verdict: 'later' }), 'later');
  assert.equal(decisionStage({ state: 'done', verdict: 'do' }), 'closed');
});

test('decisions: the optimistic lock refuses a stale verdict (409 with the current item), same target passes, undo works', async () => {
  const e = env();
  await add(e, item('a'));
  assert.equal((await call(e, '/api/decisions/a', { user: 'dev2', data: { v: 'skip', base: '' } })).status, 200);
  const stale = await j(await call(e, '/api/decisions/a', { data: { v: 'do', text: '我要做', base: '' } }));
  assert.equal(stale.status, 409);
  assert.equal(stale.error, 'verdict_conflict');
  assert.equal(stale.item.value, 'skip');
  assert.equal(stale.item.verdict_by, 'dev2');
  assert.equal(stale.item.notes.length, 0);                                     // the note did not go in either
  // Someone else already chose the same: success, nothing rewritten.
  const same = await j(await call(e, '/api/decisions/a', { data: { v: 'skip', base: '' } }));
  assert.equal(same.status, 200);
  assert.equal(same.item.verdict_by, 'dev2');
  // Undo (the page's 撤销: back to the previous value, here none).
  const undo = await j(await call(e, '/api/decisions/a', { data: { v: 'clear', base: 'skip' } }));
  assert.equal([undo.item.value, undo.item.stage, undo.item.verdict_by].join('|'), '|todo|');
});

test('decisions: close (done / dropped) needs a resolution; closed items refuse verdicts; agent verdict is validated', async () => {
  const e = env();
  await add(e, item('a'), item('b'), item('c', { choices: [{ key: 'p', label: 'P' }, { key: 'q', label: 'Q' }] }));
  assert.equal((await call(e, '/api/decisions/a/close', { data: { text: '' } })).status, 400);
  assert.equal((await call(e, '/api/decisions/a/close', { data: { text: 'PR #500 做完' } })).status, 200);
  assert.equal((await call(e, '/api/decisions/b/close', { data: { text: '不需要了', dropped: true } })).status, 200);
  const [a, b] = [await one(e, 'a'), await one(e, 'b')];
  assert.deepEqual([a.state, a.stage, a.resolution, b.state], ['done', 'closed', 'PR #500 做完', 'dropped']);
  const closed = await j(await call(e, '/api/decisions/a', { data: { v: 'do', base: '' } }));
  assert.deepEqual([closed.status, closed.error, closed.item.id], [409, 'decision_closed', 'a']);
  assert.equal((await call(e, '/api/decisions/a/verdict', { data: { v: 'do' } })).status, 409);
  assert.equal((await call(e, '/api/decisions/c/verdict', { data: { v: 'do' } })).status, 400);
  assert.equal((await call(e, '/api/decisions/c/verdict', { data: { v: 'choice:q' } })).status, 200);
  assert.equal((await one(e, 'c')).value, 'choice:q');
  assert.equal((await call(e, '/api/decisions/zz/note', { data: { text: 'x' } })).status, 404);
  assert.equal((await call(e, '/api/decisions/a/note', { data: { text: '' } })).status, 400);
});

test('decisions: attachments go to R2 under decisions/<id>/, are served sandboxed, and can be deleted', async () => {
  const e = env();
  await add(e, item('a'));
  const form = new FormData();
  form.append('file', new File(['<script>alert(1)</script>'], 'mock.html', { type: 'text/html' }));
  form.append('file', new File(['# 笔记'], 'notes.md'));
  const up = await j(await call(e, '/api/decisions/a/files', { method: 'POST', raw: form }));
  assert.equal(up.status, 200);
  assert.deepEqual(up.names, ['mock.html', 'notes.md']);
  assert.ok([...e.FILES.objects.keys()].every((k) => k.startsWith('decisions/a/')));
  assert.deepEqual(up.item.files.map((f) => [f.name, f.by, f.view]), [['mock.html', 'dev', 'html'], ['notes.md', 'dev', 'text']]);
  assert.match(up.item.notes.at(-1).body, /上传了附件：mock\.html、notes\.md/);
  assert.equal('key' in up.item.files[0], false);

  const agent = new FormData();
  agent.append('as', 'claude');
  agent.append('file', new File([new Uint8Array([137, 80, 78, 71])], 'shot.png'));
  const ag = await j(await call(e, '/api/decisions/a/files', { method: 'POST', raw: agent }));
  assert.equal(ag.item.files[2].by, '');
  assert.equal(ag.item.notes.length, 1);                                        // no note for the agent's own upload

  const got = await call(e, '/api/decisions/a/files/0');
  assert.equal(got.status, 200);
  assert.match(got.headers.get('content-type'), /^text\/html/);
  assert.match(got.headers.get('content-security-policy'), /^sandbox allow-scripts/);
  assert.match(got.headers.get('content-security-policy'), /frame-ancestors 'self'/);
  assert.equal(got.headers.get('x-frame-options'), 'SAMEORIGIN');
  assert.equal(got.headers.get('x-content-type-options'), 'nosniff');
  assert.equal(await got.text(), '<script>alert(1)</script>');
  // Other pages keep the site policy (no framing at all).
  const page = await call(e, '/decisions');
  assert.match(page.headers.get('content-security-policy'), /frame-ancestors 'none'/);
  assert.match(page.headers.get('content-security-policy'), /frame-src 'self'/);
  assert.equal(page.headers.get('x-frame-options'), 'DENY');

  const bad = new FormData();
  bad.append('file', new File(['MZ'], 'run.exe'));
  assert.equal((await call(e, '/api/decisions/a/files', { method: 'POST', raw: bad })).status, 400);
  assert.equal((await call(e, '/api/decisions/a/files/9')).status, 404);
  assert.equal((await call(e, '/api/decisions/a/files/0', { user: 'alice' })).status, 403);

  const del = await j(await call(e, '/api/decisions/a/files/0', { method: 'DELETE' }));
  assert.equal(del.removed, 'mock.html');
  assert.deepEqual(del.item.files.map((f) => f.name), ['notes.md', 'shot.png']);
  assert.equal(e.FILES.objects.size, 2);
  await call(e, '/api/decisions/a/close', { data: { text: '完' } });
  assert.equal((await call(e, '/api/decisions/a/files', { method: 'POST', raw: agent })).status, 409);
});

test('decisions: a feedback item carries its report (note as the original, files as attachments)', async () => {
  const e = env();
  const form = new FormData();
  form.set('result', 'fail');
  form.set('note', '直升机掉下来了');
  form.append('file', new File(['log'], 'plugin.log'));
  const rid = (await (await call(e, '/api/report', { user: 'alice', method: 'POST', raw: form })).json()).id;
  await add(e, item('r' + rid, { kind: 'feedback' }), item('fb-x', { kind: 'feedback', source: `测试站反馈 #${rid}` }), item('p1', { source: '#' + rid }));
  const items = (await list(e)).items;
  for (const id of ['r' + rid, 'fb-x']) {
    const d = items.find((x) => x.id === id);
    assert.equal(d.report.id, rid, id);
    assert.equal(d.report.note, '直升机掉下来了');
    assert.deepEqual(d.report.files.map((f) => f.name), ['plugin.log']);
  }
  assert.equal(items.find((x) => x.id === 'p1').report, null);              // only kind=feedback joins
  assert.equal(reportIdOf({ kind: 'feedback', id: 'r12-dup', source: '' }), 12);
  assert.equal(reportIdOf({ kind: 'feedback', id: 'x', source: '7' }), 7);
  // The report's detail on the console lists the decisions linked to it.
  const detail = await j(await call(e, '/api/dev/reports/' + rid));
  assert.deepEqual(detail.decisions.map((d) => d.id).sort(), ['fb-x', 'r' + rid]);
});

test('migration 0011 creates the tables on an existing database and moves old replies into the timeline once', () => {
  const db = new DatabaseSync(':memory:');
  const schema = readFileSync(new URL('../schema.sql', import.meta.url), 'utf8');
  db.exec(schema.slice(0, schema.indexOf('-- Decision board')));
  db.exec("INSERT INTO reports (author, result, note, at, reply, reply_at) VALUES ('a', 'new', 'n', 1, '修好了', 5), ('b', 'new', 'm', 2, '', NULL)");
  const migration = readFileSync(new URL('../migrations/0011-decisions.sql', import.meta.url), 'utf8');
  db.exec(migration);
  db.exec(migration);                                                           // repeatable
  assert.deepEqual(db.prepare('SELECT report_id, kind, author, body, at FROM report_messages').all().map((r) => ({ ...r })),
    [{ report_id: 1, kind: 'reply', author: 'dev', body: '修好了', at: 5 }]);
  db.exec("INSERT INTO decisions (id, kind, title, created_at, updated_at) VALUES ('x', 'leftover', 't', 1, 1)");
  assert.equal(db.prepare('SELECT files, state, verdict FROM decisions').get().files, '[]');
});

test('decision board page: text only (no HTML parsing), no inline code, uses the shared ui.js', () => {
  for (const f of ['decisions.js', 'dev.js']) {
    assert.doesNotMatch(readFileSync(new URL('../public/' + f, import.meta.url), 'utf8'), /innerHTML|outerHTML|insertAdjacentHTML|document\.write/, f);
  }
  for (const f of ['decisions.html', 'dev.html']) {
    const html = readFileSync(new URL('../public/' + f, import.meta.url), 'utf8');
    assert.doesNotMatch(html, /\son[a-z]+=|style=|<script>(?!<)/, f);
    assert.match(html, /<script src="\/ui\.js"><\/script>/, f);
    assert.match(html, /href="\/dev">反馈<\/a>|aria-current="page">反馈</, f);
    assert.match(html, /href="\/decisions">拍板<\/a>|aria-current="page">拍板</, f);
  }
});

test('board migration preserves existing rows and makes each unchanged poll one primary key lookup', async () => {
  const db = new DatabaseSync(':memory:');
  const schema = readFileSync(new URL('../schema.sql', import.meta.url), 'utf8');
  const migration = readFileSync(new URL('../migrations/0015-read-budget.sql', import.meta.url), 'utf8');
  assert.ok(schema.endsWith(migration));
  db.exec(schema.slice(0, -migration.length));
  db.exec("INSERT INTO decisions (id,kind,title,created_at,updated_at) VALUES ('a','pr','old',1,1)");
  db.exec(migration);
  const revision = () => db.prepare('SELECT revision FROM decision_revision WHERE id=1').get().revision;
  assert.equal(revision(), 0);
  db.exec("UPDATE decisions SET title='new' WHERE id='a'");
  db.exec("INSERT INTO decision_notes (decision_id,author,body,created_at) VALUES ('a','dev','hello',1)");
  db.exec("UPDATE decision_notes SET body='edited' WHERE decision_id='a'");
  db.exec(migration);
  assert.equal(revision(), 3);
  db.exec("BEGIN; DELETE FROM decisions; ROLLBACK;");
  assert.equal(revision(), 3);
  assert.equal(db.prepare('SELECT title FROM decisions').get().title, 'new');
  db.exec('DELETE FROM decision_notes; DELETE FROM decisions');
  assert.equal(revision(), 5);
  db.close();

  const e = env();
  const first = await list(e);
  const prepare = e.DB.prepare;
  const queries = [];
  e.DB.prepare = sql => { queries.push(sql); return prepare(sql); };
  assert.equal((await list(e, first.sig)).same, true);
  assert.equal(queries.length, 1);
  assert.match(e.DB.raw.prepare('EXPLAIN QUERY PLAN ' + queries[0]).get().detail, /INTEGER PRIMARY KEY/);
});
