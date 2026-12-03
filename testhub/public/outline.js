'use strict';
// 剧情大纲 (/api/outline): a group's outlines (several per group, `book`), each one's world lines drawn as a map (which
// line leads into which) and as timelines of steps. It says what happens; 关卡策划 (/story.html) says how each mission
// plays it, and every step lists the missions written for it.
// Anyone reads; the group's members edit in place (编辑 mode): typing changes the outline at once and goes into a draft
// in this browser, so a closed tab loses nothing; 保存 / Ctrl+S sends the whole outline with the version it was made
// from, and an outline someone saved meanwhile is never overwritten without asking. Every change can be undone
// (Ctrl+Z outside a text box, or the 撤销 buttons). Players' text only goes into text nodes (ui.js h()).

const $ = (id) => document.getElementById(id);
const { t, content } = DocLang;
const countEn = (n, singular, plural = singular + 's') => `${n} ${n === 1 ? singular : plural}`;
const outlineName = (title, id) => title ? content(title) : t(`大纲 ${id}`, `Outline ${id}`);
const EMPTY = { title: '', lanes: [] };
const TONES = { edf: t('绿', 'Green'), hazard: t('橙', 'Orange'), violet: t('紫', 'Purple') };
const STATUS = { planned: t('构思中', 'Planning'), writing: t('制作中', 'In production'), testing: t('待测试', 'Awaiting testing'), done: t('已完成', 'Complete') };
const params = new URLSearchParams(location.search);
let state = null;        // the last /api/outline answer
let data = structuredClone(EMPTY);   // the outline shown / being edited
let base = JSON.stringify(EMPTY);    // what the server has (to tell whether there are changes)
let version = 0;         // the server version the edits started from
let group = params.get('group');
let book = Number(params.get('book')) || null;   // the outline shown; 0 = a new one not saved yet
let editing = false;
let busy = false;
let missions = [];       // the group's missions (/api/story), in campaign order
let designs = [];        // the group's 设定集 entries (/api/design)
let openStep = null;     // the step whose form is open (editing)
let problem = null;      // {kind: 'conflict' | 'error', text}
let offer = null;        // a draft found for this outline: {data, version, at}
let typed = null;        // the field whose typing already took an undo snapshot
let drag = null;         // the step being dragged: {lane, step}
const past = [];
const future = [];
let firstLoad = true;

const uid = () => 'x' + Math.random().toString(36).slice(2, 10);
const laneOf = (id) => data.lanes.find((l) => l.id === id);
const dirty = () => JSON.stringify(data) !== base;
const draftKey = () => `edf6.outline.${group ?? ''}.${book || 0}`;
const when = (ms) => new Date(ms).toLocaleString(t('zh-CN', 'en-US'), { hour12: false });
const savedSteps = () => new Set(JSON.parse(base).lanes.flatMap((l) => l.steps.map((s) => s.id)));

function error(text) {
  $('error').textContent = text;
  $('error').classList.toggle('hide', !text);
}

// ---- changes, undo, drafts ----

function snapshot() {
  past.push(JSON.stringify(data));
  if (past.length > 100) past.shift();
  future.length = 0;
}

function stash() {
  if (!state?.editable) return;
  if (dirty()) drafts.set(draftKey(), { data, version });
  else drafts.drop(draftKey());
}

// A change to the outline's shape: undoable, kept as a draft, drawn again.
function change(fn) {
  snapshot();
  fn();
  typed = null;
  stash();
  render();
}

// Typing into a field: one undo step per field until another field is typed in.
function edited(id, fn) {
  if (typed !== id) { snapshot(); typed = id; }
  fn();
  stash();
  status();
}

function undo() {
  if (!past.length) return toast(t('没有可以撤销的改动', 'Nothing to undo'));
  future.push(JSON.stringify(data));
  data = JSON.parse(past.pop());
  typed = null;
  stash();
  render();
}

function redo() {
  if (!future.length) return toast(t('没有可以重做的改动', 'Nothing to redo'));
  past.push(JSON.stringify(data));
  data = JSON.parse(future.pop());
  typed = null;
  stash();
  render();
}

// ---- rendering ----

// Columns of lines: a line that follows others sits one column right of the deepest of them.
function columns() {
  const depth = new Map();
  const d = (l, seen) => {
    if (depth.has(l.id)) return depth.get(l.id);
    if (seen.has(l.id)) return 0;
    seen.add(l.id);
    const parents = (l.after || []).map(laneOf).filter(Boolean);
    const v = parents.length ? 1 + Math.max(...parents.map((p) => d(p, seen))) : 0;
    depth.set(l.id, v);
    return v;
  };
  const out = [];
  for (const l of data.lanes) (out[d(l, new Set())] ||= []).push(l);
  return out.filter(Boolean);
}

function missionsOf(stepId) {
  return book ? missions.filter((m) => m.book === book && m.step === stepId) : [];
}

function status() {
  const canEdit = !!state?.editable;
  const d = dirty();
  $('save').classList.toggle('hide', !editing && !d);
  $('save').disabled = !d || busy;
  $('undo').disabled = !past.length;
  $('redo').disabled = !future.length;
  $('saved').classList.toggle('bad', d);
  $('saved').textContent = busy ? t('保存中…', 'Saving…') : d ? (drafts.ok ? t('有改动还没保存 · 草稿已存在本机 · Ctrl+S 保存', 'Unsaved changes · Local draft saved · Ctrl+S to save') : t('有改动还没保存 · Ctrl+S 保存', 'Unsaved changes · Ctrl+S to save'))
    : state?.updated_at ? (state.author ? t(`创建者：${state.author} · `, `Created by ${state.author} · `) : '') + t(`最后由 ${state.updated_by} 于 ${when(state.updated_at)} 保存`, `Last saved by ${state.updated_by} on ${when(state.updated_at)}`) : '';
  $('edit').classList.toggle('hide', !canEdit);
}

function render() {
  keepFocus(() => {
    const canEdit = !!state?.editable;
    if (!canEdit) editing = false;
    $('title').textContent = book || data.title ? outlineName(data.title, book) : t('新大纲', 'New outline');
    $('title').classList.toggle('hide', editing);
    $('titleInput').classList.toggle('hide', !editing);
    if (document.activeElement !== $('titleInput')) $('titleInput').value = data.title || '';
    for (const id of ['addLane', 'undo', 'redo']) $(id).classList.toggle('hide', !editing);
    $('removeBook').classList.toggle('hide', !editing || !book || !state?.member);
    $('badges').replaceChildren(...fill(state?.main ? h('span', { class: 'badge olMain' }, t('主大纲', 'Main outline')) : null,
      state?.open ? h('span', { class: 'badge', title: t('有账号的人都能编辑，不限组', 'Anyone signed in can edit, regardless of group') }, t('所有账号可编辑', 'Open to all editors')) : null));
    $('who').textContent = state?.open ? t('登录的账号都能改', 'Anyone signed in can edit') : t('同组成员都能改', 'Group members can edit');
    $('removeBook').disabled = busy;
    $('newBook').disabled = busy;
    $('edit').textContent = editing ? t('完成编辑', 'Finish editing') : t('编辑', 'Edit');
    $('edit').setAttribute('aria-pressed', String(editing));
    $('edit').disabled = busy;
    $('hint').classList.toggle('hide', !editing);
    status();
    renderOffer();
    renderProblem();
    renderMap();
    renderTimeline();
    if (!data.lanes.length) {
      $('board').replaceChildren(h('div', { class: 'stEmpty' }, h('p', { class: 'muted' }, group == null ? t('还没有哪个组写了剧情大纲。', 'No groups have written an outline yet.')
        : !canEdit ? t('这个组还没有剧情大纲。', 'This group has no story outlines yet.')
          : editing ? t('先在上面填大纲名称，再点「＋ 新世界线」开始。', 'Enter an outline title above, then select + World line to begin.') : t('这份大纲还是空的。', 'This outline is empty.')),
      canEdit && !editing ? h('button', { type: 'button', class: 'btn', onclick: () => { editing = true; render(); } }, t('开始编辑', 'Start editing')) : null,
      editing ? h('button', { type: 'button', class: 'btn', onclick: addLane }, t('＋ 新世界线', '+ World line')) : null));
      return;
    }
    const parts = [];
    columns().forEach((col, i) => {
      if (i) { const m = mergeBand(col); if (m) parts.push(m); }
      parts.push(h('div', { class: 'olRow' }, col.map(renderLane)));
    });
    $('board').replaceChildren(h('div', { class: 'olBoard' + (editing ? ' editing' : '') }, parts));
  });
}

// replaceChildren() takes nodes only: drop the empty parts, flatten the lists.
const fill = (...kids) => kids.flat(Infinity).filter((k) => k != null && k !== false);

function renderOffer() {
  const box = $('draftBar');
  if (!offer || !state?.editable) { box.classList.add('hide'); box.replaceChildren(); return; }
  box.classList.remove('hide');
  box.replaceChildren(...fill(h('span', {}, t(`本机有这份大纲没保存的改动（${ago(offer.at)}）。`, `An unsaved draft is available on this device (${ago(offer.at)}).`)),
    offer.version !== version ? h('span', { class: 'bad' }, t('之后别人又保存过它，恢复后保存时会先问你怎么处理。', 'Someone saved a newer version. If you restore this draft, you can resolve the conflict when you save.')) : null,
    h('button', { type: 'button', class: 'btn small', onclick: () => {
      snapshot();
      data = offer.data;
      version = offer.version;
      offer = null;
      editing = true;
      stash();
      render();
      toast(t('已恢复草稿，继续编辑', 'Draft restored. You can continue editing.'));
    } }, t('恢复并继续编辑', 'Restore and continue editing')),
    h('button', { type: 'button', class: 'btn ghost small', onclick: () => { drafts.drop(draftKey()); offer = null; render(); toast(t('已丢弃草稿', 'Draft discarded')); } }, t('丢弃', 'Discard'))));
}

function renderProblem() {
  const box = $('problem');
  box.classList.toggle('hide', !problem);
  if (!problem) { box.replaceChildren(); return; }
  box.className = 'stProblem ' + problem.kind;
  const btn = (text, fn, main = false) => h('button', { type: 'button', class: main ? 'btn small' : 'btn ghost small', onclick: fn }, text);
  box.replaceChildren(...fill(h('span', {}, problem.text),
    problem.kind === 'conflict' ? [btn(t('用我的覆盖', 'Overwrite with my draft'), overwrite, true), btn(t('看最新版（丢掉我的）', 'Discard my draft and load the latest version'), discardMine), btn(t('复制我的为文字', 'Copy my draft as text'), copyOutline)] : btn(t('重试', 'Retry'), save, true),
    h('button', { type: 'button', class: 'toastX', 'aria-label': t('关闭', 'Close'), onclick: () => { problem = null; renderProblem(); } }, '×')));
}

// The map: one box per world line, arrows from the lines it follows; each box counts its steps and missions and has a
// dot per step (filled once the step has a mission). A click (or Enter) goes to the line.
function renderMap() {
  const wrap = $('mapBox');
  wrap.classList.toggle('hide', !data.lanes.length);
  if (!data.lanes.length) return;
  const NS = 'http://www.w3.org/2000/svg';
  const s = (tag, attrs, ...kids) => {
    const el = document.createElementNS(NS, tag);
    for (const [k, v] of Object.entries(attrs)) if (v != null) el.setAttribute(k, String(v));
    for (const kid of kids) if (kid != null) el.append(kid instanceof Node ? kid : document.createTextNode(String(kid)));
    return el;
  };
  const cols = columns();
  const W = DocLang.en ? 275 : 210, H = 74, GX = 64, GY = 14, P = 6;
  const tall = Math.max(...cols.map((c) => c.length)) * (H + GY) - GY;
  const at = new Map();
  cols.forEach((col, c) => {
    const top = P + (tall - (col.length * (H + GY) - GY)) / 2;
    col.forEach((l, i) => at.set(l.id, { x: P + c * (W + GX), y: top + i * (H + GY) }));
  });
  const width = cols.length * (W + GX) - GX + 2 * P;
  const height = tall + 2 * P;
  const svg = s('svg', { viewBox: `0 0 ${width} ${height}`, width, height, class: 'olMap', role: 'group', 'aria-label': t('世界线总图', 'World line map') },
    s('defs', {}, s('marker', { id: 'arrow', viewBox: '0 0 10 10', refX: 9, refY: 5, markerWidth: 7, markerHeight: 7, orient: 'auto-start-reverse' },
      s('path', { d: 'M0 0 L10 5 L0 10 z', class: 'olArrow' }))));
  for (const l of data.lanes) {
    const b = at.get(l.id);
    for (const pid of l.after || []) {
      const a = at.get(pid);
      if (!a) continue;
      const x1 = a.x + W, y1 = a.y + H / 2, x2 = b.x - 2, y2 = b.y + H / 2, mx = (x1 + x2) / 2;
      svg.append(s('path', { d: `M${x1} ${y1} C ${mx} ${y1}, ${mx} ${y2}, ${x2} ${y2}`, class: 'olEdge', 'marker-end': 'url(#arrow)' }));
    }
  }
  for (const l of data.lanes) {
    const { x, y } = at.get(l.id);
    const ms = l.steps.flatMap((st) => missionsOf(st.id));
    const done = ms.filter((m) => m.status === 'done').length;
    const fullName = content(l.name);
    const chars = [...fullName], limit = DocLang.en ? 24 : 12;
    const name = chars.length > limit ? chars.slice(0, limit - 1).join('') + '…' : fullName;
    const info = t(`${l.steps.length} 步 · ${ms.length} 关`, `${countEn(l.steps.length, 'step')} · ${countEn(ms.length, 'mission')}`) +
      (ms.length ? t(` · 完成 ${done}`, ` · ${done} complete`) : '');
    const g = s('g', { class: 'olNode', 'data-tone': l.tone || 'edf', tabindex: 0, role: 'link', 'aria-label': t(`${l.name}：${info}，跳到这条线`, `${fullName}: ${info}. Jump to this world line.`) },
      s('title', {}, `${fullName}\n${info}`),
      s('rect', { x, y, width: W, height: H, rx: 9 }),
      s('rect', { x, y, width: 5, height: H, rx: 2, class: 'olNodeBar' }),
      s('text', { x: x + 16, y: y + 24, class: 'olNodeName' }, name),
      s('text', { x: x + 16, y: y + 44, class: 'olNodeInfo' }, info));
    l.steps.slice(0, 16).forEach((st, k) => {
      const has = missionsOf(st.id).length > 0;
      g.append(s('circle', { cx: x + 20 + k * 11.5, cy: y + H - 14, r: 4, class: has ? 'olPip on' : 'olPip' }, s('title', {}, `${k + 1}. ${content(st.title)}${has ? t('（有关卡）', ' (linked mission)') : ''}`)));
    });
    const go = () => {
      const el = $(`lane-${l.id}`);
      if (!el) return;
      el.scrollIntoView({ behavior: 'smooth', block: 'start' });
      flash(el);
    };
    g.addEventListener('click', go);
    g.addEventListener('keydown', (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); go(); } });
    svg.append(g);
  }
  const done = missions.filter((m) => m.book === book).length;
  const stepsAll = data.lanes.reduce((n, l) => n + l.steps.length, 0);
  const covered = data.lanes.reduce((n, l) => n + l.steps.filter((st) => missionsOf(st.id).length).length, 0);
  $('mapInfo').textContent = t(`${data.lanes.length} 条世界线 · ${stepsAll} 步 · ${done} 个关卡`,
    `${countEn(data.lanes.length, 'world line')} · ${countEn(stepsAll, 'step')} · ${countEn(done, 'mission')}`) +
    (stepsAll ? t(` · ${covered} / ${stepsAll} 步已有关卡`, ` · Steps with missions: ${covered} of ${stepsAll}`) : '');
  $('map').replaceChildren(svg);
}

// ---- the timeline ----
// Time runs left to right through the outline's periods (eras), one row per world line, each step a card in the period
// it happens in (steps with no period sit in a 「未定时间」 column). It is edited right there by whoever may edit the
// outline, without 编辑 mode: drag a card to another period or line, click it to edit it in the side panel, ＋ in a
// cell adds a step there, period names are typed in the header. Changes go through change() like every other edit
// (undo, draft, 保存). Lines joining cards are drawn over the grid once it is laid out.

const eraOf = (id) => (data.eras || []).find((e) => e.id === id);
const canEdit = () => !!state?.editable;
let tlOpen = null;       // the step open in the timeline's side panel
let tlDrag = null;       // the card being dragged: {lane, step}
let tlRowDrag = null;    // the world line whose whole row is being dragged (by its name cell)
let tlSizer = null;      // redraws the joining lines when the grid changes size

// Where a period is on the axis; no period (or one deleted) = after all of them.
function eraRank(id) {
  const i = (data.eras || []).findIndex((e) => e.id === id);
  return i < 0 ? Infinity : i;
}

function goLane(l) {
  const el = $(`lane-${l.id}`);
  if (!el) return;
  el.scrollIntoView({ behavior: 'smooth', block: 'start' });
  flash(el);
}

function renderTimeline() {
  const can = canEdit();
  const eras = data.eras || [];
  const show = data.lanes.length > 0 && (eras.length > 0 || can);
  $('timeBox').classList.toggle('hide', !show);
  tlSizer?.disconnect();
  if (!show) { renderDrawer(); return; }
  const known = new Set(eras.map((e) => e.id));
  const loose = data.lanes.reduce((n, l) => n + l.steps.filter((st) => !known.has(st.era)).length, 0);
  const cols = [...eras.map((e) => ({ id: e.id, era: e })), ...(loose || !eras.length ? [{ id: '' }] : [])];
  // Rows in the outline's own order of lines (not the map's columns), so a line dragged to the top stays there.
  const lanes = data.lanes;
  const grid = h('div', { class: 'tl' + (can ? ' can' : ''), role: 'grid', 'aria-label': t('时间线', 'Timeline') },
  h('div', { class: 'tlCorner' }, h('span', {}, t('世界线', 'World line')), h('span', { class: 'tlAxis' }, t('时间 →', 'Time →'))),
  cols.map((c, i) => eraHead(c, i)),
  can ? h('div', { class: 'tlHead tlHeadAdd' }, h('button', { type: 'button', class: 'tlAddEra', onclick: addEra, disabled: eras.length >= 30 || busy }, t('＋ 时间段', '+ Period'))) : null,
  lanes.map((l) => [
    laneHead(l, can),
    cols.map((c, i) => cell(l, c, known, i)),
    can ? h('div', { class: 'tlCell tlPad' }) : null]));
  // Set through the CSSOM: the site's CSP (style-src 'self') drops style="" attributes.
  grid.style.gridTemplateColumns = `176px repeat(${cols.length}, minmax(220px, 1fr))${can ? ' 132px' : ''}`;
  grid.style.width = `max(100%, ${176 + cols.length * 220 + (can ? 132 : 0)}px)`;
  // The scroll box stays (only its grid is swapped) and keeps where it was scrolled to: a drop or an edit re-renders
  // the grid, and the view must not jump back to the top-left.
  let wrapBox = $('timeline').querySelector(':scope > .tlWrap');
  const at = wrapBox ? [wrapBox.scrollLeft, wrapBox.scrollTop] : null;
  if (!wrapBox) $('timeline').replaceChildren(wrapBox = h('div', { class: 'tlWrap' }));
  wrapBox.replaceChildren(grid);
  if (at) [wrapBox.scrollLeft, wrapBox.scrollTop] = at;
  $('timeInfo').textContent = t(`${eras.length} 个时间段`, countEn(eras.length, 'period'))
    + (loose ? t(` · ${loose} 步还没定时间`, ` · ${countEn(loose, 'step')} without a period`) : '');
  $('timeHelp').textContent = can
    ? t('拖动卡片换时间段或世界线 · 拖动最左一格整行换位置 · 点卡片在右侧编辑 · 格子里的 ＋ 在那里加一步 · 表头直接改时间段名称 · 改完 Ctrl+S 保存',
      'Drag a card to change its period or world line. Drag a row by its left edge to reorder it. Click a card to edit it, + to add a step, or a period heading to rename it. Press Ctrl+S to save.')
    : t('横坐标是时间，一行一条世界线；点卡片跳到那一步。', 'Time runs from left to right. Each row is a world line. Click a card to jump to that step.');
  if (can) rowDrop(grid);
  tlSizer = new ResizeObserver(() => drawLinks(grid));
  tlSizer.observe(grid);
  renderDrawer();
}

// A row's name cell. Whoever may edit drags it (anywhere on the cell) to move the whole line up or down, or presses
// Alt+↑ / Alt+↓ on the name.
function laneHead(l, can) {
  const li = data.lanes.indexOf(l);
  const title = can ? t('跳到这条线（拖动这一格整行换位置，或 Alt+↑/↓）', 'Jump to this world line. Drag this cell or use Alt+↑/↓ to move its row.')
    : t('跳到这条线', 'Jump to this world line');
  const name = h('button', { type: 'button', class: 'tlLaneName', title, onclick: () => goLane(l) }, content(l.name));
  const el = h('div', { class: 'tlLane', 'data-tone': l.tone || 'edf', 'data-lane': l.id, draggable: can ? 'true' : null },
    can ? h('span', { class: 'tlGrip', 'aria-hidden': 'true' }, '⠿') : null, name,
    h('span', { class: 'tlLaneInfo' }, t(`${l.steps.length} 步`, countEn(l.steps.length, 'step'))));
  if (!can) return el;
  name.addEventListener('keydown', (e) => {
    const to = { ArrowUp: li - 1, ArrowDown: li + 1 }[e.key];
    if (!e.altKey || to == null) return;
    e.preventDefault();
    moveLane(l, to);
  });
  el.addEventListener('dragstart', (e) => {
    tlRowDrag = l;
    e.dataTransfer.effectAllowed = 'move';
    e.dataTransfer.setData('text/plain', l.id);
    requestAnimationFrame(() => el.classList.add('dragging'));
    document.body.classList.add('tlDragging');
  });
  el.addEventListener('dragend', tlEnd);
  return el;
}

// While a row is dragged: the row under the pointer is marked, the drop goes above it (pointer in its top half) or
// below it.
function rowDrop(grid) {
  const at = (y) => {
    for (const k of grid.querySelectorAll('.tlLane')) {
      const r = k.getBoundingClientRect();
      if (y >= r.top && y < r.bottom) return { k, below: y >= r.top + r.height / 2 };
    }
    return null;
  };
  const clear = () => { for (const k of grid.querySelectorAll('.rowAbove, .rowBelow')) k.classList.remove('rowAbove', 'rowBelow'); };
  grid.addEventListener('dragover', (e) => {
    if (!tlRowDrag) return;
    e.preventDefault();
    e.dataTransfer.dropEffect = 'move';
    clear();
    const t = at(e.clientY);
    t?.k.classList.add(t.below ? 'rowBelow' : 'rowAbove');
  });
  grid.addEventListener('dragleave', (e) => { if (!grid.contains(e.relatedTarget)) clear(); });
  grid.addEventListener('drop', (e) => {
    if (!tlRowDrag) return;
    e.preventDefault();
    const l = tlRowDrag, t = at(e.clientY);
    tlEnd();
    const on = t && laneOf(t.k.dataset.lane);
    if (!on || on === l) return;
    let to = data.lanes.indexOf(on) + (t.below ? 1 : 0);
    if (data.lanes.indexOf(l) < to) to -= 1;
    moveLane(l, to);
  });
}

function moveLane(l, to) {
  const from = data.lanes.indexOf(l);
  if (from < 0 || to < 0 || to >= data.lanes.length || to === from) return;
  change(() => { data.lanes.splice(from, 1); data.lanes.splice(to, 0, l); });
  const k = document.querySelector(`.tlLane[data-lane="${CSS.escape(l.id)}"]`);
  k?.querySelector('.tlLaneName')?.focus({ preventScroll: true });
  if (k) flash(k);
  toast(t(`「${l.name}」移到了第 ${to + 1} 行`, `Moved “${content(l.name)}” to row ${to + 1}`), { label: t('撤销', 'Undo'), fn: undo });
}

function eraHead(c, i) {
  if (!c.era) return h('div', { class: 'tlHead loose' }, h('span', { class: 'tlEraName' }, t('未定时间', 'Unscheduled')));
  const e = c.era;
  const displayName = content(e.name);
  if (!canEdit()) return h('div', { class: 'tlHead' }, h('span', { class: 'tlEraNo' }, i + 1), h('span', { class: 'tlEraName', title: displayName }, displayName));
  const n = (data.eras || []).length;
  const name = h('input', { type: 'text', id: `era-${e.id}`, class: 'tlEraInput', maxlength: 40, value: e.name, autocomplete: 'off', 'aria-label': t(`第 ${i + 1} 个时间段的名称`, `Name of period ${i + 1}`) });
  name.addEventListener('input', () => edited(name.id, () => { e.name = name.value; }));
  name.addEventListener('change', () => { if (!e.name.trim()) { e.name = '（未命名）'; stash(); } render(); });
  name.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') name.blur(); });
  // Present the localized heading until the author chooses to edit the source.
  const heading = displayName === e.name ? name : h('button', { type: 'button', id: name.id, class: 'tlLaneName', title: t('编辑原文', 'Edit original name'),
    onclick: () => { heading.replaceWith(name); name.focus(); name.select(); } }, displayName);
  if (heading !== name) name.addEventListener('blur', () => { if (name.isConnected) name.replaceWith(heading); });
  return h('div', { class: 'tlHead' }, h('span', { class: 'tlEraNo' }, i + 1), heading,
    h('span', { class: 'tlEraTools' },
      h('button', { type: 'button', class: 'tlIcon', title: t('往前移', 'Move earlier'), 'aria-label': t(`把「${e.name}」往前移`, `Move “${displayName}” earlier`), disabled: i === 0 || busy, onclick: () => change(() => swap(data.eras, i, -1)) }, '‹'),
      h('button', { type: 'button', class: 'tlIcon', title: t('往后移', 'Move later'), 'aria-label': t(`把「${e.name}」往后移`, `Move “${displayName}” later`), disabled: i === n - 1 || busy, onclick: () => change(() => swap(data.eras, i, 1)) }, '›'),
      h('button', { type: 'button', class: 'tlIcon danger', title: t('删除这个时间段', 'Delete this period'), 'aria-label': t(`删除时间段「${e.name}」`, `Delete period “${displayName}”`), disabled: busy, onclick: () => removeEra(e) }, '×')));
}

function cell(l, c, known, col) {
  const steps = l.steps.filter((st) => (known.has(st.era) ? st.era : '') === c.id);
  const el = h('div', { class: 'tlCell' + (col % 2 ? ' alt' : ''), role: 'gridcell' }, steps.map((st) => card(l, st)));
  if (!canEdit()) return el;
  el.append(h('button', { type: 'button', class: 'tlNew', title: t('在这里加一步', 'Add a step here'), 'aria-label': t(`在「${l.name}」的${c.era ? `「${c.era.name}」` : '未定时间'}加一步`,
    `Add a step to “${content(l.name)}”, ${c.era ? content(c.era.name) : 'Unscheduled'}`),
    disabled: busy, onclick: () => addStepAt(l, c.id) }, '＋'));
  const clear = () => { el.classList.remove('over'); for (const k of el.querySelectorAll('.dropBefore')) k.classList.remove('dropBefore'); };
  // The card the drop goes in front of: the first one whose middle is below the pointer (none = after them all).
  const before = (y) => [...el.querySelectorAll('.tlCard:not(.dragging)')].find((k) => y < k.getBoundingClientRect().top + k.offsetHeight / 2);
  el.addEventListener('dragover', (e) => {
    if (!tlDrag) return;
    e.preventDefault();
    e.dataTransfer.dropEffect = 'move';
    clear();
    el.classList.add('over');
    before(e.clientY)?.classList.add('dropBefore');
  });
  el.addEventListener('dragleave', (e) => { if (!el.contains(e.relatedTarget)) clear(); });
  el.addEventListener('drop', (e) => {
    if (!tlDrag) return;
    e.preventDefault();
    const k = before(e.clientY);
    const d = tlDrag;
    tlEnd();
    placeStep(d, l, c.id, k ? l.steps.find((st) => `tl-${st.id}` === k.id) : null);
  });
  return el;
}

function card(l, st) {
  const i = l.steps.indexOf(st);
  const n = missionsOf(st.id).length;
  const can = canEdit();
  const el = h('div', { class: 'tlCard' + (tlOpen === st.id ? ' open' : ''), id: `tl-${st.id}`, 'data-tone': st.tone || l.tone || 'edf', tabindex: 0, role: 'button',
    draggable: can ? 'true' : null, 'aria-label': t(`${l.name} 第 ${i + 1} 步：${st.title}` + (can ? '，编辑（可拖动）' : '，跳到这一步'),
      `${content(l.name)}, step ${i + 1}: ${content(st.title)}. ${can ? 'Click to edit or drag to move.' : 'Jump to this step.'}`) },
  h('div', { class: 'tlCardTop' }, h('span', { class: 'tlNo' }, `#${i + 1}`), st.tag ? h('span', { class: 'tlTag' }, content(st.tag)) : null,
    n ? h('span', { class: 'tlHas', title: t(`${n} 个关卡`, countEn(n, 'mission')) }, t(`${n} 关`, countEn(n, 'mission'))) : null),
  h('div', { class: 'tlTitle' }, content(st.title)),
  st.body ? h('div', { class: 'tlBody' }, content(st.body)) : null);
  el.addEventListener('click', () => openCard(st.id));
  el.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); openCard(st.id); }
    else if (e.key === 'Delete' && can) { e.preventDefault(); removeStep(l, st); }
  });
  if (can) {
    el.addEventListener('dragstart', (e) => {
      tlDrag = { lane: l, step: st };
      e.dataTransfer.effectAllowed = 'move';
      e.dataTransfer.setData('text/plain', st.id);
      requestAnimationFrame(() => el.classList.add('dragging'));
      document.body.classList.add('tlDragging');
    });
    el.addEventListener('dragend', tlEnd);
  }
  return el;
}

function tlEnd() {
  tlDrag = null;
  tlRowDrag = null;
  document.body.classList.remove('tlDragging');
  for (const k of document.querySelectorAll('.tl .over, .tl .dropBefore, .tl .dragging, .tl .rowAbove, .tl .rowBelow')) k.classList.remove('over', 'dropBefore', 'dragging', 'rowAbove', 'rowBelow');
}

// A dragged card dropped in line `to`, period `eraId` ('' = none): in front of `before`, or else after the line's last
// step that is not later in time, so a line's steps stay in time order.
function placeStep(d, to, eraId, before) {
  const from = d.lane, st = d.step;
  if (before === st || !from.steps.includes(st)) return;
  if (from === to && (st.era || '') === eraId && !before && from.steps.filter((s) => (s.era || '') === eraId).at(-1) === st) return;
  change(() => {
    from.steps.splice(from.steps.indexOf(st), 1);
    if (eraId) st.era = eraId; else delete st.era;
    let at = 0;
    if (before) at = to.steps.indexOf(before);
    else to.steps.forEach((s, k) => { if (eraRank(s.era) <= eraRank(eraId)) at = k + 1; });
    to.steps.splice(at, 0, st);
  });
  $(`tl-${st.id}`)?.focus({ preventScroll: true });
  flash($(`tl-${st.id}`));
  const periodName = eraOf(eraId)?.name;
  toast(t(`「${st.title}」移到了「${to.name}」· ${periodName || '未定时间'}`,
    `Moved “${content(st.title)}” to “${content(to.name)}” · ${periodName ? content(periodName) : 'Unscheduled'}`), { label: t('撤销', 'Undo'), fn: undo });
}

function addStepAt(l, eraId) {
  const st = { id: uid(), tag: '', title: '新的一步', body: '', ...(eraId ? { era: eraId } : {}) };
  let at = 0;
  l.steps.forEach((s, k) => { if (eraRank(s.era) <= eraRank(eraId)) at = k + 1; });
  change(() => l.steps.splice(at, 0, st));
  openCard(st.id);
  $(`st-title-${st.id}`)?.select();
}

function openCard(id) {
  if (!canEdit()) { goStep(id); return; }
  tlOpen = id;
  openStep = null;
  typed = null;
  render();
  $(`st-title-${id}`)?.focus();
}

function closeDrawer() {
  const id = tlOpen;
  tlOpen = null;
  typed = null;
  render();
  $(`tl-${id}`)?.focus({ preventScroll: true });
}

// The side panel editing the step clicked on the timeline (the same form as in the lines below).
function renderDrawer() {
  let box = $('tlDrawer');
  const l = tlOpen && canEdit() ? data.lanes.find((x) => x.steps.some((st) => st.id === tlOpen)) : null;
  if (!l) { tlOpen = null; box?.remove(); return; }
  const st = l.steps.find((x) => x.id === tlOpen);
  const i = l.steps.indexOf(st);
  if (!box) {
    document.body.append(box = h('aside', { id: 'tlDrawer', class: 'tlDrawer', 'aria-label': t('编辑这一步', 'Edit this step') }));
    box.addEventListener('keydown', (e) => { if (e.key === 'Escape') { e.preventDefault(); closeDrawer(); } });
  }
  box.dataset.tone = st.tone || l.tone || 'edf';
  box.replaceChildren(
    h('div', { class: 'tlDrawerHead' }, h('div', {}, h('div', { class: 'tlDrawerLane' }, content(l.name)), h('div', { class: 'tlDrawerNo' }, t(`第 ${i + 1} 步`, `Step ${i + 1}`) + ' · ' + (eraOf(st.era) ? content(eraOf(st.era).name) : t('未定时间', 'Unscheduled')))),
      h('button', { type: 'button', class: 'tlIcon big', 'aria-label': t('关闭', 'Close'), title: t('关闭（Esc）', 'Close (Esc)'), onclick: closeDrawer }, '×')),
    stepEditor(l, st, i, closeDrawer));
}

function goStep(id) {
  const el = $(`step-${id}`);
  if (!el) return;
  el.scrollIntoView({ behavior: 'smooth', block: 'center' });
  flash(el);
}

// The lines between cards: each line's steps in order, and (dashed) from the last step of the lines a line follows
// to its first step. Drawn from where the cards actually are, so they follow the layout.
function drawLinks(grid) {
  if (!grid.isConnected) return;
  const NS = 'http://www.w3.org/2000/svg';
  const s = (tag, attrs) => {
    const el = document.createElementNS(NS, tag);
    for (const [k, v] of Object.entries(attrs)) el.setAttribute(k, String(v));
    return el;
  };
  const g = grid.getBoundingClientRect();
  const box = (st) => {
    const el = document.getElementById(`tl-${st.id}`);
    if (!el) return null;
    const r = el.getBoundingClientRect();
    return { l: r.left - g.left, r: r.right - g.left, t: r.top - g.top, b: r.bottom - g.top };
  };
  const svg = s('svg', { class: 'tlLinks', width: grid.scrollWidth, height: grid.scrollHeight, 'aria-hidden': 'true' });
  svg.append(s('defs', {}));
  svg.firstChild.append(Object.assign(s('marker', { id: 'tlArrow', viewBox: '0 0 10 10', refX: 9, refY: 5, markerWidth: 6, markerHeight: 6, orient: 'auto-start-reverse' })));
  svg.querySelector('marker').append(s('path', { d: 'M0 0 L10 5 L0 10 z', class: 'tlArrowHead' }));
  const link = (a, b, cls) => {
    if (!a || !b) return;
    let d;
    if (b.l > a.r + 4) {
      const y1 = (a.t + a.b) / 2, y2 = (b.t + b.b) / 2, mx = (a.r + b.l) / 2;
      d = `M${a.r} ${y1} C ${mx} ${y1}, ${mx} ${y2}, ${b.l - 2} ${y2}`;
    } else if (b.t >= a.b) {
      const x1 = (a.l + a.r) / 2, x2 = (b.l + b.r) / 2, my = (a.b + b.t) / 2;
      d = `M${x1} ${a.b} C ${x1} ${my}, ${x2} ${my}, ${x2} ${b.t - 2}`;
    } else return;   // backwards in time and above: no tidy way to draw it
    svg.append(s('path', { d, class: 'tlLink' + cls, 'marker-end': 'url(#tlArrow)' }));
  };
  for (const l of data.lanes) {
    l.steps.forEach((st, i) => { if (i) link(box(l.steps[i - 1]), box(st), ''); });
    if (!l.steps.length) continue;
    for (const pid of l.after || []) {
      const p = laneOf(pid);
      if (p?.steps.length) link(box(p.steps.at(-1)), box(l.steps[0]), ' join');
    }
  }
  grid.querySelector('.tlLinks')?.remove();
  grid.prepend(svg);
}

function addEra() {
  const e = { id: uid(), name: '新时间段' };
  change(() => { (data.eras ||= []).push(e); });
  const field = $(`era-${e.id}`);
  if (field instanceof HTMLButtonElement) field.click();
  else field?.select();
}

function removeEra(e) {
  const n = data.lanes.reduce((k, l) => k + l.steps.filter((st) => st.era === e.id).length, 0);
  change(() => {
    data.eras = data.eras.filter((x) => x.id !== e.id);
    if (!data.eras.length) delete data.eras;
    for (const l of data.lanes) for (const st of l.steps) if (st.era === e.id) delete st.era;
  });
  toast(t(`已删除时间段「${e.name}」` + (n ? `（${n} 步改为未定时间）` : ''),
    `Deleted period “${content(e.name)}”` + (n ? `. Moved ${countEn(n, 'step')} to Unscheduled.` : '')), { label: t('撤销', 'Undo'), fn: undo }, n ? 'warn' : '');
}

function flash(el) {
  el.classList.remove('flash');
  void el.offsetWidth;
  el.classList.add('flash');
}

function mergeBand(col) {
  const from = [...new Set(col.flatMap((l) => l.after || []))].map(laneOf).filter(Boolean);
  if (!from.length) return null;
  const NS = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(NS, 'svg');
  svg.setAttribute('viewBox', '0 0 520 40');
  svg.setAttribute('aria-hidden', 'true');
  from.forEach((_, i) => {
    const x = from.length === 1 ? 260 : 40 + (440 * i) / (from.length - 1);
    const p = document.createElementNS(NS, 'path');
    p.setAttribute('d', `M${x} 0 C ${x} 22, 260 14, 260 32`);
    svg.append(p);
  });
  const tip = document.createElementNS(NS, 'polygon');
  tip.setAttribute('points', '253,30 267,30 260,40');
  svg.append(tip);
  const names = from.map((l) => content(l.name)).join(t(' ＋ ', ' + '));
  return h('div', { class: 'olMerge' }, svg, h('span', {}, t(`${names} 汇入`, `Continues from ${names}`)));
}

const small = (text, fn, opts = {}) => h('button', { type: 'button', class: 'btn ghost small' + (opts.danger ? ' danger' : ''), onclick: fn,
  disabled: opts.disabled || busy, title: opts.title || null, 'aria-label': opts.label || null }, text);

function renderLane(l) {
  const li = data.lanes.indexOf(l);
  const ms = l.steps.flatMap((st) => missionsOf(st.id));
  const head = editing ? laneEditor(l, li) : [
    h('div', { class: 'row' }, h('h3', { class: 'olName' }, content(l.name)),
      h('span', { class: 'muted' }, t(`${l.steps.length} 步 · ${ms.length} 关`, `${countEn(l.steps.length, 'step')} · ${countEn(ms.length, 'mission')}`))),
    l.note ? h('p', { class: 'muted olNote' }, content(l.note)) : null,
    (l.after || []).length ? h('p', { class: 'muted small' }, t('接在 ', 'Follows '),
      l.after.map((id) => laneOf(id)?.name).filter(Boolean).map((name) => content(name)).join(t('、', ', ')), t(' 之后', '')) : null];
  const list = h('ol', { class: 'olSteps' }, l.steps.map((st, i) => renderStep(l, st, i)));
  if (editing) {
    // Dropping below the last step (or into an empty line) puts the step at the end.
    list.addEventListener('dragover', (e) => { if (drag && e.target === list) { e.preventDefault(); list.classList.add('dropInto'); } });
    list.addEventListener('dragleave', () => list.classList.remove('dropInto'));
    list.addEventListener('drop', (e) => {
      if (!drag || e.target !== list) return;
      e.preventDefault();
      const d = drag;
      endDrag();
      moveStep(d.lane, d.step, l, l.steps.length - (d.lane === l ? 1 : 0));
    });
  }
  return h('section', { class: 'olLane', id: `lane-${l.id}`, 'data-tone': l.tone || 'edf', 'aria-label': content(l.name) }, head, list,
    editing ? small(t('＋ 在最后加一步', '+ Add a step at the end'), () => addStep(l, l.steps.length)) : null);
}

function laneEditor(l, li) {
  const name = h('input', { type: 'text', id: `ln-${l.id}`, class: 'olNameInput', maxlength: 40, value: l.name, 'aria-label': t('世界线名称', 'World line name'), placeholder: t('世界线名称', 'World line name') });
  name.addEventListener('input', () => edited(name.id, () => { l.name = name.value; }));
  name.addEventListener('change', () => { if (!l.name.trim()) { l.name = '（未命名）'; name.value = l.name; stash(); } renderMap(); });
  const note = h('textarea', { id: `lnote-${l.id}`, maxlength: 1000, rows: 2, placeholder: t('这条线讲什么（可空）', 'What happens in this world line? (optional)'), 'aria-label': t('说明', 'Description') });
  note.value = l.note || '';
  note.addEventListener('input', () => { edited(note.id, () => { l.note = note.value; }); grow(note); });
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': t('颜色', 'Color') }, Object.entries(TONES).map(([v, label]) =>
    h('button', { type: 'button', role: 'radio', class: 'tone-' + v, 'aria-checked': String((l.tone || 'edf') === v), onclick: () => change(() => { l.tone = v; }) }, label)));
  const others = data.lanes.filter((o) => o !== l);
  const after = h('div', { class: 'choices' }, others.length ? others.map((o) => {
    const box = h('input', { type: 'checkbox', checked: (l.after || []).includes(o.id) });
    box.addEventListener('change', () => change(() => { l.after = box.checked ? [...new Set([...(l.after || []), o.id])] : (l.after || []).filter((x) => x !== o.id); }));
    return h('label', {}, box, content(o.name));
  }) : h('span', { class: 'muted' }, t('（还没有别的世界线）', 'No other world lines yet.')));
  const more = h('details', { class: 'olMore', id: `lmore-${l.id}` }, h('summary', {}, t('说明、颜色、接在哪些线后面', 'Description, color and preceding world lines')),
    h('div', { class: 'stField' }, note), h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('颜色', 'Color')), tone),
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('接在哪些线后面（几条线汇合就都勾上）', 'Which world lines lead here? Select all that converge here.')), after));
  if (!l.name || l.name === '新世界线') more.open = true;
  queueMicrotask(() => grow(note));
  return [h('div', { class: 'row olLaneHead' }, name,
    small('←', () => change(() => swap(data.lanes, li, -1)), { disabled: li === 0, label: t('往前移这条线', 'Move this world line earlier'), title: t('往前移', 'Move earlier') }),
    small('→', () => change(() => swap(data.lanes, li, 1)), { disabled: li === data.lanes.length - 1, label: t('往后移这条线', 'Move this world line later'), title: t('往后移', 'Move later') }),
    small(t('删除', 'Delete'), () => removeLane(l), { danger: true, label: t(`删除世界线「${l.name}」`, `Delete world line “${content(l.name)}”`) })), more];
}

function swap(arr, i, d) {
  const j = i + d;
  if (j >= 0 && j < arr.length) [arr[i], arr[j]] = [arr[j], arr[i]];
}

function renderStep(l, st, i) {
  const ms = missionsOf(st.id);
  const linkable = book && savedSteps().has(st.id);
  const open = editing && openStep === st.id;
  const item = h('li', { class: 'olStep' + (open ? ' open' : ''), id: `step-${st.id}`, 'data-tone': st.tone || null }, h('span', { class: 'olDot' }, i + 1));
  if (open) item.append(stepEditor(l, st, i));
  else {
    const cardAttrs = editing ? { class: 'olCard', tabindex: 0, role: 'button', 'aria-label': t(`编辑第 ${i + 1} 步「${st.title}」`, `Edit step ${i + 1}: ${content(st.title)}`),
      onclick: (e) => { if (!e.target.closest('a')) openForm(st.id); },
      onkeydown: (e) => stepKeys(e, l, st, i) } : { class: 'olCard' };
    item.append(h('div', cardAttrs,
      h('h3', {}, editing ? h('span', { class: 'olGrip', draggable: 'true', title: t('拖动到别的位置或别的线（或选中后按 Alt+方向键）', 'Drag to another position or world line, or focus the card and press Alt + an arrow key.'), 'aria-hidden': 'true' }, '⠿') : null,
        content(st.title), st.tag ? h('span', { class: 'olTag' }, content(st.tag)) : null,
        eraOf(st.era) ? h('span', { class: 'olWhen' }, content(eraOf(st.era).name)) : null),
      st.body ? h('p', {}, content(st.body)) : null));
  }
  // The missions written for this step, and (for its group) a way to write one more.
  if (ms.length || (state.editable && linkable)) {
    item.append(h('ul', { class: 'olMissions', 'aria-label': t(`第 ${i + 1} 步的关卡`, `Missions for step ${i + 1}`) },
      ms.map((m) => h('li', {}, h('a', { href: `/story.html?group=${encodeURIComponent(group ?? '')}&id=${m.id}` },
        h('span', { class: 'olMNo' }, t(`第 ${m.n} 关`, `Mission ${m.n}`)), content(m.title)), h('span', { class: 'badge st-' + m.status }, STATUS[m.status] || m.status))),
      state.editable && linkable ? h('li', {}, h('a', { class: 'olWrite', href: `/story.html?group=${encodeURIComponent(group ?? '')}&new=1&book=${book}&step=${encodeURIComponent(st.id)}` }, t('＋ 写关卡', '+ Write a mission'))) : null));
  } else if (editing && !linkable) {
    item.append(h('p', { class: 'muted small olMissions' }, t('保存大纲后就能给这一步写关卡', 'Save the outline to write missions for this step.')));
  }
  // The 设定集 entries that appear in this step.
  const ds = book ? designs.filter((d) => d.book === book && d.steps.includes(st.id)) : [];
  if (ds.length || (state.editable && linkable)) {
    const g = encodeURIComponent(group ?? '');
    item.append(h('p', { class: 'olDesigns small', 'aria-label': t(`第 ${i + 1} 步的设定`, `Design entries for step ${i + 1}`) }, ds.length ? h('span', { class: 'muted' }, t('设定：', 'Design entries: ')) : null,
      ds.map((d) => h('a', { class: 'tag', href: `/design.html?group=${g}&id=${d.id}` }, content(d.name))),
      state.editable && linkable ? h('a', { class: 'olWrite', href: `/design.html?group=${g}&new=1&book=${book}&step=${encodeURIComponent(st.id)}` }, t('＋ 设定', '+ Add a design entry')) : null));
  }
  if (editing && !open) {
    const grip = item.querySelector('.olGrip');
    grip.addEventListener('dragstart', (e) => {
      drag = { lane: l, step: st };
      e.dataTransfer.effectAllowed = 'move';
      e.dataTransfer.setData('text/plain', st.id);
      e.dataTransfer.setDragImage(item, 16, 16);
      item.classList.add('dragging');
      document.body.classList.add('dragActive');
    });
    grip.addEventListener('dragend', endDrag);
    item.addEventListener('dragover', (e) => {
      if (!drag || drag.step === st) return;
      e.preventDefault();
      const above = e.clientY < item.getBoundingClientRect().top + item.offsetHeight / 2;
      item.classList.toggle('dropBefore', above);
      item.classList.toggle('dropAfter', !above);
    });
    item.addEventListener('dragleave', () => item.classList.remove('dropBefore', 'dropAfter'));
    item.addEventListener('drop', (e) => {
      if (!drag || drag.step === st) return;
      e.preventDefault();
      const above = item.classList.contains('dropBefore');
      const d = drag;
      endDrag();
      let to = i + (above ? 0 : 1);
      if (d.lane === l && d.lane.steps.indexOf(d.step) < to) to -= 1;
      moveStep(d.lane, d.step, l, to);
    });
  }
  return item;
}

function endDrag() {
  drag = null;
  document.body.classList.remove('dragActive');
  for (const el of document.querySelectorAll('.dragging, .dropBefore, .dropAfter, .dropInto')) el.classList.remove('dragging', 'dropBefore', 'dropAfter', 'dropInto');
}

// Keys on a step (editing): Enter opens it, Alt+↑/↓ moves it in its line, Alt+←/→ to the same place in the next line,
// Delete removes it (undoable).
function stepKeys(e, l, st, i) {
  if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); openForm(st.id); return; }
  if (e.key === 'Delete') { e.preventDefault(); removeStep(l, st); return; }
  if (!e.altKey) return;
  const li = data.lanes.indexOf(l);
  const move = { ArrowUp: [l, i - 1], ArrowDown: [l, i + 1], ArrowLeft: [data.lanes[li - 1], i], ArrowRight: [data.lanes[li + 1], i] }[e.key];
  if (!move) return;
  e.preventDefault();
  const [to, at] = move;
  if (!to || at < 0 || (to === l && at >= l.steps.length)) return;
  moveStep(l, st, to, Math.min(at, to.steps.length - (to === l ? 1 : 0)));
  $(`step-${st.id}`)?.querySelector('.olCard')?.focus();
}

function moveStep(from, st, to, index) {
  const at = from.steps.indexOf(st);
  if (at < 0 || (from === to && at === index)) return;
  change(() => {
    from.steps.splice(at, 1);
    to.steps.splice(Math.max(0, Math.min(index, to.steps.length)), 0, st);
  });
  flash($(`step-${st.id}`));
  if (from !== to) {
    const position = to.steps.indexOf(st) + 1;
    toast(t(`「${st.title}」移到了「${to.name}」第 ${position} 步`, `Moved “${content(st.title)}” to step ${position} of “${content(to.name)}”.`), { label: t('撤销', 'Undo'), fn: undo });
  }
}

// `done`: what closing the form does (the timeline's side panel passes its own); none = back to the step in its line.
function stepEditor(l, st, i, done) {
  const field = (key, input, label) => h('div', { class: 'stField' }, h('label', { for: input.id }, label), input);
  const title = h('input', { type: 'text', id: `st-title-${st.id}`, maxlength: 80, value: st.title, autocomplete: 'off' });
  title.addEventListener('input', () => edited(title.id, () => { st.title = title.value; }));
  const tag = h('input', { type: 'text', id: `st-tag-${st.id}`, maxlength: 20, value: st.tag || '', placeholder: t('比如「关卡」「剧情」「DLC」', 'For example: Mission, Story, DLC'), autocomplete: 'off' });
  tag.addEventListener('input', () => edited(tag.id, () => { st.tag = tag.value; }));
  const body = h('textarea', { id: `st-body-${st.id}`, maxlength: 4000, rows: 4, placeholder: t('这一步发生什么', 'What happens in this step?') });
  body.value = st.body || '';
  body.addEventListener('input', () => { edited(body.id, () => { st.body = body.value; }); grow(body); });
  queueMicrotask(() => grow(body));
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': t('颜色', 'Color') },
    [['', t('跟随线', 'Use world line color')], ...Object.entries(TONES)].map(([v, label]) => h('button', { type: 'button', role: 'radio', class: v ? 'tone-' + v : '', 'aria-checked': String((st.tone || '') === v),
      onclick: () => change(() => { if (v) st.tone = v; else delete st.tone; }) }, label)));
  const li = data.lanes.indexOf(l);
  const era = h('select', { id: `st-era-${st.id}` }, h('option', { value: '' }, t('未定', 'Unscheduled')),
    (data.eras || []).map((e) => h('option', { value: e.id, selected: st.era === e.id }, content(e.name))));
  era.addEventListener('change', () => change(() => { if (era.value) st.era = era.value; else delete st.era; }));
  const where = h('select', { id: `st-lane-${st.id}`, 'aria-label': t('移到哪条线', 'Move to world line') },
    data.lanes.map((o) => h('option', { value: o.id, selected: o === l }, content(o.name))));
  where.addEventListener('change', () => { const to = laneOf(where.value); if (to && to !== l) moveStep(l, st, to, to.steps.length); });
  const close = () => {
    if (!st.title.trim()) { st.title = '（未命名）'; stash(); }
    if (done) { typed = null; done(); return; }
    openStep = null;
    typed = null;
    render();
    $(`step-${st.id}`)?.querySelector('.olCard')?.focus();
  };
  return h('div', { class: 'olForm', onkeydown: (e) => { if (e.key === 'Escape') { e.preventDefault(); close(); } } },
    h('div', { class: 'olFormGrid' }, field('title', title, t('标题', 'Title')), field('tag', tag, t('标签', 'Tag'))),
    field('body', body, t('内容', 'Description')),
    (data.eras || []).length ? field('era', era, t('发生在哪个时间段（时间线的横坐标）', 'Period on the timeline')) : null,
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, t('颜色（区分同一条线里不同来源的步骤）', 'Color (to distinguish steps from different sources)')), tone),
    h('div', { class: 'row olFormBar' }, h('button', { type: 'button', class: 'btn small', onclick: close, title: 'Esc' }, t('完成', 'Done')),
      small('↑', () => moveStep(l, st, l, i - 1), { disabled: i === 0, label: t('上移', 'Move up'), title: t('上移（Alt+↑）', 'Move up (Alt+↑)') }),
      small('↓', () => moveStep(l, st, l, i + 1), { disabled: i === l.steps.length - 1, label: t('下移', 'Move down'), title: t('下移（Alt+↓）', 'Move down (Alt+↓)') }),
      h('span', { class: 'moveTo' }, t('移到', 'Move to'), where), li >= 0 ? small(t('＋ 在下面插一步', '+ Insert a step below'), () => addStep(l, i + 1)) : null,
      h('span', { class: 'grow' }), small(t('删除这一步', 'Delete this step'), () => removeStep(l, st), { danger: true })));
}

function openForm(id) {
  openStep = id;
  tlOpen = null;
  typed = null;
  render();
  $(`st-title-${id}`)?.focus();
}

function addStep(l, at) {
  const st = { id: uid(), tag: '', title: '新的一步', body: '' };
  change(() => l.steps.splice(at, 0, st));
  openForm(st.id);
  $(`st-title-${st.id}`)?.select();
}

function addLane() {
  const l = { id: uid(), name: '新世界线', note: '', tone: 'edf', after: [], steps: [] };
  change(() => data.lanes.push(l));
  const input = $(`ln-${l.id}`);
  input?.scrollIntoView({ block: 'center', behavior: 'smooth' });
  input?.focus();
  input?.select();
}

function removeStep(l, st) {
  const n = missionsOf(st.id).length;
  change(() => { l.steps.splice(l.steps.indexOf(st), 1); if (openStep === st.id) openStep = null; });
  const notice = t(`已删除「${st.title}」`, `Deleted “${content(st.title)}”.`);
  const linked = n ? t(`；有 ${n} 个关卡关联着这一步，保存后它们会显示「大纲里已没有这一步」`, ` After saving, ${countEn(n, 'linked mission')} will show that this step was removed.`) : '';
  toast(notice + linked, { label: t('撤销', 'Undo'), fn: undo }, n ? 'warn' : '');
}

function removeLane(l) {
  const n = l.steps.reduce((k, st) => k + missionsOf(st.id).length, 0);
  change(() => {
    data.lanes.splice(data.lanes.indexOf(l), 1);
    for (const o of data.lanes) o.after = (o.after || []).filter((id) => id !== l.id);
  });
  const notice = t(`已删除世界线「${l.name}」和它的 ${l.steps.length} 步`, `Deleted world line “${content(l.name)}” and its ${countEn(l.steps.length, 'step')}.`);
  const linked = n ? t(`（${n} 个关卡关联着它们）`, ` ${countEn(n, 'mission')} linked to these steps.`) : '';
  toast(notice + linked, { label: t('撤销', 'Undo'), fn: undo }, n ? 'warn' : '');
}

function asText() {
  const sections = [];
  if (data.title) sections.push('# ' + content(data.title));
  if (data.eras?.length) sections.push(t('时间段：', 'Periods: ') + data.eras.map((e) => content(e.name)).join(' → '));
  for (const l of columns().flat()) {
    const name = content(l.name);
    const parents = (l.after || []).map(laneOf).filter(Boolean).map((lane) => content(lane.name)).join(t('、', ', '));
    const heading = t(`【${name}】`, `## ${name}`) + (parents ? t(`（接在 ${parents} 之后）`, ` (follows ${parents})`) : '');
    const lines = [heading];
    if (l.note) lines.push(content(l.note));
    l.steps.forEach((st, i) => {
      const era = eraOf(st.era);
      const tag = st.tag ? t(`［${st.tag}］`, ` [${content(st.tag)}]`) : '';
      const period = era ? t(`（${era.name}）`, ` (${content(era.name)})`) : '';
      lines.push(`${i + 1}. ${content(st.title)}${tag}${period}`);
      if (st.body) lines.push('   ' + content(st.body).replace(/\n/g, '\n   '));
    });
    sections.push(lines.join('\n'));
  }
  return sections.join('\n\n');
}

async function copyOutline() {
  toast((await copyText(asText())) ? t('已复制为文字', 'Outline copied') : t('复制失败：浏览器不让访问剪贴板', 'Copy failed. Your browser blocked clipboard access.'));
}

// ---- saving ----

async function save() {
  if (busy || !dirty() || !state?.editable) return;
  busy = true;
  problem = null;
  error('');
  status();
  const key = draftKey();
  try {
    const out = await api('/api/outline/save', { group, book: book || 0, outline: data, version: book ? version : 0 });
    drafts.drop(key);
    book = out.book;
    busy = false;
    await load();
    toast(t('大纲已保存', 'Outline saved'));
  } catch (e) {
    busy = false;
    problem = e.status === 409 && book ? { kind: 'conflict', text: t('别人刚保存过这份大纲，你的改动还没存上。', 'Someone saved a newer version. Your changes are still unsaved.') } : { kind: 'error', text: t('保存失败：', 'Save failed: ') + e.message };
    render();
  }
}

// Mine wins: take the newest version number and save again (the other person's version is replaced).
async function overwrite() {
  const fresh = await api(`/api/outline?group=${encodeURIComponent(group ?? '')}&book=${book}`);
  if (fresh.book !== book) { problem = { kind: 'error', text: t('这份大纲已经被删掉了；可以「复制我的为文字」后新建一份。', 'This outline was deleted. Copy your draft as text and start a new outline.') }; renderProblem(); return; }
  version = fresh.version;
  problem = null;
  await save();
}

async function discardMine() {
  drafts.drop(draftKey());
  problem = null;
  past.length = future.length = 0;
  await load();
}

// ---- loading, switching ----

async function load() {
  const q = new URLSearchParams();
  if (group != null) q.set('group', group);
  if (book) q.set('book', book);
  const [answer, story, design] = await Promise.all([api('/api/outline' + (q.size ? '?' + q : '')),
    api('/api/story' + (group == null ? '' : '?group=' + encodeURIComponent(group))).catch(() => null),
    api('/api/design' + (group == null ? '' : '?group=' + encodeURIComponent(group))).catch(() => null)]);
  state = answer;
  designs = design && design.group === state.group ? design.rows : [];
  group = state.group;
  if (book !== 0 || !state.member) book = state.book || null;
  if (book === null && state.member && !state.books.length) book = 0;   // nothing yet: the first save makes outline 1
  data = book && state.outline ? structuredClone(state.outline) : structuredClone(EMPTY);
  base = JSON.stringify(data);
  version = book ? state.version : 0;
  missions = story && story.group === group ? story.rows.map((r, i) => ({ ...r, n: i + 1 })) : [];
  past.length = future.length = 0;
  typed = null;
  const d = state.editable ? drafts.get(draftKey()) : null;
  offer = d?.data && JSON.stringify(d.data) !== base ? d : null;
  if (d && !offer) drafts.drop(draftKey());
  $('me').textContent = meText(state.me);
  $('auth').textContent = state.me ? t('退出', 'Sign out') : t('登录', 'Sign in');
  $('auth').href = state.me ? '/logout' : '/login.html';
  $('groupBar').classList.toggle('hide', groupButtons($('group'), state.groups, group, switchGroup) < 2);
  renderBooks();
  render();
  if (firstLoad) {
    firstLoad = false;
    const target = location.hash.startsWith('#step-') || location.hash.startsWith('#lane-') ? document.getElementById(decodeURIComponent(location.hash.slice(1))) : null;
    if (target) { target.scrollIntoView({ block: 'center' }); flash(target); }
  }
}

// The group's outlines as buttons, the shown one pressed; the address keeps ?book= so a link opens the same one.
function renderBooks() {
  const list = state.books.map((b) => ({ book: b.book, label: (b.main ? '★ ' : '') + outlineName(b.title, b.book) + (b.lanes ? '' : t('（空）', ' (empty)')) }));
  if (book === 0 && state.member) list.push({ book: 0, label: t('新大纲（还没保存）', 'New outline (unsaved)') });
  $('books').replaceChildren(...list.map((b) => h('button', { type: 'button', class: 'chip', 'aria-pressed': String(b.book === book),
    onclick: () => { if (b.book !== book) leave(() => { book = b.book; return b.book ? load() : null; }); } }, b.label)));
  $('newBook').classList.toggle('hide', !state.member || book === 0);
  $('bookBar').classList.toggle('hide', list.length < 2 && !state.member);
  const url = new URL(location.href);
  if (book) url.searchParams.set('book', book); else url.searchParams.delete('book');
  if (url.href !== location.href) history.replaceState(null, '', url);
}

// Switching away keeps unsaved edits as a draft (offered again on coming back). Only where this browser cannot keep
// drafts does a switch with unsaved edits need a second click.
let leaveArmed = false;
function leave(go) {
  if (dirty() && !drafts.ok && !leaveArmed) {
    leaveArmed = true;
    error(t('当前大纲有改动还没保存（这个浏览器存不了草稿）：先保存，或再点一次放弃改动', 'Your changes are unsaved and this browser cannot store a draft. Save first or select again to discard them.'));
    return;
  }
  if (dirty()) toast(t('没保存的改动已留作本机草稿，回到这份大纲时可以恢复', 'A local draft was kept. Return to this outline to restore it.'));
  leaveArmed = false;
  error('');
  problem = null;
  openStep = null;
  const next = go();
  if (next) next.catch((e) => error(e.message));
}
function switchGroup(g) { leave(() => { group = g; book = null; return load(); }); }

$('newBook').addEventListener('click', () => leave(() => {
  book = 0;
  data = structuredClone(EMPTY);
  base = JSON.stringify(EMPTY);
  version = 0;
  state.updated_at = null;
  state.author = null;
  past.length = future.length = 0;
  const d = drafts.get(draftKey());
  offer = d?.data && JSON.stringify(d.data) !== base ? d : null;
  editing = true;
  renderBooks();
  render();
  $('titleInput').focus();
}));
$('titleInput').addEventListener('input', () => edited('titleInput', () => { data.title = $('titleInput').value; }));
$('edit').addEventListener('click', () => { editing = !editing; openStep = null; render(); });
$('addLane').addEventListener('click', addLane);
$('undo').addEventListener('click', undo);
$('redo').addEventListener('click', redo);
$('save').addEventListener('click', save);
$('copy').addEventListener('click', copyOutline);
$('removeBook').addEventListener('click', async () => {
  const btn = $('removeBook');
  if (btn.dataset.armed !== '1') { btn.dataset.armed = '1'; const name = outlineName(data.title, book); btn.textContent = t(`再点一次删除「${name}」`, `Click again to delete “${name}”`); return; }
  busy = true;
  error('');
  render();
  try {
    await api('/api/outline/remove', { group, book, version });
    drafts.drop(draftKey());
    book = null;
    editing = false;
    await load();
    toast(t('已删除这份大纲', 'Outline deleted'));
  } catch (e) { error(t('删除失败：', 'Delete failed: ') + e.message); } finally { busy = false; btn.dataset.armed = ''; btn.textContent = t('删除这份大纲', 'Delete outline'); render(); }
});
document.addEventListener('keydown', (e) => {
  const mod = e.ctrlKey || e.metaKey;
  if (mod && e.key.toLowerCase() === 's') { e.preventDefault(); save(); return; }
  if (!state?.editable) return;
  const t = e.target;
  if (t instanceof HTMLElement && (t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName))) return;
  if (mod && !e.shiftKey && e.key.toLowerCase() === 'z') { e.preventDefault(); undo(); }
  else if (mod && (e.key.toLowerCase() === 'y' || (e.shiftKey && e.key.toLowerCase() === 'z'))) { e.preventDefault(); redo(); }
});
window.addEventListener('beforeunload', (e) => { if (dirty() && !drafts.ok) e.preventDefault(); });
load().catch((e) => { error(t('加载失败：', 'Load failed: ') + e.message); $('board').textContent = t('暂时无法加载大纲，请刷新重试。', 'Unable to load this outline. Refresh to try again.'); });
