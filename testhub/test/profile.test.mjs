import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import worker from '../src/worker.js';
import { AVATAR_MAX } from '../src/profile.js';
import { d1 } from './d1.mjs';

const PNG = new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 1, 2, 3]);

function env() {
  const objects = new Map();
  return {
    ACCOUNTS: 'alice:pw:tester:a,bob:pw:tester:b,dev:pw:dev', SESSION_SECRET: 's', DB: d1(),
    ASSETS: { fetch: async () => new Response('asset') },
    FILES: {
      objects,
      put: async (key, bytes, o) => { objects.set(key, { body: bytes, ...o }); },
      get: async (key) => objects.get(key) ?? null,
      delete: async (key) => { objects.delete(key); },
    },
  };
}

function call(e, user, path, method = 'GET', body, headers = {}) {
  if (user) headers.authorization = 'Basic ' + btoa(user + ':pw');
  return worker.fetch(new Request('https://edf6.test' + path, { method, headers, body }), e);
}
const rename = (e, user, name, headers = {}) => call(e, user, '/api/profile', 'POST', JSON.stringify({ name }), { 'content-type': 'application/json', ...headers });
const profiles = async (e, user) => (await (await call(e, user, '/api/profiles')).json()).profiles;

test('nickname: set, shown to accounts, hidden from visitors, emptied again', async () => {
  const e = env();
  assert.deepEqual(await profiles(e, 'alice'), []);
  const r = await rename(e, 'alice', '  小\u202e明\n  A ');
  assert.equal(r.status, 200);
  assert.deepEqual(await r.json(), { me: { user: 'alice', role: 'tester', group: 'a' }, profiles: [{ user: 'alice', name: '小明 A', avatar: '' }] });
  assert.equal((await profiles(e, 'bob'))[0].name, '小明 A');
  assert.deepEqual(await (await call(e, null, '/api/profiles')).json(), { me: null, profiles: [] });
  assert.equal((await rename(e, 'alice', '')).status, 200);
  assert.equal((await profiles(e, 'bob'))[0].name, '');
  assert.equal((await rename(e, 'bob', '')).status, 200);   // two accounts without a nickname do not clash
});

test('nickname: nobody takes another one\'s name, whatever its case, width or spaces', async () => {
  const e = env();
  assert.equal((await rename(e, 'alice', 'Storm One')).status, 200);
  for (const name of ['Storm One', 'stormone', 'ＳＴＯＲＭ ＯＮＥ', 'alice', 'DEV', 'Claude', '@player', '开发者']) assert.equal((await rename(e, 'bob', name)).status, 409, name);
  assert.equal((await rename(e, 'alice', 'storm one')).status, 200);   // one's own may be restyled
  assert.equal((await rename(e, 'alice', 'Alice')).status, 200);
  assert.equal((await rename(e, 'bob', 'Storm One')).status, 200);     // and is free once given up
  assert.equal((await rename(e, 'bob', '字'.repeat(25))).status, 400);
  assert.equal((await rename(e, 'bob', 7)).status, 400);
});

test('avatar: stored by what the bytes are, replaced without leaving the old one, removable', async () => {
  const e = env();
  const put = (body, headers) => call(e, 'alice', '/api/profile/avatar', 'PUT', body, headers);
  assert.equal((await put(PNG)).status, 200);
  const [{ avatar }] = await profiles(e, 'bob');
  const shown = await call(e, 'bob', '/avatar/' + avatar);
  assert.equal(shown.headers.get('content-type'), 'image/png');
  assert.equal(shown.headers.get('x-content-type-options'), 'nosniff');
  assert.deepEqual(new Uint8Array(await shown.arrayBuffer()), PNG);
  assert.equal((await call(e, null, '/avatar/' + avatar)).status, 401);
  await rename(e, 'alice', '小明');   // the nickname leaves the avatar alone
  assert.equal((await profiles(e, 'bob'))[0].avatar, avatar);

  assert.equal((await put('<svg onload="alert(1)"/>', { 'content-type': 'image/png' })).status, 415);
  const big = new Uint8Array(AVATAR_MAX + 1);
  big.set(PNG);
  assert.equal((await put(big)).status, 413);
  assert.equal((await profiles(e, 'bob'))[0].avatar, avatar);

  assert.equal((await put(new Uint8Array([0xff, 0xd8, 0xff, 0xe0]))).status, 200);
  assert.equal(e.FILES.objects.size, 1);
  assert.equal((await call(e, 'bob', '/avatar/' + avatar)).status, 404);
  assert.equal((await call(e, 'alice', '/api/profile/avatar', 'DELETE')).status, 200);
  assert.equal(e.FILES.objects.size, 0);
  assert.deepEqual(await profiles(e, 'bob'), [{ user: 'alice', name: '小明', avatar: '' }]);
});

test('profiles are written by their own account only, from this site, at a bounded rate', async () => {
  const e = env();
  assert.equal((await rename(e, null, 'x')).status, 401);
  assert.equal((await rename(e, 'alice', 'x', { origin: 'https://evil.test' })).status, 403);
  let last;
  for (let i = 0; i <= 60; i++) last = await rename(e, 'alice', 'n' + i);
  assert.equal(last.status, 429);
});

test('a save conflict names the other editor by nickname; the developer finds reports by it', async () => {
  const e = env();
  await rename(e, 'dev', '队长');
  await rename(e, 'alice', '小明');
  const save = (user, data) => call(e, user, '/api/story/save', 'POST', JSON.stringify({ group: 'a', title: 't', status: 'planned', ...data }), { 'content-type': 'application/json' });
  const { id, version } = await (await save('alice', {})).json();
  assert.equal((await save('dev', { id, version })).status, 200);
  const clash = await save('alice', { id, version });
  assert.equal(clash.status, 409);
  assert.match((await clash.json()).error, /刚被 队长 改过/);

  const form = new FormData();
  form.set('result', 'info');
  form.set('note', 'hello');
  assert.equal((await call(e, 'alice', '/api/report', 'POST', form)).status, 200);
  const found = async (q) => (await (await call(e, 'dev', '/api/dev/reports?status=all&q=' + encodeURIComponent(q))).json()).reports.length;
  assert.deepEqual([await found('小明'), await found('alice'), await found('队长')], [1, 1, 0]);
});

test('pages: every page that shows accounts loads people.js before its own script; no inline code', async () => {
  for (const page of ['index', 'dev', 'decisions', 'plan', 'story', 'outline', 'design', 'profile']) {
    const html = readFileSync(new URL(`../public/${page}.html`, import.meta.url), 'utf8');
    const scripts = [...html.matchAll(/<script src="\/([^"]+)"><\/script>/g)].map((m) => m[1]);
    const own = page === 'index' ? 'app.js' : page + '.js';
    assert.ok(scripts.includes('people.js') && scripts.indexOf('people.js') < scripts.indexOf(own), page);
    assert.doesNotMatch(html, /\son[a-z]+=|style=|<script>/, page);
  }
  for (const f of ['people.js', 'profile.js']) {
    assert.doesNotMatch(readFileSync(new URL('../public/' + f, import.meta.url), 'utf8'), /innerHTML|outerHTML|insertAdjacentHTML|document\.write/, f);
  }
  const e = env();
  assert.equal((await call(e, null, '/people.js')).status, 200);
  assert.equal((await call(e, null, '/profile.html')).status, 303);
});
