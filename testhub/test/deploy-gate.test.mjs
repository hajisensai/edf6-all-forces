// The page when /api/state fails, and the check that keeps a Worker from going out before its migration.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { DatabaseSync } from 'node:sqlite';
import { missing } from '../check-schema.mjs';

const read = (f) => readFileSync(new URL('../' + f, import.meta.url), 'utf8');

test('a live database without a column, table or index of schema.sql is named', () => {
  const schema = read('schema.sql');
  const rows = (sql) => {
    const db = new DatabaseSync(':memory:');
    db.exec(sql);
    return db.prepare("SELECT m.type, m.name, c.name AS col FROM sqlite_master m LEFT JOIN pragma_table_info(m.name) c ON m.type = 'table'").all();
  };
  assert.deepEqual(missing(schema, rows(schema)), []);
  const old = schema.replace(/^ *dev_only INTEGER [^\n]*\n/m, '');
  assert.notEqual(old, schema);
  assert.deepEqual(missing(schema, rows(old)), ['table reports.dev_only']);
  assert.ok(missing(schema, rows(schema + '\nDROP TABLE profiles;')).includes('table profiles.name'));
  assert.match(read('wrangler.toml'), /^\[build\]\r?\ncommand = "node check-schema\.mjs"/m);
});

// The page's own scripts over a small DOM: `answers` are what /api/state says, one per request.
async function page(answers) {
  const els = new Map();
  const make = (id) => ({
    id, kids: [], text: '', html: '', value: '', files: [], listeners: {}, attrs: {},
    classList: { toggle() {}, add() {}, remove() {} },
    addEventListener(type, fn) { this.listeners[type] = fn; },
    setAttribute(k, v) { this.attrs[k] = v; },
    append(...k) { this.kids.push(...k); },
    replaceChildren(...k) { this.kids = k; this.text = ''; this.html = ''; },
    remove() {}, matches: () => false,
    get children() { return this.kids; },
    set textContent(v) { this.text = String(v); this.kids = []; },
    get textContent() { return this.text + this.kids.map((k) => (typeof k === 'string' ? k : k.textContent)).join(''); },
    set innerHTML(v) { this.html = v; this.kids = []; this.text = ''; },
    get innerHTML() { return this.html; },
    get outerHTML() { return '<span></span>'; },
  });
  const get = (id) => { if (!els.has(id)) els.set(id, make(id)); return els.get(id); };
  class Node {}
  const location = { origin: 'https://x', href: 'https://x/' };
  const context = vm.createContext({
    console: { error() {}, log() {} }, URL, location, setTimeout: () => 0, clearTimeout() {}, Node,
    document: {
      getElementById: (id) => (id === 'toasts' ? null : get(id)), body: make('body'), documentElement: make('root'),
      createElement: (tag) => Object.defineProperties(new Node(), Object.getOwnPropertyDescriptors(make(tag))),
      createTextNode: (t) => String(t), addEventListener() {},
    },
    localStorage: { setItem() {}, getItem: () => null, removeItem() {} },
    fetch: async (url) => {
      const [status, body] = String(url).endsWith('/api/profiles') ? [200, { profiles: [] }] : answers.shift();
      return { ok: status === 200, status, json: async () => body };
    },
  });
  for (const f of ['people.js', 'ui.js', 'app.js']) vm.runInContext(read('public/' + f), context, { filename: f });
  const settle = () => new Promise((r) => setTimeout(r, 20));
  await settle();
  return { get, settle, context, location };
}
const GOOD = { me: { user: 'huhu', role: 'tester', group: 'a' }, builds: [], cases: [], reports: [] };

test('page: a server error is told in every part, never as "not signed in", and the button loads it again', async () => {
  const p = await page([[500, { error: 'internal error' }], [200, GOOD]]);
  for (const id of ['build', 'cases', 'reports']) {
    assert.match(p.get(id).textContent, /读取失败：测试站出错了，不是你的账号问题（HTTP 500）/, id);
  }
  assert.equal(p.get('me').textContent, '');
  p.get('cases').kids.at(-1).listeners.click();
  await p.settle();
  assert.equal(p.get('cases').innerHTML, '暂时没有测试项。');
  assert.equal(p.get('reports').innerHTML, '还没有反馈。');
  assert.match(p.get('me').textContent, /huhu/);
});

test('page: a failed refresh keeps what is shown; no session goes to the login page', async () => {
  const p = await page([[200, GOOD], [503, { error: 'x' }]]);
  await vm.runInContext('refresh()', p.context);
  assert.equal(p.get('cases').innerHTML, '暂时没有测试项。');
  const out = await page([[401, {}]]);
  assert.equal(out.location.href, '/login.html');
});

test('the page loads the scripts it uses', () => {
  const html = read('public/index.html');
  const at = ['people.js', 'ui.js', 'app.js'].map((f) => html.indexOf(`src="/${f}"`));
  assert.ok(at.every((n) => n > 0) && at[0] < at[1] && at[1] < at[2]);
});
