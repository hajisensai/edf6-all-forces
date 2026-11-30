'use strict';
// 剧情大纲 (/api/outline): a group's outlines (several per group, `book`), each one's world lines drawn as a map (which
// line leads into which) and as timelines of steps. It says what happens; 关卡策划 (/story.html) says how each mission
// plays it, and every step lists the missions written for it.
// Anyone reads; the group's members edit in place (编辑 mode): typing changes the outline at once and goes into a draft
// in this browser, so a closed tab loses nothing; 保存 / Ctrl+S sends the whole outline with the version it was made
// from, and an outline someone saved meanwhile is never overwritten without asking. Every change can be undone
// (Ctrl+Z outside a text box, or the 撤销 buttons). Players' text only goes into text nodes (ui.js h()).

const $ = (id) => document.getElementById(id);
const EMPTY = { title: '', lanes: [] };
const TONES = { edf: '绿', hazard: '橙', violet: '紫' };
const STATUS = { planned: '构思中', writing: '制作中', testing: '待测试', done: '已完成' };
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
const when = (ms) => new Date(ms).toLocaleString('zh-CN', { hour12: false });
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
  if (!past.length) return toast('没有可以撤销的改动');
  future.push(JSON.stringify(data));
  data = JSON.parse(past.pop());
  typed = null;
  stash();
  render();
}

function redo() {
  if (!future.length) return toast('没有可以重做的改动');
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
  $('saved').textContent = busy ? '保存中…' : d ? (drafts.ok ? '有改动还没保存 · 草稿已存在本机 · Ctrl+S 保存' : '有改动还没保存 · Ctrl+S 保存')
    : state?.updated_at ? (state.author ? `创建者：${state.author} · ` : '') + `最后由 ${state.updated_by} 于 ${when(state.updated_at)} 保存` : '';
  $('edit').classList.toggle('hide', !canEdit);
}

function render() {
  keepFocus(() => {
    const canEdit = !!state?.editable;
    if (!canEdit) editing = false;
    $('title').textContent = data.title || (book ? `大纲 ${book}` : '新大纲');
    $('title').classList.toggle('hide', editing);
    $('titleInput').classList.toggle('hide', !editing);
    if (document.activeElement !== $('titleInput')) $('titleInput').value = data.title || '';
    for (const id of ['addLane', 'undo', 'redo']) $(id).classList.toggle('hide', !editing);
    $('removeBook').classList.toggle('hide', !editing || !book || !state?.member);
    $('badges').replaceChildren(...fill(state?.main ? h('span', { class: 'badge olMain' }, '主大纲') : null,
      state?.open ? h('span', { class: 'badge', title: '有账号的人都能编辑，不限组' }, '所有账号可编辑') : null));
    $('who').textContent = state?.open ? '登录的账号都能改' : '同组成员都能改';
    $('removeBook').disabled = busy;
    $('newBook').disabled = busy;
    $('edit').textContent = editing ? '完成编辑' : '编辑';
    $('edit').setAttribute('aria-pressed', String(editing));
    $('edit').disabled = busy;
    $('hint').classList.toggle('hide', !editing);
    status();
    renderOffer();
    renderProblem();
    renderMap();
    renderTimeline();
    if (!data.lanes.length) {
      $('board').replaceChildren(h('div', { class: 'stEmpty' }, h('p', { class: 'muted' }, group == null ? '还没有哪个组写了剧情大纲。'
        : !canEdit ? '这个组还没有剧情大纲。'
          : editing ? '先在上面填大纲名称，再点「＋ 新世界线」开始。' : '这份大纲还是空的。'),
      canEdit && !editing ? h('button', { type: 'button', class: 'btn', onclick: () => { editing = true; render(); } }, '开始编辑') : null,
      editing ? h('button', { type: 'button', class: 'btn', onclick: addLane }, '＋ 新世界线') : null));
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
  box.replaceChildren(...fill(h('span', {}, `本机有这份大纲没保存的改动（${ago(offer.at)}）。`),
    offer.version !== version ? h('span', { class: 'bad' }, '之后别人又保存过它，恢复后保存时会先问你怎么处理。') : null,
    h('button', { type: 'button', class: 'btn small', onclick: () => {
      snapshot();
      data = offer.data;
      version = offer.version;
      offer = null;
      editing = true;
      stash();
      render();
      toast('已恢复草稿，继续编辑');
    } }, '恢复并继续编辑'),
    h('button', { type: 'button', class: 'btn ghost small', onclick: () => { drafts.drop(draftKey()); offer = null; render(); toast('已丢弃草稿'); } }, '丢弃')));
}

function renderProblem() {
  const box = $('problem');
  box.classList.toggle('hide', !problem);
  if (!problem) { box.replaceChildren(); return; }
  box.className = 'stProblem ' + problem.kind;
  const btn = (text, fn, main = false) => h('button', { type: 'button', class: main ? 'btn small' : 'btn ghost small', onclick: fn }, text);
  box.replaceChildren(...fill(h('span', {}, problem.text),
    problem.kind === 'conflict' ? [btn('用我的覆盖', overwrite, true), btn('看最新版（丢掉我的）', discardMine), btn('复制我的为文字', copyOutline)] : btn('重试', save, true),
    h('button', { type: 'button', class: 'toastX', 'aria-label': '关闭', onclick: () => { problem = null; renderProblem(); } }, '×')));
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
  const W = 210, H = 74, GX = 64, GY = 14, P = 6;
  const tall = Math.max(...cols.map((c) => c.length)) * (H + GY) - GY;
  const at = new Map();
  cols.forEach((col, c) => {
    const top = P + (tall - (col.length * (H + GY) - GY)) / 2;
    col.forEach((l, i) => at.set(l.id, { x: P + c * (W + GX), y: top + i * (H + GY) }));
  });
  const width = cols.length * (W + GX) - GX + 2 * P;
  const height = tall + 2 * P;
  const svg = s('svg', { viewBox: `0 0 ${width} ${height}`, width, height, class: 'olMap', role: 'group', 'aria-label': '世界线总图' },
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
    const name = [...l.name].length > 12 ? [...l.name].slice(0, 11).join('') + '…' : l.name;
    const info = `${l.steps.length} 步 · ${ms.length} 关` + (ms.length ? ` · 完成 ${done}` : '');
    const g = s('g', { class: 'olNode', 'data-tone': l.tone || 'edf', tabindex: 0, role: 'link', 'aria-label': `${l.name}：${info}，跳到这条线` },
      s('title', {}, `${l.name}\n${info}`),
      s('rect', { x, y, width: W, height: H, rx: 9 }),
      s('rect', { x, y, width: 5, height: H, rx: 2, class: 'olNodeBar' }),
      s('text', { x: x + 16, y: y + 24, class: 'olNodeName' }, name),
      s('text', { x: x + 16, y: y + 44, class: 'olNodeInfo' }, info));
    l.steps.slice(0, 16).forEach((st, k) => {
      const has = missionsOf(st.id).length > 0;
      g.append(s('circle', { cx: x + 20 + k * 11.5, cy: y + H - 14, r: 4, class: has ? 'olPip on' : 'olPip' }, s('title', {}, `${k + 1}. ${st.title}${has ? '（有关卡）' : ''}`)));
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
  $('mapInfo').textContent = `${data.lanes.length} 条世界线 · ${stepsAll} 步 · ${done} 个关卡` + (stepsAll ? ` · ${covered} / ${stepsAll} 步已有关卡` : '');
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
  const grid = h('div', { class: 'tl' + (can ? ' can' : ''), role: 'grid', 'aria-label': '时间线' },
  h('div', { class: 'tlCorner' }, h('span', {}, '世界线'), h('span', { class: 'tlAxis' }, '时间 →')),
  cols.map((c, i) => eraHead(c, i)),
  can ? h('div', { class: 'tlHead tlHeadAdd' }, h('button', { type: 'button', class: 'tlAddEra', onclick: addEra, disabled: eras.length >= 30 || busy }, '＋ 时间段')) : null,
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
  $('timeInfo').textContent = `${eras.length} 个时间段` + (loose ? ` · ${loose} 步还没定时间` : '');
  $('timeHelp').textContent = can ? '拖动卡片换时间段或世界线 · 拖动最左一格整行换位置 · 点卡片在右侧编辑 · 格子里的 ＋ 在那里加一步 · 表头直接改时间段名称 · 改完 Ctrl+S 保存'
    : '横坐标是时间，一行一条世界线；点卡片跳到那一步。';
  if (can) rowDrop(grid);
  tlSizer = new ResizeObserver(() => drawLinks(grid));
  tlSizer.observe(grid);
  renderDrawer();
}

// A row's name cell. Whoever may edit drags it (anywhere on the cell) to move the whole line up or down, or presses
// Alt+↑ / Alt+↓ on the name.
function laneHead(l, can) {
  const li = data.lanes.indexOf(l);
  const name = h('button', { type: 'button', class: 'tlLaneName', title: can ? '跳到这条线（拖动这一格整行换位置，或 Alt+↑/↓）' : '跳到这条线', onclick: () => goLane(l) }, l.name);
  const el = h('div', { class: 'tlLane', 'data-tone': l.tone || 'edf', 'data-lane': l.id, draggable: can ? 'true' : null },
    can ? h('span', { class: 'tlGrip', 'aria-hidden': 'true' }, '⠿') : null, name,
    h('span', { class: 'tlLaneInfo' }, `${l.steps.length} 步`));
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
  toast(`「${l.name}」移到了第 ${to + 1} 行`, { label: '撤销', fn: undo });
}

function eraHead(c, i) {
  if (!c.era) return h('div', { class: 'tlHead loose' }, h('span', { class: 'tlEraName' }, '未定时间'));
  const e = c.era;
  if (!canEdit()) return h('div', { class: 'tlHead' }, h('span', { class: 'tlEraNo' }, i + 1), h('span', { class: 'tlEraName' }, e.name));
  const n = (data.eras || []).length;
  const name = h('input', { type: 'text', id: `era-${e.id}`, class: 'tlEraInput', maxlength: 40, value: e.name, autocomplete: 'off', 'aria-label': `第 ${i + 1} 个时间段的名称` });
  name.addEventListener('input', () => edited(name.id, () => { e.name = name.value; }));
  name.addEventListener('change', () => { if (!e.name.trim()) { e.name = '（未命名）'; stash(); } render(); });
  name.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') name.blur(); });
  return h('div', { class: 'tlHead' }, h('span', { class: 'tlEraNo' }, i + 1), name,
    h('span', { class: 'tlEraTools' },
      h('button', { type: 'button', class: 'tlIcon', title: '往前移', 'aria-label': `把「${e.name}」往前移`, disabled: i === 0 || busy, onclick: () => change(() => swap(data.eras, i, -1)) }, '‹'),
      h('button', { type: 'button', class: 'tlIcon', title: '往后移', 'aria-label': `把「${e.name}」往后移`, disabled: i === n - 1 || busy, onclick: () => change(() => swap(data.eras, i, 1)) }, '›'),
      h('button', { type: 'button', class: 'tlIcon danger', title: '删除这个时间段', 'aria-label': `删除时间段「${e.name}」`, disabled: busy, onclick: () => removeEra(e) }, '×')));
}

function cell(l, c, known, col) {
  const steps = l.steps.filter((st) => (known.has(st.era) ? st.era : '') === c.id);
  const el = h('div', { class: 'tlCell' + (col % 2 ? ' alt' : ''), role: 'gridcell' }, steps.map((st) => card(l, st)));
  if (!canEdit()) return el;
  el.append(h('button', { type: 'button', class: 'tlNew', title: '在这里加一步', 'aria-label': `在「${l.name}」的${c.era ? `「${c.era.name}」` : '未定时间'}加一步`,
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
    draggable: can ? 'true' : null, 'aria-label': `${l.name} 第 ${i + 1} 步：${st.title}` + (can ? '，编辑（可拖动）' : '，跳到这一步') },
  h('div', { class: 'tlCardTop' }, h('span', { class: 'tlNo' }, `#${i + 1}`), st.tag ? h('span', { class: 'tlTag' }, st.tag) : null,
    n ? h('span', { class: 'tlHas', title: `${n} 个关卡` }, `${n} 关`) : null),
  h('div', { class: 'tlTitle' }, st.title),
  st.body ? h('div', { class: 'tlBody' }, st.body) : null);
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
  toast(`「${st.title}」移到了「${to.name}」· ${eraOf(eraId)?.name || '未定时间'}`, { label: '撤销', fn: undo });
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
    document.body.append(box = h('aside', { id: 'tlDrawer', class: 'tlDrawer', 'aria-label': '编辑这一步' }));
    box.addEventListener('keydown', (e) => { if (e.key === 'Escape') { e.preventDefault(); closeDrawer(); } });
  }
  box.dataset.tone = st.tone || l.tone || 'edf';
  box.replaceChildren(
    h('div', { class: 'tlDrawerHead' }, h('div', {}, h('div', { class: 'tlDrawerLane' }, l.name), h('div', { class: 'tlDrawerNo' }, `第 ${i + 1} 步` + (eraOf(st.era) ? ` · ${eraOf(st.era).name}` : ' · 未定时间'))),
      h('button', { type: 'button', class: 'tlIcon big', 'aria-label': '关闭', title: '关闭（Esc）', onclick: closeDrawer }, '×')),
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
  $(`era-${e.id}`)?.select();
}

function removeEra(e) {
  const n = data.lanes.reduce((k, l) => k + l.steps.filter((st) => st.era === e.id).length, 0);
  change(() => {
    data.eras = data.eras.filter((x) => x.id !== e.id);
    if (!data.eras.length) delete data.eras;
    for (const l of data.lanes) for (const st of l.steps) if (st.era === e.id) delete st.era;
  });
  toast(`已删除时间段「${e.name}」` + (n ? `（${n} 步改为未定时间）` : ''), { label: '撤销', fn: undo }, n ? 'warn' : '');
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
  return h('div', { class: 'olMerge' }, svg, h('span', {}, from.map((l) => l.name).join(' ＋ ') + ' 汇入'));
}

const small = (text, fn, opts = {}) => h('button', { type: 'button', class: 'btn ghost small' + (opts.danger ? ' danger' : ''), onclick: fn,
  disabled: opts.disabled || busy, title: opts.title || null, 'aria-label': opts.label || null }, text);

function renderLane(l) {
  const li = data.lanes.indexOf(l);
  const ms = l.steps.flatMap((st) => missionsOf(st.id));
  const head = editing ? laneEditor(l, li) : [
    h('div', { class: 'row' }, h('h3', { class: 'olName' }, l.name), h('span', { class: 'muted' }, `${l.steps.length} 步 · ${ms.length} 关`)),
    l.note ? h('p', { class: 'muted olNote' }, l.note) : null,
    (l.after || []).length ? h('p', { class: 'muted small' }, '接在 ', l.after.map((id) => laneOf(id)?.name).filter(Boolean).join('、'), ' 之后') : null];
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
  return h('section', { class: 'olLane', id: `lane-${l.id}`, 'data-tone': l.tone || 'edf', 'aria-label': l.name }, head, list,
    editing ? small('＋ 在最后加一步', () => addStep(l, l.steps.length)) : null);
}

function laneEditor(l, li) {
  const name = h('input', { type: 'text', id: `ln-${l.id}`, class: 'olNameInput', maxlength: 40, value: l.name, 'aria-label': '世界线名称', placeholder: '世界线名称' });
  name.addEventListener('input', () => edited(name.id, () => { l.name = name.value; }));
  name.addEventListener('change', () => { if (!l.name.trim()) { l.name = '（未命名）'; name.value = l.name; stash(); } renderMap(); });
  const note = h('textarea', { id: `lnote-${l.id}`, maxlength: 1000, rows: 2, placeholder: '这条线讲什么（可空）', 'aria-label': '说明' });
  note.value = l.note || '';
  note.addEventListener('input', () => { edited(note.id, () => { l.note = note.value; }); grow(note); });
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': '颜色' }, Object.entries(TONES).map(([v, t]) =>
    h('button', { type: 'button', role: 'radio', class: 'tone-' + v, 'aria-checked': String((l.tone || 'edf') === v), onclick: () => change(() => { l.tone = v; }) }, t)));
  const others = data.lanes.filter((o) => o !== l);
  const after = h('div', { class: 'choices' }, others.length ? others.map((o) => {
    const box = h('input', { type: 'checkbox', checked: (l.after || []).includes(o.id) });
    box.addEventListener('change', () => change(() => { l.after = box.checked ? [...new Set([...(l.after || []), o.id])] : (l.after || []).filter((x) => x !== o.id); }));
    return h('label', {}, box, o.name);
  }) : h('span', { class: 'muted' }, '（还没有别的世界线）'));
  const more = h('details', { class: 'olMore', id: `lmore-${l.id}` }, h('summary', {}, '说明、颜色、接在哪些线后面'),
    h('div', { class: 'stField' }, note), h('div', { class: 'stField' }, h('span', { class: 'lbl' }, '颜色'), tone),
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, '接在哪些线后面（几条线汇合就都勾上）'), after));
  if (!l.name || l.name === '新世界线') more.open = true;
  queueMicrotask(() => grow(note));
  return [h('div', { class: 'row olLaneHead' }, name,
    small('←', () => change(() => swap(data.lanes, li, -1)), { disabled: li === 0, label: '往前移这条线', title: '往前移' }),
    small('→', () => change(() => swap(data.lanes, li, 1)), { disabled: li === data.lanes.length - 1, label: '往后移这条线', title: '往后移' }),
    small('删除', () => removeLane(l), { danger: true, label: `删除世界线「${l.name}」` })), more];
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
    const cardAttrs = editing ? { class: 'olCard', tabindex: 0, role: 'button', 'aria-label': `编辑第 ${i + 1} 步「${st.title}」`,
      onclick: (e) => { if (!e.target.closest('a')) openForm(st.id); },
      onkeydown: (e) => stepKeys(e, l, st, i) } : { class: 'olCard' };
    item.append(h('div', cardAttrs,
      h('h3', {}, editing ? h('span', { class: 'olGrip', draggable: 'true', title: '拖动到别的位置或别的线（或选中后按 Alt+方向键）', 'aria-hidden': 'true' }, '⠿') : null,
        st.title, st.tag ? h('span', { class: 'olTag' }, st.tag) : null, eraOf(st.era) ? h('span', { class: 'olWhen' }, eraOf(st.era).name) : null),
      st.body ? h('p', {}, st.body) : null));
  }
  // The missions written for this step, and (for its group) a way to write one more.
  if (ms.length || (state.editable && linkable)) {
    item.append(h('ul', { class: 'olMissions', 'aria-label': `第 ${i + 1} 步的关卡` },
      ms.map((m) => h('li', {}, h('a', { href: `/story.html?group=${encodeURIComponent(group ?? '')}&id=${m.id}` },
        h('span', { class: 'olMNo' }, `第 ${m.n} 关`), m.title), h('span', { class: 'badge st-' + m.status }, STATUS[m.status] || m.status))),
      state.editable && linkable ? h('li', {}, h('a', { class: 'olWrite', href: `/story.html?group=${encodeURIComponent(group ?? '')}&new=1&book=${book}&step=${encodeURIComponent(st.id)}` }, '＋ 写关卡')) : null));
  } else if (editing && !linkable) {
    item.append(h('p', { class: 'muted small olMissions' }, '保存大纲后就能给这一步写关卡'));
  }
  // The 设定集 entries that appear in this step.
  const ds = book ? designs.filter((d) => d.book === book && d.steps.includes(st.id)) : [];
  if (ds.length || (state.editable && linkable)) {
    const g = encodeURIComponent(group ?? '');
    item.append(h('p', { class: 'olDesigns small', 'aria-label': `第 ${i + 1} 步的设定` }, ds.length ? h('span', { class: 'muted' }, '设定：') : null,
      ds.map((d) => h('a', { class: 'tag', href: `/design.html?group=${g}&id=${d.id}` }, d.name)),
      state.editable && linkable ? h('a', { class: 'olWrite', href: `/design.html?group=${g}&new=1&book=${book}&step=${encodeURIComponent(st.id)}` }, '＋ 设定') : null));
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
  if (from !== to) toast(`「${st.title}」移到了「${to.name}」第 ${to.steps.indexOf(st) + 1} 步`, { label: '撤销', fn: undo });
}

// `done`: what closing the form does (the timeline's side panel passes its own); none = back to the step in its line.
function stepEditor(l, st, i, done) {
  const field = (key, input, label) => h('div', { class: 'stField' }, h('label', { for: input.id }, label), input);
  const title = h('input', { type: 'text', id: `st-title-${st.id}`, maxlength: 80, value: st.title, autocomplete: 'off' });
  title.addEventListener('input', () => edited(title.id, () => { st.title = title.value; }));
  const tag = h('input', { type: 'text', id: `st-tag-${st.id}`, maxlength: 20, value: st.tag || '', placeholder: '比如「关卡」「剧情」「DLC」', autocomplete: 'off' });
  tag.addEventListener('input', () => edited(tag.id, () => { st.tag = tag.value; }));
  const body = h('textarea', { id: `st-body-${st.id}`, maxlength: 4000, rows: 4, placeholder: '这一步发生什么' });
  body.value = st.body || '';
  body.addEventListener('input', () => { edited(body.id, () => { st.body = body.value; }); grow(body); });
  queueMicrotask(() => grow(body));
  const tone = h('div', { class: 'seg', role: 'radiogroup', 'aria-label': '颜色' },
    [['', '跟随线'], ...Object.entries(TONES)].map(([v, t]) => h('button', { type: 'button', role: 'radio', class: v ? 'tone-' + v : '', 'aria-checked': String((st.tone || '') === v),
      onclick: () => change(() => { if (v) st.tone = v; else delete st.tone; }) }, t)));
  const li = data.lanes.indexOf(l);
  const era = h('select', { id: `st-era-${st.id}` }, h('option', { value: '' }, '未定'),
    (data.eras || []).map((e) => h('option', { value: e.id, selected: st.era === e.id }, e.name)));
  era.addEventListener('change', () => change(() => { if (era.value) st.era = era.value; else delete st.era; }));
  const where = h('select', { id: `st-lane-${st.id}`, 'aria-label': '移到哪条线' },
    data.lanes.map((o) => h('option', { value: o.id, selected: o === l }, o.name)));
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
    h('div', { class: 'olFormGrid' }, field('title', title, '标题'), field('tag', tag, '标签')),
    field('body', body, '内容'),
    (data.eras || []).length ? field('era', era, '发生在哪个时间段（时间线的横坐标）') : null,
    h('div', { class: 'stField' }, h('span', { class: 'lbl' }, '颜色（区分同一条线里不同来源的步骤）'), tone),
    h('div', { class: 'row olFormBar' }, h('button', { type: 'button', class: 'btn small', onclick: close, title: 'Esc' }, '完成'),
      small('↑', () => moveStep(l, st, l, i - 1), { disabled: i === 0, label: '上移', title: '上移（Alt+↑）' }),
      small('↓', () => moveStep(l, st, l, i + 1), { disabled: i === l.steps.length - 1, label: '下移', title: '下移（Alt+↓）' }),
      h('span', { class: 'moveTo' }, '移到', where), li >= 0 ? small('＋ 在下面插一步', () => addStep(l, i + 1)) : null,
      h('span', { class: 'grow' }), small('删除这一步', () => removeStep(l, st), { danger: true })));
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
  toast(`已删除「${st.title}」` + (n ? `；有 ${n} 个关卡关联着这一步，保存后它们会显示「大纲里已没有这一步」` : ''), { label: '撤销', fn: undo }, n ? 'warn' : '');
}

function removeLane(l) {
  const n = l.steps.reduce((k, st) => k + missionsOf(st.id).length, 0);
  change(() => {
    data.lanes.splice(data.lanes.indexOf(l), 1);
    for (const o of data.lanes) o.after = (o.after || []).filter((id) => id !== l.id);
  });
  toast(`已删除世界线「${l.name}」和它的 ${l.steps.length} 步` + (n ? `（${n} 个关卡关联着它们）` : ''), { label: '撤销', fn: undo }, n ? 'warn' : '');
}

function asText() {
  return [data.title ? `# ${data.title}` : null, (data.eras || []).length ? `时间段：${data.eras.map((e) => e.name).join(' → ')}` : null, ...columns().flat().map((l) => [
    `【${l.name}】` + ((l.after || []).length ? `（接在 ${l.after.map((id) => laneOf(id)?.name).filter(Boolean).join('、')} 之后）` : ''),
    l.note || null,
    ...l.steps.map((st, i) => `${i + 1}. ${st.title}${st.tag ? `［${st.tag}］` : ''}${eraOf(st.era) ? `（${eraOf(st.era).name}）` : ''}` + (st.body ? '\n   ' + st.body.replace(/\n/g, '\n   ') : '')),
  ].filter((x) => x != null).join('\n'))].filter(Boolean).join('\n\n');
}

async function copyOutline() {
  toast((await copyText(asText())) ? '已复制为文字' : '复制失败：浏览器不让访问剪贴板');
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
    toast('大纲已保存');
  } catch (e) {
    busy = false;
    problem = e.status === 409 && book ? { kind: 'conflict', text: '别人刚保存过这份大纲，你的改动还没存上。' } : { kind: 'error', text: '保存失败：' + e.message };
    render();
  }
}

// Mine wins: take the newest version number and save again (the other person's version is replaced).
async function overwrite() {
  const fresh = await api(`/api/outline?group=${encodeURIComponent(group ?? '')}&book=${book}`);
  if (fresh.book !== book) { problem = { kind: 'error', text: '这份大纲已经被删掉了；可以「复制我的为文字」后新建一份。' }; renderProblem(); return; }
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
  $('auth').textContent = state.me ? '退出' : '登录';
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
  const list = state.books.map((b) => ({ book: b.book, label: (b.main ? '★ ' : '') + (b.title || `大纲 ${b.book}`) + (b.lanes ? '' : '（空）') }));
  if (book === 0 && state.member) list.push({ book: 0, label: '新大纲（还没保存）' });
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
    error('当前大纲有改动还没保存（这个浏览器存不了草稿）：先保存，或再点一次放弃改动');
    return;
  }
  if (dirty()) toast('没保存的改动已留作本机草稿，回到这份大纲时可以恢复');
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
  if (btn.dataset.armed !== '1') { btn.dataset.armed = '1'; btn.textContent = `再点一次删除「${data.title || `大纲 ${book}`}」`; return; }
  busy = true;
  error('');
  render();
  try {
    await api('/api/outline/remove', { group, book, version });
    drafts.drop(draftKey());
    book = null;
    editing = false;
    await load();
    toast('已删除这份大纲');
  } catch (e) { error('删除失败：' + e.message); } finally { busy = false; btn.dataset.armed = ''; btn.textContent = '删除这份大纲'; render(); }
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
load().catch((e) => { error('加载失败：' + e.message); $('board').textContent = '暂时无法加载大纲，请刷新重试。'; });
