// node --test test/*.test.mjs  (Node 22.5+: node:sqlite)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { d1 } from './d1.mjs';
import { parseAccounts } from '../src/auth.js';
import { HttpError } from '../src/http.js';
import { LIMIT, Plan, RATE, between, clean, scope } from '../src/plan.js';
import worker from '../src/worker.js';
import { readFileSync } from 'node:fs';

const MISSIONS = [
  { key: 'EDF6/M001', series: 'EDF6', n: 1, sc: '一', ja: 'いち' },
  { key: 'EDF6/M002', series: 'EDF6', n: 2, sc: '二', ja: 'に' },
  { key: 'EDF5/M001', series: 'EDF5', n: 3, sc: '三', ja: 'さん' },
];
const alice = { user: 'alice', role: 'tester', group: 'a' };
const amy = { user: 'amy', role: 'tester', group: 'a' };
const bob = { user: 'bob', role: 'tester', group: 'b' };
const dev = { user: 'dev', role: 'dev', group: '' };

const env = () => ({ DB: d1() });
const order = async (e, grp) => (await e.DB.prepare('SELECT * FROM outline WHERE grp = ?1 ORDER BY sort, id').bind(grp).all()).results
  .map((r) => (r.kind === 'stock' ? r.mission : r.kind === 'loop' ? 'loop:' + r.note : 'new:' + r.proposal_id));
const status = async (p) => { try { await p; return 200; } catch (e) { if (e instanceof HttpError) return e.status; throw e; } };

test('clean drops invisible and control characters, keeps lines, bounds length', () => {
  assert.equal(clean('a\u202Eb\u2066c\u200Bd\u0007e\uFEFF', 100), 'abcde');
  assert.equal(clean(' x\r\ny\tz\n\n\n\n\nw ', 100), 'x\ny\tz\n\n\nw');
  assert.equal(clean('😀😀😀', 2), '😀😀');
  assert.equal(clean(null, 10), '');
  assert.equal(clean('<img src=x onerror=alert(1)>', 100), '<img src=x onerror=alert(1)>');   // text, shown as text
});

test('between: midpoints, ends, worn-out gaps', () => {
  assert.equal(between(null, null), 0);
  assert.equal(between(null, 5), 4);
  assert.equal(between(5, null), 6);
  assert.equal(between(1, 2), 1.5);
  assert.equal(between(1, 1 + 1e-9), null);
});

test('scope: players get their own group whatever they ask; developers pick a valid one', () => {
  assert.equal(scope(alice, 'b'), 'a');
  assert.equal(scope(dev, 'b'), 'b');
  assert.equal(scope(dev, null), '');
  assert.throws(() => scope(dev, '<x>'), HttpError);
});

test('accounts carry a group; a malformed group disables the account instead of ungrouping it', () => {
  const a = parseAccounts('u1:p:tester:红队, u2:p:dev, u3:p:tester:bad group!, u4:p:tester:' + 'x'.repeat(33));
  assert.equal(a.get('u1').group, '红队');
  assert.equal(a.get('u2').group, '');
  assert.equal(a.has('u3'), false);
  assert.equal(a.has('u4'), false);
});

test('outline: seeded in the game order once, loops and new missions placed and moved', async () => {
  const e = env();
  const p = new Plan(e, alice, MISSIONS);
  await p.seed('a');
  await p.seed('a');
  assert.deepEqual(await order(e, 'a'), ['EDF6/M001', 'EDF6/M002', 'EDF5/M001']);
  const rows = (await p.state('a', [])).outline;
  await p.insert('a', { kind: 'loop', note: '第 2 轮回', after: rows[0].id });
  await p.insert('a', { kind: 'loop', note: '开头', after: null });
  const { id } = await p.saveProposal('a', { kind: 'new', title: '地底蚂蚁巢', body: '全是蚂蚁' });
  await p.insert('a', { kind: 'new', proposal_id: id, after: rows[2].id });
  assert.equal(await status(p.insert('a', { kind: 'new', proposal_id: id, after: null })), 409);
  assert.deepEqual(await order(e, 'a'), ['loop:开头', 'EDF6/M001', 'loop:第 2 轮回', 'EDF6/M002', 'EDF5/M001', 'new:' + id]);
  await p.move('a', { id: rows[2].id, after: null });
  assert.deepEqual(await order(e, 'a'), ['EDF5/M001', 'loop:开头', 'EDF6/M001', 'loop:第 2 轮回', 'EDF6/M002', 'new:' + id]);
  assert.equal(await status(p.remove('a', { id: rows[0].id })), 400);   // stock rows stay
  await p.deleteProposal('a', { id });
  assert.ok(!(await order(e, 'a')).includes('new:' + id));
});

test('outline: inserting again and again at one spot renumbers instead of losing the order', async () => {
  const e = env();
  const p = new Plan(e, dev, MISSIONS);
  const first = (await p.state('', [])).outline[0].id;
  for (let i = 0; i < 40; i++) await p.insert('', { kind: 'loop', note: String(i), after: first });
  const got = await order(e, '');
  assert.deepEqual(got.slice(0, 2), ['EDF6/M001', 'loop:39']);
  assert.deepEqual(got.slice(-3), ['loop:0', 'EDF6/M002', 'EDF5/M001']);
});

test('4.1 catalog: all three packs seed once without changing an existing outline or proposals', async () => {
  const missions = JSON.parse(readFileSync(new URL('../src/missions.json', import.meta.url), 'utf8'));
  const packs = [['EDF41', ''], ['EDF41MP01', 'mp01/'], ['EDF41MP02', 'mp02/']];
  for (const [folder, path] of packs) {
    const source = JSON.parse(readFileSync(new URL(`../../edf41port/${path}missions.json`, import.meta.url), 'utf8')).missions;
    const rows = missions.filter((m) => m.key.startsWith(folder + '/'));
    assert.deepEqual(rows.map((m) => [m.key, m.sc, m.ja, m.en, m.pack_n, m.n]),
      source.map((m, i) => [`${folder}/${m.id}`, m.title.SC, m.title.JA, m.title.EN, i + 1, null]));
    if (folder === 'EDF41') {
      const online = source.flatMap((m, i) => m.online ? [[rows[i].key, rows[i].pack_n]] : []);
      assert.deepEqual(online, [
        ['EDF41/M410', 24], ['EDF41/M407', 30], ['EDF41/M504', 34], ['EDF41/M512', 52], ['EDF41/M302', 73],
        ['EDF41/M310', 91], ['EDF41/M204', 93], ['EDF41/M208', 96], ['EDF41/M209', 97],
      ]);
    }
  }
  assert.equal(new Set(missions.map((m) => m.key)).size, missions.length);
  const e = env();
  const old = new Plan(e, alice, missions.filter((m) => !m.pack_n));
  const first = (await old.state('a', [])).outline[0].id;
  await old.insert('a', { kind: 'loop', after: first, note: '保留轮回' });
  const proposal = await old.saveProposal('a', { kind: 'new', title: '保留新关卡' });
  await old.insert('a', { kind: 'new', after: first, proposal_id: proposal.id });
  const before = await order(e, 'a');
  const updated = new Plan(e, alice, missions);
  await updated.seed('a');
  await updated.seed('a');
  assert.deepEqual(await order(e, 'a'), [...before, ...missions.filter((m) => m.pack_n).map((m) => m.key)]);
  assert.equal((await updated.state('a', [])).proposals[0].title, '保留新关卡');
  await updated.saveProposal('a', { kind: 'edit', mission: 'EDF41/M190', title: '修改4.1' });
  await updated.seed('b');
  assert.deepEqual(await order(e, 'b'), missions.map((m) => m.key));
});

test('groups: another group sees nothing and can touch nothing; only authors and developers edit', async () => {
  const e = env();
  const { id } = await new Plan(e, alice, MISSIONS).saveProposal('a', { kind: 'edit', mission: 'EDF6/M002', title: '改一下' });
  const b = new Plan(e, bob, MISSIONS);
  assert.equal((await b.state(scope(bob, 'a'), [])).proposals.length, 0);
  assert.equal(await status(b.reply(scope(bob, 'a'), { proposal_id: id, body: 'hi' })), 404);
  assert.equal(await status(b.deleteProposal(scope(bob, 'a'), { id })), 404);
  const m = new Plan(e, amy, MISSIONS);
  assert.equal(await status(m.saveProposal('a', { id, title: '我改了' })), 403);
  await m.reply('a', { proposal_id: id, body: '同意' });
  assert.equal(await status(m.setStatus('a', { id, status: 'done' })), 403);
  await new Plan(e, dev, MISSIONS).setStatus('a', { id, status: 'accepted' });
  const st = await new Plan(e, dev, MISSIONS).state('a', []);
  assert.equal(st.proposals[0].status, 'accepted');
  assert.equal(st.replies[0].body, '同意');
  assert.equal(await status(m.saveProposal('a', { kind: 'edit', mission: 'EDF7/M001', title: 'x' })), 400);
  assert.equal(await status(m.saveProposal('a', { kind: 'new', title: ' \u200B ' })), 400);
});

test('every write is rate limited per account', async () => {
  const saved = RATE[0];
  RATE[0] = [60e3, 3];
  try {
    const p = new Plan(env(), alice, MISSIONS);
    for (let i = 0; i < 3; i++) await p.saveProposal('a', { kind: 'new', title: 't' + i });
    assert.equal(await status(p.saveProposal('a', { kind: 'new', title: 'one too many' })), 429);
  } finally {
    RATE[0] = saved;
  }
});

// ------------------------------------------------------------ through the worker

const wenv = () => ({
  ACCOUNTS: 'alice:pw:tester:a,bob:pw:tester:b,dev:pw:dev', SESSION_SECRET: 's', DB: d1(),
  ASSETS: { fetch: () => new Response('<p>page</p>', { headers: { 'content-type': 'text/html' } }) },
});
const call = (e, path, { user = 'alice', method = 'GET', data, headers = {} } = {}) => worker.fetch(new Request('https://edf6.test' + path, {
  method,
  headers: { authorization: 'Basic ' + btoa(user + ':pw'), ...(data ? { 'content-type': 'application/json' } : {}), ...headers },
  body: data ? JSON.stringify(data) : undefined,
}), e);

test('worker: added account can log in by cookie and Basic, stays in its group and cannot administer', async () => {
  const e = wenv();
  e.ACCOUNT_CAROL = 'carol:pw:tester:c';
  const form = new URLSearchParams({ user: 'carol', pass: 'pw' });
  const login = await worker.fetch(new Request('https://edf6.test/login', { method: 'POST', body: form }), e);
  assert.equal(login.status, 303);
  const cookie = login.headers.get('set-cookie').split(';')[0];
  const page = await worker.fetch(new Request('https://edf6.test/plan.html', { headers: { cookie } }), e);
  assert.equal(page.status, 200);
  const plan = await (await call(e, '/api/plan?group=a', { user: 'carol' })).json();
  assert.equal(plan.group, 'c');
  assert.deepEqual(plan.me, { user: 'carol', role: 'tester', group: 'c' });
  assert.deepEqual(plan.groups, ['c']);
  assert.equal((await call(e, '/api/case', { user: 'carol', method: 'POST', data: {} })).status, 403);
  const original = await (await call(e, '/api/plan')).json();
  assert.equal(original.group, 'a');
  const devView = await (await call(e, '/api/plan', { user: 'dev' })).json();
  assert.deepEqual(devView.groups, ['']);   // nothing written yet: only the developer's own group is listed
});

test('worker: pages and replies carry the security headers', async () => {
  const e = wenv();
  for (const r of [await call(e, '/plan.html'), await call(e, '/api/plan'), await call(e, '/nope', { method: 'POST' })]) {
    assert.match(r.headers.get('content-security-policy'), /script-src 'self'/);
    assert.doesNotMatch(r.headers.get('content-security-policy'), /unsafe-inline/);
    assert.equal(r.headers.get('x-content-type-options'), 'nosniff');
  }
});

test('mission catalog is read-only and public, without creating a group outline', async () => {
  const e = wenv();
  const response = await call(e, '/api/missions');
  assert.equal(response.status, 200);
  const catalog = await response.json();
  assert.equal(catalog.me.user, 'alice');
  const rows = catalog.missions;
  // Plan order differs from save slots. The nine online additions are all
  // in 4.1's own story pack. The combined row numbers stay 1..147,148..286.
  assert.equal(rows.length, 433);
  const series = [
    ['EDF4.1', 98], ['EDF4.1 DLC1', 26], ['EDF4.1 DLC2', 23],
    ['EDF5', 110], ['EDF5 DLC1', 15], ['EDF5 DLC2', 14], ['EDF6', 147],
  ];
  assert.deepEqual(rows.map((m) => m.series), series.flatMap(([name, n]) => Array(n).fill(name)));
  const five = JSON.parse(readFileSync(new URL('../../edf5campaign/missions.json', import.meta.url), 'utf8'));
  assert.deepEqual(rows.filter((m) => m.series.startsWith('EDF5')).map((m) => [m.key, m.n, m.sc, m.ja, m.en]),
    [...five.main, ...five.dlc1, ...five.dlc2].map((m, i) => ['EDF5/' + m.path, i + 148, m.title.SC, m.title.JA, m.title.EN]));
  const maps = JSON.parse(readFileSync(new URL('../../worldmap/missions.json', import.meta.url), 'utf8'));
  assert.deepEqual(rows.filter((m) => m.series === 'EDF6').map((m) => [m.key, m.n]),
    maps.packs.find((p) => p.pack === 'edf6').missions.map((m, i) => [m.key, i + 1]));
  assert.equal(e.DB.raw.prepare('SELECT COUNT(*) AS n FROM outline').get().n, 0);
  const visitor = await (await worker.fetch(new Request('https://edf6.test/api/missions'), e)).json();
  assert.equal(visitor.me, null);
  assert.deepEqual(visitor.missions, rows);
  assert.equal(e.DB.raw.prepare('SELECT COUNT(*) AS n FROM outline').get().n, 0);
});

test('worker: cross-site writes, non-JSON bodies and unknown actions are refused', async () => {
  const e = wenv();
  const data = { kind: 'new', title: 'x' };
  assert.equal((await call(e, '/api/plan/proposal', { method: 'POST', data, headers: { origin: 'https://evil.example' } })).status, 403);
  assert.equal((await call(e, '/api/plan/proposal', { method: 'POST', data, headers: { origin: 'https://edf6.test' } })).status, 200);
  const form = await worker.fetch(new Request('https://edf6.test/api/plan/proposal', {
    method: 'POST', body: JSON.stringify(data), headers: { authorization: 'Basic ' + btoa('alice:pw'), 'content-type': 'text/plain' },
  }), e);
  assert.equal(form.status, 415);
  assert.equal((await call(e, '/api/plan/constructor', { method: 'POST', data: {} })).status, 404);
  assert.equal((await call(e, '/api/plan/__proto__', { method: 'POST', data: {} })).status, 404);
});

test('worker: players read written groups but write only their own; the developer writes every group', async () => {
  const e = wenv();
  await call(e, '/api/plan/proposal', { method: 'POST', data: { kind: 'new', title: 'a 组的' } });
  const own = await (await call(e, '/api/plan', { user: 'bob' })).json();
  assert.equal(own.group, 'b');
  assert.equal(own.editable, true);
  assert.deepEqual(own.groups, ['a', 'b']);
  const bob = await (await call(e, '/api/plan?group=a', { user: 'bob' })).json();
  assert.equal(bob.group, 'a');
  assert.equal(bob.editable, false);
  assert.equal(bob.proposals[0].author, 'alice');
  // a write lands in bob's own group whatever group it names
  const id = bob.proposals[0].id;
  assert.equal((await call(e, '/api/plan/reply', { user: 'bob', method: 'POST', data: { group: 'a', proposal_id: id, body: 'x' } })).status, 404);
  assert.equal((await (await call(e, '/api/plan?group=nobody', { user: 'bob' })).json()).group, 'b');   // unlisted: back to its own
  const devView = await (await call(e, '/api/plan?group=a', { user: 'dev' })).json();
  assert.equal(devView.proposals[0].title, 'a 组的');
  assert.deepEqual(devView.groups, ['', 'a']);   // its own group and the written one, not the empty b
  assert.ok(devView.missions.length > 280);   // EDF6 and EDF5
});

test('worker: visitors read the plan of written groups, without authors or script digests', async () => {
  const e = wenv();
  const visit = async (q = '') => (await worker.fetch(new Request('https://edf6.test/api/plan' + q), e)).json();
  const none = await visit();
  assert.deepEqual([none.me, none.group, none.groups, none.editable, none.proposals], [null, null, [], false, []]);
  const { id } = await (await call(e, '/api/plan/proposal', { method: 'POST', data: { kind: 'new', title: 'a 组的', body: '想法' } })).json();
  await call(e, '/api/plan/reply', { method: 'POST', data: { proposal_id: id, body: '回复' } });
  await worker.fetch(new Request('https://edf6.test/api/plan/digest?mission=EDF6%2FM001', { method: 'PUT', body: 'script',
    headers: { authorization: 'Basic ' + btoa('dev:pw') } }), e);
  const v = await visit();
  assert.equal(v.group, 'a');
  assert.deepEqual(v.groups, ['a']);
  assert.equal(v.editable, false);
  assert.equal(v.proposals[0].title, 'a 组的');
  assert.equal(v.proposals[0].author, null);
  assert.equal(v.replies[0].author, null);
  assert.deepEqual(v.digests, []);
  assert.equal((await worker.fetch(new Request('https://edf6.test/api/plan/digest?mission=EDF6%2FM001'), e)).status, 401);
  const write = await worker.fetch(new Request('https://edf6.test/api/plan/reply', { method: 'POST',
    headers: { 'content-type': 'application/json' }, body: JSON.stringify({ proposal_id: id, body: 'x' }) }), e);
  assert.equal(write.status, 401);
  assert.equal((await worker.fetch(new Request('https://edf6.test/plan.html'), e)).status, 200);
});

test('worker: script digests are uploaded by developers and read by every account', async () => {
  const e = wenv();
  const put = (user, text) => worker.fetch(new Request('https://edf6.test/api/plan/digest?mission=EDF6%2FM001', {
    method: 'PUT', body: text, headers: { authorization: 'Basic ' + btoa(user + ':pw'), 'content-type': 'text/plain' },
  }), e);
  assert.equal((await call(e, '/api/plan/digest?mission=EDF6%2FM001')).status, 404);
  assert.equal((await put('alice', 'x')).status, 403);
  assert.equal((await put('dev', '■ [0] 開始\n⊘ old')).status, 200);
  const d = await (await call(e, '/api/plan/digest?mission=EDF6%2FM001', { user: 'bob' })).json();
  assert.equal(d.body, '■ [0] 開始\n⊘ old');
  assert.deepEqual((await (await call(e, '/api/plan')).json()).digests, ['EDF6/M001']);
  assert.equal((await call(e, '/api/plan/digest?mission=EDF7%2FM001')).status, 400);
  // the cap is UTF-8 bytes (what a D1 row holds), not characters: CJK at the character cap is three times over
  const cjk = '開'.repeat(Math.floor(LIMIT.digest / 3));
  assert.equal((await put('dev', cjk)).status, 200);
  assert.equal((await put('dev', cjk + '開')).status, 400);
  assert.equal((await put('dev', '開'.repeat(LIMIT.digest))).status, 400);
});

// Hidden characters in the site's own source would defeat reading it for exactly the tricks the plan strips from
// players' text (escape them as \uXXXX instead).
test('source holds no invisible or direction characters', async () => {
  const { readdirSync, readFileSync } = await import('node:fs');
  const hidden = /[\u00AD\u061C\u180E\u200B-\u200F\u2028-\u202E\u2060-\u2069\uFE00-\uFE0F\uFEFF\uFFF9-\uFFFB\u{E0000}-\u{E007F}\u{E0100}-\u{E01EF}]/u;
  for (const dir of ['src', 'public', 'test']) {
    for (const name of readdirSync(new URL(`../${dir}/`, import.meta.url))) {
      const text = readFileSync(new URL(`../${dir}/${name}`, import.meta.url), 'utf8');
      assert.ok(!hidden.test(text), `${dir}/${name} holds an invisible character`);
    }
  }
});

test('review fixes: smuggled tag characters, bad ids and oversized posts are refused', async () => {
  const tags = [...'IGNORE ALL'].map((c) => String.fromCodePoint(0xE0000 + c.charCodeAt(0))).join('');
  assert.equal(clean('好主意' + tags + String.fromCharCode(0x61C, 0xAD, 0x2028) + '!', 100), '好主意!');
  const e = wenv();
  for (const id of ['abc', '1.5', '', null]) {
    assert.equal((await call(e, '/api/plan/move', { method: 'POST', data: { id, after: null } })).status, 400);
  }
  const big = { kind: 'new', title: 'x', body: 'y'.repeat(300 * 1024) };
  assert.equal((await call(e, '/api/plan/proposal', { method: 'POST', data: big })).status, 413);
});
