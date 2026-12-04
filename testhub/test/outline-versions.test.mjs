import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { readFileSync } from 'node:fs';

const require = createRequire(import.meta.url);
const { merge, diff, mergeList } = require('../public/outline-versions.js');

const step = (id, title, body = '') => ({ id, title, tag: '', body });
const base = () => ({ title: '大纲', lanes: [
  { id: 'a', name: '序章', note: '', tone: 'violet', after: [], steps: [step('a1', '被抹除之后'), step('a2', '零号世界线')] },
  { id: 'b', name: '沦陷世界线', note: '', tone: 'hazard', after: ['a'], steps: [step('b1', '各国军队抵抗')] },
], timeline: { eras: [{ id: 'e1', name: '1983' }], rows: [{ id: 'r1', name: '主世界线', tone: 'edf', cards: [{ id: 'c1', title: '核大战', tag: '', body: '', era: 'e1' }] }] } });

test('merge: changes to different items from both sides are all kept', () => {
  const mine = base(), theirs = base();
  mine.lanes[0].steps[0].body = '我写的';
  mine.lanes[1].steps.push(step('b2', '人类全灭'));
  theirs.lanes[0].steps[1].title = '零号世界线干涉行动';
  theirs.lanes[0].steps.push(step('a3', '他们加的'));
  theirs.timeline.rows[0].cards[0].title = '核大战爆发';
  const { merged, conflicts, taken } = merge(base(), mine, theirs);
  assert.deepEqual(conflicts, []);
  assert.ok(taken >= 3);
  assert.equal(merged.lanes[0].steps[0].body, '我写的');
  assert.deepEqual(merged.lanes[0].steps.map((s) => s.title), ['被抹除之后', '零号世界线干涉行动', '他们加的']);
  assert.deepEqual(merged.lanes[1].steps.map((s) => s.id), ['b1', 'b2']);
  assert.equal(merged.timeline.rows[0].cards[0].title, '核大战爆发');
  assert.equal(merged.timeline.rows[0].cards[0].era, 'e1');
  assert.deepEqual(merged.lanes[1].after, ['a']);
});

test('merge: the same item changed on both sides is a conflict; mine kept unless theirs is preferred', () => {
  const mine = base(), theirs = base();
  mine.lanes[0].steps[0].body = '我的';
  theirs.lanes[0].steps[0].body = '他们的';
  const kept = merge(base(), mine, theirs);
  assert.deepEqual(kept.conflicts.map((c) => [c.key, c.name]), [['S:a1', '被抹除之后']]);
  assert.equal(kept.merged.lanes[0].steps[0].body, '我的');
  assert.equal(merge(base(), mine, theirs, 'theirs').merged.lanes[0].steps[0].body, '他们的');
});

test('merge: a step I edited inside a line they deleted brings the line back', () => {
  const mine = base(), theirs = base();
  mine.lanes[1].steps[0].body = '还要';
  theirs.lanes.splice(1, 1);
  const { merged, conflicts } = merge(base(), mine, theirs);
  assert.deepEqual(conflicts.map((c) => c.key), ['S:b1']);
  assert.deepEqual(merged.lanes.map((l) => l.id), ['a', 'b']);
  assert.equal(merged.lanes[1].steps[0].body, '还要');
});

test('merge: a step moved by them to another line lands there once', () => {
  const mine = base(), theirs = base();
  const [moved] = theirs.lanes[0].steps.splice(0, 1);
  theirs.lanes[1].steps.unshift(moved);
  mine.title = '新名字';
  const { merged } = merge(base(), mine, theirs);
  assert.equal(merged.title, '新名字');
  assert.deepEqual(merged.lanes.map((l) => l.steps.map((s) => s.id)), [['a2'], ['a1', 'b1']]);
});

test('mergeList: my order, their additions after their neighbour, their removals dropped', () => {
  assert.deepEqual(mergeList(['a', 'b', 'c'], ['c', 'a', 'b'], ['a', 'x', 'b']), ['a', 'x', 'b']);
  assert.deepEqual(mergeList(['a', 'b'], ['b', 'a', 'm'], ['y', 'a', 'b']), ['y', 'b', 'a', 'm']);
});

test('diff: lists added, removed, changed and moved items with their fields', () => {
  const b = base();
  b.lanes[0].steps[0].body = '新的内容';
  b.lanes[1].steps.push(step('b2', '人类全灭'));
  b.lanes[0].steps.splice(1, 1);
  b.timeline = undefined;
  const d = diff(base(), b);
  const brief = d.map((x) => `${x.kind} ${x.what} ${x.name}`);
  assert.ok(brief.includes('change 步骤 被抹除之后'), brief.join('\n'));
  assert.ok(brief.includes('add 步骤 人类全灭'));
  assert.ok(brief.includes('remove 步骤 零号世界线'));
  assert.ok(brief.includes('remove 时间线卡片 核大战'));
  assert.deepEqual(d.find((x) => x.name === '被抹除之后').fields, [{ field: '内容', from: '', to: '新的内容' }]);
  assert.deepEqual(diff(base(), base()), []);
});

test('the outline page loads the version helpers before itself, and visitors may fetch them', () => {
  const html = readFileSync(new URL('../public/outline.html', import.meta.url), 'utf8');
  assert.ok(html.indexOf('/outline-versions.js') > 0 && html.indexOf('/outline-versions.js') < html.indexOf('/outline.js'));
  assert.match(readFileSync(new URL('../src/worker.js', import.meta.url), 'utf8'), /'\/outline-versions\.js'/);
});
