import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import worker from '../src/worker.js';
import { d1 } from './d1.mjs';

function env() {
  return { ACCOUNTS: 'alice:pw:tester:a,bob:pw:tester:b,dev:pw:dev', SESSION_SECRET: 'test', DB: d1() };
}

function call(e, user, suffix = '', data, method = data ? 'POST' : 'GET', headers = {}) {
  if (user) headers.authorization = 'Basic ' + btoa(user + ':pw');
  return worker.fetch(new Request('https://edf6.test/api/maps' + suffix, {
    method, headers: { 'content-type': 'application/json', ...headers },
    body: data && JSON.stringify(data),
  }), e);
}

function mission() {
  const wave = { side: 'enemy', unit: 'giantant01', at: 8, count: 6, repeat: 3, gap: 20,
    pos: [-15, 0, 6], route: [[1.25, -5, -9], [100, 8.5, 9]], speed: 1.2, radius: 15 };
  return { v: 1, site: 'M045', title: '城东 伏击', player: [1, 2, 3],
    waves: [wave, { ...wave, side: 'npc', unit: 'AiArmySoldier_AF', count: 5, at: 0, route: [] }] };
}

test('maps: other testers and developers see the same immutable snapshot, newest first', async () => {
  const e = env();
  const original = mission();
  const publish = await call(e, 'alice', '', original);
  assert.equal(publish.status, 201);
  const { id } = await publish.json();
  assert.equal(id, 1);
  const copy = { ...original, title: '修订版' };
  const second = await (await call(e, 'bob', '', copy)).json();
  assert.equal(second.id, 2);
  for (const user of ['bob', 'dev']) {
    const list = await call(e, user);
    assert.equal(list.headers.get('cache-control'), 'no-store');
    const { maps } = await list.json();
    assert.deepEqual(maps.map(({ at, ...row }) => row), [
      { id: 2, author: 'bob', title: copy.title, site: copy.site },
      { id: 1, author: 'alice', title: original.title, site: original.site },
    ]);
    const view = await call(e, user, '/1');
    assert.equal(view.headers.get('cache-control'), 'no-store');
    assert.deepEqual(await view.json(), { author: 'alice', plan: original });
  }
  for (const method of ['PUT', 'PATCH', 'POST', 'DELETE']) {
    assert.equal((await call(e, 'bob', '/1', copy, method)).status, 404);
  }
  assert.deepEqual((await (await call(e, 'alice', '/1')).json()).plan, original);
  assert.equal((await call(e, 'alice', '', { ...copy, author: 'dev' })).status, 400);
});

test('maps: no visitor or invalid login can list, fetch or publish, browser writes stay same-origin', async () => {
  const e = env();
  const p = mission();
  assert.equal((await call(e, 'dev', '', p)).status, 201);
  for (const user of [null, 'unknown']) {
    assert.equal((await call(e, user)).status, 401);
    assert.equal((await call(e, user, '/1')).status, 401);
    assert.equal((await call(e, user, '', p)).status, 401);
  }
  assert.equal((await call(e, 'bob', '', p, 'POST', { origin: 'https://other.test' })).status, 403);
  assert.equal((await call(e, 'bob', '', p, 'POST', { 'content-type': 'text/plain' })).status, 415);
  assert.equal((await call(e, 'bob', '', { ...p, title: 'x'.repeat(262145) })).status, 413);
  assert.equal((await (await call(e, 'alice')).json()).maps.length, 1);
});

test('maps: only bounded data, never executable content, malformed coordinates or invalid waves', async () => {
  const e = env();
  const p = mission(), w = p.waves[0];
  const invalid = [{ v: 2 }, { site: '../mission' }, { title: ' ' }, { title: 'a\u2028b' },
    { title: 'x'.repeat(61) }, { player: [0, 20001, 0] }, { player: [0, '2', 0] },
    { player: null }, { script: 'unexpected' }, { waves: Array(65).fill(w) },
    ...[{ count: 0 }, { side: 'npc', count: 13 }, { count: 64, repeat: 9 }, { at: -1 },
      { at: 3601 }, { gap: 0 }, { repeat: 21 }, { speed: 5 }, { radius: 151 }, { count: 1.25 },
      { route: [[1, 2]] }, { route: Array(33).fill([0, 0, 0]) }, { pos: [false, 0, 0] },
      { unit: '../file' }, { side: 'neutral' }, { code: 'extra field' }].map(update => ({ waves: [{ ...w, ...update }] }))];
  for (const change of invalid) {
    assert.equal((await call(e, 'alice', '', { ...p, ...change })).status, 400, JSON.stringify(change));
  }
  assert.deepEqual(await (await call(e, 'bob')).json(), { maps: [] });
  const limit = { ...w, count: 64, repeat: 8, route: Array(32).fill([20000, -20000, 0]) };
  assert.equal((await call(e, 'alice', '', { ...p, waves: [limit] })).status, 201);
});

test('maps: older snapshots remain addressable after falling off the latest 200', async () => {
  const e = env();
  const p = mission();
  const insert = e.DB.raw.prepare('INSERT INTO mission_maps(author,site,title,plan,at) VALUES(?,?,?,?,?)');
  for (let i = 0; i < 201; ++i) insert.run('alice', p.site, p.title, JSON.stringify(p), i);
  const { maps } = await (await call(e, 'bob')).json();
  assert.equal(maps.length, 200);
  assert.equal(maps.at(-1).id, 2);
  assert.deepEqual((await (await call(e, 'bob', '/1')).json()).plan, p);
  for (const id of ['0', '01', '-1', '1abc', '1/2', '202', '9007199254740993']) {
    assert.equal((await call(e, 'bob', '/' + id)).status, 404, id);
  }
});

test('maps: upgrading an existing D1 database is idempotent and preserves shared maps', async () => {
  const e = env();
  const sql = readFileSync(new URL('../migrations/0014-maps.sql', import.meta.url), 'utf8');
  e.DB.raw.exec('DROP TABLE mission_maps');
  e.DB.raw.exec(sql);
  assert.equal((await call(e, 'alice', '', mission())).status, 201);
  e.DB.raw.exec(sql);
  assert.deepEqual((await (await call(e, 'bob', '/1')).json()).plan, mission());
});
