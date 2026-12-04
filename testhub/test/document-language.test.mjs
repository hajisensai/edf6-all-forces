import { test } from 'node:test';
import assert from 'node:assert/strict';
import worker from '../src/worker.js';
import { d1 } from './d1.mjs';

// A group name that also has a translation catches accidental translation of metadata.
const group = '暴风小队';
const credentials = { authorization: 'Basic ' + btoa('editor:pw') };
const env = () => ({ ACCOUNTS: 'editor:pw:tester:' + group, SESSION_SECRET: 'test', DB: d1(),
  ASSETS: { fetch: (request) => new Response(new URL(request.url).pathname) } });

async function api(e, path, { body, lang, book, signedIn = false } = {}) {
  const url = new URL('/api/' + path, 'https://edf6.test');
  url.searchParams.set('group', group);
  if (lang) url.searchParams.set('lang', lang);
  if (book) url.searchParams.set('book', book);
  const response = await worker.fetch(new Request(url, {
    method: body ? 'POST' : 'GET',
    headers: { ...(body || signedIn ? credentials : {}), 'content-type': 'application/json' },
    body: body ? JSON.stringify(body) : undefined,
  }), e);
  const data = await response.json();
  assert.equal(response.status, 200, JSON.stringify(data));
  return data;
}

function expectTranslations(translations, fields) {
  assert.deepEqual(Object.keys(translations).sort(), [...fields].sort());
  for (const key of fields) {
    assert.equal(typeof translations[key], 'string');
    assert.match(translations[key], /[a-z]/i);
    assert.notEqual(translations[key], key);
  }
}

test('English outline includes the selected book and visible book titles, and keeps source fields intact', async () => {
  const e = env();
  const outline = { title: '门楔作战', lanes: [
    { id: 'line', name: '沦陷世界线', note: '被抹除之后', steps: [
      { id: 'first', title: '第二次战争', tag: '背景', body: '巨大昆虫又出现了' },
    ] },
  ], timeline: { eras: [{ id: 'era', name: '各世界线开战' }], rows: [] } };
  const { book } = await api(e, 'outline/save', { body: { outline, version: 0 } });
  await api(e, 'outline/save', { body: { outline: { title: '时间的游魂', lanes: [
    { id: 'other', name: '时空稳定场', steps: [] },
  ] }, version: 0 } });
  // An empty book is visible only to this group's editors.
  await api(e, 'outline/save', { body: { outline: { title: '以太士兵', lanes: [] }, version: 0 } });
  // Authenticated readers may see review text, but reviews are outside the document translation scope.
  await api(e, 'outline/rate', { body: { group, book, item: 'first', score: 5, body: '教授' } });
  const visible = ['门楔作战', '各世界线开战', '沦陷世界线', '被抹除之后', '第二次战争', '背景', '巨大昆虫又出现了', '时间的游魂'];
  const { translations, ...source } = await api(e, 'outline', { book, lang: 'en' });
  expectTranslations(translations, visible);
  assert.deepEqual(source.books.map((entry) => entry.title), ['门楔作战', '时间的游魂']);
  assert.equal(source.outline.lanes[0].steps[0].body, '巨大昆虫又出现了');
  assert.deepEqual(source, await api(e, 'outline', { book, lang: 'zh' }));
  assert.deepEqual(source, await api(e, 'outline', { book }));
  const member = await api(e, 'outline', { book, lang: 'en', signedIn: true });
  expectTranslations(member.translations, [...visible, '以太士兵']);
  assert.equal(member.reviews.first[0].body, '教授');
});

test('mission and design translations follow exact visible fields after edits and deletion', async () => {
  const e = env();
  const story = { title: '圆环击坠作战', status: 'planned', goal: '等待演出结束', enemies: '无人机，青蛙人', body: '那一日', handoff: '等待剧情演出结束' };
  const design = { name: '教授', kind: 'character', status: 'todo', side: 'EDF（6 代）', look: '冷战各国军装', body: '时空稳定器', refs: '各国正规军' };
  const tasks = [
    { path: 'story', record: story, field: 'title', english: 'Operation Ring Down', keys: ['title', 'goal', 'enemies', 'body', 'handoff'] },
    { path: 'design', record: design, field: 'name', english: 'The Professor', keys: ['name', 'side', 'look', 'body', 'refs'] },
  ];
  for (const { path, record, field, english, keys } of tasks) {
    const { id, version } = await api(e, path + '/save', { body: record });
    const { translations, ...source } = await api(e, path, { lang: 'en' });
    expectTranslations(translations, keys.map((key) => record[key]));
    assert.equal(translations[record[field]], english);
    assert.deepEqual(source, await api(e, path));
    assert.deepEqual(source, await api(e, path, { lang: 'zh' }));
    for (const key of keys) assert.equal(source.rows[0][key], record[key]);

    const revision = record[field] + '（新修订）';
    await api(e, path + '/save', { body: { ...record, id, version, [field]: revision } });
    const updated = await api(e, path, { lang: 'en' });
    assert.equal(updated.rows[0][field], revision);
    expectTranslations(updated.translations, keys.filter((key) => key !== field).map((key) => record[key]));
    await api(e, path + '/remove', { body: { id } });
    const deleted = await api(e, path, { lang: 'en' });
    assert.deepEqual(deleted.rows, []);
    assert.deepEqual(deleted.translations, {});
  }
});

test('guests can load the translation scripts used by the public document pages', async () => {
  const e = env();
  for (const path of ['/doc-language.js', '/doc-errors.js']) {
    const response = await worker.fetch(new Request('https://edf6.test' + path), e);
    assert.equal(response.status, 200);
    assert.equal(await response.text(), path);
  }
});
